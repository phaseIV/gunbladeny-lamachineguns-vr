#!/bin/bash
# Builds for the Quest (arm64), only what changed:
#   build_quest.sh          the speed test, build/bench/bench, and the app without a headset, build/bench/live
#   build_quest.sh app      the app, build/quest/gunbladeny-lamachineguns-vr.apk (holds no game data)
#   build_quest.sh install  the app, and installs it on the connected Quest with the ROM sets from roms/
# Signing: KEYSTORE and KEYSTORE_PASS_FILE (the password in a file). Without them a test key is made in build/. An update
# only installs over a build with the same key.
set -e
cd "$(dirname "$0")/../.."
# The Android module of a Unity editor: SDK (platform 34, build-tools 36), NDK and OpenJDK
A="${ANDROID_PLAYER:-}"
[ -n "$A" ] || for U in /Applications/Unity/Hub/Editor/*/PlaybackEngines/AndroidPlayer; do [ -d "$U/SDK/platforms/android-34" ] && [ -d "$U/SDK/build-tools/36.0.0" ] && A=$U; done
[ -d "$A/NDK" ] || { echo "Set ANDROID_PLAYER to a folder with SDK, NDK and OpenJDK"; exit 1; }
TC="$A/NDK/toolchains/llvm/prebuilt/darwin-x86_64/bin"
OUT=build/bench; mkdir -p $OUT/obj $OUT/sdl/SDL2 $OUT/68k
cp -R third_party/SDL2/include/SDL2/. $OUT/sdl/SDL2/
M=Src/CPU/68K/Musashi
if [ ! -f $OUT/68k/m68kops.h ]; then   # the 68000's instructions are made by a program
  cc -w -O1 $M/m68kmake.c -o $OUT/m68kmake
  $OUT/m68kmake $OUT/68k $M/m68k_in.c > /dev/null
fi
cat > $OUT/sdl/SDL2/SDL_config_android.h <<'H'
#pragma once
#include <SDL2/SDL_platform.h>
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#define HAVE_STDINT_H 1
#define SIZEOF_VOIDP 8
#define HAVE_GCC_ATOMICS 1
H
SRC=$(sed -n '/^SRC_FILES = /,/^$/p' Makefiles/Rules.inc | tr -d '\\\t' | tr -d ' ' | grep '^Src/.*\.cpp$' | \
  grep -v -E 'NamcoSystem|Pro1000|System32|OSD/SDL/|imgui|glew\.cpp|ConsoleInput|DATFile' | while read f; do [ -f $f ] && echo $f || find Src -name "$(basename $f)" | head -1; done)
SRC="$SRC $M/m68kcpu.c $OUT/68k/m68kopnz.c $OUT/68k/m68kopdm.c $OUT/68k/m68kopac.c $OUT/68k/m68kops.c Src/Pkgs/unzip.c Src/Pkgs/ioapi.c Quest/bench/bench.cpp Quest/bench/stubs.cpp Quest/app/HeadsetScene.cpp Quest/app/Menu.cpp Quest/app/StereoScene.cpp Quest/app/SpaceScene.cpp Quest/app/TextureCache.cpp"
INC=$(for f in $SRC; do dirname $f; done | sort -u | sed 's/^/-I/')
FLAGS="--target=aarch64-linux-android29 -O3 -mcpu=cortex-a78 -w -fPIC -ffunction-sections -fdata-sections -ffp-contract=off -IQuest/gles -ISrc $INC -ISrc/OSD/Unix -ISrc/OSD/SDL -ISrc/Pkgs -I$OUT/sdl -I$OUT/sdl/SDL2 -I$OUT/68k -I$M"
export TC FLAGS OUT
one() { o=$OUT/obj/$(echo "$1" | tr '/.' '__').o
  [ "$o" -nt "$1" ] && [ -z "$ALL" ] && case "$1" in Quest/*) [ -z "$(find Quest -name "*.h" -newer "$o")" ];; esac && exit 0
  case "$1" in *.c) "$TC/clang" $FLAGS -std=gnu11 -include stdio.h -include stdlib.h -include string.h -include math.h -include setjmp.h -c "$1" -o "$o";; *) "$TC/clang++" $FLAGS -std=c++17 -c "$1" -o "$o";; esac || echo "FAILED $1"; }
export -f one
echo "$SRC" | tr ' ' '\n' | grep . | xargs -P 8 -I{} bash -c 'one {}'
CORE=$(ls $OUT/obj/*.o | grep -v -E 'Quest_(bench_bench|app_arcade|app_platform)')
if [ -z "${1:-}" ]; then
  "$TC/clang++" --target=aarch64-linux-android29 -static-libstdc++ -Wl,--gc-sections -Wl,--error-limit=0 $CORE $OUT/obj/Quest_bench_bench_cpp.o -lz -llog -lGLESv3 -lEGL -o $OUT/bench
  "$TC/clang++" $FLAGS -std=c++17 -static-libstdc++ -Wl,--gc-sections Quest/bench/live.cpp Quest/app/arcade.cpp $CORE -lz -llog -lGLESv3 -lEGL -o $OUT/live
  exit
fi

P=segamachineguns.vr
BT=$A/SDK/build-tools/36.0.0; ADB=$A/SDK/platform-tools/adb
export JAVA_HOME=$A/OpenJDK PATH=$A/OpenJDK/bin:$PATH
XR=third_party/openxr/prefab/modules; GLUE=$A/NDK/sources/android/native_app_glue
Q=build/quest; LIB=$Q/apk/lib/arm64-v8a; mkdir -p $LIB
CF="--target=aarch64-linux-android29 -std=gnu11 -O2 -g -fPIC -Wall -Wno-unused-function -Wno-sign-compare -I$GLUE -I$XR/headers/include"
"$TC/clang" $CF -c Quest/app/platform.c -o $Q/platform.o
"$TC/clang" $CF -c $GLUE/android_native_app_glue.c -o $Q/glue.o
"$TC/clang++" $FLAGS -std=c++17 -c Quest/app/arcade.cpp -o $Q/arcade.o
"$TC/clang++" --target=aarch64-linux-android29 -shared -static-libstdc++ -o $LIB/libsegaguns.so $Q/platform.o $Q/glue.o $Q/arcade.o $CORE \
  -Wl,--version-script=Quest/app/exports.map -u ANativeActivity_onCreate -Wl,--no-undefined -Wl,--gc-sections -Wl,-z,max-page-size=16384 \
  $XR/openxr_loader/libs/android.arm64-v8a/libopenxr_loader.so -landroid -llog -lEGL -lGLESv3 -laaudio -lm -lz -ldl
cp $LIB/libsegaguns.so $Q/libsegaguns-symbols.so
"$TC/llvm-strip" --strip-debug $LIB/libsegaguns.so
cp $XR/openxr_loader/libs/android.arm64-v8a/libopenxr_loader.so $LIB/
mkdir -p $Q/assets; cp Config/Games.xml $Q/assets/
"$BT/aapt2" compile --dir Quest/android/res -o $Q/res.zip
"$BT/aapt2" link -o $Q/unaligned.apk -I "$A/SDK/platforms/android-34/android.jar" --manifest Quest/android/AndroidManifest.xml -A $Q/assets $Q/res.zip
(cd $Q/apk && zip -q -r ../unaligned.apk lib)
"$BT/zipalign" -f -p 4 $Q/unaligned.apk $Q/aligned.apk
if [ -z "${KEYSTORE:-}" ]; then
  KEYSTORE=build/test.keystore KEYSTORE_PASS_FILE=build/test.keystore.pass
  [ -f $KEYSTORE ] || { printf 'test-key' > $KEYSTORE_PASS_FILE
    keytool -genkeypair -keystore $KEYSTORE -storepass:file $KEYSTORE_PASS_FILE -alias key -keyalg RSA -validity 10000 -dname "CN=Test" 2>/dev/null; }
fi
"$BT/apksigner" sign --ks "$KEYSTORE" --ks-pass "file:$KEYSTORE_PASS_FILE" --v4-signing-enabled false --out $Q/gunbladeny-lamachineguns-vr.apk $Q/aligned.apk
ls -lh $Q/gunbladeny-lamachineguns-vr.apk
if [ "$1" = install ]; then
  "$ADB" install -r $Q/gunbladeny-lamachineguns-vr.apk
  D=/sdcard/Android/data/$P/files
  "$ADB" shell mkdir -p $D
  for g in gunblade lamachin; do
    [ -f roms/$g.zip ] && { "$ADB" shell "[ -f $D/$g.zip ]" || "$ADB" push roms/$g.zip $D/$g.zip; }
  done
fi
