/*
 * ofx/vr180_anaglyph_ofx.c - OpenFX VR180 Anaglyph Preview plugin (MIT License)
 *
 * Supports 8-bit Byte, 16-bit Short, and 32-bit Float RGBA/RGB pipelines.
 * Uses kOfxImageEffectActionIsIdentity for true zero-copy bypass when off.
 * Uses OfxMultiThreadSuiteV1 for multi-threaded CPU rendering in Shotcut.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ofxCore.h"
#include "ofxImageEffect.h"
#include "ofxMultiThread.h"
#include "ofxParam.h"
#include "ofxProperty.h"

#include "../anaglyph_core.h"

#if defined(_WIN32)
  #define OFX_PLUGIN_EXPORT __declspec(dllexport)
#else
  #define OFX_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

static OfxHost                *gHost       = NULL;
static OfxPropertySuiteV1     *gPropHost   = NULL;
static OfxImageEffectSuiteV1  *gEffectHost = NULL;
static OfxParameterSuiteV1    *gParamHost  = NULL;
static OfxMultiThreadSuiteV1  *gThreadHost = NULL;

typedef struct InstanceData {
    OfxImageClipHandle sourceClip;
    OfxImageClipHandle outputClip;
    OfxParamHandle     pEnabled;
    OfxParamHandle     pMode;
    OfxParamHandle     pInputLayout;
    OfxParamHandle     pDisplayLayout;
    OfxParamHandle     pSwapEyes;
    OfxParamHandle     pLinearLight;
    OfxParamHandle     pBrightness;
    OfxParamHandle     pConvergence;
} InstanceData;

typedef struct RenderJob {
    const void     *srcBase;
    ptrdiff_t       srcStride;
    void           *dstBase;
    ptrdiff_t       dstStride;
    int             dstW;
    int             dstH;
    int             ncomp;
    int             depth; /* 8, 16, 32 */
    AnaglyphGeom    geom;
    AnaglyphParams  params;
} RenderJob;

static void render_worker(unsigned int threadIdx, unsigned int threadMax, void *customArg) {
    const RenderJob *job = (const RenderJob *)customArg;
    if (threadMax == 0) return;

    int totalRows = job->dstH;
    int yStart = (int)(((int64_t)totalRows * (int64_t)threadIdx) / (int64_t)threadMax);
    int yEnd   = (int)(((int64_t)totalRows * (int64_t)(threadIdx + 1)) / (int64_t)threadMax);
    if (yEnd <= yStart) return;

    if (job->depth == 8) {
        anaglyph_render_rows_u8(
            (const uint8_t *)job->srcBase, job->srcStride,
            (uint8_t *)job->dstBase, job->dstStride,
            job->dstW, job->dstH, job->ncomp,
            &job->geom, &job->params, yStart, yEnd
        );
    } else if (job->depth == 16) {
        anaglyph_render_rows_u16(
            (const uint16_t *)job->srcBase, job->srcStride,
            (uint16_t *)job->dstBase, job->dstStride,
            job->dstW, job->dstH, job->ncomp,
            &job->geom, &job->params, yStart, yEnd
        );
    } else {
        anaglyph_render_rows_f32(
            (const float *)job->srcBase, job->srcStride,
            (float *)job->dstBase, job->dstStride,
            job->dstW, job->dstH, job->ncomp,
            &job->geom, &job->params, yStart, yEnd
        );
    }
}

