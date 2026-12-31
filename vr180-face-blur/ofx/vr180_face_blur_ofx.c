/*
 * ofx/vr180_face_blur_ofx.c - OpenFX VR180 Face Blur plugin (MIT License)
 *
 * Thin host layer: parameters, images and threads. All processing is in src/.
 *
 * Render safety is declared "unsafe" on purpose. Shotcut/MLT creates a fresh
 * instance for every frame of a thread-safe plugin, which would lose the tracking
 * state. As an "unsafe" plugin it gets one lasting instance and one frame at a
 * time, and spreads each frame over all cores itself.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ofxCore.h"
#include "ofxImageEffect.h"
#include "ofxMultiThread.h"
#include "ofxParam.h"
#include "ofxProperty.h"

#include "../src/engine.h"

#if defined(_WIN32)
  #define OFX_PLUGIN_EXPORT __declspec(dllexport)
#else
  #define OFX_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

static OfxHost               *gHost;
static OfxPropertySuiteV1    *gProp;
static OfxImageEffectSuiteV1 *gEffect;
static OfxParameterSuiteV1   *gParam;
static OfxMultiThreadSuiteV1 *gThread;

typedef enum ParamId {
    P_VIEW, P_MODE, P_FACES, P_STRENGTH, P_COVERAGE, P_SOFTNESS, P_LAYOUT, P_DETAIL, P_SENSITIVITY,
    P_STRICTNESS, P_HOLD, P_ZONE, P_ZONE_X, P_ZONE_Y, P_ZONE_SIZE, P_ZONE_DISTANCE, P_MEMORY, P_COUNT
} ParamId;

typedef struct ParamDef {
    const char *name, *label, *hint;
    char type;                      /* c = choice, d = double, i = integer, s = string */
    int animates;
    double def, min, max;
    const char *options[5];
} ParamDef;

/* Projects store parameter names and choice labels: do not rename them. */
static const ParamDef kParams[P_COUNT] = {
    [P_VIEW] = {"view", "View", "Use a Setup view to see the number of each face, then switch back to Final Result to export.",
        'c', 0, FB_VIEW_FINAL, 0, 0, {"Final Result", "Setup: Face Numbers", "Setup: Face Numbers (Blur Off)"}},
    [P_MODE] = {"mode", "Blur", "Who gets blurred. With no face numbers listed, the first choice blurs everyone.",
        'c', 0, FB_MODE_EXCEPT, 0, 0, {"Everyone Except Listed Faces", "Only Listed Faces"}},
    [P_FACES] = {"faces", "Face Numbers", "Numbers and letters from the Setup view, for example: 1, 3, B", 's', 0, 0, 0, 0, {0}},
    [P_STRENGTH] = {"strength", "Blur Strength", "Every setting hides the face permanently; higher values also remove skin tones and shading.",
        'd', 1, 50, 0, 100, {0}},
    [P_COVERAGE] = {"coverage", "Blur Size (%)", "Size of the blurred area relative to the detected face. Raise it to cover hair and ears.",
        'd', 1, 135, 100, 250, {0}},
    [P_SOFTNESS] = {"softness", "Edge Softness", "Width of the soft edge outside the blurred area.", 'd', 1, 40, 0, 100, {0}},
    [P_LAYOUT] = {"layout", "Video Layout", "How the frame is arranged.", 'c', 0, FB_LAYOUT_VR180_SBS, 0, 0,
        {"VR180 Side-by-Side (3D)", "VR180 Single Eye (2D)", "Flat Side-by-Side (3D)", "Flat (2D)"}},
    [P_DETAIL] = {"detail", "Detection Detail", "High finds smaller and more distant faces. Fast is for close-ups or slower computers.",
        'c', 0, FB_DETAIL_BALANCED, 0, 0, {"Fast", "Balanced", "High"}},
    [P_SENSITIVITY] = {"sensitivity", "Detection Sensitivity", "Raise it if a face is missed. Lower it if other things get blurred.",
        'd', 0, 50, 0, 100, {0}},
    [P_STRICTNESS] = {"strictness", "Recognition Strictness", "Lower it if a listed face is not recognized. Raise it if somebody else is mistaken for a listed face.",
        'd', 0, 50, 0, 100, {0}},
    [P_HOLD] = {"hold", "Hold After Lost (frames)", "Keeps blurring this long after a face turns away or is hidden.", 'i', 0, 20, 0, 120, {0}},
    [P_ZONE] = {"zone", "Manual Area", "A round area that is always blurred, or in which faces are never blurred. It can be keyframed.",
        'c', 0, FB_ZONE_OFF, 0, 0, {"Off", "Always Blur This Area", "Never Blur Faces in This Area"}},
    [P_ZONE_X] = {"zoneX", "Area X (%)", "Horizontal position within one eye's view.", 'd', 1, 50, 0, 100, {0}},
    [P_ZONE_Y] = {"zoneY", "Area Y (%)", "Vertical position, 0 is the top.", 'd', 1, 50, 0, 100, {0}},
    [P_ZONE_SIZE] = {"zoneSize", "Area Size (%)", "Diameter relative to the height of the view.", 'd', 1, 15, 1, 100, {0}},
    [P_ZONE_DISTANCE] = {"zoneDistance", "Area Distance (m)", "3D depth of an always-blurred area: the distance to the person.",
        'd', 1, 2, 0.3, 20, {0}},
    [P_MEMORY] = {"memory", "Face Memory (automatic)", "Filled in by the Setup view so face numbers stay the same everywhere. Reset it to forget all faces.",
        's', 0, 0, 0, 0, {0}},
};

