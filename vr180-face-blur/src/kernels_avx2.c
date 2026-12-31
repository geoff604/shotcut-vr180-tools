/* kernels_avx2.c - AVX2 + FMA kernels, selected at run time (MIT License)
 * The instruction set is enabled here so the plugin builds with one compiler call. */
#if defined(__x86_64__)
#include <immintrin.h>
#if defined(__clang__)
  #pragma clang attribute push(__attribute__((target("avx2,fma"))), apply_to = function)
  #pragma STDC FP_CONTRACT ON
#else
  #pragma GCC target("avx2,fma")
  #pragma GCC optimize("fp-contract=fast")
#endif
#define FB_AVX2 1
#define FB_MR 6
#include "kernels.inc"

const FbKernels fb_kernels_avx2 = {
    "avx2", k_pointwise, k_pointwise_q8, k_conv3, k_depthwise, k_activate, k_maxpool, k_add_upsampled,
    k_mask, k_cut, k_blend_u8, k_blend_u16, k_blend_f32
};
#if defined(__clang__)
  #pragma clang attribute pop
#endif
#else
typedef int fb_avx2_not_available;
#endif
