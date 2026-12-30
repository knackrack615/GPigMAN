@echo off
rem SPDX-License-Identifier: AGPL-3.0-or-later
rem GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
rem Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
rem Builds the GPigMAN d3d9 proxy (d3d9.dll) for G-Force. Needs Visual Studio 2022 (any edition) with the
rem "Desktop development with C++" workload. Output: out\d3d9.dll + out\gforce_fix.ini, log in out\build.log.
setlocal
cd /d "%~dp0"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (echo Visual Studio 2022 not found: install it with "Desktop development with C++". & exit /b 1)
set "VSDIR="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (echo No Visual Studio with the C++ build tools found. & exit /b 1)
call "%VSDIR%\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 (echo vcvars32.bat failed. & exit /b 1)
if not exist out mkdir out
set "SRCS=gpig_imgui_core.cpp gpig_imgui_draw.cpp gpig_imgui_tables.cpp gpig_imgui_widgets.cpp gpig_imgui_impl_dx9.cpp gpig_imgui_impl_win32.cpp d3d9proxy.cpp gpig_core.cpp gpig_input.cpp gpig_overlay.cpp gpig_enemy.cpp gpig_enemy_ui.cpp gpig_settings.cpp gpig_highlight.cpp gpig_hotkey.cpp gpig_objact.cpp gpig_player.cpp gpig_rdv.cpp gpig_missile.cpp gpig_sndgraft.cpp proxy_phys.cpp gpig_levellogic.cpp gpig_target_ui.cpp proxy_levelselect.cpp gpig_rpc.cpp gpig_spawn.cpp gpig_vision.cpp gpig_doorway.cpp proxy_mapnames.cpp gpig_vr_core.cpp gpig_vr_d3d9.cpp gpig_vr_render.cpp gpig_vr_loop.cpp gpig_vr_mooch.cpp gpig_vr_fp.cpp gpig_vr_body.cpp gpig_vr_hud.cpp gpig_vr_xr.cpp"
set "OBJS=out\gpig_imgui_core.obj out\gpig_imgui_draw.obj out\gpig_imgui_tables.obj out\gpig_imgui_widgets.obj out\gpig_imgui_impl_dx9.obj out\gpig_imgui_impl_win32.obj out\d3d9proxy.obj out\gpig_core.obj out\gpig_input.obj out\gpig_overlay.obj out\gpig_enemy.obj out\gpig_enemy_ui.obj out\gpig_settings.obj out\gpig_highlight.obj out\gpig_hotkey.obj out\gpig_objact.obj out\gpig_player.obj out\gpig_rdv.obj out\gpig_missile.obj out\gpig_sndgraft.obj out\proxy_phys.obj out\gpig_levellogic.obj out\gpig_target_ui.obj out\proxy_levelselect.obj out\gpig_rpc.obj out\gpig_spawn.obj out\gpig_vision.obj out\gpig_doorway.obj out\proxy_mapnames.obj out\gpig_vr_core.obj out\gpig_vr_d3d9.obj out\gpig_vr_render.obj out\gpig_vr_loop.obj out\gpig_vr_mooch.obj out\gpig_vr_fp.obj out\gpig_vr_body.obj out\gpig_vr_hud.obj out\gpig_vr_xr.obj"
echo Compiling...
cl /nologo /O2 /W3 /MT /EHsc /c /I. /Iimgui /Foout\ %SRCS% > out\build.log 2>&1
if errorlevel 1 (echo COMPILE FAILED, see out\build.log & exit /b 1)
echo Linking...
link /nologo /DLL /OUT:out\d3d9.dll %OBJS% user32.lib gdi32.lib >> out\build.log 2>&1
if errorlevel 1 (echo LINK FAILED, see out\build.log & exit /b 1)
copy /y gforce_fix.ini out\gforce_fix.ini >nul
echo Done: out\d3d9.dll and out\gforce_fix.ini
endlocal