typedef struct Instance {
    OfxImageClipHandle src, dst;
    OfxParamHandle p[P_COUNT];
    FbEngine *engine;
    int detached;                   /* a copy made by the host, which does not receive the user's settings */
    char *memory_seen;              /* last text read from or written to the memory parameter */
} Instance;

/* ---- threads ---- */

typedef struct HostThreads { FbThreads api; FbTask fn; void *arg; int count, next; } HostThreads;

static void thread_main(unsigned int index, unsigned int max, void *arg) {
    HostThreads *t = arg;
    (void)max;
    for (int i; (i = __atomic_fetch_add(&t->next, 1, __ATOMIC_RELAXED)) < t->count;) t->fn(t->arg, i, (int)index);
}

static void host_run(FbThreads *self, FbTask fn, void *arg, int count) {
    HostThreads *t = (HostThreads *)self;
    int n = count < t->api.max_threads ? count : t->api.max_threads;
    if (count <= 0) return;
    t->fn = fn;
    t->arg = arg;
    t->count = count;
    t->next = 0;
    if (n < 2 || gThread->multiThread(thread_main, (unsigned)n, t) != kOfxStatOK) thread_main(0, 1, t);
}

static void host_threads(HostThreads *t) {
    unsigned int n = 1;
    memset(t, 0, sizeof *t);
    if (gThread && gThread->multiThread && gThread->multiThreadNumCPUs) gThread->multiThreadNumCPUs(&n);
    t->api.max_threads = n < 1 ? 1 : (n > 64 ? 64 : (int)n);
    t->api.run = host_run;
}

/* ---- actions ---- */

static OfxStatus action_load(void) {
    if (!gHost) return kOfxStatErrMissingHostFeature;
    gProp   = (OfxPropertySuiteV1 *)gHost->fetchSuite(gHost->host, kOfxPropertySuite, 1);
    gEffect = (OfxImageEffectSuiteV1 *)gHost->fetchSuite(gHost->host, kOfxImageEffectSuite, 1);
    gParam  = (OfxParameterSuiteV1 *)gHost->fetchSuite(gHost->host, kOfxParameterSuite, 1);
    gThread = (OfxMultiThreadSuiteV1 *)gHost->fetchSuite(gHost->host, kOfxMultiThreadSuite, 1);
    return gProp && gEffect && gParam ? kOfxStatOK : kOfxStatErrMissingHostFeature;
}

static OfxStatus action_describe(OfxImageEffectHandle effect) {
    OfxPropertySetHandle p;
    gEffect->getPropertySet(effect, &p);
    gProp->propSetString(p, kOfxPropLabel, 0, "VR180 Face Blur");
    gProp->propSetString(p, kOfxPropShortLabel, 0, "Face Blur");
    gProp->propSetString(p, kOfxPropLongLabel, 0, "VR180 Face Blur");
    gProp->propSetString(p, kOfxPropPluginDescription, 0,
        "Finds, tracks and permanently blurs faces in VR180 and flat video, at matching depth in both eyes. "
        "To keep someone visible: set View to a Setup view, read the number on their face, type it into Face Numbers, "
        "then set View back to Final Result.");
    gProp->propSetString(p, kOfxImageEffectPluginPropGrouping, 0, "VR180");
    gProp->propSetString(p, kOfxImageEffectPropSupportedContexts, 0, kOfxImageEffectContextFilter);
    gProp->propSetString(p, kOfxImageEffectPropSupportedPixelDepths, 0, kOfxBitDepthByte);
    gProp->propSetString(p, kOfxImageEffectPropSupportedPixelDepths, 1, kOfxBitDepthShort);
    gProp->propSetString(p, kOfxImageEffectPropSupportedPixelDepths, 2, kOfxBitDepthFloat);
    gProp->propSetInt(p, kOfxImageEffectPropSupportsTiles, 0, 0);
    gProp->propSetInt(p, kOfxImageEffectPropSupportsMultiResolution, 0, 1);
    gProp->propSetInt(p, kOfxImageEffectPropSupportsMultipleClipDepths, 0, 0);
    gProp->propSetString(p, kOfxImageEffectPluginRenderThreadSafety, 0, kOfxImageEffectRenderUnsafe);
    gProp->propSetInt(p, kOfxImageEffectPluginPropHostFrameThreading, 0, 0);
    return kOfxStatOK;
}

