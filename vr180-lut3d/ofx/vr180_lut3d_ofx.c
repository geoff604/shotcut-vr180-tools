/*
 * ofx/vr180_lut3d_ofx.c - OpenFX VR180 LUT (3D) plugin (MIT License)
 *
 * Applies a .cube LUT with adjustable intensity in one step, without a mask.
 *
 * The plugin keeps no instance data. Shotcut/MLT makes an instance for every frame of a
 * thread-safe plugin, and may copy an effect without its data, so everything a frame needs is
 * fetched in render. Only the LUTs themselves are kept, in the cache of lut3d_core.h.
 */
#include "../lut3d_core.h"

#include "ofxCore.h"
#include "ofxImageEffect.h"
#include "ofxMultiThread.h"
#include "ofxParam.h"
#include "ofxProperty.h"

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

typedef struct Image { char *data; ptrdiff_t stride; int w, h, ncomp, depth; } Image;   /* first row is the bottom one */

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
    gProp->propSetString(p, kOfxPropLabel, 0, "VR180 LUT (3D)");
    gProp->propSetString(p, kOfxPropShortLabel, 0, "LUT (3D)");
    gProp->propSetString(p, kOfxPropLongLabel, 0, "VR180 LUT (3D) with Intensity");
    gProp->propSetString(p, kOfxPropPluginDescription, 0,
        "Applies a .cube colour LUT with adjustable intensity, without an opacity mask. Works on VR180 and flat video.");
    gProp->propSetString(p, kOfxImageEffectPluginPropGrouping, 0, "VR180");
    gProp->propSetString(p, kOfxImageEffectPropSupportedContexts, 0, kOfxImageEffectContextFilter);
    gProp->propSetString(p, kOfxImageEffectPropSupportedPixelDepths, 0, kOfxBitDepthByte);
    gProp->propSetString(p, kOfxImageEffectPropSupportedPixelDepths, 1, kOfxBitDepthShort);
    gProp->propSetString(p, kOfxImageEffectPropSupportedPixelDepths, 2, kOfxBitDepthFloat);
    gProp->propSetInt(p, kOfxImageEffectPropSupportsTiles, 0, 0);
    gProp->propSetInt(p, kOfxImageEffectPropSupportsMultiResolution, 0, 1);
    gProp->propSetInt(p, kOfxImageEffectPropSupportsMultipleClipDepths, 0, 0);
    gProp->propSetString(p, kOfxImageEffectPluginRenderThreadSafety, 0, kOfxImageEffectRenderFullySafe);
    return kOfxStatOK;
}

/* Projects store the parameter names: do not rename them. */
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
    gParam->paramDefine(set, kOfxParamTypeString, "file", &p);
    gProp->propSetString(p, kOfxPropLabel, 0, "LUT File (.cube)");
    gProp->propSetString(p, kOfxParamPropHint, 0,
        "Full path of a .cube file. In Windows, right-click the file, choose Copy as path, and paste it here.");
    gProp->propSetString(p, kOfxParamPropStringMode, 0, kOfxParamStringIsFilePath);
    gProp->propSetString(p, kOfxParamPropDefault, 0, "");
    gProp->propSetInt(p, kOfxParamPropAnimates, 0, 0);

    gParam->paramDefine(set, kOfxParamTypeDouble, "intensity", &p);
    gProp->propSetString(p, kOfxPropLabel, 0, "Intensity (%)");
    gProp->propSetString(p, kOfxParamPropHint, 0, "0 leaves the picture unchanged, 100 is the full LUT. It can be keyframed.");
    gProp->propSetString(p, kOfxParamPropDoubleType, 0, kOfxParamDoubleTypePlain);
    gProp->propSetInt(p, kOfxParamPropAnimates, 0, 1);
    gProp->propSetDouble(p, kOfxParamPropDefault, 0, 100.0);
    gProp->propSetDouble(p, kOfxParamPropMin, 0, 0.0);
    gProp->propSetDouble(p, kOfxParamPropMax, 0, 100.0);
    gProp->propSetDouble(p, kOfxParamPropDisplayMin, 0, 0.0);
    gProp->propSetDouble(p, kOfxParamPropDisplayMax, 0, 100.0);
    return kOfxStatOK;
}

