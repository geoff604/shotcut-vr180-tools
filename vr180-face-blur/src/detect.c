/*
 * detect.c - multi-view face detection on VR180 frames (MIT License)
 *
 * Each eye is reduced to three kinds of views:
 *   main    equirectangular, up to about 63 degrees above and below the horizon,
 *           cut into overlapping tiles that run in parallel and fit in cache
 *   coarse  the main view at 1/4 size, for faces too large for one tile
 *   polar   rotated views of the top and bottom, where equirect stretches faces
 */
#include "internal.h"
#include <stdlib.h>
#include <string.h>
#if defined(__x86_64__)
#include <emmintrin.h>
#endif

enum { MAX_TILES = 96, MAX_RAW = 512, OVERLAP = 48 };
#ifndef TILE
#define TILE 448
#endif

typedef struct View {
    int eye, w, h, cap;
    float k;                        /* radians per view pixel */
    float tilt;                     /* polar views: latitude of the view centre */
    uint8_t *img;
    int32_t *map;                   /* polar views: source x, y per pixel (-1 = outside) */
    int mapcap;
} View;

typedef struct Tile { const View *v; int x, y, w, h, n; float max_size; FbDet det[MAX_RAW]; } Tile;

struct Detector {
    Geom g;
    int detail, ready;
    View main[2], coarse[2], polar[4];
    int npolar, has_coarse;
    int *xt;                        /* main view: two source columns per pixel */
    int xtcap;
    Tile *tiles;
    int ntiles;
    void *scratch[64];
    size_t scratch_size[64];
    EyeFace face[2][FB_MAX_FACES];
    int nface[2];
    const FbImage *src, *dst;       /* valid during detector_prepare */
    const FbYunet *net;
    FbTask extra;                   /* other work sharing the detection threads */
    void *extra_arg;
    int nextra, failed;
};

void geom_init(Geom *g, int w, int h, int layout) {
    memset(g, 0, sizeof *g);
    g->eyes = (layout == FB_LAYOUT_VR180_SBS || layout == FB_LAYOUT_FLAT_SBS) && w >= 2 ? 2 : 1;
    g->sphere = layout == FB_LAYOUT_VR180_SBS || layout == FB_LAYOUT_VR180_MONO;
    g->w = w / g->eyes;
    g->h = h;
    g->x0[1] = g->w;
    if (g->sphere) { g->kx = FB_PI / g->w; g->ky = FB_PI / h; }
    else           { g->kx = g->ky = 1.2f / g->w; }
}

void to_local(const Geom *g, float lon0, float lat0, float lon, float lat, float *u, float *v) {
    if (!g->sphere) { *u = lon - lon0; *v = lat - lat0; return; }
    float s = sinf(lat), c = cosf(lat), s0 = sinf(lat0), c0 = cosf(lat0), dl = lon - lon0;
    float cd = cosf(dl), z = s * s0 + c * c0 * cd;
    float f = 2.0f / fmaxf(1.0f + z, 1e-3f);
    *u = c * sinf(dl) * f;
    *v = (s * c0 - c * s0 * cd) * f;
}

void from_local(const Geom *g, float lon0, float lat0, float u, float v, float *lon, float *lat) {
    if (!g->sphere) { *lon = lon0 + u; *lat = lat0 + v; return; }
    float r = 0.25f * (u * u + v * v), q = 1.0f / (1.0f + r);
    float x = u * q, y = v * q, z = (1.0f - r) * q;
    float s0 = sinf(lat0), c0 = cosf(lat0);
    *lat = asinf(clampf(y * c0 + z * s0, -1.0f, 1.0f));
    *lon = lon0 + atan2f(x, z * c0 - y * s0);
}

/* ---- view preparation --------------------------------------------------- */

static inline void add_px(const FbImage *im, int x, int y, float *acc) {
    const char *row = (const char *)im->base + y * im->stride;
    if (im->depth == 8) {
        const uint8_t *p = (const uint8_t *)row + x * im->ncomp;
        acc[0] += p[0]; acc[1] += p[1]; acc[2] += p[2];
    } else if (im->depth == 16) {
        const uint16_t *p = (const uint16_t *)row + x * im->ncomp;
        acc[0] += p[0] * (1.0f / 257.0f); acc[1] += p[1] * (1.0f / 257.0f); acc[2] += p[2] * (1.0f / 257.0f);
    } else {
        const float *p = (const float *)row + x * im->ncomp;
        for (int i = 0; i < 3; ++i) acc[i] += (p[i] > 0.0f ? (p[i] < 1.0f ? p[i] : 1.0f) : 0.0f) * 255.0f;
    }
}

