/* engine.h - host-independent VR180 face blur engine (MIT License) */
#ifndef FB_ENGINE_H
#define FB_ENGINE_H
#include <stddef.h>
#include <stdint.h>

/* Image in top-down row order. depth is bits per component: 8, 16, or 32 (float 0..1). */
typedef struct FbImage {
    void *base;
    ptrdiff_t stride;
    int w, h, ncomp, depth;
} FbImage;

enum { FB_LAYOUT_VR180_SBS, FB_LAYOUT_VR180_MONO, FB_LAYOUT_FLAT_SBS, FB_LAYOUT_FLAT_MONO, FB_LAYOUT_COUNT };
enum { FB_VIEW_FINAL, FB_VIEW_NUMBERS, FB_VIEW_NUMBERS_NO_BLUR, FB_VIEW_COUNT };
enum { FB_MODE_EXCEPT, FB_MODE_ONLY, FB_MODE_COUNT };
enum { FB_DETAIL_FAST, FB_DETAIL_BALANCED, FB_DETAIL_HIGH, FB_DETAIL_COUNT };
enum { FB_ZONE_OFF, FB_ZONE_BLUR, FB_ZONE_KEEP, FB_ZONE_COUNT };

typedef struct FbParams {
    int view, mode, layout, detail;
    const char *faces;          /* selected face numbers and letters, e.g. "1, 3, B" */
    float strength;             /* 0..100 */
    float coverage;             /* face size multiplier, 1 = detector box */
    float softness;             /* feather width relative to the blurred area */
    float sensitivity;          /* 0..100 */
    float strictness;           /* 0..100, how sure recognition must be */
    int   hold;                 /* frames to keep blurring after a face is lost */
    int   zone;
    float zone_x, zone_y;       /* percent of the (per-eye) view, 0,0 = top-left */
    float zone_size;            /* percent of view height */
    float zone_distance;        /* metres, sets the stereo depth of a manual blur area */
} FbParams;

/* Runs fn(arg, i, thread) for i in [0, count) on the host's threads. */
typedef void (*FbTask)(void *arg, int index, int thread);
typedef struct FbThreads {
    int max_threads;
    void (*run)(struct FbThreads *self, FbTask fn, void *arg, int count);
} FbThreads;

typedef struct FbFaceInfo {     /* per-frame result, for tests and logging */
    float lon, lat, disparity, w, h, roll;
    float score;                /* 0 when the position was predicted, not detected */
    float similarity;
    int track, person, blurred;
    int label;                  /* letter shown instead of a number: 1 = A, 0 = none */
} FbFaceInfo;

typedef struct FbStats { double prepare_ms, detect_ms, track_ms, identify_ms, render_ms; int faces, embeddings; } FbStats;

typedef struct FbEngine FbEngine;

FbEngine *fb_engine_create(void);
void      fb_engine_free(FbEngine *e);
int       fb_engine_render(FbEngine *e, const FbImage *src, const FbImage *dst, double time,
                           const FbParams *p, FbThreads *threads);     /* 0 on success */

/* Face memory: a short text string that the host stores with the project. */
void        fb_engine_set_memory(FbEngine *e, const char *text);
const char *fb_engine_get_memory(FbEngine *e, int *changed);  /* changed: needs storing */

/* A static text drawn on the picture in every view, or NULL. */
void           fb_engine_set_notice(FbEngine *e, const char *text);

int            fb_engine_faces(const FbEngine *e, FbFaceInfo *out, int max);
const FbStats *fb_engine_stats(const FbEngine *e);

/* Loads the shared network weights on first use, frees them on unload. */
void fb_models_release(void);
#endif
