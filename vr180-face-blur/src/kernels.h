/* kernels.h - SIMD inner loops, built once per instruction set (MIT License) */
#ifndef FB_KERNELS_H
#define FB_KERNELS_H
#include <stddef.h>
#include <stdint.h>

/* All feature maps are NHWC float with a channel count that is a multiple of 16. */
struct FbMask;
typedef struct FbKernels {
    const char *name;
    /* 1x1 convolution of n pixels. w: panels of 16 outputs, each [ic][16]. */
    void (*pointwise)(const float *in, int n, int ic, int oc, const float *w,
                      const float *bias, float *out);
    /* Same with int8 weights and a scale per output. tmp holds ic * 16 floats. */
    void (*pointwise_q8)(const float *in, int n, int ic, int oc, const int8_t *w, const float *scale,
                         const float *bias, float *out, float *tmp);
    /* 3x3 convolution of n pixels from interleaved RGB rows; r[i] point left of the first centre. */
    void (*conv3)(const float *const r[3], int n, int stride, int oc, const float *w,
                  const float *bias, float *out);
    /* 3x3 depthwise row. r[i] point at the pixel left of the first centre pixel.
       w: [9][c]. slope: PReLU slopes, or NULL for ReLU, act = 0 for no activation. */
    void (*depthwise)(const float *const r[3], int n, int c, int stride, const float *w,
                      const float *bias, const float *slope, int act, float *out);
    void (*activate)(float *x, int n, int c, const float *slope);
    /* 2x2 max pool of two rows into n output pixels. */
    void (*maxpool)(const float *r0, const float *r1, int n, int c, float *out);
    /* out += in, where in has half the horizontal resolution (nearest upsample). */
    void (*add_upsampled)(const float *in, int n_out, int c, float *out);

    /* Blur rendering: see render.c. mask fills texture coordinates and coverage for n
       pixels and returns 0 when all coverage is zero. cut multiplies a by 1 - coverage. */
    int  (*mask)(const float *s, const float *c, int n, const struct FbMask *m, float *u, float *v, float *a);
    void (*cut)(const float *s, const float *c, int n, const struct FbMask *m, float *a);
    void (*blend_u8)(uint8_t *px, int n, int ncomp, const float *u, const float *v, const float *a,
                     const float *tex, int tw, const float *offset, const float *dither);
    void (*blend_u16)(uint16_t *px, int n, int ncomp, const float *u, const float *v, const float *a,
                      const float *tex, int tw, const float *offset);
    void (*blend_f32)(float *px, int n, int ncomp, const float *u, const float *v, const float *a,
                      const float *tex, int tw, const float *offset);
} FbKernels;

/* Per-row coefficients. s, c: sin and cos of the longitude difference per column. */
typedef struct FbMask {
    float us, v0, vc, d0, dc;       /* u = us*s*f, v = (v0 - vc*c)*f, f = 2/(d0 + dc*c) */
    float pu, pv, qu, qv;           /* ellipse space: p = pu*u + pv*v, q = qu*u + qv*v */
    float outer2, inv;              /* feather: t = (outer2 - r2) * inv */
    float alpha, ts, to;            /* opacity; texture coordinate = p*ts + to */
} FbMask;

extern const FbKernels fb_kernels_base;
extern const FbKernels fb_kernels_avx2;
const FbKernels *fb_kernels(void); /* best set for this CPU; FB_FORCE_BASE=1 overrides */
#endif
