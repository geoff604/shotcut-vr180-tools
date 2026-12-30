# Shotcut VR180 Tools

OpenFX (and optional 8-bit `frei0r`) plugins for editing **Side-by-Side VR180** video in **Shotcut 26.6+** (MIT License).

## Included Plugins

| Folder | Plugin Name | OpenFX ID | Purpose |
|---|---|---|---|
| [`vr180-anaglyph-preview`](vr180-anaglyph-preview/README.md) | **VR180 Anaglyph Preview** | `com.geoffmobile.vr180anaglyph` | Real-time red/cyan & pure red/blue 3D glasses preview (8/16/32f, multi-threaded CPU, Dubois matrices, zero-copy bypass) |
| [`vr180-stereo-placer`](vr180-stereo-placer/README.md) | **VR180 Stereo Placer** | `com.geoffmobile.vr180_stereo_placer` | Single-pass 3D overlay placer (text, titles, logos) for both SBS eyes from one track (`0.1`–`20.0 m`, yaw/pitch/roll/FOV/IPD/infinity) |

`vr180-stereo-placer` also includes CLI helpers ([`stereo_offset_calc.py`](vr180-stereo-placer/tools/stereo_offset_calc.py), [`check_bitdepth.py`](vr180-stereo-placer/tools/check_bitdepth.py)) and workflow guides (manual dual-track method and 10-bit pipeline checklist).

## Requirements

- **Shotcut 26.6+** (26.9+ recommended for Adjustment Clips and **Settings > Allow External Plugins**).
- A C11 compiler (`gcc`, `clang`, or MinGW-w64) and `git` (to fetch the official BSD-licensed OpenFX C headers).
- Python 3 (optional, to run the math verification tests and CLI utilities; `check_bitdepth.py` uses `numpy`).

---

## Build & Install (Windows — PowerShell, No Admin Required)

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

3. **Build both OpenFX plugins:**
   ```powershell
   New-Item -ItemType Directory -Force `
     vr180-anaglyph-preview\build\VR180AnaglyphPreview.ofx.bundle\Contents\Win64, `
     vr180-stereo-placer\build\VR180StereoPlacer.ofx.bundle\Contents\Win64 | Out-Null

   gcc -O3 -std=c11 -Wall -Wextra -shared -fvisibility=hidden `
     -Ivr180-anaglyph-preview\openfx\include `
     vr180-anaglyph-preview\ofx\vr180_anaglyph_ofx.c -lm -static-libgcc `
     -o vr180-anaglyph-preview\build\VR180AnaglyphPreview.ofx.bundle\Contents\Win64\VR180AnaglyphPreview.ofx

   gcc -O3 -std=c11 -Wall -Wextra -shared -fvisibility=hidden `
     -Ivr180-anaglyph-preview\openfx\include `
     vr180-stereo-placer\ofx\vr180_stereo_place_ofx.c -lm -static-libgcc `
     -o vr180-stereo-placer\build\VR180StereoPlacer.ofx.bundle\Contents\Win64\VR180StereoPlacer.ofx
   ```
   Both `.ofx` binaries link only against Windows system/UCRT DLLs — no extra MinGW DLLs need to be copied.

4. **Run the tests (optional):**
   ```powershell
   python vr180-anaglyph-preview\tests\verify_anaglyph.py
   python vr180-stereo-placer\tests\verify_math.py

   New-Item -ItemType Directory -Force vr180-anaglyph-preview\build\tests | Out-Null
   gcc -O3 -std=c11 -Wall -Wextra -Ivr180-anaglyph-preview `
     vr180-anaglyph-preview\tests\test_anaglyph_core.c -lm `
     -o vr180-anaglyph-preview\build\tests\test_anaglyph_core.exe
   .\vr180-anaglyph-preview\build\tests\test_anaglyph_core.exe
   ```

5. **Install the plugin bundles:**

   - **Option A — Per-user (no administrator rights needed):**
     ```powershell
     $dst = "$env:LOCALAPPDATA\OFX\Plugins"
     New-Item -ItemType Directory -Force $dst | Out-Null
     Copy-Item -Recurse -Force vr180-anaglyph-preview\build\VR180AnaglyphPreview.ofx.bundle $dst
     Copy-Item -Recurse -Force vr180-stereo-placer\build\VR180StereoPlacer.ofx.bundle $dst
     [Environment]::SetEnvironmentVariable('OFX_PLUGIN_PATH', $dst, 'User')
     ```
     *(If you already have other folders in `OFX_PLUGIN_PATH`, append `;$dst` instead of overwriting it. Restart Shotcut after setting the variable.)*

   - **Option B — System-wide (run in an elevated PowerShell):**
     ```powershell
     $dst = "C:\Program Files\Common Files\OFX\Plugins"
     New-Item -ItemType Directory -Force $dst | Out-Null
     Copy-Item -Recurse -Force vr180-anaglyph-preview\build\VR180AnaglyphPreview.ofx.bundle $dst
     Copy-Item -Recurse -Force vr180-stereo-placer\build\VR180StereoPlacer.ofx.bundle $dst
     ```

   Both locations survive Shotcut upgrades.

---

## Build & Install (Linux / macOS / WSL Cross-Compile)

```bash
git clone https://github.com/geoff604/shotcut-vr180-tools.git
cd shotcut-vr180-tools

# Build both OpenFX bundles (auto-clones OpenFX headers if missing)
(cd vr180-anaglyph-preview && ./ofx/build.sh)
(cd vr180-stereo-placer    && ./ofx/build.sh)

# Run tests
(cd vr180-anaglyph-preview && make test)
(cd vr180-stereo-placer    && make test)
```

Copy both `build/*.ofx.bundle` folders to:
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
5. Search for **VR180 Anaglyph Preview** and **VR180 Stereo Placer**, check both boxes, and click **OK**.

Your selections are saved in `shotcut.ini` (`addOnServices`), but in Shotcut 26.11 you currently still need to launch with `--experimental` each time for add-on OpenFX filters to load (or install permanent `meta.qml` + `ui.qml` wrappers in your App Data Directory under `extensions/filters/` — see [usage-and-shotcut-setup.md](vr180-anaglyph-preview/docs/usage-and-shotcut-setup.md)).

> **Important (Anaglyph Preview):** Remember to turn off **Enable Anaglyph** (or hide the Adjustment Clip track) before exporting your final VR180 video so preview colors are not baked into the render.

## Documentation

- **VR180 Anaglyph Preview:** [README](vr180-anaglyph-preview/README.md) · [Shotcut Setup & Toggle Guide](vr180-anaglyph-preview/docs/usage-and-shotcut-setup.md)
- **VR180 Stereo Placer:** [README](vr180-stereo-placer/README.md) · [10-Bit Timeline Guide](vr180-stereo-placer/docs/10bit-timeline-guide.md) · [Manual Dual-Track Workflow](vr180-stereo-placer/docs/manual-shotcut-workflow.md) · [Architecture & Math Notes](vr180-stereo-placer/docs/architecture-and-notes.md)

Optional 8-bit `frei0r` fallbacks (with custom Shotcut Qt 6 QML panels) are included under each plugin's `frei0r/` directory.

## License

MIT License — see [`vr180-anaglyph-preview/LICENSE`](vr180-anaglyph-preview/LICENSE) and [`vr180-stereo-placer/LICENSE`](vr180-stereo-placer/LICENSE).
