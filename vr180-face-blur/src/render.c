/*
 * render.c - irreversible, stereo-consistent blur and the setup overlay (MIT License)
 *
 * Each face is reduced to a GRID x GRID patch in its tangent plane, Gaussian
 * blurred there, and drawn back through a smooth mask. The cost therefore does not
 * depend on the blur radius or the resolution of the video, and the fine detail is
 * discarded rather than spread out. For 3D video both eyes share one blurred patch,
 * placed at the depth of the face, so the blur never flickers between the eyes.
 */
#include "internal.h"
#include "kernels.h"
#include <stdlib.h>
#include <string.h>

enum { GRID = 48, UP = 4, TEX = GRID * UP, ROWS = 8, MAX_BLUR = FB_MAX_FACES + 8, NODE = 4 };

typedef struct EyeJob {             /* one face in one eye */
    int x0, x1, y0, y1;             /* covered rectangle, eye pixels */
    float lon, lat, sl, cl;
    int cxp, cyp;                   /* centre pixel, anchors the dither pattern */
    float *s, *c;                   /* per-column tables */
    float offset[4];
} EyeJob;

struct Renderer {
    float (*patch)[2][GRID * GRID * 3];
    float (*tex)[TEX * TEX * 4];
    EyeJob job[MAX_BLUR][2];
    float *trig;
    size_t trigcap;
    int cap;
    const Geom *g;
    const FbImage *src, *dst;
    const BlurFace *f;
    int nblur;
    float softness;
    int *bands, nbands, bandcap;
    float *tmp[64];
    int tmpw;
    int failed;
};

/* ---- sampling ------------------------------------------------------------ */

static inline void read_px(const FbImage *im, int x, int y, float *o) {
    const char *row = (const char *)im->base + y * im->stride;
    if (im->depth == 8) {
        const uint8_t *p = (const uint8_t *)row + x * im->ncomp;
        o[0] = p[0]; o[1] = p[1]; o[2] = p[2];
    } else if (im->depth == 16) {
        const uint16_t *p = (const uint16_t *)row + x * im->ncomp;
        o[0] = p[0]; o[1] = p[1]; o[2] = p[2];
    } else {
        const float *p = (const float *)row + x * im->ncomp;
        for (int i = 0; i < 3; ++i) o[i] = p[i] > -16.0f && p[i] < 64.0f ? p[i] : 0.0f;
    }
}

void sample_patch(const FbImage *img, const Geom *g, int eye, float lon, float lat,
                  const PatchMap *m, int n, float *rgb, float scale) {
    enum { MAXN = 112 / NODE + 1 };
    float nx[MAXN * MAXN], ny[MAXN * MAXN];
    const int nn = n / NODE + 1;
    /* Exact projection at a coarse lattice, linear in between. */
    for (int j = 0; j < nn; ++j)
        for (int i = 0; i < nn; ++i) {
            float a = (float)(i * NODE), b = (float)(j * NODE), lo, la;
            from_local(g, lon, lat, m->u0 + a * m->ui + b * m->uj, m->v0 + a * m->vi + b * m->vj, &lo, &la);
            nx[j * nn + i] = geom_x(g, lo);
            ny[j * nn + i] = geom_y(g, la);
        }
    const float cell = sqrtf(m->ui * m->ui + m->vi * m->vi) / g->ky;    /* source pixels per cell */
    const int ss = clampi((int)ceilf(cell), 1, 4);
    const int bilinear = cell < 1.5f;
    const float k = scale / (float)(bilinear ? 1 : ss * ss), inv = 1.0f / NODE;
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i, rgb += 3) {
            const int nj = j / NODE, ni = i / NODE, b = nj * nn + ni;
            const float *px = nx + b, *py = ny + b;
            float acc[3] = {0, 0, 0}, t[3];
            const int cnt = bilinear ? 1 : ss;
            for (int q = 0; q < cnt; ++q)
                for (int p = 0; p < cnt; ++p) {
                    float fx = (i - ni * NODE + (p + 0.5f) / cnt) * inv, fy = (j - nj * NODE + (q + 0.5f) / cnt) * inv;
                    float x = (px[0] + (px[1] - px[0]) * fx) * (1 - fy) + (px[nn] + (px[nn + 1] - px[nn]) * fx) * fy;
                    float y = (py[0] + (py[1] - py[0]) * fx) * (1 - fy) + (py[nn] + (py[nn + 1] - py[nn]) * fx) * fy;
                    x = clampf(x, 0.0f, (float)(g->w - 1));
                    y = clampf(y, 0.0f, (float)(g->h - 1));
                    if (!bilinear) {
                        read_px(img, g->x0[eye] + (int)(x + 0.5f), (int)(y + 0.5f), t);
                        for (int c = 0; c < 3; ++c) acc[c] += t[c];
                    } else {
                        int ix = (int)x, iy = (int)y;
                        int jx = ix + 1 < g->w ? ix + 1 : ix, jy = iy + 1 < g->h ? iy + 1 : iy;
                        float ax = x - ix, ay = y - iy;
                        const float w[4] = {(1 - ax) * (1 - ay), ax * (1 - ay), (1 - ax) * ay, ax * ay};
                        const int xs[4] = {ix, jx, ix, jx}, ys[4] = {iy, iy, jy, jy};
                        for (int z = 0; z < 4; ++z) {
                            read_px(img, g->x0[eye] + xs[z], ys[z], t);
                            for (int c = 0; c < 3; ++c) acc[c] += t[c] * w[z];
                        }
                    }
                }
            for (int c = 0; c < 3; ++c) rgb[c] = acc[c] * k;
        }
}

