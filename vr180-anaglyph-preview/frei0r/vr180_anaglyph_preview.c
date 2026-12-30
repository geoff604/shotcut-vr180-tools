/*
 * frei0r/vr180_anaglyph_preview.c - 8-bit RGBA frei0r fallback plugin (MIT License)
 *
 * Reuses ../anaglyph_core.h directly for zero-duplication Q14 integer math.
 * Uses system <frei0r.h> when present, or embeds standard frei0r 1.2 ABI
 * declarations so Windows/MinGW builds succeed without frei0r-plugins-dev.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(__has_include) && __has_include(<frei0r.h>)
  #include <frei0r.h>
#else
  #define FREI0R_MAJOR_VERSION 1
  #define F0R_PLUGIN_TYPE_FILTER 0
  #define F0R_COLOR_MODEL_RGBA8888 1
  #define F0R_PARAM_BOOL 0
  #define F0R_PARAM_DOUBLE 1
  typedef void *f0r_instance_t;
  typedef void *f0r_param_t;
  typedef struct f0r_plugin_info {
      const char *name;
      const char *author;
      int         plugin_type;
      int         color_model;
      int         frei0r_version;
      int         major_version;
      int         minor_version;
      int         num_params;
      const char *explanation;
  } f0r_plugin_info_t;
  typedef struct f0r_param_info {
      const char *name;
      int         type;
      const char *explanation;
  } f0r_param_info_t;
#endif

#include "../anaglyph_core.h"

#if defined(_WIN32)
  #define F0R_EXPORT __declspec(dllexport)
#else
  #define F0R_EXPORT __attribute__((visibility("default")))
#endif

typedef struct {
    unsigned int w, h;
    double       enabled;
    double       mode;
    double       inputLayout;
    double       displayLayout;
    double       swapEyes;
    double       linearLight;
    double       brightness;
    double       convergence;
} AnaglyphInst;

F0R_EXPORT int f0r_init(void) {
    anaglyph_init_luts();
    return 1;
}

F0R_EXPORT void f0r_deinit(void) {}

F0R_EXPORT void f0r_get_plugin_info(f0r_plugin_info_t *info) {
    info->name           = "VR180 Anaglyph Preview";
    info->author         = "Geoff Peters";
    info->plugin_type    = F0R_PLUGIN_TYPE_FILTER;
    info->color_model    = F0R_COLOR_MODEL_RGBA8888;
    info->frei0r_version = FREI0R_MAJOR_VERSION;
    info->major_version  = 1;
    info->minor_version  = 0;
    info->num_params     = 8;
    info->explanation    = "Fast Red/Cyan and Red/Blue anaglyph preview for VR180/3D";
}

F0R_EXPORT void f0r_get_param_info(f0r_param_info_t *info, int idx) {
    static const char *const names[8] = {
        "Enable Anaglyph", "Glasses Mode (0-1)", "Input Layout (0-1)",
        "Preview Framing (0-1)", "Swap Eyes", "Linear Dubois",
        "Brightness Boost", "Convergence Shift"
    };
    static const int types[8] = {
        F0R_PARAM_BOOL, F0R_PARAM_DOUBLE, F0R_PARAM_DOUBLE, F0R_PARAM_DOUBLE,
        F0R_PARAM_BOOL, F0R_PARAM_BOOL, F0R_PARAM_DOUBLE, F0R_PARAM_DOUBLE
    };
    if (idx < 0 || idx >= 8) {
        info->name = "";
        info->type = F0R_PARAM_DOUBLE;
        info->explanation = "";
        return;
    }
    info->name = names[idx];
    info->type = types[idx];
    info->explanation = names[idx];
}

F0R_EXPORT f0r_instance_t f0r_construct(unsigned int width, unsigned int height) {
    AnaglyphInst *in = (AnaglyphInst *)calloc(1, sizeof(AnaglyphInst));
    if (!in) return NULL;
    in->w = width;
    in->h = height;
    in->enabled = 1.0;
    in->mode = 0.0;
    in->inputLayout = 0.0;
    in->displayLayout = 0.0;
    in->swapEyes = 0.0;
    in->linearLight = 0.0;
    in->brightness = 1.0 / 3.0; /* maps [0..1] -> [0.5..2.0], default 1.0 */
    in->convergence = 0.5;      /* maps [0..1] -> [-200..+200], default 0 */
    return (f0r_instance_t)in;
}

