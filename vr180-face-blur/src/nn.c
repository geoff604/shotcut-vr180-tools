/*
 * nn.c - YuNet face detector and SFace face recognizer (MIT License)
 *
 * Purpose-built inference: both networks consist only of 3x3, depthwise 3x3 and
 * 1x1 convolutions, so each block is streamed row by row through a three-row ring
 * buffer, and consecutive blocks pull rows from each other. Intermediate maps are
 * never stored, working sets stay inside L2, and nothing is allocated per call.
 */
#include "nn.h"
#include "kernels.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#include <malloc.h>
#endif

extern const uint8_t fb_yunet_data[], fb_yunet_end[], fb_sface_data[], fb_sface_end[];

void *fb_aligned_alloc(size_t bytes) {
    bytes = (bytes + 63) & ~(size_t)63;
#if defined(_WIN32)
    return _aligned_malloc(bytes, 64);
#else
    void *p = NULL;
    return posix_memalign(&p, 64, bytes) ? NULL : p;
#endif
}

void fb_aligned_free(void *p) {
#if defined(_WIN32)
    _aligned_free(p);
#else
    free(p);
#endif
}

typedef struct Conv {   /* packed weights + bias (+ PReLU slopes) */
    int ic, oc;
    float *w, *b, *slope;
    const int8_t *q;                    /* SFace pointwise: int8 weights, used in place, */
    const float *scale;                 /* and their scales */
} Conv;

typedef struct Arena { float *p; } Arena;

static float *take(Arena *a, size_t n) {
    float *r = a->p;
    a->p += (n + 15) & ~(size_t)15;
    return r;
}

/* [oc][ic] -> panels of 16 outputs */
static void pack_pointwise(const float *src, int oc, int ic, float *dst) {
    for (int p = 0; p < oc; p += 16)
        for (int i = 0; i < ic; ++i)
            for (int k = 0; k < 16; ++k) *dst++ = src[(size_t)(p + k) * ic + i];
}

/* [oc][channel][ky][kx] with input channels in the given order -> panels, taps [ky][kx][RGB] */
static void pack_conv3(const float *src, int oc, const int order[3], float *dst) {
    for (int p = 0; p < oc; p += 16)
        for (int t = 0; t < 9; ++t)
            for (int c = 0; c < 3; ++c)
                for (int k = 0; k < 16; ++k) *dst++ = src[(size_t)(p + k) * 27 + order[c] * 9 + t];
}

/* [c][9] -> [9][c] */
static void pack_depthwise(const float *src, int c, float *dst) {
    for (int t = 0; t < 9; ++t)
        for (int k = 0; k < c; ++k) *dst++ = src[k * 9 + t];
}

/* ------------------------------------------------------------------ YuNet */

enum { YN_BLOCKS = 14, YN_HEADS = 3 };
static const int kYnIn[YN_BLOCKS]  = {16, 16, 16, 32, 32, 64, 64, 64, 64, 64, 64, 64, 64, 64};
static const int kYnOut[YN_BLOCKS] = {16, 16, 32, 32, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64};

struct FbYunet {
    Conv stem;                            /* 3x3x3 -> 16, stride 2 */
    Conv pw[YN_BLOCKS], dw[YN_BLOCKS];
    Conv hpw[YN_HEADS], hdw[YN_HEADS];
    float *mem;
};

static Conv read_pw(Arena *a, const float **s, int ic, int oc) {
    Conv c = {ic, oc, take(a, (size_t)ic * oc), take(a, oc), NULL, NULL, NULL};
    pack_pointwise(*s, oc, ic, c.w);
    *s += (size_t)ic * oc;
    memcpy(c.b, *s, sizeof(float) * oc);
    *s += oc;
    return c;
}

static Conv read_dw(Arena *a, const float **s, int ch) {
    Conv c = {ch, ch, take(a, (size_t)ch * 9), take(a, ch), NULL, NULL, NULL};
    pack_depthwise(*s, ch, c.w);
    *s += (size_t)ch * 9;
    memcpy(c.b, *s, sizeof(float) * ch);
    *s += ch;
    return c;
}

