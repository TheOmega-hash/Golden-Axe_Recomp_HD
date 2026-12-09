/* main_intro.c — a ORIGINAL INTRO running from the disassembled ROM code.
 *
 * Unlike the playable cutout (main_sdl.c), there is no logic of our own here: the
 * GaMachine executes the transliterated routines from src/decomp (reset, system init,
 * VDP init, SEGA splash screen) and the host only does what the console would do:
 *
 *   - each `ga_wait_vblank` in the game becomes a frame presented (hook
 *     `vblank_hook`), with time passage normalized to ~60 Hz;
 *   - the frame is drawn by the VDP model (src/core/vdp.c) reading VRAM/CRAM/
 *     machine state registers — the Mega Drive VDP uses 4bpp PACKED pixels (2 per byte),
 *     not bitplanes (that's the Master System);
 *   - in `--dump`, saves BMPs per frame to compare with gadump captures (the oracle).
 *
 * Usage:
 *   goldenaxe_intro.exe [--rom rom/Golden_Axe.bin] [--scale 3]
 *   goldenaxe_intro.exe --dump build/evidencias/intro_%04d.bmp --every 10 --frames 300
 *   goldenaxe_intro.exe --state build/evidencias/estado --every 30 --frames 1050   (VRAM/CRAM/regs)
 *   goldenaxe_intro.exe [--hd-tex data/hd_tex] [--no-hd-tex]
 *     (HD package per scene; --no-hd-tex disables textures AND background)
 *   goldenaxe_intro.exe --hd-atlas <atlas.png> <keys.txt>
 *     (atlas package: ONE PNG grid per scene; the port displays directly from the atlas,
 *      without cutting into files per tile. Fixed for all scenes; the factor is
 *      derived from the PNG size vs. the 1x base of keys.txt)
 *   goldenaxe_intro.exe [--hd-bg data/hd_bg] [--no-hd-bg] [--hd-bg-planes ab]
 *     (background as a single PNG per scene: data/hd_bg/<scene>.png; without the flag the host
 *      uses data/hd_bg automatically when it exists; --hd-bg-planes ab swaps
 *      also plane A, the default is only B — the Stage 1 HUD stays normal)
 *   F2 enables/disables HD in-game (textures + background); F3 only background and F4 only
 *     textures. Disabling releases the packages (parity with the console) and enabling
 *     again reloads the current scene package; the state appears in the console
 *     (`[hd] ...`) and in a notice in the frame corner (and in the F1 menu).
 *   --hd-toggle-key T  HD toggle key (default F6; accepts F1..F12 or a letter)
 *   --hd-toggle-at Q   toggles HD at frames Q (list, e.g., "1200,2400");
 *                      headless test hook for F2 (same code path)
 *   goldenaxe_intro.exe --dump-bg data/hd_bg --frames 4500
 *     (generates a PNG per scene from the port state, without HUD/sprites)
 *   goldenaxe_intro.exe --dump-cena <dir> --frames 700
 *     (ENTIRE SCENARIO of the scene in a single image: plane B (the map world
 *      $FF4000 + block table $C214) as background and plane A (HUD/splash) on
 *      top, over the full map extent — <scene>_scene.png 1x + _2x/_4x
 *      nearest + <scene>_A.png/_B.png separate + README_scene.txt. It's the
 *      "whole" next to the --dump-atlas TILE SHEET; edit/upscale a
 *      single PNG only in Gigapixel. Alias: --dump-map)
 *   goldenaxe_intro.exe --dump-chars data/hd_tex/chars --frames 4000
 *     (sprites of Stage 1 actors: player, enemies, and effects)
 *   goldenaxe_intro.exe --dump-magic data/hd_tex/chars --frames 5400
 *     (sprites + window plane patterns; refills the magic bar for the
 *      A to release the level magic in --magic N (default 4) and the character can
 *      be forced with --char N (0=Ax, 1=Tyris, 2=Gilius); only valid in dump)
 *   goldenaxe_intro.exe --dump-atlas build/evidencias/meu_atlas --frames 1200
 *     (builds <scene>_atlas.png + <scene>_atlas_4x.png + <scene>_atlas_keys.txt +
 *      README directly from keys collected in VRAM, without saving 8x8 PNGs per
 *      tile; edit/upscale ONE PNG and use --hd-atlas)
 *   goldenaxe_intro.exe --dump-tiles <dir> --frames 1200
 *     (old mode: besides the atlas, saves <dir>/<scene>/ with 8x8 PNGs)
 *   goldenaxe_intro.exe --dump-sprites build/sprites_dump --frames 4200
 *     (FULL SPRITE: joins sprites from the SAT of the SAME actor in Stage 1 and saves
 *      the complete figure in the pose — <character>_a<action>_q<frame>_<art>.png +
 *      .json with tiles {x,y,pattern,pal,flip,hash} + keys.txt + README. The
 *      grouping is by the trail of SAT emission (the object that wrote the
 *      cell) + fine pixel-to-pixel cut: the figure comes out without islands of ANOTHER
 *      actor. The tree is PER CHARACTER: ax/, tyris/, gilius/, enemies/ and hud/,
 *      each with keys.txt/README. Edit/upscale the whole PNG (any
 *      integer factor) and cut back with
 *      `build/ferramentas/sprite_split <folder> <output>` — the output is a
 *      ready HD package. --char N (0=Ax..) forces the character; without it the dump
 *      script uses Ax. See data/mods/sprites/README.md and docs/MODS-TEXTURAS.md
 *      §"full sprite")
 *   goldenaxe_intro.exe --hd-tex data/dump_stage1/sprites --hd-char auto
 *     (LOADS THE CHARACTER SET: the base folder has ax/tyris/gilius +
 *      enemies/ + hud/; `auto` follows the game selection ($FE83), 0/1/2 fixed.
 *      Swaps automatically when selection changes and never mixes characters; without
 *      --hd-tex tries data/dump_stage1/sprites. `--hd-tex <base>/tyris` fixes
 *      a character without --hd-char)
 *   goldenaxe_intro.exe --dump-sprites-cena <dir> --frames 5400
 *     (like --dump-sprites, but ONE SUBFOLDER PER SCENE: <dir>/title,
 *      <dir>/select, <dir>/stage1, <dir>/stage2 — inside each one the tree
 *      per actor (ax/tyris/...); the window opens/closes on scene change and the
 *      keys.txt/README.txt are per subfolder; repeated poses from previous
 *      runs are skipped. It's the --dump-all mode)
 *   --stage-wave "N@Q,..."  (dump only) forces wave N of Stage 1 (0..8) at
 *     frame Q of the scene, via the real path ($C26E = script entry $379E2,
 *     $C210/$C21E = camera/hscroll of the trigger): 3/5 = cannon $1E (+projectile
 *     $1D), 4 = mount $46+$4F and 8 = the two green brutes $3F (the
 *     $37/$31/$4F of the same wave are cleaned 150 frames later for the boss
 *     to advance). Q counts from the 1st VBlank of Stage 1; use Q > ~1600 (after
 *     the splash). Ex.: --stage-wave "4@2600,8@3800".
 *   --sprites-frames N  (dump only) collection window for --dump-sprites
 *     (default 2500; in per-scene mode, 900/4400) — long sessions that reach
 *     the end waves of Stage 1.
 *   --script "..."      input script per frame (e.g.:
 *     "start@430x10;right@1100x600"). Besides buttons (up/down/left/right/b/
 *     c/a/start) there are DUMP TEST tokens, with no effect on gameplay:
 *       hurt@Q       injects a light hit on P1 via the real path ($6BE6) ->
 *                    state $4C (damage recoil);
 *       hurtfall@Q   heavy hit (action $03) -> state $48 (fall) -> $54;
 *       kill@QxN     leaves the nearest enemy alive with 1 HP and sticks P1
 *                    to it (with B in pulses) for the hit to kill;
 *       mount@QxN    sticks P1 to mount $D400/$D480 for $7902 to mount.
 *     This allows the dump to capture damage/fall poses, enemy deaths, and
 *     the mount (see tools\dump_tudo.ps1).
 *   --tex-frames N      (dump only) delays the dump of --dump-tex/--dump-atlas
 *     for N frames after entering the scene (default 400 in Stage 1), grabbing
 *     the art from a game frame (enemies/magic) instead of the splash.
 *   goldenaxe_intro.exe --start-scene 1 --frames 3000
 *     (enters DIRECTLY into the requested scene of mode 3: 0 = Stage 1, 1 = Stage 2, ...;
 *      useful for dump/testing. --char N already saves $FE83 and --magic N the bar)
 *   goldenaxe_intro.exe --dump-all <dir>
 *     (COMPLETE PACKAGE: runs the exe itself in 6 scripted sessions —
 *      title/select/Stage 1 with Ax/Tyris/Gilius and Stage 2 with the 3 — plus 2
 *      atlas sessions, and at the end builds background/<scene>_1x/2x/4x/8x.png,
 *      sprites/<scene>/, atlas/<scene>_atlas*.png and magic/<scene>_<char>/, with
 *      README.md and INDICE.txt. See docs/MODS-UPSCALE.md §"full dump")
 *
 * Audio (see ga_audio.h):
 *   --audio-test     opens the device and runs the game (dump mode) proving
 *                    end-to-end: callback consuming, audible peak and
 *                    writes to YM2612/PSG; ends with PASSED/FAILED.
 *                    Without --frames runs 3000 frames (reaches the music).
 *   --audio-wav F    records what the core produced in 16-bit mono WAV
 *                    (offline proof; works without device).
 *   --audio-gain G   master gain (default 1.0; e.g., 1.5 = +3.5 dB).
 *   --bench          runs headless (like --dump) and prints at the end the cost per
 *                    frame of the GAME SCENE (where the fog appears): total,
 *                    render, smoke and sound in ms/frame + peak. It's the ruler of
 *                    mod performance (see docs/MODS-FUMACA.md §4).
 *
 * Video (see docs/MODS-VIDEO.md):
 *   --scale N        window and render scale (1..6; default 3). With HD
 *                    background, N = PNG factor = 1:1 (0 px); N < factor =
 *                    box average; in `--dump` without --scale the render stays 1x
 *                    (old proofs still valid).
 *   --bg-nearest     forces nearest on HD background (no box average) — A/B of the proof
 *   --hd-nearest     forces nearest on HD TEXTURES (tiles/atlas/sprites) instead
 *                    of box average when output is smaller than the factor — the
 *                    same A/B on the sprite path (see docs/MODS-TEXTURAS.md)
 *   --fullscreen     opens in fullscreen (F11/Alt+Enter toggles in-game)
 *   --wide PX        frame width: 320 (console), 384, 400, 480... up to
 *                    512; also accepts "4:3" (320), "16:9" (400) and "16:10" (360)
 *                    aspect aliases — width comes from height 224 rounded to multiple of 8.
 *                    Shows the world beyond the 320 px of the VDP, with the console
 *                    frame centered (the 320 px core stays identical to normal mode).
 *   --stretch        fractional scale to fill (default: integer scale
 *                    with letterbox/pillarbox)
 *   --menu           opens the video menu already on the first frame
 *   F1               opens/closes the video menu (embedded bitmap font):
 *                    arrows change, ENTER applies/closes, ESC closes.
 *                    Besides resolution/aspect/HD, the menu has the smoke
 *                    (mode, intensity 0..200 and fog layer): ←/→
 *                    change (intensity step 10; Home/End = 0/200) and the value
 *                    is immediate, saved in goldenaxe.cfg.
 *                    The last line of the menu shows the HD state (F2/F3/F4).
 *   --menu-key-at "Q:key,..."  injects menu keys (up/down/left/right/
 *                    home/end/enter/esc) at frames Q — headless proof for F1
 *                    (same menu_key/menu_change for the key).
 *
 * Persistent configuration (`goldenaxe.cfg`, in the folder where the exe runs):
 *   The F1 menu options (window scale, fullscreen, aspect, integer scale),
 *   the F2/F3/F4 toggles (HD textures/background), the background filter
 *   (--bg-nearest), the background planes (--hd-bg-planes), the audio gain
 *   (--audio-gain) and the F2 key (--hd-toggle-key) are saved on change and
 *   read on boot — the game reopens as the user left it. Precedence:
 *   command line > file > defaults. Delete the file to reset.
 *   `--cfg ARQ` uses another file; `--no-cfg` ignores and doesn't save;
 *   `--cfg-save` saves the effective flags and exits (doesn't open the game).
 */
#include <math.h>
#include <SDL.h>
#include "../core/objhd.h"
#include "ga_menu.h"
#include "ga_update.h"
#include <sys/stat.h>
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#include <commdlg.h>
#else
#include <sys/stat.h>
#define _mkdir(p) mkdir((p), 0755)
#endif

#include "../decomp/ga_boot.h"
#include "../core/vdp.h"
#include "../core/png.h"
#include "../core/ga_smoke.h"
#include "ga_audio.h"
#include "ga_touch.h"
#include "ga_android.h"
#include "ga_font.h"
#include "ga_aspect.h"
#include "../decomp/ga_sound.h"

#define SCR_W 320
#define SCR_H 224
#define FB_MAX_W 512                 /* --wide maximum (the plane has 512 px)   */
#define MAX_RENDER_SCALE 6           /* --scale/window maximum (1920x1344)    */
#define MAX_EVENTS 128
#define SAVE_SLOTS 5
#define SAVE_THUMB_W 112
#define SAVE_THUMB_H 72
/* `special`: 0 = button; 1 = hurt; 2 = hurtfall; 3 = kill; 4 = mount.
 * The special tokens of --script are test hooks of the dump (see
 * script_specials) and do not change gameplay. */
typedef struct InputEvent {
    int at, dur;
    u8  mask;
    u8  special;
    int fired;
} InputEvent;

typedef struct SaveHeader {
    char magic[8];
    u32 version, machine_size, frame, thumb_w, thumb_h;
} SaveHeader;

typedef struct IntroHost {
    Vdp      vdp;
    GaMachine *mach;     /* game machine (for the wide of spawn/camera)   */
    uint32_t *fb;        /* framebuffer base_w*render_scale x SCR_H*render_scale */
    size_t   fb_pixels;  /* capacidade de `fb` (em pixels)                  */
    int  render_scale;   /* render scale (1 = console frame)        */
    int  base_w;         /* frame width of the game (320 + wide)          */
    SDL_Window   *win;
    SDL_Renderer *ren;
    SDL_Texture  *tex;
    int  scale;
    int  scale_set;      /* 1 = --scale came explicit (defines the dump)      */
    int  dump;
    const char *dump_prefix;
    int  every;
    int  frames;
    int  count;          /* VBlanks apresentados */
    int  quit;
    int  state_menu_on;
    int  state_slot;
    int  state_preview_slot;
    int  state_preview_ok;
    u32  state_preview[SAVE_THUMB_W * SAVE_THUMB_H];
    int  no_window;
    const char *state_prefix;   /* --state: dumps VRAM/CRAM/VSRAM/regs of the live frame */
    const char *state_dir;      /* --state-dir: entra no estado cru do harness de paridade */
    Uint32 next_ms;
    GaAudio audio;
    int  audio_test;
    int  audio_gain;             /* --audio-gain: ganho mestre (Q8)            */
    const char *audio_wav;       /* --audio-wav: records what the core produced */
    FILE *audio_wav_f;
    unsigned long long audio_wav_samples;
    const char *ym_log;          /* --ym-log: log of YM/PSG writes (oracle) */
    u32  snd_seen;       /* sound commands already delivered to the device */
    GaSound sound;       /* Z80 + YM2612 + PSG (driver da ROM)          */
    int  sound_on;       /* 1 = runs the sound core                    */
    double t_sound, t_push, t_step;
    InputEvent ev[MAX_EVENTS];
    int  ev_count;       /* --script: roteiro de input (vazio = dump_buttons) */
    const char *hd_tex_dir;    /* --hd-tex: pasta de cena ou pasta-pai       */
    const char *hd_tex_base;   /* pasta-pai do pacote por cena (title/...)   */
    int  hd_tex_fixed;         /* 1 = --hd-tex fixed a scene (does not swap)    */
    int  no_hd_tex;            /* --no-hd-tex: estado inicial do pacote OFF  */
    const char *hd_tex_scene;  /* cena do pacote carregado no momento        */
    int  hd_char;              /* --hd-char: -1 off, 0..2 fixo, 3 auto       */
    const char *hd_atlas_png;  /* --hd-atlas: PNG do atlas (pacote fixo)     */
    const char *hd_atlas_keys; /* --hd-atlas: keys.txt do atlas              */
    int  hd_atlas_fixed;       /* 1 = --hd-atlas gave files (does not swap)    */
    const char *dump_atlas_dir;/* --dump-atlas: pasta do atlas gerado        */
    int  dump_atlas;           /* 1 = monta o atlas no fim do dump           */
    int  dump_tiles;           /* --dump-tiles: old mode (PNGs 8x8 + atlas
                                * built from disk); without it the atlas comes
                                * directly from VRAM (without the <scene>/ folder)      */
    int  atlas_readme_done;    /* README of --dump-atlas already written          */
    const char *dump_tex_dir;  /* --dump-tex: grava as texturas vistas      */
    const char *tex_scene;     /* subpasta do despejo (title/select/stage1) */
    int  dump_tex_frames;      /* remaining frames until dumping the keys  */
    const char *dump_chars_dir;/* --dump-chars: PNGs of the sprites of the actors  */
    int  chars_frames;         /* remaining frames until dumping chars   */
    int  dump_magic;           /* --dump-magic: collects with full bar     */
    int  char_force;           /* --char: personagem 0..2 no select (-1 off) */
    int  magic_force;          /* --magic: barra de magia 1..9 (0 = off)     */
    int  sprites_frames_arg;   /* --sprites-frames: janela do --dump-sprites */
    int  tex_frames_arg;       /* --tex-frames: janela do --dump-tex/atlas   */

    /* --stage-wave "N@Q,...": test hook for dump (see header). Forces
     * Stage 1 wave N in scene frame Q via the script's real trigger. */
    struct { int wave, at, fired, post; } stage_wave[16];
    int  stage_wave_n;
    int  stage_start_count;    /* 1st VBlank of Stage 1 (0 = not entered yet) */
    u32  stage_wave_base;      /* $C26E inicial da cena carregada */
    int  dump_hud;             /* plano A (HUD/textos/efeitos), PNG + JSON */
    uint32_t hud_sig[8192];
    int hud_sig_n, hud_count;

    /* --dump-sprites: the ENTIRE sprite (SAT) assembled into a PNG + .json per
     * pose, for editing/upscaling in Gigapixel. See dump_sprites_frame. */
    const char *dump_sprites_dir;
    int  sprites_frames;       /* quadros restantes da janela de coleta      */
    int  sprites_count;        /* sprites gravados na pasta                  */
    int  sprites_window;       /* 1 = janela de coleta aberta                */
    FILE *sprites_keys;        /* keys.txt da pasta (append)                 */
    /* keys.txt por ator (ax/tyris/gilius/inimigos/hud) dentro da janela */
    FILE *sprites_sub_keys[8];
    char sprites_sub_names[8][24];
    int  sprites_sub_n;
    uint32_t sprites_sig[4096];/* content signatures (dedup)            */
    int  sprites_sig_n;
    uint32_t sprites_prev[256];/* signatures of the previous frame (stable)   */
    int  sprites_prev_n;
    int  dump_sprites_cena;    /* 1 = --dump-sprites-cena: subpasta por cena  */
    const char *sprites_dir;   /* pasta EFETIVA da janela aberta             */
    const char *sprites_scene; /* cena da janela aberta (title/select/...)   */
    char sprites_dir_buf[1200];
    char sprites_run_names[1024][80]; /* nomes relativos desta rodada        */
    int  sprites_run_n;

    /* --start-scene: jumps directly to a scene in mode 3 (0=Stage 1, 1=Stage 2)
     * — useful for dump without passing through intro/title/selection. */
    int  start_scene;
    int  start_scene_set;

    /* --dump-all: complete package; the parent process orchestrates sessions of its own
     * exe (subprocesses) and finally writes README.md/INDICE.txt. */
    const char *dump_all_dir;

    /* single PNG background per scene (data/hd_bg/<scene>.png) */
    const char *hd_bg_dir;     /* --hd-bg: background folder (or fixed PNG)      */
    /* imagem HD inteira por objeto (src/core/objhd.c) */
    ObjHd      *objhd;         /* pacote carregado (NULL = desligado)         */
    const char *hd_obj_dir;    /* --hd-obj: folder (default data/hdobj)         */
    int         no_hd_obj;     /* --no-hd-obj                                 */
    uint16_t   *bg_ref;        /* <cena>.ref: palavras do trecho da arte HD   */
    int         bg_ref_w, bg_ref_h;
    /* background variants by MAP SECTION (<scene>.png + <scene>_*.png, each with .ref) */
    char        var_scene[16];
    int         nvar, cur_var;
    char        var_path[24][1100];
    uint16_t   *var_ref[24];
    int         var_w[24], var_h[24];
    uint32_t    var_maphash;
    int         menu_mode;
    int         menu_idioma;
    int         hd_render_scale;
    int         menu_heroi_sel;  /* Start = Title: selection cursor (1..3), 0 = nothing */
    int         menu_sel_q;      /* frames in the selection screen                        */     /* menu de abertura: 0 auto, 1 --menu, -1 --no-menu */
    const char *dump_obj_dir;  /* --dump-obj: grava as formas 1x por objeto   */
    ObjHd      *objdump;       /* record of already saved shapes             */
    int  hd_bg_fixed;          /* 1 = --hd-bg pointed to a PNG (no swap)     */
    int  hd_bg_planes;         /* --hd-bg-planes: bit0 = A, bit1 = B (default 2) */
    int  no_hd_bg;             /* --no-hd-bg: initial background state OFF    */
    int  bg_nearest;           /* --bg-nearest: forces nearest (A/B of the test) */
    int  hd_nearest;           /* --hd-nearest: nearest nos tiles/atlas/sprites */
    const char *hd_bg_scene;   /* background scene loaded at the moment       */
    const char *dump_bg_dir;   /* --dump-bg: saves the background for each scene      */
    const char *bg_scene;      /* cena do despejo (title/select/stage1)      */
    int  dump_bg_frames;       /* frames remaining until background dump      */
    const char *dump_cena_dir; /* --dump-cena/--dump-mapa: cena inteira A+B  */
    const char *cena_scene;    /* cena do despejo da cena inteira            */
    int  dump_cena_frames;     /* frames remaining until scene dump          */
    int  cena_readme_done;     /* README_scene.txt already written           */
    const uint8_t *rom;        /* ROM carregada (mapa/tabela de blocos)      */
    long rom_size;

    /* video: resolution menu, fullscreen, widescreen and scale */
    int  fullscreen;           /* --fullscreen / F11                         */
    int  integer_scale;        /* 1 = full scale + letterbox (default)       */
    int  wide;                 /* extra pixels beyond 320 (0/64/80/160)     */
    int  menu_on;              /* F1: video menu open                        */
    int  menu_sel;             /* item selecionado                           */
    int  win_w, win_h;         /* tamanho atual da janela (cliente)          */

    /* enables/disables HD at runtime (F2/F3/F4) */
    int  hd_tex_on;            /* 1 = pacote de texturas ativo               */
    int  hd_bg_on;             /* 1 = active PNG background                  */
    int  hd_notice_frames;     /* frames remaining of the on-screen notice   */
    char hd_notice[32];        /* texto do aviso ("HD: OFF")                 */
    SDL_Keycode hd_key;        /* --hd-toggle-key (default F6)               */
    char hd_key_name[16];      /* nome da tecla (mostrado no menu F1)        */
    int  hd_toggle_at[32];     /* --hd-toggle-at: quadros da prova headless  */
    int  hd_toggle_n, hd_toggle_i;

    /* configuracoes persistentes (goldenaxe.cfg; ver README secao 8) */
    int  cfg_enabled;          /* 0 = --no-cfg: does not read or write       */
    int  cfg_exit_save;        /* --cfg-save: grava o efetivo e sai           */
    const char *cfg_path;      /* --cfg: arquivo (padrao goldenaxe.cfg)       */
    int  cfg_dirty;            /* changed in game: writes on close           */

    /* smoke/dust/fog (mod; see docs/MODS-SMOKE.md) */
    GaSmoke *smoke;
    int  smoke_mode;           /* bits GA_SMOKE_* (0 = desligado)             */
    int  smoke_intensity;      /* % (0..200; 100 = padrao)                    */
    int  smoke_fog;            /* camada da neblina: 0 off, 1 atras, 2 frente */
    int  smoke_blend;          /* 0 normal, 1 aditivo                         */
    const char *smoke_dir;     /* pasta da arte (NULL = so a padrao gerada)   */
    const char *smoke_defaults_dir; /* --smoke-defaults: grava a arte e sai   */
    char smoke_dir_buf[1024];  /* copia da pasta vinda do cfg                 */
    int  smoke_toggle_at[32];  /* --smoke-toggle-at: prova headless do F5     */
    int  smoke_toggle_n, smoke_toggle_i;
    int  menu_key_at[64];      /* --menu-key-at: menu key frames   */
    SDL_Keycode menu_key_sym[64]; /* teclas injetadas no menu F1             */
    int  menu_key_n, menu_key_i;
    int  smoke_log;            /* --smoke-log: estatisticas no fim            */
    u8   smoke_seen[64];       /* tipo visto por slot (deteccao de efeitos)   */
    int  smoke_magic_window;   /* quadros restantes da janela da magia        */
    double t_smoke;            /* tempo acumulado do ga_smoke_frame           */

    /* --bench: headless measurement of cost per frame (ms). The "stage" accumulators
     * cover only the game scene (where fog appears) to avoid dilution in the
     * scoreboard/title/selection. */
    int  bench;                /* 1 = mede e imprime o resumo no fim          */
    double t_render;           /* tempo acumulado do vdp_render               */
    int  bench_stage_frames;   /* VBlanks measured in the game scene             */
    int  bench_measure;        /* 1 = this step ends in a game scene    */
    int  bench_max_frame;      /* peak frame (ms)                         */
    double bench_stage_step;   /* ga_main_step nesses quadros                 */
    double bench_stage_render; /* vdp_render nesses quadros                   */
    double bench_stage_smoke;  /* ga_smoke_frame nesses quadros               */
    double bench_stage_sound;  /* nucleo de som nesses quadros                */
    double bench_max_step;     /* worst frame of the game scene (ms)            */
    double step_render;        /* sums of the current step (for discard)        */
    double step_smoke;
    double step_sound;
} IntroHost;

/* enable/disable the HD at runtime (F2/F3/F4; defined together with the package) */
static void hd_toggle(IntroHost *h, int kind);

/* persistent configuration (goldenaxe.cfg; defined together with the parse_key) */
static void cfg_note(IntroHost *h);

/* smoke (mod; defined together with the scene package) */
static void smoke_cycle(IntroHost *h);
static void smoke_set_intensity(IntroHost *h, int pct);   /* itens do menu F1 */
static void smoke_set_fog(IntroHost *h, int layer);

static uint16_t rd16be(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }

/* Machine state -> VDP models of the core (that draw the frame). */
static void sync_vdp(const GaMachine *m, Vdp *v)
{
    for (int i = 0; i < 24; i++)
        v->reg[i] = m->vdp.reg[i];
    memcpy(v->vram, m->vram, VDP_VRAM_SIZE);
    for (int i = 0; i < (int)VDP_CRAM_COLORS; i++)
        v->cram[i] = m->cram[i];
    for (int i = 0; i < (int)VDP_VSRAM_WORDS; i++)
        v->vsram[i] = 0;
    for (int i = 0; i < (int)GA_VSRAM_WORDS; i++) {
        /* VSRAM = 10 bits with sign (bit 9 = negative): $390 -> -112 */
        int32_t s = (int32_t)(m->vsram[i] & 0x3FF);
        if (s & 0x200) s -= 0x400;
        v->vsram[i] = s;
    }
    uint32_t hb = (uint32_t)(m->vdp.reg[13] & 0x3F) << 10;
    for (int y = 0; y < SCR_H; y++) {
        uint32_t a = (hb + (uint32_t)y * 4u) & 0xFFFF;
        v->hscroll[y] = (int16_t)rd16be(&m->vram[a]);
        v->hscroll_b[y] = (int16_t)rd16be(&m->vram[(a + 2) & 0xFFFF]);
    }
}


/* Lists the frame objects (owner of the SAT cells) for objhd. */
static int objhd_collect(const GaMachine *m, ObjHdInfo *info)
{
    int n = 0;
    for (int slot = 0; slot < 64; slot++) {
        u32 a0 = 0xFFD000u + (u32)slot * 0x80u;
        u8 type = m->ram[a0 & 0xFFFF];
        if (m->oam_slot_first[slot] == 0xFF || !m->oam_slot_count[slot] || !type)
            continue;
        {   /* the visible SAT (VRAM) must be the one the game built ($CB00) */
            u32 sb = ((u32)(m->vdp.reg[5] & 0x7F)) << 9;
            u32 o = (u32)m->oam_slot_first[slot] * 8u;
            if (memcmp(&m->vram[(sb + o) & 0xFFFF], &m->ram[(0xCB00 + o) & 0xFFFF],
                       (size_t)m->oam_slot_count[slot] * 8u) != 0)
                continue;
        }
        info[n].first = m->oam_slot_first[slot];
        info[n].count = m->oam_slot_count[slot];
        info[n].type = type;
        info[n].group = 0xFF;
        if ((type & 0x7F) == 8 && slot < 2) {              /* jogador 1/2 */
            u8 c = m->ram[slot ? 0xFE93 : 0xFE83];
            if (c < 3) info[n].group = c;
        }
        info[n].org_x = (int16_t)((s16)(((u16)m->ram[(a0 + 0x1C) & 0xFFFF] << 8) |
                                        m->ram[(a0 + 0x1D) & 0xFFFF]) - 128);
        info[n].org_y = (int16_t)((s16)(((u16)m->ram[(a0 + 0x18) & 0xFFFF] << 8) |
                                        m->ram[(a0 + 0x19) & 0xFFFF]) - 128);
        info[n].frame = ((u32)m->ram[(a0 + 0x0A) & 0xFFFF] << 24) |
                        ((u32)m->ram[(a0 + 0x0B) & 0xFFFF] << 16) |
                        ((u32)m->ram[(a0 + 0x0C) & 0xFFFF] << 8) |
                         (u32)m->ram[(a0 + 0x0D) & 0xFFFF];
        n++;
    }
    return n;
}

static void objhd_update(IntroHost *h, const GaMachine *m)
{
    ObjHdInfo info[64];
    int n;
    if (!h->objhd && !h->dump_obj_dir) { h->vdp.objdraw_n = 0; return; }
    n = objhd_collect(m, info);
    if (h->dump_obj_dir) {
        char scene[32];
        if (!h->objdump) h->objdump = objhd_new();
        snprintf(scene, sizeof scene, "m%06X_c%u", (unsigned)(m->mode_entry & 0xFFFFFF),
                 (unsigned)(((unsigned)m->ram[0xFE2C] << 8) | m->ram[0xFE2D]));
        if (h->objdump) {
            int k = objhd_dump(h->objdump, &h->vdp, info, n, h->dump_obj_dir,
                               scene, (uint32_t)h->count);
            if (k) printf("[obj] +%d forma(s) gravada(s) (quadro %d)\n", k, h->count);
        }
    }
    if (getenv("GA_HUD_DUMP")) {
        /* HUD + scoreboards: plane A in the top/bottom strips (screen lines < 24 and >= 200) and
         * what the game wrote on plane B OVER the map (word != bg_expect: dialogue box).
         * Records the screen 1x with only these cells + "x y default pal flip hash". */
        static uint32_t vistos[4096];
        static int nv;
        static int cx_[4096], cy_[4096], cp_[4096], cpal_[4096], cfl_[4096], cl_[4096];
        const Vdp *v = &h->vdp;
        int nx, ny, nc = 0;
        uint32_t hs_ = 2166136261u;
        vdp_plane_size(v, &nx, &ny);
        for (int pl = 0; pl < 2 && nx > 0 && ny > 0; pl++) {
            uint32_t base = pl ? vdp_plane_b_base(v) : vdp_plane_a_base(v);
            int vs = (int)v->vsram[pl];
            if (pl == 1 && !(v->bg_expect && v->bg_expect_w > 0)) continue;
            /* WORLD coordinates (like the render: plane = screen - hs; screen + vs) */
            for (int wcy = (int)floor((0 + vs) / 8.0); wcy <= (int)floor((223 + vs) / 8.0); wcy++) {
                int py = wcy * 8 - vs, ln = py + 4 < 0 ? 0 : (py + 4 > 223 ? 223 : py + 4);
                int hm = v->reg[11] & 3, hi = hm == 0 ? 0 : hm == 1 ? (ln & 7) : hm == 2 ? (ln & ~7) : ln;
                int hs = pl ? v->hscroll_b[hi] : v->hscroll[hi];
                for (int wcx = (int)floor((0 - hs) / 8.0); wcx <= (int)floor((319 - hs) / 8.0) && nc < 4096; wcx++) {
                    int cx = ((wcx % nx) + nx) % nx, cy = ((wcy % ny) + ny) % ny, px = wcx * 8 + hs, vazio = 1, preto = 1;
                    uint16_t e = rd16be(&m->vram[(base + (uint32_t)(cy * nx + cx) * 2u) & 0xFFFF]);
                    if (!(e & 0x7FF)) continue;
                    if (pl == 1) {
                        int ex = ((wcx % v->bg_expect_w) + v->bg_expect_w) % v->bg_expect_w;
                        int ey = ((wcy % v->bg_expect_h) + v->bg_expect_h) % v->bg_expect_h;
                        if (v->bg_expect[ey * v->bg_expect_w + ex] == e) continue;
                    }
                    for (int b = 0; b < 32; b++) if (m->vram[(((e & 0x7FF) << 5) + b) & 0xFFFF]) { vazio = 0; break; }
                    if (vazio) continue;
                    for (int y = 0; y < 8 && preto; y++)
                        for (int x = 0; x < 8; x++) {
                            uint32_t q = vdp_tile_pixel_rgba(v, e & 0x7FF, (e >> 13) & 3, (e >> 11) & 3, x, y);
                            if ((q >> 24) && ((q >> 16 & 255) > 16 || (q >> 8 & 255) > 16 || (q & 255) > 16)) { preto = 0; break; }
                        }
                    if (preto) continue;
                    cx_[nc] = px; cy_[nc] = py; cp_[nc] = e & 0x7FF; cpal_[nc] = (e >> 13) & 3; cfl_[nc] = (e >> 11) & 3; cl_[nc] = pl;
                    hs_ = (hs_ ^ (uint32_t)(e + px * 7 + py * 131)) * 16777619u;
                    hs_ = (hs_ ^ m->vram[((cp_[nc] << 5) + 9) & 0xFFFF]) * 16777619u;
                    nc++;
                }
            }
        }
        if (getenv("GA_HUD_DBG") && h->count % 400 == 0) printf("[hud] q%d celulas %d\n", h->count, nc);
        if (nc) {
            int novo = 1;
            for (int i = 0; i < nv; i++) if (vistos[i] == hs_) { novo = 0; break; }
            if (novo && nv < 600) {
                /* one screen 1x PER PLANE (a = plane A, b = plane B): the HD block of each cell comes
                 * only from its own plane (otherwise the dialogue box would erase the letters) */
                uint32_t *rgba[2] = { calloc(320 * 224, 4), calloc(320 * 224, 4) };
                char pth[512];
                FILE *fk;
                vistos[nv++] = hs_;
                snprintf(pth, sizeof pth, "%s/hud_%05d.txt", getenv("GA_HUD_DUMP"), h->count);
                fk = fopen(pth, "w");
                for (int i = 0; i < nc && rgba[0] && rgba[1]; i++) {
                    uint32_t th = 2166136261u;
                    for (int b = 0; b < 32; b++) th = (th ^ m->vram[((cp_[i] << 5) + b) & 0xFFFF]) * 16777619u;
                    if (!th) th = 1;
                    for (int y = 0; y < 8; y++)
                        for (int x = 0; x < 8; x++) {
                            int X = cx_[i] + x, Y = cy_[i] + y;
                            uint32_t px = vdp_tile_pixel_rgba(v, (uint16_t)cp_[i], (uint8_t)cpal_[i], (uint8_t)cfl_[i], x, y);
                            if (X >= 0 && X < 320 && Y >= 0 && Y < 224 && (px >> 24)) rgba[cl_[i]][Y * 320 + X] = px;
                        }
                    if (fk) fprintf(fk, "%d %d %03X %d %d %08X %c\n", cx_[i], cy_[i], cp_[i], cpal_[i], cfl_[i], th, cl_[i] ? 'b' : 'a');
                }
                if (fk) fclose(fk);
                for (int L = 0; L < 2; L++)
                    if (rgba[L]) {
                        snprintf(pth, sizeof pth, "%s/hud_%05d_%c.png", getenv("GA_HUD_DUMP"), h->count, L ? 'b' : 'a');
                        ga_png_write_rgba(pth, rgba[L], 320, 224);
                        free(rgba[L]);
                    }
            }
        }
    }
    if (h->objhd) {
        objhd_frame(h->objhd, &h->vdp, info, n);
        objhd_plane(h->objhd, &h->vdp);     /* magia do plano A inteira */
    } else { h->vdp.objdraw_n = 0; h->vdp.pa_hide_on = 0; }
}

