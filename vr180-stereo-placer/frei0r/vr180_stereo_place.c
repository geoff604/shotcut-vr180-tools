/* vr180_stereo_place.c
 * Single-pass VR180 SBS stereo rectilinear-to-equirectangular placer (frei0r 1.2)
 * Renders flat transparent text/graphics onto both eyes simultaneously at true 3D depth.
 *
 * NOTE: frei0r is limited to 8-bit RGBA8888. For 10-bit/HDR pipelines without any
 * 8-bit steps, use the OpenFX plugin under ofx/vr180_stereo_place_ofx.c.
 *
 * Author: Geoff Peters
 * License: MIT
 */
#include <frei0r.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#  define M_PI 3.14159265358979323846
#endif

enum {
    PARAM_YAW = 0,
    PARAM_PITCH,
    PARAM_ROLL,
    PARAM_HFOV,
    PARAM_DIST,
    PARAM_IPD,
    PARAM_INF,
    NUM_PARAMS
};

typedef struct {
    int width;
    int height;
    int half_w;

    /* Normalized frei0r parameters [0.0, 1.0] */
    double yaw_norm;
    double pitch_norm;
    double roll_norm;
    double hfov_norm;
    double dist_norm;
    double ipd_norm;
    double infinity;

    /* Precomputed trig tables (sized at construct time) */
    float *cos_lat;
    float *sin_lat;
    float *cos_lon;
    float *sin_lon;

    /* Allocated only if host ever invokes f0r_update in-place */
    uint8_t *scratch;
    size_t frame_bytes;
} vr180_inst_t;

static inline double clamp01(double v) {
    if (v < 0.0) return 0.0;
    if (v > 1.0) return 1.0;
    return v;
}

static inline uint8_t clamp_u8(float v) {
    if (v <= 0.0f) return 0;
    if (v >= 255.0f) return 255;
    return (uint8_t)(v + 0.5f);
}

FREI0R_PUBLIC int f0r_init(void) {
    return 1;
}

FREI0R_PUBLIC void f0r_deinit(void) {}

FREI0R_PUBLIC void f0r_get_plugin_info(f0r_plugin_info_t *info) {
    info->name = "VR180 Stereo Placer";
    info->author = "Geoff Peters";
    info->plugin_type = F0R_PLUGIN_TYPE_FILTER;
    info->color_model = F0R_COLOR_MODEL_RGBA8888;
    info->frei0r_version = FREI0R_MAJOR_VERSION;
    info->major_version = 1;
    info->minor_version = 0;
    info->num_params = NUM_PARAMS;
    info->explanation = "Places flat rectilinear overlays onto SBS VR180 eyes at a chosen 3D distance.";
}

FREI0R_PUBLIC void f0r_get_param_info(f0r_param_info_t *info, int param_index) {
    switch (param_index) {
        case PARAM_YAW:
            info->name = "Yaw";
            info->type = F0R_PARAM_DOUBLE;
            info->explanation = "Horizontal angle (-90 to +90 deg)";
            break;
        case PARAM_PITCH:
            info->name = "Pitch";
            info->type = F0R_PARAM_DOUBLE;
            info->explanation = "Vertical angle (-90 to +90 deg)";
            break;
        case PARAM_ROLL:
            info->name = "Roll";
            info->type = F0R_PARAM_DOUBLE;
            info->explanation = "Tilt angle (-180 to +180 deg)";
            break;
        case PARAM_HFOV:
            info->name = "Horizontal FOV";
            info->type = F0R_PARAM_DOUBLE;
            info->explanation = "Overlay angular width (10 to 150 deg)";
            break;
        case PARAM_DIST:
            info->name = "Distance";
            info->type = F0R_PARAM_DOUBLE;
            info->explanation = "Virtual viewing distance (0.5 to 20.0 m)";
            break;
        case PARAM_IPD:
            info->name = "IPD";
            info->type = F0R_PARAM_DOUBLE;
            info->explanation = "Interpupillary distance (50 to 75 mm)";
            break;
        case PARAM_INF:
            info->name = "Infinity";
            info->type = F0R_PARAM_BOOL;
            info->explanation = "Force optical infinity (zero stereo disparity)";
            break;
        default:
            break;
    }
}

