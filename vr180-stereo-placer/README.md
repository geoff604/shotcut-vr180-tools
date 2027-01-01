# VR180 Stereo Placer for Shotcut

Place flat transparent text, logos, and graphics onto side-by-side (SBS) equirectangular VR180 video in [Shotcut](https://www.shotcut.org/) ([GitHub](https://github.com/mltframework/shotcut)) from a **single overlay track (`V2`)**—with true 3D viewing distance (`0.1`–`20.0 m`), yaw, pitch, roll, horizontal FOV, IPD adjustment, and optical infinity lock.

This repository includes:

- **`ofx/`** — **Recommended:** 32-bit float / 16-bit / optional 8-bit **OpenFX** plugin (`vr180_stereo_place_ofx.c`), with thread-safe multi-resolution trig caching, HDR/unclamped float support, premultiplied & straight alpha handling, and once-per-mode-change logging.
- **`frei0r/`** — Lightweight **8-bit `frei0r`** plugin (`vr180_stereo_place.c`) plus Shotcut 26.6+ custom Qt 6 QML extension (`meta.qml`, `ui.qml`).
- **`tools/`** — CLI stereo pixel-offset calculator (`stereo_offset_calc.py`) and exact 16-bit PNG banding checker (`check_bitdepth.py`).
- **`docs/`** — Manual dual-track Shotcut guide, 10-bit timeline checklist, and math/architecture notes.
- **`tests/`** — Python math verification suite (`verify_math.py`).

> **Windows:** download the ready-made OpenFX plugin from the [latest release](https://github.com/geoff604/shotcut-vr180-tools/releases/latest) and follow the [installation guide](../INSTALL.md). You only need to build it if you want to change it.

## Repository Structure

```text
vr180-stereo-placer/
├── .gitignore
├── LICENSE                                  # MIT License
├── Makefile                                 # Build targets (Linux, Win64 MinGW, tests)
├── CMakeLists.txt                           # Alternative CMake build
├── ofx/
│   ├── vr180_stereo_place_ofx.c             # 32-bit float / 16-bit / 8-bit OpenFX plugin
│   ├── Info.plist                           # macOS bundle metadata template
│   └── build.sh                             # Fetches OpenFX headers & builds .ofx.bundle
├── frei0r/
│   ├── vr180_stereo_place.c                 # 8-bit RGBA8888 frei0r 1.2 plugin
│   ├── build.sh                             # Builds .so (Linux) & .dll (Win64 MinGW)
│   └── shotcut-extension/extensions/filters/vr180_stereo_place/
│       ├── meta.qml
│       └── ui.qml
├── tools/
│   ├── stereo_offset_calc.py                # Manual Δx / Pos X calculator & subject matcher
│   └── check_bitdepth.py                    # Pure-stdlib + NumPy 16-bit PNG bit-depth test
├── docs/
│   ├── manual-shotcut-workflow.md
│   ├── 10bit-timeline-guide.md
│   └── architecture-and-notes.md
└── tests/
    └── verify_math.py                       # Projection, basis, disparity & table tests
```

## Quick Start: OpenFX Plugin (Recommended)

### 1. Build (Linux or Ubuntu WSL for Windows `.ofx`)

Install build dependencies once on Ubuntu / WSL:

```bash
sudo apt update && sudo apt install -y git gcc make gcc-mingw-w64-x86-64
```

Then run:

```bash
./ofx/build.sh
# Or strictly disallow 8-bit negotiation:
# NO_BYTE=1 ./ofx/build.sh
```

This clones the official BSD-licensed OpenFX C headers into `openfx/` (gitignored) and builds `build/VR180StereoPlacer.ofx.bundle` containing `Win64/VR180StereoPlacer.ofx` and/or `Linux-x86-64/VR180StereoPlacer.ofx`.

### 1b. Direct Windows 11 Build (PowerShell + WinLibs / MinGW-w64)

Install GCC once if needed: `winget install --id BrechtSanders.WinLibs.POSIX.UCRT --exact` (then open a new PowerShell window).

```powershell
git clone --depth 1 https://github.com/AcademySoftwareFoundation/openfx.git
New-Item -ItemType Directory -Force "build\VR180StereoPlacer.ofx.bundle\Contents\Win64" | Out-Null
gcc -std=c11 -O3 -Wall -Wextra -shared -fvisibility=hidden `
    -I"openfx\include" ofx\vr180_stereo_place_ofx.c -lm -static-libgcc `
    -o "build\VR180StereoPlacer.ofx.bundle\Contents\Win64\VR180StereoPlacer.ofx"
```

### 2. Install & Enable in Shotcut

Copy the entire `build/VR180StereoPlacer.ofx.bundle` folder into your OpenFX plugins directory:

- **Windows (system-wide, requires admin):** `C:\Program Files\Common Files\OFX\Plugins\VR180StereoPlacer.ofx.bundle\` *(survives Shotcut upgrades)*
- **Windows (per-user, no admin):** `%LOCALAPPDATA%\OFX\Plugins\VR180StereoPlacer.ofx.bundle\` with user env var `OFX_PLUGIN_PATH` set to `%LOCALAPPDATA%\OFX\Plugins`
- **Linux:** `/usr/local/OFX/Plugins/VR180StereoPlacer.ofx.bundle/` *(or `/usr/OFX/Plugins/`, or set `OFX_PLUGIN_PATH`)*
- **macOS:** `~/Library/OFX/Plugins/VR180StereoPlacer.ofx.bundle/` *(or `/Library/OFX/Plugins/`)*

Then in Shotcut:
1. Enable **`Settings > Allow External Plugins`** and restart Shotcut.
2. Launch Shotcut with `--experimental` (e.g., `"C:\Program Files\Shotcut\shotcut.exe" --experimental`; you can add `--experimental` to your shortcut target).
3. Select a clip/track, open the **Filters** panel, click **+** (Add a Filter), then click the **build/wrench icon** (**Manage Add-on Filters**) to the left of **Favorite**.
4. Search for **VR180 Stereo Placer**, check its box, and click **OK**.

*(Note: In Shotcut 26.11, your enabled add-ons are saved in `shotcut.ini`, but you still need `--experimental` on each launch for add-on OpenFX filters to load.)*

### 3. Use in a Timeline

1. Put your stitched 2:1 SBS VR180 footage on **V1**.
2. Add a transparent text clip (**`Open Other > Text`** → `transparent` preset) on **V2**. Keep `Text: Simple` centered at full timeline resolution (`W × H`).
3. Add **`VR180 Stereo Placer`** (under **Filters > Video**, group `VR180`) **directly below** `Text: Simple`.
4. Adjust **Yaw**, **Pitch**, **Roll**, **Horizontal FOV**, **Distance (m)**, and **IPD (mm)**—or toggle **Lock at Infinity**.
5. Quick orientation check: bump **Pitch** to `+15°` and confirm the text moves **upward**.

### Runtime Diagnostics

The OpenFX plugin logs one line to `stderr` whenever the negotiated `(depth, src size, render window, alpha mode)` changes:

```text
[VR180StereoPlacer] depth=OfxBitDepthFloat src=8192x4096 win=8192x4096 (full) alpha=unpremult trig_cache=miss
```

Control verbosity via environment variable:
- unset (default): log once per distinct mode/window change
- `VR180_OFX_LOG=0`: disable logging
- `VR180_OFX_LOG=all`: log every render call

## Alternative: `frei0r` Plugin + Custom QML UI (8-Bit Only)

If you prefer not to enable Shotcut's external plugin toggle and only work in 8-bit SDR:

1. Install headers & build:
   ```bash
   sudo apt install -y frei0r-plugins-dev gcc-mingw-w64-x86-64
   ./frei0r/build.sh
   ```
2. Copy `build/frei0r/vr180_stereo_place.dll` to `C:\Program Files\Shotcut\lib\frei0r-1\` (or `.so` to Shotcut's Linux `lib/frei0r-1/`).
3. Copy `frei0r/shotcut-extension/extensions/filters/vr180_stereo_place/` into Shotcut's App Data Directory (**`Settings > App Data Directory > Show…`** → `extensions/filters/`).
4. Restart Shotcut and check **`View > Application Log`** if needed.

## Utilities & Tests

```bash
# Run projection math verification suite
python3 tests/verify_math.py

# Print manual Shotcut offset table or compute custom distance / subject match
python3 tools/stereo_offset_calc.py --table
python3 tools/stereo_offset_calc.py --width 8640 --distance 2.5 --ipd 63
python3 tools/stereo_offset_calc.py --width 8192 --match 1800 5868

# Check whether Shotcut kept 10-bit depth during V1 + V2 compositing
python3 tools/check_bitdepth.py frame_no_text.png frame_with_text.png --box 100 100 300 300
```

## Documentation

- [`docs/manual-shotcut-workflow.md`](docs/manual-shotcut-workflow.md) — Built-in dual-track filter guide and reference table
- [`docs/10bit-timeline-guide.md`](docs/10bit-timeline-guide.md) — Keeping Shotcut 10-bit end to end
- [`docs/architecture-and-notes.md`](docs/architecture-and-notes.md) — Ray-plane math, trig cache, logging, and 8-bit performance notes

## License

MIT License — see [`LICENSE`](LICENSE).