/* One main-view row: average of four source pixels per output pixel. */
static void main_row(const Detector *d, const View *v, int y) {
    const Geom *g = &d->g;
    const FbImage *im = d->src;
    uint8_t *o = v->img + (size_t)y * v->w * 3;
    float yc = geom_y(g, (0.5f * v->h - y - 0.5f) * v->k), f = 0.25f * v->k / g->ky;
    if (yc < -0.5f || yc > g->h - 0.5f) { memset(o, 0, (size_t)v->w * 3); return; }
    int y0 = clampi((int)lrintf(yc - f), 0, g->h - 1), y1 = clampi((int)lrintf(yc + f), 0, g->h - 1);
    const char *a = (const char *)im->base + y0 * im->stride, *b = (const char *)im->base + y1 * im->stride;
    const int x0 = g->x0[v->eye], nc = im->ncomp;
    const int *xt = d->xt;
    if (im->depth == 8) {
        const uint8_t *p = (const uint8_t *)a + x0 * nc, *q = (const uint8_t *)b + x0 * nc;
        for (int x = 0; x < v->w; ++x, o += 3) {
            const int i = xt[2 * x] * nc, j = xt[2 * x + 1] * nc;
            o[0] = (uint8_t)((p[i] + p[j] + q[i] + q[j] + 2) >> 2);
            o[1] = (uint8_t)((p[i + 1] + p[j + 1] + q[i + 1] + q[j + 1] + 2) >> 2);
            o[2] = (uint8_t)((p[i + 2] + p[j + 2] + q[i + 2] + q[j + 2] + 2) >> 2);
        }
    } else if (im->depth == 16) {
        const uint16_t *p = (const uint16_t *)a + x0 * nc, *q = (const uint16_t *)b + x0 * nc;
        for (int x = 0; x < v->w; ++x, o += 3) {
            const int i = xt[2 * x] * nc, j = xt[2 * x + 1] * nc;
            for (int c = 0; c < 3; ++c)
                o[c] = (uint8_t)(((unsigned)p[i + c] + p[j + c] + q[i + c] + q[j + c]) >> 10);
        }
    } else {
        for (int x = 0; x < v->w; ++x, o += 3) {
            float s[3] = {2.0f, 2.0f, 2.0f};
            add_px(im, x0 + xt[2 * x], y0, s); add_px(im, x0 + xt[2 * x + 1], y0, s);
            add_px(im, x0 + xt[2 * x], y1, s); add_px(im, x0 + xt[2 * x + 1], y1, s);
            for (int c = 0; c < 3; ++c) o[c] = (uint8_t)(s[c] * 0.25f);
        }
    }
}

static void polar_row(const Detector *d, const View *v, int y) {
    const FbImage *im = d->src;
    const int32_t *m = v->map + (size_t)y * v->w * 2;
    uint8_t *o = v->img + (size_t)y * v->w * 3;
    const int x0 = d->g.x0[v->eye], w = d->g.w, h = d->g.h;
    const int f = (int)(0.25f * v->k / d->g.ky);
    for (int x = 0; x < v->w; ++x, m += 2, o += 3) {
        if (m[0] < 0) { o[0] = o[1] = o[2] = 0; continue; }
        float s[3] = {2.0f, 2.0f, 2.0f};
        int xa = x0 + (m[0] > f ? m[0] - f : 0), xb = x0 + (m[0] + f < w ? m[0] + f : w - 1);
        int ya = m[1] > f ? m[1] - f : 0, yb = m[1] + f < h ? m[1] + f : h - 1;
        add_px(im, xa, ya, s); add_px(im, xb, ya, s);
        add_px(im, xa, yb, s); add_px(im, xb, yb, s);
        for (int c = 0; c < 3; ++c) o[c] = (uint8_t)(s[c] * 0.25f);
    }
}