static int get_image(OfxPropertySetHandle h, Image *im) {
    void *data = NULL;
    char *depth = NULL, *comp = NULL;
    int rb = 0, b[4] = {0};
    gProp->propGetPointer(h, kOfxImagePropData, 0, &data);
    gProp->propGetInt(h, kOfxImagePropRowBytes, 0, &rb);
    gProp->propGetIntN(h, kOfxImagePropBounds, 4, b);
    gProp->propGetString(h, kOfxImageEffectPropPixelDepth, 0, &depth);
    gProp->propGetString(h, kOfxImageEffectPropComponents, 0, &comp);
    if (!data || !depth || !comp) return -1;
    im->data = data;
    im->stride = rb;
    im->w = b[2] - b[0];
    im->h = b[3] - b[1];
    im->ncomp = !strcmp(comp, kOfxImageComponentRGB) ? 3 : !strcmp(comp, kOfxImageComponentRGBA) ? 4 : 0;
    im->depth = !strcmp(depth, kOfxBitDepthByte) ? 8 : !strcmp(depth, kOfxBitDepthShort) ? 16
              : !strcmp(depth, kOfxBitDepthFloat) ? 32 : 0;
    return im->w > 0 && im->h > 0 && im->ncomp && im->depth ? 0 : -1;
}

/* ---- message on the picture, so that a wrong path is not noticed only after the export ---- */

static void fill_rect(const Image *im, int x0, int y0, int w, int h, int white) {   /* y from the top */
    const int bytes = im->depth / 8;
    for (int y = y0 < 0 ? 0 : y0; y < y0 + h && y < im->h; ++y)
        for (int x = x0 < 0 ? 0 : x0; x < x0 + w && x < im->w; ++x) {
            char *p = im->data + (im->h - 1 - y) * im->stride + (ptrdiff_t)x * im->ncomp * bytes;
            for (int c = 0; c < im->ncomp; ++c) {
                const int on = white || c == 3;
                if (bytes == 1)      ((uint8_t *)p)[c] = on ? 255 : 0;
                else if (bytes == 2) ((uint16_t *)p)[c] = on ? 65535 : 0;
                else                 ((float *)p)[c] = on ? 1.0f : 0.0f;
            }
        }
}

static void draw_message(const Image *im, const char *text) {
    /* 5x7 letters, one byte per row, lowest bit on the right */
    static const struct { char c; uint8_t row[7]; } kFont[] = {
        {'A', {14, 17, 17, 31, 17, 17, 17}}, {'D', {30, 17, 17, 17, 17, 17, 30}}, {'E', {31, 16, 16, 30, 16, 16, 31}}, {'F', {31, 16, 16, 30, 16, 16, 16}},
        {'I', {14, 4, 4, 4, 4, 4, 14}},      {'L', {16, 16, 16, 16, 16, 16, 31}}, {'N', {17, 25, 21, 19, 17, 17, 17}},
        {'O', {14, 17, 17, 17, 17, 17, 14}}, {'T', {31, 4, 4, 4, 4, 4, 4}},       {'U', {17, 17, 17, 17, 17, 17, 14}},
        {'V', {17, 17, 17, 17, 17, 10, 4}},  {'3', {30, 1, 1, 14, 1, 1, 30}}};
    const int views = im->w >= im->h * 3 / 2 + im->h / 4 ? 2 : 1;       /* about 2:1 or wider: one message per eye */
    const int n = (int)strlen(text), vw = im->w / views;
    int s = im->h / 200;
    while (s > 1 && (6 * n + 3) * s > vw) --s;
    if (s < 1) s = 1;
    for (int e = 0; e < views; ++e) {
        const int x0 = e * vw + (vw - (6 * n - 1) * s) / 2, y0 = (im->h - 7 * s) / 2;
        fill_rect(im, x0 - 2 * s, y0 - 2 * s, (6 * n + 3) * s, 11 * s, 0);
        for (int i = 0; i < n; ++i)
            for (size_t k = 0; k < sizeof kFont / sizeof *kFont; ++k)
                if (kFont[k].c == text[i])
                    for (int j = 0; j < 35; ++j)
                        if (kFont[k].row[j / 5] >> (4 - j % 5) & 1) fill_rect(im, x0 + (6 * i + j % 5) * s, y0 + j / 5 * s, s, s, 1);
    }
}

/* ---- render ---- */

typedef struct Job { Image src, dst; const Lut *lut; float amount; } Job;     /* lut NULL: copy */

static void render_rows(unsigned int index, unsigned int count, void *arg) {
    const Job *j = arg;
    const int h = j->dst.h;
    const int y1 = (int)((int64_t)h * (index + 1) / count);
    for (int y = (int)((int64_t)h * index / count); y < y1; ++y) {
        const char *s = j->src.data + y * j->src.stride;
        char *d = j->dst.data + y * j->dst.stride;
        if (j->lut) lut_row(j->lut, s, d, j->dst.w, j->dst.ncomp, j->dst.depth, j->amount);
        else if (s != d) memcpy(d, s, (size_t)j->dst.w * j->dst.ncomp * (j->dst.depth / 8));
    }
}