static void fetch_params(InstanceData *data, OfxTime time, AnaglyphParams *out) {
    double b = 1.0;
    memset(out, 0, sizeof(*out));
    out->enabled = 1;
    out->brightness = 1.0f;

    if (data->pEnabled)       gParamHost->paramGetValueAtTime(data->pEnabled, time, &out->enabled);
    if (data->pMode)          gParamHost->paramGetValueAtTime(data->pMode, time, &out->mode);
    if (data->pInputLayout)   gParamHost->paramGetValueAtTime(data->pInputLayout, time, &out->inputLayout);
    if (data->pDisplayLayout) gParamHost->paramGetValueAtTime(data->pDisplayLayout, time, &out->displayLayout);
    if (data->pSwapEyes)      gParamHost->paramGetValueAtTime(data->pSwapEyes, time, &out->swapEyes);
    if (data->pLinearLight)   gParamHost->paramGetValueAtTime(data->pLinearLight, time, &out->linearLight);
    if (data->pConvergence)   gParamHost->paramGetValueAtTime(data->pConvergence, time, &out->convergencePx);
    if (data->pBrightness)    gParamHost->paramGetValueAtTime(data->pBrightness, time, &b);

    out->mode          = anaglyph_clamp_i(out->mode, 5);
    out->inputLayout   = anaglyph_clamp_i(out->inputLayout, 2);
    out->displayLayout = anaglyph_clamp_i(out->displayLayout, 2);
    out->convergencePx = (out->convergencePx < -200) ? -200 : (out->convergencePx > 200 ? 200 : out->convergencePx);
    out->brightness    = (b < 0.5) ? 0.5f : (b > 2.0 ? 2.0f : (float)b);
}

static OfxStatus action_load(void) {
    if (!gHost) return kOfxStatErrMissingHostFeature;
    gPropHost   = (OfxPropertySuiteV1 *)gHost->fetchSuite(gHost->host, kOfxPropertySuite, 1);
    gEffectHost = (OfxImageEffectSuiteV1 *)gHost->fetchSuite(gHost->host, kOfxImageEffectSuite, 1);
    gParamHost  = (OfxParameterSuiteV1 *)gHost->fetchSuite(gHost->host, kOfxParameterSuite, 1);
    gThreadHost = (OfxMultiThreadSuiteV1 *)gHost->fetchSuite(gHost->host, kOfxMultiThreadSuite, 1);

    if (!gPropHost || !gEffectHost || !gParamHost) {
        return kOfxStatErrMissingHostFeature;
    }
    anaglyph_init_luts();
    return kOfxStatOK;
}

static OfxStatus action_describe(OfxImageEffectHandle effect) {
    OfxPropertySetHandle props;
    gEffectHost->getPropertySet(effect, &props);

    gPropHost->propSetString(props, kOfxPropLabel, 0, "VR180 Anaglyph Preview");
    gPropHost->propSetString(props, kOfxPropShortLabel, 0, "Anaglyph");
    gPropHost->propSetString(props, kOfxPropLongLabel, 0, "VR180 Red/Cyan & Red/Blue Anaglyph Preview");
    gPropHost->propSetString(props, kOfxImageEffectPluginPropGrouping, 0, "VR180");

    gPropHost->propSetString(props, kOfxImageEffectPropSupportedContexts, 0, kOfxImageEffectContextFilter);
    gPropHost->propSetString(props, kOfxImageEffectPropSupportedPixelDepths, 0, kOfxBitDepthByte);
    gPropHost->propSetString(props, kOfxImageEffectPropSupportedPixelDepths, 1, kOfxBitDepthShort);
    gPropHost->propSetString(props, kOfxImageEffectPropSupportedPixelDepths, 2, kOfxBitDepthFloat);

    gPropHost->propSetInt(props, kOfxImageEffectPropSupportsTiles, 0, 0);
    gPropHost->propSetInt(props, kOfxImageEffectPropSupportsMultiResolution, 0, 1);
    gPropHost->propSetInt(props, kOfxImageEffectPropSupportsMultipleClipDepths, 0, 0);
    gPropHost->propSetString(props, kOfxImageEffectPluginRenderThreadSafety, 0, kOfxImageEffectRenderFullySafe);
    return kOfxStatOK;
}

static void add_choice(OfxParamSetHandle ps, const char *name, const char *label, int def,
                       const char *const *opts, int count) {
    OfxPropertySetHandle p;
    gParamHost->paramDefine(ps, kOfxParamTypeChoice, name, &p);
    gPropHost->propSetString(p, kOfxPropLabel, 0, label);
    gPropHost->propSetInt(p, kOfxParamPropDefault, 0, def);
    for (int i = 0; i < count; ++i) {
        gPropHost->propSetString(p, kOfxParamPropChoiceOption, i, opts[i]);
    }
}

