/* vr180_stereo_place_ofx.c
 * Single-pass 32-bit float (with 16-bit and optional 8-bit support) OpenFX
 * VR180 side-by-side (SBS) stereo rectilinear-to-equirectangular placer.
 *
 * Places flat transparent overlays (Text: Simple, Text: Rich, PNG logos, etc.)
 * onto both equirectangular eye halves simultaneously at a true 3D viewing
 * distance, yaw, pitch, roll, and horizontal FOV.
 *
 * Features:
 *   - 32-bit float (HDR/unclamped), 16-bit short, and optional 8-bit byte paths
 *   - Thread-safe, reference-counted multi-resolution trig lookup table cache
 *   - Once-per-mode-change stderr logging of negotiated depth, bounds, window,
 *     alpha mode, and trig cache hit/miss (override via VR180_OFX_LOG=0|all)
 *   - Auto-detects premultiplied vs. unpremultiplied alpha to avoid dark halos
 *   - Fully reentrant per-render execution (kOfxImageEffectRenderFullySafe)
 *
 * Compile with -DVR180_NO_BYTE_DEPTH to disable 8-bit negotiation completely.
 *
 * Compatible with Shotcut (Settings > Allow External Plugins), Resolve, Natron,
 * and Nuke.
 *
 * Author: Geoff Peters
 * License: MIT
 */

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  ifndef _WIN32_WINNT
#    define _WIN32_WINNT 0x0600
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
typedef SRWLOCK vr180_lock_t;
#  define VR180_LOCK_INIT SRWLOCK_INIT
static inline void vr180_lock(vr180_lock_t *l)   { AcquireSRWLockExclusive(l); }
static inline void vr180_unlock(vr180_lock_t *l) { ReleaseSRWLockExclusive(l); }
#else
#  include <pthread.h>
typedef pthread_mutex_t vr180_lock_t;
#  define VR180_LOCK_INIT PTHREAD_MUTEX_INITIALIZER
static inline void vr180_lock(vr180_lock_t *l)   { pthread_mutex_lock(l); }
static inline void vr180_unlock(vr180_lock_t *l) { pthread_mutex_unlock(l); }
#endif

#include "ofxCore.h"
#include "ofxImageEffect.h"
#include "ofxParam.h"
#include "ofxProperty.h"

#ifndef M_PI
#  define M_PI 3.14159265358979323846
#endif

#define PLUGIN_ID              "com.geoffmobile.vr180_stereo_placer"
#define VR180_TRIG_CACHE_SLOTS 8
#define VR180_LOG_HISTORY      8

/* -------------------- Global Host State & Thread-Safe Cache -------------------- */

static OfxHost *gHost = NULL;
static const OfxPropertySuiteV1    *gPropSuite   = NULL;
static const OfxImageEffectSuiteV1 *gEffectSuite = NULL;
static const OfxParameterSuiteV1   *gParamSuite  = NULL;

typedef struct {
    int width;
    int height;
    int half_w;
    int refcount;
    int in_cache;
    uint64_t last_used;
    float *cos_lat;
    float *sin_lat;
    float *cos_lon;
    float *sin_lon;
} vr180_trig_table_t;

typedef struct {
    int valid;
    int mode;       /* 0=float, 1=short, 2=byte */
    int srcW;
    int srcH;
    int winW;
    int winH;
    int isPremult;
    uint64_t last_used;
} vr180_log_entry_t;

static vr180_lock_t gStateLock = VR180_LOCK_INIT;
static vr180_trig_table_t *gTrigCache[VR180_TRIG_CACHE_SLOTS];
static uint64_t gTrigUseSeq = 0;

static vr180_log_entry_t gLogHistory[VR180_LOG_HISTORY];
static uint64_t gLogSeq = 0;
static int gLogMode = 1; /* 0=off, 1=once-per-mode-change (default), 2=all renders */

typedef struct {
    OfxImageClipHandle srcClip;
    OfxImageClipHandle dstClip;
    OfxParamHandle pYaw;
    OfxParamHandle pPitch;
    OfxParamHandle pRoll;
    OfxParamHandle pHfov;
    OfxParamHandle pDist;
    OfxParamHandle pIpd;
    OfxParamHandle pInf;
} vr180_inst_t;

/* -------------------- Trig Table Cache -------------------- */

static void free_trig_table(vr180_trig_table_t *t) {
    if (!t) return;
    free(t->cos_lat);
    free(t->sin_lat);
    free(t->cos_lon);
    free(t->sin_lon);
    free(t);
}

static vr180_trig_table_t *build_trig_table(int srcW, int srcH, int halfW) {
    vr180_trig_table_t *t = (vr180_trig_table_t *)calloc(1, sizeof(vr180_trig_table_t));
    if (!t) return NULL;

    t->width  = srcW;
    t->height = srcH;
    t->half_w = halfW;
    t->cos_lat = (float *)malloc((size_t)srcH  * sizeof(float));
    t->sin_lat = (float *)malloc((size_t)srcH  * sizeof(float));
    t->cos_lon = (float *)malloc((size_t)halfW * sizeof(float));
    t->sin_lon = (float *)malloc((size_t)halfW * sizeof(float));

    if (!t->cos_lat || !t->sin_lat || !t->cos_lon || !t->sin_lon) {
        free_trig_table(t);
        return NULL;
    }

    /* OFX Y-up convention: row 0 is bottom (lat = -pi/2), row srcH-1 is top (lat = +pi/2) */
    for (int ry = 0; ry < srcH; ry++) {
        float lat = (float)((((double)ry + 0.5) / (double)srcH - 0.5) * M_PI);
        t->cos_lat[ry] = cosf(lat);
        t->sin_lat[ry] = sinf(lat);
    }
    for (int lx = 0; lx < halfW; lx++) {
        float lon = (float)((((double)lx + 0.5) / (double)halfW - 0.5) * M_PI);
        t->cos_lon[lx] = cosf(lon);
        t->sin_lon[lx] = sinf(lon);
    }

    return t;
}