/* ---- blurred texture ------------------------------------------------------ */

static void gauss_1d(const float *in, float *out, int stride, int lines, int lstride, float sigma) {
    float k[GRID + 1];
    int r = clampi((int)ceilf(3.0f * sigma), 1, GRID);
    float sum = 0.0f;
    for (int i = 0; i <= r; ++i) {
        k[i] = expf(-0.5f * (float)(i * i) / (sigma * sigma));
        sum += i ? 2.0f * k[i] : k[i];
    }
    for (int i = 0; i <= r; ++i) k[i] /= sum;
    for (int l = 0; l < lines; ++l)
        for (int c = 0; c < 3; ++c) {
            const float *p = in + (size_t)l * lstride + c;
            float line[3 * GRID], *mid = line + GRID;
            for (int i = 0; i < 3 * GRID; ++i) line[i] = p[(size_t)clampi(i - GRID, 0, GRID - 1) * stride];
            for (int i = 0; i < GRID; ++i) {
                float s = mid[i] * k[0];
                for (int j = 1; j <= r; ++j) s += k[j] * (mid[i - j] + mid[i + j]);
                out[(size_t)l * lstride + c + (size_t)i * stride] = s;
            }
        }
}

/* Cubic B-spline enlargement: smooth to the second derivative, so no grid is visible. */
static void upsample(const float *in, float *out) {
    float w[UP][4];
    static const int kOff = UP / 2;
    float mid[GRID * TEX * 3];
    for (int p = 0; p < UP; ++p) {
        float t = (p + 0.5f) / UP, u = 1.0f - t;
        w[p][0] = u * u * u / 6.0f;
        w[p][1] = (3 * t * t * t - 6 * t * t + 4) / 6.0f;
        w[p][2] = (3 * u * u * u - 6 * u * u + 4) / 6.0f;
        w[p][3] = t * t * t / 6.0f;
    }
    for (int j = 0; j < GRID; ++j)
        for (int x = 0; x < TEX; ++x) {
            int q = x + UP - kOff, b = q / UP - 2, p = q % UP;
            for (int c = 0; c < 3; ++c) {
                float s = 0.0f;
                for (int i = 0; i < 4; ++i) s += w[p][i] * in[(j * GRID + clampi(b + i, 0, GRID - 1)) * 3 + c];
                mid[(j * TEX + x) * 3 + c] = s;
            }
        }
    for (int y = 0; y < TEX; ++y) {
        int q = y + UP - kOff, b = q / UP - 2, p = q % UP;
        for (int x = 0; x < TEX; ++x, out += 4) {
            for (int c = 0; c < 3; ++c) {
                float s = 0.0f;
                for (int i = 0; i < 4; ++i) s += w[p][i] * mid[(clampi(b + i, 0, GRID - 1) * TEX + x) * 3 + c];
                out[c] = s;
            }
            out[3] = 0.0f;
        }
    }
}

static float outer_radius(const Renderer *r) { return 1.0f + r->softness; }

