# VR180 Face Blur

An OpenFX plugin for [Shotcut](https://www.shotcut.org/) ([GitHub](https://github.com/mltframework/shotcut)) that finds, tracks and permanently blurs faces in **side-by-side VR180** video (and flat video).
You choose who stays visible: for example, keep your own face and blur everybody else.

- **Blur everyone except the people you list**, or blur only the people you list. Faces are recognized, so somebody who leaves and comes back, or appears after a cut, keeps the same number.
- **Made for VR180.** Faces are found all over the 180° view, including near the edges, top and bottom. Both eyes get the same blur patch at the depth of the face, so it does not shimmer or float in the headset.
- **Cannot be undone.** The face is reduced to a few soft patches of colour, wider than any facial feature, even at the lowest strength.
- **Fast.** Multi-threaded CPU code with AVX2, no GPU and no extra downloads: about 35 ms per 8192×4096 frame and 22 ms per 4096×2048 frame on a 16-thread desktop PC (blurring everyone, see [Speed](#speed)).
- **8-bit, 16-bit and float**, so it works in 10-bit projects.

## Quick start

Install and enable the plugin as described in the [installation guide](../INSTALL.md), then add **VR180 Face Blur** to a clip, or to a whole track.

> **After adding the filter in Shotcut, save the project and open it again.** Until then every face is blurred with the default settings, your changes to the settings do nothing, and a yellow notice on the picture reminds you. This is caused by a [bug in Shotcut](https://github.com/mltframework/shotcut/issues/1998). The same goes for a pasted filter.

Every face is now blurred. If that is all you need, you are done.

**To keep someone visible:**

1. Set **View** to **Setup: Face Numbers**. Every face gets a number.
2. Play or scrub through a few places where the person's face is clearly visible, so the plugin learns it.
3. Type the number into **Face Numbers**, for example `1`, or `1, 3` for several people. Their rings turn green, which means visible.
4. Set **View** back to **Final Result**, and save the project.

**Watch the finished video before you publish it.** No detector finds every face. See [Fixing problems](#fixing-problems).

## Settings

| Setting | What it does |
|---|---|
| **View** | *Final Result* for export. *Setup: Face Numbers* shows numbers and rings: red is blurred, green is visible. A yellow letter marks something without a number. *Setup: Face Numbers (Blur Off)* also turns the blur off, with a warning on the picture. |
| **Blur** | *Everyone Except Listed Faces* or *Only Listed Faces*. |
| **Face Numbers** | Numbers and [letters](#letters) from the Setup view: `1, 3`, `2-5` or `1, B`. |
| **Blur Strength** | 0 already hides the face. Higher values also remove skin tones and shading. |
| **Blur Size (%)** | Raise it to cover hair and ears. |
| **Edge Softness** | Width of the soft edge. |
| **Video Layout** | VR180 side-by-side (default), VR180 single eye, flat side-by-side, or flat. |
| **Detection Detail** | *High* finds smaller and more distant faces; *Fast* is for close-ups or slower computers. |
| **Detection Sensitivity** | Raise it if a face is missed, lower it if other things get blurred. |
| **Recognition Strictness** | Lower it if a listed person gets blurred, raise it if somebody else is taken for them. |
| **Hold After Lost (frames)** | Keeps blurring this long after a face turns away or is hidden. |
| **Manual Area** | A round area, set by **X**, **Y**, **Size** and **Distance**, that is always blurred, or in which faces are never blurred. X, Y, Size and Distance can be keyframed. |
| **Face Memory** | Filled in by the Setup view. Reset it to forget all faces. |

Strength, size, softness and the area position can be keyframed.

## Letters

Something the plugin cannot recognize gets a yellow letter (`A` to `Z`, then `AA`...) instead of a number: a face that is too small or turned away, or a thing mistaken for a face, such as a hand. List the letter in **Face Numbers** to treat it like a listed face.

- **A letter belongs to one moment, not to a person.** It follows one object for as long as it is tracked. After a cut, or when the object was lost for a while, there is a new letter.
- **Play through the whole time the object is visible in the Setup view.** The plugin saves where the object was at which time. Where it was not played, the letter may have no effect.
- **A letter never uncovers a clear face** in *Everyone Except Listed Faces*: as soon as the plugin sees a recognizable face there, it is blurred. An unclear face can become visible, so only list letters of things you have looked at.
- **Moving the clip, trimming its start or pasting the filter to another clip makes the letters useless.** Remove them from the list and play the Setup view again. Numbers keep working.
- `?` means that there is no letter, for example because the memory is full (6000 positions). Reset **Face Memory** to start again.

## Which mode is safer?

*Everyone Except Listed Faces* fails safe: when the plugin is not sure who somebody is, it blurs them. The person you listed may be blurred for a moment, but strangers are not shown because of a recognition mistake.

*Only Listed Faces* works the other way: a listed person who is not recognized, for example in profile, stays visible. Use it only when that is acceptable, and check the result closely.

## Fixing problems

| Problem | Try |
|---|---|
| A face is missed | Raise **Detection Sensitivity**, or set **Detection Detail** to *High*. For what is still missed, use **Manual Area: Always Blur This Area** (add another copy of the filter for each further area). |
| A face is visible just before the blur starts | The plugin only sees the current frame, so it cannot blur a face before it can detect it. Cover that moment with a Manual Area. |
| Something that is not a face is blurred | List its [letter](#letters), or lower **Detection Sensitivity**. |
| A face shows a letter | It is too small, blurred or turned away to recognize, or it is not a face. See [Letters](#letters). To get a number, play on until it faces the camera, or raise **Settings > Preview Scaling** in Shotcut. |
| The person to keep gets blurred at times | Go to that moment in the Setup view so the plugin learns the angle. If they show a second number there, list both numbers. Then try a lower **Recognition Strictness**. |
| Somebody else stays visible | Raise **Recognition Strictness**. |
| The blur lingers after a person leaves | Lower **Hold After Lost**. |

Use one copy of the filter per track or clip. To use the same numbers on several clips, set up one of them first, then copy and paste the filter.

## Privacy

- Everything runs on your computer. Nothing is sent anywhere.
- **Face Memory is biometric data.** The project file (`.mlt`) stores a numeric fingerprint of each face seen in the Setup view. For things with a [letter](#letters) it stores positions and tiny 8x8 grey thumbnails. None of this is written into the exported video. Reset **Face Memory** before you share a project file, unless you want the recipient to have it.
- Blurring a face does not make a person anonymous. Voice, clothes, tattoos, name tags, reflections and the location can still identify them.
- Do not publish the original next to the blurred version, and remember that thumbnails and proxies are made from the original.

## Build

You need GCC or Clang (on Windows: [MinGW-w64](https://winlibs.com)) and the OpenFX headers. The model files are included.

```bash
./ofx/build.sh          # Linux, macOS, or Windows with Git Bash; fetches the headers if needed
```

For Windows PowerShell see the [main README](../README.md). CMake works too: `cmake -S . -B build -G Ninja -DOFX_INCLUDE_DIR=path/to/openfx/include`, then `cmake --build build`.

The plugin was developed and tested on Windows with GCC 16 and melt 7.43 (Shotcut 26.11). The Linux and macOS builds have not been tested yet.

## Tests

The tests render VR180 scenes, run the whole engine on them and check who is blurred, stereo depth, pixel formats, face memory, cuts, crossing people and more. They need Python 3 with `numpy` and `Pillow`.

```bash
mkdir -p build/tests
gcc -O3 -std=gnu11 -Wa,-muse-unaligned-vector-move -shared -static -I. -Isrc tests/bench_lib.c src/*.c src/models.S -lm -o build/tests/fbtest.dll   # Windows
python tests/test_engine.py
```

On Linux: `make test`. Set the environment variable `VR180_FACE_BLUR_LOG=1` to print the time spent on every frame.

### Speed

After building the test library as above (`make test` on Linux):

```bash
python tests/benchmark.py
```

It takes about half a minute and prints the time per frame at 4K and 8K, plus a checksum of the output to check that a faster version still produces the same picture. Close other programs, and run it at least three times for each version. Earlier results: [speed log](docs/speed-log.md).

[How it works](docs/architecture-and-notes.md) · [Third-party notices](THIRD_PARTY_NOTICES.md) · License: [MIT](LICENSE); the included face models are MIT (YuNet) and Apache 2.0 (SFace).
