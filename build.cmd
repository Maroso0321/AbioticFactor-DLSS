@echo off
setlocal EnableExtensions DisableDelayedExpansion
pushd "%~dp0" || exit /b 1
call :compile
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%

:compile
if not defined ABF_VENDOR set "ABF_VENDOR=%CD%\vendor"
set "V=%ABF_VENDOR%"
for %%F in ("minhook\include\MinHook.h" "imgui\backends\imgui_impl_dx12.cpp" "streamline\include\sl_helpers.h") do if not exist "%V%\%%~F" (
    echo Missing dependency %%~F. See BUILD.md for the directory layout.
    exit /b 2
)
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" exit /b 3
set "VSROOT="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%i"
if not defined VSROOT exit /b 3
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 4
if not exist build mkdir build || exit /b 5
set "CFLAGS=/nologo /MD /DNDEBUG /O2 /utf-8 /DNOMINMAX /DUNICODE=1 /D_UNICODE=1 /Isrc /Fobuild\"
cl %CFLAGS% /I"%V%\minhook\include" /c "%V%\minhook\src\buffer.c" "%V%\minhook\src\hook.c" "%V%\minhook\src\trampoline.c" "%V%\minhook\src\hde\hde64.c" || exit /b 6
cl %CFLAGS% /I"%V%\imgui" /std:c++17 /EHsc /c "%V%\imgui\imgui.cpp" "%V%\imgui\imgui_draw.cpp" "%V%\imgui\imgui_tables.cpp" "%V%\imgui\imgui_widgets.cpp" "%V%\imgui\backends\imgui_impl_dx12.cpp" || exit /b 7
cl %CFLAGS% /I"%V%\minhook\include" /I"%V%\imgui" /I"%V%\streamline\include" /std:c++17 /EHsc /W4 /MP2 /LD src\abf\entry.cpp src\nv\prepare.cpp src\nv\streamline.cpp src\ui\menu.cpp src\ui\overlay.cpp /link /out:build\AbfRender.asi /implib:build\AbfRender.lib /PDBALTPATH:AbfRender.pdb /incremental:no build\buffer.obj build\hook.obj build\trampoline.obj build\hde64.obj build\imgui.obj build\imgui_draw.obj build\imgui_tables.obj build\imgui_widgets.obj build\imgui_impl_dx12.obj comctl32.lib dxgi.lib d3d12.lib d3dcompiler.lib user32.lib shell32.lib || exit /b 8
echo Built build\AbfRender.asi
exit /b 0