static void coarse_row(const View *m, const View *v, int y) {
    uint8_t *o = v->img + (size_t)y * v->w * 3;
    const size_t rs = (size_t)m->w * 3;
    const uint8_t *p = m->img + (size_t)y * 4 * rs;
    for (int x = 0; x < v->w; ++x, p += 12, o += 3)
        for (int c = 0; c < 3; ++c) {
            unsigned s = 8;
            for (int j = 0; j < 4; ++j) {
                const uint8_t *q = p + j * rs + c;
                s += q[0] + q[3] + q[6] + q[9];
            }
            o[c] = (uint8_t)(s >> 4);
        }
}

/* Large frames: streaming stores avoid reading the destination into cache first. */
static void copy_row(void *dst, const void *src, size_t n) {
#if defined(__x86_64__)
    if (n >= 4096) {
        char *d = dst;
        const char *s = src;
        size_t head = (16 - ((uintptr_t)d & 15)) & 15;
        memcpy(d, s, head);
        d += head; s += head; n -= head;
        for (; n >= 64; n -= 64, d += 64, s += 64) {
            __m128i a = _mm_loadu_si128((const __m128i *)s), b = _mm_loadu_si128((const __m128i *)(s + 16));
            __m128i c = _mm_loadu_si128((const __m128i *)(s + 32)), e = _mm_loadu_si128((const __m128i *)(s + 48));
            _mm_stream_si128((__m128i *)d, a); _mm_stream_si128((__m128i *)(d + 16), b);
            _mm_stream_si128((__m128i *)(d + 32), c); _mm_stream_si128((__m128i *)(d + 48), e);
        }
        memcpy(d, s, n);
        return;
    }
#endif
    memcpy(dst, src, n);
}

static int view_alloc(View *v, int w, int h) {
    v->w = w;
    v->h = h;
    if (w * h * 3 > v->cap) {
        free(v->img);
        v->cap = 0;
        v->img = malloc((size_t)w * h * 3);
        if (!v->img) return -1;
        v->cap = w * h * 3;
    }
    return 0;
}

static int polar_map(View *v, const Geom *g) {
    if (v->w * v->h * 2 > v->mapcap) {
        free(v->map);
        v->mapcap = 0;
        v->map = malloc(sizeof(int32_t) * 2 * v->w * v->h);
        if (!v->map) return -1;
        v->mapcap = v->w * v->h * 2;
    }
    const float st = sinf(v->tilt), ct = cosf(v->tilt);
    int32_t *m = v->map;
    for (int y = 0; y < v->h; ++y)
        for (int x = 0; x < v->w; ++x, m += 2) {
            float a = (x + 0.5f - 0.5f * v->w) * v->k, b = (0.5f * v->h - y - 0.5f) * v->k;
            float dx = cosf(b) * sinf(a), dy = sinf(b), dz = cosf(b) * cosf(a);
            float ry = dy * ct + dz * st, rz = dz * ct - dy * st;
            float lon = atan2f(dx, rz), lat = asinf(clampf(ry, -1.0f, 1.0f));
            int sx = (int)lrintf(geom_x(g, lon)), sy = (int)lrintf(geom_y(g, lat));
            int in = rz > 0.0f && sx >= 0 && sx < g->w;
            m[0] = in ? sx : -1;
            m[1] = clampi(sy, 0, g->h - 1);
        }
    return 0;
}

static void add_tiles(Detector *d, const View *v, int split, float max_size) {
    int nx = 1, ny = 1, tw = v->w, th = v->h;
    if (split) {
        nx = (v->w - OVERLAP + TILE - OVERLAP - 1) / (TILE - OVERLAP);
        ny = (v->h - OVERLAP + TILE - OVERLAP - 1) / (TILE - OVERLAP);
        if (nx < 1) nx = 1;
        if (ny < 1) ny = 1;
        tw = ((v->w + (nx - 1) * OVERLAP) / nx + 31) & ~31;
        th = ((v->h + (ny - 1) * OVERLAP) / ny + 31) & ~31;
        if (tw > v->w) tw = v->w;
        if (th > v->h) th = v->h;
    }
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx && d->ntiles < MAX_TILES; ++i) {
            Tile *t = &d->tiles[d->ntiles++];
            t->v = v;
            t->w = tw;
            t->h = th;
            t->x = nx > 1 ? (v->w - tw) * i / (nx - 1) : 0;
            t->y = ny > 1 ? (v->h - th) * j / (ny - 1) : 0;
            t->n = 0;
            t->max_size = max_size;
        }
}

