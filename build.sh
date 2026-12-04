#!/usr/bin/env bash
# Builds the Windows engine with MSVC from WSL (build.cmd, as the release workflow does). Output: st2sapi_build/out in the Windows
# user's profile, or in $ST2_BUILD_DIR when that is set (st2sapi.dll, st2say.exe,
# st2_onnxruntime.dll, libespeak-ng.dll, espeak-ng-data). Also rebuilds the Linux test CLI.
set -e
cd "$(dirname "$0")"
O=deps/ort
W=${ST2_BUILD_DIR:-$(wslpath "$(cmd.exe /c 'echo %USERPROFILE%' 2>/dev/null | tr -d '\r')")/st2sapi_build}
g++ -O2 -std=c++17 -Isrc -I$O/build/native/include src/st2core.cpp src/st2ops.cpp src/st2say.cpp -L$O/runtimes/linux-x64/native -lonnxruntime -ldl \
  -Wl,-rpath,$PWD/$O/runtimes/linux-x64/native -o build-linux/st2say
mkdir -p $W/src $W/ort $W/out
cp src/* $W/src/; cp -r $O/build/native/include $W/ort/
cp build.cmd $W/
cd $W && cmd.exe /c build.cmd ort\\include 2>&1 | tr -d '\r' | grep -vE "^(st2core|st2sapi|st2say)\.cpp$|Creating library|Generating code|Finished generating" || true
cp ~/dev/voice-training/sapi/$O/runtimes/win-x64/native/onnxruntime.dll $W/out/st2_onnxruntime.dll
cp "$W/espeak/eSpeak NG/libespeak-ng.dll" $W/out/
[ -d $W/out/espeak-ng-data ] || cp -r "$W/espeak/eSpeak NG/espeak-ng-data" $W/out/
ls -la $W/out | grep -vE "\.obj$"