static OfxStatus action_describe_in_context(OfxImageEffectHandle effect) {
    OfxPropertySetHandle clipProps;
    gEffectHost->clipDefine(effect, kOfxImageEffectSimpleSourceClipName, &clipProps);
    gPropHost->propSetString(clipProps, kOfxImageEffectPropSupportedComponents, 0, kOfxImageComponentRGBA);
    gPropHost->propSetString(clipProps, kOfxImageEffectPropSupportedComponents, 1, kOfxImageComponentRGB);

    gEffectHost->clipDefine(effect, kOfxImageEffectOutputClipName, &clipProps);
    gPropHost->propSetString(clipProps, kOfxImageEffectPropSupportedComponents, 0, kOfxImageComponentRGBA);
    gPropHost->propSetString(clipProps, kOfxImageEffectPropSupportedComponents, 1, kOfxImageComponentRGB);

    OfxParamSetHandle ps;
    gEffectHost->getParamSet(effect, &ps);

    OfxPropertySetHandle p;
    gParamHost->paramDefine(ps, kOfxParamTypeBoolean, "enabled", &p);
    gPropHost->propSetString(p, kOfxPropLabel, 0, "Enable Anaglyph");
    gPropHost->propSetString(p, kOfxParamPropHint, 0, "Turn off for zero-copy passthrough. Disable before exporting.");
    gPropHost->propSetInt(p, kOfxParamPropDefault, 0, 1);

    static const char *const kModes[] = {
        "Dubois Red/Cyan (Best 3D)",
        "Color Red/Cyan (Fastest)",
        "Half-Color Red/Cyan",
        "Mono Red/Cyan (Grayscale)",
        "Pure Red/Blue (Classic Mono)",
        "Pure Red/Blue (Color)"
    };
    add_choice(ps, "mode", "Glasses Mode", ANAGLYPH_DUBOIS_RC, kModes, 6);

    static const char *const kInLayouts[] = {
        "Side-by-Side (Full / VR180)",
        "Side-by-Side (Half / Squeezed)",
        "Top-Bottom (Over-Under)"
    };
    add_choice(ps, "inputLayout", "Input Layout", STEREO_IN_SBS_FULL, kInLayouts, 3);

    static const char *const kOutLayouts[] = {
        "Centered (True Aspect)",
        "Zoom Crop (Fill Frame)",
        "Full Frame (Stretch)"
    };
    add_choice(ps, "displayLayout", "Preview Framing", DISPLAY_CENTERED_ASPECT, kOutLayouts, 3);

    gParamHost->paramDefine(ps, kOfxParamTypeBoolean, "swapEyes", &p);
    gPropHost->propSetString(p, kOfxPropLabel, 0, "Swap Eyes (Red on Right)");
    gPropHost->propSetInt(p, kOfxParamPropDefault, 0, 0);

    gParamHost->paramDefine(ps, kOfxParamTypeBoolean, "linearLight", &p);
    gPropHost->propSetString(p, kOfxPropLabel, 0, "Linear-Light Dubois");
    gPropHost->propSetString(p, kOfxParamPropHint, 0, "Applies LUT-based sRGB linearization inside Dubois Red/Cyan mode.");
    gPropHost->propSetInt(p, kOfxParamPropDefault, 0, 0);

    gParamHost->paramDefine(ps, kOfxParamTypeDouble, "brightness", &p);
    gPropHost->propSetString(p, kOfxPropLabel, 0, "Brightness Boost");
    gPropHost->propSetString(p, kOfxParamPropDoubleType, 0, kOfxParamDoubleTypeScale);
    gPropHost->propSetDouble(p, kOfxParamPropDefault, 0, 1.0);
    gPropHost->propSetDouble(p, kOfxParamPropMin, 0, 0.5);
    gPropHost->propSetDouble(p, kOfxParamPropMax, 0, 2.0);
    gPropHost->propSetDouble(p, kOfxParamPropDisplayMin, 0, 0.5);
    gPropHost->propSetDouble(p, kOfxParamPropDisplayMax, 0, 2.0);

    gParamHost->paramDefine(ps, kOfxParamTypeInteger, "convergence", &p);
    gPropHost->propSetString(p, kOfxPropLabel, 0, "Convergence Shift (px)");
    gPropHost->propSetInt(p, kOfxParamPropDefault, 0, 0);
    gPropHost->propSetInt(p, kOfxParamPropMin, 0, -200);
    gPropHost->propSetInt(p, kOfxParamPropMax, 0, 200);
    gPropHost->propSetInt(p, kOfxParamPropDisplayMin, 0, -100);
    gPropHost->propSetInt(p, kOfxParamPropDisplayMax, 0, 100);

    return kOfxStatOK;
}