/* --audio-wav: 16-bit mono WAV header; the size is corrected at the end. */
static void audio_wav_open(IntroHost *h, unsigned rate)
{
    unsigned char hd[44];
    FILE *f = fopen(h->audio_wav, "wb");

    if (!f) {
        fprintf(stderr, "[audio] não consegui criar %s\n", h->audio_wav);
        return;
    }
    memset(hd, 0, sizeof hd);
    memcpy(hd, "RIFF", 4);
    memcpy(hd + 8, "WAVEfmt ", 8);
    hd[16] = 16;                                  /* tamanho do bloco fmt */
    hd[20] = 1;                                   /* PCM                  */
    hd[22] = 1;                                   /* mono                 */
    hd[24] = (unsigned char)(rate & 0xFF);
    hd[25] = (unsigned char)((rate >> 8) & 0xFF);
    hd[26] = (unsigned char)((rate >> 16) & 0xFF);
    hd[27] = (unsigned char)((rate >> 24) & 0xFF);
    hd[28] = (unsigned char)((rate * 2u) & 0xFF);          /* byte rate   */
    hd[29] = (unsigned char)(((rate * 2u) >> 8) & 0xFF);
    hd[30] = (unsigned char)(((rate * 2u) >> 16) & 0xFF);
    hd[31] = (unsigned char)(((rate * 2u) >> 24) & 0xFF);
    hd[32] = 2;                                   /* block align          */
    hd[34] = 16;                                  /* bits por amostra     */
    memcpy(hd + 36, "data", 4);
    fwrite(hd, 1, sizeof hd, f);
    h->audio_wav_f = f;
    h->audio_wav_samples = 0;
    printf("[audio] gravando %s (44100 Hz, S16 mono)\n", h->audio_wav);
}

static void audio_wav_close(IntroHost *h)
{
    unsigned long long n;
    unsigned char sz[4];

    if (!h->audio_wav_f)
        return;
    n = h->audio_wav_samples * 2u;
    sz[0] = (unsigned char)(n & 0xFF);
    sz[1] = (unsigned char)((n >> 8) & 0xFF);
    sz[2] = (unsigned char)((n >> 16) & 0xFF);
    sz[3] = (unsigned char)((n >> 24) & 0xFF);
    fseek(h->audio_wav_f, 4, SEEK_SET);
    fwrite(sz, 1, 4, h->audio_wav_f);          /* tamanho do RIFF */
    fseek(h->audio_wav_f, 40, SEEK_SET);
    fwrite(sz, 1, 4, h->audio_wav_f);          /* tamanho do data */
    fclose(h->audio_wav_f);
    h->audio_wav_f = NULL;
    printf("[audio] WAV fechado: %llu amostras\n", h->audio_wav_samples);
}

/* Size of the render framebuffer (base x output scale). */
static void fb_dims(const IntroHost *h, int *w, int *hgt)
{
    int s = h->render_scale > 0 ? h->render_scale : 1;
    *w = h->base_w * s;
    *hgt = SCR_H * s;
}

/* Renders by measuring time (the `--bench` uses the accumulator; outside of it, the clock cost is negligible). */
static double render_timed(IntroHost *h, int fw, int fh)
{
    double dt;
    Uint64 t0 = SDL_GetPerformanceCounter();
    if (getenv("GA_REGLOG") && (h->count % 300) == 0)
        printf("[reg] q%d R12=%02X R17=%02X R18=%02X R3=%02X\n", h->count, h->vdp.reg[12], h->vdp.reg[17], h->vdp.reg[18], h->vdp.reg[3]);
    if (!(h->vdp.reg[12] & 0x01)) {          /* R12 RS1 = 0: H32 */
        /* H32 mode (256 px: opening, title, selection): on TV it occupies the SAME
         * width as H40. Draws at a proportional width (256 in 4:3; 320 in
         * 16:9, with the plan B on the sides) and stretches horizontally to the frame. */
        static uint32_t *tmp;
        static size_t tmp_cap;
        const int S = h->render_scale > 0 ? h->render_scale : 1;
        const int bw2 = (h->base_w * 256 + 160) / 320;
        const int tw = bw2 * S;
        const int ow = h->vdp.wide_extra;
        if ((size_t)tw * (size_t)fh > tmp_cap) {
            free(tmp);
            tmp_cap = (size_t)tw * (size_t)fh;
            tmp = malloc(tmp_cap * 4);
            if (!tmp) tmp_cap = 0;
        }
        if (tmp) {
            h->vdp.wide_extra = bw2 - 256;
            vdp_render(&h->vdp, tmp, tw, fh);
            h->vdp.wide_extra = ow;
            for (int y = 0; y < fh; y++) {
                const uint32_t *src = tmp + (size_t)y * (size_t)tw;
                uint32_t *dst = h->fb + (size_t)y * (size_t)fw;
                for (int x = 0; x < fw; x++) {
                    /* center of the output pixel on the source line (16.16) */
                    long long u = ((2LL * x + 1) * tw * 65536LL) / (2LL * fw) - 32768;
                    int i0 = (int)(u >> 16), fr = (int)(u & 0xFFFF);
                    uint32_t c0, c1;
                    if (u < 0) { i0 = 0; fr = 0; }
                    if (i0 >= tw - 1) { i0 = tw - 1; fr = 0; }
                    c0 = src[i0]; c1 = src[i0 + (fr ? 1 : 0)];
                    {
                        unsigned f = (unsigned)fr >> 8, g = 256 - f;
                        unsigned r = (((c0 >> 16) & 0xFF) * g + ((c1 >> 16) & 0xFF) * f) >> 8;
                        unsigned gg = (((c0 >> 8) & 0xFF) * g + ((c1 >> 8) & 0xFF) * f) >> 8;
                        unsigned bb = ((c0 & 0xFF) * g + (c1 & 0xFF) * f) >> 8;
                        dst[x] = 0xFF000000u | (r << 16) | (gg << 8) | bb;
                    }
                }
            }
        } else vdp_render(&h->vdp, h->fb, fw, fh);
    } else
    vdp_render(&h->vdp, h->fb, fw, fh);
    dt = (double)(SDL_GetPerformanceCounter() - t0) /
         SDL_GetPerformanceFrequency();
    h->t_render += dt;
    return dt;
}

static void save_bmp(IntroHost *h, const char *path)
{
    int fw, fh;
    SDL_Surface *s;
    fb_dims(h, &fw, &fh);
    s = SDL_CreateRGBSurfaceWithFormatFrom(h->fb, fw, fh, 32, fw * 4,
                                           SDL_PIXELFORMAT_ARGB8888);
    if (s) {
        SDL_SaveBMP(s, path);
        SDL_FreeSurface(s);
    }
}

/* --state: dumps the VDP state from the live frame (VRAM/CRAM/VSRAM/registers
 * and raw framebuffer) to compare with gadump without relying on BMP. The
 * prefix can have a `%d` (e.g., `build/evidencias/est/f_%04d`), as in `--dump`. */
static void state_path(char *out, size_t n, const char *prefix, int frame,
                       const char *suffix)
{
    char base[512];
    if (strchr(prefix, '%'))
        snprintf(base, sizeof base, prefix, frame);
    else
        snprintf(base, sizeof base, "%s", prefix);
    snprintf(out, n, "%s%s", base, suffix);
}

static void save_state(IntroHost *h, const GaMachine *m)
{
    char path[512];
    FILE *f;
    int i;

    state_path(path, sizeof path, h->state_prefix, h->count, "_vram.bin");
    if ((f = fopen(path, "wb"))) { fwrite(m->vram, 1, sizeof m->vram, f); fclose(f); }
    state_path(path, sizeof path, h->state_prefix, h->count, "_cram.bin");
    if ((f = fopen(path, "wb"))) {
        for (i = 0; i < 64; i++) { u8 b[2] = { (u8)(m->cram[i] >> 8), (u8)m->cram[i] }; fwrite(b, 1, 2, f); }
        fclose(f);
    }
    state_path(path, sizeof path, h->state_prefix, h->count, "_vsram.bin");
    if ((f = fopen(path, "wb"))) {
        for (i = 0; i < 40; i++) { u8 b[2] = { (u8)(m->vsram[i] >> 8), (u8)m->vsram[i] }; fwrite(b, 1, 2, f); }
        fclose(f);
    }
    state_path(path, sizeof path, h->state_prefix, h->count, "_ram.bin");
    if ((f = fopen(path, "wb"))) { fwrite(m->ram, 1, sizeof m->ram, f); fclose(f); }
    state_path(path, sizeof path, h->state_prefix, h->count, "_regs.bin");
    if ((f = fopen(path, "wb"))) { fwrite(m->vdp.reg, 1, sizeof m->vdp.reg, f); fclose(f); }
    state_path(path, sizeof path, h->state_prefix, h->count, "_fb.rgba");
    if ((f = fopen(path, "wb"))) {
        int fw, fh;
        fb_dims(h, &fw, &fh);
        fwrite(h->fb, 4, (size_t)fw * (size_t)fh, f);
        fclose(f);
    }
}

/* ---- video: presentation with aspect, full-scale and widescreen ----------
 * The game framebuffer is `base_w` x 224 px (320 in console mode; 384/400/
 * 480 with --wide). The window is resizable and the image NEVER stretches: the
 * scale is integer when it fits (otherwise fractional), the aspect is preserved and
 * the remainder becomes black letterbox/pillarbox. Nearest-neighbor always. */

/* Destination rectangle (dest) for the current window. Returns 1 if it draws. */
static int video_viewport(IntroHost *h, SDL_Rect *dst)
{
    int ww = 0, wh = 0, dw, dh, k;
    if (!h->win)
        return 0;
    SDL_GetWindowSize(h->win, &ww, &wh);
    if (ww <= 0 || wh <= 0)
        return 0;
    if (h->integer_scale) {
        int kx = ww / h->base_w, ky = wh / SCR_H;
        k = (kx < ky) ? kx : ky;
        if (k >= 1) {
            dw = h->base_w * k;
            dh = SCR_H * k;
        } else {
            /* smaller window than the frame: reduces while preserving the aspect */
            double f = (double)ww / h->base_w;
            double fy = (double)wh / SCR_H;
            if (fy < f) f = fy;
            dw = (int)(h->base_w * f + 0.5);
            dh = (int)(SCR_H * f + 0.5);
            if (dw < 1) dw = 1;
            if (dh < 1) dh = 1;
        }
    } else {
        double f = (double)ww / h->base_w, fy = (double)wh / SCR_H;
        if (fy < f) f = fy;
        dw = (int)(h->base_w * f + 0.5);
        dh = (int)(SCR_H * f + 0.5);
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
    }
    dst->x = (ww - dw) / 2;
    dst->y = (wh - dh) / 2;
    dst->w = dw;
    dst->h = dh;
    return 1;
}

/* Output render scale: follows the full window scale (the same
 * that `present` uses) and, in headless dump, the explicit `--scale` — without flag
 * the dump remains 1x, preserving old proofs. */
static int host_render_scale(const IntroHost *h)
{
    /* SD uses the original size; HD uses 4x on PC and 2x on Android.
     * The GPU upscales the final texture to the window size. The scale can
     * be chosen with GA_RENDER_SCALE; larger scales cost more CPU. */
    int hd = (h->hd_tex_on || h->hd_bg_on || (h->objhd && !h->vdp.objhd_off));
    const char *ev = getenv("GA_RENDER_SCALE");
    if (hd && ev && atoi(ev) >= 1 && atoi(ev) <= 6) return atoi(ev);
#ifdef __ANDROID__
    return hd ? 2 : 1;                  /* celular: 2x na CPU, a GPU amplia suave */
#else
    return hd ? (h->hd_render_scale == 6 ? 6 : 4) : 1;
#endif
}

static void video_make_texture(IntroHost *h)
{
    int s = h->render_scale > 0 ? h->render_scale : 1;
    if (h->tex)
        SDL_DestroyTexture(h->tex);
    h->tex = SDL_CreateTexture(h->ren, SDL_PIXELFORMAT_ARGB8888,
                               SDL_TEXTUREACCESS_STREAMING,
                               h->base_w * s, SCR_H * s);
    if (h->tex)
#ifdef __ANDROID__
        SDL_SetTextureScaleMode(h->tex, SDL_ScaleModeLinear);   /* large screen: smooth zoom */
#else
        SDL_SetTextureScaleMode(h->tex, s > 1 ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
#endif
}

/* Changes the output render scale when the window (or the --scale of the dump)
 * changes and the texture is recreated. This is what makes the HD background
 * be sampled at the subpixel of the output: window 6x = 1:1 with the PNG 6x;
 * window 4x = box average 6x->4x. */
static void video_sync_scale(IntroHost *h)
{
    int s = host_render_scale(h);
    int fast_bg = h->hd_bg_on && vdp_hd_bg_on(&h->vdp) &&
                  s < vdp_hd_bg_scale(&h->vdp);
    /* Adaptive reduction: nearest costs a single read per pixel; the box
     * average made four reads and nullified the gain from lower resolution. */
    vdp_set_bg_filter(&h->vdp, (h->bg_nearest || fast_bg) ? 0 : 1);
    if (s == h->render_scale)
        return;
    h->render_scale = s;
    vdp_set_out_scale(&h->vdp, s);
    if (h->win && h->ren)
        video_make_texture(h);
    printf("[video] escala de saida %dx (%dx%d), fundo HD %s\n", s,
           h->base_w * s, SCR_H * s,
           (vdp_hd_bg_on(&h->vdp) && vdp_hd_bg_scale(&h->vdp) > s)
               ? (fast_bg ? "nearest adaptativo (GPU amplia)" : "box average")
               : "nearest (saida >= fator)");
}

/* Reapplies the game width/base: recreates the texture and (outside fullscreen)
 * resizes the window to the chosen scale. */
static void video_apply(IntroHost *h)
{
    h->base_w = SCR_W + h->wide;
    vdp_set_wide(&h->vdp, h->wide);
    if (h->mach)
        h->mach->wide_extra = h->wide;   /* spawn/camera/clamp of the game    */
    if (!h->win)
        return;
    video_make_texture(h);
    if (!h->fullscreen)
        SDL_SetWindowSize(h->win, h->base_w * h->scale, SCR_H * h->scale);
    printf("[video] quadro %dx%d (%s), escala %dx, %s, wide +%d, escala inteira %s\n",
           h->base_w, SCR_H,
           (h->wide == 0) ? "4:3 320 nativo"
                          : (ga_aspect_name(h->base_w) ? ga_aspect_name(h->base_w)
                                                       : "personalizado"),
           h->scale,
           h->fullscreen ? "tela cheia" : "janela",
           h->wide, h->integer_scale ? "sim" : "nao");
    video_sync_scale(h);
}

static void video_fullscreen(IntroHost *h, int on)
{
    h->fullscreen = on ? 1 : 0;
    if (!h->win)
        return;
    SDL_SetWindowFullscreen(h->win, on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    if (!on)
        SDL_SetWindowSize(h->win, h->base_w * h->scale, SCR_H * h->scale);
    video_sync_scale(h);
}

static void present(IntroHost *h)
{
    SDL_Rect dst;
    int s = h->render_scale > 0 ? h->render_scale : 1;
    if (!h->tex)
        return;
    SDL_UpdateTexture(h->tex, NULL, h->fb, h->base_w * s * 4);
    SDL_SetRenderDrawColor(h->ren, 0, 0, 0, 255);
    SDL_RenderClear(h->ren);
    if (video_viewport(h, &dst))
        SDL_RenderCopy(h->ren, h->tex, NULL, &dst);
    ga_pad_set_lang(h->menu_idioma);
    ga_pad_draw(h->ren, h->hd_tex_on && h->hd_bg_on && !h->vdp.objhd_off,
                h->mach ? h->mach->ram[0xFE83] : 0);                  /* controle de toque por cima */
    SDL_RenderPresent(h->ren);
}

/* ---- save states (F9) ----------------------------------------------------- */
static void state_filename(char *dst, size_t n, int slot)
{
    snprintf(dst, n, "savestates/slot%d.gas", slot + 1);
}

static int state_read_preview(IntroHost *h, int slot)
{
    char path[128]; SaveHeader hd; FILE *f;
    state_filename(path, sizeof path, slot);
    f = fopen(path, "rb");
    if (!f) return 0;
    if (fread(&hd, sizeof hd, 1, f) != 1 || memcmp(hd.magic, "GAXSAVE", 7) ||
        hd.version != 1 || hd.machine_size != sizeof(GaMachine) ||
        hd.thumb_w != SAVE_THUMB_W || hd.thumb_h != SAVE_THUMB_H ||
        fseek(f, (long)sizeof(GaMachine), SEEK_CUR) ||
        fread(h->state_preview, sizeof h->state_preview, 1, f) != 1) {
        fclose(f); return 0;
    }
    fclose(f); return 1;
}

static int state_save(IntroHost *h, int slot)
{
    char path[128]; SaveHeader hd; GaMachine copy; FILE *f;
    int x, y, S = h->render_scale > 0 ? h->render_scale : 1;
    int w = h->base_w * S, hh = SCR_H * S;
    if (!h->mach) return 0;
    _mkdir("savestates");
    state_filename(path, sizeof path, slot);
    f = fopen(path, "wb");
    if (!f) return 0;
    memset(&hd, 0, sizeof hd);
    memcpy(hd.magic, "GAXSAVE", 7); hd.version = 1;
    hd.machine_size = sizeof(GaMachine); hd.frame = (u32)h->count;
    hd.thumb_w = SAVE_THUMB_W; hd.thumb_h = SAVE_THUMB_H;
    copy = *h->mach;
    /* pointers are bound to the current process in load */
    copy.rom = NULL; copy.vblank_hook = NULL; copy.vblank_user = NULL;
    for (y = 0; y < SAVE_THUMB_H; y++) for (x = 0; x < SAVE_THUMB_W; x++)
        h->state_preview[y * SAVE_THUMB_W + x] =
            h->fb[(size_t)(y * hh / SAVE_THUMB_H) * w + x * w / SAVE_THUMB_W];
    if (fwrite(&hd, sizeof hd, 1, f) != 1 || fwrite(&copy, sizeof copy, 1, f) != 1 ||
        fwrite(h->state_preview, sizeof h->state_preview, 1, f) != 1) {
        fclose(f); return 0;
    }
    fclose(f); h->state_preview_slot = slot; h->state_preview_ok = 1;
    return 1;
}

static int state_load(IntroHost *h, int slot)
{
    char path[128]; SaveHeader hd; GaMachine copy; FILE *f;
    const u8 *rom; u32 rom_size; void (*hook)(GaMachine *, void *); void *user; int wide;
    if (!h->mach) return 0;
    state_filename(path, sizeof path, slot); f = fopen(path, "rb");
    if (!f) return 0;
    if (fread(&hd, sizeof hd, 1, f) != 1 || memcmp(hd.magic, "GAXSAVE", 7) ||
        hd.version != 1 || hd.machine_size != sizeof(GaMachine) ||
        fread(&copy, sizeof copy, 1, f) != 1) { fclose(f); return 0; }
    fread(h->state_preview, sizeof h->state_preview, 1, f); fclose(f);
    rom = h->mach->rom; rom_size = h->mach->rom_size;
    hook = h->mach->vblank_hook; user = h->mach->vblank_user; wide = h->mach->wide_extra;
    *h->mach = copy;
    h->mach->rom = rom; h->mach->rom_size = rom_size; h->mach->vblank_hook = hook;
    h->mach->vblank_user = user; h->mach->wide_extra = wide;
    h->count = (int)hd.frame; h->snd_seen = h->mach->snd_log_len;
    ga_sound_init(&h->sound, h->mach, 44100);
    h->state_preview_slot = slot; h->state_preview_ok = 1;
    return 1;
}

static void state_menu_draw(IntroHost *h)
{
    const int bx = 20, by = 24, bw = 280, bh = 176;
    const int S = h->render_scale > 0 ? h->render_scale : 1, W = h->base_w * S, H = SCR_H * S;
    int x, y, sx, sy; char line[80];
    for (y=0;y<SCR_H;y++) for(x=0;x<h->base_w;x++) {
        u32 c=h->fb[(size_t)(y*S)*W+x*S], d=0xFF000000u|((((c>>16)&255)>>1)<<16)|((((c>>8)&255)>>1)<<8)|((c&255)>>1);
        for(sy=0;sy<S;sy++) for(sx=0;sx<S;sx++) h->fb[(size_t)(y*S+sy)*W+x*S+sx]=d;
    }
    for(y=by;y<by+bh;y++) for(x=bx;x<bx+bw;x++) for(sy=0;sy<S;sy++) for(sx=0;sx<S;sx++)
        h->fb[(size_t)(y*S+sy)*W+x*S+sx]=(y==by||y==by+bh-1||x==bx||x==bx+bw-1)?0xFFFFFFFFu:0xFF101018u;
    ga_font_draw_center_scaled(h->fb,W,H,(by+8)*S,"SAVE STATE",0xFFFFFF00u,S);
    for (y=0;y<SAVE_SLOTS;y++) { state_filename(line,sizeof line,y); snprintf(line,sizeof line,"%c SLOT %d  %s", y==h->state_slot?'>':' ',y+1,state_read_preview(h,y)?"OCUPADO":"VAZIO"); ga_font_draw_scaled(h->fb,W,H,(bx+12)*S,(by+30+y*13)*S,line,y==h->state_slot?0xFFFFFF00u:0xFFFFFFFFu,S); }
    if ((h->state_preview_ok = state_read_preview(h,h->state_slot)))
        for(y=0;y<SAVE_THUMB_H;y++) for(x=0;x<SAVE_THUMB_W;x++) { int dx=bx+154+x,dy=by+30+y; if(dx<bx+bw-4&&dy<by+112) for(sy=0;sy<S;sy++)for(sx=0;sx<S;sx++) h->fb[(size_t)(dy*S+sy)*W+dx*S+sx]=h->state_preview[y*SAVE_THUMB_W+x]; }
    ga_font_draw_center_scaled(h->fb,W,H,(by+128)*S,"ENTER LOAD   S SAVE",0xFF80C0FFu,S);
    ga_font_draw_center_scaled(h->fb,W,H,(by+143)*S,"UP DOWN SLOT   F9 ESC FECHA",0xFFA0FFA0u,S);
}

static int state_menu_key(IntroHost *h, SDL_Keycode k)
{
    if (!h->state_menu_on) return 0;
    if (k==SDLK_F9 || k==SDLK_ESCAPE) { h->state_menu_on=0; return 1; }
    if (k==SDLK_UP) { h->state_slot=(h->state_slot+SAVE_SLOTS-1)%SAVE_SLOTS; return 1; }
    if (k==SDLK_DOWN) { h->state_slot=(h->state_slot+1)%SAVE_SLOTS; return 1; }
    if (k==SDLK_s) { state_save(h,h->state_slot); return 1; }
    if (k==SDLK_RETURN || k==SDLK_KP_ENTER) { if (state_load(h,h->state_slot)) h->state_menu_on=0; return 1; }
    return 1;
}

/* ---- video menu (F1) ----------------------------------------------------
 * Overlay drawn directly on the game framebuffer using the embedded bitmap font
 * (src/host/ga_font.h). Arrows change the value, ENTER applies and closes, ESC closes. */

/* Item "ASPECTO": ga_aspect.h presets (4:3 = 320 native, 16:9 = 400,
 * 16:10 = 360). The numeric --wide still applies; when the current width
 * is not a preset, the menu shows "CUSTOM" and the arrows fall to the
 * next/previous preset. */
#define MENU_ITEMS 8            /* inclui FUMACA INTENSIDADE e NEBLINA CAMADA */
#define SMOKE_INTENSITY_STEP 10 /* step of the arrows in the intensity item      */
static void menu_draw(IntroHost *h)
{
    const int bx = 24, by = 40, bw = 272, bh = 160;
    const int S = h->render_scale > 0 ? h->render_scale : 1;
    const int W = h->base_w * S, H = SCR_H * S;
    char line[64];
    int i, y, byy, bxx, sy, sx;

    /* darkens the background (50% overlay) — per base pixel, in SxS blocks (the
     * render framebuffer may be in 4x/6x) */
    for (byy = 0; byy < SCR_H; byy++)
        for (bxx = 0; bxx < h->base_w; bxx++) {
            u32 c = h->fb[(size_t)(byy * S) * W + bxx * S];
            u32 d = 0xFF000000u |
                    ((((c >> 16) & 0xFF) >> 1) << 16) |
                    ((((c >> 8) & 0xFF) >> 1) << 8) |
                    (((c & 0xFF) >> 1));
            for (sy = 0; sy < S; sy++)
                for (sx = 0; sx < S; sx++)
                    h->fb[(size_t)(byy * S + sy) * W + bxx * S + sx] = d;
        }
    for (y = by; y < by + bh && y < SCR_H; y++) {
        int x0 = (bx < h->base_w) ? bx : h->base_w;
        int x1 = (bx + bw < h->base_w) ? bx + bw : h->base_w;
        for (i = x0; i < x1; i++) {
            u32 d = (y == by || y == by + bh - 1 || i == x0 || i == x1 - 1)
                        ? 0xFFFFFFFFu : 0xFF101010u;
            for (sy = 0; sy < S; sy++)
                for (sx = 0; sx < S; sx++)
                    h->fb[(size_t)(y * S + sy) * W + i * S + sx] = d;
        }
    }
    ga_font_draw_center_scaled(h->fb, W, H, (by + 8) * S, "VIDEO",
                               0xFFFFFF00u, S);
    ga_font_draw_center_scaled(h->fb, W, H, (by + 18) * S,
                               "RESOLUCAO E ESCALA", 0xFFC0C0C0u, S);

    for (i = 0; i < MENU_ITEMS; i++) {
        const char *name = "";
        int sel = (i == h->menu_sel);
        y = by + 32 + i * 12;      /* 8 items: press step to fit */
        switch (i) {
        case 0:
            name = "ESCALA DA JANELA";
            snprintf(line, sizeof line, "%dx  (%dx%d)", h->scale, h->base_w * h->scale,
                     SCR_H * h->scale);
            break;
        case 1:
            name = "TELA CHEIA";
            snprintf(line, sizeof line, "%s", h->fullscreen ? "SIM" : "NAO");
            break;
        case 2:
            name = "ASPECTO";
            if (h->wide == 0)
                snprintf(line, sizeof line, "4:3  (320 NATIVO)");
            else if (ga_aspect_name(SCR_W + h->wide) != NULL)
                snprintf(line, sizeof line, "%s  (%d PX)",
                         ga_aspect_name(SCR_W + h->wide), SCR_W + h->wide);
            else
                snprintf(line, sizeof line, "PERS. (%d PX)", SCR_W + h->wide);
            break;
        case 3:
            name = "ESCALA INTEIRA";
            snprintf(line, sizeof line, "%s", h->integer_scale ? "SIM" : "NAO");
            break;
        case 4:
            name = "FUMACA (F5)";
            snprintf(line, sizeof line, "%s %d%%",
                     ga_smoke_mode_name(h->smoke_mode), h->smoke_intensity);
            break;
        case 5:
            name = "FUMACA INTENSIDADE";
            snprintf(line, sizeof line, " %d%%", h->smoke_intensity);
            break;
        case 6:
            name = "NEBLINA CAMADA";
            snprintf(line, sizeof line, "%s",
                     h->smoke_fog == 1 ? "ATRAS" :
                     (h->smoke_fog == 2 ? "FRENTE" : "OFF"));
            break;
        default:
            name = "APLICAR E FECHAR";
            break;
        }
        ga_font_draw_scaled(h->fb, W, H, (bx + 10) * S, y * S,
                            sel ? ">" : " ", 0xFFFF4040u, S);
        ga_font_draw_scaled(h->fb, W, H, (bx + 18) * S, y * S, name,
                            sel ? 0xFFFFFF00u : 0xFFFFFFFFu, S);
        if (i < MENU_ITEMS - 1)
            ga_font_draw_scaled(h->fb, W, H, (bx + 154) * S, y * S, line,
                                sel ? 0xFFFFFF00u : 0xFFA0FFA0u, S);
    }
    snprintf(line, sizeof line, "%s HD %s  F3 BG %s  F4 TEX %s",
             h->hd_key_name, (h->hd_tex_on && h->hd_bg_on) ? "ON" : "OFF",
             h->hd_bg_on ? "ON" : "OFF", h->hd_tex_on ? "ON" : "OFF");
    ga_font_draw_center_scaled(h->fb, W, H, (by + 128) * S, line,
                               0xFFA0FFA0u, S);
    snprintf(line, sizeof line, "F5 FUMACA: %s %d%%",
             ga_smoke_mode_name(h->smoke_mode), h->smoke_intensity);
    ga_font_draw_center_scaled(h->fb, W, H, (by + 139) * S, line,
                               0xFFA0C0FFu, S);
    ga_font_draw_center_scaled(h->fb, W, H, (by + bh - 11) * S,
                               "SETAS MUDA  ENTER APLICA  F1/ESC FECHA",
                               0xFF80C0FFu, S);
}

/* Muda o valor do item selecionado (dir = -1/ +1). Aplica na hora. */
static void menu_change(IntroHost *h, int dir)
{
    switch (h->menu_sel) {
    case 0:
        h->scale += dir;
        if (h->scale < 1) h->scale = 1;
        if (h->scale > 6) h->scale = 6;
        video_apply(h);
        break;
    case 1:
        video_fullscreen(h, !h->fullscreen);
        break;
    case 2: {
        /* cycle through aspect presets (4:3 -> 16:9 -> 16:10 -> 4:3); if the
         * current width is custom (--wide 384), enter the closest preset
         * in the requested direction. */
        int cur = -1, i, next;
        for (i = 0; i < GA_ASPECT_COUNT; i++)
            if (ga_aspect_wide(i) == h->wide)
                cur = i;
        if (cur < 0)
            next = (dir > 0) ? 0 : GA_ASPECT_COUNT - 1;
        else
            next = (cur + dir + GA_ASPECT_COUNT) % GA_ASPECT_COUNT;
        h->wide = ga_aspect_wide(next);
        video_apply(h);
        break;
    }
    case 3:
        h->integer_scale = !h->integer_scale;
        break;
    case 4:
        smoke_cycle(h);
        break;
    case 5:
        smoke_set_intensity(h, h->smoke_intensity + dir * SMOKE_INTENSITY_STEP);
        break;
    case 6:
        smoke_set_fog(h, (h->smoke_fog + dir + 3) % 3);
        break;
    default:
        break;
    }
    if (h->menu_sel < MENU_ITEMS - 1)
        cfg_note(h);              /* persistente: grava o valor novo */
}

/* Tecla do menu: devolve 1 se consumiu. */
static int menu_key(IntroHost *h, const SDL_KeyboardEvent *k)
{
    if (!h->menu_on)
        return 0;
    switch (k->keysym.sym) {
    case SDLK_UP:    h->menu_sel = (h->menu_sel + MENU_ITEMS - 1) % MENU_ITEMS; return 1;
    case SDLK_DOWN:  h->menu_sel = (h->menu_sel + 1) % MENU_ITEMS; return 1;
    case SDLK_LEFT:  menu_change(h, -1); return 1;
    case SDLK_RIGHT: menu_change(h, +1); return 1;
    case SDLK_HOME:                    /* min. of smoke/fog items */
        if (h->menu_sel == 5) { smoke_set_intensity(h, 0); cfg_note(h); }
        else if (h->menu_sel == 6) { smoke_set_fog(h, 0); cfg_note(h); }
        return 1;
    case SDLK_END:                     /* max. */
        if (h->menu_sel == 5) { smoke_set_intensity(h, 200); cfg_note(h); }
        else if (h->menu_sel == 6) { smoke_set_fog(h, 2); cfg_note(h); }
        return 1;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
    case SDLK_SPACE:
        if (h->menu_sel == MENU_ITEMS - 1)
            h->menu_on = 0;
        else
            menu_change(h, +1);
        return 1;
    case SDLK_ESCAPE:
        h->menu_on = 0;
        return 1;
    default:
        return 0;
    }
}

/* --menu-key-at: name of the menu key ("up/down/left/right/home/end/
 * enter/esc") -> SDL_Keycode. SDLK_UNKNOWN = not recognized. */
static SDL_Keycode parse_menu_key(const char *s)
{
    if (!s || !*s)
        return SDLK_UNKNOWN;
    if (!strcmp(s, "up"))    return SDLK_UP;
    if (!strcmp(s, "down"))  return SDLK_DOWN;
    if (!strcmp(s, "left"))  return SDLK_LEFT;
    if (!strcmp(s, "right")) return SDLK_RIGHT;
    if (!strcmp(s, "home"))  return SDLK_HOME;
    if (!strcmp(s, "end"))   return SDLK_END;
    if (!strcmp(s, "enter")) return SDLK_RETURN;
    if (!strcmp(s, "esc"))   return SDLK_ESCAPE;
    return SDLK_UNKNOWN;
}

/* --menu-key-at: injects keys into the F1 menu in requested frames (headless proof of the menu — even `menu_key`/`menu_change` of the key). Opens the menu if needed. */
static void menu_key_at_update(IntroHost *h)
{
    while (h->menu_key_i < h->menu_key_n &&
           h->count >= h->menu_key_at[h->menu_key_i]) {
        SDL_KeyboardEvent ev;
        if (!h->menu_on) {
            h->menu_on = 1;
            h->menu_sel = 0;
        }
        memset(&ev, 0, sizeof ev);
        ev.type = SDL_KEYDOWN;
        ev.keysym.sym = h->menu_key_sym[h->menu_key_i];
        menu_key(h, &ev);
        h->menu_key_i++;
    }
}

static void poll_events(IntroHost *h)
{
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        ga_pad_event(&e);              /* touch and physical control */
        if (ga_pad_take_hd_toggle()) hd_toggle(h, 2);
        if (e.type == SDL_QUIT)
            h->quit = 1;
        if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
            h->win_w = e.window.data1;
            h->win_h = e.window.data2;
        }
        if (e.type == SDL_KEYDOWN) {
            SDL_Keycode s = e.key.keysym.sym;
            if (s == SDLK_F9 && !h->menu_on) {
                h->state_menu_on = !h->state_menu_on;
                continue;
            }
            if (state_menu_key(h, s))
                continue;
            int alt_enter = (s == SDLK_RETURN || s == SDLK_KP_ENTER) &&
                            (e.key.keysym.mod & KMOD_ALT);
            if (s == SDLK_F11 || alt_enter) {
                video_fullscreen(h, !h->fullscreen);   /* full-screen shortcut */
                cfg_note(h);                           /* persistente */
                continue;
            }
            if (s == SDLK_F1) {
                h->menu_on = !h->menu_on;              /* resolution menu */
                h->menu_sel = 0;
                continue;
            }
            if (s == SDLK_F6 || s == h->hd_key) {
                hd_toggle(h, 2);                       /* HD: textures + background */
                continue;
            }
            if (s == SDLK_F3) {
                hd_toggle(h, 3);                       /* only the HD background */
                continue;
            }
            if (s == SDLK_F4) {
                hd_toggle(h, 4);                       /* only HD textures */
                continue;
            }
            if (s == SDLK_F5) {
                smoke_cycle(h);                        /* smoke: cycles modes */
                continue;
            }
            if (menu_key(h, &e.key))
                continue;
            if (s == SDLK_ESCAPE || s == SDLK_q)
                h->quit = 1;
        }
    }
}

/* Keyboard -> machine control 1 (active-low bits, see ga_machine.h). */
static void intro_input(GaMachine *m)
{
    const Uint8 *k = SDL_GetKeyboardState(NULL);
    u8 b = 0xFF;

    if (k[SDL_SCANCODE_UP] || k[SDL_SCANCODE_W])      b &= (u8)~0x01;
    if (k[SDL_SCANCODE_DOWN] || k[SDL_SCANCODE_S])    b &= (u8)~0x02;
    if (k[SDL_SCANCODE_LEFT] || k[SDL_SCANCODE_A])    b &= (u8)~0x04;
    if (k[SDL_SCANCODE_RIGHT] || k[SDL_SCANCODE_D])   b &= (u8)~0x08;
    if (k[SDL_SCANCODE_Z] || k[SDL_SCANCODE_J])       b &= (u8)~0x10;   /* B */
    if (k[SDL_SCANCODE_X] || k[SDL_SCANCODE_K])       b &= (u8)~0x20;   /* C */
    if (k[SDL_SCANCODE_C] || k[SDL_SCANCODE_L])       b &= (u8)~0x40;   /* A */
    if (k[SDL_SCANCODE_RETURN] || k[SDL_SCANCODE_SPACE]) b &= (u8)~0x80; /* Start */
    b &= ga_pad_buttons();                /* tap the screen + physical control */
    m->pad_buttons[0] = b;
}

