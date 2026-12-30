/*
 * anaglyph_core.h - Shared high-speed stereo anaglyph engine (MIT License)
 *
 * Supports:
 *   - Dubois Red/Cyan (least-squares LCD filter matrices, minimal ghosting)
 *   - Direct Color Red/Cyan, Half-Color Red/Cyan, Mono Red/Cyan
 *   - Classic Pure Red/Blue (Mono grayscale and Color)
 *   - Full SBS (VR180 2:1), Half SBS (squeezed), and Top-Bottom (Over-Under)
 *   - Centered (True Aspect), Zoom Crop (Fill Frame), and Full Frame Stretch
 *   - Fast Q14 integer fixed-point path for 8-bit and 16-bit timelines
 *   - Exact 1:1 sequential read, 2x shift-doubling, and Q16 DDA scaling
 *   - Optional LUT-accelerated Linear-Light Dubois mode
 *
 * Threading note:
 *   Call anaglyph_init_luts() once from the plugin's single-threaded init
 *   action (kOfxActionLoad / f0r_init) before concurrent render calls.
 *   After initialization, all LUT tables are strictly read-only.
 */
#ifndef VR180_ANAGLYPH_CORE_H
#define VR180_ANAGLYPH_CORE_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

enum AnaglyphMode {
    ANAGLYPH_DUBOIS_RC     = 0, /* Least-squares Red/Cyan (lowest ghosting) */
    ANAGLYPH_COLOR_RC      = 1, /* Direct L.r / R.g / R.b (fastest) */
    ANAGLYPH_HALF_COLOR_RC = 2, /* Rec.709 Luma L -> R, R.g, R.b */
    ANAGLYPH_MONO_RC       = 3, /* Rec.709 Luma L -> R, Luma R -> G,B */
    ANAGLYPH_PURE_RB_MONO  = 4, /* Classic pure Red/Blue (grayscale) */
    ANAGLYPH_PURE_RB_COLOR = 5  /* Classic pure Red/Blue (color) */
};

enum StereoInputLayout {
    STEREO_IN_SBS_FULL   = 0, /* Full-width Side-by-Side (VR180 2:1, etc.) */
    STEREO_IN_SBS_HALF   = 1, /* Half-width squeezed Side-by-Side */
    STEREO_IN_TOP_BOTTOM = 2  /* Over-Under / Top-Bottom */
};

enum AnaglyphDisplayLayout {
    DISPLAY_CENTERED_ASPECT = 0, /* True aspect ratio with pillar/letterbox */
    DISPLAY_ZOOM_CROP       = 1, /* Fill frame preserving aspect (VR180 horizon) */
    DISPLAY_STRETCH_FULL    = 2  /* Stretch single eye to fill output frame */
};

typedef struct AnaglyphParams {
    int   enabled;
    int   mode;
    int   inputLayout;
    int   displayLayout;
    int   swapEyes;
    int   linearLight;
    int   convergencePx;
    float brightness;
} AnaglyphParams;

typedef struct AnaglyphGeom {
    int      eyeW;
    int      eyeH;
    int      lx0, ly0;
    int      rx0, ry0;
    int      srcX0, srcY0;
    int      cropW, cropH;
    int      drawX, drawY;
    int      drawW, drawH;
    int      xMode;       /* 1 = 1:1, 2 = 2x double, 0 = Q16 DDA */
    uint32_t xStepQ16;
    int      shL;
    int      shR;
} AnaglyphGeom;

/* Read-only LUTs populated once by anaglyph_init_luts() */
#define ANAGLYPH_LUT_SIZE 4096
static float g_anaglyph_u8_to_lin[256];
static float g_anaglyph_srgb_to_lin[ANAGLYPH_LUT_SIZE];
static float g_anaglyph_lin_to_srgb[ANAGLYPH_LUT_SIZE];
static int   g_anaglyph_luts_ready = 0;

static inline int anaglyph_clamp_i(int v, int hi) {
    if (v < 0) return 0;
    return (v > hi) ? hi : v;
}

static inline float anaglyph_clamp_f(float v) {
    /* Rejects negative values and NaN cleanly under IEEE-754 */
    if (!(v > 0.0f)) return 0.0f;
    return (v < 1.0f) ? v : 1.0f;
}