static OfxStatus action_create_instance(OfxImageEffectHandle effect) {
    InstanceData *data = (InstanceData *)calloc(1, sizeof(InstanceData));
    if (!data) return kOfxStatErrMemory;

    OfxPropertySetHandle effectProps;
    gEffectHost->getPropertySet(effect, &effectProps);
    gPropHost->propSetPointer(effectProps, kOfxPropInstanceData, 0, data);

    gEffectHost->clipGetHandle(effect, kOfxImageEffectSimpleSourceClipName, &data->sourceClip, NULL);
    gEffectHost->clipGetHandle(effect, kOfxImageEffectOutputClipName, &data->outputClip, NULL);

    OfxParamSetHandle ps;
    gEffectHost->getParamSet(effect, &ps);
    gParamHost->paramGetHandle(ps, "enabled", &data->pEnabled, NULL);
    gParamHost->paramGetHandle(ps, "mode", &data->pMode, NULL);
    gParamHost->paramGetHandle(ps, "inputLayout", &data->pInputLayout, NULL);
    gParamHost->paramGetHandle(ps, "displayLayout", &data->pDisplayLayout, NULL);
    gParamHost->paramGetHandle(ps, "swapEyes", &data->pSwapEyes, NULL);
    gParamHost->paramGetHandle(ps, "linearLight", &data->pLinearLight, NULL);
    gParamHost->paramGetHandle(ps, "brightness", &data->pBrightness, NULL);
    gParamHost->paramGetHandle(ps, "convergence", &data->pConvergence, NULL);
    return kOfxStatOK;
}

static OfxStatus action_destroy_instance(OfxImageEffectHandle effect) {
    OfxPropertySetHandle effectProps;
    InstanceData *data = NULL;
    gEffectHost->getPropertySet(effect, &effectProps);
    gPropHost->propGetPointer(effectProps, kOfxPropInstanceData, 0, (void **)&data);
    free(data);
    return kOfxStatOK;
}

static OfxStatus action_is_identity(OfxImageEffectHandle effect, OfxPropertySetHandle inArgs, OfxPropertySetHandle outArgs) {
    OfxPropertySetHandle effectProps;
    InstanceData *data = NULL;
    OfxTime time = 0.0;
    gEffectHost->getPropertySet(effect, &effectProps);
    gPropHost->propGetPointer(effectProps, kOfxPropInstanceData, 0, (void **)&data);
    gPropHost->propGetDouble(inArgs, kOfxPropTime, 0, &time);

    if (!data) return kOfxStatReplyDefault;

    AnaglyphParams p;
    fetch_params(data, time, &p);
    if (!p.enabled) {
        gPropHost->propSetString(outArgs, kOfxPropName, 0, kOfxImageEffectSimpleSourceClipName);
        gPropHost->propSetDouble(outArgs, kOfxPropTime, 0, time);
        return kOfxStatOK;
    }
    return kOfxStatReplyDefault;
}