static void sample_task(void *arg, int i, int thread) {
    (void)thread;
    Renderer *r = arg;
    const int fi = i / r->g->eyes, e = i % r->g->eyes;
    const BlurFace *f = &r->f[fi];
    const Geom *g = r->g;
    EyeJob *j = &r->job[fi][e];
    const float R = outer_radius(r), cr = cosf(f->roll), sr = sinf(f->roll);

    const float da = 2.0f * R * f->a / GRID, db = 2.0f * R * f->b / GRID;
    PatchMap m = {-R * f->a * cr + R * f->b * sr, R * f->a * sr + R * f->b * cr,
                  da * cr, -db * sr, -da * sr, -db * cr};
    sample_patch(r->src, g, e, j->lon, f->lat, &m, GRID, r->patch[fi][e], 1.0f);
    for (int x = 0, n = j->x1 - j->x0; x < n; ++x) {
        float dl = geom_lon(g, (float)(j->x0 + x)) - j->lon;
        j->s[x] = g->sphere ? sinf(dl) : dl;
        j->c[x] = g->sphere ? cosf(dl) : 1.0f;
    }
}

static void blur_task(void *arg, int i, int thread) {
    (void)thread;
    Renderer *r = arg;
    const BlurFace *f = &r->f[i];
    const float R = outer_radius(r);
    const int eyes = r->g->eyes;
    float (*p)[GRID * GRID * 3] = r->patch[i];
    float mean[2][3] = {{0}}, tmp[GRID * GRID * 3];
    int cnt = 0;
    memset(r->job[i][0].offset, 0, sizeof r->job[i][0].offset);
    memset(r->job[i][1].offset, 0, sizeof r->job[i][1].offset);
    if (eyes == 2) {
        for (int y = 0; y < GRID; ++y)
            for (int x = 0; x < GRID; ++x) {
                float u = (2 * x + 1 - GRID) * R / GRID, v = (2 * y + 1 - GRID) * R / GRID;
                if (u * u + v * v > 1.0f) continue;
                ++cnt;
                for (int c = 0; c < 3; ++c) {
                    mean[0][c] += p[0][(y * GRID + x) * 3 + c];
                    mean[1][c] += p[1][(y * GRID + x) * 3 + c];
                }
            }
        for (int c = 0; c < 3 && cnt; ++c) {    /* keep each camera's own exposure and tint */
            float d = 0.5f * (mean[0][c] - mean[1][c]) / cnt;
            r->job[i][0].offset[c] = d;
            r->job[i][1].offset[c] = -d;
        }
        for (int k = 0; k < GRID * GRID * 3; ++k) p[0][k] = 0.5f * (p[0][k] + p[1][k]);
    }
    gauss_1d(p[0], tmp, 3, GRID, GRID * 3, f->sigma * GRID / (2.0f * R * f->a));
    gauss_1d(tmp, p[0], GRID * 3, GRID, 3, f->sigma * GRID / (2.0f * R * f->b));
    upsample(p[0], r->tex[i]);
}

/* ---- compositing ----------------------------------------------------------- */

static void row_mask(const Renderer *r, int fi, int e, float outer, float grow, int y, FbMask *m) {
    const BlurFace *f = &r->f[fi];
    const Geom *g = r->g;
    const EyeJob *j = &r->job[fi][e];
    const float lat = geom_lat(g, (float)y);
    if (g->sphere) {
        float s = sinf(lat), c = cosf(lat);
        m->us = c; m->v0 = s * j->cl; m->vc = c * j->sl;
        m->d0 = 1.0f + s * j->sl; m->dc = c * j->cl;
    } else {
        m->us = 1.0f; m->v0 = lat - f->lat; m->vc = 0.0f; m->d0 = 2.0f; m->dc = 0.0f;
    }
    const float cr = cosf(f->roll), sr = sinf(f->roll), a = f->a * grow, b = f->b * grow;
    m->pu = cr / a; m->pv = -sr / a;
    m->qu = sr / b; m->qv = cr / b;
    m->outer2 = outer * outer;
    m->inv = 1.0f / (outer * outer - 1.0f);
    m->alpha = f->alpha;
    m->ts = TEX / (2.0f * outer_radius(r));
    m->to = 0.5f * TEX - 0.5f;
}

static const uint8_t kBayer[8][8] = {
    {0, 32, 8, 40, 2, 34, 10, 42}, {48, 16, 56, 24, 50, 18, 58, 26}, {12, 44, 4, 36, 14, 46, 6, 38},
    {60, 28, 52, 20, 62, 30, 54, 22}, {3, 35, 11, 43, 1, 33, 9, 41}, {51, 19, 59, 27, 49, 17, 57, 25},
    {15, 47, 7, 39, 13, 45, 5, 37}, {63, 31, 55, 23, 61, 29, 53, 21}};

