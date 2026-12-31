/* kernels.inc - included by kernels_base.c and kernels_avx2.c (MIT License) */
#include <string.h>
#include "kernels.h"

#ifdef FB_AVX2
  #define VW 8
  typedef float vf __attribute__((vector_size(32), aligned(4), may_alias));
  #define SPLAT(x) ((vf)_mm256_set1_ps(x))
#else
  #define VW 4
  typedef float vf __attribute__((vector_size(16), aligned(4), may_alias));
  #define SPLAT(x) ((vf){(x), (x), (x), (x)})
#endif
#define NV (16 / VW)   /* vectors per 16-channel panel */
#define LOAD(p) (*(const vf *)(p))
#define STORE(p, v) (*(vf *)(p) = (v))
#define INL static inline __attribute__((always_inline))

INL vf vmax(vf a, vf b) {
#ifdef FB_AVX2
    return (vf)_mm256_max_ps((__m256)a, (__m256)b);
#else
    typedef int32_t vi __attribute__((vector_size(16)));
    vi m = a > b;
    return (vf)(((vi)a & m) | ((vi)b & ~m));
#endif
}

INL void pw_block(const float *in, int m, int ic, int oc, const float *w, const float *b, float *out) {
    vf a[FB_MR][NV];
#pragma GCC unroll 8
    for (int k = 0; k < m; ++k)
#pragma GCC unroll 4
        for (int v = 0; v < NV; ++v) a[k][v] = LOAD(b + v * VW);
    for (int i = 0; i < ic; ++i, w += 16) {
        vf wv[NV];
#pragma GCC unroll 4
        for (int v = 0; v < NV; ++v) wv[v] = LOAD(w + v * VW);
#pragma GCC unroll 8
        for (int k = 0; k < m; ++k) {
            vf x = SPLAT(in[k * ic + i]);
#pragma GCC unroll 4
            for (int v = 0; v < NV; ++v) a[k][v] += x * wv[v];
        }
    }
#pragma GCC unroll 8
    for (int k = 0; k < m; ++k)
#pragma GCC unroll 4
        for (int v = 0; v < NV; ++v) STORE(out + k * oc + v * VW, a[k][v]);
}

static void k_pointwise(const float *in, int n, int ic, int oc, const float *w,
                        const float *bias, float *out) {
    int x = 0;
    for (; x + FB_MR <= n; x += FB_MR)
        for (int p = 0; p < oc; p += 16)
            pw_block(in + x * ic, FB_MR, ic, oc, w + p * ic, bias + p, out + x * oc + p);
    for (; x < n; ++x)
        for (int p = 0; p < oc; p += 16)
            pw_block(in + x * ic, 1, ic, oc, w + p * ic, bias + p, out + x * oc + p);
}

INL vf act_v(vf v, const float *slope, int act) {
    const vf z = SPLAT(0.0f);
    if (!act) return v;
    if (!slope) return vmax(v, z);
    vf pos = vmax(v, z);
    return pos + (v - pos) * LOAD(slope);
}

INL void dw_body(const float *const r[3], int n, int c, int stride, const float *w,
                 const float *bias, const float *slope, int act, float *out) {
    for (int x = 0; x < n; ++x, out += c) {
        const float *a = r[0] + (ptrdiff_t)x * stride * c;
        const float *b = r[1] + (ptrdiff_t)x * stride * c;
        const float *d = r[2] + (ptrdiff_t)x * stride * c;
        for (int k = 0; k < c; k += VW) {
            vf s = LOAD(bias + k);
            s += LOAD(a + k) * LOAD(w + k);
            s += LOAD(a + c + k) * LOAD(w + c + k);
            s += LOAD(a + 2 * c + k) * LOAD(w + 2 * c + k);
            s += LOAD(b + k) * LOAD(w + 3 * c + k);
            s += LOAD(b + c + k) * LOAD(w + 4 * c + k);
            s += LOAD(b + 2 * c + k) * LOAD(w + 5 * c + k);
            s += LOAD(d + k) * LOAD(w + 6 * c + k);
            s += LOAD(d + c + k) * LOAD(w + 7 * c + k);
            s += LOAD(d + 2 * c + k) * LOAD(w + 8 * c + k);
            STORE(out + k, act_v(s, slope ? slope + k : NULL, act));
        }
    }
}

static void k_depthwise(const float *const r[3], int n, int c, int stride, const float *w,
                        const float *bias, const float *slope, int act, float *out) {
    if (!act)       dw_body(r, n, c, stride, w, bias, NULL, 0, out);
    else if (slope) dw_body(r, n, c, stride, w, bias, slope, 1, out);
    else            dw_body(r, n, c, stride, w, bias, NULL, 1, out);
}

static void k_activate(float *x, int n, int c, const float *slope) {
    for (int i = 0; i < n; ++i, x += c)
        for (int k = 0; k < c; k += VW)
            STORE(x + k, act_v(LOAD(x + k), slope ? slope + k : NULL, 1));
}

static void k_maxpool(const float *r0, const float *r1, int n, int c, float *out) {
    for (int x = 0; x < n; ++x, r0 += 2 * c, r1 += 2 * c, out += c)
        for (int k = 0; k < c; k += VW)
            STORE(out + k, vmax(vmax(LOAD(r0 + k), LOAD(r0 + c + k)),
                                vmax(LOAD(r1 + k), LOAD(r1 + c + k))));
}

static void k_add_upsampled(const float *in, int n_out, int c, float *out) {
    for (int x = 0; x < n_out; ++x, out += c) {
        const float *p = in + (ptrdiff_t)(x >> 1) * c;
        for (int k = 0; k < c; k += VW) STORE(out + k, LOAD(out + k) + LOAD(p + k));
    }
}