static int by_area(const void *a, const void *b) {
    const Tile *x = a, *y = b;
    return y->w * y->h - x->w * x->h;
}

static int configure(Detector *d, const Geom *g, int detail) {
    static const int kWidth[FB_DETAIL_COUNT] = {768, 1280, 1920};
    if (d->ready && d->detail == detail && !memcmp(&d->g, g, sizeof *g)) return 0;
    d->ready = 0;
    d->g = *g;
    d->detail = detail;
    /* Never upsample by more than needed for one full tile. */
    int w = kWidth[detail];
    while (w > 256 && w > g->w + 127) w -= 128;
    const float span = g->w * g->kx, span_y = g->sphere ? 2.0f * FB_PI / 3.0f : g->h * g->ky;
    float k = span / w;
    if (span_y / k > 4096.0f) {         /* extremely tall picture: limit the work instead */
        k = span_y / 4096.0f;
        w = clampi(((int)ceilf(span / k) + 127) / 128 * 128, 128, w);
    }
    const int h = ((int)ceilf(span_y / k - 1e-3f) + 127) / 128 * 128;
    if (2 * w > d->xtcap) {
        free(d->xt);
        d->xtcap = 0;
        d->xt = malloc(sizeof(int) * 2 * w);
        if (!d->xt) return -1;
        d->xtcap = 2 * w;
    }
    for (int x = 0; x < w; ++x) {
        float c = geom_x(g, (x + 0.5f - 0.5f * w) * k), f = 0.25f * k / g->kx;
        d->xt[2 * x] = clampi((int)lrintf(c - f), 0, g->w - 1);
        d->xt[2 * x + 1] = clampi((int)lrintf(c + f), 0, g->w - 1);
    }
    d->ntiles = d->npolar = 0;
    d->has_coarse = w > 320 || h > 320;
    for (int e = 0; e < g->eyes; ++e) {
        View *v = &d->main[e];
        v->eye = e; v->k = k; v->tilt = 0.0f;
        if (view_alloc(v, w, h)) return -1;
        add_tiles(d, v, 1, d->has_coarse ? 1.6f * OVERLAP : 1e9f);
        if (d->has_coarse) {
            View *c = &d->coarse[e];
            c->eye = e; c->k = k * 4.0f; c->tilt = 0.0f;
            if (view_alloc(c, w / 4, h / 4)) return -1;
            add_tiles(d, c, 0, 1e9f);
        }
        for (int s = 0; g->sphere && s < 2; ++s) {
            View *p = &d->polar[d->npolar++];
            p->eye = e;
            p->k = k * 2.0f;
            p->tilt = (s ? -62.0f : 62.0f) * FB_PI / 180.0f;
            int pw = ((int)(1.75f / p->k) + 31) & ~31, ph = ((int)(1.05f / p->k) + 31) & ~31;
            if (view_alloc(p, pw, ph) || polar_map(p, g)) return -1;
            add_tiles(d, p, 0, 1e9f);
        }
    }
    qsort(d->tiles, d->ntiles, sizeof *d->tiles, by_area);     /* big jobs first balances the threads */
    d->ready = 1;
    return 0;
}

enum { BAND = 16 };

static void copy_rows(const Detector *d, int y0, int y1) {
    const size_t n = (size_t)d->src->w * d->src->ncomp * (d->src->depth / 8);
    for (int y = y0; y < y1; ++y)
        copy_row((char *)d->dst->base + y * d->dst->stride, (const char *)d->src->base + y * d->src->stride, n);
#if defined(__x86_64__)
    _mm_sfence();
#endif
}

/* Source row at the top edge of a main view row. */
static int band_start(const Detector *d, int row) {
    const View *v = &d->main[0];
    return clampi((int)lrintf(geom_y(&d->g, (0.5f * v->h - row) * v->k) + 0.5f), 0, d->g.h);
}