static void band_task(void *arg, int i, int thread) {
    Renderer *r = arg;
    const FbKernels *K = fb_kernels();
    const Geom *g = r->g;
    const int by = r->bands[i] * ROWS;
    const int pw = (g->w + 31) & ~15;
    if (!r->tmp[thread]) {
        r->tmp[thread] = fb_aligned_alloc(sizeof(float) * 5 * pw);
        if (!r->tmp[thread]) { r->failed = 1; return; }
    }
    float *u = r->tmp[thread], *v = u + pw, *a = v + pw, *cs = a + pw, *cc = cs + pw;
    /* Faces are blended in order within each band, so overlaps are deterministic. */
    for (int fi = 0; fi < r->nblur; ++fi)
        for (int e = 0; e < g->eyes; ++e) {
            const EyeJob *j = &r->job[fi][e];
            const int n = j->x1 - j->x0;
            if (n <= 0 || by + ROWS <= j->y0 || by >= j->y1) continue;
            for (int y = by < j->y0 ? j->y0 : by; y < by + ROWS && y < j->y1; ++y) {
                FbMask m;
                row_mask(r, fi, e, outer_radius(r), 1.0f, y, &m);
                if (!K->mask(j->s, j->c, n, &m, u, v, a)) continue;
                for (int k = 0; k < r->f[fi].ncut; ++k) {
                    const int ci = r->f[fi].cut[k];
                    const float lon = r->job[ci][e].lon;
                    row_mask(r, ci, e, 1.15f, 1.0f, y, &m);
                    for (int x = 0; x < n; ++x) {
                        float dl = geom_lon(g, (float)(j->x0 + x)) - lon;
                        cs[x] = g->sphere ? sinf(dl) : dl;
                        cc[x] = g->sphere ? cosf(dl) : 1.0f;
                    }
                    K->cut(cs, cc, n, &m, a);
                }
                char *px = (char *)r->dst->base + y * r->dst->stride +
                           (ptrdiff_t)(g->x0[e] + j->x0) * r->dst->ncomp * (r->dst->depth / 8);
                const int nc = r->dst->ncomp;
                if (r->dst->depth == 8) {
                    float d[8];
                    for (int x = 0; x < 8; ++x)
                        d[x] = (kBayer[(y - j->cyp) & 7][(x + j->x0 - j->cxp) & 7] + 0.5f) / 64.0f;
                    K->blend_u8((uint8_t *)px, n, nc, u, v, a, r->tex[fi], TEX, j->offset, d);
                } else if (r->dst->depth == 16) {
                    K->blend_u16((uint16_t *)(void *)px, n, nc, u, v, a, r->tex[fi], TEX, j->offset);
                } else {
                    K->blend_f32((float *)(void *)px, n, nc, u, v, a, r->tex[fi], TEX, j->offset);
                }
            }
        }
}