static inline float anaglyph_srgb_to_linear_exact(float c) {
    c = anaglyph_clamp_f(c);
    return (c <= 0.04045f) ? (c / 12.92f) : powf((c + 0.055f) / 1.055f, 2.4f);
}

static inline float anaglyph_linear_to_srgb_exact(float c) {
    c = anaglyph_clamp_f(c);
    return (c <= 0.0031308f) ? (c * 12.92f) : (1.055f * powf(c, 1.0f / 2.4f) - 0.055f);
}

static inline void anaglyph_init_luts(void) {
    if (g_anaglyph_luts_ready) return;
    for (int i = 0; i < 256; ++i) {
        g_anaglyph_u8_to_lin[i] = anaglyph_srgb_to_linear_exact((float)i / 255.0f);
    }
    for (int i = 0; i < ANAGLYPH_LUT_SIZE; ++i) {
        float x = (float)i / (float)(ANAGLYPH_LUT_SIZE - 1);
        g_anaglyph_srgb_to_lin[i] = anaglyph_srgb_to_linear_exact(x);
        g_anaglyph_lin_to_srgb[i] = anaglyph_linear_to_srgb_exact(x);
    }
    g_anaglyph_luts_ready = 1;
}

static inline float anaglyph_lut_srgb_to_lin(float v) {
    v = anaglyph_clamp_f(v);
    int idx = (int)(v * (float)(ANAGLYPH_LUT_SIZE - 1) + 0.5f);
    return g_anaglyph_srgb_to_lin[idx];
}

static inline float anaglyph_lut_lin_to_srgb(float v) {
    v = anaglyph_clamp_f(v);
    int idx = (int)(v * (float)(ANAGLYPH_LUT_SIZE - 1) + 0.5f);
    return g_anaglyph_lin_to_srgb[idx];
}

/*
 * Dubois Red/Cyan least-squares LCD filter matrices (Q14: round(c * 16384)):
 *   R = ( 0.456100*Lr +  0.500484*Lg +  0.176381*Lb)
 *     + (-0.0434706*Rr - 0.0879388*Rg - 0.00155529*Rb)
 *   G = (-0.0400822*Lr - 0.0378246*Lg - 0.0157589*Lb)
 *     + ( 0.378476*Rr +  0.733640*Rg - 0.0184503*Rb)
 *   B = (-0.0152161*Lr - 0.0205971*Lg - 0.00546856*Lb)
 *     + (-0.0721527*Rr - 0.112961*Rg + 1.226400*Rb)
 *
 * Rec.709 luma (Q14): 3483 + 11718 + 1183 = 16384.
 * Overflow check for u16 (max 65535): max positive intermediate =
 *   20093 * 65535 + 8192 = 1,316,802,947 < INT32_MAX (2,147,483,647).
 */