static OfxStatus action_render(OfxImageEffectHandle effect, OfxPropertySetHandle inArgs) {
    OfxPropertySetHandle effectProps;
    InstanceData *data = NULL;
    OfxTime time = 0.0;
    gEffectHost->getPropertySet(effect, &effectProps);
    gPropHost->propGetPointer(effectProps, kOfxPropInstanceData, 0, (void **)&data);
    gPropHost->propGetDouble(inArgs, kOfxPropTime, 0, &time);

    if (!data) return kOfxStatFailed;

    OfxPropertySetHandle srcImg = NULL, dstImg = NULL;
    if (gEffectHost->clipGetImage(data->sourceClip, time, NULL, &srcImg) != kOfxStatOK || !srcImg) {
        return kOfxStatFailed;
    }
    if (gEffectHost->clipGetImage(data->outputClip, time, NULL, &dstImg) != kOfxStatOK || !dstImg) {
        gEffectHost->clipReleaseImage(srcImg);
        return kOfxStatFailed;
    }

    void *srcData = NULL, *dstData = NULL;
    int srcRowBytes = 0, dstRowBytes = 0;
    OfxRectI srcB = {0, 0, 0, 0}, dstB = {0, 0, 0, 0};
    char *srcDepth = NULL, *dstDepth = NULL;
    char *srcComp = NULL, *dstComp = NULL;

    gPropHost->propGetPointer(srcImg, kOfxImagePropData, 0, &srcData);
    gPropHost->propGetInt(srcImg, kOfxImagePropRowBytes, 0, &srcRowBytes);
    gPropHost->propGetIntN(srcImg, kOfxImagePropBounds, 4, &srcB.x1);
    gPropHost->propGetString(srcImg, kOfxImageEffectPropPixelDepth, 0, &srcDepth);
    gPropHost->propGetString(srcImg, kOfxImageEffectPropComponents, 0, &srcComp);

    gPropHost->propGetPointer(dstImg, kOfxImagePropData, 0, &dstData);
    gPropHost->propGetInt(dstImg, kOfxImagePropRowBytes, 0, &dstRowBytes);
    gPropHost->propGetIntN(dstImg, kOfxImagePropBounds, 4, &dstB.x1);
    gPropHost->propGetString(dstImg, kOfxImageEffectPropPixelDepth, 0, &dstDepth);
    gPropHost->propGetString(dstImg, kOfxImageEffectPropComponents, 0, &dstComp);

    if (!srcData || !dstData || !srcDepth || !dstDepth || !srcComp || !dstComp ||
        strcmp(srcDepth, dstDepth) != 0 || strcmp(srcComp, dstComp) != 0) {
        gEffectHost->clipReleaseImage(srcImg);
        gEffectHost->clipReleaseImage(dstImg);
        return kOfxStatErrImageFormat;
    }

    int ncomp = (strcmp(srcComp, kOfxImageComponentRGB) == 0) ? 3 : 4;
    int depth = 8, compBytes = 1;
    if (strcmp(srcDepth, kOfxBitDepthFloat) == 0)      { depth = 32; compBytes = 4; }
    else if (strcmp(srcDepth, kOfxBitDepthShort) == 0) { depth = 16; compBytes = 2; }

    int srcW = srcB.x2 - srcB.x1, srcH = srcB.y2 - srcB.y1;
    int dstW = dstB.x2 - dstB.x1, dstH = dstB.y2 - dstB.y1;

    AnaglyphParams p;
    fetch_params(data, time, &p);

    OfxStatus status = kOfxStatOK;

    if (!p.enabled || srcW < 2 || srcH < 2 || dstW < 1 || dstH < 1) {
        if (srcData != dstData && srcW > 0 && srcH > 0 && dstW > 0 && dstH > 0) {
            size_t rowCopy = (size_t)(srcW < dstW ? srcW : dstW) * (size_t)(ncomp * compBytes);
            int rows = srcH < dstH ? srcH : dstH;
            for (int y = 0; y < rows; ++y) {
                memcpy((char *)dstData + (ptrdiff_t)y * (ptrdiff_t)dstRowBytes,
                       (const char *)srcData + (ptrdiff_t)y * (ptrdiff_t)srcRowBytes,
                       rowCopy);
            }
        }
    } else {
        /* Guard against hosts that alias source and destination buffers */
        void *aliasTmp = NULL;
        const void *readBase = srcData;
        ptrdiff_t readStride = (ptrdiff_t)srcRowBytes;

        if (srcData == dstData) {
            size_t tightRow = (size_t)srcW * (size_t)(ncomp * compBytes);
            aliasTmp = malloc(tightRow * (size_t)srcH);
            if (!aliasTmp) {
                gEffectHost->clipReleaseImage(srcImg);
                gEffectHost->clipReleaseImage(dstImg);
                return kOfxStatErrMemory;
            }
            for (int y = 0; y < srcH; ++y) {
                memcpy((char *)aliasTmp + (size_t)y * tightRow,
                       (const char *)srcData + (ptrdiff_t)y * (ptrdiff_t)srcRowBytes,
                       tightRow);
            }
            readBase = aliasTmp;
            readStride = (ptrdiff_t)tightRow;
        }

        RenderJob job;
        job.srcBase   = readBase;
        job.srcStride = readStride;
        job.dstBase   = dstData;
        job.dstStride = (ptrdiff_t)dstRowBytes;
        job.dstW      = dstW;
        job.dstH      = dstH;
        job.ncomp     = ncomp;
        job.depth     = depth;
        job.params    = p;
        anaglyph_compute_geom(srcW, srcH, dstW, dstH, &p, &job.geom);

        unsigned int nCPUs = 1;
        if (gThreadHost && gThreadHost->multiThreadNumCPUs && gThreadHost->multiThread &&
            dstH >= 128 && (int64_t)dstW * dstH >= 262144) {
            gThreadHost->multiThreadNumCPUs(&nCPUs);
            if (nCPUs > (unsigned int)dstH) nCPUs = (unsigned int)dstH;
        }
        if (nCPUs > 1) {
            status = gThreadHost->multiThread(render_worker, nCPUs, &job);
        } else {
            render_worker(0, 1, &job);
        }

        free(aliasTmp);
    }

    gEffectHost->clipReleaseImage(srcImg);
    gEffectHost->clipReleaseImage(dstImg);
    return status;
}

