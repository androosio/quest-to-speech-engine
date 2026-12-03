@echo off
rem Builds the Windows engine with MSVC into out\: st2sapi.dll (the SAPI engine) and st2say.exe (test CLI).
rem   build.cmd [onnxruntime include dir]    default deps\ort\build\native\include
rem Only onnxruntime's headers are needed here: the engine loads st2_onnxruntime.dll and libespeak-ng.dll at run time.
rem build.sh runs this from WSL; the release workflow (.github\workflows\release.yml) runs it on GitHub.
setlocal
cd /d "%~dp0"
set "ORTINC=%~1"
if "%ORTINC%"=="" set "ORTINC=deps\ort\build\native\include"
if not exist "%ORTINC%\onnxruntime_cxx_api.h" (echo no onnxruntime headers in %ORTINC% & exit /b 1)

rem The newest Visual Studio with the x64 C++ tools (skipped when a developer prompt has set them up already).
if defined VCToolsInstallDir goto build
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find VC\Auxiliary\Build\vcvars64.bat`) do set "VCVARS=%%i"
if not defined VCVARS (echo no Visual Studio with the C++ x64 tools found & exit /b 1)
call "%VCVARS%" >nul || exit /b 1

:build
if not exist out mkdir out
rem /guard:cf: Control Flow Guard (the compiler passes it on to the linker).
set FLAGS=/nologo /O2 /EHsc /guard:cf /std:c++17 /MT /utf-8 /W3 /Isrc /I"%ORTINC%" /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX
cl %FLAGS% src\st2core.cpp src\st2ops.cpp src\st2sapi.cpp /LD /Fe:out\st2sapi.dll /Foout\ /link /DEF:src\st2sapi.def ole32.lib advapi32.lib sapi.lib || exit /b 1
cl %FLAGS% src\st2core.cpp src\st2ops.cpp src\st2say.cpp /Fe:out\st2say.exe /Foout\ || exit /b 1