static inline void anaglyph_mix_float(
    float lr, float lg, float lb,
    float rr, float rg, float rb,
    int mode, int linearLight, float boost,
    float *or_, float *og_, float *ob_
) {
    float r, g, b;

    if (mode == ANAGLYPH_DUBOIS_RC) {
        if (linearLight) {
            lr = anaglyph_lut_srgb_to_lin(lr);
            lg = anaglyph_lut_srgb_to_lin(lg);
            lb = anaglyph_lut_srgb_to_lin(lb);
            rr = anaglyph_lut_srgb_to_lin(rr);
            rg = anaglyph_lut_srgb_to_lin(rg);
            rb = anaglyph_lut_srgb_to_lin(rb);
        }
        r =  0.456100f * lr + 0.500484f * lg + 0.176381f * lb
          -  0.0434706f * rr - 0.0879388f * rg - 0.00155529f * rb;
        g = -0.0400822f * lr - 0.0378246f * lg - 0.0157589f * lb
          +  0.378476f * rr + 0.733640f * rg - 0.0184503f * rb;
        b = -0.0152161f * lr - 0.0205971f * lg - 0.00546856f * lb
          -  0.0721527f * rr - 0.112961f * rg + 1.226400f * rb;
        if (linearLight) {
            r = anaglyph_lut_lin_to_srgb(r);
            g = anaglyph_lut_lin_to_srgb(g);
            b = anaglyph_lut_lin_to_srgb(b);
        }
    } else if (mode == ANAGLYPH_COLOR_RC) {
        r = lr; g = rg; b = rb;
    } else if (mode == ANAGLYPH_HALF_COLOR_RC) {
        r = 0.2126f * lr + 0.7152f * lg + 0.0722f * lb;
        g = rg; b = rb;
    } else if (mode == ANAGLYPH_MONO_RC) {
        float ll = 0.2126f * lr + 0.7152f * lg + 0.0722f * lb;
        float rl = 0.2126f * rr + 0.7152f * rg + 0.0722f * rb;
        r = ll; g = rl; b = rl;
    } else if (mode == ANAGLYPH_PURE_RB_MONO) {
        float ll = 0.2126f * lr + 0.7152f * lg + 0.0722f * lb;
        float rl = 0.2126f * rr + 0.7152f * rg + 0.0722f * rb;
        r = ll; g = 0.0f; b = rl;
    } else { /* ANAGLYPH_PURE_RB_COLOR */
        r = lr; g = 0.0f; b = rb;
    }

    if (boost != 1.0f) {
        r *= boost;
        g *= boost;
        b *= boost;
    }
    *or_ = anaglyph_clamp_f(r);
    *og_ = anaglyph_clamp_f(g);
    *ob_ = anaglyph_clamp_f(b);
}

static inline void anaglyph_mix_int_q14(
    int lr, int lg, int lb,
    int rr, int rg, int rb,
    int mode, int maxVal, int boostQ12,
    int *or_, int *og_, int *ob_
) {
    int r, g, b;

    if (mode == ANAGLYPH_DUBOIS_RC) {
        r = ( 7473 * lr +  8200 * lg +  2890 * lb -  712 * rr - 1441 * rg -   25 * rb + 8192) >> 14;
        g = ( -657 * lr -   620 * lg -   258 * lb + 6201 * rr + 12020 * rg - 302 * rb + 8192) >> 14;
        b = ( -249 * lr -   337 * lg -    90 * lb - 1182 * rr - 1851 * rg + 20093 * rb + 8192) >> 14;
    } else if (mode == ANAGLYPH_COLOR_RC) {
        r = lr; g = rg; b = rb;
    } else if (mode == ANAGLYPH_HALF_COLOR_RC) {
        r = (3483 * lr + 11718 * lg + 1183 * lb + 8192) >> 14;
        g = rg; b = rb;
    } else if (mode == ANAGLYPH_MONO_RC) {
        int ll = (3483 * lr + 11718 * lg + 1183 * lb + 8192) >> 14;
        int rl = (3483 * rr + 11718 * rg + 1183 * rb + 8192) >> 14;
        r = ll; g = rl; b = rl;
    } else if (mode == ANAGLYPH_PURE_RB_MONO) {
        int ll = (3483 * lr + 11718 * lg + 1183 * lb + 8192) >> 14;
        int rl = (3483 * rr + 11718 * rg + 1183 * rb + 8192) >> 14;
        r = ll; g = 0; b = rl;
    } else { /* ANAGLYPH_PURE_RB_COLOR */
        r = lr; g = 0; b = rb;
    }

    r = anaglyph_clamp_i(r, maxVal);
    g = anaglyph_clamp_i(g, maxVal);
    b = anaglyph_clamp_i(b, maxVal);

    if (boostQ12 != 4096) {
        r = anaglyph_clamp_i((int)(((int64_t)r * boostQ12 + 2048) >> 12), maxVal);
        g = anaglyph_clamp_i((int)(((int64_t)g * boostQ12 + 2048) >> 12), maxVal);
        b = anaglyph_clamp_i((int)(((int64_t)b * boostQ12 + 2048) >> 12), maxVal);
    }

    *or_ = r; *og_ = g; *ob_ = b;
}

