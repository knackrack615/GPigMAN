@echo off
rem SPDX-License-Identifier: AGPL-3.0-or-later
rem GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
rem Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
rem Builds the GPigMAN MCP bridge (gpigmcp.exe): C# 5, .NET Framework 4.8, framework assemblies only, no NuGet.
rem Uses the Roslyn compiler of Visual Studio 2022 if present, else the csc.exe that ships with Windows.
rem Output: out\gpigmcp.exe + out\gpigmcp.exe.config + out\gpigmcp.ini, log in out\build.log.
setlocal
cd /d "%~dp0"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "CSC="
if exist "%VSWHERE%" for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -find MSBuild\**\Bin\Roslyn\csc.exe`) do set "CSC=%%i"
set "EXTRA=-deterministic"
if not defined CSC set "EXTRA="
if not defined CSC set "CSC=%WINDIR%\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
set "REF=%ProgramFiles(x86)%\Reference Assemblies\Microsoft\Framework\.NETFramework\v4.8"
if not exist "%REF%\mscorlib.dll" set "REF=%WINDIR%\Microsoft.NET\Framework64\v4.0.30319"
if not exist out mkdir out
if exist out\gpigmcp.exe del /q out\gpigmcp.exe
echo CSC=%CSC%> out\build.log
echo REF=%REF%>> out\build.log
"%CSC%" -nologo -noconfig -nostdlib+ -langversion:5 -target:exe -platform:anycpu -optimize+ %EXTRA% -warnaserror+ -nowarn:1701,1702 -utf8output -out:out\gpigmcp.exe -r:"%REF%\mscorlib.dll" -r:"%REF%\System.dll" -r:"%REF%\System.Core.dll" -r:"%REF%\System.Drawing.dll" src\*.cs >> out\build.log 2>&1
if errorlevel 1 (echo BUILD FAILED, see out\build.log & exit /b 1)
copy /y gpigmcp.exe.config out\ >nul
copy /y gpigmcp.ini out\ >nul
echo Done: out\gpigmcp.exe, out\gpigmcp.exe.config, out\gpigmcp.ini
endlocal
