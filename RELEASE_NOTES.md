# AbfRender 0.1.0 for Abiotic Factor

An unofficial graphics plug-in for **Steam build 27221829 · Windows x64 · DirectX 12**. Adds DLSS Super Resolution, DLAA, supported Frame Generation modes and Reflex to **Settings → Graphics**.

## Download and install

1. Download **AbfRender-0.1.0-Windows-x64.zip** and compare its SHA-256 with **SHA256SUMS.txt**. The automatic source archives are for developers.
2. Extract the entire ZIP. Close the game. Read README.md and the notices. Both Windows tools are unsigned.
3. Run **AbfRender-Setup.exe**, confirm the Steam folder and select **Install**. After confirmation the installer downloads the official [NVIDIA Streamline 2.14.16 x64 archive](https://github.com/NVIDIA-RTX/Streamline/releases/tag/v2.14.16) (276 MB). For offline installation, put the original `streamline-sdk-v2.14.16.zip` beside the installer.
4. Choose **Verify**, launch in DirectX 12 and open **Settings → Graphics**. Press F8 then F3 for diagnostics.

**Removal** — Setup's Remove button keeps your preferences. With the game closed, double-clicking **AbfRender-Uninstall.exe** immediately removes this release and its recognized settings and logs without a confirmation prompt.

## Known limits

Tested on RTX 5080. Available options depend on your GPU and driver. A requested frame multiplier does not guarantee extra frames in inactive windows or menus. Active-window interpolation quality and joining a friend’s server still need validation. Follow your server's rules for client plug-ins. This release does not include language patches or change subscribed gameplay mods.

ZIP SHA-256 `86eec9a579a5dcf933ac686d2289aa98ab82e25a7857d32a8ba2e7daa8cf5127`
