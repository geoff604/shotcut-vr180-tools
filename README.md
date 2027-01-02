# Shotcut VR180 Tools

OpenFX VR180 plugins for [Shotcut](https://www.shotcut.org/) ([GitHub](https://github.com/mltframework/shotcut)): face blur, 3D text and logo placer, anaglyph preview, LUT with intensity (MIT License).

## What Is VR180?

VR180 is a 3D video format that covers the front half of your surroundings: 180° from left to right and from top to bottom. A camera with two wide-angle lenses, set about as far apart as your eyes, records a separate picture for each eye. In a VR headset you can look around and see real depth, as if you were sitting where the camera was. Without a headset, sites such as YouTube can show the same video as a normal flat picture.

It suits anything where being there matters: travel, food, concerts, events, family memories and teaching. Compared with 360° video, it puts all of its detail in front of the viewer, and the person filming can stay out of the picture behind the camera.

While editing, a VR180 video is usually one wide picture with the left eye's view next to the right eye's (*side-by-side*). Most video filters do not know that. A title or a blur must appear in both halves, warped to match the 180° picture and shifted slightly to sit at the right depth, or it looks wrong and is uncomfortable to watch in a headset. The plugins here take care of that in Shotcut.

## Included Plugins

| Folder | Plugin Name | OpenFX ID | Purpose |
|---|---|---|---|
| [`vr180-anaglyph-preview`](vr180-anaglyph-preview/README.md) | **VR180 Anaglyph Preview** | `com.geoffmobile.vr180_anaglyph` | Real-time red/cyan & pure red/blue 3D glasses preview (8/16/32f, multi-threaded CPU, Dubois matrices, zero-copy bypass) |
| [`vr180-stereo-placer`](vr180-stereo-placer/README.md) | **VR180 Stereo Placer** | `com.geoffmobile.vr180_stereo_placer` | Single-pass 3D overlay placer (text, titles, logos) for both SBS eyes from one track (`0.1`–`20.0 m`, yaw/pitch/roll/FOV/IPD/infinity) |
| [`vr180-face-blur`](vr180-face-blur/README.md) | **VR180 Face Blur** | `com.geoffmobile.vr180_face_blur` | Finds, tracks and permanently blurs faces at matching depth in both eyes; keep chosen people visible and blur everyone else (8/16/32f, multi-threaded CPU, OpenFX only) |
| [`vr180-lut3d`](vr180-lut3d/README.md) | **VR180 LUT (3D)** | `com.geoffmobile.vr180_lut3d` | Applies a `.cube` colour LUT with adjustable intensity, without an opacity mask, which can leak memory in Shotcut (8/16/32f, multi-threaded CPU, tetrahedral, OpenFX only) |

`vr180-stereo-placer` also includes CLI helpers ([`stereo_offset_calc.py`](vr180-stereo-placer/tools/stereo_offset_calc.py), [`check_bitdepth.py`](vr180-stereo-placer/tools/check_bitdepth.py)) and workflow guides (manual dual-track method and 10-bit pipeline checklist).

## Download & Install (Windows)

**[Download the latest release](https://github.com/geoff604/shotcut-vr180-tools/releases/latest)**, then follow the [installation guide](INSTALL.md). You do not need to build anything.

`VR180-Tools-All-Windows-x64.zip` has all OpenFX plugins; the other zip files have one plugin each. What changed in each version is in the [changelog](CHANGELOG.md). On Linux and macOS, build from source as described below.

## Requirements

- **[Shotcut](https://www.shotcut.org/) 26.6+** (26.9+ recommended for Adjustment Clips and **Settings > Allow External Plugins**).
- To build from source: a C11 compiler (`gcc`, `clang`, or MinGW-w64) and `git` (to fetch the official BSD-licensed OpenFX C headers).
- Python 3 (optional, to run the tests and CLI utilities; `check_bitdepth.py` uses `numpy`, the face blur tests use `numpy` and `Pillow`).

---

## Build from Source (Windows — PowerShell, No Admin Required)

1. **Install a portable C compiler (one time):**
   ```powershell
   winget install --id BrechtSanders.WinLibs.POSIX.UCRT --exact
   ```
   Open a new PowerShell window so `gcc` is on your `PATH`.

2. **Clone this repository and fetch the OpenFX headers (one time):**
   ```powershell
   git clone https://github.com/geoff604/shotcut-vr180-tools.git
   cd shotcut-vr180-tools
   git clone --depth 1 https://github.com/AcademySoftwareFoundation/openfx.git vr180-anaglyph-preview\openfx
   ```

3. **Build the OpenFX plugins:**
   ```powershell
   New-Item -ItemType Directory -Force `
     vr180-anaglyph-preview\build\VR180AnaglyphPreview.ofx.bundle\Contents\Win64, `
     vr180-stereo-placer\build\VR180StereoPlacer.ofx.bundle\Contents\Win64, `
     vr180-face-blur\build\VR180FaceBlur.ofx.bundle\Contents\Win64, `
     vr180-lut3d\build\VR180Lut3D.ofx.bundle\Contents\Win64 | Out-Null

   gcc -O3 -std=c11 -Wall -Wextra -shared -fvisibility=hidden `
     -Ivr180-anaglyph-preview\openfx\include `
     vr180-anaglyph-preview\ofx\vr180_anaglyph_ofx.c -lm -static-libgcc `
     -o vr180-anaglyph-preview\build\VR180AnaglyphPreview.ofx.bundle\Contents\Win64\VR180AnaglyphPreview.ofx

   gcc -O3 -std=c11 -Wall -Wextra -shared -fvisibility=hidden `
     -Ivr180-anaglyph-preview\openfx\include `
     vr180-stereo-placer\ofx\vr180_stereo_place_ofx.c -lm -static-libgcc `
     -o vr180-stereo-placer\build\VR180StereoPlacer.ofx.bundle\Contents\Win64\VR180StereoPlacer.ofx

   gcc -O3 -std=gnu11 -Wall -Wextra -shared -static -fvisibility=hidden `
     "-Wa,-muse-unaligned-vector-move" "-Wa,-Ivr180-face-blur" `
     -Ivr180-anaglyph-preview\openfx\include `
     vr180-face-blur\ofx\vr180_face_blur_ofx.c vr180-face-blur\src\*.c vr180-face-blur\src\models.S -lm `
     -o vr180-face-blur\build\VR180FaceBlur.ofx.bundle\Contents\Win64\VR180FaceBlur.ofx

   gcc -O3 -std=gnu11 -Wall -Wextra -shared -fvisibility=hidden `
     -Ivr180-anaglyph-preview\openfx\include `
     vr180-lut3d\ofx\vr180_lut3d_ofx.c -lm -static-libgcc `
     -o vr180-lut3d\build\VR180Lut3D.ofx.bundle\Contents\Win64\VR180Lut3D.ofx
   ```
   The `.ofx` binaries link only against Windows system/UCRT DLLs — no extra MinGW DLLs need to be copied.

4. **Run the tests (optional):**
   ```powershell
   python vr180-anaglyph-preview\tests\verify_anaglyph.py
   python vr180-stereo-placer\tests\verify_math.py

   New-Item -ItemType Directory -Force vr180-anaglyph-preview\build\tests | Out-Null
   gcc -O3 -std=c11 -Wall -Wextra -Ivr180-anaglyph-preview `
     vr180-anaglyph-preview\tests\test_anaglyph_core.c -lm `
     -o vr180-anaglyph-preview\build\tests\test_anaglyph_core.exe
   .\vr180-anaglyph-preview\build\tests\test_anaglyph_core.exe

   New-Item -ItemType Directory -Force vr180-face-blur\build\tests | Out-Null
   gcc -O3 -std=gnu11 -shared -static "-Wa,-muse-unaligned-vector-move" "-Wa,-Ivr180-face-blur" -Ivr180-face-blur\src `
     vr180-face-blur\tests\bench_lib.c vr180-face-blur\src\*.c vr180-face-blur\src\models.S -lm `
     -o vr180-face-blur\build\tests\fbtest.dll
   python vr180-face-blur\tests\test_engine.py

   New-Item -ItemType Directory -Force vr180-lut3d\build\tests | Out-Null
   gcc -O2 -std=gnu11 -Wall -Wextra vr180-lut3d\tests\test_lut3d_core.c -lm -o vr180-lut3d\build\tests\test_lut3d_core.exe
   .\vr180-lut3d\build\tests\test_lut3d_core.exe
   ```

5. **Install the plugin bundles:**

   - **Option A — Per-user (no administrator rights needed):**
     ```powershell
     $dst = "$env:LOCALAPPDATA\OFX\Plugins"
     New-Item -ItemType Directory -Force $dst | Out-Null
     Copy-Item -Recurse -Force vr180-anaglyph-preview\build\VR180AnaglyphPreview.ofx.bundle $dst
     Copy-Item -Recurse -Force vr180-stereo-placer\build\VR180StereoPlacer.ofx.bundle $dst
     Copy-Item -Recurse -Force vr180-face-blur\build\VR180FaceBlur.ofx.bundle $dst
     Copy-Item -Recurse -Force vr180-lut3d\build\VR180Lut3D.ofx.bundle $dst
     $old = [Environment]::GetEnvironmentVariable('OFX_PLUGIN_PATH', 'User')
     if (($old -split ';') -notcontains $dst) {
       [Environment]::SetEnvironmentVariable('OFX_PLUGIN_PATH', ((@($old, $dst) | Where-Object { $_ }) -join ';'), 'User')
     }
     ```
     *(Folders that are already in `OFX_PLUGIN_PATH` are kept. Restart Shotcut after setting the variable.)*

   - **Option B — System-wide (run in an elevated PowerShell):**
     ```powershell
     $dst = "C:\Program Files\Common Files\OFX\Plugins"
     New-Item -ItemType Directory -Force $dst | Out-Null
     Copy-Item -Recurse -Force vr180-anaglyph-preview\build\VR180AnaglyphPreview.ofx.bundle $dst
     Copy-Item -Recurse -Force vr180-stereo-placer\build\VR180StereoPlacer.ofx.bundle $dst
     Copy-Item -Recurse -Force vr180-face-blur\build\VR180FaceBlur.ofx.bundle $dst
     Copy-Item -Recurse -Force vr180-lut3d\build\VR180Lut3D.ofx.bundle $dst
     ```

   Both locations survive Shotcut upgrades.

   **Settings panel of VR180 LUT (3D):** copy the folder `vr180-lut3d\shotcut-extension\extensions` into Shotcut's App Data Directory (**Settings > App Data Directory > Show**).

---

## Build & Install (Linux / macOS / WSL Cross-Compile)

```bash
git clone https://github.com/geoff604/shotcut-vr180-tools.git
cd shotcut-vr180-tools

# Build the OpenFX bundles (auto-clones OpenFX headers if missing)
(cd vr180-anaglyph-preview && ./ofx/build.sh)
(cd vr180-stereo-placer    && ./ofx/build.sh)
(cd vr180-face-blur        && ./ofx/build.sh)
(cd vr180-lut3d            && ./ofx/build.sh)

# Run tests
(cd vr180-anaglyph-preview && make test)
(cd vr180-stereo-placer    && make test)
(cd vr180-face-blur        && make test)
(cd vr180-lut3d            && make test)
```

Copy the `build/*.ofx.bundle` folders to:
- **Linux:** `/usr/local/OFX/Plugins/` (or `/usr/OFX/Plugins/`, or set `OFX_PLUGIN_PATH`)
- **macOS:** `~/Library/OFX/Plugins/` (or `/Library/OFX/Plugins/`)
- **Windows (if cross-compiled from WSL with `gcc-mingw-w64-x86-64`):** see the Windows install step above.

---

## Enable the Plugins in Shotcut

1. Close and reopen Shotcut so it picks up any newly set `OFX_PLUGIN_PATH`.
2. Turn on **Settings > Allow External Plugins** (defaults to off) and restart Shotcut.
3. Launch Shotcut with the `--experimental` flag so Shotcut loads add-on OpenFX filters and shows the add-on filter manager:
   - **Windows:** `"C:\Program Files\Shotcut\shotcut.exe" --experimental` *(adjust path if installed elsewhere; you can also append `--experimental` to your desktop shortcut target so you don't have to run it from a terminal)*
   - **macOS:** `open -a shotcut --args --experimental`
   - **Linux:** `shotcut --experimental`
4. Select a clip or track on the timeline (or the **Output** track), open the **Filters** panel, click **+** (Add a Filter), then click the **build/wrench icon** (**Manage Add-on Filters**) to the left of the **Favorite** button.
5. Search for **VR180 Anaglyph Preview**, **VR180 Stereo Placer** and **VR180 Face Blur**, check their boxes, and click **OK**. Leave **VR180 LUT (3D)** unchecked if you installed its settings panel: it is then already in the filter list.

Your selections are saved in `shotcut.ini` (`addOnServices`), but in Shotcut 26.11 you currently still need to launch with `--experimental` each time for add-on OpenFX filters to load (or install permanent `meta.qml` + `ui.qml` wrappers in your App Data Directory under `extensions/filters/` — see [usage-and-shotcut-setup.md](vr180-anaglyph-preview/docs/usage-and-shotcut-setup.md)).

> **Important (Anaglyph Preview):** Remember to turn off **Enable Anaglyph** (or hide the Adjustment Clip track) before exporting your final VR180 video so preview colors are not baked into the render.

## Documentation

- **VR180 Anaglyph Preview:** [README](vr180-anaglyph-preview/README.md) · [Shotcut Setup & Toggle Guide](vr180-anaglyph-preview/docs/usage-and-shotcut-setup.md)
- **VR180 Stereo Placer:** [README](vr180-stereo-placer/README.md) · [10-Bit Timeline Guide](vr180-stereo-placer/docs/10bit-timeline-guide.md) · [Manual Dual-Track Workflow](vr180-stereo-placer/docs/manual-shotcut-workflow.md) · [Architecture & Math Notes](vr180-stereo-placer/docs/architecture-and-notes.md)
- **VR180 Face Blur:** [README](vr180-face-blur/README.md) · [Architecture & Notes](vr180-face-blur/docs/architecture-and-notes.md)
- **VR180 LUT (3D):** [README](vr180-lut3d/README.md)

The `frei0r/` directories of the Anaglyph Preview and Stereo Placer plugins hold older 8-bit `frei0r` versions (with custom Shotcut Qt 6 QML panels). They are kept as source code for reference and are not part of the releases.

## License

MIT License — see [`LICENSE`](LICENSE) (also included in each plugin directory). VR180 Face Blur also embeds third-party face models under MIT and Apache 2.0: see its [notices](vr180-face-blur/THIRD_PARTY_NOTICES.md).