/* Returns an immutable refcounted table valid until release_trig_table().
 * Computing cosf/sinf happens strictly outside gStateLock so worker threads
 * never stall waiting on another resolution to build. */
static const vr180_trig_table_t *acquire_trig_table(int srcW, int srcH, int halfW, int *outCacheHit) {
    vr180_trig_table_t *hit = NULL;

    vr180_lock(&gStateLock);
    for (int i = 0; i < VR180_TRIG_CACHE_SLOTS; i++) {
        vr180_trig_table_t *slot = gTrigCache[i];
        if (slot && slot->width == srcW && slot->height == srcH && slot->half_w == halfW) {
            slot->refcount++;
            slot->last_used = ++gTrigUseSeq;
            hit = slot;
            break;
        }
    }
    vr180_unlock(&gStateLock);

    if (hit) {
        if (outCacheHit) *outCacheHit = 1;
        return hit;
    }

    vr180_trig_table_t *fresh = build_trig_table(srcW, srcH, halfW);
    if (!fresh) {
        if (outCacheHit) *outCacheHit = 0;
        return NULL;
    }

    vr180_trig_table_t *evicted = NULL;
    vr180_trig_table_t *result  = fresh;
    int wasHit = 0;

    vr180_lock(&gStateLock);

    /* Re-check in case another thread built this same resolution concurrently */
    for (int i = 0; i < VR180_TRIG_CACHE_SLOTS; i++) {
        vr180_trig_table_t *slot = gTrigCache[i];
        if (slot && slot->width == srcW && slot->height == srcH && slot->half_w == halfW) {
            slot->refcount++;
            slot->last_used = ++gTrigUseSeq;
            result = slot;
            wasHit = 1;
            break;
        }
    }

    if (!wasHit) {
        int chosen = -1;
        uint64_t oldest_seq = 0;

        /* Prefer an empty slot */
        for (int i = 0; i < VR180_TRIG_CACHE_SLOTS; i++) {
            if (!gTrigCache[i]) {
                chosen = i;
                break;
            }
        }

        /* Otherwise evict the least-recently-used idle slot (refcount == 0) */
        if (chosen < 0) {
            for (int i = 0; i < VR180_TRIG_CACHE_SLOTS; i++) {
                vr180_trig_table_t *slot = gTrigCache[i];
                if (slot && slot->refcount == 0) {
                    if (chosen < 0 || slot->last_used < oldest_seq) {
                        chosen = i;
                        oldest_seq = slot->last_used;
                    }
                }
            }
        }

        fresh->refcount  = 1;
        fresh->last_used = ++gTrigUseSeq;
        if (chosen >= 0) {
            evicted = gTrigCache[chosen];
            if (evicted) evicted->in_cache = 0;
            fresh->in_cache = 1;
            gTrigCache[chosen] = fresh;
        } else {
            /* All cache slots actively pinned; release_trig_table() will free fresh */
            fresh->in_cache = 0;
        }
    }

    vr180_unlock(&gStateLock);

    if (wasHit) {
        free_trig_table(fresh);
    } else if (evicted) {
        free_trig_table(evicted);
    }

    if (outCacheHit) *outCacheHit = wasHit;
    return result;
}

static void release_trig_table(const vr180_trig_table_t *ct) {
    vr180_trig_table_t *t = (vr180_trig_table_t *)ct;
    if (!t) return;

    int shouldFree = 0;
    vr180_lock(&gStateLock);
    t->refcount--;
    if (!t->in_cache && t->refcount <= 0) {
        shouldFree = 1;
    }
    vr180_unlock(&gStateLock);

    if (shouldFree) {
        free_trig_table(t);
    }
}

static void destroy_trig_cache_and_logs(void) {
    vr180_trig_table_t *toFree[VR180_TRIG_CACHE_SLOTS];
    int freeCount = 0;

    vr180_lock(&gStateLock);
    for (int i = 0; i < VR180_TRIG_CACHE_SLOTS; i++) {
        vr180_trig_table_t *slot = gTrigCache[i];
        if (slot) {
            slot->in_cache = 0;
            gTrigCache[i] = NULL;
            if (slot->refcount <= 0) {
                toFree[freeCount++] = slot;
            }
        }
    }
    memset(gLogHistory, 0, sizeof(gLogHistory));
    gLogSeq = 0;
    vr180_unlock(&gStateLock);

    for (int i = 0; i < freeCount; i++) {
        free_trig_table(toFree[i]);
    }
}

/* Logs negotiated depth, frame size, render window, alpha mode, and cache status
 * once per distinct (mode, srcW, srcH, winW, winH, isPremult) tuple. */
static void log_render_mode_once(int mode, const char *depthStr,
                                 int srcW, int srcH, int winW, int winH,
                                 int isPremult, int cacheHit) {
    int modeSetting;
    int shouldPrint = 0;

    vr180_lock(&gStateLock);
    modeSetting = gLogMode;
    if (modeSetting == 2) {
        shouldPrint = 1;
    } else if (modeSetting == 1) {
        int found = 0;
        int replaceIdx = 0;
        uint64_t oldest = 0;
        for (int i = 0; i < VR180_LOG_HISTORY; i++) {
            vr180_log_entry_t *e = &gLogHistory[i];
            if (e->valid && e->mode == mode &&
                e->srcW == srcW && e->srcH == srcH &&
                e->winW == winW && e->winH == winH &&
                e->isPremult == isPremult) {
                e->last_used = ++gLogSeq;
                found = 1;
                break;
            }
            if (!e->valid) {
                replaceIdx = i;
                oldest = 0;
            } else if (oldest == 0 || e->last_used < oldest) {
                if (gLogHistory[replaceIdx].valid) {
                    replaceIdx = i;
                    oldest = e->last_used;
                }
            }
        }
        if (!found) {
            vr180_log_entry_t *slot = &gLogHistory[replaceIdx];
            slot->valid     = 1;
            slot->mode      = mode;
            slot->srcW      = srcW;
            slot->srcH      = srcH;
            slot->winW      = winW;
            slot->winH      = winH;
            slot->isPremult = isPremult;
            slot->last_used = ++gLogSeq;
            shouldPrint = 1;
        }
    }
    vr180_unlock(&gStateLock);

    if (shouldPrint) {
        const char *winKind = (winW == srcW && winH == srcH) ? "full" : "sliced";
        fprintf(stderr,
                "[VR180StereoPlacer] depth=%s src=%dx%d win=%dx%d (%s) alpha=%s trig_cache=%s\n",
                depthStr ? depthStr : "unknown",
                srcW, srcH, winW, winH, winKind,
                isPremult ? "premult" : "unpremult",
                cacheHit ? "hit" : "miss");
        fflush(stderr);
    }
}

