@echo off
rem Build menu_preview.exe (x86, like sm2rt.dll) into <repo>\build\menu_preview and render the sample pages.
rem   build.bat            build only
rem   build.bat run BG.png OUTDIR [TITLE.png] [--en]   build, then render the pages over BG.png into OUTDIR
rem                                                    (--en: the English set)
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" amd64_x86 >nul || exit /b 1
set SRC=%~dp0..\..\loader\src\menu
set OUT=%~dp0..\..\..\build\menu_preview
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /std:c++17 /EHsc /O2 /W4 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /I"%SRC%" ^
   "%~dp0menu_preview.cpp" "%SRC%\menu_canvas.cpp" "%SRC%\menu_pages.cpp" ^
   /Fo"%OUT%\\" /Fe"%OUT%\menu_preview.exe" /link /SUBSYSTEM:CONSOLE ole32.lib || exit /b 1
if /i "%1"=="run" "%OUT%\menu_preview.exe" %2 %3 %4 %5