FbYunet *fb_yunet_create(void) {
    size_t bytes = (size_t)(fb_yunet_end - fb_yunet_data);
    if (bytes < 8 || memcmp(fb_yunet_data, "FBWYUN01", 8) != 0) return NULL;
    FbYunet *n = calloc(1, sizeof *n);
    if (!n) return NULL;
    n->mem = fb_aligned_alloc(bytes + 128 * 64);
    if (!n->mem) { free(n); return NULL; }
    Arena a = {n->mem};
    const float *s = (const float *)(const void *)(fb_yunet_data + 8);
    static const int kBgr[3] = {2, 1, 0};           /* the network expects B,G,R input */
    const float *stem = s;
    n->stem = read_pw(&a, &s, 27, 16);
    pack_conv3(stem, 16, kBgr, n->stem.w);
    for (int i = 0; i < YN_BLOCKS; ++i) {
        n->pw[i] = read_pw(&a, &s, kYnIn[i], kYnOut[i]);
        n->dw[i] = read_dw(&a, &s, kYnOut[i]);
    }
    for (int i = 0; i < YN_HEADS; ++i) {
        n->hpw[i] = read_pw(&a, &s, 64, 16);
        n->hdw[i] = read_dw(&a, &s, 16);
    }
    if ((const uint8_t *)s != fb_yunet_end) { fb_yunet_free(n); return NULL; }
    return n;
}

void fb_yunet_free(FbYunet *n) {
    if (!n) return;
    fb_aligned_free(n->mem);
    free(n);
}

/* One link of a chain: (source) -> pointwise -> depthwise 3x3 (-> ReLU) (-> 2x2 max pool).
 * Rows are produced in order, on demand of the next link. */
typedef struct Link {
    const Conv *pw, *dw;
    int w, h, act, pool;            /* size before pooling */
    struct Link *prev;              /* row source: previous link, or */
    const float *in;                /* a stored map, or */
    const struct Stem *stem;        /* the image */
    float *ring[3], *zero, *row, *prow[2];
    int have;                       /* pointwise rows computed so far */
} Link;

typedef struct Stem { const FbYunet *n; const uint8_t *img; ptrdiff_t stride; int w, h; float *rows[3]; int at[3]; } Stem;

/* 8-bit RGB row -> float, with one zero pixel at each end. Consecutive rows share one. */
static const float *stem_input(Stem *s, int y) {
    float *o = s->rows[(y + 3) % 3] ;
    if (s->at[(y + 3) % 3] == y) return o;
    s->at[(y + 3) % 3] = y;
    const int n = s->w * 3;
    if (y < 0 || y >= s->h) {
        memset(o, 0, sizeof(float) * (n + 6));
        return o;
    }
    const uint8_t *p = s->img + y * s->stride;
    o[0] = o[1] = o[2] = o[n + 3] = o[n + 4] = o[n + 5] = 0.0f;
    for (int i = 0; i < n; ++i) o[i + 3] = p[i];
    return o;
}

static void link_row(const FbKernels *K, Link *l, int y, float *out);

static const float *source_row(const FbKernels *K, Link *l, int y) {
    if (l->in) return l->in + (size_t)y * l->w * l->pw->ic;
    if (l->prev) {
        link_row(K, l->prev, y, l->row);
    } else {
        Stem *s = (Stem *)l->stem;
        const float *r[3];
        for (int i = 0; i < 3; ++i) r[i] = stem_input(s, 2 * y - 1 + i);
        K->conv3(r, l->w, 2, 16, s->n->stem.w, s->n->stem.b, l->row);
        K->activate(l->row, l->w, 16, NULL);
    }
    return l->row;
}

static void link_dw(const FbKernels *K, Link *l, int y, float *out) {
    const int c = l->pw->oc, w = l->w, h = l->h;
    for (; l->have <= y + 1 && l->have < h; ++l->have)
        K->pointwise(source_row(K, l, l->have), w, l->pw->ic, c, l->pw->w, l->pw->b, l->ring[l->have % 3] + c);
    const float *r[3] = {y > 0 ? l->ring[(y + 2) % 3] : l->zero, l->ring[y % 3],
                         y + 1 < h ? l->ring[(y + 1) % 3] : l->zero};
    K->depthwise(r, w, c, 1, l->dw->w, l->dw->b, NULL, l->act, out);
}