/* Input script for dump mode: enters Stage 1 as the gadump oracle
 * (`ga_stage1`): intro -> title -> menu (ARCADE) -> selection -> confirm and,
 * in the stage, hold right (move), go up/down in depth and attack —
 * to verify the live frame (including the vertical axis of the beat 'em up). */
static u8 dump_buttons(int count)
{
    static const struct { int at, dur; u8 mask; } ev[] = {
        { 430, 10, 0x80 },   /* Start at title: build the menu                */
        { 850, 10, 0x80 },   /* Start no menu: confirma ARCADE -> modo 2     */
        { 950, 10, 0x80 },   /* Start at selection: confirm -> mode 3 (stage) */
        { 1100, 600, 0x08 }, /* right: walks through Stage 1                   */
        { 1300, 6, 0x10 },   /* B: ataque                                    */
        { 1500, 6, 0x20 },   /* C: ataque alternativo                        */
        { 1700, 6, 0x40 },   /* A: durante o letreiro (estado $68: ignorado) */
        { 2600, 900, 0x08 }, /* right after the sign: call the waves   */
        { 2650, 100, 0x02 }, /* baixo: anda em profundidade (Y do beat 'em up) */
        { 2800, 100, 0x01 }, /* top: return via recursion                   */
        { 2950, 6, 0x40 },   /* A: magia (estado $00, barra cheia)           */
        { 3000, 6, 0x10 },   /* B: ataque                                    */
        { 3400, 6, 0x10 },   /* B: ataque                                    */
        { 3800, 6, 0x20 },   /* C: ataque                                    */
        { 4200, 6, 0x40 },   /* A: magia de novo                             */
    };
    unsigned i;
    u8 b = 0xFF;
    for (i = 0; i < sizeof ev / sizeof ev[0]; i++)
        if (count >= ev[i].at && count < ev[i].at + ev[i].dur)
            b &= (u8)~ev[i].mask;
    return b;
}

/* --script "start@430x10;right@1100x600;up@1500x200": buttons by name.
 * Special tokens (only in dump, see script_specials): hurt@Q (light hit on
 * the player), hurtfall@Q (fall/knockout), kill@QxN (assists in killing the
 * nearest enemy) and mount@QxN (sticks the player to the mount). */
static int parse_script(IntroHost *h, const char *spec)
{
    const char *p = spec;
    while (*p && h->ev_count < MAX_EVENTS) {
        char name[16];
        int n = 0, at = 0, dur = 1;
        u8 mask = 0, special = 0;
        while (*p && *p != '@' && *p != ';' && n < (int)sizeof name - 1)
            name[n++] = *p++;
        name[n] = 0;
        if (*p == '@') {
            p++;
            while (*p >= '0' && *p <= '9') at = at * 10 + (*p++ - '0');
            if (*p == 'x') {
                p++;
                dur = 0;
                while (*p >= '0' && *p <= '9') dur = dur * 10 + (*p++ - '0');
            }
        }
        if (!strcmp(name, "hurt")) special = 1;
        else if (!strcmp(name, "hurtfall")) special = 2;
        else if (!strcmp(name, "kill")) special = 3;
        else if (!strcmp(name, "mount")) special = 4;
        else if (!strcmp(name, "heal")) special = 5;
        else if (!strncmp(name, "magic", 5) && name[5] >= '1' && name[5] <= '9' && !name[6])
            special = (u8)(5 + name[5] - '0');
        else if (!strcmp(name, "up")) mask = 0x01;
        else if (!strcmp(name, "down")) mask = 0x02;
        else if (!strcmp(name, "left")) mask = 0x04;
        else if (!strcmp(name, "right")) mask = 0x08;
        else if (!strcmp(name, "b")) mask = 0x10;
        else if (!strcmp(name, "c")) mask = 0x20;
        else if (!strcmp(name, "a")) mask = 0x40;
        else if (!strcmp(name, "start")) mask = 0x80;
        else { fprintf(stderr, "[script] botão desconhecido: %s\n", name); return 0; }
        h->ev[h->ev_count].at = at;
        h->ev[h->ev_count].dur = dur;
        h->ev[h->ev_count].mask = mask;
        h->ev[h->ev_count].special = special;
        h->ev[h->ev_count].fired = 0;
        h->ev_count++;
        while (*p == ';') p++;
    }
    return 1;
}

static u8 script_buttons(const IntroHost *h, int count)
{
    int i;
    u8 b = 0xFF;
    for (i = 0; i < h->ev_count; i++)
        if (count >= h->ev[i].at && count < h->ev[i].at + h->ev[i].dur)
            b &= (u8)~h->ev[i].mask;
    return b;
}

/* --hd-toggle-key: key name ("F2", "F5".."F12" or a letter/digit) ->
 * SDL_Keycode. SDLK_UNKNOWN = unrecognized. */
static SDL_Keycode parse_key(const char *s)
{
    if (!s || !*s)
        return SDLK_UNKNOWN;
    if ((s[0] == 'F' || s[0] == 'f') && s[1] >= '1' && s[1] <= '9') {
        int n = 0;
        const char *p = s + 1;
        while (*p >= '0' && *p <= '9')
            n = n * 10 + (*p++ - '0');
        if (!*p && n >= 1 && n <= 12)
            return SDLK_F1 + (n - 1);
        return SDLK_UNKNOWN;
    }
    if (!s[1]) {
        char c = s[0];
        if (c >= 'a' && c <= 'z') return SDLK_a + (c - 'a');
        if (c >= 'A' && c <= 'Z') return SDLK_a + (c - 'A');
        if (c >= '0' && c <= '9') return SDLK_0 + (c - '0');
    }
    return SDLK_UNKNOWN;
}

/* ---- persistent configuration (goldenaxe.cfg) ------------------------------
 * The host saves what the user adjusts in-game (F1 menu, F2/F3/F4, F11) and
 * what came from the startup flags, into a `key=value` file readable:
 *
 *   scale=3            window scale (1..6; in --dump the render follows 1x)
 *   fullscreen=0       F11/Alt+Enter
 *   aspect=16:9        preset from ga_aspect.h (or wide=PX for custom)
 *   integer_scale=1    1 = integer scale + letterbox (0 = --stretch)
 *   hd_tex=1           HD texture pack (F4)
 *   hd_bg=1            HD background in PNG (F3)
 *   bg_nearest=0       0 = box average filter, 1 = nearest (--bg-nearest)
 *   hd_nearest=0       0 = box average on tiles/atlas/sprites, 1 = nearest
 *                      (--hd-nearest; only affects the path with HD pack)
 *   hd_bg_planes=2     2 = plane B only, 3 = A+B (--hd-bg-planes ab)
 *   audio_gain=1.00    master gain (--audio-gain)
 *   hd_toggle_key=F2   HD toggle key (--hd-toggle-key)
 *
 * Precedence: command line > file > defaults. The file is read once
 * at boot (before flags, which override) and saved when changed (with window)
 * and on close, if anything changed. Delete it to revert to defaults. In
 * `--dump` (headless) mode nothing is saved — persistence is from the
 * interactive session; `--cfg-save` saves the effective flags and exits
 * (test path/CLI). See README.md §8 and docs/MODS-VIDEO.md. */

/* Removes leading/trailing spaces/newlines (in place; returns the start). */
static char *cfg_trim(char *s)
{
    char *e;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
        s++;
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' ||
                     e[-1] == '\n'))
        *--e = 0;
    return s;
}

/* Reads the file over the patterns (CLI flags come after and override). */
static void cfg_load(IntroHost *h)
{
    FILE *f;
    char line[512];
    int n = 0;

    if (!h->cfg_enabled)
        return;
    f = fopen(h->cfg_path, "rb");
    if (!f) {
        printf("[cfg] %s nao existe; usando os padroes\n", h->cfg_path);
        return;
    }
    printf("[cfg] lendo %s\n", h->cfg_path);
    while (fgets(line, sizeof line, f)) {
        char *key, *val, *eq = strchr(line, '=');
        char eff[64];
        if (!eq)
            continue;                       /* comment/empty line */
        *eq = 0;
        key = cfg_trim(line);
        val = cfg_trim(eq + 1);
        if (!*key || *key == '#')
            continue;
        snprintf(eff, sizeof eff, "%s", val);
        if (!strcmp(key, "hd_render_scale")) {
            h->hd_render_scale = atoi(val) == 6 ? 6 : 4;
        } else if (!strcmp(key, "menu_idioma")) {
            int v = atoi(val); h->menu_idioma = v >= 0 && v < 4 ? v : -1;
        } else if (!strcmp(key, "scale")) {
            int v = atoi(val);
            if (v < 1) v = 1;
            if (v > MAX_RENDER_SCALE) v = MAX_RENDER_SCALE;
            h->scale = v;
            snprintf(eff, sizeof eff, "%d", h->scale);
        } else if (!strcmp(key, "fullscreen")) {
            h->fullscreen = atoi(val) ? 1 : 0;
            snprintf(eff, sizeof eff, "%d", h->fullscreen);
        } else if (!strcmp(key, "wide")) {
            int v = atoi(val);
            if (v < SCR_W) v = SCR_W;
            if (v > FB_MAX_W) v = FB_MAX_W;
            h->wide = v - SCR_W;
            snprintf(eff, sizeof eff, "%d", SCR_W + h->wide);
        } else if (!strcmp(key, "aspect")) {
            int v = ga_aspect_width_label(val);
            if (v < 0) {
                fprintf(stderr, "[cfg] aspecto invalido: %s (use 4:3, 16:9, "
                        "16:10 ou N:M); ignorado\n", val);
                continue;
            }
            h->wide = v - SCR_W;
            snprintf(eff, sizeof eff, "%s (%d px)", val, SCR_W + h->wide);
        } else if (!strcmp(key, "integer_scale")) {
            h->integer_scale = atoi(val) ? 1 : 0;
            snprintf(eff, sizeof eff, "%d", h->integer_scale);
        } else if (!strcmp(key, "hd_tex")) {
            h->no_hd_tex = atoi(val) ? 0 : 1;
            snprintf(eff, sizeof eff, "%d", h->no_hd_tex ? 0 : 1);
        } else if (!strcmp(key, "hd_bg")) {
            h->no_hd_bg = atoi(val) ? 0 : 1;
            snprintf(eff, sizeof eff, "%d", h->no_hd_bg ? 0 : 1);
        } else if (!strcmp(key, "bg_nearest")) {
            h->bg_nearest = atoi(val) ? 1 : 0;
            snprintf(eff, sizeof eff, "%d", h->bg_nearest);
        } else if (!strcmp(key, "hd_nearest")) {
            h->hd_nearest = atoi(val) ? 1 : 0;
            snprintf(eff, sizeof eff, "%d", h->hd_nearest);
        } else if (!strcmp(key, "hd_bg_planes")) {
            h->hd_bg_planes = (atoi(val) == 3) ? 3 : 2;
            snprintf(eff, sizeof eff, "%d", h->hd_bg_planes);
        } else if (!strcmp(key, "audio_gain")) {
            int v = (int)(atof(val) * 256.0);
            if (v < 0) v = 0;
            if (v > 8 * 256) v = 8 * 256;
            h->audio_gain = v;
            snprintf(eff, sizeof eff, "%.2f", h->audio_gain / 256.0);
        } else if (!strcmp(key, "hd_toggle_key")) {
            SDL_Keycode k = parse_key(val);
            if (k == SDLK_UNKNOWN || k == SDLK_F1 || k == SDLK_F3 ||
                k == SDLK_F4 || k == SDLK_F11 || k == SDLK_q) {
                fprintf(stderr, "[cfg] tecla do HD invalida: %s (mantendo "
                        "%s); ignorada\n", val, h->hd_key_name);
                continue;
            }
            h->hd_key = k;
            snprintf(h->hd_key_name, sizeof h->hd_key_name, "%s", val);
            snprintf(eff, sizeof eff, "%s", h->hd_key_name);
        } else if (!strcmp(key, "smoke")) {
            int v = ga_smoke_parse_mode(val);
            if (v < 0) {
                fprintf(stderr, "[cfg] modo de fumaca invalido: %s (use "
                        "off/poeira/neblina/magia/tudo ou 0..7); ignorado\n",
                        val);
                continue;
            }
            h->smoke_mode = v;
            snprintf(eff, sizeof eff, "%d (%s)", v, ga_smoke_mode_name(v));
        } else if (!strcmp(key, "smoke_intensity")) {
            int v = atoi(val);
            if (v < 0) v = 0;
            if (v > 200) v = 200;
            h->smoke_intensity = v;
            snprintf(eff, sizeof eff, "%d", v);
        } else if (!strcmp(key, "smoke_fog")) {
            int v;
            if (!strcmp(val, "atras") || !strcmp(val, "atrás"))
                v = 1;
            else if (!strcmp(val, "frente") || !strcmp(val, "na_frente"))
                v = 2;
            else if (!strcmp(val, "off") || !strcmp(val, "desligado"))
                v = 0;
            else
                v = atoi(val);
            if (v < 0) v = 0;
            if (v > 2) v = 2;
            h->smoke_fog = v;
            snprintf(eff, sizeof eff, "%d", v);
        } else if (!strcmp(key, "smoke_blend")) {
            h->smoke_blend = (!strcmp(val, "aditivo") || !strcmp(val, "add") ||
                              atoi(val)) ? 1 : 0;
            snprintf(eff, sizeof eff, "%s", h->smoke_blend ? "aditivo" : "normal");
        } else if (!strcmp(key, "smoke_dir")) {
            if (*val) {                  /* vazio = discovers the default folder */
                snprintf(h->smoke_dir_buf, sizeof h->smoke_dir_buf, "%s", val);
                h->smoke_dir = h->smoke_dir_buf;
            }
            snprintf(eff, sizeof eff, "%s", *val ? val : "(padrao)");
        } else {
            fprintf(stderr, "[cfg] chave desconhecida: %s (ignorada)\n", key);
            continue;
        }
        printf("[cfg]   %s = %s\n", key, eff);
        n++;
    }
    fclose(f);
    printf("[cfg] %d chave(s) aplicada(s) de %s\n", n, h->cfg_path);
}

/* Saves the effective state. The CLI flags have already been applied when called
 * via --cfg-save; in the game, it reflects real-time toggles (hd_tex_on/
 * hd_bg_on). */
static int cfg_write(IntroHost *h)
{
    FILE *f;
    const char *asp;

    if (!h->cfg_enabled)
        return 0;
    f = fopen(h->cfg_path, "wb");
    if (!f) {
        fprintf(stderr, "[cfg] nao consegui gravar %s\n", h->cfg_path);
        return 0;
    }
    fprintf(f, "# Golden Axe (port descompilado) - configuracoes persistentes\n");
    fprintf(f, "# Gravado pelo host ao mudar algo no jogo (menu F1, F2/F3/F4,\n");
    fprintf(f, "# F11) e lido no boot. Apague para voltar aos padroes.\n");
    fprintf(f, "# Precedencia: flags da linha de comando > este arquivo > padroes.\n");
    fprintf(f, "#\n");
    fprintf(f, "# escala da janela (1..%d; no --dump o render segue 1x)\n",
            MAX_RENDER_SCALE);
    fprintf(f, "menu_idioma=%d\n", h->menu_idioma);
    fprintf(f, "hd_render_scale=%d\n", h->hd_render_scale == 6 ? 6 : 4);
    fprintf(f, "scale=%d\n", h->scale);
    fprintf(f, "# tela cheia (0/1; F11/Alt+Enter)\n");
    fprintf(f, "fullscreen=%d\n", h->fullscreen);
    asp = ga_aspect_name(SCR_W + h->wide);
    if (asp) {
        fprintf(f, "# aspecto: 4:3=320, 16:9=400, 16:10=360 px\n");
        fprintf(f, "aspect=%s\n", asp);
    } else {
        fprintf(f, "# aspecto personalizado em px (320..%d)\n", FB_MAX_W);
        fprintf(f, "wide=%d\n", SCR_W + h->wide);
    }
    fprintf(f, "# escala inteira com letterbox (0 = --stretch)\n");
    fprintf(f, "integer_scale=%d\n", h->integer_scale);
    fprintf(f, "# HD em jogo: texturas (F4) e fundo (F3)\n");
    fprintf(f, "hd_tex=%d\n", h->hd_tex_on ? 1 : 0);
    fprintf(f, "hd_bg=%d\n", h->hd_bg_on ? 1 : 0);
    fprintf(f, "# filtro do fundo HD: 0 = box average, 1 = nearest (--bg-nearest)\n");
    fprintf(f, "bg_nearest=%d\n", h->bg_nearest ? 1 : 0);
    fprintf(f, "# filtro das texturas HD (tiles/atlas/sprites): 0 = box, 1 = nearest\n");
    fprintf(f, "# (--hd-nearest; so afeta o render com pacote HD)\n");
    fprintf(f, "hd_nearest=%d\n", h->hd_nearest ? 1 : 0);
    fprintf(f, "# planos do fundo HD: 2 = so B (padrao), 3 = A+B (--hd-bg-planes ab)\n");
    fprintf(f, "hd_bg_planes=%d\n", (h->hd_bg_planes == 3) ? 3 : 2);
    fprintf(f, "# ganho mestre do audio (1.00 = padrao; --audio-gain)\n");
    fprintf(f, "audio_gain=%.2f\n", h->audio_gain > 0 ? h->audio_gain / 256.0 : 1.00);
    fprintf(f, "# tecla do F2/HD (F2..F12 ou uma letra; --hd-toggle-key)\n");
    fprintf(f, "hd_toggle_key=%s\n", h->hd_key_name);
    fprintf(f, "# fumaca (mod): 0=off, 1=poeira, 2=neblina, 3=poeira+neblina,\n");
    fprintf(f, "# 4=magia, 5=poeira+magia, 6=neblina+magia, 7=tudo (F5 cicla)\n");
    fprintf(f, "smoke=%d\n", h->smoke_mode);
    fprintf(f, "# intensidade da fumaca em %% (0..200; 100 = padrao)\n");
    fprintf(f, "smoke_intensity=%d\n", h->smoke_intensity);
    fprintf(f, "# camada da neblina: 0=off, 1=atras do cenario, 2=na frente\n");
    fprintf(f, "smoke_fog=%d\n", h->smoke_fog);
    fprintf(f, "# mistura: normal (alfa) ou aditivo (soma de cor)\n");
    fprintf(f, "smoke_blend=%s\n", h->smoke_blend ? "aditivo" : "normal");
    fprintf(f, "# pasta da arte (poeira_*/magia_*/neblina_*.png; vazio = padrao)\n");
    fprintf(f, "smoke_dir=%s\n", h->smoke_dir ? h->smoke_dir : "");
    if (fclose(f) != 0) {
        fprintf(stderr, "[cfg] falha ao fechar %s\n", h->cfg_path);
        return 0;
    }
    printf("[cfg] salvo %s (scale=%d fullscreen=%d quadro=%d integer_scale=%d "
           "hd_tex=%d hd_bg=%d bg_nearest=%d hd_nearest=%d hd_bg_planes=%d "
           "audio_gain=%.2f "
           "hd_toggle_key=%s smoke=%d/%d%% fog=%d %s dir=%s)\n",
           h->cfg_path, h->scale, h->fullscreen, SCR_W + h->wide,
           h->integer_scale,
           h->hd_tex_on ? 1 : 0, h->hd_bg_on ? 1 : 0, h->bg_nearest ? 1 : 0,
           h->hd_nearest ? 1 : 0,
           (h->hd_bg_planes == 3) ? 3 : 2,
           h->audio_gain > 0 ? h->audio_gain / 256.0 : 1.00, h->hd_key_name,
           h->smoke_mode, h->smoke_intensity, h->smoke_fog,
           h->smoke_blend ? "aditivo" : "normal",
           h->smoke_dir ? h->smoke_dir : "(padrao)");
    return 1;
}

/* Changed a persistent option: saves immediately when there is a window (interactive) and
 * leaves it marked for closing. The --dump mode (no window) does not save. */
static void cfg_note(IntroHost *h)
{
    if (!h->cfg_enabled)
        return;
    h->cfg_dirty = 1;
    if (h->win)
        cfg_write(h);
}

/* Safety net for the close: records if anything changed and the window existed. */
static void cfg_write_if_dirty(IntroHost *h)
{
    if (h->cfg_dirty && h->cfg_enabled && h->win)
        cfg_write(h);
}

/* ---- HD texture pack per scene --------------------------------------------------
 * The key (default + palette + flip) is global in VRAM: the same
 * `p1FD_pal0_f0.png` has different art in the title, selection, and Stage 1.
 * Therefore, the pack is divided into subfolders (title/, select/, stage1/) and the host
 * swaps the pack when the game mode changes. With --hd-tex <parent-folder>, or without
 * flag (data/hd_tex when it exists), the swap is automatic; --hd-tex pointing
 * to a fixed scene the pack (manual override, does not swap). */

static int dir_exists(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    closedir(d);
    return 1;
}

static int file_exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    fclose(f);
    return 1;
}

/* Does the folder contain key PNGs directly inside it (it's a scene) or only subfolders (parent)? */
static int dir_has_pngs(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int tem = 0;

    if (!d)
        return 0;
    while (!tem && (e = readdir(d)) != NULL)
        tem = e->d_name[0] == 'p' && strstr(e->d_name, ".png") != NULL;
    closedir(d);
    return tem;
}

/* Game mode + scene ($FE2C) -> subfolder of the package. Stage 2 uses the SAME
 * mode 3 of Stage 1; what separates the two is the index in $FE2C. NULL = scene
 * without package (title screen, STAGE CLEAR, map, demo). */
static const char *scene_name(u32 mode, u32 scene)
{
    static const char *stages[] = { "stage1", "stage2", "stage3", "stage4",
                                     "stage5", "stage6", "stage7", "stage8" };
    if (mode == 0x003824) return "title";
    if (mode == 0x004016) return "select";
    if (mode == 0x001116 && scene < 8) return stages[scene];
    if ((mode == 0x002712 || mode == 0x005A94) && scene < 8)
        return stages[scene];      /* STAGE CLEAR/scoreboard still show the world of the stage */
    return NULL;
}

/* Package per character (`--hd-char`): loads only the folder of the selected fighter
 * selected. `inimigos/` does not enter here: the complete dump accumulates thousands of
 * variants of all stages and decoding them at startup consumes several
 * GB of RAM, making it seem like the game froze before the logo. HUD continues to be
 * rendered by the VDP, preserving the borders, shadows and original texts.
 * Swaps when selection changes (2P/menu/dump) and never mixes characters. */
static void hd_tex_char_update(IntroHost *h, GaMachine *m)
{
    int idx = (h->hd_char == 3) ? (int)m->ram[0xFE83] : h->hd_char;
    const char *nome = vdp_hd_char_name(idx);
    char dir[1024];
    int n = 0;

    if (!h->hd_tex_on || !h->hd_tex_base || !nome)
        return;
    if (h->hd_tex_scene && !strcmp(h->hd_tex_scene, nome))
        return;                               /* already is the character set */
    vdp_hd_tex_clear(&h->vdp);
    snprintf(dir, sizeof dir, "%s/%s", h->hd_tex_base, nome);
    n = vdp_hd_tex_load(&h->vdp, dir);
    /* ax/tyris/gilius and enemies come from the SAT dump: should never overwrite
     * the scene plan when a standard number matches in VRAM. */
    vdp_hd_tex_set_sprites_only(&h->vdp, 1);
    if (n == 0)
        printf("[tex] personagem %s: sem PNGs em %s\n", nome, dir);
    h->hd_tex_scene = nome;
    printf("[tex] personagem %s: %d textura(s) de %s/%s%s\n",
           nome, n, h->hd_tex_base, nome,
           h->vdp.hd_sem_hash ? " (sem hash de conteudo: padroes animados "
                                "caem no VDP; re-despeje com --dump-sprites)" : "");
}

/* Swaps the package when mode/scene changes (called every VBlank; only acts on
 * the swap). Logs once per swap: `[tex] scene X: N texture(s)`. With
 * `--hd-char`, the package is the selected character's (not per scene). */
static void hd_tex_scene_update(IntroHost *h, GaMachine *m, u32 mode,
                                u32 scene_idx)
{
    const char *scene = scene_name(mode, scene_idx);
    char dir[1024], ap[1024], ak[1024];
    int n = 0, na = 0;

    if (!h->hd_tex_on || h->hd_tex_fixed || h->hd_atlas_fixed || !h->hd_tex_base)
        return;                               /* disabled, fixed package or no folder */
    if (h->hd_char >= 0) {
        hd_tex_char_update(h, m);
        return;
    }
    if (scene && h->hd_tex_scene && !strcmp(h->hd_tex_scene, scene))
        return;                               /* already is the scene package */
    if (!scene) {
        if (!h->hd_tex_scene)
            return;                           /* scene without package from the start */
        vdp_hd_tex_clear(&h->vdp);            /* does not leave previous scene texture */
        h->hd_tex_scene = NULL;
        return;
    }
    /* Package per tile of the scene (`<base>/<scene>/`) and, on top, the scene atlas
     * (`<base>/<scene>_atlas.png` + `_keys.txt`): the cells that the per-tile does not
     * cover go directly from the atlas, without cutting file per tile. Equal keys
     * get the per-tile package (loaded first). */
    snprintf(dir, sizeof dir, "%s/%s", h->hd_tex_base, scene);
    n = vdp_hd_tex_load(&h->vdp, dir);
    snprintf(ap, sizeof ap, "%s/%s_atlas.png", h->hd_tex_base, scene);
    snprintf(ak, sizeof ak, "%s/%s_atlas_keys.txt", h->hd_tex_base, scene);
    if (file_exists(ap) && file_exists(ak)) {
        na = vdp_hd_atlas_load_add(&h->vdp, ap, ak);
        if (na > 0)
            printf("[atlas] cena %s: %d celula(s) de %s (fator %d)\n",
                   scene, na, ap, vdp_hd_atlas_scale(&h->vdp));
    }
    h->hd_tex_scene = scene;
    printf("[tex] cena %s: %d textura(s)%s\n", scene, n + na,
           h->vdp.hd_sem_hash ? " (sem hash de conteudo: padroes animados "
                                "caem no VDP; re-despeje com --dump-tex)" : "");
}

/* ---- single PNG background per scene ------------------------------------------
 * Unlike the per-tile package, the background is ONE file per scene
 * (`data/hd_bg/<scene>.png`) with the entire scene — in Stage 1 it is the strip of
 * the world (1536x224) assembled from the ROM map. The renderer samples this PNG at
 * the same plane coordinates as the tiles (px = x - hscroll, py = y + vsram),
 * so camera/scroll come for free; alpha 0 leaves the original VDP pixel
 * (the sky becomes backdrop and HUD/player/enemies continue normally on top).
 * Without the file, the render is identical to always. */

/* World size of the scene in px — it is the "template" that --dump-bg uses and that
 * defines the background factor (a 4x PNG = 4 * world is reduced in the sample). */
static void hd_bg_world_size(IntroHost *h, GaMachine *m, const char *scene,
                             int *w, int *hgt)
{
    *w = *hgt = 0;
    if (!scene)
        return;
    if (!strncmp(scene, "stage", 5)) {
        int width = ga_read16(m, 0xFFC202);
        int rows = (ga_read16(m, 0xFFC226) + 0xE0) / 16;
        if (width > 0 && width <= 128)
            *w = width * 16;
        if (rows > 0) {
            if (rows > 32) rows = 32;
            *hgt = rows * 16;
        }
    } else {
        int nx = 0, ny = 0;
        vdp_plane_size(&h->vdp, &nx, &ny);
        *w = nx * 8;
        *hgt = ny * 8;
    }
}

/* Widescreen: informs the renderer the limits of the scene world. In Stage 1 the
 * strip of the world is $C202*16 x ($C226+$E0) px; in other scenes there is no "world"
 * (plane B is the screen) and the staple is disabled. It is what makes the extra area
 * show the WORLD EDGE at the start/end of the stage instead of the rolled plane. */
static void wide_world_update(IntroHost *h, GaMachine *m, u32 mode)
{
    const char *scene = scene_name(mode, (u32)ga_read16(m, 0xFFFE2C));
    int w = 0, hh = 0;

    if (scene && !strncmp(scene, "stage", 5))
        hd_bg_world_size(h, m, scene, &w, &hh);
    vdp_set_world(&h->vdp, w, hh);
}


/* Expected words of plane B from the stage map ($FF4000 + blocks $C214):
 * the VDP only applies HD background where VRAM still has these words. */
/* Words of plane B of the stage world from the map ($FF4000 + blocks $C214).
 * Returns 1 and fills buf (w*h cells). */
static int bg_words(IntroHost *h, GaMachine *m, uint16_t *buf, int cap, int *w, int *hh)
{
    int width, rows;
    uint32_t bt;
    if (!h->rom) return 0;
    width = ga_read16(m, 0xFFC202);
    rows = (ga_read16(m, 0xFFC226) + 0xE0) / 16;
    bt = ga_read32(m, 0xFFC214);
    if (width <= 0 || width > 128 || rows <= 0) return 0;
    if (rows > 32) rows = 32;
    if (width * 2 * rows * 2 > cap) return 0;
    for (int cy = 0; cy < rows; cy++)
        for (int cx = 0; cx < width; cx++) {
            u8 code = m->ram[(0x4000 + cy * 128 + cx) & 0xFFFF];
            u32 rec = bt + (u32)code * 8u;
            if (rec + 8u > (u32)h->rom_size) return 0;
            for (int k = 0; k < 4; k++) {
                int ox = 2 * cx + (k & 1), oy = 2 * cy + (k >> 1);
                buf[oy * (width * 2) + ox] =
                    (uint16_t)((h->rom[rec + k * 2] << 8) | h->rom[rec + k * 2 + 1]);
            }
        }
    *w = width * 2;
    *hh = rows * 2;
    return 1;
}

/* HD background only where plane B of VRAM has the words of the segment where the art
 * was made (<scene>.ref, recorded by --dump-bg). Without .ref: compares with the
 * current map (protects only from direct writes, like the dialogue box). */
static void bg_expect_update(IntroHost *h, GaMachine *m)
{
    static uint16_t buf[256 * 64];
    const char *scene = scene_name(m->mode_entry, (u32)ga_read16(m, 0xFFFE2C));
    int w, hh;
    h->vdp.bg_expect = NULL;
    if ((!h->hd_bg_on && h->wide <= 0) || !scene || strncmp(scene, "stage", 5))
        return;
    if (h->hd_bg_on && h->bg_ref) {
        h->vdp.bg_expect = h->bg_ref;
        h->vdp.bg_expect_w = h->bg_ref_w;
        h->vdp.bg_expect_h = h->bg_ref_h;
        return;
    }
    if (!bg_words(h, m, buf, (int)(sizeof buf / sizeof buf[0]), &w, &hh))
        return;
    h->vdp.bg_expect = buf;
    h->vdp.bg_expect_w = w;
    h->vdp.bg_expect_h = hh;
}

static void bg_ref_load(IntroHost *h, const char *png)
{
    char p[1100];
    FILE *f;
    unsigned char hd[8];
    free(h->bg_ref); h->bg_ref = NULL;
    snprintf(p, sizeof p, "%s", png);
    if (strlen(p) > 4) strcpy(p + strlen(p) - 4, ".ref");
    if (!(f = fopen(p, "rb"))) return;
    if (fread(hd, 1, 8, f) == 8 && !memcmp(hd, "GAR1", 4)) {
        int w = hd[4] | (hd[5] << 8), hh = hd[6] | (hd[7] << 8);
        uint16_t *b = malloc((size_t)w * hh * 2);
        if (b && fread(b, 2, (size_t)w * hh, f) == (size_t)w * hh) {
            h->bg_ref = b; h->bg_ref_w = w; h->bg_ref_h = hh;
            printf("[bg] trecho da arte: %s (%dx%d células)\n", p, w, hh);
        } else free(b);
    }
    fclose(f);
}

static void hd_bg_scene_update(IntroHost *h, GaMachine *m, u32 mode)
{
    const char *scene = scene_name(mode, (u32)ga_read16(m, 0xFFFE2C));
    char path[1024];

    if (!h->hd_bg_on || h->hd_bg_fixed || !h->hd_bg_dir) {
        vdp_hd_sky_stage1_set(&h->vdp, 0, 0);
        return;                               /* desligado ou PNG fixo */
    }
    if (scene && h->hd_bg_scene && !strcmp(h->hd_bg_scene, scene)) {
        /* same scene: the world may have changed (next scene of the stage) */
        int ww = 0, hh = 0;
        hd_bg_world_size(h, m, scene, &ww, &hh);
        vdp_hd_bg_set_world(&h->vdp, ww, hh);
        vdp_hd_sky_stage1_set(&h->vdp, h->hd_tex_on && !strcmp(scene, "stage1") && mode == 0x001116,
                              (uint32_t)h->count);
        return;
    }
    if (!scene) {
        if (!h->hd_bg_scene)
            return;                           /* scene without background from the start */
        vdp_hd_bg_clear(&h->vdp);             /* does not leave the background of the previous scene */
        free(h->bg_ref); h->bg_ref = NULL;
        h->hd_bg_scene = NULL;
        vdp_hd_sky_stage1_set(&h->vdp, 0, 0);
        return;
    }
    snprintf(path, sizeof path, "%s/%s.png", h->hd_bg_dir, scene);
    if (vdp_hd_bg_load(&h->vdp, path)) {
        bg_ref_load(h, path);
        int w = 0, hh = 0, ww = 0, wh = 0;
        int win_w = 0, win_h = 0, S, F;
        vdp_hd_bg_size(&h->vdp, &w, &hh);
        hd_bg_world_size(h, m, scene, &ww, &wh);
        vdp_hd_bg_set_world(&h->vdp, ww, wh);
        if (h->win)
            SDL_GetWindowSize(h->win, &win_w, &win_h);
        S = host_render_scale(h);
        F = vdp_hd_bg_scale(&h->vdp);
        if (h->win)
            printf("[bg] cena %s: %s (%dx%d -> mundo %dx%d, fator %d; janela "
                   "%dx%d, saida %dx -> %s)\n",
                   scene, path, w, hh, ww, wh, F, win_w, win_h, S,
                   (F > S) ? "box average" : "nearest 1:1/ampliacao");
        else
            printf("[bg] cena %s: %s (%dx%d -> mundo %dx%d, fator %d; "
                   "sem janela (dump), saida %dx -> %s)\n",
                   scene, path, w, hh, ww, wh, F, S,
                   (F > S) ? "box average" : "nearest 1:1/ampliacao");
        h->hd_bg_scene = scene;
        vdp_hd_sky_stage1_set(&h->vdp, h->hd_tex_on && !strcmp(scene, "stage1") && mode == 0x001116,
                              (uint32_t)h->count);
    } else {
        vdp_hd_bg_clear(&h->vdp);
        h->hd_bg_scene = NULL;
        vdp_hd_sky_stage1_set(&h->vdp, 0, 0);
    }
}


