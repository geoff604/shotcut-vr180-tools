# Installing the VR180 plugins in Shotcut (Windows)

You need 64-bit Windows and Shotcut 26.9 or newer. Tested with Shotcut 26.11.15 on Windows 11.
Shotcut is free: https://www.shotcut.org/ (source code: https://github.com/mltframework/shotcut).

On Linux and macOS there is no download yet: build the plugins from source, see
https://github.com/geoff604/shotcut-vr180-tools#build--install-linux--macos--wsl-cross-compile

## 1. Download

Get a zip file from https://github.com/geoff604/shotcut-vr180-tools/releases/latest

- `VR180-Tools-All-Windows-x64.zip` has all plugins.
- The other zip files have one plugin each.

"Source code" is not what you need for installing.

## 2. Copy the plugins

Close Shotcut first. Right-click the zip file, choose **Extract All...**, and open the extracted folder.
It has one or more folders whose names end in `.ofx.bundle`. Copy each of them as a whole, in one of these two ways.

**A. For all users (simplest, asks for administrator permission)**

Copy the `.ofx.bundle` folders to this folder. Create `OFX` and `Plugins` if they do not exist:

    C:\Program Files\Common Files\OFX\Plugins

**B. Only for you (no administrator permission)**

Open PowerShell in the extracted folder (Shift + right-click an empty spot, then **Open PowerShell window here** or
**Open in Terminal**), and paste this:

```powershell
$dst = "$env:LOCALAPPDATA\OFX\Plugins"
New-Item -ItemType Directory -Force $dst | Out-Null
Copy-Item -Recurse -Force .\*.ofx.bundle $dst
$old = [Environment]::GetEnvironmentVariable('OFX_PLUGIN_PATH', 'User')
if (($old -split ';') -notcontains $dst) {
    [Environment]::SetEnvironmentVariable('OFX_PLUGIN_PATH', ((@($old, $dst) | Where-Object { $_ }) -join ';'), 'User')
}
```

It copies the plugins and tells Shotcut where they are (`OFX_PLUGIN_PATH`). Folders that are already in
`OFX_PLUGIN_PATH` are kept.

Use only one of the two ways, so that you do not end up with two versions of a plugin.

**Settings panel for VR180 LUT (3D)**

This gives the filter its **Open...** button for choosing a LUT. In Shotcut, choose **Settings > App Data Directory > Show**, close
Shotcut, and copy the `extensions` folder from the extracted folder into the folder that opened.

## 3. Turn the plugins on in Shotcut

1. Start Shotcut, turn on **Settings > Allow External Plugins**, and close Shotcut.
2. Start Shotcut with the option `--experimental`. Shotcut 26.11 needs it every time to load add-on filters.
   The easiest way: right-click your Shotcut shortcut, choose **Properties**, and add ` --experimental` at the end of
   **Target**, after the closing quotation mark:

       "C:\Program Files\Shotcut\shotcut.exe" --experimental

3. Select a clip, open **Filters**, click **+**, then the wrench icon (**Manage Add-on Filters**) next to **Favorite**.
4. Search for `VR180`, tick the plugins, and click **OK**. You can now add them like any other filter.
   Do not tick **VR180 LUT (3D)** if you copied its settings panel: it is already in the filter list, and would appear twice.

**VR180 Face Blur:** after adding the filter to a clip, save the project and open it again before you change its settings.
Because of a bug in Shotcut (https://github.com/mltframework/shotcut/issues/1998) the settings do nothing until then.

How to use each plugin: https://github.com/geoff604/shotcut-vr180-tools#included-plugins

## Update or remove

- **Update:** close Shotcut and copy the new `.ofx.bundle` folders over the old ones.
- **Remove:** close Shotcut and delete the `.ofx.bundle` folders.

## If something does not work

| Problem | Try |
|---|---|
| The plugins are not in the list | Check that Shotcut was started with `--experimental` and that **Allow External Plugins** is on. Check that the folder looks like `...\OFX\Plugins\VR180FaceBlur.ofx.bundle\Contents\Win64\VR180FaceBlur.ofx`, without another folder in between. After way B, close Shotcut completely and start it again; if that does not help, sign out of Windows and back in. |
| "The file is in use" while copying | Shotcut is still running. Close it. |
| Windows or an antivirus program blocks a plugin | The plugins are not digitally signed. Check the download as described below. You can also build them yourself from the source code. |
| Shotcut or an export uses more and more memory, then crashes or hangs, and **View > Application Log** says "out of memory" | Look for **Mask: Apply** in your filters, also on the track headers. In Shotcut 26.11.15 it leaks one full picture per frame when its mask covers the whole frame and nothing is transparent: 256 MB per frame at 8640×4320. If you use it to lower the intensity of a LUT, replace the mask, Opacity, LUT (3D) and Mask: Apply with **VR180 LUT (3D)**. Otherwise, 8K projects need a lot of memory anyway: do not play the timeline while exporting, and turn off **Parallel processing** in the export settings. |
| Anything else | Open an issue: https://github.com/geoff604/shotcut-vr180-tools/issues. Include your Shotcut version and what you see in **View > Application Log**. Remove private file names first. |

## Check the download (optional)

`SHA256SUMS.txt` on the release page lists the checksum of each zip file. In PowerShell, this shows the checksum of yours:

```powershell
Get-FileHash .\VR180-Tools-All-Windows-x64.zip
```