static void link_row(const FbKernels *K, Link *l, int y, float *out) {
    if (!l->pool) { link_dw(K, l, y, out); return; }
    link_dw(K, l, 2 * y, l->prow[0]);
    link_dw(K, l, 2 * y + 1, l->prow[1]);
    K->maxpool(l->prow[0], l->prow[1], l->w / 2, l->pw->oc, out);
}

static Link *link_init(Link *l, Arena *a, const Conv *pw, const Conv *dw, int w, int h, int act, int pool) {
    const int c = pw->oc;
    memset(l, 0, sizeof *l);
    l->pw = pw; l->dw = dw; l->w = w; l->h = h; l->act = act; l->pool = pool;
    for (int i = 0; i < 4; ++i) {
        float *r = take(a, (size_t)(w + 2) * c);
        memset(r, 0, sizeof(float) * c);
        memset(r + (size_t)(w + 1) * c, 0, sizeof(float) * c);
        if (i < 3) l->ring[i] = r; else l->zero = r;
    }
    memset(l->zero, 0, sizeof(float) * (w + 2) * c);
    l->row = take(a, (size_t)w * pw->ic);
    if (pool) for (int i = 0; i < 2; ++i) l->prow[i] = take(a, (size_t)w * c);
    return l;
}

/* Runs the chain ending in l and stores its output map. */
static void link_run(const FbKernels *K, Link *l, float *out) {
    const int h = l->pool ? l->h / 2 : l->h;
    const size_t rs = (size_t)(l->pool ? l->w / 2 : l->w) * l->pw->oc;
    for (int y = 0; y < h; ++y) link_row(K, l, y, out + (size_t)y * rs);
}

/* Stored map -> n linked blocks starting at network block b -> stored map. */
static void run_blocks(const FbKernels *K, const FbYunet *net, Arena a, int b, int n, const float *in, int w, int h, float *out) {
    Link l[2];
    for (int i = 0; i < n; ++i) {
        link_init(&l[i], &a, &net->pw[b + i], &net->dw[b + i], w, h, 1, 0);
        if (i) l[i].prev = &l[i - 1]; else l[i].in = in;
    }
    link_run(K, &l[n - 1], out);
}

size_t fb_yunet_scratch(int w, int h) {
    const size_t px = (size_t)w * h;
    return sizeof(float) * (px / 64 * 64 * 2 + px / 256 * 64 * 3 + px / 1024 * 64 * 3 + px / 64 * 16 + (size_t)w * 9 + 64 +
                            (size_t)(w / 2 + 2) * 16 * 7 + (size_t)(w / 4 + 2) * (16 * 5 + 32 * 5 + 32 * 5 + 64 * 7) +
                            (size_t)(w / 8 + 2) * 64 * 10 + 2048);
}

static inline float sigmoidf(float x) { return 1.0f / (1.0f + expf(-x)); }