static inline void anaglyph_compute_geom(
    int srcW, int srcH, int dstW, int dstH,
    const AnaglyphParams *p, AnaglyphGeom *g
) {
    memset(g, 0, sizeof(*g));
    if (srcW < 2) srcW = 2;
    if (srcH < 2) srcH = 2;
    if (dstW < 1) dstW = 1;
    if (dstH < 1) dstH = 1;

    if (p->inputLayout == STEREO_IN_TOP_BOTTOM) {
        g->eyeW = srcW;
        g->eyeH = srcH / 2;
        g->lx0 = 0; g->ly0 = 0;
        g->rx0 = 0; g->ry0 = g->eyeH;
    } else {
        g->eyeW = srcW / 2;
        g->eyeH = srcH;
        g->lx0 = 0;       g->ly0 = 0;
        g->rx0 = g->eyeW; g->ry0 = 0;
    }

    if (p->swapEyes) {
        int tx = g->lx0, ty = g->ly0;
        g->lx0 = g->rx0; g->ly0 = g->ry0;
        g->rx0 = tx;     g->ry0 = ty;
    }

    double dstAspect = (double)dstW / (double)dstH;
    double eyeAspect = (p->inputLayout == STEREO_IN_SBS_HALF)
        ? ((double)srcW / (double)srcH)
        : ((double)g->eyeW / (double)g->eyeH);

    g->srcX0 = 0;
    g->srcY0 = 0;
    g->cropW = g->eyeW;
    g->cropH = g->eyeH;
    g->drawX = 0;
    g->drawY = 0;
    g->drawW = dstW;
    g->drawH = dstH;

    if (p->displayLayout == DISPLAY_CENTERED_ASPECT) {
        if (dstAspect > eyeAspect) {
            g->drawH = dstH;
            g->drawW = (int)((double)dstH * eyeAspect + 0.5);
            if (g->drawW > dstW) g->drawW = dstW;
            g->drawX = (dstW - g->drawW) / 2;
        } else {
            g->drawW = dstW;
            g->drawH = (int)((double)dstW / eyeAspect + 0.5);
            if (g->drawH > dstH) g->drawH = dstH;
            g->drawY = (dstH - g->drawH) / 2;
        }
    } else if (p->displayLayout == DISPLAY_ZOOM_CROP) {
        if (dstAspect > eyeAspect) {
            g->cropH = (int)((double)g->eyeH * (eyeAspect / dstAspect) + 0.5);
            if (g->cropH < 1) g->cropH = 1;
            if (g->cropH > g->eyeH) g->cropH = g->eyeH;
            g->srcY0 = (g->eyeH - g->cropH) / 2;
        } else {
            g->cropW = (int)((double)g->eyeW * (dstAspect / eyeAspect) + 0.5);
            if (g->cropW < 1) g->cropW = 1;
            if (g->cropW > g->eyeW) g->cropW = g->eyeW;
            g->srcX0 = (g->eyeW - g->cropW) / 2;
        }
    }

    if (g->drawW < 1) g->drawW = 1;
    if (g->drawH < 1) g->drawH = 1;

    if (g->drawW == g->cropW) {
        g->xMode = 1;
    } else if (g->drawW == g->cropW * 2) {
        g->xMode = 2;
    } else {
        g->xMode = 0;
        g->xStepQ16 = (uint32_t)(((uint64_t)g->cropW << 16) / (uint32_t)g->drawW);
    }

    g->shL = p->convergencePx / 2;
    g->shR = g->shL - p->convergencePx;
}