/* -------------------- Small Numeric Helpers -------------------- */

static inline float clamp01f(float v) {
    if (v <= 0.0f) return 0.0f;
    if (v >= 1.0f) return 1.0f;
    return v;
}

static inline uint16_t clamp_u16(float v) {
    if (v <= 0.0f) return 0;
    if (v >= 65535.0f) return 65535;
    return (uint16_t)(v + 0.5f);
}

static inline uint8_t clamp_u8(float v) {
    if (v <= 0.0f) return 0;
    if (v >= 255.0f) return 255;
    return (uint8_t)(v + 0.5f);
}

static vr180_inst_t *get_instance_data(OfxImageEffectHandle effect) {
    OfxPropertySetHandle effectProps = NULL;
    void *ptr = NULL;
    if (gEffectSuite->getPropertySet(effect, &effectProps) != kOfxStatOK) return NULL;
    if (gPropSuite->propGetPointer(effectProps, kOfxPropInstanceData, 0, &ptr) != kOfxStatOK) return NULL;
    return (vr180_inst_t *)ptr;
}

/* -------------------- Bilinear Sampling (3 depths x 2 alpha modes) -------------------- */

/* Coordinates (s, r) are normalized [0, 1] in OFX Y-up image space: r=0 bottom, r=1 top.
 * srcBase points to pixel (0, 0) of the source buffer, stepped by signed srcRowBytes. */

static inline void sample_f32(const uint8_t *srcBase, ptrdiff_t srcRowBytes,
                              int w, int h, float s, float r, int premult, float *dstPx) {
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
    float w00 = (1.0f - fx) * (1.0f - fy);
    float w10 = fx          * (1.0f - fy);
    float w01 = (1.0f - fx) * fy;
    float w11 = fx          * fy;

    const float *row0 = (const float *)(srcBase + (ptrdiff_t)y0 * srcRowBytes);
    const float *row1 = (const float *)(srcBase + (ptrdiff_t)y1 * srcRowBytes);
    const float *p00 = row0 + (size_t)x0 * 4u;
    const float *p10 = row0 + (size_t)x1 * 4u;
    const float *p01 = row1 + (size_t)x0 * 4u;
    const float *p11 = row1 + (size_t)x1 * 4u;

    if (premult) {
        /* Unclamped RGB preserves HDR highlights (>1.0) and wide-gamut values (<0.0) */
        dstPx[0] = p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11;
        dstPx[1] = p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11;
        dstPx[2] = p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11;
        dstPx[3] = clamp01f(p00[3] * w00 + p10[3] * w10 + p01[3] * w01 + p11[3] * w11);
    } else {
        /* Alpha-weighted RGB prevents dark halos around straight-alpha anti-aliased text */
        float aw00 = w00 * clamp01f(p00[3]);
        float aw10 = w10 * clamp01f(p10[3]);
        float aw01 = w01 * clamp01f(p01[3]);
        float aw11 = w11 * clamp01f(p11[3]);
        float a_sum = aw00 + aw10 + aw01 + aw11;
        if (a_sum <= 1e-6f) return;

        float inv_a = 1.0f / a_sum;
        dstPx[0] = (p00[0] * aw00 + p10[0] * aw10 + p01[0] * aw01 + p11[0] * aw11) * inv_a;
        dstPx[1] = (p00[1] * aw00 + p10[1] * aw10 + p01[1] * aw01 + p11[1] * aw11) * inv_a;
        dstPx[2] = (p00[2] * aw00 + p10[2] * aw10 + p01[2] * aw01 + p11[2] * aw11) * inv_a;
        dstPx[3] = clamp01f(a_sum);
    }
}

static inline void sample_u16(const uint8_t *srcBase, ptrdiff_t srcRowBytes,
                              int w, int h, float s, float r, int premult, uint16_t *dstPx) {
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
    float w00 = (1.0f - fx) * (1.0f - fy);
    float w10 = fx          * (1.0f - fy);
    float w01 = (1.0f - fx) * fy;
    float w11 = fx          * fy;

    const uint16_t *row0 = (const uint16_t *)(srcBase + (ptrdiff_t)y0 * srcRowBytes);
    const uint16_t *row1 = (const uint16_t *)(srcBase + (ptrdiff_t)y1 * srcRowBytes);
    const uint16_t *p00 = row0 + (size_t)x0 * 4u;
    const uint16_t *p10 = row0 + (size_t)x1 * 4u;
    const uint16_t *p01 = row1 + (size_t)x0 * 4u;
    const uint16_t *p11 = row1 + (size_t)x1 * 4u;

    if (premult) {
        dstPx[0] = clamp_u16(p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11);
        dstPx[1] = clamp_u16(p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11);
        dstPx[2] = clamp_u16(p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11);
        dstPx[3] = clamp_u16(p00[3] * w00 + p10[3] * w10 + p01[3] * w01 + p11[3] * w11);
    } else {
        float aw00 = w00 * (float)p00[3];
        float aw10 = w10 * (float)p10[3];
        float aw01 = w01 * (float)p01[3];
        float aw11 = w11 * (float)p11[3];
        float a_sum = aw00 + aw10 + aw01 + aw11;
        if (a_sum <= 1e-4f) return;

        float inv_a = 1.0f / a_sum;
        dstPx[0] = clamp_u16((p00[0] * aw00 + p10[0] * aw10 + p01[0] * aw01 + p11[0] * aw11) * inv_a);
        dstPx[1] = clamp_u16((p00[1] * aw00 + p10[1] * aw10 + p01[1] * aw01 + p11[1] * aw11) * inv_a);
        dstPx[2] = clamp_u16((p00[2] * aw00 + p10[2] * aw10 + p01[2] * aw01 + p11[2] * aw11) * inv_a);
        dstPx[3] = clamp_u16(a_sum);
    }
}

