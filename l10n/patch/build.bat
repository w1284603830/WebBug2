@echo off
rem Build the Chinese patch code for the Xbox (x86, no CRT, fixed base): zhpatch.exe + zhpatch.map
rem   build.bat [OUTDIR]     default: ..\work\patch
rem /Brepro: no time stamps, so the same sources and compiler give the same bytes (the language patch's hashes).
setlocal
set "OUT=%~1"
if "%OUT%"=="" set "OUT=%~dp0..\work\patch"
if defined VSINSTALLDIR goto have_vs
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto no_vs
set "VS="
for /f "usebackq delims=" %%i in (`call "%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS goto no_vs
call "%VS%\VC\Auxiliary\Build\vcvarsall.bat" amd64_x86 >nul || exit /b 1
:have_vs
if not exist "%OUT%" mkdir "%OUT%"
cd /d "%~dp0"
cl /nologo /c /O1 /Oi- /Oy- /GS- /Gs999999 /Gy- /GR- /arch:IA32 /Zl /W3 /WX /Brepro /TC /Fo"%OUT%\\" zh_text.c zh_subs.c || exit /b 1
link /nologo /NODEFAULTLIB /ENTRY:zh_entry /BASE:0x540000 /FIXED /SUBSYSTEM:CONSOLE /Brepro /MAP:"%OUT%\zhpatch.map" /OUT:"%OUT%\zhpatch.exe" "%OUT%\zh_text.obj" "%OUT%\zh_subs.obj" || exit /b 1
echo build ok
exit /b 0
:no_vs
echo Visual Studio with the C++ x86 tools not found (run from a VS developer prompt or install the C++ workload)
exit /b 1
