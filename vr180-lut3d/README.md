# VR180 LUT (3D) for Shotcut

An OpenFX filter for [Shotcut](https://www.shotcut.org/) that applies a `.cube` colour LUT and has an **Intensity** slider, in one step. It works on VR180 and on normal video.

## Why not Shotcut's own LUT (3D) filter?

Shotcut's CPU version of that filter has no intensity setting. The usual workaround is to put it between a mask and **Mask: Apply** and to lower the opacity. In Shotcut 26.11.15 that combination leaks memory if the mask covers the whole frame and the opacity is 100% or turned off: one full picture per frame is never released. At 8640×4320 that is 256 MB per frame, so a long export runs out of memory and crashes.

This filter needs no mask and keeps no pictures between frames.

## Use

1. Install the plugin and its settings panel: see the [installation guide](../INSTALL.md).
2. Add **VR180 LUT (3D)** to a clip, a track or the output.
3. Click **Open...** and choose a `.cube` file.
4. Set **Intensity**: 0% leaves the picture unchanged, 100% is the full LUT. It can be keyframed.

Without the settings panel, Shotcut shows a plain text box instead of the **Open...** button. Right-click the LUT file in Windows, choose **Copy as path**, and paste it there; the quotation marks may stay.

**To replace the mask workaround:** remove the mask, Opacity, LUT (3D) and Mask: Apply, add this filter, and set Intensity to the old opacity.

## Good to know

- If the LUT cannot be used, the picture stays ungraded and shows a message such as `LUT FILE NOT FOUND`, so you notice before exporting.
- The project stores the full path of the LUT. If you move the file, choose it again.
- Only 3D `.cube` files are supported, up to 256 points per side, including `DOMAIN_MIN`/`DOMAIN_MAX`. 1D LUTs and other formats are not.
- Interpolation is always tetrahedral. The result is within 1/255 of Shotcut's own filter in its Tetrahedral mode.
- A LUT expects a certain kind of footage, for example Rec.709 or a camera's log format. The filter does not convert anything.
- 8-bit, 16-bit and float pictures are supported, and transparency is kept.

## Build and test

```bash
./ofx/build.sh      # Linux, macOS, or Windows with Git Bash and MinGW-w64
make test
```

PowerShell commands are in the [main README](../README.md#build-from-source-windows--powershell-no-admin-required).

| File | Job |
|---|---|
| `lut3d_core.h` | Reads `.cube` files, caches up to 4 LUTs, interpolates |
| `ofx/vr180_lut3d_ofx.c` | Parameters, images and threads of the host |
| `shotcut-extension/` | Settings panel for Shotcut with the file picker |
| `tests/test_lut3d_core.c` | Unit tests |

MIT License.
