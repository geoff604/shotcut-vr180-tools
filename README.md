# Shotcut VR180 Tools

OpenFX (and optional 8-bit `frei0r`) plugins for editing **Side-by-Side VR180** video in **Shotcut 26.6+** (MIT License).

## Included Plugins

### [vr180-anaglyph-preview](vr180-anaglyph-preview/README.md)
*OpenFX ID:* `com.geoff604.vr180anaglyph`

Real-time red/cyan and pure red/blue anaglyph 3D preview renderer (8-bit, 16-bit, and 32-bit float, multi-threaded CPU) with Dubois least-squares matrices, optional linear-light LUT mode, zero-copy bypass via `IsIdentity`, and Full-SBS / Half-SBS / Top-Bottom framing options.

### [vr180-stereo-placer](vr180-stereo-placer/README.md)
*OpenFX ID:* `com.geoff604.vr180_stereo_placer`

Single-pass 32-bit float / 16-bit / 8-bit plugin that places flat transparent overlays (text, titles, logos) onto both SBS equirectangular eyes from a single overlay track with yaw, pitch, roll, horizontal FOV, IPD, viewing distance (`0.1` to `20.0 m`), and optical infinity lock. Also includes CLI offset/bit-depth helper scripts and workflow docs.

## Quick Start (Shotcut 26.6+)

1. Build each plugin's OpenFX bundle (see the individual plugin READMEs for Linux/macOS/Windows instructions):
   - `vr180-anaglyph-preview/build/VR180AnaglyphPreview.ofx.bundle`
   - `vr180-stereo-placer/build/VR180StereoPlacer.ofx.bundle`
2. Copy the `.ofx.bundle` folders to your OpenFX plugins directory:
   - **Windows (system-wide):** `C:\Program Files\Common Files\OFX\Plugins\`
   - **Windows (per-user, no admin):** `%LOCALAPPDATA%\OFX\Plugins\` with user env var `OFX_PLUGIN_PATH` set to that folder
   - **Linux:** `/usr/local/OFX/Plugins/` (or `OFX_PLUGIN_PATH`)
   - **macOS:** `~/Library/OFX/Plugins/` (or `/Library/OFX/Plugins/`)
3. In Shotcut, enable **Settings > Allow External Plugins** and restart.
4. Launch once with `--experimental`, open the **Filters** panel -> **+** -> gear icon (**Manage Add-on Filters**), enable both plugins, and click **OK**.

## License

MIT License — see [`vr180-anaglyph-preview/LICENSE`](vr180-anaglyph-preview/LICENSE) and [`vr180-stereo-placer/LICENSE`](vr180-stereo-placer/LICENSE).