static void run(Job *j) {
    unsigned int n = 1;
    if (gThread && (int64_t)j->dst.w * j->dst.h >= 65536) gThread->multiThreadNumCPUs(&n);
    if (n > 64) n = 64;
    if (n > (unsigned int)j->dst.h) n = (unsigned int)j->dst.h;
    if (n < 2 || gThread->multiThread(render_rows, n, j) != kOfxStatOK) render_rows(0, 1, j);
}

static OfxStatus action_render(OfxImageEffectHandle effect, OfxPropertySetHandle in) {
    OfxImageClipHandle sc = NULL, dc = NULL;
    OfxPropertySetHandle si = NULL, di = NULL;
    OfxParamSetHandle set = NULL;
    OfxParamHandle ph;
    OfxTime t = 0.0;
    Job job = {.amount = 1.0f};
    OfxStatus rc = kOfxStatErrImageFormat;

    gProp->propGetDouble(in, kOfxPropTime, 0, &t);
    gEffect->clipGetHandle(effect, kOfxImageEffectSimpleSourceClipName, &sc, NULL);
    gEffect->clipGetHandle(effect, kOfxImageEffectOutputClipName, &dc, NULL);
    gEffect->getParamSet(effect, &set);
    if (!sc || !dc || !set) return kOfxStatFailed;
    if (gEffect->clipGetImage(sc, t, NULL, &si) != kOfxStatOK) si = NULL;
    if (gEffect->clipGetImage(dc, t, NULL, &di) != kOfxStatOK) di = NULL;

    if (si && di && !get_image(si, &job.src) && !get_image(di, &job.dst) && job.src.w == job.dst.w && job.src.h == job.dst.h
        && job.src.ncomp == job.dst.ncomp && job.src.depth == job.dst.depth) {
        char path[LUT_MAX_PATH], *text = NULL;
        double intensity = 100.0;
        const char *message = NULL;
        Lut *lut = NULL;
        if (gParam->paramGetHandle(set, "file", &ph, NULL) == kOfxStatOK) gParam->paramGetValueAtTime(ph, t, &text);
        if (gParam->paramGetHandle(set, "intensity", &ph, NULL) == kOfxStatOK) gParam->paramGetValueAtTime(ph, t, &intensity);
        if (text && lut_clean_path(text, path, sizeof path)) {
            lut = lut_acquire(path);
            if (!lut || lut->error == LUT_ERR_MEMORY) message = "LUT NOT LOADED";
            else if (lut->error == LUT_ERR_OPEN)      message = "LUT FILE NOT FOUND";
            else if (lut->error != LUT_OK)            message = "NOT A VALID 3D LUT FILE";
        }
        job.amount = intensity > 0.0 ? (intensity < 100.0 ? (float)(intensity * 0.01) : 1.0f) : 0.0f;
        job.lut = lut && !message && job.amount > 0.0f ? lut : NULL;
        run(&job);
        if (message) draw_message(&job.dst, message);
        if (lut) lut_release(lut);
        rc = kOfxStatOK;
    }
    if (si) gEffect->clipReleaseImage(si);
    if (di) gEffect->clipReleaseImage(di);
    return rc;
}

static OfxStatus plugin_main(const char *action, const void *handle, OfxPropertySetHandle in, OfxPropertySetHandle out) {
    OfxImageEffectHandle effect = (OfxImageEffectHandle)handle;
    (void)out;
    if (!strcmp(action, kOfxActionLoad))                         return action_load();
    if (!strcmp(action, kOfxActionUnload))                       { lut_cache_clear(); return kOfxStatOK; }
    if (!strcmp(action, kOfxActionDescribe))                     return action_describe(effect);
    if (!strcmp(action, kOfxImageEffectActionDescribeInContext)) return action_describe_in_context(effect);
    if (!strcmp(action, kOfxActionCreateInstance))               return kOfxStatOK;
    if (!strcmp(action, kOfxActionDestroyInstance))              return kOfxStatOK;
    if (!strcmp(action, kOfxImageEffectActionRender))            return action_render(effect, in);
    return kOfxStatReplyDefault;
}

static void set_host(OfxHost *host) { gHost = host; }

static OfxPlugin gPlugin = {
    kOfxImageEffectPluginApi, 1, "com.geoffmobile.vr180_lut3d", 1, 0, set_host, plugin_main
};

OFX_PLUGIN_EXPORT int OfxGetNumberOfPlugins(void) { return 1; }
OFX_PLUGIN_EXPORT OfxPlugin *OfxGetPlugin(int nth) { return nth == 0 ? &gPlugin : NULL; }