/* ---- blur rendering ---- */
INL vf clamp01(vf x) {
    const vf z = SPLAT(0.0f), o = SPLAT(1.0f);
    return o - vmax(o - vmax(x, z), z);
}

INL vf mask_core(vf s, vf c, const FbMask *m, vf *p, vf *q) {
    vf f = SPLAT(2.0f) / vmax(SPLAT(m->d0) + SPLAT(m->dc) * c, SPLAT(1e-3f));
    vf u = SPLAT(m->us) * s * f, v = (SPLAT(m->v0) - SPLAT(m->vc) * c) * f;
    *p = SPLAT(m->pu) * u + SPLAT(m->pv) * v;
    *q = SPLAT(m->qu) * u + SPLAT(m->qv) * v;
    vf t = clamp01((SPLAT(m->outer2) - *p * *p - *q * *q) * SPLAT(m->inv));
    return t * t * (SPLAT(3.0f) - t - t);
}

/* Arrays are padded to a multiple of VW by the caller. */
static int k_mask(const float *s, const float *c, int n, const FbMask *m, float *u, float *v, float *a) {
    vf any = SPLAT(0.0f);
    float sum = 0.0f;
    for (int x = 0; x < n; x += VW) {
        vf p, q, t = mask_core(LOAD(s + x), LOAD(c + x), m, &p, &q) * SPLAT(m->alpha);
        any += t;
        STORE(a + x, t);
        STORE(u + x, p * SPLAT(m->ts) + SPLAT(m->to));
        STORE(v + x, SPLAT(m->to) - q * SPLAT(m->ts));
    }
    for (int i = 0; i < VW; ++i) sum += any[i];
    return sum > 0.0f;
}

static void k_cut(const float *s, const float *c, int n, const FbMask *m, float *a) {
    for (int x = 0; x < n; x += VW) {
        vf p, q, t = mask_core(LOAD(s + x), LOAD(c + x), m, &p, &q) * SPLAT(m->alpha);
        STORE(a + x, LOAD(a + x) * (SPLAT(1.0f) - t));
    }
}

typedef float v4 __attribute__((vector_size(16), aligned(4), may_alias));
typedef int32_t v4i __attribute__((vector_size(16)));

INL v4 splat4(float x) { return (v4){x, x, x, x}; }

/* Bilinear lookup in a tw x tw RGBA texture whose edge is never reached by covered pixels. */
INL v4 tex_fetch(const float *tex, int tw, float u, float v) {
    const float hi = (float)(tw - 2);
    u = u > 0.0f ? (u < hi ? u : hi) : 0.0f;
    v = v > 0.0f ? (v < hi ? v : hi) : 0.0f;
    int iu = (int)u, iv = (int)v;
    v4 fu = splat4(u - (float)iu), fv = splat4(v - (float)iv);
    const float *p = tex + ((size_t)iv * tw + iu) * 4, *q = p + (size_t)tw * 4;
    v4 a = *(const v4 *)p, b = *(const v4 *)(p + 4), c = *(const v4 *)q, d = *(const v4 *)(q + 4);
    a += (b - a) * fu;
    c += (d - c) * fu;
    return a + (c - a) * fv;
}

static void k_blend_u8(uint8_t *px, int n, int nc, const float *u, const float *v, const float *a,
                       const float *tex, int tw, const float *offset, const float *dither) {
    const v4 off = *(const v4 *)offset;
    for (int x = 0; x < n; ++x, px += nc) {
        if (a[x] <= 0.0f) continue;
        v4 t = tex_fetch(tex, tw, u[x], v[x]) + off;
        v4 o = {px[0], px[1], px[2], 0.0f};
        v4 r = o + (t - o) * splat4(a[x]) + splat4(dither[x & 7]);
        v4i i = __builtin_convertvector(r, v4i);
        for (int k = 0; k < 3; ++k) px[k] = (uint8_t)(i[k] < 0 ? 0 : (i[k] > 255 ? 255 : i[k]));
    }
}

static void k_blend_u16(uint16_t *px, int n, int nc, const float *u, const float *v, const float *a,
                        const float *tex, int tw, const float *offset) {
    const v4 off = *(const v4 *)offset + splat4(0.5f);
    for (int x = 0; x < n; ++x, px += nc) {
        if (a[x] <= 0.0f) continue;
        v4 t = tex_fetch(tex, tw, u[x], v[x]) + off;
        v4 o = {px[0], px[1], px[2], 0.0f};
        v4i i = __builtin_convertvector(o + (t - o) * splat4(a[x]), v4i);
        for (int k = 0; k < 3; ++k) px[k] = (uint16_t)(i[k] < 0 ? 0 : (i[k] > 65535 ? 65535 : i[k]));
    }
}

static void k_blend_f32(float *px, int n, int nc, const float *u, const float *v, const float *a,
                        const float *tex, int tw, const float *offset) {
    const v4 off = *(const v4 *)offset;
    for (int x = 0; x < n; ++x, px += nc) {
        if (a[x] <= 0.0f) continue;
        v4 t = tex_fetch(tex, tw, u[x], v[x]) + off;
        for (int k = 0; k < 3; ++k) {
            /* At full coverage the source value must not survive, even if it is NaN or Inf. */
            px[k] = a[x] >= 1.0f || !(px[k] > -1e6f && px[k] < 1e6f) ? t[k] : px[k] + (t[k] - px[k]) * a[x];
        }
    }
}
