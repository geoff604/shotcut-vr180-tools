/* kernels_base.c - baseline (SSE2 / NEON / scalar) kernels (MIT License) */
#if defined(__aarch64__)
  #define FB_MR 6
#else
  #define FB_MR 2
#endif
#include "kernels.inc"
#include <stdlib.h>

const FbKernels fb_kernels_base = {
    "base", k_pointwise, k_pointwise_q8, k_conv3, k_depthwise, k_activate, k_maxpool, k_add_upsampled,
    k_mask, k_cut, k_blend_u8, k_blend_u16, k_blend_f32
};

const FbKernels *fb_kernels(void) {
#if defined(__x86_64__)
    static const FbKernels *best; /* benign race: every thread computes the same value */
    if (!best) {
        const char *force = getenv("FB_FORCE_BASE");
        __builtin_cpu_init();
        best = (!(force && force[0] == '1') && __builtin_cpu_supports("avx2") &&
                __builtin_cpu_supports("fma")) ? &fb_kernels_avx2 : &fb_kernels_base;
    }
    return best;
#else
    return &fb_kernels_base;
#endif
}
