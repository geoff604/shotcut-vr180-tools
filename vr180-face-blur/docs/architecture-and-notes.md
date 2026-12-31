# Architecture and notes

## Files

| File | Job |
|---|---|
| `ofx/vr180_face_blur_ofx.c` | Parameters, images and threads of the host |
| `src/engine.c` | One frame from start to end: stereo pairing, tracking, recognition, decisions |
| `src/detect.c` | Views for the detector, detection, patch matching |
| `src/identity.c` | Recognition crops and the face memory text |
| `src/labels.c` | Letters for things that cannot be recognized |
| `src/render.c` | Blur and Setup view overlay |
| `src/nn.c`, `src/kernels.*` | The two neural networks and their SIMD kernels |
| `models/*.fbw` | Network weights, made by `tools/convert_models.py` and embedded by `src/models.S` |

## One frame

1. **Copy and sample.** Up to two threads copy the frame while the others make small views of each eye: the main view, a quarter-size copy for very large faces, and two views tilted 62° up and down, where the equirectangular picture is too stretched for a detector.
2. **Detect** faces with YuNet in overlapping tiles, on every frame and in both eyes. A tile starts as soon as its pixels are ready, while the frame is still being copied. Timings: [speed log](speed-log.md).
3. **Pair the eyes.** Left and right detections are matched using the disparity expected from the face size, then refined to subpixel precision by image matching.
4. **Track.** Each track keeps its observations by frame number and fits a line through nearby ones. The result does not depend on the order in which frames arrive, so scrubbing and parallel export work. A lost face is followed by image matching, then held for the chosen number of frames. Cuts end all tracks.
   A possible new face is checked again on an upright close-up at three sizes, because the detector mistakes some hands, arms and bottles for faces, in both eyes alike. The mean of the first score and the middle close-up score must reach the sensitivity limit; a number needs 0.75.
5. **Recognize** with SFace. New tracks and faces close to each other are checked at once. Known faces are re-checked every few frames, during the detection of the next frame, which uses otherwise idle threads.
6. **Blur.** Each face is sampled into a 48×48 patch on the plane facing the viewer, blurred with a Gaussian, and drawn back through a smooth elliptical mask. Both eyes use the same patch at the disparity of the face, with a small colour offset per eye. A visible face cuts a hole into the blur of someone behind it. 8-bit output is dithered to avoid banding.

## Why the blur cannot be reversed

The Gaussian has a standard deviation of 16% to 50% of the face width and is applied to a 48×48 patch. In a test with 100 people from the LFW data set, a face recognizer picked the right person out of 100 like this (guessing gives 1%):

| Picture | Right person |
|---|---|
| Original | 90% |
| Strength 0 to 100, as rendered | 1–2% |
| Strength 0 to 100, after deconvolution with the known blur (best of 5 settings) | 1–3% |

This covers the picture of the face only, not hair outside the blur, body shape or context.

Recognition itself was measured on LFW as well: at the default strictness, 98% of image pairs of the same person matched and 0.01% of pairs of different people did. Real footage with profiles, masks and motion blur is harder.

## Notes on the Shotcut/MLT host

- **Render safety is `kOfxImageEffectRenderUnsafe` on purpose.** For a thread-safe plugin MLT makes a new instance for each frame, which would lose the tracks. As an unsafe plugin it gets one lasting instance and one frame at a time, and the plugin itself uses all cores through the OpenFX multithread suite.
- MLT returns the current frame for any requested time, so the plugin cannot look ahead.
- The face memory is a string parameter written with `paramSetValue`; MLT saves it in the project. It only uses letters, digits, `.`, `_` and `-`, because MLT reads `=` and `;` as keyframes.
- **A filter that was just added in Shotcut is a damaged copy.** Shotcut makes the filter twice and copies all properties from the first to the second (`Properties::inherit`). That also copies MLT's internal effect object, but without its data pointers: the plugin's instance data is gone and the list MLT uses to pass settings on is empty. Before this was handled, rendering failed and MLT showed the unblurred picture. Now the first render makes new instance data (`detached`), so faces are blurred, but only with the settings copied along (normally the defaults), and a notice on the picture says to save and reopen the project. Filters loaded from a project file are fine, and so are exports, which load one.
- MLT shows the source picture when a render fails, so every failure must blank the output.
- **Letters** (`src/labels.c`) are trails of positions with an 8x8 thumbnail, stored after the people in the face memory. The Setup view also stores every frame in which a letter changes to another track, so the export, which runs in its own process, repeats its decisions. The choice of a letter must not depend on which letters are listed.
- MLT stores choice parameters by label. Changing a label breaks saved projects.
- If a frame cannot be processed, the plugin writes black instead of passing the unblurred picture through.

## Memory checks

`tests/guard.h` puts each heap block next to an inaccessible page (Windows only). To run the tests with it and with undefined-behaviour traps, compile `src/models.S` to an object file first, add `-include tests/guard.h -fsanitize=undefined -fsanitize-trap=undefined -fno-sanitize=alignment` when compiling the rest into a second library, and set `FB_TEST_LIB` to its full path.