/* Copying and sampling share one pass, so large frames are read from memory only once. */
static void prepare_task(void *arg, int i, int thread) {
    (void)thread;
    Detector *d = arg;
    const int mh = d->main[0].h, nb = mh / BAND;
    if (i < nb) {
        if (d->dst) copy_rows(d, band_start(d, i * BAND), band_start(d, (i + 1) * BAND));
        for (int e = 0; e < d->g.eyes; ++e) {
            for (int y = i * BAND; y < (i + 1) * BAND; ++y) main_row(d, &d->main[e], y);
            if (d->has_coarse)
                for (int y = i * BAND / 4; y < (i + 1) * BAND / 4; ++y) coarse_row(&d->main[e], &d->coarse[e], y);
        }
        return;
    }
    i -= nb;
    for (int k = 0; k < d->npolar; ++k) {
        const View *v = &d->polar[k];
        const int n = v->h / BAND;
        if (i < n) {
            for (int y = i * BAND; y < (i + 1) * BAND; ++y) polar_row(d, v, y);
            return;
        }
        i -= n;
    }
    /* rows above and below the main view */
    const int top = band_start(d, 0), nt = (top + BAND - 1) / BAND;
    if (i < nt) copy_rows(d, i * BAND, clampi((i + 1) * BAND, 0, top));
    else {
        const int y = band_start(d, mh) + (i - nt) * BAND;
        copy_rows(d, y, clampi(y + BAND, 0, d->g.h));
    }
}

int detector_prepare(Detector *d, const Geom *g, const FbImage *src, const FbImage *dst,
                     int detail, FbThreads *th) {
    if (configure(d, g, detail)) return -1;
    d->src = src;
    d->dst = dst->base != src->base ? dst : NULL;
    int n = d->main[0].h / BAND;
    for (int k = 0; k < d->npolar; ++k) n += d->polar[k].h / BAND;
    if (d->dst) n += (band_start(d, 0) + BAND - 1) / BAND + (g->h - band_start(d, d->main[0].h) + BAND - 1) / BAND;
    th->run(th, prepare_task, d, n);
    d->src = d->dst = NULL;
    return 0;
}

/* ---- detection ---------------------------------------------------------- */

static void view_to_sphere(const Geom *g, const View *v, float x, float y, float *lon, float *lat) {
    float a = (x - 0.5f * v->w) * v->k, b = (0.5f * v->h - y) * v->k;
    if (v->tilt == 0.0f || !g->sphere) { *lon = a; *lat = b; return; }
    float st = sinf(v->tilt), ct = cosf(v->tilt);
    float dx = cosf(b) * sinf(a), dy = sinf(b), dz = cosf(b) * cosf(a);
    *lat = asinf(clampf(dy * ct + dz * st, -1.0f, 1.0f));
    *lon = atan2f(dx, dz * ct - dy * st);
}

static void detect_task(void *arg, int i, int thread) {
    Detector *d = arg;
    if (i < d->nextra) { d->extra(d->extra_arg, i, thread); return; }
    i -= d->nextra;
    Tile *t = &d->tiles[i];
    size_t need = fb_yunet_scratch(t->w, t->h);
    t->n = 0;
    if (need > d->scratch_size[thread]) {
        fb_aligned_free(d->scratch[thread]);
        d->scratch[thread] = fb_aligned_alloc(need);
        d->scratch_size[thread] = d->scratch[thread] ? need : 0;
        if (!d->scratch[thread]) { d->failed = 1; return; }
    }
    t->n = fb_yunet_run(d->net, t->v->img + ((size_t)t->y * t->v->w + t->x) * 3, (ptrdiff_t)t->v->w * 3,
                        t->w, t->h, FB_LOW_SCORE, t->det, MAX_RAW, d->scratch[thread]);
}

static int by_score(const void *a, const void *b) {
    float x = ((const EyeFace *)a)->score, y = ((const EyeFace *)b)->score;
    return (x < y) - (x > y);
}

static int overlaps(const Geom *g, const EyeFace *a, const EyeFace *b) {
    if (fabsf(a->lat - b->lat) > 0.5f * (a->h + b->h)) return 0;
    float u, v;
    to_local(g, a->lon, a->lat, b->lon, b->lat, &u, &v);
    float ix = fminf(0.5f * a->w, u + 0.5f * b->w) - fmaxf(-0.5f * a->w, u - 0.5f * b->w);
    float iy = fminf(0.5f * a->h, v + 0.5f * b->h) - fmaxf(-0.5f * a->h, v - 0.5f * b->h);
    if (ix <= 0.0f || iy <= 0.0f) return 0;
    float in = ix * iy, aa = a->w * a->h, ab = b->w * b->h;
    return in > 0.35f * (aa + ab - in) || in > 0.7f * fminf(aa, ab);
}