static OfxStatus action_describe_in_context(OfxImageEffectHandle effect) {
    static const char *const kClips[2] = {kOfxImageEffectSimpleSourceClipName, kOfxImageEffectOutputClipName};
    OfxPropertySetHandle p;
    OfxParamSetHandle set;
    for (int i = 0; i < 2; ++i) {
        gEffect->clipDefine(effect, kClips[i], &p);
        gProp->propSetString(p, kOfxImageEffectPropSupportedComponents, 0, kOfxImageComponentRGBA);
        gProp->propSetString(p, kOfxImageEffectPropSupportedComponents, 1, kOfxImageComponentRGB);
    }
    gEffect->getParamSet(effect, &set);
    for (int i = 0; i < P_COUNT; ++i) {
        const ParamDef *d = &kParams[i];
        const char *type = d->type == 'c' ? kOfxParamTypeChoice : d->type == 'd' ? kOfxParamTypeDouble
                         : d->type == 'i' ? kOfxParamTypeInteger : kOfxParamTypeString;
        gParam->paramDefine(set, type, d->name, &p);
        gProp->propSetString(p, kOfxPropLabel, 0, d->label);
        gProp->propSetString(p, kOfxParamPropHint, 0, d->hint);
        gProp->propSetInt(p, kOfxParamPropAnimates, 0, d->animates);
        switch (d->type) {
        case 'c':
            gProp->propSetInt(p, kOfxParamPropDefault, 0, (int)d->def);
            for (int k = 0; k < 5 && d->options[k]; ++k) gProp->propSetString(p, kOfxParamPropChoiceOption, k, d->options[k]);
            break;
        case 'd':
            gProp->propSetString(p, kOfxParamPropDoubleType, 0, kOfxParamDoubleTypePlain);
            gProp->propSetDouble(p, kOfxParamPropDefault, 0, d->def);
            gProp->propSetDouble(p, kOfxParamPropMin, 0, d->min);
            gProp->propSetDouble(p, kOfxParamPropMax, 0, d->max);
            gProp->propSetDouble(p, kOfxParamPropDisplayMin, 0, d->min);
            gProp->propSetDouble(p, kOfxParamPropDisplayMax, 0, d->max);
            break;
        case 'i':
            gProp->propSetInt(p, kOfxParamPropDefault, 0, (int)d->def);
            gProp->propSetInt(p, kOfxParamPropMin, 0, (int)d->min);
            gProp->propSetInt(p, kOfxParamPropMax, 0, (int)d->max);
            gProp->propSetInt(p, kOfxParamPropDisplayMin, 0, (int)d->min);
            gProp->propSetInt(p, kOfxParamPropDisplayMax, 0, (int)d->max);
            break;
        default:
            gProp->propSetString(p, kOfxParamPropStringMode, 0, kOfxParamStringIsSingleLine);
            gProp->propSetString(p, kOfxParamPropDefault, 0, "");
        }
    }
    return kOfxStatOK;
}

static Instance *get_instance(OfxImageEffectHandle effect) {
    OfxPropertySetHandle p;
    void *d = NULL;
    gEffect->getPropertySet(effect, &p);
    gProp->propGetPointer(p, kOfxPropInstanceData, 0, &d);
    return d;
}

static OfxStatus action_create(OfxImageEffectHandle effect) {
    Instance *d = calloc(1, sizeof *d);
    OfxPropertySetHandle p;
    OfxParamSetHandle set;
    if (!d) return kOfxStatErrMemory;
    gEffect->getPropertySet(effect, &p);
    gProp->propSetPointer(p, kOfxPropInstanceData, 0, d);
    gEffect->clipGetHandle(effect, kOfxImageEffectSimpleSourceClipName, &d->src, NULL);
    gEffect->clipGetHandle(effect, kOfxImageEffectOutputClipName, &d->dst, NULL);
    gEffect->getParamSet(effect, &set);
    for (int i = 0; i < P_COUNT; ++i) gParam->paramGetHandle(set, kParams[i].name, &d->p[i], NULL);
    return kOfxStatOK;      /* the engine is created by the first render: hosts also make instances just to list them */
}