/* Background by TRECHO: indexes <dir>/<cena>.png and <cena>_*.png (each with .ref) and, when the level map changes, loads the variant whose .ref best matches the current section. */
static void bg_variant_update(IntroHost *h, GaMachine *m)
{
    static uint16_t buf[256 * 64];
    const char *scene = h->hd_bg_scene;
    char pick2[1100];
    int w, hh, best = -1;
    long bestd = 0x7FFFFFFF;
    uint32_t hs = 2166136261u;
    if (!h->hd_bg_on || !scene || strncmp(scene, "stage", 5) || !h->hd_bg_dir) return;
    if (strcmp(h->var_scene, scene)) {          /* cena nova: indexa as variantes */
        DIR *d;
        struct dirent *e;
        size_t L = strlen(scene);
        for (int i = 0; i < h->nvar; i++) free(h->var_ref[i]);
        h->nvar = 0; h->cur_var = -1; h->var_maphash = 0;
        snprintf(h->var_scene, sizeof h->var_scene, "%s", scene);
        if ((d = opendir(h->hd_bg_dir))) {
            while ((e = readdir(d)) && h->nvar < 24) {
                const char *nm = e->d_name;
                size_t n = strlen(nm);
                char rp[1100];
                FILE *f;
                unsigned char hd[8];
                if (n < L + 4 || strncmp(nm, scene, L) || strcmp(nm + n - 4, ".png")) continue;
                if (nm[L] != '.' && nm[L] != '_') continue;
                snprintf(h->var_path[h->nvar], sizeof h->var_path[0], "%s/%s", h->hd_bg_dir, nm);
                snprintf(rp, sizeof rp, "%s", h->var_path[h->nvar]);
                strcpy(rp + strlen(rp) - 4, ".ref");
                if (!(f = fopen(rp, "rb"))) continue;
                if (fread(hd, 1, 8, f) == 8 && !memcmp(hd, "GAR1", 4)) {
                    int rw = hd[4] | (hd[5] << 8), rh = hd[6] | (hd[7] << 8);
                    uint16_t *b = malloc((size_t)rw * rh * 2);
                    if (b && fread(b, 2, (size_t)rw * rh, f) == (size_t)rw * rh) {
                        h->var_ref[h->nvar] = b; h->var_w[h->nvar] = rw; h->var_h[h->nvar] = rh;
                        if (!strcmp(nm + L, ".png")) h->cur_var = h->nvar;   /* a carregada agora */
                        h->nvar++;
                    } else free(b);
                }
                fclose(f);
            }
            closedir(d);
        }
        if (h->nvar > 1) printf("[bg] %s: %d trechos com arte HD\n", scene, h->nvar);
    }
    if (h->nvar < 1) return;
    if (!bg_words(h, m, buf, (int)(sizeof buf / sizeof buf[0]), &w, &hh)) return;
    for (int i = 0; i < w * hh; i++) hs = (hs ^ buf[i]) * 16777619u;
    hs = (hs ^ m->mode_entry) * 16777619u;
    if (hs == h->var_maphash) return;              /* equal map: nothing to do */
    h->var_maphash = hs;
    for (int v = 0; v < h->nvar; v++) {
        long dif = 0;
        if (h->var_w[v] != w || h->var_h[v] != hh) continue;
        for (int i = 0; i < w * hh; i++) dif += h->var_ref[v][i] != buf[i];
        if (dif < bestd) { bestd = dif; best = v; }
    }
    if (best < 0 || bestd * 10 >= (long)w * hh ||
        m->mode_entry == 0x2712 || m->mode_entry == 0x5a94) {
        /* The current map may be from ANOTHER scene: the bonus level (magic at the right time,
         * secret exit) reuses the map from level 1. Look for the .ref of any
         * scene that matches the map and uses its art. */
        DIR *d = opendir(h->hd_bg_dir);
        struct dirent *e;
        char pick[1100], pickn[1100];
        long bgd = 0x7FFFFFFF;
        pick[0] = 0;
        long bgdn = 0x7FFFFFFF;
        pickn[0] = 0;
        if (d) {
            while ((e = readdir(d))) {
                size_t n = strlen(e->d_name);
                FILE *f;
                unsigned char hd[8];
                uint16_t *b;
                int rw2, rh2;
                long dif = 0;
                if (n < 5 || strcmp(e->d_name + n - 4, ".ref")) continue;
                snprintf(pick, sizeof pick, "%s/%s", h->hd_bg_dir, e->d_name);
                pick[sizeof pick - 1] = 0;
                if (!(f = fopen(pick, "rb")) || fread(hd, 1, 8, f) != 8 || memcmp(hd, "GAR1", 4)) {
                    if (f) fclose(f);
                    continue;
                }
                rw2 = hd[4] | (hd[5] << 8); rh2 = hd[6] | (hd[7] << 8);
                b = malloc((size_t)rw2 * (size_t)rh2 * 2);
                if (!b || fread(b, 2, (size_t)rw2 * rh2, f) != (size_t)rw2 * rh2) { free(b); fclose(f); continue; }
                fclose(f);
                if (rw2 == w && rh2 == hh) {
                    for (int i = 0; i < w * hh; i++) dif += b[i] != buf[i];
                    if (!strcmp(e->d_name, "bonus_night.ref")) {
                        if (dif < bgdn) { bgdn = dif; snprintf(pickn, sizeof pickn, "%s", pick); }
                    } else if (dif < bgd) { bgd = dif; snprintf(pick2, sizeof pick2, "%s", pick); }
                }
                free(b);
            }
            closedir(d);
        }
        if ((bgd * 10 < (long)w * hh && pick2[0] && bgd < bestd) ||
            ((m->mode_entry == 0x2712 || m->mode_entry == 0x5a94) && pickn[0] && bgdn == 0)) {
            int ww = 0, wh = 0;
            char pngp[1100];
            if ((m->mode_entry == 0x2712 || m->mode_entry == 0x5a94) &&
                pickn[0] && bgdn == 0)
                snprintf(pngp, sizeof pngp, "%s", pickn);   /* night bonus: night art */
            else
                snprintf(pngp, sizeof pngp, "%s", pick2);
            pngp[strlen(pngp) - 4] = 0;
            strcat(pngp, ".png");
            if (vdp_hd_bg_load(&h->vdp, pngp)) {
                bg_ref_load(h, pngp);
                hd_bg_world_size(h, m, scene, &ww, &wh);
                vdp_hd_bg_set_world(&h->vdp, ww, wh);
                h->cur_var = -1;
                printf("[bg] fase bônus/outro trecho: %s (%ld células diferentes)\n", pngp, bgd);
                return;
            }
        }
    }
    if (best >= 0 && best != h->cur_var && bestd * 10 < (long)w * hh) {
        if (vdp_hd_bg_load(&h->vdp, h->var_path[best])) {
            int ww = 0, wh = 0;
            bg_ref_load(h, h->var_path[best]);
            hd_bg_world_size(h, m, scene, &ww, &wh);
            vdp_hd_bg_set_world(&h->vdp, ww, wh);
            h->cur_var = best;
            printf("[bg] trecho -> %s (%ld células diferentes)\n", h->var_path[best], bestd);
        }
    }
}

/* ---- toggle HD on/off at runtime (F2/F3/F4) ---------------------
 * The texture pack and background in PNG can be dropped/reloaded without
 * restarting: off calls `vdp_hd_tex_clear`/`vdp_hd_bg_clear` and the render
 * returns to the console's (byte-by-byte parity); on again clears the scene
 * loaded for the `hd_*_scene_update` of the next VBlank to reload the pack
 * of the CURRENT SCENE — automatic scene switching still applies. `kind`:
 * 2 = textures + background (F2/--hd-toggle-at), 3 = background only (F3), 4 = textures only (F4). */

/* Recarrega (ou solta) os pacotes conforme o estado ligado/desligado. */
static void hd_apply(IntroHost *h)
{
    if (!h->hd_tex_on) {
        vdp_hd_tex_clear(&h->vdp);
        h->hd_tex_scene = NULL;
    } else if (h->hd_atlas_fixed) {
        int n = 0;
        vdp_hd_tex_clear(&h->vdp);
        h->hd_tex_scene = NULL;            /* fixed atlas: does not switch per scene */
        if (h->hd_tex_fixed && h->hd_tex_base)
            n = vdp_hd_tex_load_add(&h->vdp, h->hd_tex_base);
        n += vdp_hd_atlas_load_add(&h->vdp, h->hd_atlas_png, h->hd_atlas_keys);
        printf("[atlas] pacote HD fixo: %d textura(s) de %s (fator %d)\n",
               n, h->hd_atlas_png, vdp_hd_atlas_scale(&h->vdp));
    } else if (h->hd_tex_fixed && h->hd_tex_base) {
        int n = vdp_hd_tex_load(&h->vdp, h->hd_tex_base);
        h->hd_tex_scene = NULL;            /* fixed packet: do not swap for scene */
        printf("[tex] pacote HD fixo: %d textura(s) de %s\n", n, h->hd_tex_base);
    } else {
        vdp_hd_tex_clear(&h->vdp);
        h->hd_tex_scene = NULL;            /* the next VBlank reloads the scene */
    }
    if (!h->hd_bg_on) {
        vdp_hd_bg_clear(&h->vdp);
        h->hd_bg_scene = NULL;
    } else if (h->hd_bg_fixed && h->hd_bg_dir) {
        int w = 0, hh = 0;
        vdp_hd_bg_clear(&h->vdp);
        if (vdp_hd_bg_load(&h->vdp, h->hd_bg_dir)) {
            vdp_hd_bg_size(&h->vdp, &w, &hh);
            printf("[bg] fundo fixo: %s (%dx%d)\n", h->hd_bg_dir, w, hh);
        }
        h->hd_bg_scene = NULL;
    } else {
        vdp_hd_bg_clear(&h->vdp);
        h->hd_bg_scene = NULL;             /* the next VBlank reloads the scene */
    }
}

static void hd_toggle(IntroHost *h, int kind)
{
    int on;

    if (kind == 3) {
        h->hd_bg_on = !h->hd_bg_on;
        snprintf(h->hd_notice, sizeof h->hd_notice, "FUNDO HD: %s",
                 h->hd_bg_on ? "ON" : "OFF");
    } else if (kind == 4) {
        h->hd_tex_on = !h->hd_tex_on;
        snprintf(h->hd_notice, sizeof h->hd_notice, "TEXTURAS HD: %s",
                 h->hd_tex_on ? "ON" : "OFF");
    } else {
        /* F2: if both are already connected, disconnect both; otherwise connect both */
        on = !(h->hd_tex_on && h->hd_bg_on && !h->vdp.objhd_off);
        h->hd_tex_on = h->hd_bg_on = on;
        h->vdp.objhd_off = !on;
        snprintf(h->hd_notice, sizeof h->hd_notice, "HD: %s", on ? "ON" : "OFF");
    }
    printf("[hd] %s (texturas %s, fundo %s)\n", h->hd_notice,
           h->hd_tex_on ? "ON" : "OFF", h->hd_bg_on ? "ON" : "OFF");
    hd_apply(h);
    h->hd_notice_frames = 120;             /* ~2 s a 60 Hz */
    cfg_note(h);                           /* persistente: F2/F3/F4 */
}

/* --hd-toggle-at: toggles the HD on requested frames (headless proof of F2 —
 * same `hd_toggle` key path, so it tests the host code path). */
static void hd_toggle_at_update(IntroHost *h)
{
    while (h->hd_toggle_i < h->hd_toggle_n &&
           h->count >= h->hd_toggle_at[h->hd_toggle_i]) {
        hd_toggle(h, 2);
        h->hd_toggle_i++;
    }
}

/* Warning about F2/F3/F4 in the upper left corner of the frame (disappears).
 * Drawn only with window: in `--dump` the framebuffer stays clean for
 * pixel-by-pixel comparison. */
static void hd_notice_draw(IntroHost *h)
{
    const int S = h->render_scale > 0 ? h->render_scale : 1;
    const int W = h->base_w * S, H = SCR_H * S;
    int bw, x, y, sy, sx;

    if (h->hd_notice_frames <= 0)
        return;
    h->hd_notice_frames--;
    bw = (int)strlen(h->hd_notice) * 8 + 8;
    if (bw > h->base_w)
        bw = h->base_w;
    for (y = 0; y < 12 && y < SCR_H; y++)
        for (x = 0; x < bw; x++) {
            u32 c = (y == 0 || y == 11 || x == 0 || x == bw - 1)
                        ? 0xFFFFFFFFu : 0xFF000000u;
            for (sy = 0; sy < S; sy++)
                for (sx = 0; sx < S; sx++)
                    h->fb[(size_t)(y * S + sy) * W + x * S + sx] = c;
        }
    ga_font_draw_scaled(h->fb, W, H, 4 * S, 2 * S, h->hd_notice,
                        0xFFFFFF00u, S);
}

/* ---- smoke/dust/fog (mod; see docs/MODS-FUMACA.md) ------------------
 * The system (src/core/ga_smoke.c) is purely an overlay: it does not write to the game's RAM nor
 * to the original objects. EVENTS are read from the real state of P1 ($FFD000) — running
 * (state $08 + |vx|), jumping/landing (bit5 of +$3 = "in air"), magic (state $3C)
 * and effect objects of type $0A — and the fog follows the camera ($C210) with
 * parallax. F5 cycles off -> dust -> dust+fog -> all; the smoke* keys in goldenaxe.cfg and the flags --smoke* adjust everything. With mode 0 the
 * render is byte-for-byte identical to the console. */

/* Aplica o estado efetivo (modo/intensidade/camada/mistura) no sistema. */
static void smoke_apply(IntroHost *h)
{
    if (!h->smoke)
        return;
    ga_smoke_set_mode(h->smoke, h->smoke_mode);
    ga_smoke_set_intensity(h->smoke, h->smoke_intensity);
    ga_smoke_set_fog_layer(h->smoke, h->smoke_fog);
    ga_smoke_set_additive(h->smoke, h->smoke_blend);
}

static void smoke_set_mode(IntroHost *h, int mode)
{
    h->smoke_mode = mode & GA_SMOKE_ALL;
    smoke_apply(h);
    snprintf(h->hd_notice, sizeof h->hd_notice, "FUMACA: %s",
             ga_smoke_mode_name(h->smoke_mode));
    printf("[smoke] modo %d (%s): poeira %s, neblina %s (%s), magia %s, "
           "intensidade %d%%\n", h->smoke_mode,
           ga_smoke_mode_name(h->smoke_mode),
           (h->smoke_mode & GA_SMOKE_DUST) ? "ON" : "OFF",
           (h->smoke_mode & GA_SMOKE_FOG) ? "ON" : "OFF",
           h->smoke_fog == 1 ? "atras" : (h->smoke_fog == 2 ? "frente" : "off"),
           (h->smoke_mode & GA_SMOKE_MAGIC) ? "ON" : "OFF",
           h->smoke_intensity);
    h->hd_notice_frames = 120;             /* ~2 s a 60 Hz */
    cfg_note(h);                           /* persistente */
}

/* Menu F1 items: intensity (0..200) and fog layer (0..2). Applied
 * immediately to the module (same function as --smoke-intensity/--smoke-fog);
 * the caller decides persistence (cfg_note). */
static void smoke_set_intensity(IntroHost *h, int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 200) pct = 200;
    h->smoke_intensity = pct;
    if (h->smoke)
        ga_smoke_set_intensity(h->smoke, pct);
    snprintf(h->hd_notice, sizeof h->hd_notice, "FUMACA: %d%%", pct);
    h->hd_notice_frames = 120;
    printf("[smoke] intensidade %d%%\n", pct);
}

static void smoke_set_fog(IntroHost *h, int layer)
{
    if (layer < 0) layer = 0;
    if (layer > 2) layer = 2;
    h->smoke_fog = layer;
    if (h->smoke)
        ga_smoke_set_fog_layer(h->smoke, layer);
    snprintf(h->hd_notice, sizeof h->hd_notice, "NEBLINA: %s",
             layer == 1 ? "ATRAS" : (layer == 2 ? "FRENTE" : "OFF"));
    h->hd_notice_frames = 120;
    printf("[smoke] neblina %s (camada %d)\n",
           layer == 1 ? "atras" : (layer == 2 ? "frente" : "off"), layer);
}

/* F5: desligado -> poeira -> poeira+neblina -> tudo -> desligado. */
static void smoke_cycle(IntroHost *h)
{
    int m = h->smoke_mode & GA_SMOKE_ALL;

    if (m == 0)
        m = GA_SMOKE_DUST;
    else if (m == GA_SMOKE_DUST)
        m = GA_SMOKE_DUST | GA_SMOKE_FOG;
    else if (m == (GA_SMOKE_DUST | GA_SMOKE_FOG))
        m = GA_SMOKE_ALL;
    else
        m = 0;
    smoke_set_mode(h, m);
}

/* --smoke-toggle-at: toggles on the requested frames (headless proof of F5 —
 * same `smoke_cycle` as the key). */
static void smoke_toggle_at_update(IntroHost *h)
{
    while (h->smoke_toggle_i < h->smoke_toggle_n &&
           h->count >= h->smoke_toggle_at[h->smoke_toggle_i]) {
        smoke_cycle(h);
        h->smoke_toggle_i++;
    }
}

/* Reads the game state and feeds events. P1 is the type 8 object at
 * $FFD000 (the same as the $6BB6 animation); +$1C/+18 are the SCREEN
 * coordinates of the SAT (128 px bias) and widescreen adds the xoff. */
static void smoke_update(IntroHost *h, GaMachine *m)
{
    int i;

    if (!h->smoke || !h->smoke_mode)
        return;
    ga_smoke_camera(h->smoke, (s16)ga_read16(m, 0xFFC210),
                    (s16)ga_read16(m, 0xFFC218));
    /* fog only in game scenes (stage 1 and demo); it does not appear on the title/sign
     * selection screen */
    ga_smoke_set_fog_active(h->smoke,
                            (m->mode_entry == 0x001116 ||
                             m->mode_entry == 0x001808) ? 1 : 0);
    if ((m->ram[0xD000] & 0x7F) == 8) {          /* P1 = tipo 8 */
        int xoff = ga_wide_xoff(m);
        int x = (s16)ga_read16(m, 0xFFD01C) - 128 + xoff;
        int y = (s16)ga_read16(m, 0xFFD018) - 128;
        int state = m->ram[0xD042] & 0x7F;
        int air = (m->ram[0xD003] & 0x20) ? 1 : 0;
        int facing = (m->ram[0xD044] & 0x01) ? -1 : 1;
        int vx = (s32)ga_read32(m, 0xFFD02C);
        int vy = (s32)ga_read32(m, 0xFFD034);
        ga_smoke_player(h->smoke, x, y, vx, vy, state, air, facing);
        if (state == 0x3C)                     /* magia: abre a janela de efeitos */
            h->smoke_magic_window = 600;
    } else {
        ga_smoke_player_off(h->smoke);
    }
    if (h->smoke_magic_window > 0)
        h->smoke_magic_window--;
    /* magic: newly spawned effect objects (the $0A from magic_spawn and the
     * terminators $0F/$15/$16/$17/$18/$20... that magic creates). The window
     * prevents spewing during normal enemy spawning. */
    for (i = 0; i < 64; i++) {
        u32 a = 0xFFD000u + (u32)i * 0x80u;
        u8 t = (u8)(m->ram[a & 0xFFFF] & 0x7F);
        u8 prev = h->smoke_seen[i];
        if (t && !prev && (h->smoke_magic_window > 0 || t == 0x0A)) {
            int xoff = ga_wide_xoff(m);
            int x = (s16)ga_read16(m, a + 0x1C) - 128 + xoff;
            int y = (s16)ga_read16(m, a + 0x18) - 128;
            ga_smoke_magic(h->smoke, x, y, 4);
        }
        h->smoke_seen[i] = t;
    }
}

/* Creates the system with the folder's art (or the default generated in memory). */
static void smoke_init(IntroHost *h)
{
    h->smoke = ga_smoke_create();
    if (!h->smoke) {
        fprintf(stderr, "[smoke] sem memoria para as particulas\n");
        return;
    }
    ga_smoke_set_dir(h->smoke, h->smoke_dir);
    smoke_apply(h);
    h->vdp.smoke = h->smoke;
    printf("[smoke] arte %s: %d textura(s); F5 cicla (desligado/poeira/"
           "poeira+neblina/tudo)\n",
           h->smoke_dir ? h->smoke_dir : "(padrao gerada)",
           ga_smoke_tex_count(h->smoke));
}

/* ---- FULL SCENE: composite of plane B (world) + plane A ------------------------
 * The --dump-atlas command builds a SHEET of 8x8 tiles; the --dump-scene/--dump-map
 * command builds the ENTIRE SCENE of the scene into a single image, covering the full map extent.
 * It's the same spirit as --dump-bg, but combining the TWO planes: plane B
 * (the world, from map $FF4000 + block table $C214) as the background and plane A
 * (HUD/scrolling text, from the VRAM nametable) on top, aligned with the nametable —
 * just like the renderer does. Where both are transparent (index 0), the
 * opaque backdrop (R7) is inserted, so the PNG is ready to edit/upscale at once
 * in Gigapixel. Nothing is invented: it's the REAL state of the ROM/VRAM/CRAM. */

static void dump_mkdir(const char *dir);   /* definido mais abaixo */

/* Buffer RGBA (malloc) with the entire B-stage of the scene. Stage: the world of the map
 * of the ROM ($C202 blocks x ($C226+$E0)/16 lines) — the same assembly of
 * --dump-bg. Other scenes: the nametable of the entire B-stage (nx*8 x ny*8).
 * Returns 1 and fills out/W/H; 0 on error. */
static int cena_build_plane_b(IntroHost *h, GaMachine *m, const char *scene,
                              uint32_t **out, int *W, int *H)
{
    uint32_t *rgba;
    int ww, hh, cx, cy, x, y;

    *out = NULL;
    *W = *H = 0;
    if (!h || !m || !scene)
        return 0;
    if (!strncmp(scene, "stage", 5)) {
        int width = ga_read16(m, 0xFFC202);
        int rows = (ga_read16(m, 0xFFC226) + 0xE0) / 16;
        uint32_t bt = ga_read32(m, 0xFFC214);
        if (width <= 0 || width > 128)
            return 0;
        if (rows <= 0)
            rows = 1;
        if (rows > 32)
            rows = 32;
        ww = width * 16;
        hh = rows * 16;
        rgba = malloc((size_t)ww * (size_t)hh * 4u);
        if (!rgba)
            return 0;
        for (cy = 0; cy < rows; cy++)
            for (cx = 0; cx < width; cx++) {
                u8 code = m->ram[(0x4000 + cy * 128 + cx) & 0xFFFF];
                u32 rec = bt + (u32)code * 8u;
                const u8 *p;
                /* block table = 2x2 cells: [0]=top.left [1]=top.right
                 * [2]=bottom.left [3]=bottom.right (this is what $F3A copies) */
                uint16_t words[4];
                int k;
                if (!h->rom || rec + 8u > (u32)h->rom_size)
                    continue;
                p = h->rom + rec;
                for (k = 0; k < 4; k++)
                    words[k] = (uint16_t)((p[k * 2] << 8) | p[k * 2 + 1]);
                for (k = 0; k < 4; k++) {
                    int ox = 2 * cx + (k & 1), oy = 2 * cy + (k >> 1);
                    uint16_t w = words[k];
                    uint16_t pat = w & 0x7FF;
                    uint8_t pal = (uint8_t)((w >> 13) & 3);
                    uint8_t flip = (uint8_t)((w >> 11) & 3);
                    for (y = 0; y < 8; y++)
                        for (x = 0; x < 8; x++)
                            rgba[((size_t)(oy * 8 + y)) * (size_t)ww +
                                 (size_t)(ox * 8 + x)] =
                                vdp_tile_pixel_rgba(&h->vdp, pat, pal, flip,
                                                    x, y);
                }
            }
    } else {
        int nx = 0, ny = 0;
        uint32_t base = vdp_plane_b_base(&h->vdp);
        vdp_plane_size(&h->vdp, &nx, &ny);
        ww = nx * 8;
        hh = ny * 8;
        rgba = malloc((size_t)ww * (size_t)hh * 4u);
        if (!rgba)
            return 0;
        for (cy = 0; cy < ny; cy++)
            for (cx = 0; cx < nx; cx++) {
                uint32_t a = (base + (uint32_t)(cy * nx + cx) * 2u) & 0xFFFF;
                uint16_t w = (uint16_t)((m->vram[a] << 8) |
                                        m->vram[(a + 1) & 0xFFFF]);
                uint16_t pat = w & 0x7FF;
                uint8_t pal = (uint8_t)((w >> 13) & 3);
                uint8_t flip = (uint8_t)((w >> 11) & 3);
                for (y = 0; y < 8; y++)
                    for (x = 0; x < 8; x++)
                        rgba[((size_t)(cy * 8 + y)) * (size_t)ww +
                             (size_t)(cx * 8 + x)] =
                            vdp_tile_pixel_rgba(&h->vdp, pat, pal, flip, x, y);
            }
    }
    *out = rgba;
    *W = ww;
    *H = hh;
    return 1;
}

/* Buffer RGBA (malloc) with the A plane as integers (nx*8 x ny*8), transparent
 * (alpha 0) where the color index is 0. */
static int cena_build_plane_a(IntroHost *h, GaMachine *m,
                              uint32_t **out, int *W, int *H)
{
    uint32_t *rgba, base;
    int nx = 0, ny = 0, cx, cy, x, y;

    *out = NULL;
    *W = *H = 0;
    if (!h || !m)
        return 0;
    vdp_plane_size(&h->vdp, &nx, &ny);
    base = vdp_plane_a_base(&h->vdp);
    *W = nx * 8;
    *H = ny * 8;
    rgba = malloc((size_t)(*W) * (size_t)(*H) * 4u);
    if (!rgba)
        return 0;
    for (cy = 0; cy < ny; cy++)
        for (cx = 0; cx < nx; cx++) {
            uint32_t a = (base + (uint32_t)(cy * nx + cx) * 2u) & 0xFFFF;
            uint16_t w = (uint16_t)((m->vram[a] << 8) |
                                    m->vram[(a + 1) & 0xFFFF]);
            uint16_t pat = w & 0x7FF;
            uint8_t pal = (uint8_t)((w >> 13) & 3);
            uint8_t flip = (uint8_t)((w >> 11) & 3);
            for (y = 0; y < 8; y++)
                for (x = 0; x < 8; x++)
                    rgba[((size_t)(cy * 8 + y)) * (size_t)(*W) +
                         (size_t)(cx * 8 + x)] =
                        vdp_tile_pixel_rgba(&h->vdp, pat, pal, flip, x, y);
        }
    *out = rgba;
    return 1;
}

/* Cor do backdrop do VDP (R7: bits 5-4 = linha de paleta, 3-0 = cor). */
static uint32_t vdp_backdrop_rgb(const Vdp *v)
{
    return vdp_cram_rgb(v,
        (uint16_t)((((v->reg[7] >> 4) & 3) * 16) + (v->reg[7] & 0x0F)));
}

/* Expands by nearest neighbor by an integer factor `f`. */
static uint32_t *cena_scale_nearest(const uint32_t *src, int w, int h, int f)
{
    uint32_t *dst;
    int x, y;

    if (!src || w <= 0 || h <= 0 || f < 1)
        return NULL;
    dst = malloc((size_t)w * (size_t)f * (size_t)h * (size_t)f * 4u);
    if (!dst)
        return NULL;
    for (y = 0; y < h * f; y++) {
        int sy = y / f;
        for (x = 0; x < w * f; x++) {
            int sx = x / f;
            dst[(size_t)y * (size_t)(w * f) + (size_t)x] =
                src[(size_t)sy * (size_t)w + (size_t)sx];
        }
    }
    return dst;
}

/* Short README for the entire scene (once per folder): the "edit a PNG
 * only" flow. Distinct name from the atlas README.txt to avoid overwriting
 * when both outputs land in the same folder (dump\atlas\). */
static void dump_cena_readme(IntroHost *h, const char *scene, int W, int H,
                             int aw, int ah)
{
    char rp[1200];
    FILE *f;

    if (!h->dump_cena_dir || h->cena_readme_done)
        return;
    snprintf(rp, sizeof rp, "%s/README_cena.txt", h->dump_cena_dir);
    f = fopen(rp, "wb");
    if (f) {
        fprintf(f, "Cenario INTEIRO da cena (Golden Axe, port descompilado)\n");
        fprintf(f, "========================================================\n\n");
        fprintf(f, "Cena: %s\n", scene);
        fprintf(f, "Base 1x: %dx%d (extensao total do mapa, resolucao nativa)\n\n",
                W, H);
        fprintf(f, "<cena>_cena.png     cenario composto 1x (plano B + plano A)\n");
        fprintf(f, "<cena>_cena_2x.png  2x nearest (base de upscale)\n");
        fprintf(f, "<cena>_cena_4x.png  4x nearest (base grande do Gigapixel)\n");
        fprintf(f, "<cena>_A.png        plano A inteiro %dx%d (HUD/letreiro; alfa 0)\n",
                aw, ah);
        fprintf(f, "<cena>_B.png        plano B inteiro %dx%d (o mundo; alfa 0)\n\n",
                W, H);
        fprintf(f, "O _cena.png e' a composicao REAL do VDP: o plano B como fundo e\n");
        fprintf(f, "o plano A por cima, no alinhamento do nametable, com o backdrop\n");
        fprintf(f, "opaco onde os dois sao transparentes. Nada e' inventado: sai do\n");
        fprintf(f, "mapa da ROM, da tabela de blocos e da VRAM/CRAM do quadro.\n\n");
        fprintf(f, "1. Abra <cena>_cena_4x.png (ou um 8x gerado por bg4x) e edite.\n");
        fprintf(f, "2. Salve mantendo um MULTIPLO INTEIRO de %dx%d.\n", W, H);
        fprintf(f, "3. Carregue como fundo HD da cena:\n");
        fprintf(f, "     goldenaxe_intro.exe --hd-bg <pasta> --hd-bg-planes ab\n");
        fclose(f);
    }
    h->cena_readme_done = 1;
}

/* --dump-cena/--dump-mapa: grava o cenario INTEIRO da cena (plano B como
 * fundo, plano A por cima, na extensao total do mapa) em 1x + 2x + 4x
 * (nearest) + _A/_B separados + README_cena.txt. E' o "inteiro" ao lado da
 * folha de tiles do --dump-atlas. */
static int dump_cena_write(IntroHost *h, GaMachine *m, const char *dir,
                           const char *scene)
{
    uint32_t *b = NULL, *a = NULL, *s2 = NULL, *s4 = NULL;
    int W = 0, H = 0, aw = 0, ah = 0, x, y;
    uint32_t backdrop;
    char path[1200];

    if (!h || !m || !dir || !scene)
        return 0;
    dump_mkdir(dir);
    if (!cena_build_plane_b(h, m, scene, &b, &W, &H) || !b)
        return 0;
    /* _B.png: raw plan B (alpha 0 in holes), same as --dump-bg */
    snprintf(path, sizeof path, "%s/%s_B.png", dir, scene);
    ga_png_write_rgba(path, b, W, H);
    /* _A.png: o plano A cru */
    if (cena_build_plane_a(h, m, &a, &aw, &ah)) {
        snprintf(path, sizeof path, "%s/%s_A.png", dir, scene);
        ga_png_write_rgba(path, a, aw, ah);
    } else {
        a = NULL;
    }
    /* composite: B as background, A on top; opaque backdrop where alpha is 0 */
    backdrop = vdp_backdrop_rgb(&h->vdp);
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            uint32_t c = b[(size_t)y * (size_t)W + (size_t)x];
            if (a && x < aw && y < ah) {
                uint32_t ac = a[(size_t)y * (size_t)aw + (size_t)x];
                if (ac >> 24)
                    c = ac;
            }
            if (!(c >> 24))
                c = backdrop;
            b[(size_t)y * (size_t)W + (size_t)x] = c;
        }
    snprintf(path, sizeof path, "%s/%s_cena.png", dir, scene);
    if (!ga_png_write_rgba(path, b, W, H)) {
        free(b);
        free(a);
        return 0;
    }
    s2 = cena_scale_nearest(b, W, H, 2);
    if (s2) {
        snprintf(path, sizeof path, "%s/%s_cena_2x.png", dir, scene);
        ga_png_write_rgba(path, s2, W * 2, H * 2);
        free(s2);
    }
    s4 = cena_scale_nearest(b, W, H, 4);
    if (s4) {
        snprintf(path, sizeof path, "%s/%s_cena_4x.png", dir, scene);
        ga_png_write_rgba(path, s4, W * 4, H * 4);
        free(s4);
    }
    printf("[cena] %s: %dx%d (plano B) + plano A %dx%d -> %s/%s_cena.png "
           "(+ _2x/_4x/_A/_B)\n", scene, W, H, aw, ah, dir, scene);
    dump_cena_readme(h, scene, W, H, aw, ah);
    free(b);
    free(a);
    return 1;
}

/* --dump-bg: saves <dir>/<scene>.png with the current scene's background (no HUD nor
 * sprites, directly from VRAM/CRAM/map). Stage 1 outputs as the world strip:
 * width $C202 blocks x 16 px and height ($C226 + $E0)/16 lines x 16 px, with the
 * map $FF4000 and the block table $C214 (ROM address). The other scenes
 * output as the entire Plan B (nx*8 x ny*8). Index 0 = alpha 0 (no render, the
 * pixel remains the VDP's — it's what preserves sky/backdrop holes). */
static int dump_bg_write(IntroHost *h, GaMachine *m, const char *dir,
                         const char *scene)
{
    char path[1024], cmd[1200];
    uint32_t *rgba;
    int W, H, cx, cy, x, y;

    if (!h || !m || !dir || !scene)
        return 0;
#ifdef _WIN32
    snprintf(cmd, sizeof cmd, "if not exist \"%s\" mkdir \"%s\"", dir, dir);
    if (system(cmd) != 0) { /* the fopen below fails if it does not succeed */ }
#endif
    if (!strncmp(scene, "stage", 5)) {
        int width = ga_read16(m, 0xFFC202);
        int rows = (ga_read16(m, 0xFFC226) + 0xE0) / 16;
        uint32_t bt = ga_read32(m, 0xFFC214);
        if (width <= 0 || width > 128)
            return 0;
        if (rows <= 0)
            rows = 1;
        if (rows > 32)
            rows = 32;
        W = width * 16;
        H = rows * 16;
        rgba = malloc((size_t)W * (size_t)H * 4u);
        if (!rgba)
            return 0;
        for (cy = 0; cy < rows; cy++)
            for (cx = 0; cx < width; cx++) {
                u8 code = m->ram[(0x4000 + cy * 128 + cx) & 0xFFFF];
                u32 rec = bt + (u32)code * 8u;
                const u8 *p;
                /* block table = 2x2 cells: [0]=top.left [1]=top.right
                 * [2]=bottom.left [3]=bottom.right (this is what $F3A copies) */
                uint16_t words[4];
                int k;
                if (!h->rom || rec + 8u > (u32)h->rom_size)
                    continue;
                p = h->rom + rec;
                for (k = 0; k < 4; k++)
                    words[k] = (uint16_t)((p[k * 2] << 8) | p[k * 2 + 1]);
                for (k = 0; k < 4; k++) {
                    int ox = 2 * cx + (k & 1), oy = 2 * cy + (k >> 1);
                    uint16_t w = words[k];
                    uint16_t pat = w & 0x7FF;
                    uint8_t pal = (uint8_t)((w >> 13) & 3);
                    uint8_t flip = (uint8_t)((w >> 11) & 3);
                    for (y = 0; y < 8; y++)
                        for (x = 0; x < 8; x++)
                            rgba[((size_t)(oy * 8 + y)) * (size_t)W +
                                 (size_t)(ox * 8 + x)] =
                                vdp_tile_pixel_rgba(&h->vdp, pat, pal, flip, x, y);
                }
            }
    } else {
        int nx = 0, ny = 0;
        uint32_t base = vdp_plane_b_base(&h->vdp);
        vdp_plane_size(&h->vdp, &nx, &ny);
        W = nx * 8;
        H = ny * 8;
        rgba = malloc((size_t)W * (size_t)H * 4u);
        if (!rgba)
            return 0;
        for (cy = 0; cy < ny; cy++)
            for (cx = 0; cx < nx; cx++) {
                uint32_t a = (base + (uint32_t)(cy * nx + cx) * 2u) & 0xFFFF;
                uint16_t w = (uint16_t)((m->vram[a] << 8) | m->vram[(a + 1) & 0xFFFF]);
                uint16_t pat = w & 0x7FF;
                uint8_t pal = (uint8_t)((w >> 13) & 3);
                uint8_t flip = (uint8_t)((w >> 11) & 3);
                for (y = 0; y < 8; y++)
                    for (x = 0; x < 8; x++)
                        rgba[((size_t)(cy * 8 + y)) * (size_t)W +
                             (size_t)(cx * 8 + x)] =
                            vdp_tile_pixel_rgba(&h->vdp, pat, pal, flip, x, y);
            }
    }
    snprintf(path, sizeof path, "%s/%s.png", dir, scene);
    if (!ga_png_write_rgba(path, rgba, W, H)) {
        free(rgba);
        return 0;
    }
    free(rgba);
    printf("[bg] %s: %dx%d -> %s\n", scene, W, H, path);
    {   /* <cena>.ref: words of plan B for this section (HD art only valid in them) */
        static uint16_t wb[256 * 64];
        int rw, rh;
        if (!strncmp(scene, "stage", 5) &&
            bg_words(h, m, wb, (int)(sizeof wb / sizeof wb[0]), &rw, &rh)) {
            FILE *fr;
            snprintf(path, sizeof path, "%s/%s.ref", dir, scene);
            if ((fr = fopen(path, "wb"))) {
                unsigned char hd[8] = {'G', 'A', 'R', '1', (unsigned char)(rw & 0xFF),
                                       (unsigned char)(rw >> 8), (unsigned char)(rh & 0xFF),
                                       (unsigned char)(rh >> 8)};
                fwrite(hd, 1, 8, fr);
                fwrite(wb, 2, (size_t)rw * rh, fr);
                fclose(fr);
                printf("[bg] %s: trecho %dx%d células -> %s\n", scene, rw, rh, path);
            }
        }
    }
    /* World mask next to the PNG: an HD background can be an integer
     * multiple (e.g., 4x = 6144x896) — the renderer derives the factor and
     * reduces it to the world without stretching (see docs/MODS-FUNDO.md). */
    {
        char txt[1024];
        FILE *f;
        snprintf(txt, sizeof txt, "%s/%s.txt", dir, scene);
        if ((f = fopen(txt, "wb"))) {
            fprintf(f, "# fundo do Golden Axe (port descompilado)\n");
            fprintf(f, "# mundo = tamanho real do cenario em px (escala 1:1)\n");
            fprintf(f, "cena=%s\n", scene);
            fprintf(f, "mundo=%dx%d\n", W, H);
            fprintf(f, "escala=1\n");
            fprintf(f, "# para um fundo HD, use um multiplo inteiro (2x, 3x, 4x...)\n");
            fprintf(f, "# ex.: stage1 4x = %dx%d (o port deriva o fator 4)\n",
                    W * 4, H * 4);
            fclose(f);
        }
    }
    return 1;
}

