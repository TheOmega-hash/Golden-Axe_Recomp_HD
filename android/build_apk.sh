#!/usr/bin/env bash
# Builds the APK without ROM or HD images. Paths are given through environment variables.
set -euo pipefail
cd "$(dirname "$0")"
: "${ANDROID_SDK_ROOT:?Defina ANDROID_SDK_ROOT}"
: "${SDL2_SRC:?Set SDL2_SRC to the SDL 2.28.5 source directory}"
ANDROID_NDK_HOME="${ANDROID_NDK_HOME:-$ANDROID_SDK_ROOT/ndk/25.1.8937393}"
CMAKE="$ANDROID_SDK_ROOT/cmake/3.22.1/bin/cmake"
NINJA="$ANDROID_SDK_ROOT/cmake/3.22.1/bin/ninja"
if [ ! -x "$CMAKE" ] && [ -f "$CMAKE.exe" ]; then CMAKE="$CMAKE.exe"; NINJA="$NINJA.exe"; fi
"$CMAKE" -S native -B nb -G Ninja -DCMAKE_MAKE_PROGRAM="$NINJA" \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26 -DCMAKE_BUILD_TYPE=Release \
  -DSDL_SRC="$SDL2_SRC"
"$CMAKE" --build nb --target main --parallel 16
J=goldenaxe/app/src/main/jniLibs/arm64-v8a
mkdir -p "$J" goldenaxe/app/src/main/assets
cp nb/libmain.so nb/SDL/libSDL2.so "$J/"
: > goldenaxe/app/src/main/assets/manifest.txt
cd goldenaxe
if [ -n "${COMSPEC:-}" ]; then ./gradlew.bat assembleDebug --no-daemon --max-workers=16; else ./gradlew assembleDebug --no-daemon --max-workers=16; fi
printf 'APK: android/goldenaxe/app/build/outputs/apk/debug/app-debug.apk\n'