static inline void anaglyph_render_rows_u8(
    const uint8_t *srcBase, ptrdiff_t srcStride,
    uint8_t *dstBase, ptrdiff_t dstStride,
    int dstW, int dstH, int ncomp,
    const AnaglyphGeom *g, const AnaglyphParams *p,
    int yStart, int yEnd
) {
    int maxX = g->eyeW - 1;
    int maxY = g->eyeH - 1;
    int boostQ12 = (int)(anaglyph_clamp_f(p->brightness * 0.5f) * 8192.0f + 0.5f);
    int useLin = (p->mode == ANAGLYPH_DUBOIS_RC && p->linearLight && g_anaglyph_luts_ready);
    int fastZeroShift = (p->convergencePx == 0 && g->srcX0 == 0);
    int drawEnd = g->drawX + g->drawW;

    for (int dy = yStart; dy < yEnd; ++dy) {
        uint8_t *dstRow = dstBase + (ptrdiff_t)dy * dstStride;
        if (dy < g->drawY || dy >= g->drawY + g->drawH) {
            memset(dstRow, 0, (size_t)dstW * (size_t)ncomp);
            if (ncomp == 4) {
                for (int dx = 0; dx < dstW; ++dx) dstRow[dx * 4 + 3] = 255;
            }
            continue;
        }

        int sy = anaglyph_clamp_i(
            g->srcY0 + (int)(((int64_t)(dy - g->drawY) * g->cropH) / g->drawH),
            maxY
        );
        const uint8_t *lRow = srcBase + (ptrdiff_t)(g->ly0 + sy) * srcStride;
        const uint8_t *rRow = srcBase + (ptrdiff_t)(g->ry0 + sy) * srcStride;

        if (g->drawX > 0) {
            memset(dstRow, 0, (size_t)g->drawX * (size_t)ncomp);
            if (ncomp == 4) {
                for (int dx = 0; dx < g->drawX; ++dx) dstRow[dx * 4 + 3] = 255;
            }
        }

        if (g->xMode == 1 && fastZeroShift && !useLin &&
            p->mode == ANAGLYPH_COLOR_RC && boostQ12 == 4096) {
            /* Ultra-fast branchless Red/Cyan 1:1 copy */
            const uint8_t *lp = lRow + (size_t)g->lx0 * ncomp;
            const uint8_t *rp = rRow + (size_t)g->rx0 * ncomp;
            uint8_t *dp = dstRow + (size_t)g->drawX * ncomp;
            for (int i = 0; i < g->drawW; ++i) {
                dp[0] = lp[0];
                dp[1] = rp[1];
                dp[2] = rp[2];
                if (ncomp == 4) dp[3] = lp[3];
                lp += ncomp; rp += ncomp; dp += ncomp;
            }
        } else {
            uint32_t accQ16 = (uint32_t)g->srcX0 << 16;
            uint8_t *dp = dstRow + (size_t)g->drawX * ncomp;
            for (int i = 0; i < g->drawW; ++i) {
                int sx;
                if (g->xMode == 1)      sx = g->srcX0 + i;
                else if (g->xMode == 2) sx = g->srcX0 + (i >> 1);
                else { sx = (int)(accQ16 >> 16); accQ16 += g->xStepQ16; }
                if (sx > maxX) sx = maxX;

                int lx = (p->convergencePx == 0) ? sx : anaglyph_clamp_i(sx + g->shL, maxX);
                int rx = (p->convergencePx == 0) ? sx : anaglyph_clamp_i(sx + g->shR, maxX);
                const uint8_t *lp = lRow + (size_t)(g->lx0 + lx) * ncomp;
                const uint8_t *rp = rRow + (size_t)(g->rx0 + rx) * ncomp;

                if (useLin) {
                    float r, g_, b;
                    anaglyph_mix_float(
                        g_anaglyph_u8_to_lin[lp[0]],
                        g_anaglyph_u8_to_lin[lp[1]],
                        g_anaglyph_u8_to_lin[lp[2]],
                        g_anaglyph_u8_to_lin[rp[0]],
                        g_anaglyph_u8_to_lin[rp[1]],
                        g_anaglyph_u8_to_lin[rp[2]],
                        ANAGLYPH_DUBOIS_RC, 0, p->brightness, &r, &g_, &b
                    );
                    dp[0] = (uint8_t)(anaglyph_lut_lin_to_srgb(r) * 255.0f + 0.5f);
                    dp[1] = (uint8_t)(anaglyph_lut_lin_to_srgb(g_) * 255.0f + 0.5f);
                    dp[2] = (uint8_t)(anaglyph_lut_lin_to_srgb(b) * 255.0f + 0.5f);
                } else {
                    int r, g_, b;
                    anaglyph_mix_int_q14(lp[0], lp[1], lp[2], rp[0], rp[1], rp[2],
                                         p->mode, 255, boostQ12, &r, &g_, &b);
                    dp[0] = (uint8_t)r;
                    dp[1] = (uint8_t)g_;
                    dp[2] = (uint8_t)b;
                }
                if (ncomp == 4) dp[3] = lp[3];
                dp += ncomp;
            }
        }

        if (drawEnd < dstW) {
            memset(dstRow + (size_t)drawEnd * ncomp, 0, (size_t)(dstW - drawEnd) * ncomp);
            if (ncomp == 4) {
                for (int dx = drawEnd; dx < dstW; ++dx) dstRow[dx * 4 + 3] = 255;
            }
        }
    }
    (void)dstH;
}