int fb_yunet_run(const FbYunet *n, const uint8_t *img, ptrdiff_t stride, int w, int h,
                 float min_score, FbDet *out, int max, void *scratch) {
    const FbKernels *K = fb_kernels();
    Arena a = {scratch};
    int count = 0;
    const int w8 = w / 8, h8 = h / 8, w16 = w / 16, h16 = h / 16, w32 = w / 32, h32 = h / 32;
    float *p8 = take(&a, (size_t)w8 * h8 * 64), *f8 = take(&a, (size_t)w8 * h8 * 64);
    float *p16 = take(&a, (size_t)w16 * h16 * 64), *f16 = take(&a, (size_t)w16 * h16 * 64);
    float *q16 = take(&a, (size_t)w16 * h16 * 64);
    float *p32 = take(&a, (size_t)w32 * h32 * 64), *f32 = take(&a, (size_t)w32 * h32 * 64);
    float *q32 = take(&a, (size_t)w32 * h32 * 64);
    float *head = take(&a, (size_t)w8 * h8 * 16);

    {   /* image to stride 8 in one pass */
        Arena t = a;
        Stem stem = {n, img, stride, w, h, {0}, {-9, -9, -9}};
        for (int i = 0; i < 3; ++i) stem.rows[i] = take(&t, (size_t)w * 3 + 6);
        Link l[7];
        for (int i = 0; i < 7; ++i) {
            const int d = i == 0 ? 2 : (i < 5 ? 4 : 8);
            link_init(&l[i], &t, &n->pw[i], &n->dw[i], w / d, h / d, 1, i == 0 || i == 4);
            if (i) l[i].prev = &l[i - 1]; else l[i].stem = &stem;
        }
        link_run(K, &l[6], p8);
    }
    for (int y = 0; y < h16; ++y)
        K->maxpool(p8 + (size_t)(2 * y) * w8 * 64, p8 + (size_t)(2 * y + 1) * w8 * 64, w16, 64,
                   q16 + (size_t)y * w16 * 64);
    run_blocks(K, n, a, 7, 2, q16, w16, h16, p16);
    for (int y = 0; y < h32; ++y)
        K->maxpool(p16 + (size_t)(2 * y) * w16 * 64, p16 + (size_t)(2 * y + 1) * w16 * 64, w32, 64,
                   q32 + (size_t)y * w32 * 64);
    run_blocks(K, n, a, 9, 2, q32, w32, h32, p32);
    /* top-down feature pyramid */
    run_blocks(K, n, a, 11, 1, p32, w32, h32, f32);
    for (int y = 0; y < h16; ++y)
        K->add_upsampled(f32 + (size_t)(y / 2) * w32 * 64, w16, 64, p16 + (size_t)y * w16 * 64);
    run_blocks(K, n, a, 12, 1, p16, w16, h16, f16);
    for (int y = 0; y < h8; ++y)
        K->add_upsampled(f16 + (size_t)(y / 2) * w16 * 64, w8, 64, p8 + (size_t)y * w8 * 64);
    run_blocks(K, n, a, 13, 1, p8, w8, h8, f8);

    const float *feat[3] = {f8, f16, f32};
    for (int l = 0; l < 3; ++l) {
        const int st = 8 << l, gw = w / st, gh = h / st;
        Arena t = a;
        Link hl;
        link_init(&hl, &t, &n->hpw[l], &n->hdw[l], gw, gh, 0, 0)->in = feat[l];
        link_run(K, &hl, head);
        const float *p = head;
        /* score = sqrt(sig(cls) * sig(obj)) can only pass if both logits are large enough */
        float t2 = min_score * min_score;
        float logit = t2 < 1.0f ? logf(t2 / (1.0f - t2)) : 1e9f;
        for (int y = 0; y < gh; ++y)
            for (int x = 0; x < gw; ++x, p += 16) {
                if (p[0] < logit || p[5] < logit) continue;
                float s = sqrtf(sigmoidf(p[0]) * sigmoidf(p[5]));
                if (s < min_score || count >= max) continue;
                FbDet *d = &out[count++];
                float cx = (x + p[1]) * st, cy = (y + p[2]) * st;
                d->w = expf(p[3]) * st;
                d->h = expf(p[4]) * st;
                d->x = cx - d->w * 0.5f;
                d->y = cy - d->h * 0.5f;
                for (int k = 0; k < 5; ++k) {
                    d->kp[k][0] = (x + p[6 + 2 * k]) * st;
                    d->kp[k][1] = (y + p[7 + 2 * k]) * st;
                }
                d->score = s;
            }
    }
    return count;
}

/* ------------------------------------------------------------------ SFace */

enum { SF_BLOCKS = 13, SF_ROWS = 6 };     /* the first SF_ROWS blocks are streamed by rows */
static const int kSfOut[SF_BLOCKS]    = {64, 128, 128, 256, 256, 512, 512, 512, 512, 512, 512, 1024, 1024};
static const int kSfStride[SF_BLOCKS] = {1, 2, 1, 2, 1, 2, 1, 1, 1, 1, 1, 2, 1};

struct FbSface {
    float sub, mul;
    Conv stem, dw[SF_BLOCKS], pw[SF_BLOCKS], fc;
    float *mem;
};

typedef struct SfRead { const float *f; const int8_t *q; Arena a; } SfRead;

static float *copy_floats(SfRead *r, int n) {
    float *d = take(&r->a, n);
    memcpy(d, r->f, sizeof(float) * n);
    r->f += n;
    return d;
}

