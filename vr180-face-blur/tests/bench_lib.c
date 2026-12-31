/* bench_lib.c - exposes the engine to the Python tests through ctypes (MIT License) */
#include "pool.h"
#include "../src/nn.h"
#if defined(_WIN32)
  #define API __declspec(dllexport)
#else
  #define API __attribute__((visibility("default")))
#endif
API void *t_pool(int n) { return pool_create(n); }
API void t_pool_free(void *p) { pool_free(p); }
API void *t_new(void) { return fb_engine_create(); }
API void t_free(void *e) { fb_engine_free(e); }
API int t_render(void *e, void *pool, void *src, void *dst, int w, int h, int nc, int depth, double t, const FbParams *p) {
    FbImage a = {src, (ptrdiff_t)w * nc * depth / 8, w, h, nc, depth}, b = a;
    b.base = dst;
    return fb_engine_render(e, &a, &b, t, p, (FbThreads *)pool);
}
API int t_faces(void *e, FbFaceInfo *o, int max) { return fb_engine_faces(e, o, max); }
API void t_stats(void *e, FbStats *s) { *s = *fb_engine_stats(e); }
API void t_set_memory(void *e, const char *s) { fb_engine_set_memory(e, s); }
API const char *t_get_memory(void *e, int *changed) { return fb_engine_get_memory(e, changed); }
API int t_embed(const uint8_t *rgb112, float *out) {
    static FbSface *n; static void *s;
    if (!n) { n = fb_sface_create(); s = fb_aligned_alloc(fb_sface_scratch()); }
    fb_sface_run(n, rgb112, out, s); return 0;
}
/* Any row order and padding: base points at the top row. */
API int t_render_raw(void *e, void *pool, void *src, ptrdiff_t ss, void *dst, ptrdiff_t ds, int w, int h, int nc, int depth,
                     double t, const FbParams *p) {
    FbImage a = {src, ss, w, h, nc, depth}, b = {dst, ds, w, h, nc, depth};
    return fb_engine_render(e, &a, &b, t, p, (FbThreads *)pool);
}