static inline void anaglyph_render_rows_u16(
    const uint16_t *srcBase, ptrdiff_t srcStrideBytes,
    uint16_t *dstBase, ptrdiff_t dstStrideBytes,
    int dstW, int dstH, int ncomp,
    const AnaglyphGeom *g, const AnaglyphParams *p,
    int yStart, int yEnd
) {
    int maxX = g->eyeW - 1;
    int maxY = g->eyeH - 1;
    int boostQ12 = (int)(anaglyph_clamp_f(p->brightness * 0.5f) * 8192.0f + 0.5f);
    int useLin = (p->mode == ANAGLYPH_DUBOIS_RC && p->linearLight && g_anaglyph_luts_ready);
    const float inv65535 = 1.0f / 65535.0f;
    int drawEnd = g->drawX + g->drawW;

    for (int dy = yStart; dy < yEnd; ++dy) {
        uint16_t *dstRow = (uint16_t *)((char *)dstBase + (ptrdiff_t)dy * dstStrideBytes);
        if (dy < g->drawY || dy >= g->drawY + g->drawH) {
            memset(dstRow, 0, (size_t)dstW * (size_t)ncomp * sizeof(uint16_t));
            if (ncomp == 4) {
                for (int dx = 0; dx < dstW; ++dx) dstRow[dx * 4 + 3] = 65535;
            }
            continue;
        }

        int sy = anaglyph_clamp_i(
            g->srcY0 + (int)(((int64_t)(dy - g->drawY) * g->cropH) / g->drawH),
            maxY
        );
        const uint16_t *lRow = (const uint16_t *)((const char *)srcBase + (ptrdiff_t)(g->ly0 + sy) * srcStrideBytes);
        const uint16_t *rRow = (const uint16_t *)((const char *)srcBase + (ptrdiff_t)(g->ry0 + sy) * srcStrideBytes);

        if (g->drawX > 0) {
            memset(dstRow, 0, (size_t)g->drawX * (size_t)ncomp * sizeof(uint16_t));
            if (ncomp == 4) {
                for (int dx = 0; dx < g->drawX; ++dx) dstRow[dx * 4 + 3] = 65535;
            }
        }

        uint32_t accQ16 = (uint32_t)g->srcX0 << 16;
        uint16_t *dp = dstRow + (size_t)g->drawX * ncomp;
        for (int i = 0; i < g->drawW; ++i) {
            int sx;
            if (g->xMode == 1)      sx = g->srcX0 + i;
            else if (g->xMode == 2) sx = g->srcX0 + (i >> 1);
            else { sx = (int)(accQ16 >> 16); accQ16 += g->xStepQ16; }
            if (sx > maxX) sx = maxX;

            int lx = (p->convergencePx == 0) ? sx : anaglyph_clamp_i(sx + g->shL, maxX);
            int rx = (p->convergencePx == 0) ? sx : anaglyph_clamp_i(sx + g->shR, maxX);
            const uint16_t *lp = lRow + (size_t)(g->lx0 + lx) * ncomp;
            const uint16_t *rp = rRow + (size_t)(g->rx0 + rx) * ncomp;

            if (useLin) {
                float r, g_, b;
                anaglyph_mix_float(
                    lp[0] * inv65535, lp[1] * inv65535, lp[2] * inv65535,
                    rp[0] * inv65535, rp[1] * inv65535, rp[2] * inv65535,
                    ANAGLYPH_DUBOIS_RC, 1, p->brightness, &r, &g_, &b
                );
                dp[0] = (uint16_t)(r * 65535.0f + 0.5f);
                dp[1] = (uint16_t)(g_ * 65535.0f + 0.5f);
                dp[2] = (uint16_t)(b * 65535.0f + 0.5f);
            } else {
                int r, g_, b;
                anaglyph_mix_int_q14(lp[0], lp[1], lp[2], rp[0], rp[1], rp[2],
                                     p->mode, 65535, boostQ12, &r, &g_, &b);
                dp[0] = (uint16_t)r;
                dp[1] = (uint16_t)g_;
                dp[2] = (uint16_t)b;
            }
            if (ncomp == 4) dp[3] = lp[3];
            dp += ncomp;
        }

        if (drawEnd < dstW) {
            memset(dstRow + (size_t)drawEnd * ncomp, 0, (size_t)(dstW - drawEnd) * ncomp * sizeof(uint16_t));
            if (ncomp == 4) {
                for (int dx = drawEnd; dx < dstW; ++dx) dstRow[dx * 4 + 3] = 65535;
            }
        }
    }
    (void)dstH;
}