/* taps = 9: depthwise, 27: first layer (both expanded to float); otherwise pointwise. */
static Conv sf_conv(SfRead *r, int ic, int oc, int taps, int prelu) {
    static const int kRgb[3] = {0, 1, 2};
    Conv c = {ic, oc, NULL, NULL, NULL, r->q, copy_floats(r, oc)};
    c.b = copy_floats(r, oc);
    if (taps) {
        float t[27 * 1024];
        for (int o = 0; o < oc; ++o)
            for (int i = 0; i < taps; ++i) t[o * taps + i] = c.scale[o] * r->q[o * taps + i];
        c.w = take(&r->a, (size_t)taps * oc);
        if (taps == 9) pack_depthwise(t, oc, c.w);
        else           pack_conv3(t, oc, kRgb, c.w);
    }
    r->q += (size_t)(taps ? taps : ic) * oc;
    if (prelu) c.slope = copy_floats(r, oc);
    return c;
}

FbSface *fb_sface_create(void) {
    uint32_t cnt[2];
    if (fb_sface_end - fb_sface_data < 16 || memcmp(fb_sface_data, "FBWSFA02", 8) != 0) return NULL;
    memcpy(cnt, fb_sface_data + 8, sizeof cnt);
    if ((size_t)(fb_sface_end - fb_sface_data) != 16 + (size_t)cnt[0] * 4 + cnt[1]) return NULL;
    FbSface *n = calloc(1, sizeof *n);
    if (!n) return NULL;
    n->mem = fb_aligned_alloc(((size_t)cnt[0] + 9 * 8192) * sizeof(float) + 256 * 64);
    if (!n->mem) { free(n); return NULL; }
    SfRead r = {(const float *)(const void *)(fb_sface_data + 16),
                (const int8_t *)fb_sface_data + 16 + (size_t)cnt[0] * 4, {n->mem}};
    n->sub = *r.f++;
    n->mul = *r.f++;
    int c = 32;
    n->stem = sf_conv(&r, 3, 32, 27, 1);
    for (int i = 0; i < SF_BLOCKS; ++i) {
        n->dw[i] = sf_conv(&r, c, c, 9, 1);
        n->pw[i] = sf_conv(&r, c, kSfOut[i], 0, 1);
        c = kSfOut[i];
    }
    n->fc = sf_conv(&r, 50176, 128, 0, 0);
    return n;
}

void fb_sface_free(FbSface *n) {
    if (!n) return;
    fb_aligned_free(n->mem);
    free(n);
}

/* depthwise -> PReLU -> pointwise -> PReLU, pulling input rows from the previous link */
typedef struct SfLink {
    const Conv *dw, *pw;
    int s, stride, have;            /* input size; input rows received */
    struct SfLink *prev;
    float *ring[3], *tmp, *panel;   /* rows with a zero pixel at each end */
} SfLink;

typedef struct SfStem { const FbSface *n; const uint8_t *rgb; float *rows[3]; int at[3]; } SfStem;

size_t fb_sface_scratch(void) {
    size_t f = 3 * (112 * 3 + 6 + 16) + 2 * 14 * 14 * 512 + 1024 * 16 + 64;
    int s = 112, c = 32;
    for (int i = 0; i < SF_BLOCKS; ++i) {
        f += (size_t)4 * ((s + 2) * c + 16);
        s /= kSfStride[i];
        c = kSfOut[i];
    }
    return f * sizeof(float);
}

static void sf_stem_row(const FbKernels *K, SfStem *s, int y, float *out) {
    const float *r[3];
    for (int i = 0; i < 3; ++i) {
        const int sy = y - 1 + i, k = (sy + 3) % 3;
        float *o = s->rows[k];
        r[i] = o;
        if (s->at[k] == sy) continue;
        s->at[k] = sy;
        memset(o, 0, sizeof(float) * (112 * 3 + 6));
        if (sy < 0 || sy >= 112) continue;
        for (int x = 0; x < 112 * 3; ++x) o[x + 3] = (s->rgb[sy * 112 * 3 + x] - s->n->sub) * s->n->mul;
    }
    K->conv3(r, 112, 1, 32, s->n->stem.w, s->n->stem.b, out);
    K->activate(out, 112, 32, s->n->stem.slope);
}