static inline void sample_u8(const uint8_t *srcBase, ptrdiff_t srcRowBytes,
                             int w, int h, float s, float r, int premult, uint8_t *dstPx) {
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
    float w00 = (1.0f - fx) * (1.0f - fy);
    float w10 = fx          * (1.0f - fy);
    float w01 = (1.0f - fx) * fy;
    float w11 = fx          * fy;

    const uint8_t *row0 = srcBase + (ptrdiff_t)y0 * srcRowBytes;
    const uint8_t *row1 = srcBase + (ptrdiff_t)y1 * srcRowBytes;
    const uint8_t *p00 = row0 + (size_t)x0 * 4u;
    const uint8_t *p10 = row0 + (size_t)x1 * 4u;
    const uint8_t *p01 = row1 + (size_t)x0 * 4u;
    const uint8_t *p11 = row1 + (size_t)x1 * 4u;

    if (premult) {
        dstPx[0] = clamp_u8(p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11);
        dstPx[1] = clamp_u8(p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11);
        dstPx[2] = clamp_u8(p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11);
        dstPx[3] = clamp_u8(p00[3] * w00 + p10[3] * w10 + p01[3] * w01 + p11[3] * w11);
    } else {
        float aw00 = w00 * (float)p00[3];
        float aw10 = w10 * (float)p10[3];
        float aw01 = w01 * (float)p01[3];
        float aw11 = w11 * (float)p11[3];
        float a_sum = aw00 + aw10 + aw01 + aw11;
        if (a_sum <= 1e-4f) return;

        float inv_a = 1.0f / a_sum;
        dstPx[0] = clamp_u8((p00[0] * aw00 + p10[0] * aw10 + p01[0] * aw01 + p11[0] * aw11) * inv_a);
        dstPx[1] = clamp_u8((p00[1] * aw00 + p10[1] * aw10 + p01[1] * aw01 + p11[1] * aw11) * inv_a);
        dstPx[2] = clamp_u8((p00[2] * aw00 + p10[2] * aw10 + p01[2] * aw01 + p11[2] * aw11) * inv_a);
        dstPx[3] = clamp_u8(a_sum);
    }
}

/* -------------------- Parameter Helper -------------------- */

static OfxStatus define_double_param(OfxParamSetHandle paramSet,
                                     const char *name, const char *label, const char *hint,
                                     double defVal, double minVal, double maxVal,
                                     double inc, int digits) {
    OfxPropertySetHandle p = NULL;
    OfxStatus st = gParamSuite->paramDefine(paramSet, kOfxParamTypeDouble, name, &p);
    if (st != kOfxStatOK || !p) return st;

    gPropSuite->propSetString(p, kOfxPropLabel, 0, label);
    gPropSuite->propSetString(p, kOfxParamPropHint, 0, hint);
    gPropSuite->propSetString(p, kOfxParamPropDoubleType, 0, kOfxParamDoubleTypePlain);
    gPropSuite->propSetDouble(p, kOfxParamPropDefault, 0, defVal);
    gPropSuite->propSetDouble(p, kOfxParamPropMin, 0, minVal);
    gPropSuite->propSetDouble(p, kOfxParamPropMax, 0, maxVal);
    gPropSuite->propSetDouble(p, kOfxParamPropDisplayMin, 0, minVal);
    gPropSuite->propSetDouble(p, kOfxParamPropDisplayMax, 0, maxVal);
    gPropSuite->propSetDouble(p, kOfxParamPropIncrement, 0, inc);
    gPropSuite->propSetInt(p, kOfxParamPropDigits, 0, digits);
    gPropSuite->propSetInt(p, kOfxParamPropAnimates, 0, 1);
    return kOfxStatOK;
}

/* -------------------- OpenFX Action Handlers -------------------- */

static OfxStatus on_load(void) {
    if (!gHost || !gHost->fetchSuite) return kOfxStatErrMissingHostFeature;
    gPropSuite   = (const OfxPropertySuiteV1 *)gHost->fetchSuite(gHost->host, kOfxPropertySuite, 1);
    gEffectSuite = (const OfxImageEffectSuiteV1 *)gHost->fetchSuite(gHost->host, kOfxImageEffectSuite, 1);
    gParamSuite  = (const OfxParameterSuiteV1 *)gHost->fetchSuite(gHost->host, kOfxParameterSuite, 1);
    if (!gPropSuite || !gEffectSuite || !gParamSuite) return kOfxStatErrMissingHostFeature;

    const char *env = getenv("VR180_OFX_LOG");
    vr180_lock(&gStateLock);
    if (env && strcmp(env, "0") == 0) {
        gLogMode = 0;
    } else if (env && strcmp(env, "all") == 0) {
        gLogMode = 2;
    } else {
        gLogMode = 1;
    }
    vr180_unlock(&gStateLock);

    return kOfxStatOK;
}

static OfxStatus on_unload(void) {
    destroy_trig_cache_and_logs();
    return kOfxStatOK;
}

