# Manual Dual-Track VR180 Text Workflow in Shotcut (No Plugin)

If you want to place floating 3D text in a side-by-side (SBS) equirectangular VR180 video using only Shotcut's built-in filters, duplicate the text across two mirrored video tracks—one for the **Left eye** and one for the **Right eye**. Shifting the Left-eye text slightly **right** (`+Δx` px) and the Right-eye text slightly **left** (`-Δx` px) creates binocular convergence closer than optical infinity.

## Filter Stack Order

Apply filters strictly in this order on each eye's transparent text clip:

```text
Text: Simple  ->  360: Rectilinear to Equirectangular  ->  Size, Position & Rotate  ->  Crop: Rectangle (optional seam guard)
```

## Step-by-Step Setup

1. **Create Left and Right eye tracks**
   Place your stitched 2:1 equirectangular SBS VR180 footage on **V1**. Add two video tracks above it (`Ctrl+I` or right-click track header → **Track Operations > Add Video Track**) and rename **V2** to `Left eye` and **V3** to `Right eye`.

2. **Create a transparent text clip on Left eye**
   Select `Left eye`, open **Open Other > Text**, choose the `transparent` preset, enter your text, leave **Simple** selected, and click **Add to Timeline**. On **`Text: Simple`**, set:
   - **Position:** `0`, `0`
   - **Size:** full timeline resolution `W × H` (e.g., `8192 × 4096` or `8640 × 4320`)
   - **Horizontal fit:** `Center` | **Vertical fit:** `Middle`

   *(Use **`Text: Rich`** instead if you need multiple fonts, weights, or colors in one block.)*

3. **Warp flat text into equirectangular projection**
   Add **`360: Rectilinear to Equirectangular`** directly below `Text: Simple`. Use **Horizontal** and **Vertical** (degrees) to size the text inside the viewer's field of view (45°–90° horizontal is usually legible without crowding the frame).

4. **Center on the Left eye and guard the SBS seam**
   Add **`Size, Position & Rotate`** below the 360 filter:
   - **Size:** full project `W × H`
   - **Position:** `-W/4`, `0` (e.g., `-2048, 0` for `8192×4096`, or `-2160, 0` for `8640×4320`)
   - **Zoom:** `100%` | **Size mode:** `Fill`
   - **Horizontal fit:** `Center` | **Vertical fit:** `Middle` | **Rotation:** `0.0°`

   If wide text approaches the middle SBS seam, add **`Crop: Rectangle`** underneath with **Position:** `0, 0`, **Size:** `W/2 × H`, and **Padding color** alpha set to `0` (transparent).

5. **Duplicate onto Right eye and mirror**
   Copy the finished `Left eye` clip onto `Right eye`, aligned to the exact same start and end frames. Update:
   - **`Size, Position & Rotate` Position:** `+W/4`, `0` (e.g., `2048, 0` for `8192×4096`)
   - **`Crop: Rectangle`** *(if used)*: **Position X** = `W/2` (e.g., `4096, 0` for `8192×4096`)

   At `Δx = 0`, both eyes match and the text sits at **optical infinity**.

6. **Apply horizontal depth shift (`Δx`)**
   Always apply `Δx` inside **`Size, Position & Rotate`**, never before the 360 filter:
   - **Left eye `Position X`:** `(-W/4) + Δx`
   - **Right eye `Position X`:** `(+W/4) - Δx`

   Keep `Δx >= 0`. Negative shifts force eyes to diverge past infinity and cause immediate eye strain.

## Pixel Offset Reference Table (IPD = 63 mm)

In a 2:1 SBS VR180 frame covering 180° horizontally per eye, each eye spans `W/2` pixels (`W/360` px/deg). For distance `d` (meters) straight ahead on the horizon:

```text
Δx = (W / (2π)) * arctan(IPD / (2d))
```

*(Total disparity between eyes relative to half-frame centers is `2Δx`.)*

| Target Distance (`d`) | Eye Angle (`α`) | `8192×4096` `Δx` (L / R Pos X) | `8640×4320` `Δx` (L / R Pos X) | `7680×3840` `Δx` | `4096×2048` `Δx` |
|---|---|---|---|---|---|
| **Infinity (∞)** | `0.00°` | `0 px` (`-2048` / `+2048`) | `0 px` (`-2160` / `+2160`) | `0 px` | `0 px` |
| **5.0 m** *(far)* | `0.36°` | `8 px` (`-2040` / `+2040`) | `9 px` (`-2151` / `+2151`) | `8 px` | `4 px` |
| **3.0 m** *(sweet spot)* | `0.60°` | `14 px` (`-2034` / `+2034`) | `14 px` (`-2146` / `+2146`) | `13 px` | `7 px` |
| **2.0 m** *(near title)* | `0.90°` | `21 px` (`-2027` / `+2027`) | `22 px` (`-2138` / `+2138`) | `19 px` | `10 px` |
| **1.5 m** *(close)* | `1.20°` | `27 px` (`-2021` / `+2021`) | `29 px` (`-2131` / `+2131`) | `26 px` | `14 px` |
| **1.0 m** *(HUD/close)* | `1.80°` | `41 px` (`-2007` / `+2007`) | `43 px` (`-2117` / `+2117`) | `38 px` | `21 px` |

You can generate values for any custom resolution, distance, or IPD using:

```bash
python3 tools/stereo_offset_calc.py --width 8640 --distance 2.5 --ipd 64
```

## Matching Real Scene Depth & Advanced Tips

- **Match an object or performer's depth:** Open **View > Scopes > Video Zoom**, hover over the same landmark in both halves of the SBS preview to read full-frame pixel X coordinates `Z_XL` and `Z_XR`, then compute:
  ```text
  Δx = ((W/2) - (Z_XR - Z_XL)) / 2
  ```
  Or run `python3 tools/stereo_offset_calc.py --width 8192 --match Z_XL Z_XR`.
- **High or low pitch placement:** Insert **`360: Transform`** between `360: Rectilinear to Equirectangular` and `Size, Position & Rotate`. Apply matching **Pitch** to both eyes first, then equal-and-opposite **Yaw** (`±α°`). *(Our custom C plugin handles arbitrary Yaw/Pitch/Roll natively with true 3D ray-plane intersection.)*
- **Animating depth:** Keyframe **Position X** on both eye tracks together using **Smooth** easing to move titles smoothly toward or away from the viewer.
- **Avoid conflicting depth cues:** Never overlap far-depth text over a closer physical subject in the scene. Aim for **2.0–4.0 m** as your comfortable reading zone and always verify a short test export inside a headset.