FREI0R_PUBLIC f0r_instance_t f0r_construct(unsigned int width, unsigned int height) {
    if (width < 2 || height < 1) return NULL;

    vr180_inst_t *inst = (vr180_inst_t *)calloc(1, sizeof(vr180_inst_t));
    if (!inst) return NULL;

    inst->width = (int)width;
    inst->height = (int)height;
    inst->half_w = (int)(width / 2);
    inst->frame_bytes = (size_t)width * (size_t)height * 4u;

    inst->yaw_norm   = 0.5;                   /* 0 deg */
    inst->pitch_norm = 0.5;                   /* 0 deg */
    inst->roll_norm  = 0.5;                   /* 0 deg */
    inst->hfov_norm  = (90.0 - 10.0) / 140.0; /* 90 deg */
    inst->dist_norm  = (3.0 - 0.5) / 19.5;    /* 3.0 m */
    inst->ipd_norm   = (63.0 - 50.0) / 25.0;  /* 63 mm */
    inst->infinity   = 0.0;

    inst->cos_lat = (float *)malloc((size_t)inst->height * sizeof(float));
    inst->sin_lat = (float *)malloc((size_t)inst->height * sizeof(float));
    inst->cos_lon = (float *)malloc((size_t)inst->half_w * sizeof(float));
    inst->sin_lon = (float *)malloc((size_t)inst->half_w * sizeof(float));

    if (!inst->cos_lat || !inst->sin_lat || !inst->cos_lon || !inst->sin_lon) {
        free(inst->cos_lat);
        free(inst->sin_lat);
        free(inst->cos_lon);
        free(inst->sin_lon);
        free(inst);
        return NULL;
    }

    for (int y = 0; y < inst->height; y++) {
        float lat = (float)((((double)y + 0.5) / (double)inst->height - 0.5) * M_PI);
        inst->cos_lat[y] = cosf(lat);
        inst->sin_lat[y] = sinf(lat);
    }

    for (int lx = 0; lx < inst->half_w; lx++) {
        float lon = (float)((((double)lx + 0.5) / (double)inst->half_w - 0.5) * M_PI);
        inst->cos_lon[lx] = cosf(lon);
        inst->sin_lon[lx] = sinf(lon);
    }

    return (f0r_instance_t)inst;
}

FREI0R_PUBLIC void f0r_destruct(f0r_instance_t instance) {
    vr180_inst_t *inst = (vr180_inst_t *)instance;
    if (!inst) return;
    free(inst->cos_lat);
    free(inst->sin_lat);
    free(inst->cos_lon);
    free(inst->sin_lon);
    free(inst->scratch);
    free(inst);
}

FREI0R_PUBLIC void f0r_set_param_value(f0r_instance_t instance, f0r_param_t param, int param_index) {
    vr180_inst_t *inst = (vr180_inst_t *)instance;
    if (!inst || !param) return;
    double val = *(const double *)param;
    switch (param_index) {
        case PARAM_YAW:   inst->yaw_norm   = clamp01(val); break;
        case PARAM_PITCH: inst->pitch_norm = clamp01(val); break;
        case PARAM_ROLL:  inst->roll_norm  = clamp01(val); break;
        case PARAM_HFOV:  inst->hfov_norm  = clamp01(val); break;
        case PARAM_DIST:  inst->dist_norm  = clamp01(val); break;
        case PARAM_IPD:   inst->ipd_norm   = clamp01(val); break;
        case PARAM_INF:   inst->infinity   = (val >= 0.5) ? 1.0 : 0.0; break;
        default: break;
    }
}

FREI0R_PUBLIC void f0r_get_param_value(f0r_instance_t instance, f0r_param_t param, int param_index) {
    vr180_inst_t *inst = (vr180_inst_t *)instance;
    if (!inst || !param) return;
    double *out = (double *)param;
    switch (param_index) {
        case PARAM_YAW:   *out = inst->yaw_norm;   break;
        case PARAM_PITCH: *out = inst->pitch_norm; break;
        case PARAM_ROLL:  *out = inst->roll_norm;  break;
        case PARAM_HFOV:  *out = inst->hfov_norm;  break;
        case PARAM_DIST:  *out = inst->dist_norm;  break;
        case PARAM_IPD:   *out = inst->ipd_norm;   break;
        case PARAM_INF:   *out = inst->infinity;   break;
        default: break;
    }
}

