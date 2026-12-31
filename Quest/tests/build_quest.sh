#!/bin/bash
# Builds the interpreter/recompiler comparison for the Quest: tests/build_quest.sh <output>
set -e
cd "$(dirname "$0")/../.."
# The Android module of a Unity editor: SDK (platform 34, build-tools 36), NDK and OpenJDK
A="${ANDROID_PLAYER:-}"
[ -n "$A" ] || for U in /Applications/Unity/Hub/Editor/*/PlaybackEngines/AndroidPlayer; do [ -d "$U/SDK/platforms/android-34" ] && [ -d "$U/SDK/build-tools/36.0.0" ] && A=$U; done
[ -d "$A/NDK" ] || { echo "Set ANDROID_PLAYER to a folder with SDK, NDK and OpenJDK"; exit 1; }
"$A/NDK/toolchains/llvm/prebuilt/darwin-x86_64/bin/clang++" --target=aarch64-linux-android29 -std=c++17 -O2 -mcpu=cortex-a78 -w -static-libstdc++ \
  -ISrc -ISrc/OSD -ISrc/OSD/Unix -ISrc/OSD/SDL Quest/tests/ppc_compare.cpp Src/CPU/PowerPC/Jit/JitArm64.cpp Src/CPU/PowerPC/PPCDisasm.cpp \
  Src/BlockFile.cpp Src/OSD/Logger.cpp Src/Util/NewConfig.cpp Src/Util/Format.cpp -llog -o "$1"