int renderer_blur(Renderer *r, const Geom *g, const FbImage *src, const FbImage *dst,
                  const BlurFace *faces, int nblur, float softness, FbThreads *th) {
    if (nblur <= 0) return 0;
    if (nblur > MAX_BLUR) nblur = MAX_BLUR;
    if (nblur > r->cap) {
        int cap = nblur + 8;
        fb_aligned_free(r->patch);
        fb_aligned_free(r->tex);
        r->patch = fb_aligned_alloc(sizeof *r->patch * cap);
        r->tex = fb_aligned_alloc(sizeof *r->tex * cap);
        r->cap = r->patch && r->tex ? cap : 0;
        if (!r->cap) return -1;
    }
    r->g = g; r->src = src; r->dst = dst; r->f = faces;
    r->nblur = nblur; r->softness = softness; r->failed = 0;
    if (r->tmpw != g->w) {
        for (int i = 0; i < 64; ++i) { fb_aligned_free(r->tmp[i]); r->tmp[i] = NULL; }
        r->tmpw = g->w;
    }

    const int nb = (g->h + ROWS - 1) / ROWS;
    if (nb > r->bandcap) {
        free(r->bands);
        r->bands = malloc(sizeof(int) * nb);
        r->bandcap = r->bands ? nb : 0;
        if (!r->bands) return -1;
    }
    memset(r->bands, 0, sizeof(int) * nb);

    int last = nblur;               /* also set up the kept faces that cut into blurred ones */
    for (int i = 0; i < nblur; ++i)
        for (int k = 0; k < faces[i].ncut; ++k)
            if (faces[i].cut[k] >= last) last = faces[i].cut[k] + 1;
    if (last > MAX_BLUR) last = MAX_BLUR;
    size_t need = 0;
    for (int i = 0; i < last; ++i) {
        const BlurFace *f = &faces[i];
        float rad = fmaxf(f->a, f->b) * outer_radius(r), ang = g->sphere ? 2.0f * atanf(0.5f * rad) : rad, dl = ang;
        if (g->sphere)
            dl = fabsf(f->lat) + ang > 0.5f * FB_PI - 0.02f ? FB_PI
               : asinf(clampf(sinf(fminf(ang, 1.57f)) / cosf(f->lat), 0.0f, 1.0f));
        for (int e = 0; e < g->eyes; ++e) {
            EyeJob *j = &r->job[i][e];
            j->lon = eye_lon(g, f->lon, f->disp, e);
            j->lat = f->lat;
            j->sl = sinf(f->lat);
            j->cl = cosf(f->lat);
            j->cxp = (int)floorf(geom_x(g, j->lon));
            j->cyp = (int)floorf(geom_y(g, f->lat));
            j->x0 = clampi((int)floorf(geom_x(g, j->lon - dl)), 0, g->w);
            j->x1 = clampi((int)ceilf(geom_x(g, j->lon + dl)) + 1, 0, g->w);
            j->y0 = clampi((int)floorf(geom_y(g, f->lat + ang)), 0, g->h);
            j->y1 = clampi((int)ceilf(geom_y(g, f->lat - ang)) + 1, 0, g->h);
            if (i >= nblur) continue;
            if (j->x1 > j->x0) {
                need += 2 * (size_t)((j->x1 - j->x0 + 31) & ~15);
                for (int b = j->y0 / ROWS; b * ROWS < j->y1; ++b) r->bands[b] = 1;
            }
        }
    }
    if (need > r->trigcap) {
        fb_aligned_free(r->trig);
        r->trig = fb_aligned_alloc(need * sizeof(float));
        r->trigcap = r->trig ? need : 0;
        if (!r->trig) return -1;
    }
    float *t = r->trig;
    for (int i = 0; i < nblur; ++i)
        for (int e = 0; e < g->eyes; ++e) {
            EyeJob *j = &r->job[i][e];
            if (j->x1 <= j->x0) continue;
            size_t n = (size_t)((j->x1 - j->x0 + 31) & ~15);
            j->s = t; j->c = t + n;
            memset(t, 0, 2 * n * sizeof(float));
            t += 2 * n;
        }
    r->nbands = 0;
    for (int b = 0; b < nb; ++b)
        if (r->bands[b]) r->bands[r->nbands++] = b;

    th->run(th, sample_task, r, nblur * g->eyes);
    th->run(th, blur_task, r, nblur);
    th->run(th, band_task, r, r->nbands);
    return r->failed ? -1 : 0;
}

Renderer *renderer_create(void) { return calloc(1, sizeof(Renderer)); }

void renderer_free(Renderer *r) {
    if (!r) return;
    fb_aligned_free(r->patch);
    fb_aligned_free(r->tex);
    fb_aligned_free(r->trig);
    for (int i = 0; i < 64; ++i) fb_aligned_free(r->tmp[i]);
    free(r->bands);
    free(r);
}

/* ---- setup overlay ---------------------------------------------------------- */

static void fill_rect(const Geom *g, const FbImage *im, int eye, int x0, int y0, int x1, int y1, FbColor c) {
    const float col[3] = {c.r, c.g, c.b};
    x0 = clampi(x0, 0, g->w); x1 = clampi(x1, 0, g->w);
    y0 = clampi(y0, 0, g->h); y1 = clampi(y1, 0, g->h);
    for (int y = y0; y < y1; ++y) {
        char *row = (char *)im->base + y * im->stride;
        for (int x = x0 + g->x0[eye]; x < x1 + g->x0[eye]; ++x)
            for (int k = 0; k < 3; ++k) {
                if (im->depth == 8)       ((uint8_t *)row)[x * im->ncomp + k] = (uint8_t)(col[k] * 255.0f + 0.5f);
                else if (im->depth == 16) ((uint16_t *)(void *)row)[x * im->ncomp + k] = (uint16_t)(col[k] * 65535.0f + 0.5f);
                else                      ((float *)(void *)row)[x * im->ncomp + k] = col[k];
            }
    }
}