static OfxStatus on_describe(OfxImageEffectHandle effect) {
    OfxPropertySetHandle props = NULL;
    OfxStatus st = gEffectSuite->getPropertySet(effect, &props);
    if (st != kOfxStatOK) return st;

    gPropSuite->propSetString(props, kOfxPropLabel, 0, "VR180 Stereo Placer");
    gPropSuite->propSetString(props, kOfxImageEffectPluginPropGrouping, 0, "VR180");
    gPropSuite->propSetString(props, kOfxPropPluginDescription, 0,
        "Places flat rectilinear overlays onto SBS VR180 eyes at a chosen 3D distance.");

    gPropSuite->propSetString(props, kOfxImageEffectPropSupportedContexts, 0, kOfxImageEffectContextFilter);

    /* Priority order: 32-bit float, then 16-bit short, then optional 8-bit byte.
     * Build with -DVR180_NO_BYTE_DEPTH to refuse 8-bit timelines outright. */
    gPropSuite->propSetString(props, kOfxImageEffectPropSupportedPixelDepths, 0, kOfxBitDepthFloat);
    gPropSuite->propSetString(props, kOfxImageEffectPropSupportedPixelDepths, 1, kOfxBitDepthShort);
#ifndef VR180_NO_BYTE_DEPTH
    gPropSuite->propSetString(props, kOfxImageEffectPropSupportedPixelDepths, 2, kOfxBitDepthByte);
#endif

    gPropSuite->propSetInt(props, kOfxImageEffectPluginPropSingleInstance, 0, 0);
    gPropSuite->propSetInt(props, kOfxImageEffectPluginPropHostFrameThreading, 0, 0);
    gPropSuite->propSetInt(props, kOfxImageEffectPluginPropFieldRenderTwiceAlways, 0, 0);
    gPropSuite->propSetInt(props, kOfxImageEffectPropSupportsMultiResolution, 0, 0);
    gPropSuite->propSetInt(props, kOfxImageEffectPropSupportsTiles, 0, 0);
    gPropSuite->propSetInt(props, kOfxImageEffectPropTemporalClipAccess, 0, 0);
    gPropSuite->propSetInt(props, kOfxImageEffectPropSupportsMultipleClipPARs, 0, 0);
    gPropSuite->propSetInt(props, kOfxImageEffectPropSupportsMultipleClipDepths, 0, 0);
    gPropSuite->propSetString(props, kOfxImageEffectPluginRenderThreadSafety, 0, kOfxImageEffectRenderFullySafe);
    return kOfxStatOK;
}

static OfxStatus on_describe_in_context(OfxImageEffectHandle effect, OfxPropertySetHandle inArgs) {
    char *context = NULL;
    if (gPropSuite->propGetString(inArgs, kOfxImageEffectPropContext, 0, &context) != kOfxStatOK ||
        !context || strcmp(context, kOfxImageEffectContextFilter) != 0) {
        return kOfxStatErrUnsupported;
    }

    OfxPropertySetHandle clipProps = NULL;
    gEffectSuite->clipDefine(effect, kOfxImageEffectOutputClipName, &clipProps);
    gPropSuite->propSetString(clipProps, kOfxImageEffectPropSupportedComponents, 0, kOfxImageComponentRGBA);

    gEffectSuite->clipDefine(effect, kOfxImageEffectSimpleSourceClipName, &clipProps);
    gPropSuite->propSetString(clipProps, kOfxImageEffectPropSupportedComponents, 0, kOfxImageComponentRGBA);

    OfxParamSetHandle paramSet = NULL;
    OfxStatus st = gEffectSuite->getParamSet(effect, &paramSet);
    if (st != kOfxStatOK || !paramSet) return st;

    define_double_param(paramSet, "yaw",      "Yaw (deg)",            "Horizontal angle (-90 to +90 deg)",      0.0,  -90.0,  90.0, 0.5, 1);
    define_double_param(paramSet, "pitch",    "Pitch (deg)",          "Vertical angle (-90 to +90 deg)",        0.0,  -90.0,  90.0, 0.5, 1);
    define_double_param(paramSet, "roll",     "Roll (deg)",           "Tilt angle (-180 to +180 deg)",          0.0, -180.0, 180.0, 0.5, 1);
    define_double_param(paramSet, "hfov",     "Horizontal FOV (deg)", "Overlay angular width (10 to 150 deg)", 90.0,   10.0, 150.0, 1.0, 1);
    define_double_param(paramSet, "distance", "Distance (m)",         "Virtual viewing distance (0.1 to 20 m)", 3.0,    0.1,  20.0, 0.05, 2);
    define_double_param(paramSet, "ipd",      "IPD (mm)",             "Interpupillary distance (50 to 75 mm)", 63.0,   50.0,  75.0, 0.5, 1);

    OfxPropertySetHandle infProps = NULL;
    if (gParamSuite->paramDefine(paramSet, kOfxParamTypeBoolean, "infinity", &infProps) == kOfxStatOK && infProps) {
        gPropSuite->propSetString(infProps, kOfxPropLabel, 0, "Lock at Infinity");
        gPropSuite->propSetString(infProps, kOfxParamPropHint, 0, "Force optical infinity (zero stereo disparity)");
        gPropSuite->propSetInt(infProps, kOfxParamPropDefault, 0, 0);
        gPropSuite->propSetInt(infProps, kOfxParamPropAnimates, 0, 0);
    }

    return kOfxStatOK;
}

static OfxStatus on_create_instance(OfxImageEffectHandle effect) {
    vr180_inst_t *inst = (vr180_inst_t *)calloc(1, sizeof(vr180_inst_t));
    if (!inst) return kOfxStatErrMemory;

    OfxParamSetHandle paramSet = NULL;
    OfxPropertySetHandle effectProps = NULL;
    if (gEffectSuite->getPropertySet(effect, &effectProps) != kOfxStatOK ||
        gEffectSuite->getParamSet(effect, &paramSet) != kOfxStatOK ||
        gEffectSuite->clipGetHandle(effect, kOfxImageEffectSimpleSourceClipName, &inst->srcClip, NULL) != kOfxStatOK ||
        gEffectSuite->clipGetHandle(effect, kOfxImageEffectOutputClipName, &inst->dstClip, NULL) != kOfxStatOK ||
        gParamSuite->paramGetHandle(paramSet, "yaw",      &inst->pYaw,   NULL) != kOfxStatOK ||
        gParamSuite->paramGetHandle(paramSet, "pitch",    &inst->pPitch, NULL) != kOfxStatOK ||
        gParamSuite->paramGetHandle(paramSet, "roll",     &inst->pRoll,  NULL) != kOfxStatOK ||
        gParamSuite->paramGetHandle(paramSet, "hfov",     &inst->pHfov,  NULL) != kOfxStatOK ||
        gParamSuite->paramGetHandle(paramSet, "distance", &inst->pDist,  NULL) != kOfxStatOK ||
        gParamSuite->paramGetHandle(paramSet, "ipd",      &inst->pIpd,   NULL) != kOfxStatOK ||
        gParamSuite->paramGetHandle(paramSet, "infinity", &inst->pInf,   NULL) != kOfxStatOK) {
        free(inst);
        return kOfxStatFailed;
    }

    gPropSuite->propSetPointer(effectProps, kOfxPropInstanceData, 0, inst);
    return kOfxStatOK;
}

