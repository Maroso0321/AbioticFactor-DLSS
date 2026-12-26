# AbfRender for Abiotic Factor

**Windows x64 · Steam build 27221829 · DirectX 12 · Version 0.1.0**

AbfRender adds NVIDIA DLSS Super Resolution, DLAA, Frame Generation and NVIDIA Reflex to the game's **Settings → Graphics** page. Features depend on the GPU, driver and active display mode. This is an unofficial client-side plug-in with an English interface.

![Graphics menu showing DLSS Quality and automatic scaling](media/settings.png)

[Download the Windows ZIP](https://github.com/Maroso0321/AbioticFactor-DLSS/releases/download/v0.1.0/AbfRender-0.1.0-Windows-x64.zip) · [Setup only](https://github.com/Maroso0321/AbioticFactor-DLSS/releases/download/v0.1.0/AbfRender-Setup.exe) · [Checksums](https://github.com/Maroso0321/AbioticFactor-DLSS/releases/download/v0.1.0/SHA256SUMS.txt)

The ZIP includes Setup, the matching removal tool, instructions and third-party notices. GitHub's automatic source archives contain the [build instructions](BUILD.md) and code. The Windows utilities are distributed separately.

## Install

1. Check the game build before installing. Close Abiotic Factor and let Steam finish any updates. Use a compatible NVIDIA RTX GPU and a current driver.
2. Extract the entire **AbfRender-0.1.0-Windows-x64.zip** to a separate folder. Keep the notices and removal tool. Both utilities are unsigned. Check the download against the SHA-256 published with the release.
3. Review the [NVIDIA Streamline 2.14.16 distribution](https://github.com/NVIDIA-RTX/Streamline/releases/tag/v2.14.16) and the SDK terms it contains before using the runtime. Setup uses the official x64 archive. To install offline, put **streamline-sdk-v2.14.16.zip** next to Setup without unpacking it.
4. Run **AbfRender-Setup.exe**. Check the detected game folder or browse to `steamapps\common\AbioticFactor`. Select **Install** and confirm. If the archive is absent, Setup downloads it from NVIDIA's GitHub release (276 MB) after confirmation. It verifies the archive and each selected file. Leave the game closed until **Installed** appears.
5. Choose **Verify**, then launch the game in DirectX 12 through Steam. Start with **DLSS Quality**, **Reflex On** and **Frame Generation Off**.

Setup adds 18 files, including a WinMM proxy loader, an ASI plug-in, runtime libraries and notices. It records ownership under `%LOCALAPPDATA%\AbfRender\Install`. Keep this record for removal. If Setup reports a loader conflict, stop and check the other mod's instructions. Do not replace another mod's files.

## Choose settings

| Goal | In-game choice |
| --- | --- |
| Prefer native resolution | Choose DLAA. |
| Improve frame rate | Start with DLSS Quality. Try Balanced or Performance for a lower internal resolution. |
| Use the original scale slider | Set NVIDIA DLSS to Off. Turn Frame Generation off too to restore the game's AA controls. |
| Try frame generation | Enable 2x FG or a supported MFG mode. Reflex turns on automatically. Turning Reflex off disables frame generation. |
| Check actual operation | Press F8, then F3. Extra frames presented can stay at zero in menus or when the window is inactive. F8 then F1 opens the fallback controls. Select Apply after editing. |

Game-menu changes take effect immediately. When automatic scaling is active, the displayed percentage is the internal render width relative to the output width. The frame generation multiplier is a requested mode, not a measured frame rate.

## Disable or remove

- **Temporary** — Add `-NoAbfRender` to the Steam launch options to skip plug-in initialization. Remove that flag to re-enable it. The loader remains installed.
- **Keep preferences** — Close the game, run Setup and select **Remove**. Verification and removal work offline.
- **Full removal** — Close the game and double-click **AbfRender-Uninstall.exe** from this release. **Removal starts immediately without a confirmation prompt.** It removes owned files, the installation record and recognized, unshared AbfRender preferences and logs. It preserves unrelated files. Modified, shared or ambiguous files can stop removal or be left in place.

## Before joining friends

This plug-in is installed locally outside mod.io. Keep gameplay mod versions and enabled lists aligned with the host. Follow the server's rules for native plug-ins. An actual friend-server join has not been verified. Game saves, subscribed mods and language packs are outside the installer’s file list.

## Known limits

- Only Steam build 27221829 is targeted. If the executable check fails after an update, wait for a compatible build. Avoid bypassing the build check.
- Version 0.1.0 was tested on an RTX 5080. The background test confirmed DLSS evaluation and restoration of game settings on exit. Active-window generated-frame quality, other GPUs and long multiplayer sessions still need testing.
- For flickering or HUD artifacts, switch Frame Generation off first. For missing controls, check DirectX 12, the game build and F8 diagnostics. Report the GPU, driver, settings and a short reproduction. Remove personal information from any screenshots or logs.

## Credits

AbfRender uses NVIDIA® DLSS and NVIDIA® Reflex through NVIDIA Streamline. The NVIDIA runtime is obtained separately from the official release. NVIDIA and the respective product names are trademarks of NVIDIA Corporation. This community project is independent of the game and hardware vendors. See [third-party notices](notices/README.md).
