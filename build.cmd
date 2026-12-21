@echo off
rem SPDX-License-Identifier: AGPL-3.0-or-later
rem GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
rem Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
rem Builds GPigMAN (d3d9.dll) and its MCP bridge (gpigmcp.exe) into out\, laid out like the G-Force game folder:
rem copy everything in out\ into the folder that holds GForce.exe. Needs Visual Studio 2022 (any edition) with
rem "Desktop development with C++". Build logs: tools\d3d9proxy\out\build.log, tools\gpigmcp\out\build.log.
setlocal
cd /d "%~dp0"
call tools\d3d9proxy\build.cmd
if errorlevel 1 exit /b 1
cd /d "%~dp0"
call tools\gpigmcp\build.cmd
if errorlevel 1 exit /b 1
cd /d "%~dp0"
if exist out rmdir /s /q out
mkdir out\gpigmcp
copy /y tools\d3d9proxy\out\d3d9.dll out\ >nul
copy /y tools\d3d9proxy\gforce_fix.ini out\ >nul
copy /y tools\gpigmcp\out\gpigmcp.exe out\gpigmcp\ >nul
copy /y tools\gpigmcp\gpigmcp.exe.config out\gpigmcp\ >nul
copy /y tools\gpigmcp\gpigmcp.ini out\gpigmcp\ >nul
mkdir out\GPigMAN-licenses
copy /y LICENSE out\GPigMAN-licenses\LICENSE.txt >nul
copy /y NOTICE out\GPigMAN-licenses\NOTICE.txt >nul
copy /y tools\d3d9proxy\imgui\LICENSE.txt out\GPigMAN-licenses\imgui-LICENSE.txt >nul
copy /y tools\d3d9proxy\openxr\LICENSE.txt out\GPigMAN-licenses\openxr-LICENSE.txt >nul
if not exist out\GPigMAN-licenses\openxr-LICENSE.txt (echo Copying the output failed. & exit /b 1)
echo.
echo Done. Copy everything in out\ into the G-Force folder, next to GForce.exe.
endlocal