static inline void anaglyph_render_rows_f32(
    const float *srcBase, ptrdiff_t srcStrideBytes,
    float *dstBase, ptrdiff_t dstStrideBytes,
    int dstW, int dstH, int ncomp,
    const AnaglyphGeom *g, const AnaglyphParams *p,
    int yStart, int yEnd
) {
    int maxX = g->eyeW - 1;
    int maxY = g->eyeH - 1;
    int lin = (p->mode == ANAGLYPH_DUBOIS_RC && p->linearLight && g_anaglyph_luts_ready);
    int drawEnd = g->drawX + g->drawW;

    for (int dy = yStart; dy < yEnd; ++dy) {
        float *dstRow = (float *)((char *)dstBase + (ptrdiff_t)dy * dstStrideBytes);
        if (dy < g->drawY || dy >= g->drawY + g->drawH) {
            memset(dstRow, 0, (size_t)dstW * (size_t)ncomp * sizeof(float));
            if (ncomp == 4) {
                for (int dx = 0; dx < dstW; ++dx) dstRow[dx * 4 + 3] = 1.0f;
            }
            continue;
        }

        int sy = anaglyph_clamp_i(
            g->srcY0 + (int)(((int64_t)(dy - g->drawY) * g->cropH) / g->drawH),
            maxY
        );
        const float *lRow = (const float *)((const char *)srcBase + (ptrdiff_t)(g->ly0 + sy) * srcStrideBytes);
        const float *rRow = (const float *)((const char *)srcBase + (ptrdiff_t)(g->ry0 + sy) * srcStrideBytes);

        if (g->drawX > 0) {
            memset(dstRow, 0, (size_t)g->drawX * (size_t)ncomp * sizeof(float));
            if (ncomp == 4) {
                for (int dx = 0; dx < g->drawX; ++dx) dstRow[dx * 4 + 3] = 1.0f;
            }
        }

        uint32_t accQ16 = (uint32_t)g->srcX0 << 16;
        float *dp = dstRow + (size_t)g->drawX * ncomp;
        for (int i = 0; i < g->drawW; ++i) {
            int sx;
            if (g->xMode == 1)      sx = g->srcX0 + i;
            else if (g->xMode == 2) sx = g->srcX0 + (i >> 1);
            else { sx = (int)(accQ16 >> 16); accQ16 += g->xStepQ16; }
            if (sx > maxX) sx = maxX;

            int lx = (p->convergencePx == 0) ? sx : anaglyph_clamp_i(sx + g->shL, maxX);
            int rx = (p->convergencePx == 0) ? sx : anaglyph_clamp_i(sx + g->shR, maxX);
            const float *lp = lRow + (size_t)(g->lx0 + lx) * ncomp;
            const float *rp = rRow + (size_t)(g->rx0 + rx) * ncomp;

            anaglyph_mix_float(lp[0], lp[1], lp[2], rp[0], rp[1], rp[2],
                               p->mode, lin, p->brightness, &dp[0], &dp[1], &dp[2]);
            if (ncomp == 4) dp[3] = lp[3];
            dp += ncomp;
        }

        if (drawEnd < dstW) {
            memset(dstRow + (size_t)drawEnd * ncomp, 0, (size_t)(dstW - drawEnd) * ncomp * sizeof(float));
            if (ncomp == 4) {
                for (int dx = drawEnd; dx < dstW; ++dx) dstRow[dx * 4 + 3] = 1.0f;
            }
        }
    }
    (void)dstH;
}

#ifdef __cplusplus
}
#endif

#endif /* VR180_ANAGLYPH_CORE_H */
