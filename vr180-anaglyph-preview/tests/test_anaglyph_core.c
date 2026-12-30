/*
 * tests/test_anaglyph_core.c - Unit & regression test suite for anaglyph_core.h
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anaglyph_core.h"

static void fill_sbs_u8(uint8_t *buf, int w, int h, int ncomp) {
    int eyeW = w / 2;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < eyeW; ++x) {
            uint8_t *lp = buf + ((size_t)y * w + x) * ncomp;
            uint8_t *rp = buf + ((size_t)y * w + (eyeW + x)) * ncomp;
            lp[0] = 240; lp[1] = 20;  lp[2] = 10;  /* Reddish left */
            rp[0] = 10;  rp[1] = 200; rp[2] = 220; /* Cyan right */
            if (ncomp == 4) { lp[3] = 255; rp[3] = 255; }
        }
    }
}

static void test_modes_and_layouts(void) {
    const int w = 64, h = 32;
    uint8_t *src = (uint8_t *)calloc((size_t)w * h * 4, 1);
    uint8_t *dst = (uint8_t *)calloc((size_t)w * h * 4, 1);
    fill_sbs_u8(src, w, h, 4);

    for (int mode = 0; mode <= 5; ++mode) {
        for (int inL = 0; inL <= 2; ++inL) {
            for (int outL = 0; outL <= 2; ++outL) {
                AnaglyphParams p = {1, mode, inL, outL, 0, (mode == 0 ? 1 : 0), 0, 1.0f};
                AnaglyphGeom g;
                anaglyph_compute_geom(w, h, w, h, &p, &g);
                anaglyph_render_rows_u8(src, w * 4, dst, w * 4, w, h, 4, &g, &p, 0, h);
                /* Center pixel must have alpha 255 */
                uint8_t *c = dst + ((size_t)(h / 2) * w + (w / 2)) * 4;
                assert(c[3] == 255);
            }
        }
    }

    /* Pure Red/Blue Mono must have G == 0 */
    AnaglyphParams prb = {1, ANAGLYPH_PURE_RB_MONO, STEREO_IN_SBS_FULL, DISPLAY_ZOOM_CROP, 0, 0, 0, 1.0f};
    AnaglyphGeom g;
    anaglyph_compute_geom(w, h, w, h, &prb, &g);
    anaglyph_render_rows_u8(src, w * 4, dst, w * 4, w, h, 4, &g, &prb, 0, h);
    for (int i = 0; i < w * h; ++i) {
        assert(dst[i * 4 + 1] == 0);
    }

    /* Color Red/Cyan exact match with swapEyes=0 vs swapEyes=1 */
    AnaglyphParams pc0 = {1, ANAGLYPH_COLOR_RC, STEREO_IN_SBS_FULL, DISPLAY_ZOOM_CROP, 0, 0, 0, 1.0f};
    anaglyph_compute_geom(w, h, w, h, &pc0, &g);
    assert(g.xMode == 2); /* 2x fast doubling for 2:1 SBS -> 2:1 frame */
    anaglyph_render_rows_u8(src, w * 4, dst, w * 4, w, h, 4, &g, &pc0, 0, h);
    uint8_t *c0 = dst + ((size_t)(h / 2) * w + (w / 2)) * 4;
    assert(c0[0] == 240 && c0[1] == 200 && c0[2] == 220 && c0[3] == 255);

    AnaglyphParams pc1 = pc0;
    pc1.swapEyes = 1;
    anaglyph_compute_geom(w, h, w, h, &pc1, &g);
    anaglyph_render_rows_u8(src, w * 4, dst, w * 4, w, h, 4, &g, &pc1, 0, h);
    uint8_t *c1 = dst + ((size_t)(h / 2) * w + (w / 2)) * 4;
    assert(c1[0] == 10 && c1[1] == 20 && c1[2] == 10 && c1[3] == 255);

    free(src);
    free(dst);
}

