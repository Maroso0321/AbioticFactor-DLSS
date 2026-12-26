# Build the graphics plug-in

This snapshot builds the English, x64 **AbfRender.asi** plug-in for Abiotic Factor on Steam, build **27221829**. The code assumes the specific layout of that build of Unreal Engine 5.4.4. A changed executable needs a new compatibility review. Keep the build check in place.

## Prerequisites

Use Windows x64 and Visual Studio 2022 or its Build Tools with the **Desktop development with C++** workload, MSVC x64 tools, and a recent Windows SDK. The script locates the toolchain using vswhere. No game installation, GPU session, Python installation, or Steam credentials are needed to compile.

Obtain the following dependencies from their maintainers. Extract each so the paths in the table exist, without an extra versioned directory.

| Dependency | Version | Required layout |
| --- | --- | --- |
| [MinHook](https://github.com/TsudaKageyu/minhook/releases/tag/v1.3.4) | 1.3.4 | VENDOR/minhook/include/MinHook.h and VENDOR/minhook/src/ |
| [Dear ImGui](https://github.com/ocornut/imgui/releases/tag/v1.91.9b) | 1.91.9b | VENDOR/imgui/imgui.h and VENDOR/imgui/backends/imgui_impl_dx12.cpp |
| [NVIDIA Streamline SDK](https://github.com/NVIDIA-RTX/Streamline/releases/tag/v2.14.16) | 2.14.16 | VENDOR/streamline/include/sl_helpers.h and the rest of the SDK headers |

## Compile

The default VENDOR directory is a folder named **vendor** alongside **build.cmd**. Alternatively, set the **ABF_VENDOR** environment variable to an absolute dependency directory in the current shell. Run the following from the directory containing this guide in PowerShell.

~~~powershell
.\build.cmd
if ($LASTEXITCODE -ne 0) { throw "Build failed" }
Get-FileHash .\build\AbfRender.asi -Algorithm SHA256
~~~

The script recompiles the dependencies on every run, including the DirectX 12 ImGui backend. The optimized build uses NDEBUG and the dynamic MSVC runtime. A successful build exports **InitializeASI** and **AbfRenderReleaseBuild**. No running game files are touched.

## Runtime boundary

The ASI is a DLL loaded through an ASI loader. The dynamic Streamline backend expects compatible runtime libraries in the game's Win64/AbfRender/nv directory. Compiling this source does not obtain or install a loader, NVIDIA binaries, or an installer. Use the dependency licenses and notices for the exact versions you obtain. A local build may differ in checksum from a packaged release. Do not overwrite a managed installation with a hand-built file, as that can prevent verification and removal.

Ordinary use targets the adapter selected by the game. The optional -AbfLimit30 argument is reserved for a hardware-specific regression run and should be omitted during normal play. This source snapshot excludes automated input, screenshot capture, and personal label translations.

## Build the Windows utilities

Use the compiled plug-in above and the same vendor folder. Additional inputs are required only for this step.

- Keep the original [Streamline x64 ZIP](https://github.com/NVIDIA-RTX/Streamline/releases/tag/v2.14.16) as `VENDOR/streamline-sdk-v2.14.16.zip` beside the extracted `VENDOR/streamline` tree. Its SHA-256 is `32041e51db0cab709a271b72a352281b690c2abbd669a827809401a5dd23956b`.
- Put the [Ultimate ASI Loader x64 10.1.4](https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases/tag/v10.1.4) binary and upstream license at `VENDOR/asi/dinput8.dll` and `VENDOR/asi/license`. Use the exact release with SHA-256 `badc560e509eb3dc416b9c0aa9d17541ab297fb38d2fdfae52d9699d8c8aed1b` for the DLL.
- Include upstream license texts for MinHook and Dear ImGui at `minhook/LICENSE.txt` and `imgui/LICENSE.txt` inside the same vendor directory.
- Use x64 CPython 3.10 with Tk and the following build environment.

~~~powershell
py -3.10 -m venv .venv
$python = '.\.venv\Scripts\python.exe'
& $python -m pip install pyinstaller==6.22.3 pefile==2023.2.7
& $python -B -X utf8 pack\test_release.py -v
if ($LASTEXITCODE -ne 0) { throw "Tests failed" }
& $python -B -X utf8 pack\package.py
if ($LASTEXITCODE -ne 0) { throw "Packaging failed" }
~~~

The output pair is in `build/standalone`. Keep each installer with its matching removal tool. Packaging runs a synthetic install, verification and removal, checks the embedded payload and runs both programs in hidden self-test mode. The public setup embeds the plug-in, loader, configuration and three notices. It obtains eight runtime DLLs and four license documents from the verified official ZIP at installation time. The removal tool has no installation payload.

For a release, keep the notices with both programs, check the notices against the actual runtime versions, publish fresh SHA-256 hashes and retest the exact binaries. Do not include vendor files, the SDK ZIP, build logs or game content in the source tree.
