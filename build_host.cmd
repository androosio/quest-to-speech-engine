@echo off
rem Builds out\st2host.exe: the test host that drives the real st2sapi.dll without installing it (src\st2host.cpp).
setlocal
cd /d "%~dp0"
if defined VCToolsInstallDir goto build
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find VC\Auxiliary\Build\vcvars64.bat`) do set "VCVARS=%%i"
if not defined VCVARS (echo no Visual Studio with the C++ x64 tools found & exit /b 1)
call "%VCVARS%" >nul || exit /b 1
:build
if not exist out mkdir out
cl /nologo /O2 /EHsc /std:c++17 /MT /utf-8 /W3 /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX src\st2host.cpp /Fe:out\st2host.exe /Foout\ /link ole32.lib sapi.lib || exit /b 1
