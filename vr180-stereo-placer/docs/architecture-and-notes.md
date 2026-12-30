# Architecture, Math & Performance Notes

## 1. Ray-Plane Projection Model

Both plugins (`ofx/vr180_stereo_place_ofx.c` and `frei0r/vr180_stereo_place.c`) cast rays backward from each output pixel of the Left and Right equirectangular eye halves onto a flat virtual billboard placed at distance `d` meters along orientation `(yaw, pitch, roll)`:

- **Eyes:** `E_L = (-IPD/2, 0, 0)`, `E_R = (+IPD/2, 0, 0)` (or both at `0` when **Lock at Infinity** is enabled).
- **Orthonormal basis (OFX Y-up convention, `+X` right, `+Y` up, `+Z` forward):**
  - `fwd = (cos(p)·sin(y), sin(p), cos(p)·cos(y))`
  - `r2  = (cos(y), 0, -sin(y))`
  - `u2  = (-sin(p)·sin(y), cos(p), -sin(p)·cos(y))`
  - Clockwise viewer-relative roll rotates `(r2, u2)` around `fwd`:
    - `rt = r2·cos(r) - u2·sin(r)`
    - `up = r2·sin(r) + u2·cos(r)`
- **Billboard center & physical size:**
  - `P0 = d · fwd`
  - `W_p = 2 · d · tan(HFOV / 2)`
  - `H_p = W_p · (srcH / srcW)` (preserves square pixels on the overlay source)
- **Ray-plane intersection for eye `E` and unit ray `ray = (cos(lat)·sin(lon), sin(lat), cos(lat)·cos(lon))`:**
  - `denom = ray · fwd` (skip if `denom ≤ 1e-6`)
  - `t = (d - E_x · fwd_x) / denom` (skip if `t ≤ 0`)
  - `Q = (E - P0) + t · ray`
  - Normalized overlay coordinates: `s = (Q · rt) / W_p + 0.5`, `r = (Q · up) / H_p + 0.5`

Because convergence uses true 3D ray-plane intersection per eye rather than a flat horizontal pixel shift, stereo alignment stays accurate high above or below the horizon and under arbitrary yaw/roll.

## 2. Bounding-Box Culling

Instead of intersecting every pixel of an 8K frame (`8192×4096` = 33.5M pixels), each eye projects a `5×5` grid of points on the billboard into equirectangular `(lon, lat)` space and expands the bounding box by `4% of halfW + 24 px`. If any grid point falls behind the eye (`vz ≤ 1e-4`) or near the poles (`|vy/len| > 0.85`), it safely falls back to scanning the full eye half. Typical titles evaluate only ~5–10% of the frame.

## 3. Alpha Handling & Bit Depths (OpenFX)

- **Premultiplied input:** bilinear interpolation directly on `(R, G, B, A)`; in `float` mode, RGB is intentionally unclamped to preserve HDR super-whites (`>1.0`) and wide-gamut values (`<0.0`).
- **Unpremultiplied input:** alpha-weighted RGB bilinear interpolation prevents dark halos around anti-aliased text edges.
- **Pixel formats supported:** `kOfxBitDepthFloat` (32-bit float, 16 B/px), `kOfxBitDepthShort` (16-bit uint16, 8 B/px), and optionally `kOfxBitDepthByte` (8-bit uint8, 4 B/px; excluded with `-DVR180_NO_BYTE_DEPTH`).

## 4. Thread-Safe Trig Table Cache & Logging

In `ofx/vr180_stereo_place_ofx.c`:

- **Multi-resolution cache (`VR180_TRIG_CACHE_SLOTS = 8`):** Immutable, reference-counted `(cos_lat, sin_lat, cos_lon, sin_lon)` lookup tables are keyed by `(srcW, srcH, halfW)`. Computing `cosf`/`sinf` runs **outside** the lock (`SRWLOCK` on Windows / `pthread_mutex_t` on POSIX), and workers hold zero locks during pixel loops. Simultaneous preview-scaling and export resolutions both remain cached. Tables are freed automatically on `kOfxActionUnload` (or immediately on release if all 8 slots are actively pinned).
- **Once-per-mode-change logger:** Tracks the last 8 distinct `(mode, srcW, srcH, winW, winH, isPremult)` signatures and writes one concise line to `stderr`:
  ```text
  [VR180StereoPlacer] depth=OfxBitDepthFloat src=8192x4096 win=8192x4096 (full) alpha=unpremult trig_cache=miss
  ```
  Override verbosity with the environment variable `VR180_OFX_LOG`:
  - unset / default: log once per distinct mode/window change
  - `VR180_OFX_LOG=0`: mute logging completely
  - `VR180_OFX_LOG=all`: log every render invocation

## 5. `frei0r` vs. OpenFX Performance in 8-Bit Mode

- When the host passes `kOfxBitDepthByte`, pixel memory (`~128 MiB` at `8192×4096`, `~142 MiB` at `8640×4320`) and math match `frei0r`, while `kOfxImageEffectRenderFullySafe` lets Shotcut/MLT multi-thread slices/frames across cores.
- Watch the stderr log line in 8-bit mode: if Shotcut passes `OfxBitDepthFloat` instead of `OfxBitDepthByte`, frames expand 4× (`~512 MiB` at `8192×4096`) and pay an extra 8-bit ↔ float conversion pass. In that case, either keep `frei0r` for 8-bit-only projects or check your Shotcut processing mode settings.