static void test_centered_1to1_and_negative_stride(void) {
    const int w = 64, h = 32;
    int stride = w * 4;
    uint8_t *src = (uint8_t *)calloc((size_t)w * h * 4, 1);
    uint8_t *dstPos = (uint8_t *)calloc((size_t)w * h * 4, 1);
    uint8_t *dstNeg = (uint8_t *)calloc((size_t)w * h * 4, 1);
    fill_sbs_u8(src, w, h, 4);

    AnaglyphParams p = {1, ANAGLYPH_DUBOIS_RC, STEREO_IN_SBS_FULL, DISPLAY_CENTERED_ASPECT, 0, 0, 0, 1.0f};
    AnaglyphGeom g;
    anaglyph_compute_geom(w, h, w, h, &p, &g);
    assert(g.xMode == 1); /* Exact 1:1 read */
    assert(g.drawX == 16 && g.drawW == 32);

    anaglyph_render_rows_u8(src, stride, dstPos, stride, w, h, 4, &g, &p, 0, h);
    /* Pillarboxes must be opaque black */
    assert(dstPos[0] == 0 && dstPos[1] == 0 && dstPos[2] == 0 && dstPos[3] == 255);

    /* Negative stride check (flipped memory layout) */
    anaglyph_render_rows_u8(
        src + (ptrdiff_t)(h - 1) * stride, -stride,
        dstNeg + (ptrdiff_t)(h - 1) * stride, -stride,
        w, h, 4, &g, &p, 0, h
    );
    assert(memcmp(dstPos, dstNeg, (size_t)w * h * 4) == 0);

    free(src);
    free(dstPos);
    free(dstNeg);
}

static void test_u16_f32_nan_and_odd_sizes(void) {
    /* Odd dimensions with convergence shift */
    const int sw = 65, sh = 33, dw = 97, dh = 49;
    uint16_t *src16 = (uint16_t *)calloc((size_t)sw * sh * 3, sizeof(uint16_t));
    uint16_t *dst16 = (uint16_t *)calloc((size_t)dw * dh * 3, sizeof(uint16_t));
    for (int i = 0; i < sw * sh * 3; ++i) src16[i] = 32768;

    AnaglyphParams p = {1, ANAGLYPH_DUBOIS_RC, STEREO_IN_SBS_FULL, DISPLAY_CENTERED_ASPECT, 0, 1, -200, 1.25f};
    AnaglyphGeom g;
    anaglyph_compute_geom(sw, sh, dw, dh, &p, &g);
    anaglyph_render_rows_u16(src16, sw * 3 * 2, dst16, dw * 3 * 2, dw, dh, 3, &g, &p, 0, dh);

    /* f32 NaN/Inf clamping */
    float *srcF = (float *)calloc((size_t)sw * sh * 4, sizeof(float));
    float *dstF = (float *)calloc((size_t)dw * dh * 4, sizeof(float));
    srcF[0] = NAN; srcF[1] = INFINITY; srcF[2] = -INFINITY; srcF[3] = 1.0f;
    anaglyph_render_rows_f32(srcF, sw * 4 * 4, dstF, dw * 4 * 4, dw, dh, 4, &g, &p, 0, dh);
    for (int i = 0; i < dw * dh * 4; ++i) {
        assert(isfinite(dstF[i]));
    }

    /* Exact Dubois u8 vs f32 agreement (non-linear) */
    uint8_t s8[8] = {180, 90, 45, 255, 40, 150, 210, 255};
    uint8_t d8[4] = {0};
    float sF[8];
    float dF[4] = {0};
    for (int i = 0; i < 8; ++i) sF[i] = (float)s8[i] / 255.0f;
    AnaglyphParams pd = {1, ANAGLYPH_DUBOIS_RC, STEREO_IN_SBS_FULL, DISPLAY_STRETCH_FULL, 0, 0, 0, 1.0f};
    AnaglyphGeom gd;
    anaglyph_compute_geom(2, 1, 1, 1, &pd, &gd);
    anaglyph_render_rows_u8(s8, 8, d8, 4, 1, 1, 4, &gd, &pd, 0, 1);
    anaglyph_render_rows_f32(sF, 32, dF, 16, 1, 1, 4, &gd, &pd, 0, 1);
    for (int c = 0; c < 3; ++c) {
        int diff = abs((int)d8[c] - (int)(dF[c] * 255.0f + 0.5f));
        assert(diff <= 1);
    }

    free(src16); free(dst16);
    free(srcF); free(dstF);
}

int main(void) {
    anaglyph_init_luts();
    test_modes_and_layouts();
    test_centered_1to1_and_negative_stride();
    test_u16_f32_nan_and_odd_sizes();
    printf("PASS: all anaglyph_core.h unit & edge-case tests succeeded.\n");
    return 0;
}