static OfxStatus action_destroy(OfxImageEffectHandle effect) {
    Instance *d = get_instance(effect);
    OfxPropertySetHandle p;
    if (!d) return kOfxStatOK;
    gEffect->getPropertySet(effect, &p);
    gProp->propSetPointer(p, kOfxPropInstanceData, 0, NULL);
    fb_engine_free(d->engine);
    free(d->memory_seen);
    free(d);
    return kOfxStatOK;
}

static int get_int(const Instance *d, ParamId id, OfxTime t) {
    int v = (int)kParams[id].def;
    if (d->p[id]) gParam->paramGetValueAtTime(d->p[id], t, &v);
    return v;
}

static float get_double(const Instance *d, ParamId id, OfxTime t) {
    double v = kParams[id].def;
    if (d->p[id]) gParam->paramGetValueAtTime(d->p[id], t, &v);
    if (!(v >= kParams[id].min)) v = kParams[id].min;
    return (float)(v > kParams[id].max ? kParams[id].max : v);
}

static const char *get_string(const Instance *d, ParamId id, OfxTime t) {
    char *v = NULL;
    if (d->p[id]) gParam->paramGetValueAtTime(d->p[id], t, &v);
    return v ? v : "";
}

static void remember_text(Instance *d, const char *s) {
    size_t n = strlen(s) + 1;
    char *c = malloc(n);
    if (c) memcpy(c, s, n);
    free(d->memory_seen);
    d->memory_seen = c;
}

/* Describes an OFX image top row first, whatever its row order in memory. */
static int get_image(OfxPropertySetHandle h, FbImage *im) {
    void *data = NULL;
    char *depth = NULL, *comp = NULL;
    int rb = 0, b[4] = {0};
    gProp->propGetPointer(h, kOfxImagePropData, 0, &data);
    gProp->propGetInt(h, kOfxImagePropRowBytes, 0, &rb);
    gProp->propGetIntN(h, kOfxImagePropBounds, 4, b);
    gProp->propGetString(h, kOfxImageEffectPropPixelDepth, 0, &depth);
    gProp->propGetString(h, kOfxImageEffectPropComponents, 0, &comp);
    if (!data || !depth || !comp) return -1;
    im->w = b[2] - b[0];
    im->h = b[3] - b[1];
    im->ncomp = !strcmp(comp, kOfxImageComponentRGB) ? 3 : !strcmp(comp, kOfxImageComponentRGBA) ? 4 : 0;
    im->depth = !strcmp(depth, kOfxBitDepthByte) ? 8 : !strcmp(depth, kOfxBitDepthShort) ? 16
              : !strcmp(depth, kOfxBitDepthFloat) ? 32 : 0;
    if (im->w < 1 || im->h < 1 || !im->ncomp || !im->depth) return -1;
    im->base = (char *)data + (ptrdiff_t)(im->h - 1) * rb;
    im->stride = -(ptrdiff_t)rb;
    return 0;
}