int detector_run(Detector *d, const FbYunet *net, FbThreads *th, FbTask extra, void *arg, int nextra) {
    const Geom *g = &d->g;
    d->net = net;
    d->failed = 0;
    d->extra = extra;
    d->extra_arg = arg;
    d->nextra = nextra;
    th->run(th, detect_task, d, d->ntiles + nextra);
    if (d->failed) return -1;
    enum { CAND = 4096 };
    static const float kEdge = 2.0f;
    EyeFace *cand = malloc(sizeof(EyeFace) * CAND);
    if (!cand) return -1;
    for (int e = 0; e < g->eyes; ++e) {
        int n = 0;
        for (int i = 0; i < d->ntiles; ++i) {
            const Tile *t = &d->tiles[i];
            const View *v = t->v;
            if (v->eye != e) continue;
            for (int j = 0; j < t->n && n < CAND; ++j) {
                const FbDet *q = &t->det[j];
                if (q->w > t->max_size && q->h > t->max_size) continue;
                /* A box cut by an inner tile border is seen whole by a neighbour. */
                if ((t->x > 0 && q->x < kEdge) || (t->y > 0 && q->y < kEdge) ||
                    (t->x + t->w < v->w && q->x + q->w > t->w - kEdge) ||
                    (t->y + t->h < v->h && q->y + q->h > t->h - kEdge)) {
                    if (q->w > 0.5f * OVERLAP || q->h > 0.5f * OVERLAP) continue;
                }
                EyeFace *f = &cand[n];
                float cx = t->x + q->x + 0.5f * q->w, cy = t->y + q->y + 0.5f * q->h;
                view_to_sphere(g, v, cx, cy, &f->lon, &f->lat);
                if (fabsf(geom_lon(g, -0.5f)) < fabsf(f->lon)) continue;
                f->w = q->w * v->k * (g->sphere ? cosf((0.5f * v->h - cy) * v->k) : 1.0f);
                f->h = q->h * v->k;
                f->score = q->score;
                for (int k = 0; k < 5; ++k) {
                    float lon, lat;
                    view_to_sphere(g, v, t->x + q->kp[k][0], t->y + q->kp[k][1], &lon, &lat);
                    to_local(g, f->lon, f->lat, lon, lat, &f->kp[k][0], &f->kp[k][1]);
                }
                /* Head tilt from the mouth-to-eyes direction, stable for profiles too. */
                float ux = f->kp[0][0] + f->kp[1][0] - f->kp[3][0] - f->kp[4][0];
                float uy = f->kp[0][1] + f->kp[1][1] - f->kp[3][1] - f->kp[4][1];
                f->roll = atan2f(ux, uy);
                if (!(f->w > 0.0f && f->h > 0.0f && isfinite(f->roll) && isfinite(f->w + f->h))) continue;
                ++n;
            }
        }
        qsort(cand, n, sizeof *cand, by_score);
        int m = 0;
        for (int i = 0; i < n && m < FB_MAX_FACES; ++i) {
            int keep = 1;
            for (int j = 0; j < m && keep; ++j) keep = !overlaps(g, &d->face[e][j], &cand[i]);
            if (keep) d->face[e][m++] = cand[i];
        }
        d->nface[e] = m;
    }
    free(cand);
    return 0;
}

int detector_faces(const Detector *d, int eye, const EyeFace **out) {
    *out = d->face[eye];
    return d->nface[eye];
}

/* ---- patch matching on the main view ------------------------------------ */

