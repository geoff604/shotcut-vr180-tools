# VR180 Anaglyph Preview for Shotcut

A lightweight, high-performance OpenFX (8-bit, 16-bit, and 32-bit float) and optional frei0r (8-bit) preview renderer plugin for [Shotcut](https://www.shotcut.org/) ([GitHub](https://github.com/mltframework/shotcut)) **26.6+** that lets you inspect **Side-by-Side VR180**, **Half-SBS**, and **Top-Bottom** stereo timelines with red/cyan or classic pure red/blue 3D glasses.

Built as a sibling companion project to `vr180-stereo-placer` (MIT License).

> **Windows:** download the ready-made OpenFX plugin from the [latest release](https://github.com/geoff604/shotcut-vr180-tools/releases/latest) and follow the [installation guide](../INSTALL.md). You only need to build it if you want to change it.

## Key Highlights

* **True Zero-Copy Bypass:** Turning off **Enable Anaglyph** responds via OpenFX `kOfxImageEffectActionIsIdentity`, letting Shotcut skip pixel processing completely (with a row-wise `memcpy` fallback).
* **Multi-Threaded CPU Rendering:** Splits rows across `OfxMultiThreadSuiteV1` threads (matching Shotcut's OpenFX CPU runtime) for smooth scrubbing on 4K–8K VR180 timelines (`8192×4096`, `8640×4320`, and scaled preview proxies).
* **Q14 Fixed-Point + Fast Scaling Paths:** 8-bit and 16-bit pipelines use integer Dubois math (`>> 14`), exact 1:1 sequential reads for **Centered (True Aspect)**, `>> 1` doubling for **Zoom Crop (Fill Frame)**, and division-free Q16 DDA stepping for arbitrary preview scales.
* **Linear-Light Dubois Option:** Precomputed 4096-entry sRGB/linear LUTs allocated once at plugin load (`kOfxActionLoad` / `f0r_init`) with zero per-frame allocations.
* **Buffer-Safety Hardened:** Supports negative `rowBytes` (flipped buffers), odd dimensions, `NaN`/`Inf` float clamping, and in-place aliasing (`src == dst`) fallback copy.
* **Six Glasses Modes:** Dubois Red/Cyan, Color Red/Cyan, Half-Color Red/Cyan, Mono Red/Cyan, Pure Red/Blue (Mono), and Pure Red/Blue (Color).

## Directory Layout

```text
vr180-anaglyph-preview/
├── anaglyph_core.h              # Shared C11 rendering engine
├── ofx/
│   ├── vr180_anaglyph_ofx.c     # Primary OpenFX plugin (8/16/32f, multi-threaded)
│   ├── Info.plist               # macOS bundle metadata
│   └── build.sh                 # Auto-clones OpenFX headers; builds Linux/macOS/Win64
├── frei0r/
│   ├── vr180_anaglyph_preview.c # Optional 8-bit RGBA frei0r fallback
│   ├── build.sh
│   └── shotcut-extension/extensions/filters/vr180_anaglyph_preview/
│       ├── meta.qml
│       └── ui.qml               # Qt 6 QML panel with top toggle & export warning
├── tests/
│   ├── test_anaglyph_core.c     # C unit & edge-case tests
│   └── verify_anaglyph.py       # Dubois Q14 vs float accuracy & overflow check
├── docs/
│   └── usage-and-shotcut-setup.md
├── CMakeLists.txt
├── Makefile
├── LICENSE
└── README.md
```

## Quick Build (Ubuntu WSL / Linux / macOS)

```bash
# OpenFX (auto-clones official AcademySoftwareFoundation/openfx headers if missing)
./ofx/build.sh

# Optional frei0r 8-bit fallback
./frei0r/build.sh

# Run math + C unit tests
make test
```

To cross-compile Windows 64-bit `.ofx` / `.dll` binaries from Ubuntu/WSL:
```bash
sudo apt install -y gcc-mingw-w64-x86-64
./ofx/build.sh
./frei0r/build.sh
```

### Direct Windows 11 Build (PowerShell + WinLibs / MinGW-w64)
Install GCC once if needed: `winget install --id BrechtSanders.WinLibs.POSIX.UCRT --exact` (then open a new PowerShell window).

```powershell
git clone --depth 1 https://github.com/AcademySoftwareFoundation/openfx.git
New-Item -ItemType Directory -Force "build\VR180AnaglyphPreview.ofx.bundle\Contents\Win64" | Out-Null
gcc -std=c11 -O3 -Wall -Wextra -shared -fvisibility=hidden `
    -I"openfx\include" ofx\vr180_anaglyph_ofx.c -lm -static-libgcc `
    -o "build\VR180AnaglyphPreview.ofx.bundle\Contents\Win64\VR180AnaglyphPreview.ofx"
```

See `docs/usage-and-shotcut-setup.md` for Shotcut installation, `--experimental` registration, Adjustment Clip eye-icon toggling, and custom QML UI tips.
