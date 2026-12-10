# Golden Axe Recomp HD

A native C port based on the analysis and decompilation of Golden Axe for the Sega Mega Drive / Genesis, running on Windows and Android. The renderer also supports optional, locally installed HD packs.

**This repository does not include the ROM, game files, HD textures, extracted images, APKs or executables.** Everyone must provide their own legally obtained ROM. This project is not affiliated with or endorsed by SEGA.

## ROM

Only **one exact ROM** works: **Golden Axe (World), revision 00**. Check your file before reporting a crash:

| Field | Required value |
| --- | --- |
| Game / revision | Golden Axe (World), revision 00 (not Rev A) |
| Serial in the header (offset `0x180`) | `GM 00054018-00` |
| Size | 524,288 bytes (512 KB) |
| Format | plain `.bin`/`.md`, no extra header, not interleaved |
| CRC32 | `E8182B90` |
| MD5 | `04d2c7da9aac3fbeadf6bb8ccd27b560` |
| SHA-1 | `564e51f6b7fe5281f281d5fcb66767ab83ecf7b9` |
| SHA-256 | `f141e79401280c89eb2ce49f9130d15250c68ae590ff6d5546fc19b493d07905` |

**Other revisions (such as Rev A), hacks and trainers do not work.** The recompiled code reads the game data at fixed ROM addresses, so a different ROM can pass the size check and then **crash right after the SEGA logo**. If that happens, compare your ROM's CRC32 with the table above. Headered or interleaved `.smd` files must be converted to plain BIN by the user before use.

- **Android:** when the app opens, pick your ROM with the file picker. It is copied to the app's private folder. On later launches you can play or choose another ROM. Uninstalling the app removes that copy.
- **Windows:** place your ROM at `rom/Golden_Axe.bin`, pass `--rom "path/to/your-rom.bin"`, or choose the file in the dialog that opens when the default ROM is missing. Run the program from the project root.

Files are used locally only; the app never uploads them anywhere.

## Building on Windows

Install MinGW-w64 (i686) and SDL2-devel 2.32.0 for MinGW. In a Bash shell:

```bash
export SDL2_ROOT="C:/path/SDL2-2.32.0/i686-w64-mingw32"
bash build.sh
./build/goldenaxe.exe --rom "C:/path/Golden_Axe.bin"
```

Without `--rom`, the app looks for `rom/Golden_Axe.bin` and offers the file picker if it does not exist. The build copies the SDL2 DLL into `build/`. The game runs fine without the HD pack; the art packs used during development are not distributed here.

## Building on Android

Requirements: Android SDK 34, NDK 25.1.8937393, CMake 3.22.1, Ninja, JDK 17 and the SDL2 2.28.5 source code. The Gradle wrapper downloads Gradle 8.1.1 when needed.

```bash
export ANDROID_SDK_ROOT="C:/path/Android/Sdk"
export SDL2_SRC="C:/path/SDL2-2.28.5"
bash android/build_apk.sh
```

The debug APK is written to `android/goldenaxe/app/build/outputs/apk/debug/app-debug.apk`. It contains neither the ROM nor the HD pack. The build uses at most 16 parallel jobs. On Linux/macOS, adjust the paths to your environment and provide the matching Android SDK.

## Controls

On Android: on-screen D-pad, attack, jump and magic buttons (labels currently in Portuguese: ATAQUE, PULO, MAGIA), **START** and an HD toggle. The magic icon changes with the selected character. On PC: arrows/WASD, Z/J to attack, X/K to jump, C/L for magic, Enter for Start; F6 toggles HD and F11 toggles fullscreen.

## Status

**Work in progress.** Some fixes were exercised with controlled tests but still need confirmation in full playthroughs and on Android devices. See the source code for the diagnostic features.

The SDL2 Java code included in `android/goldenaxe/app/src/main/java/org/libsdl/app`, except `RomSelectActivity.java`, follows the license in `SDL2-LICENSE.txt`. External dependencies keep their own licenses. No general license for the project's own code has been defined in this repository yet.

## Optional downloads and updates

The game runs without any HD pack. On Windows everything happens inside the title menu, with no extra windows:

- **HD textures:** if the pack is not installed, the HD options show "No". Turning one of them on asks once to download the pack (about 240 MB); after the download and the SHA-256 check, the game restarts with HD enabled.
- **6× backgrounds (PC):** choosing the 6× HD resolution without this pack asks to download it (about 230 MB).
- **New versions:** when a newer release exists, a single pop-up offers to download it; the ZIP is saved to the Downloads folder and installed manually.

Downloads are done by `downloads.ps1` (keep it next to `goldenaxe.exe`), which runs hidden, verifies the package against the manifest at `https://raw.githubusercontent.com/TheOmega-hash/Golden-Axe-HD-Assets/main/manifest.json` and installs it into `data/`. On Android, the start screen offers HD texture downloads and automatically checks for new versions. The ROM is always chosen by the user and is never part of the packs.

### Manual install of the HD textures (Windows)

If the in-game download fails (firewall, proxy, slow connection), install the pack by hand:

1. Download `Golden-Axe-HD-Textures-2.zip` from the [latest release](https://github.com/TheOmega-hash/Golden-Axe_Recomp_HD/releases/latest).
2. Extract it **into the game folder** (the folder with `goldenaxe.exe`). It creates/updates the `data` folder: `data/hd_bg_v8`, `data/hdobj`, `data/hd_tex` and `data/menu`. Allow overwriting old files.
3. Check that `data/hdobj/pack-2.txt` exists, then start the game and turn HD on (F6 or the menu).

On Android, use **Download or update HD textures** on the start screen (the app folder is not reachable by most file managers).

The title menu is available in English, Portuguese, Spanish and French. **Normal game** starts the original sequence; **Start with selection** uses the hero and stage chosen in the menu. The language is saved in `goldenaxe.cfg`. Without the HD pack, the menu uses a simple presentation with a built-in font.

On PC, the menu offers an internal HD resolution of 4× or 6×; 6× needs more processing power.