static OfxStatus on_destroy_instance(OfxImageEffectHandle effect) {
    vr180_inst_t *inst = get_instance_data(effect);
    if (inst) free(inst);
    return kOfxStatOK;
}

static OfxStatus on_get_clip_preferences(OfxImageEffectHandle effect, OfxPropertySetHandle outArgs) {
    vr180_inst_t *inst = get_instance_data(effect);
    if (!inst) return kOfxStatErrBadHandle;

    OfxPropertySetHandle srcClipProps = NULL;
    char *srcPremult = NULL;
    gEffectSuite->clipGetPropertySet(inst->srcClip, &srcClipProps);
    if (srcClipProps) {
        gPropSuite->propGetString(srcClipProps, kOfxImageEffectPropPreMultiplication, 0, &srcPremult);
    }

    /* Output always contains transparent regions outside the virtual billboard (never Opaque) */
    const char *outPremult = (srcPremult && strcmp(srcPremult, kOfxImagePreMultiplied) == 0)
        ? kOfxImagePreMultiplied
        : kOfxImageUnPreMultiplied;
    gPropSuite->propSetString(outArgs, kOfxImageEffectPropPreMultiplication, 0, outPremult);
    return kOfxStatOK;
}

static OfxStatus on_render(OfxImageEffectHandle effect, OfxPropertySetHandle inArgs) {
    vr180_inst_t *inst = get_instance_data(effect);
    if (!inst) return kOfxStatErrBadHandle;

    OfxTime time = 0.0;
    OfxRectI rw = {0, 0, 0, 0};
    gPropSuite->propGetDouble(inArgs, kOfxPropTime, 0, &time);
    gPropSuite->propGetIntN(inArgs, kOfxImageEffectPropRenderWindow, 4, &rw.x1);

    double yawDeg = 0.0, pitchDeg = 0.0, rollDeg = 0.0;
    double hfovDeg = 90.0, distM = 3.0, ipdMm = 63.0;
    int isInf = 0;

    gParamSuite->paramGetValueAtTime(inst->pYaw,   time, &yawDeg);
    gParamSuite->paramGetValueAtTime(inst->pPitch, time, &pitchDeg);
    gParamSuite->paramGetValueAtTime(inst->pRoll,  time, &rollDeg);
    gParamSuite->paramGetValueAtTime(inst->pHfov,  time, &hfovDeg);
    gParamSuite->paramGetValueAtTime(inst->pDist,  time, &distM);
    gParamSuite->paramGetValueAtTime(inst->pIpd,   time, &ipdMm);
    gParamSuite->paramGetValueAtTime(inst->pInf,   time, &isInf);

    OfxPropertySetHandle srcImg = NULL;
    OfxPropertySetHandle dstImg = NULL;
    OfxStatus st = kOfxStatOK;

    if (gEffectSuite->clipGetImage(inst->srcClip, time, NULL, &srcImg) != kOfxStatOK || !srcImg) {
        return kOfxStatFailed;
    }
    if (gEffectSuite->clipGetImage(inst->dstClip, time, NULL, &dstImg) != kOfxStatOK || !dstImg) {
        gEffectSuite->clipReleaseImage(srcImg);
        return kOfxStatFailed;
    }

    void *srcData = NULL, *dstData = NULL;
    int srcRowBytesInt = 0, dstRowBytesInt = 0;
    OfxRectI srcBounds = {0, 0, 0, 0}, dstBounds = {0, 0, 0, 0};
    char *srcDepth = NULL, *dstDepth = NULL;
    char *srcComp = NULL, *dstComp = NULL;
    char *srcPremultStr = NULL;

    gPropSuite->propGetPointer(srcImg, kOfxImagePropData, 0, &srcData);
    gPropSuite->propGetInt(srcImg, kOfxImagePropRowBytes, 0, &srcRowBytesInt);
    gPropSuite->propGetIntN(srcImg, kOfxImagePropBounds, 4, &srcBounds.x1);
    gPropSuite->propGetString(srcImg, kOfxImageEffectPropPixelDepth, 0, &srcDepth);
    gPropSuite->propGetString(srcImg, kOfxImageEffectPropComponents, 0, &srcComp);
    gPropSuite->propGetString(srcImg, kOfxImageEffectPropPreMultiplication, 0, &srcPremultStr);

    gPropSuite->propGetPointer(dstImg, kOfxImagePropData, 0, &dstData);
    gPropSuite->propGetInt(dstImg, kOfxImagePropRowBytes, 0, &dstRowBytesInt);
    gPropSuite->propGetIntN(dstImg, kOfxImagePropBounds, 4, &dstBounds.x1);
    gPropSuite->propGetString(dstImg, kOfxImageEffectPropPixelDepth, 0, &dstDepth);
    gPropSuite->propGetString(dstImg, kOfxImageEffectPropComponents, 0, &dstComp);

    if (!srcData || !dstData || !srcDepth || !dstDepth || !srcComp || !dstComp ||
        strcmp(srcDepth, dstDepth) != 0 ||
        strcmp(srcComp, kOfxImageComponentRGBA) != 0 ||
        strcmp(dstComp, kOfxImageComponentRGBA) != 0) {
        st = kOfxStatErrValue;
        goto cleanup_images;
    }

    int mode = -1;
    int bpp = 0;
    if (strcmp(srcDepth, kOfxBitDepthFloat) == 0)      { mode = 0; bpp = 16; }
    else if (strcmp(srcDepth, kOfxBitDepthShort) == 0) { mode = 1; bpp = 8; }
    else if (strcmp(srcDepth, kOfxBitDepthByte) == 0)  { mode = 2; bpp = 4; }
    else {
        st = kOfxStatErrValue;
        goto cleanup_images;
    }

    const int srcW = srcBounds.x2 - srcBounds.x1;
    const int srcH = srcBounds.y2 - srcBounds.y1;
    const int halfW = srcW / 2;
    if (srcW < 2 || srcH < 1) goto cleanup_images;

    /* Clamp render window to dstBounds so writes are strictly in bounds */
    const int winX1 = (rw.x1 > dstBounds.x1) ? rw.x1 : dstBounds.x1;
    const int winY1 = (rw.y1 > dstBounds.y1) ? rw.y1 : dstBounds.y1;
    const int winX2 = (rw.x2 < dstBounds.x2) ? rw.x2 : dstBounds.x2;
    const int winY2 = (rw.y2 < dstBounds.y2) ? rw.y2 : dstBounds.y2;
    if (winX1 >= winX2 || winY1 >= winY2) goto cleanup_images;

    const int winW = winX2 - winX1;
    const int winH = winY2 - winY1;
    const int isPremult = (srcPremultStr && strcmp(srcPremultStr, kOfxImagePreMultiplied) == 0);

    const uint8_t *srcBase = (const uint8_t *)srcData;
    uint8_t *dstBase = (uint8_t *)dstData;
    ptrdiff_t srcRowBytes = (ptrdiff_t)srcRowBytesInt;
    ptrdiff_t dstRowBytes = (ptrdiff_t)dstRowBytesInt;
    uint8_t *scratch = NULL;

    /* Safety fallback if a host ever aliases src and dst buffers */
    if (srcBase == dstBase) {
        size_t stride = (size_t)srcW * (size_t)bpp;
        scratch = (uint8_t *)malloc(stride * (size_t)srcH);
        if (!scratch) {
            st = kOfxStatErrMemory;
            goto cleanup_images;
        }
        for (int y = 0; y < srcH; y++) {
            memcpy(scratch + (size_t)y * stride, srcBase + (ptrdiff_t)y * srcRowBytes, stride);
        }
        srcBase = scratch;
        srcRowBytes = (ptrdiff_t)stride;
    }

    int cacheHit = 0;
    const vr180_trig_table_t *trig = acquire_trig_table(srcW, srcH, halfW, &cacheHit);
    if (!trig) {
        free(scratch);
        st = kOfxStatErrMemory;
        goto cleanup_images;
    }

    log_render_mode_once(mode, srcDepth, srcW, srcH, winW, winH, isPremult, cacheHit);

    /* Clear render window to transparent black (0, 0, 0, 0) */
    const size_t clearBytes = (size_t)winW * (size_t)bpp;
    for (int y = winY1; y < winY2; y++) {
        uint8_t *rowPtr = dstBase + (ptrdiff_t)(y - dstBounds.y1) * dstRowBytes
                                  + (ptrdiff_t)(winX1 - dstBounds.x1) * (ptrdiff_t)bpp;
        memset(rowPtr, 0, clearBytes);
    }

    /* Viewer-relative basis (+X right, +Y up, +Z forward) */
    const double deg2rad = M_PI / 180.0;
    const float yaw   = (float)(yawDeg   * deg2rad);
    const float pitch = (float)(pitchDeg * deg2rad);
    const float roll  = (float)(rollDeg  * deg2rad);
    const float hfov  = (float)(hfovDeg  * deg2rad);

    const float dist = isInf ? 1.0f : (float)((distM < 0.05) ? 0.05 : distM);
    const float ipd  = isInf ? 0.0f : (float)(ipdMm * 0.001);

    const float wp = 2.0f * dist * tanf(0.5f * hfov);
    const float hp = wp * ((float)srcH / (float)srcW);
    const float inv_wp = 1.0f / wp;
    const float inv_hp = 1.0f / hp;

    const float cos_y = cosf(yaw),   sin_y = sinf(yaw);
    const float cos_p = cosf(pitch), sin_p = sinf(pitch);
    const float cos_r = cosf(roll),  sin_r = sinf(roll);

    /* Forward normal (+pitch tilts UP toward +Y, +yaw turns RIGHT toward +X) */
    const float fwdx =  cos_p * sin_y;
    const float fwdy =  sin_p;
    const float fwdz =  cos_p * cos_y;

    const float r2x =  cos_y,          r2y = 0.0f,  r2z = -sin_y;
    const float u2x = -sin_p * sin_y,  u2y = cos_p, u2z = -sin_p * cos_y;

    /* Clockwise viewer-relative roll around fwd */
    const float rtx = r2x * cos_r - u2x * sin_r;
    const float rty = r2y * cos_r - u2y * sin_r;
    const float rtz = r2z * cos_r - u2z * sin_r;

    const float upx = r2x * sin_r + u2x * cos_r;
    const float upy = r2y * sin_r + u2y * cos_r;
    const float upz = r2z * sin_r + u2z * cos_r;

    const float p0x = dist * fwdx;
    const float p0y = dist * fwdy;
    const float p0z = dist * fwdz;

    const int pad = (int)((float)halfW * 0.04f) + 24;

    for (int eye = 0; eye < 2; eye++) {
        const float ex = (eye == 0) ? (-0.5f * ipd) : (0.5f * ipd);
        const int x0Global = srcBounds.x1 + eye * halfW;

        const float num = dist - ex * fwdx;
        const float rel_ex = ex - p0x;
        const float rel_ey = -p0y;
        const float rel_ez = -p0z;

        /* Tight 5x5 projected bounding box (falls back near poles or behind eye) */
        int lx_min = halfW, lx_max = -1;
        int ry_min = srcH,  ry_max = -1;
        int full_scan = 0;

        for (int gy = 0; gy <= 4 && !full_scan; gy++) {
            float gv = ((float)gy * 0.25f - 0.5f) * hp;
            for (int gx = 0; gx <= 4; gx++) {
                float gu = ((float)gx * 0.25f - 0.5f) * wp;
                float vx = (p0x + gu * rtx + gv * upx) - ex;
                float vy = (p0y + gu * rty + gv * upy);
                float vz = (p0z + gu * rtz + gv * upz);
                float len = sqrtf(vx * vx + vy * vy + vz * vz);
                if (vz <= 1e-4f || len <= 1e-5f || fabsf(vy / len) > 0.85f) {
                    full_scan = 1;
                    break;
                }
                float lon = atan2f(vx, vz);
                float lat = asinf(vy / len);
                int lx_p = (int)((lon / (float)M_PI + 0.5f) * (float)halfW);
                int ry_p = (int)((lat / (float)M_PI + 0.5f) * (float)srcH);
                if (lx_p < lx_min) lx_min = lx_p;
                if (lx_p > lx_max) lx_max = lx_p;
                if (ry_p < ry_min) ry_min = ry_p;
                if (ry_p > ry_max) ry_max = ry_p;
            }
        }

        if (full_scan) {
            lx_min = 0; lx_max = halfW - 1;
            ry_min = 0; ry_max = srcH - 1;
        } else {
            lx_min -= pad; lx_max += pad;
            ry_min -= pad; ry_max += pad;
        }

        /* Intersect bounding box against active render window & eye bounds */
        int loX = winX1 - x0Global;
        int hiX = (winX2 - 1) - x0Global;
        int loY = winY1 - srcBounds.y1;
        int hiY = (winY2 - 1) - srcBounds.y1;

        if (lx_min < 0) lx_min = 0;
        if (lx_min < loX) lx_min = loX;
        if (lx_max >= halfW) lx_max = halfW - 1;
        if (lx_max > hiX) lx_max = hiX;
        if (ry_min < 0) ry_min = 0;
        if (ry_min < loY) ry_min = loY;
        if (ry_max >= srcH) ry_max = srcH - 1;
        if (ry_max > hiY) ry_max = hiY;
        if (lx_min > lx_max || ry_min > ry_max) continue;

        for (int ry = ry_min; ry <= ry_max; ry++) {
            if ((ry & 63) == 0 && gEffectSuite->abort(effect)) {
                goto cleanup_all;
            }
            const float cb = trig->cos_lat[ry];
            const float sb = trig->sin_lat[ry];
            const int yGlobal = srcBounds.y1 + ry;
            uint8_t *dstRow = dstBase + (ptrdiff_t)(yGlobal - dstBounds.y1) * dstRowBytes
                                      + (ptrdiff_t)(x0Global - dstBounds.x1) * (ptrdiff_t)bpp;

            for (int lx = lx_min; lx <= lx_max; lx++) {
                const float rayx = cb * trig->sin_lon[lx];
                const float rayy = sb;
                const float rayz = cb * trig->cos_lon[lx];

                const float denom = rayx * fwdx + rayy * fwdy + rayz * fwdz;
                if (denom <= 1e-6f) continue;

                const float t = num / denom;
                if (t <= 0.0f) continue;

                const float qx = rel_ex + t * rayx;
                const float qy = rel_ey + t * rayy;
                const float qz = rel_ez + t * rayz;

                const float s = (qx * rtx + qy * rty + qz * rtz) * inv_wp + 0.5f;
                if (s < 0.0f || s > 1.0f) continue;

                const float r = (qx * upx + qy * upy + qz * upz) * inv_hp + 0.5f;
                if (r < 0.0f || r > 1.0f) continue;

                uint8_t *dstPx = dstRow + (ptrdiff_t)lx * (ptrdiff_t)bpp;
                if (mode == 0) {
                    sample_f32(srcBase, srcRowBytes, srcW, srcH, s, r, isPremult, (float *)dstPx);
                } else if (mode == 1) {
                    sample_u16(srcBase, srcRowBytes, srcW, srcH, s, r, isPremult, (uint16_t *)dstPx);
                } else {
                    sample_u8(srcBase, srcRowBytes, srcW, srcH, s, r, isPremult, dstPx);
                }
            }
        }
    }

cleanup_all:
    release_trig_table(trig);
    free(scratch);
cleanup_images:
    gEffectSuite->clipReleaseImage(dstImg);
    gEffectSuite->clipReleaseImage(srcImg);
    return st;
}

