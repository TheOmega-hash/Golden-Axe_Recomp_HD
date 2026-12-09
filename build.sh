#!/usr/bin/env bash
# Builds the native game on Windows/MinGW. SDL2_ROOT points to SDL2-devel.
set -euo pipefail
cd "$(dirname "$0")"
SDL2_ROOT="${SDL2_ROOT:-third_party/SDL2-2.32.0/i686-w64-mingw32}"
if [ ! -f "$SDL2_ROOT/include/SDL2/SDL.h" ]; then
  echo "Set SDL2_ROOT to the i686-w64-mingw32 directory of SDL2-devel 2.32.0." >&2
  exit 1
fi
mkdir -p build
"${CC:-gcc}" -std=c11 -O2 -fopenmp -Wall -Wextra -Wno-unused-parameter \
  -I"$SDL2_ROOT/include" -I"$SDL2_ROOT/include/SDL2" \
  src/core/vdp.c src/core/png.c src/core/objhd.c src/core/ga_smoke.c \
  src/core/z80.c src/core/ym2612.c src/core/sn76489.c \
  src/host/main_intro.c src/host/ga_menu.c src/host/ga_update.c src/host/ga_audio.c \
  src/host/ga_touch.c src/host/ga_android.c \
  src/decomp/ga_machine.c src/decomp/ga_boot.c src/decomp/ga_vdp_sys.c \
  src/decomp/ga_vblank.c src/decomp/ga_nemesis.c src/decomp/ga_objects.c \
  src/decomp/ga_stage.c src/decomp/ga_modes.c src/decomp/ga_mode5.c \
  src/decomp/ga_mode8.c src/decomp/ga_mode_fim.c src/decomp/ga_mode_duel.c \
  src/decomp/ga_sound.c -L"$SDL2_ROOT/lib" -lmingw32 -lSDL2main -lSDL2 -lcomdlg32 -lm -static-libgcc -Wl,-Bstatic -lgomp -lpthread -Wl,-Bdynamic ${GA_LDFLAGS--mwindows} \
  -o build/goldenaxe.exe
cp "$SDL2_ROOT/bin/SDL2.dll" build/SDL2.dll
cp windows/downloads.ps1 build/downloads.ps1
printf 'Compilado: build/goldenaxe.exe\n'
