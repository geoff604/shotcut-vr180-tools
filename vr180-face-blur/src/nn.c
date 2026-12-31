/*
 * nn.c - YuNet face detector and SFace face recognizer (MIT License)
 *
 * Purpose-built inference: both networks consist only of 3x3, depthwise 3x3 and
 * 1x1 convolutions, so each block is streamed row by row through a three-row ring
 * buffer. Working sets stay inside L2 and nothing is allocated per call.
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
    Conv stem;                            /* 3x3x3 -> 16, stride 2, as a 27-input pointwise */
    Conv pw[YN_BLOCKS], dw[YN_BLOCKS];
    Conv hpw[YN_HEADS], hdw[YN_HEADS];
    float *mem;
};

static Conv read_pw(Arena *a, const float **s, int ic, int oc) {
    Conv c = {ic, oc, take(a, (size_t)ic * oc), take(a, oc), NULL};
    pack_pointwise(*s, oc, ic, c.w);
    *s += (size_t)ic * oc;
    memcpy(c.b, *s, sizeof(float) * oc);
    *s += oc;
    return c;
}

static Conv read_dw(Arena *a, const float **s, int ch) {
    Conv c = {ch, ch, take(a, (size_t)ch * 9), take(a, ch), NULL};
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
    n->stem = read_pw(&a, &s, 27, 16);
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

/* First layer: gather 3x3x3 patches (stride 2, zero padding), convolve, ReLU. */
static void stem_row(const FbKernels *K, const FbYunet *n, const uint8_t *img, ptrdiff_t stride,
                     int w, int h, int y, float *patch, float *out) {
    int ow = w / 2;
    /* The kernel is stored [channel][3][3] and the network expects B,G,R order. */
    for (int ky = 0; ky < 3; ++ky) {
        int sy = 2 * y + ky - 1;
        const uint8_t *row = (sy >= 0 && sy < h) ? img + sy * stride : NULL;
        for (int x = 0; x < ow; ++x) {
            float *p = patch + x * 27 + ky * 3;
            for (int kx = 0; kx < 3; ++kx) {
                int sx = 2 * x + kx - 1;
                if (row && sx >= 0 && sx < w) {
                    const uint8_t *q = row + sx * 3;
                    p[kx] = q[2]; p[9 + kx] = q[1]; p[18 + kx] = q[0];
                } else {
                    p[kx] = p[9 + kx] = p[18 + kx] = 0.0f;
                }
            }
        }
    }
    K->pointwise(patch, ow, 27, 16, n->stem.w, n->stem.b, out);
    K->activate(out, ow, 16, NULL);
}

typedef struct StemSrc { const FbYunet *n; const uint8_t *img; ptrdiff_t stride; int w, h; float *patch, *row; } StemSrc;

/* pointwise -> depthwise 3x3 (-> ReLU) (-> 2x2 max pool). in may come from the stem. */
static void dp_block(const FbKernels *K, const float *in, const StemSrc *stem, int w, int h,
                     const Conv *pw, const Conv *dw, int act, int pool, float *out, float *tmp) {
    const int c = pw->oc;
    const size_t rs = (size_t)(w + 2) * c;
    float *ring[3], *zero, *prow[2];
    for (int i = 0; i < 3; ++i) { ring[i] = tmp; tmp += rs; }
    zero = tmp; tmp += rs;
    prow[0] = tmp; tmp += (size_t)w * c;
    prow[1] = tmp;
    memset(zero, 0, rs * sizeof(float));
    for (int i = 0; i < 3; ++i) {
        memset(ring[i], 0, c * sizeof(float));
        memset(ring[i] + (size_t)(w + 1) * c, 0, c * sizeof(float));
    }
    for (int y = -1; y < h; ++y) {
        if (y + 1 < h) {
            const float *src;
            if (stem) {
                stem_row(K, stem->n, stem->img, stem->stride, stem->w, stem->h, y + 1, stem->patch, stem->row);
                src = stem->row;
            } else {
                src = in + (size_t)(y + 1) * w * pw->ic;
            }
            K->pointwise(src, w, pw->ic, c, pw->w, pw->b, ring[(y + 1) % 3] + c);
        }
        if (y < 0) continue;
        const float *r[3] = {y > 0 ? ring[(y + 2) % 3] : zero, ring[y % 3],
                             y + 1 < h ? ring[(y + 1) % 3] : zero};
        float *dst = pool ? prow[y & 1] : out + (size_t)y * w * c;
        K->depthwise(r, w, c, 1, dw->w, dw->b, NULL, act, dst);
        if (pool && (y & 1))
            K->maxpool(prow[0], prow[1], w / 2, c, out + (size_t)(y / 2) * (w / 2) * c);
    }
}

size_t fb_yunet_scratch(int w, int h) {
    size_t px = (size_t)w * h;
    size_t f = px / 16 * 16 * 2      /* s4 */
             + px / 16 * 32 * 2 + px / 16 * 64
             + px / 64 * 64 * 6 + px / 256 * 64 * 6 + px / 1024 * 64 * 6
             + (size_t)(w / 2 + 2) * 64 * 8 + (size_t)w / 2 * (27 + 16) + 4096;
    return f * sizeof(float);
}

static inline float sigmoidf(float x) { return 1.0f / (1.0f + expf(-x)); }

int fb_yunet_run(const FbYunet *n, const uint8_t *img, ptrdiff_t stride, int w, int h,
                 float min_score, FbDet *out, int max, void *scratch) {
    const FbKernels *K = fb_kernels();
    Arena a = {scratch};
    int count = 0;
    float *tmp = take(&a, (size_t)(w / 2 + 2) * 64 * 8);
    StemSrc stem = {n, img, stride, w, h, take(&a, (size_t)w / 2 * 27), take(&a, (size_t)w / 2 * 16)};

    const int w4 = w / 4, h4 = h / 4, w8 = w / 8, h8 = h / 8;
    const int w16 = w / 16, h16 = h / 16, w32 = w / 32, h32 = h / 32;
    float *s0 = take(&a, (size_t)w4 * h4 * 16);
    dp_block(K, NULL, &stem, w / 2, h / 2, &n->pw[0], &n->dw[0], 1, 1, s0, tmp);
    float *s1 = take(&a, (size_t)w4 * h4 * 16), *s2 = take(&a, (size_t)w4 * h4 * 32);
    dp_block(K, s0, NULL, w4, h4, &n->pw[1], &n->dw[1], 1, 0, s1, tmp);
    dp_block(K, s1, NULL, w4, h4, &n->pw[2], &n->dw[2], 1, 0, s2, tmp);
    float *s3 = take(&a, (size_t)w4 * h4 * 32), *s4 = take(&a, (size_t)w8 * h8 * 64);
    dp_block(K, s2, NULL, w4, h4, &n->pw[3], &n->dw[3], 1, 0, s3, tmp);
    dp_block(K, s3, NULL, w4, h4, &n->pw[4], &n->dw[4], 1, 1, s4, tmp);
    /* stride 8 features */
    float *t8 = take(&a, (size_t)w8 * h8 * 64), *p8 = take(&a, (size_t)w8 * h8 * 64);
    dp_block(K, s4, NULL, w8, h8, &n->pw[5], &n->dw[5], 1, 0, t8, tmp);
    dp_block(K, t8, NULL, w8, h8, &n->pw[6], &n->dw[6], 1, 0, p8, tmp);
    /* stride 16: pool p8 but keep it for the feature pyramid */
    float *q = take(&a, (size_t)w16 * h16 * 64), *t16 = take(&a, (size_t)w16 * h16 * 64);
    float *p16 = take(&a, (size_t)w16 * h16 * 64);
    for (int y = 0; y < h16; ++y)
        K->maxpool(p8 + (size_t)(2 * y) * w8 * 64, p8 + (size_t)(2 * y + 1) * w8 * 64, w16, 64,
                   q + (size_t)y * w16 * 64);
    dp_block(K, q, NULL, w16, h16, &n->pw[7], &n->dw[7], 1, 0, t16, tmp);
    dp_block(K, t16, NULL, w16, h16, &n->pw[8], &n->dw[8], 1, 0, p16, tmp);
    float *q32 = take(&a, (size_t)w32 * h32 * 64), *t32 = take(&a, (size_t)w32 * h32 * 64);
    float *p32 = take(&a, (size_t)w32 * h32 * 64), *f32 = take(&a, (size_t)w32 * h32 * 64);
    for (int y = 0; y < h32; ++y)
        K->maxpool(p16 + (size_t)(2 * y) * w16 * 64, p16 + (size_t)(2 * y + 1) * w16 * 64, w32, 64,
                   q32 + (size_t)y * w32 * 64);
    dp_block(K, q32, NULL, w32, h32, &n->pw[9], &n->dw[9], 1, 0, t32, tmp);
    dp_block(K, t32, NULL, w32, h32, &n->pw[10], &n->dw[10], 1, 0, p32, tmp);
    /* top-down pyramid */
    dp_block(K, p32, NULL, w32, h32, &n->pw[11], &n->dw[11], 1, 0, f32, tmp);
    for (int y = 0; y < h16; ++y)
        K->add_upsampled(f32 + (size_t)(y / 2) * w32 * 64, w16, 64, p16 + (size_t)y * w16 * 64);
    float *f16 = q, *f8 = t8;
    dp_block(K, p16, NULL, w16, h16, &n->pw[12], &n->dw[12], 1, 0, f16, tmp);
    for (int y = 0; y < h8; ++y)
        K->add_upsampled(f16 + (size_t)(y / 2) * w16 * 64, w8, 64, p8 + (size_t)y * w8 * 64);
    dp_block(K, p8, NULL, w8, h8, &n->pw[13], &n->dw[13], 1, 0, f8, tmp);

    const float *feat[3] = {f8, f16, f32};
    float *head = s4; /* no longer needed; large enough for every level */
    for (int l = 0; l < 3; ++l) {
        const int st = 8 << l, gw = w / st, gh = h / st;
        dp_block(K, feat[l], NULL, gw, gh, &n->hpw[l], &n->hdw[l], 0, 0, head, tmp);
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

enum { SF_BLOCKS = 13 };
static const int kSfOut[SF_BLOCKS]    = {64, 128, 128, 256, 256, 512, 512, 512, 512, 512, 512, 1024, 1024};
static const int kSfStride[SF_BLOCKS] = {1, 2, 1, 2, 1, 2, 1, 1, 1, 1, 1, 2, 1};

struct FbSface {
    float sub, mul;
    Conv stem, dw[SF_BLOCKS], pw[SF_BLOCKS], fc;
    float *mem;
};

typedef struct SfRead { const float *f; const int8_t *q; Arena a; float *tmp; } SfRead;

static Conv sf_conv(SfRead *r, int ic, int oc, int depthwise, int prelu) {
    int per = depthwise ? 9 : ic;
    Conv c = {ic, oc, take(&r->a, (size_t)per * oc), take(&r->a, oc), NULL};
    const float *scale = r->f;
    for (int o = 0; o < oc; ++o)
        for (int i = 0; i < per; ++i) r->tmp[(size_t)o * per + i] = scale[o] * r->q[(size_t)o * per + i];
    if (depthwise) pack_depthwise(r->tmp, oc, c.w);
    else           pack_pointwise(r->tmp, oc, per, c.w);
    memcpy(c.b, r->f + oc, sizeof(float) * oc);
    r->f += 2 * oc;
    r->q += (size_t)per * oc;
    if (prelu) {
        c.slope = take(&r->a, oc);
        memcpy(c.slope, r->f, sizeof(float) * oc);
        r->f += oc;
    }
    return c;
}

FbSface *fb_sface_create(void) {
    uint32_t cnt[2];
    if (fb_sface_end - fb_sface_data < 16 || memcmp(fb_sface_data, "FBWSFA01", 8) != 0) return NULL;
    memcpy(cnt, fb_sface_data + 8, sizeof cnt);
    if ((size_t)(fb_sface_end - fb_sface_data) != 16 + (size_t)cnt[0] * 4 + cnt[1]) return NULL;
    FbSface *n = calloc(1, sizeof *n);
    if (!n) return NULL;
    n->mem = fb_aligned_alloc(((size_t)cnt[0] + cnt[1]) * 4 + 256 * 64);
    SfRead r = {(const float *)(const void *)(fb_sface_data + 16),
                (const int8_t *)fb_sface_data + 16 + (size_t)cnt[0] * 4, {n->mem},
                malloc(sizeof(float) * 50176 * 128)};
    if (!n->mem || !r.tmp) { free(r.tmp); fb_sface_free(n); return NULL; }
    n->sub = *r.f++;
    n->mul = *r.f++;
    int c = 32;
    n->stem = sf_conv(&r, 27, 32, 0, 1);
    for (int i = 0; i < SF_BLOCKS; ++i) {
        n->dw[i] = sf_conv(&r, c, c, 1, 1);
        n->pw[i] = sf_conv(&r, c, kSfOut[i], 0, 1);
        c = kSfOut[i];
    }
    n->fc = sf_conv(&r, 50176, 128, 0, 0);
    free(r.tmp);
    return n;
}

void fb_sface_free(FbSface *n) {
    if (!n) return;
    fb_aligned_free(n->mem);
    free(n);
}

size_t fb_sface_scratch(void) {
    return sizeof(float) * ((size_t)114 * 114 * 64 * 2 + 112 * 27 + 114 * 1024 + 4096);
}

void fb_sface_run(const FbSface *n, const uint8_t *rgb, float out[FB_EMBED_DIM], void *scratch) {
    const FbKernels *K = fb_kernels();
    Arena a = {scratch};
    /* Every map carries a one-pixel zero border so depthwise rows need no special cases. */
    float *cur = take(&a, (size_t)114 * 114 * 64), *next = take(&a, (size_t)114 * 114 * 64);
    float *patch = take(&a, 112 * 27), *row = take(&a, (size_t)114 * 1024);
    int s = 112, c = 32;

    memset(cur, 0, sizeof(float) * 114 * 114 * 32);
    for (int y = 0; y < 112; ++y) {
        for (int ky = 0; ky < 3; ++ky) {
            int sy = y + ky - 1;
            for (int x = 0; x < 112; ++x)
                for (int kx = 0; kx < 3; ++kx) {
                    int sx = x + kx - 1;
                    int in = sy >= 0 && sy < 112 && sx >= 0 && sx < 112;
                    const uint8_t *q = rgb + (sy * 112 + sx) * 3;
                    for (int ch = 0; ch < 3; ++ch)
                        patch[x * 27 + ch * 9 + ky * 3 + kx] = in ? (q[ch] - n->sub) * n->mul : 0.0f;
                }
        }
        float *d = cur + ((size_t)(y + 1) * 114 + 1) * 32;
        K->pointwise(patch, 112, 27, 32, n->stem.w, n->stem.b, d);
        K->activate(d, 112, 32, n->stem.slope);
    }
    for (int i = 0; i < SF_BLOCKS; ++i) {
        const int st = kSfStride[i], os = s / st, oc = kSfOut[i];
        const size_t rs = (size_t)(s + 2) * c, ors = (size_t)(os + 2) * oc;
        memset(next, 0, sizeof(float) * ors * (os + 2));
        for (int y = 0; y < os; ++y) {
            const float *r0 = cur + (size_t)(y * st) * rs;
            const float *r[3] = {r0, r0 + rs, r0 + 2 * rs};
            K->depthwise(r, os, c, st, n->dw[i].w, n->dw[i].b, n->dw[i].slope, 1, row);
            float *d = next + (size_t)(y + 1) * ors + oc;
            K->pointwise(row, os, c, oc, n->pw[i].w, n->pw[i].b, d);
            K->activate(d, os, oc, n->pw[i].slope);
        }
        float *t = cur; cur = next; next = t;
        s = os;
        c = oc;
    }
    for (int y = 0; y < 7; ++y)
        memcpy(next + (size_t)y * 7 * 1024, cur + ((size_t)(y + 1) * 9 + 1) * 1024, sizeof(float) * 7 * 1024);
    K->pointwise(next, 1, 50176, 128, n->fc.w, n->fc.b, out);
    float norm = 0.0f;
    for (int i = 0; i < FB_EMBED_DIM; ++i) norm += out[i] * out[i];
    norm = norm > 0.0f ? 1.0f / sqrtf(norm) : 0.0f;
    for (int i = 0; i < FB_EMBED_DIM; ++i) out[i] *= norm;
}
