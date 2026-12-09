# Golden Axe HD for Android: SDL2 (built from source, libSDL2.so) + the game as libmain.so
# (o SDLActivity carrega as duas). Configurar com o toolchain do NDK (ver android/build_apk.sh).
cmake_minimum_required(VERSION 3.18)
project(GoldenAxeAndroid C CXX)

set(GA "${CMAKE_CURRENT_LIST_DIR}/../..")
set(SDL_SRC "" CACHE PATH "SDL2 2.28.5 source directory")
if(NOT EXISTS "${SDL_SRC}/CMakeLists.txt")
    message(FATAL_ERROR "Pass -DSDL_SRC=/path/to/SDL2-2.28.5")
endif()

set(SDL_SHARED ON CACHE BOOL "" FORCE)
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
add_subdirectory("${SDL_SRC}" SDL)

add_library(main SHARED
    ${GA}/src/core/vdp.c ${GA}/src/core/png.c ${GA}/src/core/objhd.c ${GA}/src/core/ga_smoke.c
    ${GA}/src/core/z80.c ${GA}/src/core/ym2612.c ${GA}/src/core/sn76489.c
    ${GA}/src/host/main_intro.c ${GA}/src/host/ga_menu.c ${GA}/src/host/ga_audio.c
    ${GA}/src/host/ga_touch.c ${GA}/src/host/ga_android.c
    ${GA}/src/decomp/ga_machine.c ${GA}/src/decomp/ga_boot.c ${GA}/src/decomp/ga_vdp_sys.c
    ${GA}/src/decomp/ga_vblank.c ${GA}/src/decomp/ga_nemesis.c ${GA}/src/decomp/ga_objects.c
    ${GA}/src/decomp/ga_stage.c ${GA}/src/decomp/ga_modes.c ${GA}/src/decomp/ga_mode5.c
    ${GA}/src/decomp/ga_mode8.c ${GA}/src/decomp/ga_mode_fim.c ${GA}/src/decomp/ga_mode_duel.c
    ${GA}/src/decomp/ga_sound.c)
set_property(TARGET main PROPERTY C_STANDARD 11)
target_include_directories(main PRIVATE ${GA}/src/core ${GA}/src/host ${GA}/src/decomp)
# the decompiled 68000 code expects SIGNED char, as on PC (ARM defaults to unsigned)
target_compile_options(main PRIVATE -O2 -fopenmp -fsigned-char -Wno-unused-parameter
    -Wno-implicit-function-declaration -Wno-int-conversion -Wno-incompatible-pointer-types)
target_link_libraries(main PRIVATE SDL2 m log android -fopenmp -static-openmp)
