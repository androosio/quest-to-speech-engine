#!/usr/bin/env bash
# Builds the Windows engine with MSVC from WSL. Output: /mnt/c/Users/neile/st2sapi_build/out (st2sapi.dll, st2say.exe,
# st2_onnxruntime.dll, libespeak-ng.dll, espeak-ng-data). Also rebuilds the Linux test CLI.
set -e
cd "$(dirname "$0")"
O=deps/ort; W=/mnt/c/Users/neile/st2sapi_build
g++ -O2 -std=c++17 -Isrc -I$O/build/native/include src/st2core.cpp src/st2ops.cpp src/st2say.cpp -L$O/runtimes/linux-x64/native -lonnxruntime -ldl \
  -Wl,-rpath,$PWD/$O/runtimes/linux-x64/native -o build-linux/st2say
mkdir -p $W/src $W/ort $W/out
cp src/* $W/src/; cp -r $O/build/native/include $W/ort/
cat > $W/build.bat <<'BAT'
@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d %~dp0
set FLAGS=/nologo /O2 /EHsc /std:c++17 /MT /utf-8 /W3 /Isrc /Iort\include /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX
cl %FLAGS% src\st2core.cpp src\st2ops.cpp src\st2sapi.cpp /LD /Fe:out\st2sapi.dll /Foout\ /link /DEF:src\st2sapi.def ole32.lib advapi32.lib sapi.lib || exit /b 1
cl %FLAGS% src\st2core.cpp src\st2ops.cpp src\st2say.cpp /Fe:out\st2say.exe /Foout\ || exit /b 1
BAT
cd $W && cmd.exe /c build.bat 2>&1 | tr -d '\r' | grep -vE "^(st2core|st2sapi|st2say)\.cpp$|Creating library|Generating code|Finished generating" || true
cp ~/dev/voice-training/sapi/$O/runtimes/win-x64/native/onnxruntime.dll $W/out/st2_onnxruntime.dll
cp "$W/espeak/eSpeak NG/libespeak-ng.dll" $W/out/
[ -d $W/out/espeak-ng-data ] || cp -r "$W/espeak/eSpeak NG/espeak-ng-data" $W/out/
ls -la $W/out | grep -vE "\.obj$"