static void sf_row(const FbKernels *K, SfLink *l, SfStem *stem, int y, float *out) {
    const int c = l->dw->oc, os = l->s / l->stride, last = y * l->stride + 1;
    const size_t rs = (size_t)(l->s + 2) * c;
    const float *r[3];
    for (; l->have <= last && l->have <= l->s; ++l->have) {
        float *d = l->ring[l->have % 3];
        if (l->have == l->s) { memset(d, 0, rs * sizeof(float)); continue; }     /* below the map */
        if (l->prev) sf_row(K, l->prev, stem, l->have, d + c);
        else         sf_stem_row(K, stem, l->have, d + c);
    }
    for (int i = 0; i < 3; ++i) r[i] = l->ring[(last - 2 + i + 3) % 3];
    K->depthwise(r, os, c, l->stride, l->dw->w, l->dw->b, l->dw->slope, 1, l->tmp);
    K->pointwise_q8(l->tmp, os, c, l->pw->oc, l->pw->q, l->pw->scale, l->pw->b, out, l->panel);
    K->activate(out, os, l->pw->oc, l->pw->slope);
}

void fb_sface_run(const FbSface *n, const uint8_t *rgb, float out[FB_EMBED_DIM], void *scratch) {
    const FbKernels *K = fb_kernels();
    Arena a = {scratch};
    SfStem stem = {n, rgb, {0}, {-9, -9, -9}};
    SfLink l[SF_ROWS];
    int s = 112, c = 32;
    float *panel = take(&a, 1024 * 16);
    for (int i = 0; i < 3; ++i) stem.rows[i] = take(&a, 112 * 3 + 6);
    for (int i = 0; i < SF_ROWS; ++i) {
        l[i] = (SfLink){&n->dw[i], &n->pw[i], s, kSfStride[i], 0, i ? &l[i - 1] : NULL, {0}, NULL, panel};
        for (int k = 0; k < 3; ++k) {               /* zero: borders, and the row above the map */
            l[i].ring[k] = take(&a, (size_t)(s + 2) * c);
            memset(l[i].ring[k], 0, sizeof(float) * (s + 2) * c);
        }
        l[i].tmp = take(&a, (size_t)(s + 2) * c);
        s /= kSfStride[i];
        c = kSfOut[i];
    }
    float *feat = take(&a, 14 * 14 * 512), *tmp = take(&a, 14 * 14 * 512);
    for (int y = 0; y < s; ++y) sf_row(K, &l[SF_ROWS - 1], &stem, y, feat + y * s * c);
    /* The small, deep maps are done whole, so each weight panel is expanded only once. */
    float *ring[3];
    for (int i = 0; i < 3; ++i) ring[i] = take(&a, 16 * 1024);
    for (int i = SF_ROWS; i < SF_BLOCKS; ++i) {
        const int st = kSfStride[i], os = s / st, oc = kSfOut[i];
        const size_t rs = (size_t)s * c;
        for (int k = 0; k < 3; ++k) memset(ring[k], 0, sizeof(float) * (rs + 2 * c));
        for (int y = 0, have = 0; y < os; ++y) {
            const int last = y * st + 1;
            const float *r[3];
            for (; have <= last; ++have) {
                float *d = ring[have % 3] + c;
                if (have < s) memcpy(d, feat + have * rs, rs * sizeof(float)); else memset(d, 0, rs * sizeof(float));
            }
            for (int k = 0; k < 3; ++k) r[k] = ring[(last - 2 + k + 3) % 3];
            K->depthwise(r, os, c, st, n->dw[i].w, n->dw[i].b, n->dw[i].slope, 1, tmp + (size_t)y * os * c);
        }
        K->pointwise_q8(tmp, os * os, c, oc, n->pw[i].q, n->pw[i].scale, n->pw[i].b, feat, panel);
        K->activate(feat, os * os, oc, n->pw[i].slope);
        s = os;
        c = oc;
    }
    K->pointwise_q8(feat, 1, 50176, 128, n->fc.q, n->fc.scale, n->fc.b, out, panel);
    float norm = 0.0f;
    for (int i = 0; i < FB_EMBED_DIM; ++i) norm += out[i] * out[i];
    norm = norm > 0.0f ? 1.0f / sqrtf(norm) : 0.0f;
    for (int i = 0; i < FB_EMBED_DIM; ++i) out[i] *= norm;
}
