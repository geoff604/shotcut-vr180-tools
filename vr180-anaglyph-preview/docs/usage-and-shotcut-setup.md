# Shotcut Setup & Toggle Guide (Shotcut 26.6 / 26.9 / 26.11+)

## 1. Install the Plugin

### OpenFX (Recommended — 8-bit, 16-bit, and 32-bit float + CPU multi-threading)
Copy `build/VR180AnaglyphPreview.ofx.bundle` into your OS OpenFX directory:

* **Windows (system-wide, requires admin):** `C:\Program Files\Common Files\OFX\Plugins\VR180AnaglyphPreview.ofx.bundle`
* **Windows (per-user, no admin):** `%LOCALAPPDATA%\OFX\Plugins\VR180AnaglyphPreview.ofx.bundle` with user env var `OFX_PLUGIN_PATH` set to `%LOCALAPPDATA%\OFX\Plugins`
* **Linux:** `/usr/local/OFX/Plugins/VR180AnaglyphPreview.ofx.bundle` (or `/usr/OFX/Plugins/`, or set `OFX_PLUGIN_PATH`)
* **macOS:** `~/Library/OFX/Plugins/VR180AnaglyphPreview.ofx.bundle` (or `/Library/OFX/Plugins/`)

### frei0r Fallback (8-bit RGBA + Optional Native QML Panel)
Copy `build/frei0r/vr180_anaglyph_preview.dll` (Windows: `C:\Program Files\Shotcut\lib\frei0r-1\`) or `vr180_anaglyph_preview.so` (Linux/macOS: Shotcut's `lib/frei0r-1/`) into your Shotcut/MLT frei0r plugin directory, and copy `frei0r/shotcut-extension/extensions/filters/vr180_anaglyph_preview/` into Shotcut's **Settings > App Data Directory** under `extensions/filters/`.

## 2. Enable External OpenFX Plugins in Shotcut

1. If you set `OFX_PLUGIN_PATH`, restart Shotcut so it picks up the new variable. Open **Settings > Allow External Plugins** (added in Shotcut 26.9; defaults to off) and restart Shotcut.
   - If Shotcut crashes within 30 seconds of launch due to any external plugin, it automatically restarts in safe mode with external plugins disabled.
2. Launch Shotcut with `--experimental` so Shotcut loads add-on OpenFX filters and unlocks the add-on filter manager:
   - **Windows:** `"C:\Program Files\Shotcut\shotcut.exe" --experimental` *(adjust path if installed elsewhere; add `--experimental` to your shortcut target for convenience)*
   - **macOS:** `open -a shotcut --args --experimental`
   - **Linux:** `shotcut --experimental`
3. Select a clip or track (or **Output**), open the **Filters** panel, click **+** (Add a Filter), then click the **build/wrench icon** (**Manage Add-on Filters**) to the left of **Favorite**. Search for **VR180 Anaglyph Preview**, check its box, and click **OK**.
   - Note: In Shotcut 26.11, your selection is saved in `shotcut.ini` (`addOnServices`), but you still need `--experimental` on each launch for add-on OpenFX filters to load.
4. *(Optional permanent custom UI)* Open the filter once, open **View > Application Log**, scroll to the bottom for the generated `.qml` temporary file paths, copy `meta.qml` and `ui.qml` before closing Shotcut, and place them in your App Data Directory under `extensions/filters/vr180_anaglyph_preview_ofx/`. Move the **Enable Anaglyph** toggle to the top if desired.

## 3. Three Easy Ways to Switch 3D Preview On/Off

1. **Adjustment Clip Eye Icon (Best — Shotcut 26.9+):**
   - Select **Timeline > Generate > Adjustment Clip**, put it on the topmost video track stretched over your edit, and add **VR180 Anaglyph Preview** to it.
   - Click the track's **Eye (hide/show)** icon to toggle 3D glasses preview on/off without touching **Filters**.
2. **Output Track Checkbox:**
   - Add **VR180 Anaglyph Preview** to the timeline **Output** track. Click its checkbox in **Filters** to toggle preview across the entire timeline.
3. **In-Plugin `Enable Anaglyph` Checkbox:**
   - Triggers OpenFX `kOfxImageEffectActionIsIdentity` for true zero-copy passthrough (and row-wise `memcpy` fallback if a host still calls `Render`).

> **Export reminder:** Always uncheck **Enable Anaglyph** or hide the Adjustment Clip track before exporting your final YouTube VR180 video, otherwise the red/cyan or red/blue preview colors will be baked into the render.

## 4. Which Glasses Mode to Pick

* **Dubois Red/Cyan (Best 3D):** Least-squares matrices for standard paper/plastic red/cyan glasses on LCD/OLED monitors. Lowest ghosting. Toggle **Linear-Light Dubois** if bright highlights show subtle crosstalk.
* **Color Red/Cyan (Fastest):** Direct `L.r / R.g / R.b` with branchless 1:1 fast path.
* **Half-Color Red/Cyan:** Preserves right-eye color while reducing red-eye retinal rivalry.
* **Mono Red/Cyan (Grayscale):** Zero color rivalry, maximum depth clarity.
* **Pure Red/Blue (Classic Mono / Color):** Sets Green to `0` for older pure red/blue lenses that block green light.