/* Alpha-weighted bilinear sampling prevents dark halos around transparent text edges */
static inline void sample_rgba(const uint8_t *src, int w, int h, float s, float r, uint8_t *dst_px) {
    float u = s * (float)(w - 1);
    float v = r * (float)(h - 1);
    int x0 = (int)u;
    int y0 = (int)v;
    if (x0 < 0) x0 = 0; else if (x0 >= w) x0 = w - 1;
    if (y0 < 0) y0 = 0; else if (y0 >= h) y0 = h - 1;
    int x1 = (x0 + 1 < w) ? (x0 + 1) : x0;
    int y1 = (y0 + 1 < h) ? (y0 + 1) : y0;
    float fx = u - (float)x0;
    float fy = v - (float)y0;
    float ifx = 1.0f - fx;
    float ify = 1.0f - fy;

    size_t row0 = (size_t)y0 * (size_t)w;
    size_t row1 = (size_t)y1 * (size_t)w;
    const uint8_t *p00 = src + (row0 + (size_t)x0) * 4u;
    const uint8_t *p10 = src + (row0 + (size_t)x1) * 4u;
    const uint8_t *p01 = src + (row1 + (size_t)x0) * 4u;
    const uint8_t *p11 = src + (row1 + (size_t)x1) * 4u;

    float w00 = ifx * ify * (float)p00[3];
    float w10 = fx  * ify * (float)p10[3];
    float w01 = ifx * fy  * (float)p01[3];
    float w11 = fx  * fy  * (float)p11[3];
    float a_sum = w00 + w10 + w01 + w11;

    if (a_sum <= 1e-4f) return;

    float inv_a = 1.0f / a_sum;
    dst_px[0] = clamp_u8((p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11) * inv_a);
    dst_px[1] = clamp_u8((p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11) * inv_a);
    dst_px[2] = clamp_u8((p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11) * inv_a);
    dst_px[3] = clamp_u8(a_sum);
}