/* -------------------- OpenFX Plugin Registration -------------------- */

static void set_host(OfxHost *host) {
    gHost = host;
}

static OfxStatus plugin_main(const char *action, const void *handle,
                             OfxPropertySetHandle inArgs, OfxPropertySetHandle outArgs) {
    if (!action) return kOfxStatReplyDefault;

    if (strcmp(action, kOfxActionLoad) == 0)                          return on_load();
    if (strcmp(action, kOfxActionUnload) == 0)                        return on_unload();
    if (strcmp(action, kOfxActionDescribe) == 0)                      return on_describe((OfxImageEffectHandle)handle);
    if (strcmp(action, kOfxImageEffectActionDescribeInContext) == 0)  return on_describe_in_context((OfxImageEffectHandle)handle, inArgs);
    if (strcmp(action, kOfxActionCreateInstance) == 0)                return on_create_instance((OfxImageEffectHandle)handle);
    if (strcmp(action, kOfxActionDestroyInstance) == 0)               return on_destroy_instance((OfxImageEffectHandle)handle);
    if (strcmp(action, kOfxImageEffectActionGetClipPreferences) == 0) return on_get_clip_preferences((OfxImageEffectHandle)handle, outArgs);
    if (strcmp(action, kOfxImageEffectActionRender) == 0)             return on_render((OfxImageEffectHandle)handle, inArgs);

    return kOfxStatReplyDefault;
}

static OfxPlugin gPlugin = {
    kOfxImageEffectPluginApi,
    kOfxImageEffectPluginApiVersion,
    PLUGIN_ID,
    1,
    1,
    set_host,
    plugin_main
};

OfxExport int OfxGetNumberOfPlugins(void) {
    return 1;
}

OfxExport OfxPlugin *OfxGetPlugin(int nth) {
    return (nth == 0) ? &gPlugin : NULL;
}