void draw_ring(const Geom *g, const FbImage *dst, float lon, float lat, float disp,
               float a, float b, float roll, FbColor c) {
    const float cr = cosf(roll), sr = sinf(roll);
    const int t = 1 + g->h / 700;
    const int n = clampi((int)(8.0f * fmaxf(a, b) / g->ky / t), 48, 2000);
    for (int e = 0; e < g->eyes; ++e)
        for (int i = 0; i < n; ++i) {
            float w = 2.0f * FB_PI * i / n, p = a * cosf(w), q = b * sinf(w), lo, la;
            from_local(g, eye_lon(g, lon, disp, e), lat, p * cr + q * sr, -p * sr + q * cr, &lo, &la);
            int x = (int)lrintf(geom_x(g, lo)), y = (int)lrintf(geom_y(g, la));
            fill_rect(g, dst, e, x - t, y - t, x + t, y + t, c);
        }
}

/* 5x7 letters, one byte per column, bit 0 at the top */
static const uint8_t *glyph(char c) {
    static const uint8_t digits[10][5] = {
        {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00}, {0x42, 0x61, 0x51, 0x49, 0x46},
        {0x21, 0x41, 0x45, 0x4B, 0x31}, {0x18, 0x14, 0x12, 0x7F, 0x10}, {0x27, 0x45, 0x45, 0x45, 0x39},
        {0x3C, 0x4A, 0x49, 0x49, 0x30}, {0x01, 0x71, 0x09, 0x05, 0x03}, {0x36, 0x49, 0x49, 0x49, 0x36},
        {0x06, 0x49, 0x49, 0x29, 0x1E}};
    static const uint8_t letters[26][5] = {
        {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36}, {0x3E, 0x41, 0x41, 0x41, 0x22},
        {0x7F, 0x41, 0x41, 0x22, 0x1C}, {0x7F, 0x49, 0x49, 0x49, 0x41}, {0x7F, 0x09, 0x09, 0x09, 0x01},
        {0x3E, 0x41, 0x49, 0x49, 0x7A}, {0x7F, 0x08, 0x08, 0x08, 0x7F}, {0x00, 0x41, 0x7F, 0x41, 0x00},
        {0x20, 0x40, 0x41, 0x3F, 0x01}, {0x7F, 0x08, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40},
        {0x7F, 0x02, 0x0C, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F}, {0x3E, 0x41, 0x41, 0x41, 0x3E},
        {0x7F, 0x09, 0x09, 0x09, 0x06}, {0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 0x09, 0x19, 0x29, 0x46},
        {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01}, {0x3F, 0x40, 0x40, 0x40, 0x3F},
        {0x1F, 0x20, 0x40, 0x20, 0x1F}, {0x3F, 0x40, 0x38, 0x40, 0x3F}, {0x63, 0x14, 0x08, 0x14, 0x63},
        {0x07, 0x08, 0x70, 0x08, 0x07}, {0x61, 0x51, 0x49, 0x45, 0x43}};
    static const uint8_t question[5] = {0x02, 0x01, 0x51, 0x09, 0x06}, dash[5] = {8, 8, 8, 8, 8}, none[5] = {0};
    if (c >= '0' && c <= '9') return digits[c - '0'];
    if (c >= 'A' && c <= 'Z') return letters[c - 'A'];
    return c == '?' ? question : (c == '-' ? dash : none);
}

void draw_label(const Geom *g, const FbImage *dst, float lon, float lat, float disp,
                float size, const char *text, FbColor c) {
    const int n = (int)strlen(text), s = clampi((int)(size / g->ky / 7.0f + 0.5f), 1, 200);
    const int w = (6 * n - 1) * s, h = 7 * s;
    const FbColor black = {0, 0, 0};
    for (int e = 0; e < g->eyes; ++e) {
        int x0 = (int)lrintf(geom_x(g, eye_lon(g, lon, disp, e))) - w / 2;
        int y0 = clampi((int)lrintf(geom_y(g, lat)) - h - 2 * s, 2 * s, g->h - h - 2 * s);
        fill_rect(g, dst, e, x0 - 2 * s, y0 - 2 * s, x0 + w + 2 * s, y0 + h + 2 * s, black);
        for (int i = 0; i < n; ++i) {
            const uint8_t *q = glyph(text[i]);
            for (int cx = 0; cx < 5; ++cx)
                for (int cy = 0; cy < 7; ++cy)
                    if (q[cx] >> cy & 1)
                        fill_rect(g, dst, e, x0 + (6 * i + cx) * s, y0 + cy * s, x0 + (6 * i + cx + 1) * s,
                                  y0 + (cy + 1) * s, c);
        }
    }
}
