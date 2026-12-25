@echo off
rem SPDX-FileCopyrightText: 2026 dhlife09
rem SPDX-License-Identifier: GPL-3.0-only
setlocal
cd /d "%~dp0"
if not "%~2"=="" goto usage
if /i "%~1"=="all" (
    call :compile x64 || exit /b 1
    call :compile arm64 || exit /b 1
    exit /b 0
)
if /i "%~1"=="arm64" goto arm
if /i not "%~1"=="x64" if not "%~1"=="" goto usage
call :compile x64
exit /b %errorlevel%
:arm
call :compile arm64
exit /b %errorlevel%
:usage
echo Usage: build.cmd [x64^|arm64^|all]
exit /b 2

:compile
setlocal
set "target=%~1"
set "component=x86.x64"
set "arch=x64"
if /i "%target%"=="arm64" (
    set "component=ARM64"
    set "arch=x64_arm64"
)
if /i "%VSCMD_ARG_TGT_ARCH%"=="%target%" goto build
set "vs="
set "locator=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%locator%" goto missing
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
for /f "usebackq delims=" %%I in (`"%locator%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.%component% -property installationPath`) do set "vs=%%I"
if not defined vs goto missing
call "%vs%\VC\Auxiliary\Build\vcvarsall.bat" %arch% >nul || exit /b 1
:build
echo Building %target%...
if not exist dist mkdir dist
if not exist obj\%target% mkdir obj\%target%
rc /nologo /fo obj\%target%\app.res src\app.rc || exit /b 1
cl /nologo /std:c++17 /utf-8 /W4 /WX /O2 /MT /EHsc /DUNICODE /D_UNICODE /Foobj\%target%\ /Fe:dist\KakaoTalkAdBlocker-%target%.exe src\main.cpp src\desktop.cpp obj\%target%\app.res ^
    user32.lib shell32.lib gdi32.lib dwmapi.lib advapi32.lib winhttp.lib version.lib /link /MACHINE:%target% /SUBSYSTEM:WINDOWS,10.00 /MANIFEST:EMBED /MANIFESTINPUT:src\app.manifest /MANIFESTUAC:NO
exit /b %errorlevel%
:missing
echo Install Visual Studio Build Tools with MSVC C++ tools for %target% and a Windows 11 SDK.
exit /b 1
