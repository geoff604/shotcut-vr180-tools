# Keeping Shotcut 10-Bit End to End

Importing 10-bit clips into Shotcut does **not** automatically make the timeline 10-bit. By default, Shotcut processes frames in **8-bit**, which strips tonal precision during grading and compositing even if you export a 10-bit file afterward.

To preserve **10-bit (or higher) precision end to end**, keep all three stages above 8-bit: **Processing Mode**, **filters & compositing**, and **Export**.

## 1. Switch Processing Mode Above 8-Bit

Open **`Settings > Processing Mode`** and switch from the default 8-bit CPU mode to Shotcut's **10-bit processing mode** (e.g., **Linear 10-bit** or **10-bit**—exact wording varies slightly by release; older builds separate **`Settings > GPU Effects`**).

- Restart Shotcut after changing this setting.
- Set it **before** grading a new project; switching to linear processing on an already-graded timeline can subtly alter **Opacity**, fades, and **LUT (3D)** blends.
- Your monitor preview may still display 8-bit depending on OS/GPU display settings, while the internal export pipeline retains full 10-bit+ depth.

## 2. Match Video Mode and Color Space

Check **`Settings > Video Mode`** for resolution, frame rate, and scan mode (Video Mode does **not** select bit depth). For 10-bit SDR workflows (e.g., grading 10-bit Log footage into **Rec.709**), keep color space at **BT.709**. Lower-bit-depth proxies are fine during editing; Shotcut bypasses them on export.

## 3. Avoid 8-Bit-Only Filters and Compositor Drops

Any 8-bit-only filter forces MLT to quantize that clip down to 8-bit and back up.

- **Standard `frei0r` filters are strictly 8-bit `RGBA8888`.** Placing a `frei0r` filter directly on `V1` drops the entire clip to 8-bit.
- Placing `frei0r` on a separate overlay track (`V2`) leaves `V1` grading in 10-bit, **but** if the `V1 + V2` compositor falls back to an 8-bit `frei0r` blend transition (such as `frei0r.cairoblend`), overlapped frames get quantized to 8-bit for the duration of the title.
- **Recommended solution:** Use the **OpenFX** plugin (`ofx/vr180_stereo_place_ofx.c`) with **`Settings > Allow External Plugins`** enabled. It negotiates **32-bit float (`kOfxBitDepthFloat`)** first and **16-bit short (`kOfxBitDepthShort`)** second. Build with `NO_BYTE=1` (`-DVR180_NO_BYTE_DEPTH`) if you want the plugin to refuse 8-bit timelines altogether.
- Check **`View > Application Log`** and stderr logs (`[VR180StereoPlacer] depth=...`) to confirm the exact pixel depth Shotcut negotiated.

## 4. Choose a True 10-Bit Export Codec & Pixel Format

Verify **`Export > Advanced > Other`** includes a 10-bit `pix_fmt`:

| Delivery Goal | Codec | Key Settings |
|---|---|---|
| 8K VR180 playback / YouTube / Quest 3 | **`libx265`** (CPU) | `pix_fmt=yuv420p10le`, `profile=main10` |
| Faster GPU export (`≤ 8192 px` wide) | **`hevc_nvenc`** (NVENC) | `pix_fmt=p010le`, `profile=main10` |
| Intermediate / FFmpeg finishing | **`prores_ks`** (`.mov`, 422 HQ) | `pix_fmt=yuv422p10le` |

*(Hardware encoder note: NVIDIA Turing GPUs such as the RTX 2060 Super cap HEVC NVENC width at `8192 px`—`8192×4096` works in hardware, while `8640×4320` requires software `libx265`.)*

## 5. Verify Real Bit Depth (Not Just Container Metadata)

First confirm the encoded stream reports 10-bit:

```bash
ffprobe -v error -select_streams v:0 \
  -show_entries stream=codec_name,profile,pix_fmt,color_space,color_transfer,color_primaries \
  -of default=nw=1 output.mp4
```

Because an 8-bit timeline saved into a 10-bit file still passes `ffprobe`, also run a quick gradient banding check:

1. Place a smooth 10-bit gradient clip (sky, gray wall, or test ramp) on `V1`.
2. Add your `V2` text overlay covering only the **second half** of the clip.
3. Export a short 10-bit file and extract two 16-bit PNG frames:
   ```bash
   ffmpeg -ss 00:00:01 -i test_10bit.mov -frames:v 1 -pix_fmt rgb48be frame_no_text.png
   ffmpeg -ss 00:00:03 -i test_10bit.mov -frames:v 1 -pix_fmt rgb48be frame_with_text.png
   ```
4. Compare the same background patch away from the text using `tools/check_bitdepth.py`:
   ```bash
   python3 tools/check_bitdepth.py frame_no_text.png frame_with_text.png --box 100 100 300 300
   ```
   *(This script decodes PNG chunks directly into `uint16` NumPy arrays—avoiding Pillow's silent `rgb48be -> uint8` truncation.)*