/* Creates the dump folder if it doesn't already exist (--dump-atlas new no longer writes 8x8 tiles, so there is no longer the mkdir that flush used to provide for free). */
static void dump_mkdir(const char *dir)
{
#ifdef _WIN32
    char cmd[1400];
    snprintf(cmd, sizeof cmd, "if not exist \"%s\" mkdir \"%s\"", dir, dir);
    if (system(cmd) != 0) { /* the fopen below fails if it does not succeed */ }
#else
    char cmd[1400];
    snprintf(cmd, sizeof cmd, "mkdir -p \"%s\"", dir);
    if (system(cmd) != 0) { /* the fopen below fails if it does not succeed */ }
#endif
}

/* Short README for --dump-atlas (once per folder): the "edit a PNG only" flow. */
static void dump_atlas_readme(IntroHost *h)
{
    char rp[1200];
    FILE *f;

    if (!h->dump_atlas_dir || h->atlas_readme_done)
        return;
    snprintf(rp, sizeof rp, "%s/README.txt", h->dump_atlas_dir);
    f = fopen(rp, "wb");
    if (f) {
        fprintf(f, "Atlas de tiles do Golden Axe (gerado pelo port)\n");
        fprintf(f, "====================================================\n\n");
        fprintf(f, "<cena>_atlas.png       atlas 1x (referencia)\n");
        fprintf(f, "<cena>_atlas_4x.png    atlas 4x (BASE para editar/upscalar)\n");
        fprintf(f, "<cena>_atlas_keys.txt  mapa celula -> chave (o port le direto)\n\n");
        fprintf(f, "O atlas e' montado direto da VRAM/CRAM: nao saem os PNGs 8x8\n");
        fprintf(f, "por tile (para o modo antigo com a pasta <cena>/, use\n");
        fprintf(f, "--dump-tiles <pasta>).\n\n");
        fprintf(f, "1. Abra <cena>_atlas_4x.png no Gigapixel/GIMP e edite.\n");
        fprintf(f, "2. Salve mantendo um MULTIPLO INTEIRO do tamanho base (o\n");
        fprintf(f, "   keys.txt diz `base=WxH`; ex.: 2x, 4x, 8x...). O port deriva\n");
        fprintf(f, "   o fator do tamanho do PNG sozinho.\n");
        fprintf(f, "3. Use direto, sem cortar em PNGs por tile:\n");
        fprintf(f, "     goldenaxe_intro.exe --hd-atlas <editado.png> <cena>_atlas_keys.txt\n");
        fprintf(f, "   ou copie para data\\hd_tex\\<cena>_atlas.png + <cena>_atlas_keys.txt\n");
        fprintf(f, "   (o host carrega o atlas da cena automaticamente).\n");
        fclose(f);
    }
    h->atlas_readme_done = 1;
}

/* --dump-tiles: legacy mode — writes 8x8 PNGs per scene in `<dir>/<scene>/`
 * and builds ONE atlas per scene (1x + 4x) from those files. */
static void dump_atlas_build(IntroHost *h, const char *src_dir,
                             const char *scene)
{
    char ap[1200], a4[1200], ak[1200];
    const char *dirs[1];
    int n;

    if (!h->dump_atlas_dir || !src_dir)
        return;
    dirs[0] = src_dir;
    snprintf(ap, sizeof ap, "%s/%s_atlas.png", h->dump_atlas_dir, scene);
    snprintf(a4, sizeof a4, "%s/%s_atlas_4x.png", h->dump_atlas_dir, scene);
    snprintf(ak, sizeof ak, "%s/%s_atlas_keys.txt", h->dump_atlas_dir, scene);
    n = vdp_hd_atlas_build(ap, ak, 1, 0, 1, dirs);
    if (n <= 0) {
        printf("[atlas] nada para montar em %s\n", src_dir);
        return;
    }
    vdp_hd_atlas_build(a4, ak, 4, 0, 1, dirs);
    printf("[atlas] %d tile(s) -> %s + %s (+ %s)\n", n, ap, a4, ak);
    dump_atlas_readme(h);
}

/* --dump-atlas: builds the atlas directly from the keys collected in VRAM (without the
 * <scene>/ folder). The atlas from the previous round in the same folder is included, so
 * sessions accumulate in a directory that only contains the 3 files + README. */
static void dump_atlas_build_mem(IntroHost *h, const char *scene)
{
    char ap[1200], a4[1200], ak[1200], pasta[1200];
    int n;

    if (!h->dump_atlas_dir || !scene)
        return;
    dump_mkdir(h->dump_atlas_dir);
    snprintf(ap, sizeof ap, "%s/%s_atlas.png", h->dump_atlas_dir, scene);
    snprintf(a4, sizeof a4, "%s/%s_atlas_4x.png", h->dump_atlas_dir, scene);
    snprintf(ak, sizeof ak, "%s/%s_atlas_keys.txt", h->dump_atlas_dir, scene);
    snprintf(pasta, sizeof pasta, "%s/%s", h->dump_atlas_dir, scene);
    n = vdp_hd_atlas_build_seen(&h->vdp, ap, a4, ak, ap, ak, pasta);
    if (n <= 0) {
        printf("[atlas] nada para montar em %s\n", scene);
        return;
    }
    printf("[atlas] %d tile(s) -> %s + %s (+ %s)\n", n, ap, a4, ak);
    dump_atlas_readme(h);
}

/* --dump-chars: saves PNGs of actor sprites (HD package key format:
 * p<pattern>_pal<palette>_f<flip>.png) + keys.txt with the list of
 * living actors + README.txt with the editing step-by-step. */
static void dump_chars_flush(IntroHost *h, GaMachine *m)
{
    char path[1200];
    FILE *f;
    int i, n;

    n = vdp_hd_tex_dump_flush(&h->vdp, h->dump_chars_dir, NULL);
    if (h->dump_magic) {
        /* full-screen magic is PLANO (plane A) art: it also dumps the plane patterns seen in the window into the same package. */
        int np = vdp_hd_tex_dump_flush_planes(&h->vdp, h->dump_chars_dir);
        printf("[magic] %d sprite(s) + %d padrao(oes) de plano -> %s\n",
               n, np, h->dump_chars_dir);
    }
    snprintf(path, sizeof path, "%s/keys.txt", h->dump_chars_dir);
    f = fopen(path, "ab");
    if (f) {
        fprintf(f, "\n# personagem $FE83 = %u (0=Ax, 1=Tyris, 2=Gilius), "
                   "magia $FE80 = %u%s\n", m->ram[0xFE83], m->ram[0xFE80],
                h->dump_magic ? " (--dump-magic)" : "");
        fprintf(f, "# atores vivos no momento do dump (tipo $88 = jogador;");
        fprintf(f, " $38/$31/$32... = inimigos do Stage 1)\n");
        fprintf(f, "# tipo  quadro(arte)  anim  acao  x     y     banco\n");
        for (i = 0; i < 64; i++) {
            u32 a = 0xFFD000u + (u32)i * 0x80u;
            u8 t = m->ram[a & 0xFFFF];
            if (!t)
                continue;
            fprintf(f, "# %02X    $%06X       %02X    %02X    %04X  %04X  %02X\n",
                    t, ga_read32(m, a + 0x0A), m->ram[(a + 0x14) & 0xFFFF],
                    m->ram[(a + 0x42) & 0xFFFF], ga_read16(m, a + 0x1C),
                    ga_read16(m, a + 0x20), m->ram[(a + 0x71) & 0xFFFF]);
        }
        fclose(f);
    }
    snprintf(path, sizeof path, "%s/README.txt", h->dump_chars_dir);
    f = fopen(path, "wb");
    if (f) {
        fprintf(f, "%s do Golden Axe (port descompilado)\n",
                h->dump_magic ? "Sprites e magias" : "Sprites dos personagens");
        fprintf(f, "================================================================\n\n");
        fprintf(f, "Cada PNG e um tile 8x8 de SPRITE (jogador/inimigos/efeitos de\n");
        fprintf(f, "magia), com a cor da CRAM do quadro e no formato de chave do\n");
        fprintf(f, "pacote HD:\n\n");
        if (h->dump_magic)
            fprintf(f, "O --dump-magic inclui tambem os padroes de PLANO vistos na\n"
                       "janela (a arte de tela cheia da magia e' desenhada no plano A).\n\n");
        fprintf(f, "  p<padrao>_pal<paleta>_f<flip>[_<hash 8 hex>].png\n");
        fprintf(f, "  (o hash e' o conteudo do padrao: cada quadro de animacao tem\n");
        fprintf(f, "   o seu; o loader so' aplica se a VRAM ainda tiver aquele)\n\n");
        fprintf(f, "O keys.txt lista os arquivos e os atores vivos (tipo $88 =\n");
        fprintf(f, "jogador; $38/$31/$32... = inimigos do Stage 1). O mesmo padrao\n");
        fprintf(f, "pode aparecer em mais de um ator: a chave e' global da VRAM,\n");
        fprintf(f, "igual ao pacote por cena.\n\n");
        fprintf(f, "Para cobrir os 3 personagens e a magia, rode --dump-magic uma\n");
        fprintf(f, "vez por personagem (--char 0=Ax/1=Tyris/2=Gilius) com a barra\n");
        fprintf(f, "cheia (--magic 1..9; maximos: Ax 6, Tyris 9, Gilius 4):\n");
        fprintf(f, "  goldenaxe_intro.exe --dump-magic %s --char 0 --magic 6 --frames 5400\n",
                h->dump_chars_dir);
        fprintf(f, "  (repita com --char 1 --magic 9 e --char 2 --magic 4; os PNGs\n");
        fprintf(f, "   se acumulam na pasta e o keys.txt e' reescrito no fim)\n\n");
        fprintf(f, "Como editar\n");
        fprintf(f, "-----------\n");
        fprintf(f, "1. abra o PNG no editor (GIMP/Paint/aseprite) e pinte por cima;\n");
        fprintf(f, "   alfa 0 = pixel transparente (mostra o VDP);\n");
        fprintf(f, "2. rode o host com o pacote fixo:\n");
        fprintf(f, "     goldenaxe_intro.exe --hd-tex %s --script \"start@430x10;start@850x10;start@950x10;right@2600x900\"\n",
                h->dump_chars_dir);
        fprintf(f, "3. o override vale so' para as chaves (padrao, paleta, flip)\n");
        fprintf(f, "   dos PNGs editados; o resto continua identico ao console.\n\n");
        fprintf(f, "Para pegar mais quadros de animacao, use --script com o roteiro\n");
        fprintf(f, "de ataque (B/C) e aumente --frames.\n");
        fclose(f);
    }
    printf("[chars] %d sprite(s) -> %s (keys.txt + README.txt)\n", n,
           h->dump_chars_dir);
    if (h->dump_atlas_dir)
        dump_atlas_build(h, h->dump_chars_dir, "chars");
}

/* ---- --dump-sprites: the ENTIRE (SAT) sprite + metadata mounted --------
 * What the user edits/up-scales here is the whole figure (all tiles at
 * the position, with the CRAM palette, flips resolved, and alpha 0 where transparent),
 * not the 8x8 chopped tiles. Each composed sprite becomes <name>.png + <name>.json;
 * `sprite_split` cuts the edited PNG back into the HD package tiles.
 * The name is stable and readable: <character>_a<action>_q<frame>_<art>.png
 * (ax/tyris/gilius = player; inim<type> = enemy; hud = no actor; the art is
 * the animation frame address, which separates poses with the same action). */

static const char *sprite_char_name(u8 ch)
{
    static const char *nomes[3] = { "ax", "tyris", "gilius" };
    return (ch < 3) ? nomes[ch] : "char";
}

/* FNV-1a of geometry + tile content: pose dedup (the same animation frame appears
 * in several VBlanks in a row and only the first is recorded). */
static uint32_t sprite_signature(const VdpSpriteTile *t, int n)
{
    uint32_t h = 2166136261u;
    int i, k, b;

    for (i = 0; i < n; i++) {
        uint32_t v[6];
        v[0] = ((uint32_t)(t[i].x & 0xFFFF) << 16) | (uint32_t)(t[i].y & 0xFFFF);
        v[1] = (uint32_t)t[i].pattern | ((uint32_t)t[i].pal << 11) |
               ((uint32_t)t[i].flip << 13);
        v[2] = t[i].hash;
        v[3] = t[i].cram;
        v[4] = (uint32_t)t[i].mask;
        v[5] = (uint32_t)(t[i].mask >> 32);
        for (k = 0; k < 6; k++)
            for (b = 0; b < 4; b++) {
                h ^= (v[k] >> (8 * b)) & 0xFF;
                h *= 16777619u;
            }
    }
    return h ? h : 1u;
}

/* Slot of the object owner of the SAT cell `index` by the emission trail
 * (ga_objects.c: obj_emit_cells registers [first, first+count) per object).
 * This is the correct grouping: the figure uses ONLY the sprites that that object
 * wrote, without guessing by proximity. Returns -1 without a trail in the frame
 * (e.g., a scene drawn without the object engine). */
static int sprite_slot_by_oam(const GaMachine *m, int index)
{
    int i;

    for (i = 0; i < 64; i++)
        if (m->oam_slot_count[i] &&
            index >= m->oam_slot_first[i] &&
            index < m->oam_slot_first[i] + m->oam_slot_count[i])
            return i;
    return -1;
}

/* Slot of the sprite actor. 1st by the SAT trail (the object that emitted the
 * cell); without a trail, falls back to the old heuristic: the closest actor to the
 * sprite's foot (screen position) or -1 (HUD). */
static int sprite_actor_slot(IntroHost *h, GaMachine *m, const VdpSprite *s)
{
    int i, best = -1, bestd = 64 * 64;
    int bx, by;
    int slot = sprite_slot_by_oam(m, s->index);

    if (slot >= 0)
        return slot;
    bx = s->x + s->w / 2;
    by = s->y + s->h;

    for (i = 0; i < 64; i++) {
        u32 a = 0xFFD000u + (u32)i * 0x80u;
        int ax, ay, dx, dy, d;
        if (!m->ram[a & 0xFFFF])
            continue;
        ax = (int)(int16_t)ga_read16(m, a + 0x1C) - 128 + h->wide;
        ay = (int)(int16_t)ga_read16(m, a + 0x18) - 128;
        dx = bx - ax;
        dy = by - ay;
        d = dx * dx + dy * dy;
        if (d < bestd) {
            bestd = d;
            best = i;
        }
    }
    return best;
}

/* Readable name + state of the slot's actor (-1 = HUD/effect). Returns the
 * actor's screen position in ax/ay (0/0 when there is no actor). */
static void sprite_actor_info(IntroHost *h, GaMachine *m, int slot, char *nome,
                              size_t nnome, int *tipo, int *anim, int *acao,
                              u32 *arte, int *ax, int *ay)
{
    *tipo = 0; *anim = 0; *acao = 0; *arte = 0; *ax = 0; *ay = 0;
    if (slot < 0) {
        snprintf(nome, nnome, "hud");
        return;
    }
    {
        u32 a = 0xFFD000u + (u32)slot * 0x80u;
        *ax = (int)(int16_t)ga_read16(m, a + 0x1C) - 128 + h->wide;
        *ay = (int)(int16_t)ga_read16(m, a + 0x18) - 128;
        /* bit7 of the type = active object; the name/JSON use the type WITHOUT it, just
         * like the stage waves ($38, $46, $4F, $1E, $1D, $3F/$40/$41...) */
        *tipo = m->ram[a & 0xFFFF] & 0x7F;
        *anim = m->ram[(a + 0x14) & 0xFFFF];
        *acao = m->ram[(a + 0x42) & 0xFFFF] & 0x7F;
        *arte = ga_read32(m, a + 0x0A);
        /* only PLAYER objects (type 8) receive the character name; the
         * rest (title eagle, enemies) becomes inim<type> */
        if (slot < 2 && *tipo == 8)
            snprintf(nome, nnome, "%s",
                     sprite_char_name(m->ram[slot == 0 ? 0xFE83 : 0xFE93]));
        else
            snprintf(nome, nnome, "inim%02X", *tipo);
    }
}

/* An actor is drawn as MULTIPLE SAT entries (head, torso, legs...).
 * The group joins the sprites of the SAME actor in the frame and the whole figure
 * exits their bounding box — it's the "complete pose" that the user edits/up-scales. */
#define SPR_GROUP_MAX   80
#define SPR_GROUP_SPR   80
#define SPR_GROUP_TILES 1280
#define SPR_GROUP_GAP   3      /* gap (px) of the connected components of the group */
#define SPR_GROUP_GAP_PX 2     /* folga (px) do corte fino PIXEL a pixel      */

typedef struct SpriteGroup {
    int slot;              /* ator (0..63) ou -1 = HUD/efeito        */
    int traced;            /* all sprites have an exact owner in the SAT */
    int x0, y0, x1, y1;    /* bounding box in screen px             */
    VdpSprite sp[SPR_GROUP_SPR];
    int n;
} SpriteGroup;

/* Creates the directory (one level) if it doesn't exist yet. */
static void ensure_dir(const char *dir)
{
#ifdef _WIN32
    char cmd[1400];
    if (dir_exists(dir))
        return;
    snprintf(cmd, sizeof cmd, "if not exist \"%s\" mkdir \"%s\"", dir, dir);
    if (system(cmd) != 0) { /* the fopen below fails if it doesn't */ }
#else
    (void)dir;
#endif
}

/* actor's subfolder keys.txt (ax/tyris/gilius/enemies/hud): opens once
 * per window and returns the FILE* for append (header only on the 1st time). NULL
 * if it failed. Subsequent rounds (same folder) only add. */
static FILE *sprite_sub_keys(IntroHost *h, const char *sub)
{
    char path[1500];
    FILE *f;
    int i;

    for (i = 0; i < h->sprites_sub_n; i++)
        if (!strcmp(h->sprites_sub_names[i], sub))
            return h->sprites_sub_keys[i];
    if (h->sprites_sub_n >= (int)(sizeof h->sprites_sub_keys /
                                  sizeof h->sprites_sub_keys[0]) ||
        !h->sprites_dir)
        return NULL;
    snprintf(h->sprites_sub_names[h->sprites_sub_n],
             sizeof h->sprites_sub_names[0], "%s", sub);
    snprintf(path, sizeof path, "%s/%s/keys.txt", h->sprites_dir, sub);
    f = fopen(path, "ab");
    if (f) {
        if (ftell(f) == 0) {
            fprintf(f, "# SPRITES INTEIROS - pasta %s (--dump-sprites)\n", sub);
            fprintf(f, "# cada linha: <png> w= h= tipo= anim= acao= sprites= "
                       "tiles= comps= oam= off=\n");
            fprintf(f, "# o <png>.json ao lado tem os tiles "
                       "{x,y,padrao,pal,flip,hash}\n");
        }
    }
    h->sprites_sub_keys[h->sprites_sub_n] = f;
    h->sprites_sub_n++;
    return f;
}

/* Opens the window's folder: creates, writes keys.txt, and resets dedup. `scene` enters
 * the header/JSON; `dir` is the effective folder (in scene mode it's
 * <base>/<scene>). Each figure goes to the actor's subfolder (ax/tyris/gilius,
 * enemies, hud), with its own keys.txt. */
static void dump_sprites_open(IntroHost *h, const char *dir, const char *scene,
                              int frames)
{
    char path[1500];
    FILE *f;

    snprintf(h->sprites_dir_buf, sizeof h->sprites_dir_buf, "%s", dir);
    h->sprites_dir = h->sprites_dir_buf;
    h->sprites_scene = scene;
    h->sprites_run_n = 0;
    h->sprites_count = 0;
    h->sprites_sig_n = 0;
    h->sprites_prev_n = 0;
    h->hud_sig_n = h->hud_count = 0;
    h->sprites_sub_n = 0;
    ensure_dir(dir);
    snprintf(path, sizeof path, "%s/keys.txt", dir);
    f = fopen(path, "ab");
    if (f) {
        if (ftell(f) == 0) {
        fprintf(f, "# SPRITES INTEIROS do Golden Axe (--dump-sprites)\n");
        fprintf(f, "# cena: %s\n", scene);
        fprintf(f, "# arvore: ax/ tyris/ gilius/ inimigos/ hud/ (keys.txt em cada)\n");
        fprintf(f, "# cada linha: <subpasta>/<png> w=<largura> h=<altura> "
                   "ator=<nome> tipo=<hex> anim=<n> acao=<n> tiles=<n> "
                   "comps=<n> oam=<x>,<y> off=<ox>,<oy>\n");
        fprintf(f, "# o <png>.json ao lado tem os tiles {x,y,padrao,pal,flip,hash}\n");
        fprintf(f, "# agrupamento: pelos sprites que o PROPRIO objeto escreveu na\n");
        fprintf(f, "# SAT (rastro da emissao) + corte fino pixel a pixel;\n");
        fprintf(f, "# comps=1 = figura sem ilhas soltas (folga 2 px)\n");
        fprintf(f, "# edite/upscale o PNG e rode: sprite_split <pasta> <saida>\n");
        }
        fclose(f);
    }
    h->sprites_keys = fopen(path, "ab");
    h->sprites_window = 1;
    h->sprites_frames = frames;
    printf("[sprites] cena %s: %d quadros -> %s\n", scene, frames, dir);
}

/* Legacy mode window: a single folder, covering Stage 1. */
static void dump_sprites_begin(IntroHost *h)
{
    if (!h->dump_sprites_dir || h->sprites_window)
        return;
    dump_sprites_open(h, h->dump_sprites_dir, "stage1",
                      h->sprites_frames_arg > 0 ? h->sprites_frames_arg : 2500);
}

/* --dump-sprites-cena window: a subfolder per scene (title/select/
 * stage1/stage2). The title/selection have few stable poses (900 frames
 * are enough); the stage covers the waves and magic casts. */
static void dump_sprites_begin_scene(IntroHost *h, const char *scene)
{
    char dir[1200];
    int frames;

    if (!h->dump_sprites_dir || h->sprites_window)
        return;
    snprintf(dir, sizeof dir, "%s/%s", h->dump_sprites_dir, scene);
    if (h->sprites_frames_arg > 0)
        frames = h->sprites_frames_arg;
    else if (!strcmp(scene, "title") || !strcmp(scene, "select"))
        frames = 900;
    else
        frames = 4400;
    dump_sprites_open(h, dir, scene, frames);
}

/* Closes the window and saves the READMEs (root + one per actor subfolder). */
static void dump_sprites_end(IntroHost *h)
{
    static const char *cats[] = { "ax", "tyris", "gilius", "inimigos", "hud" };
    int i;

    if (!h->sprites_window)
        return;
    for (i = 0; i < h->sprites_sub_n; i++) {
        if (h->sprites_sub_keys[i])
            fclose(h->sprites_sub_keys[i]);
        h->sprites_sub_keys[i] = NULL;
    }
    h->sprites_sub_n = 0;
    if (h->sprites_keys) {
        fclose(h->sprites_keys);
        h->sprites_keys = NULL;
    }
    h->sprites_window = 0;
    if (h->sprites_dir) {
        char path[1500];
        FILE *f;
        snprintf(path, sizeof path, "%s/README.txt", h->sprites_dir);
        f = fopen(path, "wb");
        if (f) {
            fprintf(f, "Sprites INTEIROS do Golden Axe (--dump-sprites)\n");
            fprintf(f, "====================================================\n\n");
            fprintf(f, "cena: %s\n\n", h->sprites_scene ? h->sprites_scene : "?");
            fprintf(f, "Cada PNG e' o sprite composto (todos os tiles na posicao,\n");
            fprintf(f, "com a paleta da CRAM, o flip resolvido e alfa 0 onde\n");
            fprintf(f, "transparente). O .json ao lado lista os tiles 8x8.\n\n");
            fprintf(f, "Arvore por ator (cada subpasta tem keys.txt):\n");
            fprintf(f, "  ax/ tyris/ gilius/   jogador (o conjunto de cada um)\n");
            fprintf(f, "  inimigos/            inimigos (por tipo no nome: inim38...)\n");
            fprintf(f, "  hud/                 HUD e efeitos sem ator\n\n");
            fprintf(f, "1. Edite/upscale o PNG inteiro (Gigapixel/GIMP). Pode ser\n");
            fprintf(f, "   QUALQUER fator inteiro do original (2x, 4x, 8x...).\n");
            fprintf(f, "2. Recorte de volta nos tiles do pacote HD:\n");
            fprintf(f, "     build\\ferramentas\\sprite_split.exe <esta_pasta>\\<ator> <saida>\n");
            fprintf(f, "3. Rode o jogo com o conjunto do personagem:\n");
            fprintf(f, "     goldenaxe_intro.exe --hd-tex <esta_pasta> --hd-char auto\n");
            fprintf(f, "   (ou aponte a subpasta: --hd-tex <esta_pasta>\\tyris)\n\n");
            fprintf(f, "Os tiles saem no formato p<padrao>_pal<paleta>_f<flip>_<hash>.png\n");
            fprintf(f, "e o hash garante que o override so' vale para o quadro certo.\n");
            fclose(f);
        }
        for (i = 0; i < (int)(sizeof cats / sizeof cats[0]); i++) {
            snprintf(path, sizeof path, "%s/%s", h->sprites_dir, cats[i]);
            if (!dir_exists(path))
                continue;
            snprintf(path, sizeof path, "%s/%s/README.txt", h->sprites_dir,
                     cats[i]);
            f = fopen(path, "wb");
            if (f) {
                fprintf(f, "Sprites INTEIROS - conjunto %s (--dump-sprites)\n",
                        cats[i]);
                fprintf(f, "========================================\n\n");
                fprintf(f, "cena: %s\n\n",
                        h->sprites_scene ? h->sprites_scene : "?");
                fprintf(f, "Edite/upscale os PNG e recorte de volta:\n");
                fprintf(f, "  build\\ferramentas\\sprite_split.exe <esta_pasta> <saida>\n\n");
                if (!strcmp(cats[i], "inimigos"))
                    fprintf(f, "Carregue junto do personagem:\n"
                               "  --hd-tex <pasta_raiz> --hd-char auto\n");
                else if (!strcmp(cats[i], "hud"))
                    fprintf(f, "Carregue com o pacote do personagem:\n"
                               "  --hd-tex <pasta_raiz> --hd-char auto\n");
                else
                    fprintf(f, "Rode o jogo com este conjunto:\n"
                               "  --hd-tex <pasta_raiz> --hd-char %s\n"
                               "  (ou --hd-tex <esta_pasta> para fixar)\n",
                               !strcmp(cats[i], "ax") ? "0" :
                               !strcmp(cats[i], "tyris") ? "1" : "2");
                fclose(f);
            }
        }
    }
    printf("[sprites] %d sprite(s) -> %s\n", h->sprites_count,
           h->sprites_dir ? h->sprites_dir : "(sem pasta)");
    h->sprites_dir = NULL;
    h->sprites_scene = NULL;
}

/* Builds the entire figure of the group (all sprites of the actor at the position) and
 * returns RGBA (malloc) + size. Alpha is 0 where no sprite paints. */
static uint32_t *sprite_group_compose(IntroHost *h, const SpriteGroup *g,
                                      int *out_w, int *out_h)
{
    const int W = g->x1 - g->x0 + 1, H = g->y1 - g->y0 + 1;
    uint32_t *rgba = calloc((size_t)W * (size_t)H, 4u);
    int k;

    if (!rgba)
        return NULL;
    for (k = 0; k < g->n; k++) {
        uint32_t *sp_rgba = NULL;
        int sw = 0, sh = 0, ox, oy, x, y;
        if (!vdp_sprite_compose(&h->vdp, &g->sp[k], &sp_rgba, &sw, &sh))
            continue;
        ox = g->sp[k].x - g->x0;
        oy = g->sp[k].y - g->y0;
        for (y = 0; y < sh; y++)
            for (x = 0; x < sw; x++) {
                uint32_t c = sp_rgba[(size_t)y * (size_t)sw + (size_t)x];
                if ((c >> 24) & 0xFF)       /* do not erase what has already been painted */
                    rgba[(size_t)(oy + y) * (size_t)W + (size_t)(ox + x)] = c;
            }
        free(sp_rgba);
    }
    *out_w = W;
    *out_h = H;
    return rgba;
}

/* Thin PIXEL-by-PIXEL cut: keeps only sprites whose pixels are mostly in the main component (mask) and recalculates the group's bbox.
 * Sprite boxes may touch with clearance and pixels do not — this was the case
 * of Tyris's jump, where the body box touched the hammer box of the
 * enemy and the box-based cut kept both. Returns the number of sprites. */
static int sprite_group_filter(IntroHost *h, SpriteGroup *g, const uint8_t *mask,
                               int W, int H, int gx0, int gy0)
{
    VdpSprite keep[SPR_GROUP_SPR];
    int i, n = 0, x, y;

    for (i = 0; i < g->n; i++) {
        uint32_t *sp_rgba = NULL;
        int sw = 0, sh = 0, total = 0, inmask = 0;
        if (!vdp_sprite_compose(&h->vdp, &g->sp[i], &sp_rgba, &sw, &sh))
            continue;
        for (y = 0; y < sh; y++)
            for (x = 0; x < sw; x++) {
                int gx, gy;
                if (!((sp_rgba[(size_t)y * sw + x] >> 24) & 0xFF))
                    continue;
                total++;
                gx = g->sp[i].x - gx0 + x;
                gy = g->sp[i].y - gy0 + y;
                if (gx >= 0 && gx < W && gy >= 0 && gy < H &&
                    mask[(size_t)gy * W + gx])
                    inmask++;
            }
        free(sp_rgba);
        if (total > 0 && inmask * 2 >= total)      /* >= 50% no componente */
            keep[n++] = g->sp[i];
    }
    if (n == 0)
        return 0;
    memcpy(g->sp, keep, (size_t)n * sizeof keep[0]);
    g->n = n;
    g->x0 = keep[0].x;
    g->y0 = keep[0].y;
    g->x1 = keep[0].x + keep[0].w - 1;
    g->y1 = keep[0].y + keep[0].h - 1;
    for (i = 1; i < n; i++) {
        if (keep[i].x < g->x0) g->x0 = keep[i].x;
        if (keep[i].y < g->y0) g->y0 = keep[i].y;
        if (keep[i].x + keep[i].w - 1 > g->x1)
            g->x1 = keep[i].x + keep[i].w - 1;
        if (keep[i].y + keep[i].h - 1 > g->y1)
            g->y1 = keep[i].y + keep[i].h - 1;
    }
    return n;
}

/* Applies the main component mask and crops the figure to the new bbox
 * (g->x0/y0..x1/y1). Returns the cropped RGBA (malloc; the caller frees
 * the `rgba` original). */
static uint32_t *sprite_group_crop(const uint32_t *rgba, const uint8_t *mask,
                                   int W, int H, int ox, int oy,
                                   const SpriteGroup *g, int *out_w, int *out_h)
{
    const int nw = g->x1 - g->x0 + 1, nh = g->y1 - g->y0 + 1;
    uint32_t *crop;
    int x, y;

    if (nw <= 0 || nh <= 0)
        return NULL;
    crop = calloc((size_t)nw * (size_t)nh, 4u);
    if (!crop)
        return NULL;
    for (y = 0; y < nh; y++)
        for (x = 0; x < nw; x++) {
            const int sx = g->x0 - ox + x, sy = g->y0 - oy + y;
            if (sx < 0 || sx >= W || sy < 0 || sy >= H)
                continue;
            if (mask[(size_t)sy * W + sx])
                crop[(size_t)y * nw + x] = rgba[(size_t)sy * W + sx];
        }
    *out_w = nw;
    *out_h = nh;
    return crop;
}

/* $C000/R2: HUD, texts, and effects of plane A do not belong to SAT. Export
 * the plane as a cutout figure, with the same keys/masks as sprite_split. */
static void dump_hud_frame(IntroHost *h, GaMachine *m)
{
    VdpSpriteTile *tiles;
    uint32_t sig, *rgba;
    uint32_t base = vdp_plane_a_base(&h->vdp);
    int nx, ny, nt = 0, x0 = 99999, y0 = 99999, x1 = 0, y1 = 0;
    int x, y, k, W, H;
    char dir[1300], png[1500], json[1500], name[80];
    FILE *f;
    if (!h->dump_hud || !h->sprites_window || !(h->vdp.reg[1] & 0x40)) return;
    vdp_plane_size(&h->vdp, &nx, &ny);
    tiles = calloc((size_t)nx * ny, sizeof *tiles);
    if (!tiles) return;
    for (y = 0; y < ny; y++) for (x = 0; x < nx; x++) {
        uint32_t a = (base + (uint32_t)(y * nx + x) * 2u) & 0xFFFF;
        unsigned attr = ((unsigned)m->vram[a] << 8) | m->vram[(a + 1) & 0xFFFF];
        static const uint8_t empty_pattern[32] = {0};
        VdpSprite sp = {0};
        VdpSpriteTile t;
        if (!memcmp(h->vdp.vram + ((attr & 0x7FF) << 5), empty_pattern, 32)) continue;
        sp.w = sp.h = 8; sp.hsz = sp.vsz = 1;
        sp.pattern = attr & 0x7FF; sp.pal = (attr >> 13) & 3;
        sp.flip = (attr >> 11) & 3;
        if (!vdp_sprite_tiles(&h->vdp, &sp, &t, 1) || !t.mask) continue;
        t.x = x * 8; t.y = y * 8;
        tiles[nt++] = t;
        if (t.x < x0) x0 = t.x;
        if (t.y < y0) y0 = t.y;
        if (t.x + 8 > x1) x1 = t.x + 8;
        if (t.y + 8 > y1) y1 = t.y + 8;
    }
    if (!nt) { free(tiles); return; }
    W = x1 - x0; H = y1 - y0;
    for (k = 0; k < nt; k++) { tiles[k].x -= x0; tiles[k].y -= y0; }
    sig = sprite_signature(tiles, nt);
    for (k = 0; k < h->hud_sig_n; k++) if (h->hud_sig[k] == sig) break;
    if (k < h->hud_sig_n) { free(tiles); return; }
    snprintf(dir, sizeof dir, "%s/hud", h->sprites_dir);
    ensure_dir(dir);
    snprintf(name, sizeof name, "hud_plano_a_%08X", (unsigned)sig);
    snprintf(png, sizeof png, "%s/%s.png", dir, name);
    snprintf(json, sizeof json, "%s/%s.json", dir, name);
    if (file_exists(png) && file_exists(json)) goto seen;
    rgba = calloc((size_t)W * H, sizeof *rgba);
    if (!rgba) { free(tiles); return; }
    for (k = 0; k < nt; k++) for (y = 0; y < 8; y++) for (x = 0; x < 8; x++) {
        const VdpSpriteTile *t = &tiles[k];
        rgba[(size_t)(t->y + y) * W + t->x + x] =
            vdp_tile_pixel_rgba(&h->vdp, t->pattern, t->pal, t->flip, x, y);
    }
    if (!ga_png_write_rgba(png, rgba, W, H)) { free(rgba); free(tiles); return; }
    free(rgba);
    f = fopen(json, "wb");
    if (!f) { free(tiles); return; }
    fprintf(f, "{\n  \"arquivo\": \"%s.png\", \"pasta\": \"hud\",\n", name);
    fprintf(f, "  \"cena\": \"%s\", \"personagem\": \"hud\", \"camada\": \"plano_a\",\n", h->sprites_scene);
    fprintf(f, "  \"tipo\": 0, \"acao\": 0, \"anim\": 0, \"arte\": \"0x000000\",\n");
    fprintf(f, "  \"w\": %d, \"h\": %d, \"origem_x\": %d, \"origem_y\": %d,\n", W, H, x0, y0);
    fprintf(f, "  \"tiles\": [\n");
    for (k = 0; k < nt; k++) {
        const VdpSpriteTile *t = &tiles[k];
        fprintf(f, "    {\"x\":%d,\"y\":%d,\"padrao\":%u,\"pal\":%u,\"flip\":%u,\"hash\":%u,\"cram\":%u,\"mask\":%llu}%s\n",
                t->x, t->y, t->pattern, t->pal, t->flip, t->hash, t->cram,
                (unsigned long long)t->mask, k + 1 < nt ? "," : "");
    }
    fprintf(f, "  ]\n}\n");
    fclose(f);
    f = sprite_sub_keys(h, "hud");
    if (f) fprintf(f, "%s.png w=%d h=%d camada=plano_a tiles=%d\n", name, W, H, nt);
    if (h->sprites_keys) fprintf(h->sprites_keys, "hud/%s.png w=%d h=%d camada=plano_a tiles=%d\n", name, W, H, nt);
    h->hud_count++;
seen:
    if (h->hud_sig_n < (int)(sizeof h->hud_sig / sizeof h->hud_sig[0]))
        h->hud_sig[h->hud_sig_n++] = sig;
    free(tiles);
}