F0R_EXPORT void f0r_destruct(f0r_instance_t instance) {
    free(instance);
}

F0R_EXPORT void f0r_set_param_value(f0r_instance_t instance, f0r_param_t param, int idx) {
    AnaglyphInst *in = (AnaglyphInst *)instance;
    double v = *(double *)param;
    switch (idx) {
        case 0: in->enabled = v; break;
        case 1: in->mode = v; break;
        case 2: in->inputLayout = v; break;
        case 3: in->displayLayout = v; break;
        case 4: in->swapEyes = v; break;
        case 5: in->linearLight = v; break;
        case 6: in->brightness = v; break;
        case 7: in->convergence = v; break;
        default: break;
    }
}

F0R_EXPORT void f0r_get_param_value(f0r_instance_t instance, f0r_param_t param, int idx) {
    AnaglyphInst *in = (AnaglyphInst *)instance;
    double *out = (double *)param;
    switch (idx) {
        case 0: *out = in->enabled; break;
        case 1: *out = in->mode; break;
        case 2: *out = in->inputLayout; break;
        case 3: *out = in->displayLayout; break;
        case 4: *out = in->swapEyes; break;
        case 5: *out = in->linearLight; break;
        case 6: *out = in->brightness; break;
        case 7: *out = in->convergence; break;
        default: *out = 0.0; break;
    }
}

F0R_EXPORT void f0r_update(f0r_instance_t instance, double time, const uint32_t *inframe, uint32_t *outframe) {
    (void)time;
    AnaglyphInst *in = (AnaglyphInst *)instance;
    size_t bytes = (size_t)in->w * (size_t)in->h * 4;
    if (in->enabled < 0.5 || in->w < 2 || in->h < 2) {
        if (outframe != inframe) memcpy(outframe, inframe, bytes);
        return;
    }

    const uint8_t *srcPtr = (const uint8_t *)inframe;
    uint8_t *tmp = NULL;
    if (outframe == inframe) {
        tmp = (uint8_t *)malloc(bytes);
        if (!tmp) return;
        memcpy(tmp, inframe, bytes);
        srcPtr = tmp;
    }

    AnaglyphParams p;
    p.enabled       = 1;
    p.mode          = anaglyph_clamp_i((int)(in->mode * 5.0 + 0.5), 5);
    p.inputLayout   = anaglyph_clamp_i((int)(in->inputLayout * 2.0 + 0.5), 2);
    p.displayLayout = anaglyph_clamp_i((int)(in->displayLayout * 2.0 + 0.5), 2);
    p.swapEyes      = in->swapEyes >= 0.5;
    p.linearLight   = in->linearLight >= 0.5;
    p.brightness    = 0.5f + (float)(in->brightness < 0.0 ? 0.0 : (in->brightness > 1.0 ? 1.0 : in->brightness)) * 1.5f;
    p.convergencePx = (int)((in->convergence - 0.5) * 400.0 + (in->convergence >= 0.5 ? 0.5 : -0.5));
    if (p.convergencePx < -200) p.convergencePx = -200;
    if (p.convergencePx > 200)  p.convergencePx = 200;

    AnaglyphGeom g;
    anaglyph_compute_geom((int)in->w, (int)in->h, (int)in->w, (int)in->h, &p, &g);
    ptrdiff_t stride = (ptrdiff_t)in->w * 4;
    anaglyph_render_rows_u8(
        srcPtr, stride, (uint8_t *)outframe, stride,
        (int)in->w, (int)in->h, 4, &g, &p, 0, (int)in->h
    );
    free(tmp);
}