FREI0R_PUBLIC void f0r_update(f0r_instance_t instance, double time,
                              const uint32_t *inframe, uint32_t *outframe) {
    (void)time;
    vr180_inst_t *inst = (vr180_inst_t *)instance;
    if (!inst || !inframe || !outframe) return;

    const int w = inst->width;
    const int h = inst->height;
    const int half_w = inst->half_w;

    const uint8_t *src = (const uint8_t *)inframe;
    uint8_t *dst = (uint8_t *)outframe;

    if (src == dst) {
        if (!inst->scratch) {
            inst->scratch = (uint8_t *)malloc(inst->frame_bytes);
            if (!inst->scratch) return;
        }
        memcpy(inst->scratch, src, inst->frame_bytes);
        src = inst->scratch;
    }

    memset(dst, 0, inst->frame_bytes);

    /* Right-handed viewer frame with top-down rows: +X right, +Y down, +Z forward */
    const double deg2rad = M_PI / 180.0;
    const float yaw   = (float)((inst->yaw_norm   * 180.0 - 90.0)  * deg2rad);
    const float pitch = (float)((inst->pitch_norm * 180.0 - 90.0)  * deg2rad);
    const float roll  = (float)((inst->roll_norm  * 360.0 - 180.0) * deg2rad);
    const float hfov  = (float)((10.0 + inst->hfov_norm * 140.0)   * deg2rad);

    const int is_inf = (inst->infinity >= 0.5);
    const float dist = is_inf ? 1.0f : (float)(0.5 + inst->dist_norm * 19.5);
    const float ipd  = is_inf ? 0.0f : (float)((50.0 + inst->ipd_norm * 25.0) * 0.001);

    const float wp = 2.0f * dist * tanf(0.5f * hfov);
    const float hp = wp * ((float)h / (float)w);
    const float inv_wp = 1.0f / wp;
    const float inv_hp = 1.0f / hp;

    const float cos_y = cosf(yaw),   sin_y = sinf(yaw);
    const float cos_p = cosf(pitch), sin_p = sinf(pitch);
    const float cos_r = cosf(roll),  sin_r = sinf(roll);

    /* Forward normal (positive pitch tilts toward -Y / up, positive yaw toward +X / right) */
    const float fwdx =  cos_p * sin_y;
    const float fwdy = -sin_p;
    const float fwdz =  cos_p * cos_y;

    const float r2x =  cos_y,         r2y = 0.0f,  r2z = -sin_y;
    const float d2x =  sin_p * sin_y, d2y = cos_p, d2z =  sin_p * cos_y;

    /* Apply clockwise viewer-relative roll around fwd */
    const float rtx =  r2x * cos_r + d2x * sin_r;
    const float rty =  r2y * cos_r + d2y * sin_r;
    const float rtz =  r2z * cos_r + d2z * sin_r;

    const float dwx = -r2x * sin_r + d2x * cos_r;
    const float dwy = -r2y * sin_r + d2y * cos_r;
    const float dwz = -r2z * sin_r + d2z * cos_r;

    const float p0x = dist * fwdx;
    const float p0y = dist * fwdy;
    const float p0z = dist * fwdz;

    const int pad = (int)((float)half_w * 0.04f) + 24;

    for (int eye = 0; eye < 2; eye++) {
        const float ex = (eye == 0) ? (-0.5f * ipd) : (0.5f * ipd);
        const int x_offset = eye * half_w;

        const float num = dist - ex * fwdx;
        const float rel_ex = ex - p0x;
        const float rel_ey = -p0y;
        const float rel_ez = -p0z;

        int lx_min = half_w, lx_max = -1;
        int y_min = h, y_max = -1;
        int full_scan = 0;

        for (int gy = 0; gy <= 4 && !full_scan; gy++) {
            float gv = ((float)gy * 0.25f - 0.5f) * hp;
            for (int gx = 0; gx <= 4; gx++) {
                float gu = ((float)gx * 0.25f - 0.5f) * wp;
                float vx = (p0x + gu * rtx + gv * dwx) - ex;
                float vy = (p0y + gu * rty + gv * dwy);
                float vz = (p0z + gu * rtz + gv * dwz);
                float len = sqrtf(vx * vx + vy * vy + vz * vz);
                if (vz <= 1e-4f || len <= 1e-5f || fabsf(vy / len) > 0.85f) {
                    full_scan = 1;
                    break;
                }
                float lon = atan2f(vx, vz);
                float lat = asinf(vy / len);
                int lx_p = (int)((lon / (float)M_PI + 0.5f) * (float)half_w);
                int y_p  = (int)((lat / (float)M_PI + 0.5f) * (float)h);
                if (lx_p < lx_min) lx_min = lx_p;
                if (lx_p > lx_max) lx_max = lx_p;
                if (y_p  < y_min)  y_min  = y_p;
                if (y_p  > y_max)  y_max  = y_p;
            }
        }

        if (full_scan) {
            lx_min = 0; lx_max = half_w - 1;
            y_min  = 0; y_max  = h - 1;
        } else {
            lx_min -= pad; lx_max += pad;
            y_min  -= pad; y_max  += pad;
            if (lx_min < 0) lx_min = 0;
            if (lx_max >= half_w) lx_max = half_w - 1;
            if (y_min < 0) y_min = 0;
            if (y_max >= h) y_max = h - 1;
            if (lx_min > lx_max || y_min > y_max) continue;
        }

        for (int y = y_min; y <= y_max; y++) {
            const float cb = inst->cos_lat[y];
            const float sb = inst->sin_lat[y];
            uint8_t *dst_row = dst + ((size_t)y * (size_t)w + (size_t)x_offset) * 4u;

            for (int lx = lx_min; lx <= lx_max; lx++) {
                const float rayx = cb * inst->sin_lon[lx];
                const float rayy = sb;
                const float rayz = cb * inst->cos_lon[lx];

                const float denom = rayx * fwdx + rayy * fwdy + rayz * fwdz;
                if (denom <= 1e-6f) continue;

                const float t = num / denom;
                if (t <= 0.0f) continue;

                const float qx = rel_ex + t * rayx;
                const float qy = rel_ey + t * rayy;
                const float qz = rel_ez + t * rayz;

                const float s = (qx * rtx + qy * rty + qz * rtz) * inv_wp + 0.5f;
                if (s < 0.0f || s > 1.0f) continue;

                const float r = (qx * dwx + qy * dwy + qz * dwz) * inv_hp + 0.5f;
                if (r < 0.0f || r > 1.0f) continue;

                sample_rgba(src, w, h, s, r, dst_row + (size_t)lx * 4u);
            }
        }
    }
}