static OfxStatus action_render(OfxImageEffectHandle effect, OfxPropertySetHandle in) {
    Instance *d = get_instance(effect);
    OfxPropertySetHandle si = NULL, di = NULL;
    OfxTime t = 0.0;
    FbImage src, dst;
    OfxStatus rc = kOfxStatErrImageFormat;
    if (!d) {
        /* When a filter is added in Shotcut, MLT copies the effect without its instance data (see
         * docs/architecture-and-notes.md). The host shows the unblurred picture if we give up here. */
        if (action_create(effect) != kOfxStatOK || !(d = get_instance(effect))) return kOfxStatFailed;
        d->detached = 1;
    }
    gProp->propGetDouble(in, kOfxPropTime, 0, &t);
    if (gEffect->clipGetImage(d->src, t, NULL, &si) != kOfxStatOK) si = NULL;
    if (gEffect->clipGetImage(d->dst, t, NULL, &di) != kOfxStatOK) di = NULL;
    const int have_dst = di && !get_image(di, &dst);
    if (have_dst && si && !get_image(si, &src)) {
        FbParams p = {
            .view = get_int(d, P_VIEW, t), .mode = get_int(d, P_MODE, t), .layout = get_int(d, P_LAYOUT, t),
            .detail = get_int(d, P_DETAIL, t), .faces = get_string(d, P_FACES, t),
            .strength = get_double(d, P_STRENGTH, t), .coverage = get_double(d, P_COVERAGE, t) * 0.01f,
            .softness = 0.05f + 0.009f * get_double(d, P_SOFTNESS, t),
            .sensitivity = get_double(d, P_SENSITIVITY, t), .strictness = get_double(d, P_STRICTNESS, t),
            .hold = get_int(d, P_HOLD, t), .zone = get_int(d, P_ZONE, t),
            .zone_x = get_double(d, P_ZONE_X, t), .zone_y = get_double(d, P_ZONE_Y, t),
            .zone_size = get_double(d, P_ZONE_SIZE, t), .zone_distance = get_double(d, P_ZONE_DISTANCE, t)};
        HostThreads th;
        host_threads(&th);
        if (!d->engine) d->engine = fb_engine_create();
        if (d->engine) fb_engine_set_notice(d->engine, d->detached ? "SAVE AND REOPEN PROJECT TO USE SETTINGS" : NULL);
        const char *mem = get_string(d, P_MEMORY, t);
        if (d->engine && strcmp(mem, d->memory_seen ? d->memory_seen : "") != 0) {
            fb_engine_set_memory(d->engine, mem);
            remember_text(d, mem);
        }
        rc = d->engine && !fb_engine_render(d->engine, &src, &dst, t, &p, &th.api) ? kOfxStatOK : kOfxStatFailed;
        if (rc == kOfxStatOK) {
            int changed = 0;
            mem = fb_engine_get_memory(d->engine, &changed);
            if (changed && d->p[P_MEMORY] && gParam->paramSetValue(d->p[P_MEMORY], mem) == kOfxStatOK)
                remember_text(d, get_string(d, P_MEMORY, t));
            const char *log = getenv("VR180_FACE_BLUR_LOG");
            if (log && *log && *log != '0') {
                const FbStats *s = fb_engine_stats(d->engine);
                fprintf(stderr, "[VR180FaceBlur] frame=%d %dx%d depth=%d comp=%d threads=%d faces=%d embeds=%d prepare=%.1f detect=%.1f "
                        "track=%.1f identify=%.1f render=%.1f ms\n", (int)t, src.w, src.h, src.depth, src.ncomp, th.api.max_threads,
                        s->faces, s->embeddings, s->prepare_ms, s->detect_ms, s->track_ms, s->identify_ms, s->render_ms);
            }
        }
    }
    if (rc != kOfxStatOK && have_dst) {     /* never pass the unblurred picture through by accident */
        fprintf(stderr, "[VR180FaceBlur] frame %d failed; output blanked\n", (int)t);
        for (int y = 0; y < dst.h; ++y)
            memset((char *)dst.base + y * dst.stride, 0, (size_t)dst.w * dst.ncomp * (dst.depth / 8));
    }
    if (si) gEffect->clipReleaseImage(si);
    if (di) gEffect->clipReleaseImage(di);
    return rc;
}

static OfxStatus plugin_main(const char *action, const void *handle, OfxPropertySetHandle in, OfxPropertySetHandle out) {
    OfxImageEffectHandle effect = (OfxImageEffectHandle)handle;
    (void)out;
    if (!strcmp(action, kOfxActionLoad))                         return action_load();
    if (!strcmp(action, kOfxActionUnload))                       { fb_models_release(); return kOfxStatOK; }
    if (!strcmp(action, kOfxActionDescribe))                     return action_describe(effect);
    if (!strcmp(action, kOfxImageEffectActionDescribeInContext)) return action_describe_in_context(effect);
    if (!strcmp(action, kOfxActionCreateInstance))               return action_create(effect);
    if (!strcmp(action, kOfxActionDestroyInstance))              return action_destroy(effect);
    if (!strcmp(action, kOfxImageEffectActionRender))            return action_render(effect, in);
    return kOfxStatReplyDefault;
}

static void set_host(OfxHost *host) { gHost = host; }

static OfxPlugin gPlugin = {
    kOfxImageEffectPluginApi, 1, "com.geoffmobile.vr180_face_blur", 1, 0, set_host, plugin_main
};

OFX_PLUGIN_EXPORT int OfxGetNumberOfPlugins(void) { return 1; }
OFX_PLUGIN_EXPORT OfxPlugin *OfxGetPlugin(int nth) { return nth == 0 ? &gPlugin : NULL; }