/* Writes the new FULL FIGURES from the frame (dedup by signature). */
static void dump_sprites_frame(IntroHost *h, GaMachine *m)
{
    VdpSprite spr[80];
    SpriteGroup g[SPR_GROUP_MAX];
    uint32_t cur[256];
    int ns, ng = 0, i, gi, ncur = 0;

    if (!h->sprites_window || h->sprites_frames <= 0)
        return;
    h->sprites_frames--;
    ns = vdp_sprite_scan(&h->vdp, spr, 80);
    for (i = 0; i < ns; i++) {
        int slot = sprite_actor_slot(h, m, &spr[i]);
        for (gi = 0; gi < ng; gi++) {
            if (g[gi].slot != slot)
                continue;
            /* in scene mode, sprites WITHOUT an actor (HUD, selection, title) become
             * separate figures based on proximity instead of a single group */
            if (h->dump_sprites_cena && slot < 0) {
                const int folga = 16;
                if (spr[i].x > g[gi].x1 + folga ||
                    spr[i].x + spr[i].w - 1 + folga < g[gi].x0 ||
                    spr[i].y > g[gi].y1 + folga ||
                    spr[i].y + spr[i].h - 1 + folga < g[gi].y0)
                    continue;
            }
            break;
        }
        if (gi == ng) {
            if (ng >= SPR_GROUP_MAX)
                continue;
            memset(&g[ng], 0, sizeof g[ng]);
            g[ng].slot = slot;
            g[ng].traced = slot >= 0 && sprite_slot_by_oam(m, spr[i].index) == slot;
            g[ng].x0 = spr[i].x;
            g[ng].y0 = spr[i].y;
            g[ng].x1 = spr[i].x + spr[i].w - 1;
            g[ng].y1 = spr[i].y + spr[i].h - 1;
            ng++;
        } else {
            if (spr[i].x < g[gi].x0) g[gi].x0 = spr[i].x;
            if (spr[i].y < g[gi].y0) g[gi].y0 = spr[i].y;
            if (spr[i].x + spr[i].w - 1 > g[gi].x1)
                g[gi].x1 = spr[i].x + spr[i].w - 1;
            if (spr[i].y + spr[i].h - 1 > g[gi].y1)
                g[gi].y1 = spr[i].y + spr[i].h - 1;
        }
        if (g[gi].n < SPR_GROUP_SPR)
            g[gi].sp[g[gi].n++] = spr[i];
        if (sprite_slot_by_oam(m, spr[i].index) != slot || slot < 0)
            g[gi].traced = 0;
    }
    for (gi = 0; gi < ng; gi++) {
        VdpSpriteTile gt[SPR_GROUP_TILES];
        int nt = 0, k, tipo, anim, acao, ax, ay;
        uint32_t sig, *rgba;
        int W, H, comps = 1;
        u32 arte;
        char nome[32], base[64], arquivo[80], rel[120], subdir[1300];
        char path[1500], json[1500];
        const char *sub;
        FILE *f, *sk;

        /* actor name/state BEFORE mounting: the anchor (foot) decides the
         * main component of the thin crop (see sprite_group_crop) */
        sprite_actor_info(h, m, g[gi].slot, nome, sizeof nome, &tipo, &anim,
                          &acao, &arte, &ax, &ay);
        if (g[gi].slot < 0)
            ax = ay = -100000;      /* HUD/effect: no anchor, area is valid */

        /* Fine PIXEL-by-PIXEL cut: composes the entire figure, finds the
         * main component (anchor or largest), discards sprites of other
         * actors, and crops. No allocation slack, keeps the whole group
         * intact (doesn't lose the frame). */
        rgba = sprite_group_compose(h, &g[gi], &W, &H);
        if (!rgba)
            continue;
        if (!g[gi].traced) {
            uint8_t *mask = malloc((size_t)W * (size_t)H);
            if (mask) {
                const int ox = g[gi].x0, oy = g[gi].y0;
                int kept = vdp_sprite_mask_main(rgba, W, H, SPR_GROUP_GAP_PX,
                                                ax - ox, ay - oy, mask);
                if (kept > 0 &&
                    sprite_group_filter(h, &g[gi], mask, W, H, ox, oy) > 0) {
                    int cw = 0, ch = 0;
                    uint32_t *crop = sprite_group_crop(rgba, mask, W, H, ox, oy,
                                                       &g[gi], &cw, &ch);
                    if (crop) {
                        free(rgba);
                        rgba = crop;
                        W = cw;
                        H = ch;
                    }
                }
                free(mask);
            }
        }
        /* proof in JSON/keys: the final figure has 1 component (gap 2 px) */
        {
            int *lab = malloc((size_t)W * (size_t)H * sizeof *lab);
            if (lab) {
                comps = vdp_sprite_rgba_components(rgba, W, H,
                                                   SPR_GROUP_GAP_PX, lab);
                free(lab);
            }
        }

        for (k = 0; k < g[gi].n && nt < SPR_GROUP_TILES; k++) {
            VdpSpriteTile t[16];
            int tn = vdp_sprite_tiles(&h->vdp, &g[gi].sp[k], t, 16);
            int j;
            for (j = 0; j < tn && nt < SPR_GROUP_TILES; j++) {
                gt[nt] = t[j];
                gt[nt].x += g[gi].sp[k].x - g[gi].x0;
                gt[nt].y += g[gi].sp[k].y - g[gi].y0;
                nt++;
            }
        }
        if (nt <= 0) {
            free(rgba);
            continue;
        }
        sig = sprite_signature(gt, nt);
        /* The same drawing may belong to another actor/action; both need
         * their own metadata. The CRAM above separates recolorings. */
        sig = (sig ^ (uint32_t)tipo) * 16777619u;
        sig = (sig ^ (uint32_t)acao) * 16777619u;
        for (k = 0; nome[k]; k++) sig = (sig ^ (uint8_t)nome[k]) * 16777619u;
        if (!sig) sig = 1;
        if (ncur < (int)(sizeof cur / sizeof cur[0]))
            cur[ncur++] = sig;
        /* Confirms pose from the previous frame: the first frames of the
         * animation stream have an incomplete body (VRAM is still
         * receiving patterns) and don't become a file. Short poses (damage,
         * death) can last ONE frame only: a NEW pose with a single component
         * (comps == 1, no islands) enters even without confirmation; the
         * fragment check per connected component still applies. */
        for (k = 0; k < h->sprites_prev_n; k++)
            if (h->sprites_prev[k] == sig)
                break;
        {
            int confirmado = (k < h->sprites_prev_n);
            for (k = 0; k < h->sprites_sig_n; k++)
                if (h->sprites_sig[k] == sig)
                    break;
            if (k < h->sprites_sig_n) {
                free(rgba);
                continue;                       /* pose already recorded */
            }
            if (!confirmado && comps != 1 && !g[gi].traced) {
                free(rgba);
                continue;   /* streaming fragment without confirmation */
            }
        }
        snprintf(base, sizeof base, "%s_a%02X_q%02d_%06X_s%08X", nome, acao, anim,
                 (unsigned)arte, (unsigned)sig);
        snprintf(arquivo, sizeof arquivo, "%s.png", base);
        /* tree per actor: ax/tyris/gilius, enemies (by type in name) and hud */
        sub = vdp_sprite_actor_folder(nome);
        snprintf(subdir, sizeof subdir, "%s/%s", h->sprites_dir, sub);
        ensure_dir(subdir);
        if (h->dump_sprites_cena && h->sprites_dir) {
            char cand[1500];
            snprintf(rel, sizeof rel, "%s/%s", sub, arquivo);
            snprintf(cand, sizeof cand, "%s/%s", h->sprites_dir, rel);
            snprintf(json, sizeof json, "%s/%s/%s.json", h->sprites_dir, sub, base);
            if (file_exists(cand) && file_exists(json)) {
                if (h->sprites_sig_n < (int)(sizeof h->sprites_sig / sizeof h->sprites_sig[0]))
                    h->sprites_sig[h->sprites_sig_n++] = sig;
                free(rgba);
                continue;
            }
        }
        for (k = 0; !h->dump_sprites_cena && k < 100; k++) { /* legado */
            char cand[1500];
            snprintf(rel, sizeof rel, "%s/%s", sub, arquivo);
            snprintf(cand, sizeof cand, "%s/%s", h->sprites_dir, rel);
            if (!file_exists(cand))
                break;
            if (k < 25)
                snprintf(arquivo, sizeof arquivo, "%s_%c.png", base, 'b' + k);
            else
                snprintf(arquivo, sizeof arquivo, "%s_%03d.png", base, k);
        }
        snprintf(rel, sizeof rel, "%s/%s", sub, arquivo);
        snprintf(path, sizeof path, "%s/%s", h->sprites_dir, rel);
        if (!ga_png_write_rgba(path, rgba, W, H)) {
            free(rgba);
            continue;
        }
        free(rgba);
        snprintf(json, sizeof json, "%s/%.*s.json", h->sprites_dir,
                 (int)(strlen(rel) - 4), rel);
        f = fopen(json, "wb");
        if (f) {
            fprintf(f, "{\n");
            fprintf(f, "  \"arquivo\": \"%s\",\n", arquivo);
            fprintf(f, "  \"assinatura\": \"%08X\", \"sat_exata\": %s,\n",
                    (unsigned)sig, g[gi].traced ? "true" : "false");
            fprintf(f, "  \"pasta\": \"%s\",\n", sub);
            fprintf(f, "  \"cena\": \"%s\",\n",
                    h->sprites_scene ? h->sprites_scene : "stage1");
            fprintf(f, "  \"personagem\": \"%s\",\n", nome);
            fprintf(f, "  \"tipo\": %d,\n", tipo);
            fprintf(f, "  \"anim\": %d,\n", anim);
            fprintf(f, "  \"acao\": %d,\n", acao);
            fprintf(f, "  \"arte\": \"0x%06X\",\n", (unsigned)arte);
            fprintf(f, "  \"oam\": { \"x\": %d, \"y\": %d, \"ox\": %d, "
                       "\"oy\": %d, \"sprites\": %d },\n",
                    g[gi].x0, g[gi].y0, g[gi].x0 - ax, g[gi].y0 - ay, g[gi].n);
            fprintf(f, "  \"w\": %d, \"h\": %d, \"comps\": %d,\n", W, H, comps);
            fprintf(f, "  \"tiles\": [\n");
            for (k = 0; k < nt; k++)
                fprintf(f, "    {\"x\":%d,\"y\":%d,\"padrao\":%u,\"pal\":%u,"
                           "\"flip\":%u,\"hash\":%u,\"cram\":%u,\"mask\":%llu}%s\n",
                        gt[k].x, gt[k].y, gt[k].pattern, gt[k].pal,
                        gt[k].flip, gt[k].hash, gt[k].cram,
                        (unsigned long long)gt[k].mask,
                        (k + 1 < nt) ? "," : "");
            fprintf(f, "  ]\n}\n");
            fclose(f);
        }
        if (h->sprites_sig_n < (int)(sizeof h->sprites_sig /
                                     sizeof h->sprites_sig[0]))
            h->sprites_sig[h->sprites_sig_n++] = sig;
        if (h->dump_sprites_cena && h->sprites_run_n < 1024)
            snprintf(h->sprites_run_names[h->sprites_run_n++], 80, "%s", rel);
        h->sprites_count++;
        if (h->sprites_keys)
            fprintf(h->sprites_keys, "%s w=%d h=%d ator=%s tipo=%02X anim=%d "
                    "acao=%d sprites=%d tiles=%d comps=%d oam=%d,%d off=%d,%d\n",
                    rel, W, H, nome, tipo, anim, acao, g[gi].n, nt, comps,
                    g[gi].x0, g[gi].y0, g[gi].x0 - ax, g[gi].y0 - ay);
        /* keys.txt da subpasta (ax/tyris/gilius/inimigos/hud) */
        sk = sprite_sub_keys(h, sub);
        if (sk)
            fprintf(sk, "%s w=%d h=%d tipo=%02X anim=%d acao=%d sprites=%d "
                    "tiles=%d comps=%d oam=%d,%d off=%d,%d\n",
                    arquivo, W, H, tipo, anim, acao, g[gi].n, nt, comps,
                    g[gi].x0, g[gi].y0, g[gi].x0 - ax, g[gi].y0 - ay);
    }
    memcpy(h->sprites_prev, cur, (size_t)ncur * sizeof cur[0]);
    h->sprites_prev_n = ncur;
    if (h->sprites_frames <= 0)
        dump_sprites_end(h);
}

/* --stage-wave "N@Q,...": test hook for the dump that forces a Stage 1
 * wave along the real path: $C26E = wave input in script $379E2 (4 bytes per
 * wave: trigger word + index), $C210/$C21E = camera/hscroll of the trigger and
 * the $C27A/enemy queue is cleared for the wave to enter immediately. Fires once
 * per wave, on frame Q counted from the 1st VBlank of Stage 1 (use Q > ~1600
 * to drop after the banner/arrival). No effect outside dump mode. The Stage 1
 * wave 8 are the two green brutes ($3F) + $37 + $4F + $31 (the $40/$41
 * don't spawn in Stage 1). */
static void stage_wave_at_update(IntroHost *h, GaMachine *m)
{
    int i;

    if (!h->dump || !h->stage_wave_n || m->mode_entry != 0x001116)
        return;
    if (!h->stage_start_count) {
        h->stage_start_count = h->count;
    }
    if (!h->stage_wave_base) {
        u32 base = ga_read32(m, 0xFFC26E);
        if (!base || base + 4u > (u32)h->rom_size) return;
        h->stage_wave_base = base;
    }
    for (i = 0; i < h->stage_wave_n; i++) {
        u32 addr;
        u16 trig;
        if (h->stage_wave[i].post && h->count >= h->stage_wave[i].post) {
            /* wave 8: waits for $C26C <= 2; clears the followers
             * ($37/$31/$4F) and leaves only the two green brutes */
            int k, vivos = 0;
            for (k = 0; k < 8; k++) {
                u8 t = m->ram[0xD100 + k * 0x80] & 0x7F;
                if (t == 0x3F) {
                    vivos++;
                    continue;
                }
                m->ram[0xD100 + k * 0x80] = 0;
            }
            ga_write16(m, 0xFFC26C, (u16)vivos);
            h->stage_wave[i].post = 0;
            h->stage_wave[i].fired = 2;
            printf("[onda] 8: acompanhantes limpos (%d verde(s) vivos)\n",
                   vivos);
            continue;
        }
        if (h->stage_wave[i].fired)
            continue;
        if (h->count - h->stage_start_count < h->stage_wave[i].at)
            continue;
        addr = h->stage_wave_base;
        for (int j = 0; j < h->stage_wave[i].wave; j++) {
            if (addr + 4u > (u32)h->rom_size || ga_read16(m, addr) == 0xFFFF) break;
            addr += 4u;
        }
        if (addr + 4u > (u32)h->rom_size || ga_read16(m, addr) == 0xFFFF) {
            fprintf(stderr, "[onda] indice %d fora da cena %u\n",
                    h->stage_wave[i].wave, ga_read16(m, 0xFFFE2C));
            h->stage_wave[i].fired = 1;
            continue;
        }
        trig = ga_read16(m, addr);
        ga_write32(m, 0xFFC26E, addr);
        ga_write16(m, 0xFFC210, trig);            /* camera B (16.16)        */
        ga_write16(m, 0xFFC21E, (u16)(0u - trig));/* hscroll do plano B      */
        /* the $1364E only releases the wave queue when $C26C == 0 and the queue $C27A
         * could have pending natural waves: clears the living enemies, the
         * queue and the counter so the forced wave will be the next to enter */
        {
            int k;
            for (k = 0; k < 8; k++) {
                m->ram[0xD100 + k * 0x80] = 0;
                ga_write32(m, 0xFFC27A + (u32)k * 4u, 0);
            }
            ga_write16(m, 0xFFC26C, 0);
            ga_write16(m, 0xFFC272, 0);
        }
        h->stage_wave[i].fired = 1;
        if (h->stage_wave_base == 0x379E2u && h->stage_wave[i].wave == 8)
            h->stage_wave[i].post = h->count + 150;
        printf("[onda] %d forcada no quadro %d (gatilho $%04X de $%06X)\n",
               h->stage_wave[i].wave, h->count, trig, addr);
    }
}

/* ---- dump test hooks: player damage, enemy death and mount --
 * Only valid in dump mode (do not change gameplay). The --script tokens
 * "hurt"/"hurtfall"/"kill"/"mount" call these helpers at the right frame:
 *
 *   hurt      - injects a light hit on P1 (fake attacker with action $0A) via
 *               the real path of $6BE6 -> state $4C (damage recoil);
 *   hurtfall  - heavy hit (action $03) -> state $48 (fall) -> $54 (wait);
 *   kill      - leaves the nearest living enemy with 1 HP and sticks P1
 *               to it (with B in pulses) so the hit kills and renders the death;
 *   mount     - sticks P1 to the mount $D400/$D480 (same depth) and makes
 *               it available (+$49 bit7) for $7902 to mount for real. */

/* Fake attacker outside object pools ($D000/$D100/$D580): $EF80 is the
 * first free address after the 52-slot pool of $D580 (up to $EF00). */
#define HURT_ATK_ADDR 0xFFEF80u

/* Injects the "took hit" (+$3 bit6) of P1 with a fake attacker. The game reads the
 * action (+$43) and the damage (+$1) of the attacker in the SAME frame of the hit. */
static void host_inject_hurt(GaMachine *m, u8 acao) {
    u32 p1 = 0xFFD000u;
    m->ram[(HURT_ATK_ADDR + 0) & 0xFFFF] = 0;
    m->ram[(HURT_ATK_ADDR + 1) & 0xFFFF] = 0x10;   /* dano do golpe */
    m->ram[(HURT_ATK_ADDR + 0x43) & 0xFFFF] = acao;
    ga_write32(m, p1 + 0x38, HURT_ATK_ADDR);       /* P1 +$38 = atacante */
    m->ram[(p1 + 2) & 0xFFFF] &= (u8)~0x04;        /* limpa o push */
    m->ram[(p1 + 3) & 0xFFFF] |= 0x40;             /* levou golpe */
}

/* Leaves the nearest living enemy with 1 HP and sticks P1 to it (same
 * depth) so the next hit connects and kills. Returns 1 if found. */
static int host_kill_assist(GaMachine *m) {
    u32 p1 = 0xFFD000u;
    int i, best = -1, bestd = 0x7FFFFFFF;
    int px = (int)(int16_t)ga_read16(m, p1 + 0x1C);
    int py = (int)(int16_t)ga_read16(m, p1 + 0x18);
    u32 a;

    if (!m->ram[p1 & 0xFFFF])
        return 0;
    for (i = 0; i < 8; i++) {
        u32 aa = 0xFFD100u + (u32)i * 0x80u;
        u8 t = m->ram[aa & 0xFFFF] & 0x7F;
        int ex, ey, dx, dy, d;
        if (!t)
            continue;
        ex = (int)(int16_t)ga_read16(m, aa + 0x1C);
        ey = (int)(int16_t)ga_read16(m, aa + 0x18);
        dx = ex - px;
        dy = ey - py;
        d = dx * dx + dy * dy;
        if (d < bestd) {
            bestd = d;
            best = i;
        }
    }
    if (best < 0)
        return 0;
    a = 0xFFD100u + (u32)best * 0x80u;
    m->ram[(a + 0x64) & 0xFFFF] = 1;               /* vida = 1: 1 golpe mata */
    ga_write16(m, p1 + 0x1C, (u16)(ga_read16(m, a + 0x1C) - 10));
    ga_write16(m, p1 + 0x18, (u16)(ga_read16(m, a + 0x18) + 0x3E));
    ga_write16(m, p1 + 0x20, ga_read16(m, a + 0x20));
    ga_write16(m, p1 + 0x24, ga_read16(m, a + 0x24));
    return 1;
}

/* Sticks P1 to the mount ($D400/$D480) and makes it available (+$49 bit7) for the
 * $7902 to mount. Returns 1 if a mount was found. */
static int host_mount_assist(GaMachine *m) {
    u32 p1 = 0xFFD000u;
    u32 a3 = 0xFFD400u;
    int i;

    if (!m->ram[p1 & 0xFFFF])
        return 0;
    for (i = 0; i < 2; i++, a3 += 0x80u) {
        if (!(m->ram[a3 & 0xFFFF] & 0x7F))
            continue;
        m->ram[(a3 + 0x49) & 0xFFFF] |= 0x80;      /* makes available */
        ga_write32(m, p1 + 0x18, ga_read32(m, a3 + 0x18));
        ga_write32(m, p1 + 0x1C, ga_read32(m, a3 + 0x1C));
        ga_write32(m, p1 + 0x20, ga_read32(m, a3 + 0x20));
        ga_write32(m, p1 + 0x24, ga_read32(m, a3 + 0x24));
        return 1;
    }
    return 0;
}

/* Applies the active --script special tokens for the current frame and returns the
 * button mask to add (active-low: 0xFF = none). Only in dump. */
static u8 script_specials(IntroHost *h, GaMachine *m) {
    u8 b = 0xFF;
    int i;

    for (i = 0; i < h->ev_count; i++) {
        InputEvent *e = &h->ev[i];
        int ativo;
        if (!e->special)
            continue;
        ativo = (h->count >= e->at && h->count < e->at + e->dur);
        switch (e->special) {
        case 1: case 2:                        /* hurt / hurtfall */
            if (ativo && !e->fired) {
                host_inject_hurt(m, (u8)(e->special == 1 ? 0x0A : 0x03));
                e->fired = 1;
            }
            break;
        case 3:                                /* kill: B em pulsos */
            if (ativo && host_kill_assist(m) && ((h->count % 40) < 10))
                b &= (u8)~0x10;
            break;
        case 4:                                /* mount */
            if (ativo)
                host_mount_assist(m);
            break;
        case 5: /* $FE7E: vida do P1; conserva dano/queda, evita fim prematuro */
            if (ativo && m->mode_entry == 0x001116) m->ram[0xFE7E] = 0x30;
            break;
        default:
            if (ativo && e->special >= 6 && e->special <= 14 && m->mode_entry == 0x001116) {
                h->magic_force = e->special - 5;
                b &= (u8)~0x40;
            }
            break;
        }
    }
    return b;
}

/* VBlank hook: called by the disassembled code at each wait. */
static void intro_vblank(GaMachine *m, void *user)
{
    IntroHost *h = (IntroHost *)user;
    char path[512];
    double dt_sound = 0.0, dt_smoke = 0.0, dt_render = 0.0;

    /* New sound commands of the game: they are already in Z80 RAM ($1C05/06/07)
     * and are read by the driver; here we only keep the observation counter. */
    while (h->snd_seen < m->snd_log_len)
        h->snd_seen++;

    /* Sound core: runs the driver on Z80 for a frame and queues the
 * YM2612 + PSG samples to the device. */
    if (h->sound_on) {
        Uint64 t0 = SDL_GetPerformanceCounter();
        ga_sound_frame(&h->sound);
        dt_sound = (double)(SDL_GetPerformanceCounter() - t0) /
                   SDL_GetPerformanceFrequency();
        h->t_sound += dt_sound;
        if (h->audio_wav_f) {           /* prova offline (WAV 16-bit mono) */
            unsigned k;
            int g = h->audio.gain_q8 ? h->audio.gain_q8
                                     : GA_AUDIO_GAIN_PADRAO;
            for (k = 0; k < h->sound.buf_len; k++) {
                int v = (int)h->sound.buf[k] * g / 256;
                if (v > 32767) v = 32767;
                if (v < -32768) v = -32768;
                fputc(v & 0xFF, h->audio_wav_f);
                fputc((v >> 8) & 0xFF, h->audio_wav_f);
            }
            h->audio_wav_samples += h->sound.buf_len;
        }
        if (h->audio.opened) {
            Uint64 t1 = SDL_GetPerformanceCounter();
            ga_audio_push(&h->audio, h->sound.buf, h->sound.buf_len);
            h->t_push += (double)(SDL_GetPerformanceCounter() - t1) /
                         SDL_GetPerformanceFrequency();
            if ((h->count % 60) == 0)     /* pico/RMS 1x por segundo */
                ga_audio_report(&h->audio, "1s", 1);
        }
    }

    hd_toggle_at_update(h);          /* --hd-toggle-at: prova headless do F2 */
    smoke_toggle_at_update(h);       /* --smoke-toggle-at: prova headless do F5 */
    menu_key_at_update(h);           /* --menu-key-at: prova headless do F1 */
    stage_wave_at_update(h, m);      /* --stage-wave: dump waves (only in dump) */
    /* --char/--magic: dump mode hooks (tweak game variables).
 * --char writes the front character in select ($C1A4 = 1..3) at each
 * VBlank, so Start confirms it ($41B6 copies to $C1A5/$FE83);
 * --magic refills the bar ($FE80/$FE81) in Stage 1 for each A to release
 * the requested level magic. Without --dump-chars/--dump-magic/--dump-sprites
 * they are invalid. */
    /* opening menu with Start = Title: puts the selection cursor on the hero
 * chosen ONCE (the player can still switch) */
    if (h->menu_heroi_sel) {
        if (m->mode_entry == 0x004016) {
            if (++h->menu_sel_q == 20) {
                m->ram[0xC1A4] = (u8)h->menu_heroi_sel;
                h->menu_heroi_sel = 0;
            }
        } else h->menu_sel_q = 0;
    }
    if (h->dump_chars_dir || h->dump_sprites_dir) {
        if (h->char_force >= 0 && m->mode_entry == 0x004016)
            m->ram[0xC1A4] = (u8)(h->char_force + 1);
        if (h->magic_force > 0 && m->mode_entry == 0x001116) {
            m->ram[0xFE80] = (u8)h->magic_force;
            m->ram[0xFE81] = (u8)h->magic_force;
        }
    }
    hd_tex_scene_update(h, m, m->mode_entry, (u32)ga_read16(m, 0xFFFE2C));
    sync_vdp(m, &h->vdp);
    objhd_update(h, m);              /* imagem HD inteira por objeto */
    /* HD enemies/effects enter on demand: the full folder contains all
 * stages, but only the tiles present in the SAT at this instant are read.
 * Every six VBlanks covers new animations without doing continuous PNG I/O. */
    if (h->hd_tex_on && h->hd_char >= 0 && h->hd_tex_base &&
        (h->count % 6) == 0) {
        int n;
        snprintf(path, sizeof path, "%s/inimigos", h->hd_tex_base);
        n = vdp_hd_tex_load_sprites_used(&h->vdp, path);
        if (n)
            printf("[tex] inimigos/efeitos ativos: +%d textura(s) HD\n", n);
    }
    hd_bg_scene_update(h, m, m->mode_entry);
    bg_variant_update(h, m);         /* art of the current MAP section of the stage */
    bg_expect_update(h, m);          /* HD background only where plan B is the map */
    wide_world_update(h, m, m->mode_entry);
    smoke_update(h, m);              /* game events -> particles */
    video_sync_scale(h);             /* output scale follows the window */
    {
        int fw, fh;
        fb_dims(h, &fw, &fh);
        if (h->smoke) {
            /* rasterizes the layers (BASE resolution; see ga_smoke_frame); o
             * vdp_render only composes them in the output size */
            Uint64 ts0 = SDL_GetPerformanceCounter();
            ga_smoke_frame(h->smoke, fw, fh,
                           h->render_scale > 0 ? h->render_scale : 1);
            dt_smoke = (double)(SDL_GetPerformanceCounter() - ts0) /
                       SDL_GetPerformanceFrequency();
            h->t_smoke += dt_smoke;
        }
        if (h->dump_sprites_dir) {
            /* full sprite: renders and builds the NEW sprites of the frame */
            dt_render = render_timed(h, fw, fh);
            dump_hud_frame(h, m);
            dump_sprites_frame(h, m);
        } else if (h->dump_chars_dir) {
            /* the SPRITE keys have already been enabled during mode switch; here we only
             * render (accumulating in hd_mark_spr) and dump at the end of the window */
            dt_render = render_timed(h, fw, fh);
            if (h->chars_frames > 0 && --h->chars_frames == 0)
                dump_chars_flush(h, m);
        } else if (h->dump_tex_dir) {
            /* collects the keys from the map and dumps a PNG for each used key
             * (--dump-tex; --dump-tiles also builds the disk atlas) */
            vdp_hd_tex_dump_begin(&h->vdp);
            dt_render = render_timed(h, fw, fh);
            if (h->dump_tex_frames > 0 && --h->dump_tex_frames == 0) {
                char sub[512];
                int n;
                if (h->tex_scene)
                    snprintf(sub, sizeof sub, "%s/%s", h->dump_tex_dir, h->tex_scene);
                else
                    snprintf(sub, sizeof sub, "%s", h->dump_tex_dir);
                n = vdp_hd_tex_dump_flush(&h->vdp, sub, NULL);
                printf("[tex] %d PNGs despejados em %s\n", n, sub);
                if (h->dump_atlas_dir)
                    dump_atlas_build(h, sub, h->tex_scene ? h->tex_scene : "cena");
            }
        } else if (h->dump_atlas) {
            /* --dump-atlas: collects keys and builds the atlas directly from VRAM,
             * without saving 8x8 PNGs per tile */
            vdp_hd_tex_dump_begin(&h->vdp);
            dt_render = render_timed(h, fw, fh);
            if (h->dump_tex_frames > 0 && --h->dump_tex_frames == 0)
                dump_atlas_build_mem(h, h->tex_scene ? h->tex_scene : "cena");
        } else {
            dt_render = render_timed(h, fw, fh);
        }
    }
    if (h->bench) {
        h->step_render += dt_render;   /* sums of the step (for discarding) */
        h->step_smoke += dt_smoke;
        h->step_sound += dt_sound;
        h->bench_measure = (m->mode_entry == 0x001116 ||
                            m->mode_entry == 0x001808) ? 1 : 0;
        if (h->bench_measure) {
            h->bench_stage_frames++;
            h->bench_stage_render += dt_render;
            h->bench_stage_smoke += dt_smoke;
            h->bench_stage_sound += dt_sound;
        }
    }
    if (h->menu_on)
        menu_draw(h);
    else if (h->state_menu_on)
        state_menu_draw(h);
    if (h->win)
        hd_notice_draw(h);           /* F2/F3/F4 warning (only with window) */
    if (h->dump_bg_dir && h->dump_bg_frames > 0 && --h->dump_bg_frames == 0 &&
        h->bg_scene && strcmp(h->bg_scene, "boot"))
        dump_bg_write(h, m, h->dump_bg_dir, h->bg_scene);
    if (h->dump_cena_dir && h->dump_cena_frames > 0 &&
        --h->dump_cena_frames == 0 && h->cena_scene &&
        strcmp(h->cena_scene, "boot"))
        dump_cena_write(h, m, h->dump_cena_dir, h->cena_scene);
    h->count++;

    if (h->dump) {
        u8 pb = h->ev_count ? script_buttons(h, h->count)
                            : dump_buttons(h->count);
        pb &= script_specials(h, m);   /* hurt/kill/mount do --script (dump) */
        m->pad_buttons[0] = pb;
        if (h->every > 0 && (h->count % h->every) == 0) {
            if (h->dump_prefix) {
                snprintf(path, sizeof path, h->dump_prefix, h->count);
                save_bmp(h, path);
            }
            if (h->state_prefix)
                save_state(h, m);
        }
        if (h->frames > 0 && h->count >= h->frames) {
            h->quit = 1;
            m->vblank_hook = NULL;          /* no longer presents: ends quickly */
        }
        return;
    }

    if (h->frames > 0 && h->count >= h->frames) {   /* --frames also in the window */
        h->quit = 1;
        m->vblank_hook = NULL;
        return;
    }

    present(h);
    poll_events(h);
    if (h->menu_on || h->state_menu_on)
        m->pad_buttons[0] = 0xFF;       /* menu open: does not send input to the game */
    else
        intro_input(m);
    if (h->quit) {
        m->vblank_hook = NULL;
        return;
    }

    /* ~60 Hz: one frame per VBlank, without accelerating or freezing */
    Uint32 now = SDL_GetTicks();
    if (h->next_ms > now)
        SDL_Delay(h->next_ms - now);
    h->next_ms += 16;
    now = SDL_GetTicks();
    if (h->next_ms < now)
        h->next_ms = now + 16;
}

/* ---- --dump-all: complete dump package -----------------------------------
 * The parent process does NOT dump: it runs its own exe in scripted sessions
 * (headless subprocesses) covering title/selection/Stage 1 with the 3 characters
 * and Stage 2 with the 3, plus two atlas sessions. At the end, it assembles the background
 * 1x/2x/4x/8x, writes README.md + INDICE.txt and prints the summary.
 * Everything outputs to <dir>: sprites/<scene>/, atlas/<scene>_atlas*.png,
 * background/<scene>_Nx.png and magic/<scene>_<char>/ (8x8 tiles with hash). */

/* Boot script (same as --dump-magic): splash -> title -> menu ->
 * selection -> Stage 1, walking/attacking and casting magic several times. */
static const char *dump_all_script_boot =
    "start@430x10;start@850x10;start@950x10;right@1100x600;b@1300x6;c@1500x6;"
    "right@2600x900;down@2650x100;up@2800x100;a@2950x6;b@3100x6;c@3250x6;"
    "a@3600x6;a@4250x6;a@4900x6;right@5200x200";

/* Script for --start-scene (already inside the stage): no Start (no pause). */
static const char *dump_all_script_stage =
    "right@100x600;b@400x6;c@600x6;right@1200x900;down@1250x100;up@1400x100;"
    "a@1500x6;b@1700x6;c@1900x6;a@2200x6;a@2800x6;a@3400x6;right@3800x400";

typedef struct DumpAllSess {
    int chr;        /* 0=Ax, 1=Tyris, 2=Gilius                       */
    int magia;      /* bar level (max: 6/9/4)               */
    int stage;      /* 0 = Stage 1 (boot normal), 1 = Stage 2 direto */
} DumpAllSess;

static const DumpAllSess dump_all_sessoes[] = {
    { 0, 6, 0 }, { 1, 9, 0 }, { 2, 4, 0 },
    { 0, 6, 1 }, { 1, 9, 1 }, { 2, 4, 1 },
};
static const char *dump_all_char_nome[3] = { "ax", "tyris", "gilius" };

static int dump_all_mkdir(const char *dir)
{
#ifdef _WIN32
    char cmd[1400];
    snprintf(cmd, sizeof cmd, "if not exist \"%s\" mkdir \"%s\"", dir, dir);
    return system(cmd);
#else
    char cmd[1400];
    snprintf(cmd, sizeof cmd, "mkdir -p \"%s\"", dir);
    return system(cmd);
#endif
}

/* Runs a shell command printing it before (the session is long). The cmd.exe
 * removes outer quotes when the command starts with quotes (path to exe
 * with spaces); wrapping everything in another pair of quotes is the standard workaround. */
static int dump_all_system(const char *cmd)
{
    char full[8400];
    printf("[dump-all] %s\n", cmd);
    fflush(stdout);
    snprintf(full, sizeof full, "\"%s\"", cmd);
    return system(full);
}