static OfxStatus plugin_main(const char *action, const void *handle,
                             OfxPropertySetHandle inArgs, OfxPropertySetHandle outArgs) {
    if (strcmp(action, kOfxActionLoad) == 0)                       return action_load();
    if (strcmp(action, kOfxActionUnload) == 0)                     return kOfxStatOK;
    if (strcmp(action, kOfxActionDescribe) == 0)                   return action_describe((OfxImageEffectHandle)handle);
    if (strcmp(action, kOfxImageEffectActionDescribeInContext) == 0)
                                                                   return action_describe_in_context((OfxImageEffectHandle)handle);
    if (strcmp(action, kOfxActionCreateInstance) == 0)             return action_create_instance((OfxImageEffectHandle)handle);
    if (strcmp(action, kOfxActionDestroyInstance) == 0)            return action_destroy_instance((OfxImageEffectHandle)handle);
    if (strcmp(action, kOfxImageEffectActionIsIdentity) == 0)      return action_is_identity((OfxImageEffectHandle)handle, inArgs, outArgs);
    if (strcmp(action, kOfxImageEffectActionRender) == 0)          return action_render((OfxImageEffectHandle)handle, inArgs);
    return kOfxStatReplyDefault;
}

static void set_host_func(OfxHost *host) {
    gHost = host;
}

static OfxPlugin gPlugin = {
    kOfxImageEffectPluginApi,
    1,
    "com.geoffmobile.vr180_anaglyph",
    1, 0,
    set_host_func,
    plugin_main
};

OFX_PLUGIN_EXPORT int OfxGetNumberOfPlugins(void) {
    return 1;
}

OFX_PLUGIN_EXPORT OfxPlugin *OfxGetPlugin(int nth) {
    return (nth == 0) ? &gPlugin : NULL;
}