int detector_patch(const Detector *d, int eye, float lon, float lat, float size, float *out) {
    const View *v = &d->main[eye];
    const float step = size / PATCH_N / v->k;
    const float sx = step / (d->g.sphere ? fmaxf(cosf(lat), 0.2f) : 1.0f);
    const float cx = lon / v->k + 0.5f * v->w, cy = 0.5f * v->h - lat / v->k;
    float mean = 0.0f, var = 0.0f;
    for (int j = 0; j < PATCH_N; ++j)
        for (int i = 0; i < PATCH_N; ++i) {
            const float fx = cx + (i - 0.5f * PATCH_N + 0.5f) * sx - 0.5f;
            const float fy = cy + (j - 0.5f * PATCH_N + 0.5f) * step - 0.5f;
            const int x = (int)floorf(fx), y = (int)floorf(fy);
            float s = 0.0f;
            if (x >= 0 && x + 1 < v->w && y >= 0 && y + 1 < v->h) {
                const uint8_t *p = v->img + ((size_t)y * v->w + x) * 3, *q = p + (size_t)v->w * 3;
                const float u = fx - x, w = fy - y;
                const float a = (1 - u) * (1 - w), b = u * (1 - w), c = (1 - u) * w, e = u * w;
                s = 0.3f * (a * p[0] + b * p[3] + c * q[0] + e * q[3]) + 0.6f * (a * p[1] + b * p[4] + c * q[1] + e * q[4]) +
                    0.1f * (a * p[2] + b * p[5] + c * q[2] + e * q[5]);
            }
            out[j * PATCH_N + i] = s;
            mean += s;
        }
    mean /= PATCH_N * PATCH_N;
    for (int i = 0; i < PATCH_N * PATCH_N; ++i) { out[i] -= mean; var += out[i] * out[i]; }
    if (var < PATCH_N * PATCH_N * 4.0f) return 0;
    var = 1.0f / sqrtf(var);
    for (int i = 0; i < PATCH_N * PATCH_N; ++i) out[i] *= var;
    return 1;
}

float detector_search(const Detector *d, int eye, const float *patch, float size, float *lon, float *lat,
                      float lon_lo, float lon_hi, float lat_range) {
    const float px = d->main[eye].k;
    float best = -1.0f, bx = *lon, by = *lat, cur[PATCH_N * PATCH_N];
    float step = fmaxf(px, size * 0.08f);
    const float x0 = *lon, y0 = *lat;
    for (int pass = 0; pass < 2; ++pass) {
        float cx = pass ? bx : x0, cy = pass ? by : y0;
        float l = pass ? -step : lon_lo, h = pass ? step : lon_hi, r = pass ? step : lat_range;
        float s = pass ? step / 3.0f : step;
        int ny = (int)(r / s), nx = (int)((h - l) / s);
        for (int j = -ny; j <= ny; ++j)
            for (int i = 0; i <= nx; ++i) {
                float x = cx + l + i * s, y = cy + j * s, c = 0.0f;
                if (!detector_patch(d, eye, x, y, size, cur)) continue;
                for (int k = 0; k < PATCH_N * PATCH_N; ++k) c += cur[k] * patch[k];
                if (c > best) { best = c; bx = x; by = y; }
            }
    }
    /* Peak of a parabola through the best position and its horizontal neighbours. */
    float side[2] = {-1.0f, -1.0f};
    const float s = step / 3.0f;
    for (int e = 0; e < 2; ++e)
        if (best > 0.0f && detector_patch(d, eye, bx + (e ? s : -s), by, size, cur)) {
            side[e] = 0.0f;
            for (int k = 0; k < PATCH_N * PATCH_N; ++k) side[e] += cur[k] * patch[k];
        }
    const float curve = side[0] + side[1] - 2.0f * best;
    if (side[0] > 0.0f && side[1] > 0.0f && curve < -1e-6f)
        bx += s * clampf(0.5f * (side[0] - side[1]) / curve, -1.0f, 1.0f);
    *lon = bx;
    *lat = by;
    return best;
}

Detector *detector_create(void) {
    Detector *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->tiles = malloc(sizeof(Tile) * MAX_TILES);
    if (!d->tiles) { free(d); return NULL; }
    return d;
}

void detector_free(Detector *d) {
    if (!d) return;
    for (int e = 0; e < 2; ++e) { free(d->main[e].img); free(d->coarse[e].img); }
    for (int i = 0; i < 4; ++i) { free(d->polar[i].img); free(d->polar[i].map); }
    for (int i = 0; i < 64; ++i) fb_aligned_free(d->scratch[i]);
    free(d->xt);
    free(d->tiles);
    free(d);
}