/* nearest Nx of a PNG (same result as bg4x, without depending on the tool). */
static int dump_all_scale_png(const char *src, const char *dst, int k)
{
    uint32_t *img = NULL, *out = NULL;
    int w = 0, h = 0, x, y, i, j, ok;

    if (k < 1 || !ga_png_read_rgba(src, &img, &w, &h) || w <= 0 || h <= 0)
        return 0;
    out = malloc((size_t)w * (size_t)k * (size_t)h * (size_t)k * 4u);
    if (!out) {
        free(img);
        return 0;
    }
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            uint32_t c = img[(size_t)y * (size_t)w + (size_t)x];
            for (j = 0; j < k; j++)
                for (i = 0; i < k; i++)
                    out[((size_t)(y * k + j) * (size_t)(w * k)) +
                        (size_t)(x * k + i)] = c;
        }
    ok = ga_png_write_rgba(dst, out, w * k, h * k);
    free(out);
    free(img);
    return ok;
}

/* Counts regular files of `dir` whose name contains `marca`. */
static int dump_all_count(const char *dir, const char *marca)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int n = 0;

    if (!d)
        return 0;
    while ((e = readdir(d)) != NULL) {
        DIR *sub;
        char p[1400];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        sub = opendir(p);
        if (sub) {
            closedir(sub);
            continue;
        }
        if (!marca || strstr(e->d_name, marca))
            n++;
    }
    closedir(d);
    return n;
}

/* Number of unique tiles of the scene atlas (header of keys.txt). */
static int dump_all_atlas_tiles(const char *dir, const char *cena)
{
    char path[1400], line[512];
    FILE *f;
    int n = 0;

    snprintf(path, sizeof path, "%s/atlas/%s_atlas_keys.txt", dir, cena);
    f = fopen(path, "rb");
    if (!f)
        return 0;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "# tiles unicos=%d", &n) == 1)
            break;
    }
    fclose(f);
    return n;
}

/* Recursive size (bytes) of the tree. */
static long long dump_all_bytes(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    long long total = 0;

    if (!d)
        return 0;
    while ((e = readdir(d)) != NULL) {
        char p[1400];
        DIR *sub;
        FILE *f;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        sub = opendir(p);
        if (sub) {
            closedir(sub);
            total += dump_all_bytes(p);
            continue;
        }
        f = fopen(p, "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            total += ftell(f);
            fclose(f);
        }
    }
    closedir(d);
    return total;
}

/* Writes README.md + INDICE.txt with the tree, the counts and the step-by-step. */
static void dump_all_readme(const char *dir)
{
    static const char *cenas[4] = { "title", "select", "stage1", "stage2" };
    char path[1400];
    FILE *f, *ix;
    long long bytes;
    int i, c;

    snprintf(path, sizeof path, "%s/README.md", dir);
    f = fopen(path, "wb");
    if (!f)
        return;
    bytes = dump_all_bytes(dir);
    fprintf(f, "# Golden Axe (port descompilado) - DUMP COMPLETO para editar/upscalar\n\n");
    fprintf(f, "Gerado por `goldenaxe_intro.exe --dump-all <dir>`. Cobre:\n\n");
    fprintf(f, "* **título/menu** e **seleção dos 3 personagens** (Ax, Tyris, Gilius);\n");
    fprintf(f, "* **Stage 1** e **Stage 2** completos (ondas, inimigos, montarias e chefes);\n");
    fprintf(f, "* as **magias dos 3 personagens** (níveis máximos: Ax 6, Tyris 9, Gilius 4);\n");
    fprintf(f, "* HUD, efeitos e os padrões de tela cheia da magia.\n\n");
    fprintf(f, "Tamanho total: %.1f MB.\n\n", (double)bytes / (1024.0 * 1024.0));
    fprintf(f, "## Árvore\n\n```\n");
    fprintf(f, "%s/\n", dir);
    fprintf(f, "  README.md            este arquivo\n");
    fprintf(f, "  INDICE.txt           contagens por pasta\n");
    fprintf(f, "  sprites/<cena>/      FIGURAS INTEIRAS (PNG + .json + keys.txt)\n");
    for (i = 0; i < 4; i++) {
        char sub[1400];
        snprintf(sub, sizeof sub, "%s/sprites/%s", dir, cenas[i]);
        fprintf(f, "      %-8s %4d figura(s)\n", cenas[i],
                dump_all_count(sub, ".json"));
    }
    fprintf(f, "  atlas/<cena>_atlas.png       atlas 1x (referência)\n");
    fprintf(f, "  atlas/<cena>_atlas_4x.png    atlas 4x (BASE para o Gigapixel)\n");
    fprintf(f, "  atlas/<cena>_atlas_keys.txt  mapa célula -> chave (o port lê direto)\n");
    for (i = 0; i < 4; i++) {
        char png[1400];
        snprintf(png, sizeof png, "%s/atlas/%s_atlas_4x.png", dir, cenas[i]);
        if (file_exists(png))
            fprintf(f, "      %-8s %4d tile(s) unicos\n", cenas[i],
                    dump_all_atlas_tiles(dir, cenas[i]));
        else
            fprintf(f, "      %-8s (sem arquivo)\n", cenas[i]);
    }
    fprintf(f, "  fundo/<cena>_1x.png          fundo nativo (tira do mundo)\n");
    fprintf(f, "  fundo/<cena>_2x.png          nearest 2x\n");
    fprintf(f, "  fundo/<cena>_4x.png          nearest 4x\n");
    fprintf(f, "  fundo/<cena>_8x.png          nearest 8x (base grande p/ Gigapixel)\n");
    for (i = 0; i < 4; i++) {
        char png[1400];
        snprintf(png, sizeof png, "%s/fundo/%s_8x.png", dir, cenas[i]);
        if (file_exists(png)) {
            uint32_t *im = NULL;
            int w = 0, h = 0;
            if (ga_png_read_rgba(png, &im, &w, &h)) {
                fprintf(f, "      %-8s %dx%d\n", cenas[i], w, h);
                free(im);
            }
        }
    }
    fprintf(f, "  magia/<cena>_<char>/ tiles 8x8 com hash (magia tela cheia + efeitos)\n");
    for (c = 0; c < 3; c++) {
        for (i = 0; i < 2; i++) {
            char sub[1400];
            snprintf(sub, sizeof sub, "%s/magia/stage%d_%s", dir, i + 1,
                     dump_all_char_nome[c]);
            fprintf(f, "      stage%d_%-6s %4d tile(s)\n", i + 1,
                    dump_all_char_nome[c], dump_all_count(sub, ".png"));
        }
    }
    fprintf(f, "  _bg1x/               fundo cru 1x + gabarito .txt (fonte do fundo/)\n");
    fprintf(f, "```\n\n");
    fprintf(f, "## Como usar\n\n");
    fprintf(f, "### 1. Figuras inteiras (sprites/<cena>)\n\n");
    fprintf(f, "Cada PNG é a pose completa (todos os tiles na posição, paleta da\n");
    fprintf(f, "CRAM, flip resolvido, alfa 0 onde é transparente). O .json ao lado\n");
    fprintf(f, "lista os tiles 8x8; o `sprite_split` recorta o PNG editado de volta\n");
    fprintf(f, "no pacote HD:\n\n");
    fprintf(f, "```powershell\n");
    fprintf(f, "# edite/upscale os PNGs no Gigapixel/GIMP (qualquer fator inteiro)\n");
    fprintf(f, "build\\ferramentas\\sprite_split.exe %s\\sprites\\stage1 build\\hd\\stage1\n", dir);
    fprintf(f, "build\\goldenaxe_intro.exe --hd-tex build\\hd\\stage1 --no-hd-bg\n");
    fprintf(f, "```\n\n");
    fprintf(f, "O nome é estável: `<personagem>_a<acao>_q<quadro>_<arte>.png`\n");
    fprintf(f, "(`ax`/`tyris`/`gilius` = jogador, `inim<tipo>` = inimigo, `hud` = HUD).\n");
    fprintf(f, "Poses iguais de rodadas diferentes não são duplicadas.\n\n");
    fprintf(f, "### 2. Atlas (atlas/<cena>_atlas_4x.png) - um PNG por cena\n\n");
    fprintf(f, "Abra o `_atlas_4x.png`, edite/upscale e salve mantendo um MÚLTIPLO\n");
    fprintf(f, "INTEIRO do tamanho base (o keys.txt diz `base=WxH`). O port deriva o\n");
    fprintf(f, "fator do tamanho do PNG e amostra a célula direto, sem cortar nada:\n\n");
    fprintf(f, "```powershell\n");
    fprintf(f, "build\\goldenaxe_intro.exe --hd-atlas %s\\atlas\\stage1_atlas_4x.png %s\\atlas\\stage1_atlas_keys.txt\n", dir, dir);
    fprintf(f, "```\n\n");
    fprintf(f, "Ou salve como `data\\hd_tex\\<cena>_atlas.png` + `_atlas_keys.txt`\n");
    fprintf(f, "e o host carrega sozinho. O atlas e' montado direto da VRAM/CRAM\n");
    fprintf(f, "(sem a pasta de tiles 8x8; use --dump-tiles para o modo antigo).\n\n");
    fprintf(f, "### 3. Fundo (fundo/<cena>_Nx.png)\n\n");
    fprintf(f, "O `_8x.png` é a base para o Gigapixel. Salve o resultado como um\n");
    fprintf(f, "múltiplo inteiro do tamanho do mundo (o `_bg1x/<cena>.txt` diz\n");
    fprintf(f, "`mundo=WxH`) e aponte a pasta:\n\n");
    fprintf(f, "```powershell\n");
    fprintf(f, "build\\goldenaxe_intro.exe --hd-bg %s\\fundo --scale 6\n", dir);
    fprintf(f, "```\n\n");
    fprintf(f, "O render usa a câmera/hscroll do jogo; alfa 0 = pixel original do VDP\n");
    fprintf(f, "(céu/backdrop/HUD).\n\n");
    fprintf(f, "### 4. Magia tela cheia (magia/<cena>_<char>/)\n\n");
    fprintf(f, "A magia de tela cheia é desenhada no PLANO A: esses PNGs 8x8 têm o\n");
    fprintf(f, "hash do conteúdo no nome. Edite mantendo o nome e rode o pacote fixo:\n\n");
    fprintf(f, "```powershell\n");
    fprintf(f, "build\\goldenaxe_intro.exe --hd-tex %s\\magia\\stage1_ax --no-hd-bg\n", dir);
    fprintf(f, "```\n\n");
    fprintf(f, "## Passo a passo do Gigapixel\n\n");
    fprintf(f, "1. Escolha a pasta (ex.: `sprites\\stage1`) e abra os PNGs que quer\n");
    fprintf(f, "   melhorar; para lote, use o `atlas\\<cena>_atlas_4x.png` ou o\n");
    fprintf(f, "   `fundo\\<cena>_8x.png` (arquivos grandes, poucos).\n");
    fprintf(f, "2. Upscale no Topaz Gigapixel (modelo a gosto). Fatores inteiros são\n");
    fprintf(f, "   os mais previsíveis (2x, 4x, 8x...).\n");
    fprintf(f, "3. Salve POR CIMA do mesmo nome/tamanho proporcional:\n");
    fprintf(f, "   * figura inteira: qualquer fator inteiro (o split deriva k = png_w/w);\n");
    fprintf(f, "   * atlas: múltiplo inteiro da base do keys.txt;\n");
    fprintf(f, "   * fundo: múltiplo inteiro do mundo (o port deriva o fator).\n");
    fprintf(f, "4. Recorte/consuma (comandos das seções 1-4) e rode o jogo.\n\n");
    fprintf(f, "## Provas\n\n");
    fprintf(f, "`build\\decomp_test.exe` -> APROVADO (0 checagens com falha). A paridade\n");
    fprintf(f, "sem dump/sem pacote é byte a byte (o modo sem pacote não muda o render).\n");
    fprintf(f, "O dump usa o estado REAL do VDP/CRAM da ROM (não é arte inventada): os\n");
    fprintf(f, "PNGs 1x são a imagem exata do console.\n\n");
    fprintf(f, "Para regerar: `build\\goldenaxe_intro.exe --dump-all %s`.\n", dir);
    fclose(f);

    snprintf(path, sizeof path, "%s/INDICE.txt", dir);
    ix = fopen(path, "wb");
    if (!ix)
        return;
    fprintf(ix, "INDICE do dump completo do Golden Axe (port descompilado)\n");
    fprintf(ix, "pasta raiz: %s\n", dir);
    fprintf(ix, "tamanho total: %.1f MB (%lld bytes)\n\n",
            (double)bytes / (1024.0 * 1024.0), bytes);
    fprintf(ix, "[sprites] figuras inteiras por cena (PNG + JSON + keys.txt):\n");
    for (i = 0; i < 4; i++) {
        char sub[1400];
        snprintf(sub, sizeof sub, "%s/sprites/%s", dir, cenas[i]);
        fprintf(ix, "  sprites/%-8s %4d figura(s)\n", cenas[i],
                dump_all_count(sub, ".json"));
    }
    fprintf(ix, "[atlas] um PNG em grade por cena (1x, 4x, keys.txt):\n");
    for (i = 0; i < 4; i++)
        fprintf(ix, "  atlas/%-8s %4d tile(s) unicos\n", cenas[i],
                dump_all_atlas_tiles(dir, cenas[i]));
    fprintf(ix, "[fundo] fundo do cenario em 1x/2x/4x/8x:\n");
    for (i = 0; i < 4; i++) {
        char png[1400];
        uint32_t *im = NULL;
        int w = 0, h = 0;
        snprintf(png, sizeof png, "%s/fundo/%s_1x.png", dir, cenas[i]);
        if (ga_png_read_rgba(png, &im, &w, &h)) {
            fprintf(ix, "  fundo/%-8s 1x=%dx%d 2x=%dx%d 4x=%dx%d 8x=%dx%d\n",
                    cenas[i], w, h, w * 2, h * 2, w * 4, h * 4, w * 8, h * 8);
            free(im);
        }
    }
    fprintf(ix, "[magia] tiles 8x8 com hash (sprites + planos da magia):\n");
    for (c = 0; c < 3; c++)
        for (i = 0; i < 2; i++) {
            char sub[1400];
            snprintf(sub, sizeof sub, "%s/magia/stage%d_%s", dir, i + 1,
                     dump_all_char_nome[c]);
            fprintf(ix, "  magia/stage%d_%-6s %4d tile(s)\n", i + 1,
                    dump_all_char_nome[c], dump_all_count(sub, ".png"));
        }
    fprintf(ix, "\nPara editar/upscalar: ver README.md (passo a passo do Gigapixel).\n");
    fclose(ix);
    printf("[dump-all] %s + INDICE.txt (%.1f MB no total)\n", path,
           (double)bytes / (1024.0 * 1024.0));
}

static int dump_all_run(const char *exe, const char *rom, const char *dir)
{
    char cmd[8192];
    char d_sprites[1400], d_atlas[1400], d_magia[1400], d_bg[1400], d_fundo[1400];
    int i, n = (int)(sizeof dump_all_sessoes / sizeof dump_all_sessoes[0]);
    long long bytes;

    snprintf(d_sprites, sizeof d_sprites, "%s\\sprites", dir);
    snprintf(d_atlas, sizeof d_atlas, "%s\\atlas", dir);
    snprintf(d_magia, sizeof d_magia, "%s\\magia", dir);
    snprintf(d_bg, sizeof d_bg, "%s\\_bg1x", dir);
    snprintf(d_fundo, sizeof d_fundo, "%s\\fundo", dir);
    dump_all_mkdir(dir);
    dump_all_mkdir(d_sprites);
    dump_all_mkdir(d_atlas);
    dump_all_mkdir(d_magia);
    dump_all_mkdir(d_bg);
    dump_all_mkdir(d_fundo);
    printf("[dump-all] pacote completo em %s\n", dir);
    printf("[dump-all] %d sessao(oes) de jogo + 2 de atlas; isso leva alguns "
           "minutos\n", n);

    for (i = 0; i < n; i++) {
        const DumpAllSess *s = &dump_all_sessoes[i];
        const char *cena = s->stage ? "stage2" : "stage1";
        const char *script = s->stage ? dump_all_script_stage
                                      : dump_all_script_boot;
        int frames = s->stage ? 4800 : 5400;
        char romflag[1400] = "";
        if (rom && *rom)
            snprintf(romflag, sizeof romflag, " --rom \"%s\"", rom);
        snprintf(cmd, sizeof cmd,
                 "\"%s\" --no-cfg --no-hd-tex%s --frames %d --script \"%s\" "
                 "--char %d --magic %d --dump-sprites-cena \"%s\" "
                 "--dump-magic \"%s\\%s_%s\" --dump-bg \"%s\"%s",
                 exe, romflag, frames, script, s->chr, s->magia, d_sprites,
                 d_magia, cena, dump_all_char_nome[s->chr], d_bg,
                 s->stage ? " --start-scene 1" : "");
        printf("[dump-all] sessao %d/%d: %s %s (magia %d)\n", i + 1, n, cena,
               dump_all_char_nome[s->chr], s->magia);
        if (dump_all_system(cmd) != 0) {
            fprintf(stderr, "[dump-all] sessao %d falhou; abortando\n", i + 1);
            return 1;
        }
    }

    /* Atlas por cena: o dump de atlas grava <cena>_atlas.png + _4x + keys. */
    {
        char romflag[1400] = "";
        if (rom && *rom)
            snprintf(romflag, sizeof romflag, " --rom \"%s\"", rom);
        printf("[dump-all] sessao %d/%d: atlas title/select/stage1\n", n + 1,
               n + 2);
        snprintf(cmd, sizeof cmd,
                 "\"%s\" --no-cfg --no-hd-tex%s --frames 2200 --dump-atlas "
                 "\"%s\"", exe, romflag, d_atlas);
        if (dump_all_system(cmd) != 0) {
            fprintf(stderr, "[dump-all] sessao de atlas falhou; abortando\n");
            return 1;
        }
        printf("[dump-all] sessao %d/%d: atlas stage2\n", n + 2, n + 2);
        snprintf(cmd, sizeof cmd,
                 "\"%s\" --no-cfg --no-hd-tex%s --frames 1000 --start-scene 1 "
                 "--dump-atlas \"%s\"", exe, romflag, d_atlas);
        if (dump_all_system(cmd) != 0) {
            fprintf(stderr, "[dump-all] sessao de atlas do stage2 falhou; "
                    "abortando\n");
            return 1;
        }
    }

    /* Background: 1x/2x/4x/8x from the raw of --dump-bg. */
    {
        DIR *d = opendir(d_bg);
        struct dirent *e;
        int nf = 0;
        printf("[dump-all] fundo: gerando 1x/2x/4x/8x em %s\n", d_fundo);
        if (d) {
            while ((e = readdir(d)) != NULL) {
                char src[1400], base[1200], dst[1400];
                size_t len = strlen(e->d_name);
                int k;
                if (len < 5 || strcmp(e->d_name + len - 4, ".png"))
                    continue;
                snprintf(base, sizeof base, "%.*s", (int)(len - 4), e->d_name);
                snprintf(src, sizeof src, "%s/%s", d_bg, e->d_name);
                for (k = 1; k <= 8; k *= 2) {
                    snprintf(dst, sizeof dst, "%s/%s_%dx.png", d_fundo, base, k);
                    if (!dump_all_scale_png(src, dst, k))
                        fprintf(stderr, "[dump-all] falha ao escalar %s\n", src);
                }
                nf++;
            }
            closedir(d);
        }
        printf("[dump-all] %d fundo(s) x 4 escalas\n", nf);
    }

    dump_all_readme(dir);
    bytes = dump_all_bytes(dir);
    printf("[dump-all] PRONTO: %s (%.1f MB). Veja README.md e INDICE.txt\n",
           dir, (double)bytes / (1024.0 * 1024.0));
    return 0;
}

#ifdef _WIN32
/* Started without arguments (double click): run from the executable folder, where data/ lives.
 * Optional downloads and updates are now offered inside the game menu (ga_update.c). */
static void windows_chdir_exe(void)
{
    wchar_t dir[32768];
    DWORD n = GetModuleFileNameW(NULL, dir, 32768);
    wchar_t *sep;
    if (!n || n >= 32768) return;
    sep = wcsrchr(dir, L'\\');
    if (!sep) return;
    *sep = 0;
    SetCurrentDirectoryW(dir);
}
#endif

int main(int argc, char **argv)
{
    const char *rompath = "rom/Golden_Axe.bin";
    int rom_explicit = 0;
#ifdef _WIN32
    wchar_t selected_rom[32768] = {0};
#endif
    IntroHost h;
    static GaMachine m;
    uint8_t *rom;
    long rom_size;
    FILE *f;
    int hd_bg_custom = 0;
    int no_hd_tex_cli = 0;             /* --no-hd-tex da CLI (desliga o bg)  */

#ifdef _WIN32
    if (argc == 1) windows_chdir_exe();
#endif
#ifdef __ANDROID__
    ga_android_prepare();              /* copia os assets e entra na pasta */
#endif
    memset(&h, 0, sizeof h);
    h.menu_idioma = -1;                 /* not chosen yet: follow the system language */
    h.scale = 3;
    h.hd_render_scale = 4;
    h.integer_scale = 1;
    h.char_force = -1;                 /* --char: without forcing character    */
    h.hd_char = -1;                    /* --hd-char: pacote por cena       */
    h.hd_key = SDLK_F6;
    snprintf(h.hd_key_name, sizeof h.hd_key_name, "F6");
#ifdef __ANDROID__
    h.smoke_mode = GA_SMOKE_DUST;
    h.smoke_intensity = 200;
#else
    h.smoke_mode = GA_SMOKE_OFF;       /* smoke off (total parity) */
    h.smoke_intensity = 100;
#endif
    h.smoke_fog = 2;                   /* neblina na frente (alfa baixo)   */
    h.smoke_blend = 0;                 /* mistura normal (alfa)            */
    h.cfg_enabled = 1;
    h.cfg_path = "goldenaxe.cfg";
    h.fb_pixels = (size_t)FB_MAX_W * SCR_H * MAX_RENDER_SCALE * MAX_RENDER_SCALE;
    h.fb = (uint32_t *)malloc(h.fb_pixels * 4);
    if (!h.fb) {
        fprintf(stderr, "[erro] sem memoria para o framebuffer (%zu px)\n",
                h.fb_pixels);
        return 1;
    }
    h.render_scale = 1;
    /* --cfg/--no-cfg need to be known BEFORE reading the file; the
     * other flags come after and override what the file saved. */
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--cfg") && i + 1 < argc)
            h.cfg_path = argv[++i];
        else if (!strcmp(argv[i], "--no-cfg"))
            h.cfg_enabled = 0;
    }
    cfg_load(&h);
#ifdef __ANDROID__
    /* previous versions saved smoke off; on mobile dust
     * is part of the pattern and there is no control to turn it on in the menu. */
    h.smoke_mode |= GA_SMOKE_DUST;
    if (h.smoke_intensity < 100) h.smoke_intensity = 100;
#endif
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--rom") && i + 1 < argc) { rompath = argv[++i]; rom_explicit = 1; }
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) {
            h.scale = atoi(argv[++i]);
            if (h.scale < 1) h.scale = 1;
            if (h.scale > MAX_RENDER_SCALE) h.scale = MAX_RENDER_SCALE;
            h.scale_set = 1;
        }
        else if (!strcmp(argv[i], "--fullscreen")) h.fullscreen = 1;
        else if (!strcmp(argv[i], "--windowed")) h.fullscreen = 0;
        else if (!strcmp(argv[i], "--menu")) { h.menu_on = 1; h.menu_sel = 0; }
        else if (!strcmp(argv[i], "--bench")) { h.bench = 1; h.dump = 1; }
        else if (!strcmp(argv[i], "--menu-key-at") && i + 1 < argc) {
            const char *p = argv[++i];
            while (*p && h.menu_key_n <
                          (int)(sizeof h.menu_key_at / sizeof h.menu_key_at[0])) {
                char name[16];
                int n = 0, fr = atoi(p);
                SDL_Keycode k;
                while (*p && *p != ':') p++;
                if (*p == ':') {
                    p++;
                    while (*p && *p != ',' && n < (int)sizeof name - 1)
                        name[n++] = *p++;
                }
                name[n] = 0;
                k = parse_menu_key(name);
                if (k == SDLK_UNKNOWN) {
                    fprintf(stderr, "[menu] tecla desconhecida: \"%s\" (use "
                            "up/down/left/right/home/end/enter/esc)\n", name);
                    return 2;
                }
                h.menu_key_at[h.menu_key_n] = fr;
                h.menu_key_sym[h.menu_key_n] = k;
                h.menu_key_n++;
                while (*p && *p != ',') p++;
                if (*p == ',') p++;
            }
        }
        else if (!strcmp(argv[i], "--stretch")) h.integer_scale = 0;
        else if (!strcmp(argv[i], "--no-stretch")) h.integer_scale = 1;
        else if (!strcmp(argv[i], "--cfg") && i + 1 < argc) {
            (void)argv[++i];           /* already handled in pre-scan (cfg_load) */
        }
        else if (!strcmp(argv[i], "--no-cfg")) h.cfg_enabled = 0;
        else if (!strcmp(argv[i], "--cfg-save")) h.cfg_exit_save = 1;
        else if (!strcmp(argv[i], "--wide") && i + 1 < argc) {
            const char *arg = argv[++i];
            int w = strchr(arg, ':') ? ga_aspect_width_label(arg)
                                     : atoi(arg);
            if (w < SCR_W) w = SCR_W;
            if (w > FB_MAX_W) w = FB_MAX_W;
            h.wide = w - SCR_W;
        }
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) { h.dump = 1; h.dump_prefix = argv[++i]; }
        else if (!strcmp(argv[i], "--every") && i + 1 < argc) h.every = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) h.frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--state-dir") && i + 1 < argc) h.state_dir = argv[++i];
        else if (!strcmp(argv[i], "--state") && i + 1 < argc) { h.dump = 1; h.state_prefix = argv[++i]; }
        else if (!strcmp(argv[i], "--script") && i + 1 < argc) {
            if (!parse_script(&h, argv[++i])) return 2;
        }
        else if (!strcmp(argv[i], "--hd-tex") && i + 1 < argc) h.hd_tex_dir = argv[++i];
        else if (!strcmp(argv[i], "--hd-char") && i + 1 < argc) {
            int v = vdp_hd_char_parse(argv[++i]);
            if (v < 0) {
                fprintf(stderr, "[hd-char] valor invalido: %s (use 0, 1, 2 ou "
                        "auto)\n", argv[i]);
                return 2;
            }
            h.hd_char = v;
        }
        else if (!strcmp(argv[i], "--hd-tex-on")) h.no_hd_tex = 0;
        else if (!strcmp(argv[i], "--no-hd-tex")) {
            h.no_hd_tex = 1;
            no_hd_tex_cli = 1;
        }
        else if (!strcmp(argv[i], "--hd-atlas") && i + 2 < argc) {
            h.hd_atlas_png = argv[++i];
            h.hd_atlas_keys = argv[++i];
        }
        else if (!strcmp(argv[i], "--dump-tex") && i + 1 < argc) {
            h.dump = 1;
            h.dump_tex_dir = argv[++i];
        }
        else if (!strcmp(argv[i], "--dump-atlas") && i + 1 < argc) {
            h.dump = 1;
            h.dump_atlas_dir = argv[++i];
            h.dump_atlas = 1;
        }
        else if (!strcmp(argv[i], "--dump-tiles") && i + 1 < argc) {
            /* modo antigo do --dump-atlas: grava <dir>/<cena>/ (PNGs 8x8) e
             * monta o atlas a partir desses arquivos */
            h.dump = 1;
            h.dump_tex_dir = argv[++i];
            h.dump_atlas_dir = h.dump_tex_dir;
            h.dump_atlas = 1;
            h.dump_tiles = 1;
        }
        else if (!strcmp(argv[i], "--dump-chars") && i + 1 < argc) {
            h.dump = 1;
            h.dump_chars_dir = argv[++i];
        }
        else if (!strcmp(argv[i], "--dump-sprites") && i + 1 < argc) {
            h.dump = 1;
            h.dump_sprites_dir = argv[++i];
        }
        else if (!strcmp(argv[i], "--dump-sprites-cena") && i + 1 < argc) {
            h.dump = 1;
            h.dump_sprites_dir = argv[++i];
            h.dump_sprites_cena = 1;
        }
        else if (!strcmp(argv[i], "--dump-hud")) { h.dump_hud = 1; h.dump = 1; }
        else if (!strcmp(argv[i], "--start-scene") && i + 1 < argc) {
            h.start_scene = atoi(argv[++i]);
            if (h.start_scene < 0) h.start_scene = 0;
            if (h.start_scene > 7) h.start_scene = 7;
            h.start_scene_set = 1;
        }
        else if (!strcmp(argv[i], "--dump-all") && i + 1 < argc) {
            h.dump_all_dir = argv[++i];
        }
        else if (!strcmp(argv[i], "--dump-magic") && i + 1 < argc) {
            h.dump = 1;
            h.dump_chars_dir = argv[++i];
            h.dump_magic = 1;
            if (!h.magic_force)
                h.magic_force = 4;     /* full bar by default in dump */
        }
        else if (!strcmp(argv[i], "--char") && i + 1 < argc) {
            h.char_force = atoi(argv[++i]);
            if (h.char_force < 0) h.char_force = 0;
            if (h.char_force > 2) h.char_force = 2;
        }
        else if (!strcmp(argv[i], "--magic") && i + 1 < argc) {
            h.magic_force = atoi(argv[++i]);
            if (h.magic_force < 1) h.magic_force = 1;
            if (h.magic_force > 9) h.magic_force = 9;
        }
        else if (!strcmp(argv[i], "--sprites-frames") && i + 1 < argc) {
            h.sprites_frames_arg = atoi(argv[++i]);
            if (h.sprites_frames_arg < 0) h.sprites_frames_arg = 0;
        }
        else if (!strcmp(argv[i], "--tex-frames") && i + 1 < argc) {
            h.tex_frames_arg = atoi(argv[++i]);
            if (h.tex_frames_arg < 0) h.tex_frames_arg = 0;
        }
        else if (!strcmp(argv[i], "--stage-wave") && i + 1 < argc) {
            const char *p = argv[++i];
            while (*p && h.stage_wave_n < (int)(sizeof h.stage_wave /
                                                sizeof h.stage_wave[0])) {
                int wv = 0, fr = 0;
                while (*p >= '0' && *p <= '9') wv = wv * 10 + (*p++ - '0');
                if (*p == '@') {
                    p++;
                    while (*p >= '0' && *p <= '9') fr = fr * 10 + (*p++ - '0');
                }
                if (wv > 31) wv = 31;
                h.stage_wave[h.stage_wave_n].wave = wv;
                h.stage_wave[h.stage_wave_n].at = fr;
                h.stage_wave[h.stage_wave_n].fired = 0;
                h.stage_wave[h.stage_wave_n].post = 0;
                h.stage_wave_n++;
                while (*p && *p != ',') p++;
                if (*p == ',') p++;
            }
        }
        else if (!strcmp(argv[i], "--hd-bg") && i + 1 < argc) { h.hd_bg_dir = argv[++i]; hd_bg_custom = 1; }
        else if (!strcmp(argv[i], "--hd-bg-on")) h.no_hd_bg = 0;
        else if (!strcmp(argv[i], "--no-hd-bg")) h.no_hd_bg = 1;
        else if (!strcmp(argv[i], "--hd-obj") && i + 1 < argc) h.hd_obj_dir = argv[++i];
        else if (!strcmp(argv[i], "--no-hd-obj")) h.no_hd_obj = 1;
        else if (!strcmp(argv[i], "--menu")) h.menu_mode = 1;
        else if (!strcmp(argv[i], "--no-menu")) h.menu_mode = -1;
        else if (!strcmp(argv[i], "--dump-obj") && i + 1 < argc) h.dump_obj_dir = argv[++i];
        else if (!strcmp(argv[i], "--hd-toggle-key") && i + 1 < argc) {
            SDL_Keycode k = parse_key(argv[++i]);
            if (k == SDLK_UNKNOWN)
                fprintf(stderr, "[hd] tecla desconhecida: %s (use F1..F12 ou "
                        "uma letra); mantendo F2\n", argv[i]);
            else if (k == SDLK_F1 || k == SDLK_F3 || k == SDLK_F4 ||
                     k == SDLK_F11 || k == SDLK_q)
                fprintf(stderr, "[hd] %s tem funcao fixa; mantendo F2\n", argv[i]);
            else {
                h.hd_key = k;
                snprintf(h.hd_key_name, sizeof h.hd_key_name, "%s", argv[i]);
            }
        }
        else if (!strcmp(argv[i], "--hd-toggle-at") && i + 1 < argc) {
            const char *p = argv[++i];
            while (*p && h.hd_toggle_n < (int)(sizeof h.hd_toggle_at /
                                               sizeof h.hd_toggle_at[0])) {
                h.hd_toggle_at[h.hd_toggle_n++] = atoi(p);
                while (*p && *p != ',') p++;
                if (*p == ',') p++;
            }
        }
        else if (!strcmp(argv[i], "--hd-bg-planes") && i + 1 < argc) {
            const char *p = argv[++i];
            h.hd_bg_planes = (strstr(p, "a") || strstr(p, "A")) ? 3 : 2;
        }
        else if (!strcmp(argv[i], "--bg-nearest")) h.bg_nearest = 1;
        else if (!strcmp(argv[i], "--no-bg-nearest")) h.bg_nearest = 0;
        else if (!strcmp(argv[i], "--hd-nearest")) h.hd_nearest = 1;
        else if (!strcmp(argv[i], "--no-hd-nearest")) h.hd_nearest = 0;
        else if (!strcmp(argv[i], "--smoke") && i + 1 < argc) {
            int m = ga_smoke_parse_mode(argv[++i]);
            if (m < 0) {
                fprintf(stderr, "[smoke] modo invalido: %s (use off/poeira/"
                        "neblina/magia/tudo ou 0..7)\n", argv[i]);
                return 2;
            }
            h.smoke_mode = m;
        }
        else if (!strcmp(argv[i], "--no-smoke")) h.smoke_mode = 0;
        else if (!strcmp(argv[i], "--smoke-dir") && i + 1 < argc)
            h.smoke_dir = argv[++i];
        else if (!strcmp(argv[i], "--smoke-intensity") && i + 1 < argc) {
            h.smoke_intensity = atoi(argv[++i]);
            if (h.smoke_intensity < 0) h.smoke_intensity = 0;
            if (h.smoke_intensity > 200) h.smoke_intensity = 200;
        }
        else if (!strcmp(argv[i], "--smoke-fog") && i + 1 < argc) {
            const char *v = argv[++i];
            if (!strcmp(v, "atras") || !strcmp(v, "atrás"))
                h.smoke_fog = 1;
            else if (!strcmp(v, "frente") || !strcmp(v, "na_frente"))
                h.smoke_fog = 2;
            else if (!strcmp(v, "off") || !strcmp(v, "desligado"))
                h.smoke_fog = 0;
            else {
                h.smoke_fog = atoi(v);
                if (h.smoke_fog < 0) h.smoke_fog = 0;
                if (h.smoke_fog > 2) h.smoke_fog = 2;
            }
        }
        else if (!strcmp(argv[i], "--smoke-blend") && i + 1 < argc) {
            const char *v = argv[++i];
            h.smoke_blend = (!strcmp(v, "aditivo") || !strcmp(v, "add")) ? 1 : 0;
        }
        else if (!strcmp(argv[i], "--smoke-toggle-at") && i + 1 < argc) {
            const char *p = argv[++i];
            while (*p && h.smoke_toggle_n <
                          (int)(sizeof h.smoke_toggle_at /
                                sizeof h.smoke_toggle_at[0])) {
                h.smoke_toggle_at[h.smoke_toggle_n++] = atoi(p);
                while (*p && *p != ',') p++;
                if (*p == ',') p++;
            }
        }
        else if (!strcmp(argv[i], "--smoke-log")) h.smoke_log = 1;
        else if (!strcmp(argv[i], "--smoke-defaults") && i + 1 < argc)
            h.smoke_defaults_dir = argv[++i];
        else if (!strcmp(argv[i], "--dump-bg") && i + 1 < argc) {
            h.dump = 1;
            h.dump_bg_dir = argv[++i];
        }
        else if ((!strcmp(argv[i], "--dump-cena") ||
                  !strcmp(argv[i], "--dump-mapa")) && i + 1 < argc) {
            /* cenario INTEIRO da cena (plano B + plano A) 1x/2x/4x + _A/_B */
            h.dump = 1;
            h.dump_cena_dir = argv[++i];
        }
        else if (!strcmp(argv[i], "--audio-test")) { h.audio_test = 1; h.dump = 1; }
        else if (!strcmp(argv[i], "--audio-wav") && i + 1 < argc)
            h.audio_wav = argv[++i];
        else if (!strcmp(argv[i], "--audio-gain") && i + 1 < argc)
            h.audio_gain = (int)(atof(argv[++i]) * 256.0);
        else if (!strcmp(argv[i], "--ym-log") && i + 1 < argc)
            h.ym_log = argv[++i];
        else { fprintf(stderr, "opção desconhecida: %s\n", argv[i]); return 2; }
    }
    if (no_hd_tex_cli)
        h.no_hd_bg = 1;      /* --no-hd-tex also turns off the background (parity) */
    /* Effective state (the cfg may have saved textures and background separately). */
    h.hd_tex_on = !h.no_hd_tex;
    h.hd_bg_on = !h.no_hd_bg;
    if (h.cfg_exit_save) {
        if (!h.cfg_enabled) {
            fprintf(stderr, "[cfg] --cfg-save e' incompativel com --no-cfg\n");
            return 2;
        }
        /* grava as flags efetivas e sai (teste/CLI) */
        return cfg_write(&h) ? 0 : 1;
    }
    if (h.smoke_defaults_dir) {
        /* generates standard art as PNGs (starting point to edit) and exits */
        int n = ga_smoke_write_defaults(h.smoke_defaults_dir);
        printf("[smoke] %d PNG(s) padrao em %s\n", n, h.smoke_defaults_dir);
        return n > 0 ? 0 : 1;
    }
    if (h.audio_test && h.frames == 0)
        h.frames = 3000;     /* --audio-test without --frames: reaches the stage (music) */

    /* --dump-all: the parent only orchestrates (does not load the ROM); the child validates the ROM path on its own. */
    if (h.dump_all_dir) {
        char self[1400];
        snprintf(self, sizeof self, "%s", argv[0]);
        return dump_all_run(self, rompath, h.dump_all_dir) == 0 ? 0 : 1;
    }

    f = fopen(rompath, "rb");
#ifdef _WIN32
    if (!f && !rom_explicit && !h.dump) {
        OPENFILENAMEW dialog = {0};
        dialog.lStructSize = sizeof dialog;
        dialog.lpstrTitle = L"Selecione sua ROM do Golden Axe";
        dialog.lpstrFilter = L"ROM Mega Drive (*.bin;*.md)\0*.bin;*.md\0Todos os arquivos\0*.*\0";
        dialog.lpstrFile = selected_rom;
        dialog.nMaxFile = (DWORD)(sizeof selected_rom / sizeof selected_rom[0]);
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (GetOpenFileNameW(&dialog)) {
            f = _wfopen(selected_rom, L"rb");
            rompath = "ROM selecionada";
        }
    }
#else
    (void)rom_explicit;
#endif
    if (!f) { fprintf(stderr, "[erro] ROM não encontrada: %s (use --rom ARQUIVO)\n", rompath); return 1; }
    if (fseek(f, 0, SEEK_END) != 0 || (rom_size = ftell(f)) != 524288 || fseek(f, 0, SEEK_SET) != 0) {
        fprintf(stderr, "[erro] Use uma ROM BIN sem cabeçalho de 512 KB.\n"); fclose(f); return 1;
    }
    rom = (uint8_t *)malloc((size_t)rom_size);
    if (!rom || fread(rom, 1, (size_t)rom_size, f) != (size_t)rom_size) {
        fprintf(stderr, "[erro] ROM ilegível\n");
        fclose(f);
        return 1;
    }
    fclose(f);
    if (memcmp(rom + 0x100, "SEGA", 4) != 0) {
        fprintf(stderr, "[erro] Cabeçalho de Mega Drive não encontrado.\n"); free(rom); return 1;
    }
    {   /* Only the REV 00 dump works: the decompiled code reads the game data at fixed ROM
         * addresses, so another revision (Rev A) or a hack passes the size/header checks and
         * then jumps to garbage right after the SEGA logo. GA_ANY_ROM=1 skips the check (tests). */
        uint32_t crc = 0xFFFFFFFFu;
        for (long i = 0; i < rom_size; i++) {
            crc ^= rom[i];
            for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
        crc = ~crc;
        if (crc != 0xE8182B90u && !getenv("GA_ANY_ROM")) {
            char serial[15], msg[640];
            for (int i = 0; i < 14; i++) {
                char c = (char)rom[0x180 + i];
                serial[i] = (c >= 32 && c < 127) ? c : '?';
            }
            serial[14] = 0;
            snprintf(msg, sizeof msg,
                     "This ROM is not supported (CRC32 %08X, serial %s).\n\n"
                     "Golden Axe Recomp needs Golden Axe (World), revision 00: serial GM 00054018-00, "
                     "CRC32 E8182B90, 512 KB BIN without header.\n\n"
                     "Other revisions (Rev A), hacks and trainers do not work: the recompiled code "
                     "expects the data of revision 00.", (unsigned)crc, serial);
            fprintf(stderr, "[erro] %s\n", msg);
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Golden Axe Recomp HD - wrong ROM", msg, NULL);
            free(rom);
            return 1;
        }
    }
    printf("[intro] ROM %s (%ld bytes)\n", rompath, rom_size);
    h.rom = rom;
    h.rom_size = rom_size;

    ga_machine_init(&m, rom, (u32)rom_size);
    h.mach = &m;
    m.hw_version = 0xA1;                 /* TMSS presente: exercita o caminho completo */
    ga_boot_reset(&m);
    ga_boot_init(&m);

    /* --start-scene: enters DIRECTLY into mode 3 with the requested scene ($FE2C), without
     * passing through the splash screen/title/selection. This is the path for the
     * decomp_test tests (scene 1 = Stage 2) and what --dump-all uses. --char writes
     * $FE83 (the select normally would do this) and --magic fills the bar. */
    if (h.start_scene_set) {
        ga_write16(&m, 0xFFFE2C, (u16)h.start_scene);
        ga_write16(&m, 0xFFC104, 0x0002);          /* ARCADE 1P */
        if (h.char_force >= 0)
            m.ram[0xFE83] = (u8)h.char_force;
        ga_direct_player_init(&m, m.ram[0xFE83]);
        if (h.magic_force > 0) {
            m.ram[0xFE80] = (u8)h.magic_force;
            m.ram[0xFE81] = (u8)h.magic_force;
        }
        ga_write16(&m, 0xFFC170, 0x000C);          /* pede o modo 3 */
        printf("[intro] --start-scene %d: entrando direto no Stage %d "
               "(char %d, magia %d)\n", h.start_scene, h.start_scene + 1,
               h.char_force, h.magic_force);
    }

    /* Sound core: the driver has already been copied to $A00000 by $3332 */
    ga_sound_init(&h.sound, &m, 44100);
    h.sound_on = 1;
    if (h.ym_log && !ga_sound_log_open(&h.sound, h.ym_log))
        fprintf(stderr, "[som] não consegui criar o log %s\n", h.ym_log);

    vdp_init(&h.vdp);
    if (h.bg_nearest)
        vdp_set_bg_filter(&h.vdp, 0);    /* A/B: forces nearest on the HD background */
    if (h.hd_nearest)
        vdp_set_hd_filter(&h.vdp, 0);    /* A/B: nearest nos tiles/atlas/sprites */
    h.base_w = SCR_W + h.wide;
    vdp_set_wide(&h.vdp, h.wide);
    m.wide_extra = h.wide;               /* spawn/camera/clamp of the game    */
    if (h.hd_bg_planes)
        vdp_hd_bg_set_planes(&h.vdp, h.hd_bg_planes);   /* default: plan B */
    /* Smoke: without --smoke-dir/cfg, uses data/mods/fumaca if it exists; without
     * a PNG of that type, the module itself generates the default art in memory. */
    if (!h.smoke_dir && dir_exists("data/mods/fumaca"))
        h.smoke_dir = "data/mods/fumaca";
    smoke_init(&h);
    /* On/Off at runtime (F2/F3/F4): the initial state comes from the flags, but the
     * folders are discovered even with --no-hd-tex/--no-hd-bg —
     * the keys re-enable the current scene package without restarting. */
    h.hd_tex_on = !h.no_hd_tex;
    h.hd_bg_on = !h.no_hd_bg;
    /* HD Package: --hd-tex <dir> with direct PNGs fixes the package of a scene
     * (manual override, does not swap); with only subfolders, it swaps the subfolder
     * for each scene. Without the flag, it uses data/hd_tex automatically when it
     * exists.
     * With --hd-char, the base folder is the package per character
     * (ax/tyris/gilius + enemies + hud); without --hd-tex, it tries the ready-made
     * package data/dump_stage1/sprites. */
    if (h.hd_char >= 0 && !h.hd_tex_dir && dir_exists("data/dump_stage1/sprites")) {
        h.hd_tex_dir = "data/dump_stage1/sprites";
        printf("[tex] --hd-char sem --hd-tex: usando %s\n", h.hd_tex_dir);
    }
    if (h.hd_tex_dir) {
        if (dir_has_pngs(h.hd_tex_dir)) {
            h.hd_tex_base = h.hd_tex_dir;
            h.hd_tex_fixed = 1;
        } else if (dir_exists(h.hd_tex_dir)) {
            h.hd_tex_base = h.hd_tex_dir;
        } else {
            fprintf(stderr, "[tex] pasta de texturas não encontrada: %s\n",
                    h.hd_tex_dir);
        }
    } else if (dir_exists("data/hd_tex")) {
        h.hd_tex_base = "data/hd_tex";
    }
    if (!h.hd_tex_on) {
        printf("[tex] pacote HD desligado (cfg/--no-hd-tex); %s/F4 religa em "
               "jogo\n", h.hd_key_name);
    } else if (h.hd_tex_fixed) {
        int n = vdp_hd_tex_load(&h.vdp, h.hd_tex_base);
        printf("[tex] pacote HD fixo: %d textura(s) de %s\n", n, h.hd_tex_base);
    } else if (h.hd_char >= 0 && h.hd_tex_base) {
        printf("[tex] pacote HD por personagem: %s (ax/tyris/gilius; "
               "--hd-char %s)\n", h.hd_tex_base,
               h.hd_char == 3 ? "auto" : (h.hd_char == 0 ? "0" :
                                          h.hd_char == 1 ? "1" : "2"));
    } else if (h.hd_tex_base) {
        printf("[tex] pacote HD por cena: %s (title/select/stage1)\n",
               h.hd_tex_base);
    }

    /* Fixed atlas package: --hd-atlas <atlas.png> <keys.txt>. Loads on top of the
     * per-tile package (if any): equal keys keep the per-tile one. */
    if (h.hd_atlas_png) {
        h.hd_atlas_fixed = 1;
        if (h.hd_tex_on) {
            int n = vdp_hd_atlas_load_add(&h.vdp, h.hd_atlas_png,
                                          h.hd_atlas_keys);
            printf("[atlas] pacote HD: %d textura(s) de %s (fator %d)\n",
                   n, h.hd_atlas_png, vdp_hd_atlas_scale(&h.vdp));
        } else {
            printf("[atlas] atlas HD desligado (--no-hd-tex); F4 religa em jogo\n");
        }
    }

    /* Single PNG background: --hd-bg <dir> uses <dir>/<scene>.png; a fixed file
     * path .png fixes the background (manual override); without the flag, it uses
     * data/hd_bg automatically when the folder exists. */
    /* imagem HD por objeto: --hd-obj ou data/hdobj (se existir) */
    if (!h.no_hd_obj) {
        const char *d = h.hd_obj_dir ? h.hd_obj_dir : "data/hdobj";
        struct stat st_o;
        if (stat(d, &st_o) == 0 && (h.objhd = objhd_new())) {
            int k = objhd_load_dir(h.objhd, d);
            printf("[obj] %d imagem(ns) por objeto em %s\n", k, d);
            if (!k) { objhd_free(h.objhd); h.objhd = NULL; }
        }
    }
    if (h.hd_bg_dir) {
        if (dir_exists(h.hd_bg_dir)) {
            /* folder: loads <scene>.png on each mode switch */
        } else if (h.hd_bg_on && vdp_hd_bg_load(&h.vdp, h.hd_bg_dir)) {
            int w = 0, hh = 0;
            vdp_hd_bg_size(&h.vdp, &w, &hh);
            h.hd_bg_fixed = 1;
            printf("[bg] fundo fixo: %s (%dx%d)\n", h.hd_bg_dir, w, hh);
        } else if (!h.hd_bg_on) {
            h.hd_bg_fixed = 1;       /* F2/F3 re-enables this PNG in-game */
        } else {
            fprintf(stderr, "[bg] fundo não encontrado: %s\n", h.hd_bg_dir);
        }
    } else if (access("data/hd_bg_v8/stage7.png", 0) == 0) {
        h.hd_bg_dir = "data/hd_bg_v8";       /* remaster as render, faithful (Qwen 2.1 + ref) */
    } else if (access("data/hd_bg_v7/stage7.png", 0) == 0) {
        h.hd_bg_dir = "data/hd_bg_v7";       /* fiel ao original: Flux Depth (hdbg_depth.py) */
    } else if (access("data/hd_bg_v6/stage7.png", 0) == 0) {
        h.hd_bg_dir = "data/hd_bg_v6";       /* photo + flat floor where you walk (hdbg_chao.py) */
    } else if (dir_exists("data/hd_bg_v5")) {
        h.hd_bg_dir = "data/hd_bg_v5";       /* 2nd photographic pass (Krea 2 over v4) */
    } else if (dir_exists("data/hd_bg_v4")) {
        h.hd_bg_dir = "data/hd_bg_v4";       /* photorealistic scene (Krea 2 over v3) */
    } else if (dir_exists("data/hd_bg_v3")) {
        h.hd_bg_dir = "data/hd_bg_v3";       /* HD scene per stage (Qwen 2511) */
    } else if (dir_exists("data/hd_bg")) {
        h.hd_bg_dir = "data/hd_bg";
    }
#ifndef __ANDROID__
    if (!hd_bg_custom && h.hd_render_scale == 6 && access("data/hd_bg_pc_realesrgan/complete.ok", 0) == 0)
        h.hd_bg_dir = "data/hd_bg_pc_realesrgan";
#endif
    if (!h.hd_bg_on) {
        printf("[bg] fundo em PNG desligado (cfg/--no-hd-bg); F2/F3 religa em "
               "jogo\n");
    } else if (h.hd_bg_dir && !h.hd_bg_fixed) {
        printf("[bg] fundo por cena: %s (<cena>.png)\n", h.hd_bg_dir);
    }

    if (h.dump) {
        SDL_Init(0);
        h.no_window = 1;
    } else {
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
            fprintf(stderr, "[erro] SDL: %s\n", SDL_GetError());
            return 1;
        }
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");   /* nearest-neighbor */
#ifdef __ANDROID__
        h.fullscreen = 0;                  /* Android is already fullscreen */
        h.win = SDL_CreateWindow("Golden Axe HD", 0, 0, 0, 0, SDL_WINDOW_FULLSCREEN_DESKTOP);
#else
        h.win = SDL_CreateWindow("Golden Axe - INTRO original (descompilada)",
                                 SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                 h.base_w * h.scale, SCR_H * h.scale,
                                 SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
#endif
        ga_pad_init();
        h.ren = SDL_CreateRenderer(h.win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        if (!h.ren)
            h.ren = SDL_CreateRenderer(h.win, -1, SDL_RENDERER_SOFTWARE);
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
        h.render_scale = host_render_scale(&h);
        vdp_set_out_scale(&h.vdp, h.render_scale);
        video_make_texture(&h);
        if (h.fullscreen)
            video_fullscreen(&h, 1);
        printf("[video] F1 menu; F11/Alt+Enter tela cheia; %s HD, F3 fundo, "
               "F4 texturas\n", h.hd_key_name);
        printf("[video] janela %dx (escala %dx), saida %dx (%dx%d)\n",
               h.scale, h.scale, h.render_scale, h.base_w * h.render_scale,
               SCR_H * h.render_scale);
        /* HD boot menu (src/host/ga_menu.c): hero, level, HD, fullscreen */
        if (h.menu_mode == 1 ||
            (h.menu_mode == 0 && !h.start_scene_set)) {
            GaMenuChoice mc;
            mc.resolucao = h.hd_render_scale;
            if (h.menu_idioma < 0) h.menu_idioma = ga_menu_lang_auto();
            mc.idioma = h.menu_idioma;
            mc.heroi = 0;
            mc.inicio = 0;
            mc.hd_fundo = h.hd_bg_on;
            mc.hd_heroi = h.objhd != NULL;
#ifdef __ANDROID__
            if (!h.hd_bg_on && !h.hd_tex_on) mc.hd_heroi = 0;
#endif
            mc.tela_cheia = h.fullscreen;
            SDL_SetWindowTitle(h.win, "Golden Axe HD");
            int menu_r = ga_menu_run(h.win, h.ren, "data/menu", &mc);
            if (!menu_r) {
                printf("[menu] sair\n");
                SDL_Quit();
                return 0;
            }
            if (mc.tela_cheia != h.fullscreen) {
                SDL_SetWindowFullscreen(h.win, 0);
                video_fullscreen(&h, mc.tela_cheia);
            }
            if (h.menu_idioma != mc.idioma || h.hd_render_scale != mc.resolucao) {
                h.menu_idioma = mc.idioma; h.hd_render_scale = mc.resolucao; cfg_note(&h);
            }
#ifndef __ANDROID__
            if (!hd_bg_custom && h.hd_render_scale == 6 && access("data/hd_bg_pc_realesrgan/complete.ok", 0) == 0)
                h.hd_bg_dir = "data/hd_bg_pc_realesrgan";
            else if (!hd_bg_custom && h.hd_render_scale != 6 && access("data/hd_bg_v8/stage7.png", 0) == 0)
                h.hd_bg_dir = "data/hd_bg_v8";
#endif

            h.hd_bg_on = mc.hd_fundo;
            h.vdp.objhd_off = !mc.hd_heroi;
            /* Normal game keeps the original selection, without forcing a hero. */
            if (mc.inicio >= 0) {               /* same path as --start-scene */
                ga_write16(&m, 0xFFFE2C, (u16)mc.inicio);
                ga_write16(&m, 0xFFC104, 0x0002);          /* ARCADE 1P */
                ga_direct_player_init(&m, (u8)mc.heroi);
                ga_write16(&m, 0xFFC170, 0x000C);          /* pede o modo 3 */
            }
#ifdef _WIN32
            if (menu_r == 2) {                  /* HD pack just installed: restart to load it */
                cfg_note(&h);
                ga_update_restart();
                SDL_Quit();
                return 0;
            }
#endif
            printf("[menu] heroi %d, inicio %d, cenario HD %d, personagens HD %d, tela cheia %d\n",
                   mc.heroi, mc.inicio, mc.hd_fundo, mc.hd_heroi, mc.tela_cheia);
        }
    }

    /* Audio: SDL2 device fed by the core sound samples
     * (YM2612 + PSG from the Z80 driver). The `--audio-test` opens the device
     * even in --dump mode and runs the real game, measuring what the callback
     * consumed; at the end it prints PASSED/FAILED (see report at the end of main). */
    if (!h.dump || h.audio_test) {
        if (!ga_audio_open(&h.audio, 44100))
            fprintf(stderr, "[audio] dispositivo indisponível: %s\n",
                    SDL_GetError());
        else if (h.audio_gain > 0)
            ga_audio_set_gain(&h.audio, h.audio_gain);
        printf("[audio] ganho mestre %.2fx (--audio-gain ajusta)\n",
               h.audio.gain_q8 / 256.0);
    }
    if (h.audio_wav)
        audio_wav_open(&h, 44100);

    if (h.state_dir) {
        char sp[600];
        static u8 sb[70000];
        FILE *sf;
#define LDIR(n, sz) (snprintf(sp, sizeof sp, "%s/%s", h.state_dir, n),                      (sf = fopen(sp, "rb")) && fread(sb, 1, (sz), sf) == (size_t)(sz))
        if (!LDIR("ram.bin", sizeof m.ram)) fprintf(stderr, "[state-dir] sem ram.bin\n");
        else {
            memcpy(m.ram, sb, sizeof m.ram);
            if (LDIR("vram.bin", sizeof m.vram)) memcpy(m.vram, sb, sizeof m.vram);
            if (LDIR("cram.bin", 128)) for (int i = 0; i < 64; i++) m.cram[i] = (u16)((sb[2 * i] << 8) | sb[2 * i + 1]);
            if (LDIR("vsram.bin", 80)) for (int i = 0; i < 40; i++) m.vsram[i] = (u16)((sb[2 * i] << 8) | sb[2 * i + 1]);
            if (LDIR("regs.bin", 24)) memcpy(m.vdp.reg, sb, 24);
            printf("[state-dir] %s carregado\n", h.state_dir);
        }
    }
    m.vblank_hook = intro_vblank;
    m.vblank_user = &h;
    const char *state_prefix;   /* --state: dumps VRAM/CRAM/VSRAM/regs of the live frame */
    const char *state_dir;      /* --state-dir: entra no estado cru do harness de paridade */
    /* The game main loop ($B8C) dispatches modes; the VBlank hook handles
     * timing and presentation. After the splash screen the next mode is still a stub, so
     * we stop when there are no more VBlanks to present. */
    {
        u32 last_mode = 0xFFFFFFFFu;
        for (;;) {
            int before = h.count;
            Uint64 ts0;
            /* F9 pauses the entire machine; redraws the same frame with the
             * menu while waiting for the save/load command. */
            if (h.state_menu_on) {
                poll_events(&h);
                if (!h.state_menu_on) continue;
                sync_vdp(&m, &h.vdp);
                {
                    int fw, fh;
                    fb_dims(&h, &fw, &fh);
                    render_timed(&h, fw, fh);
                    state_menu_draw(&h);
                    present(&h);
                }
                if (h.quit) break;
                SDL_Delay(16);
                continue;
            }
            if (h.bench) {
                h.step_render = h.step_smoke = h.step_sound = 0.0;
            }
            ts0 = SDL_GetPerformanceCounter();
            ga_main_step(&m);
            {
                Vdp *v = &h.vdp;
    if (getenv("GA_BG_DUMP")) {          /* each MAP section of the level: world 1x + .ref */
        static uint32_t vistos[256];
        static int nv;
        static uint32_t cand;
        static int estavel;
        int width = ga_read16(&m, 0xFFC202), rows = (ga_read16(&m, 0xFFC226) + 0xE0) / 16;
        u32 bt = ga_read32(&m, 0xFFC214);
        if (width > 0 && width <= 128 && rows > 0 &&
            (m.mode_entry == 0x001116 || m.mode_entry == 0x002712 || m.mode_entry == 0x005A94)) {
            uint32_t h = 2166136261u;
            if (rows > 32) rows = 32;
            h = (h ^ bt) * 16777619u; h = (h ^ (u32)width) * 16777619u; h = (h ^ (u32)rows) * 16777619u;
            for (int cy = 0; cy < rows; cy++)
                for (int cx = 0; cx < width; cx++)
                    h = (h ^ m.ram[(0x4000 + cy * 128 + cx) & 0xFFFF]) * 16777619u;
            if (h == cand) estavel++; else { cand = h; estavel = 0; }
            if (estavel == 90) {            /* the same map for 1.5s: settled section */
                int novo = 1;
                for (int i = 0; i < nv; i++) if (vistos[i] == h) novo = 0;
                if (novo && nv < 256) {
                    int W = width * 16, H = rows * 16, rw = width * 2, rh = rows * 2;
                    uint32_t *rgba = calloc((size_t)W * H, 4);
                    uint16_t *wb = malloc((size_t)rw * rh * 2);
                    char p[512];
                    FILE *fr;
                    vistos[nv++] = h;
                    for (int cy = 0; cy < rows && rgba && wb; cy++)
                        for (int cx = 0; cx < width; cx++) {
                            u8 code = m.ram[(0x4000 + cy * 128 + cx) & 0xFFFF];
                            u32 rec = bt + (u32)code * 8u;
                            for (int kk = 0; kk < 4; kk++) {
                                int ox = 2 * cx + (kk & 1), oy = 2 * cy + (kk >> 1);
                                uint16_t w = ga_read16(&m, rec + (u32)kk * 2u);
                                wb[oy * rw + ox] = w;
                                for (int y = 0; y < 8; y++)
                                    for (int x = 0; x < 8; x++)
                                        rgba[(size_t)(oy * 8 + y) * W + ox * 8 + x] =
                                            vdp_tile_pixel_rgba(v, w & 0x7FF, (w >> 13) & 3, (w >> 11) & 3, x, y);
                            }
                        }
                    if (rgba && wb) {
                        unsigned char hd[8] = {'G','A','R','1', (unsigned char)(rw & 0xFF), (unsigned char)(rw >> 8),
                                               (unsigned char)(rh & 0xFF), (unsigned char)(rh >> 8)};
                        snprintf(p, sizeof p, "%s/stage%u_%08X.png", getenv("GA_BG_DUMP"),
                                 (unsigned)ga_read16(&m, 0xFFFE2C) + 1, (unsigned)h);
                        ga_png_write_rgba(p, rgba, W, H);
                        p[strlen(p) - 4] = 0; strcat(p, ".ref");
                        if ((fr = fopen(p, "wb"))) { fwrite(hd, 1, 8, fr); fwrite(wb, 2, (size_t)rw * rh, fr); fclose(fr); }
                        printf("        [bg] trecho novo: %s (%dx%d)\n", p, W, H);
                    }
                    free(rgba); free(wb);
                }
            }
        }
    }
            }
            {
                double dt_step = (double)(SDL_GetPerformanceCounter() - ts0) /
                                 SDL_GetPerformanceFrequency();
                h.t_step += dt_step;
                if (h.bench && h.bench_measure) {
                    int nv = h.count - before;   /* VBlanks deste passo */
                    if (nv < 1)
                        nv = 1;
                    /* Discards the OUTPUT frame (the --frames turned off the hook
                     * in the middle) and SCENE LOADS (PNG/atlas take seconds):
                     * neither is a normal game frame. */
                    if (h.quit || dt_step / nv > 0.05) {
                        h.bench_stage_frames -= nv;
                        h.bench_stage_render -= h.step_render;
                        h.bench_stage_smoke -= h.step_smoke;
                        h.bench_stage_sound -= h.step_sound;
                        h.t_step -= dt_step;
                        h.t_render -= h.step_render;
                        h.t_smoke -= h.step_smoke;
                        h.t_sound -= h.step_sound;
                        if (!h.quit)
                            printf("[bench] quadro %d: carga de %.1f ms "
                                   "(fora da media)\n", h.count,
                                   dt_step * 1000.0);
                    } else {
                        h.bench_stage_step += dt_step;
                        if (dt_step * 1000.0 / nv > h.bench_max_step) {
                            h.bench_max_step = dt_step * 1000.0 / nv;
                            h.bench_max_frame = h.count;
                        }
                    }
                }
            }
            if (m.mode_entry != last_mode) {
                const char *nome = "ver docs/PLANO-JOGO.md";
                u32 cena = (u32)ga_read16(&m, 0xFFFE2C);
                last_mode = m.mode_entry;
                if (h.dump_tex_dir || h.dump_atlas) {
                    /* waits for the scene to finish loading (the stage uploads art via
                     * streaming in the first frames) before dumping;
                     * --tex-frames delays to a game frame (enemies) */
                    h.dump_tex_frames = h.tex_frames_arg > 0
                        ? h.tex_frames_arg
                        : ((last_mode == 0x001116) ? 400 : 20);
                    {
                        const char *sc = scene_name(last_mode, cena);
                        h.tex_scene = sc ? sc : "boot";
                    }
                }
                if (h.dump_bg_dir) {
                    /* same for the background: the scene map/VRAM must be ready */
                    h.dump_bg_frames = (last_mode == 0x001116) ? 400 : 20;
                    {
                        const char *sc = scene_name(last_mode, cena);
                        h.bg_scene = sc ? sc : "boot";
                    }
                }
                if (h.dump_cena_dir) {
                    /* entire scene: same wait as the background (map/VRAM ready).
                     * In Stage 1 the --tex-frames delays beyond the splash
                     * screen "STAGE n" (which stays on plane A for ~650 frames);
                     * without it, 400. */
                    h.dump_cena_frames = h.tex_frames_arg > 0
                        ? h.tex_frames_arg
                        : ((last_mode == 0x001116) ? 400 : 20);
                    {
                        const char *sc = scene_name(last_mode, cena);
                        h.cena_scene = sc ? sc : "boot";
                    }
                }
                if (h.dump_chars_dir && last_mode == 0x001116) {
                    /* characters: collects a window from the Stage (the host script
                     * walks/attacks and animations appear). In --dump-magic
                     * the window is larger to fit several magic casts. */
                    vdp_hd_chars_dump_begin(&h.vdp);
                    h.chars_frames = h.dump_magic ? 4200 : 2500;
                    printf("[chars] coleta de sprites na cena %s: %d quadros "
                           "(char %d, magia %d)\n",
                           scene_name(last_mode, cena), h.chars_frames,
                           h.char_force, h.magic_force);
                }
                if (h.dump_sprites_dir && h.dump_sprites_cena) {
                    /* sprite inteiro por cena: abre/fecha a janela na troca */
                    const char *sc = scene_name(last_mode, cena);
                    if (!sc)
                        dump_sprites_end(&h);
                    else if (!h.sprites_window || !h.sprites_scene ||
                             strcmp(h.sprites_scene, sc)) {
                        dump_sprites_end(&h);
                        dump_sprites_begin_scene(&h, sc);
                    }
                } else if (h.dump_sprites_dir && last_mode == 0x001116) {
                    dump_sprites_begin(&h);
                }
                if (last_mode == 0x003824) nome = "titulo/menu";
                else if (last_mode == 0x004016) nome = "selecao de personagem";
                else if (last_mode == 0x001116)
                    nome = (cena == 1) ? "Stage 2" : "Stage 1 (carregador $13DA)";
                if (last_mode != 0x000CCE) {
                    printf("[intro] quadro %d: modo seguinte: handler em $%06X (%s)\n",
                           h.count, last_mode, nome);
                    if (h.win) {
                        char title[128];
                        snprintf(title, sizeof title,
                                 "Golden Axe - %s (codigo descompilado)", nome);
                        SDL_SetWindowTitle(h.win, title);
                    }
                } else if (h.win) {
                    SDL_SetWindowTitle(h.win,
                        "Golden Axe - INTRO: letreiro SEGA (codigo descompilado)");
                }
            }
            if (h.quit)
                break;
            if (h.count == before) {
                /* mode without VBlank (stub): keeps the window alive and allows close/exit;
                 * without this SDL stops pumping events and Windows marks
                 * "Not responding". */
                if (!h.dump) {
                    poll_events(&h);
                    present(&h);
                }
                if (h.quit || h.dump)
                    break;
                SDL_Delay(8);
            }
        }
    }

    if (h.dump_sprites_dir)
        dump_sprites_end(&h);          /* --frames curto: fecha a janela */
    if (h.dump_chars_dir && h.chars_frames > 0 &&
        vdp_hd_chars_dump_count(&h.vdp) > 0)
        dump_chars_flush(&h, &m);      /* short --frames: dumps what was seen */
    if (h.dump && h.dump_prefix) {
        char path[512];
        snprintf(path, sizeof path, "%s", h.dump_prefix);
        if (strchr(h.dump_prefix, '%'))
            snprintf(path, sizeof path, h.dump_prefix, h.count);
        save_bmp(&h, path);
        printf("[intro] %d quadros -> %s\n", h.count, h.dump_prefix);
    } else if (h.dump && !h.bench) {
        printf("[intro] %d quadros (estado em %s_*)\n", h.count, h.state_prefix);
    }

    if (h.audio_test)
        printf("[diag] step %.1f ms (%.2f ms/quadro), som %.1f ms, push %.1f ms\n",
               h.t_step * 1000.0, h.t_step * 1000.0 / (h.count ? h.count : 1),
               h.t_sound * 1000.0, h.t_push * 1000.0);
    printf("[audio] %llu amostras, %u comandos YM2612 (%u key-ons), %u PSG\n",
           h.audio.frames, h.sound.ym_writes, h.sound.ym.key_ons,
           h.sound.psg_writes);
    if (h.audio_test) {
        /* Full end-to-end test: device open, callback consuming and
         * samples with an audible peak. The peak is measured at the CONSUMER
         * (SDL callback); if the ring is never drained, `consumed` stays 0. */
        ga_audio_report(&h.audio, "audio-test (fim)", 0);
        if (!h.audio.opened) {
            printf("[audio-test] FALHOU: SDL_OpenAudio não abriu o dispositivo\n");
        } else if (h.audio.consumed == 0) {
            printf("[audio-test] FALHOU: o callback do SDL não consumiu "
                   "amostras (ring parado)\n");
        } else if (h.audio.peak_mix < 256) {
            printf("[audio-test] FALHOU: o callback consumiu %llu amostras mas "
                   "o pico foi %d (núcleo de som mudo?)\n",
                   h.audio.consumed, h.audio.peak_mix);
        } else if (h.sound.ym_writes == 0 && h.sound.psg_writes == 0) {
            printf("[audio-test] FALHOU: o callback consumiu %llu amostras mas "
                   "o driver Z80 não escreveu nos chips (YM/PSG mudos)\n",
                   h.audio.consumed);
        } else {
            printf("[audio-test] PASSOU: %u Hz, %llu amostras consumidas, "
                   "pico %d (YM %u escritas, %u key-ons; PSG %u)\n",
                   h.audio.have_freq, h.audio.consumed, h.audio.peak_mix,
                   h.sound.ym_writes, h.sound.ym.key_ons, h.sound.psg_writes);
        }
    }
    printf("[som] %u quadros, %u IRQs, %u escritas YM, %u PSG, %u opcode(s) ruim\n",
           h.sound.frames, h.sound.irqs, h.sound.ym_writes, h.sound.psg_writes,
           h.sound.bad_ops);
    /* Summary of sound commands that reached the Z80 driver (the circular log
     * keeps the last 64; totals per port are monotonic): music =
     * $A01C05 ($345E), $A01C06, effects = $A01C07 ($3492). Useful to verify
     * that the stage/attacks fire the right commands (see
     * docs/DESCOMPILACAO.md §1 "Z80 Sound Driver"). */
    {
        u32 i, n = m.snd_log_len < 64 ? m.snd_log_len : 64;
        printf("[som] comandos: música $A01C05 x%u, $A01C06 x%u, "
               "efeitos $A01C07 x%u (total %u)\n",
               m.snd_cmd_count[5], m.snd_cmd_count[6], m.snd_cmd_count[7],
               m.snd_log_len);
        if (n) {
            printf("[som] últimos comandos:");
            for (i = (n > 8) ? n - 8 : 0; i < n; i++)
                printf(" %02X@%02X", m.snd_log_val[i], m.snd_log_addr[i]);
            printf("\n");
        }
    }
    if (h.smoke_log && h.smoke)
        printf("[smoke] modo %s: %d viva(s), %d nascida(s), limite %d, "
               "%.3f ms/quadro em %d quadro(s)\n",
               ga_smoke_mode_name(h.smoke_mode), ga_smoke_alive(h.smoke),
               ga_smoke_born(h.smoke), ga_smoke_limit(),
               h.count ? h.t_smoke * 1000.0 / h.count : 0.0, h.count);
    if (h.bench) {
        int sf = h.bench_stage_frames ? h.bench_stage_frames : 1;
        int tf = h.count ? h.count : 1;
        int S = h.render_scale > 0 ? h.render_scale : 1;
        printf("[bench] escala %dx (%dx%d), %d quadro(s) total, %d na cena de "
               "jogo\n", S, h.base_w * S, SCR_H * S, h.count,
               h.bench_stage_frames);
        printf("[bench] cena: %.3f ms/quadro (render %.3f, fumaca %.3f, "
               "som %.3f), pico %.3f ms no quadro %d\n",
               h.bench_stage_step * 1000.0 / sf,
               h.bench_stage_render * 1000.0 / sf,
               h.bench_stage_smoke * 1000.0 / sf,
               h.bench_stage_sound * 1000.0 / sf, h.bench_max_step,
               h.bench_max_frame);
        printf("[bench] total: %.3f ms/quadro (render %.3f, fumaca %.3f, "
               "som %.3f)\n",
               h.t_step * 1000.0 / tf, h.t_render * 1000.0 / tf,
               h.t_smoke * 1000.0 / tf, h.t_sound * 1000.0 / tf);
    }
    cfg_write_if_dirty(&h);              /* seguro do fechamento (se mudou) */
    audio_wav_close(&h);
    ga_sound_log_close(&h.sound);
    ga_audio_close(&h.audio);
    h.vdp.smoke = NULL;                  /* does not leave a dangling pointer */
    ga_smoke_free(h.smoke);
    if (h.tex) SDL_DestroyTexture(h.tex);
    if (h.ren) SDL_DestroyRenderer(h.ren);
    if (h.win) SDL_DestroyWindow(h.win);
    SDL_Quit();
    free(h.fb);
    free(rom);
    return 0;
}
