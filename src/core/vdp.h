/* vdp.h — VDP (YM7101) model for the Mega Drive: VRAM, CRAM, VSRAM, registers,
 * planes A/B, window, sprites, and priority.
 *
 * Goal: provide the port with the same video semantics as the hardware, so that
 * content assembled from extracted assets (chunky cells → planar VRAM)
 * is rendered exactly as the console would — basis for pixel-perfect comparison
 * with the original game.
 *
 * Values observed in Golden Axe (initialization table at $D64):
 *   R0=$04  R1=$34 (32x32 sprites)  R2=$30 (plane A @ $C000)  R3=$2C (window @ $B000)
 *   R4=$07  (plane B @ $E000)       R5=$54 (sprite table @ $A800)
 *   R16=$11 (plane dimensions)  R13=$2B (vertical scroll table/VSRAM)
 */
#ifndef VDP_H
#define VDP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VDP_VRAM_SIZE   0x10000u      /* 64 KiB                                  */
#define VDP_CRAM_COLORS 64u           /* 4 linhas x 16 cores                     */
#define VDP_VSRAM_WORDS 64u           /* scroll vertical por linha (H40 usa 32)  */
#define VDP_MAX_SPRITES 80u           /* frame limit                              */

/* HD pack texture (optional): replaces an 8x8 block (or the `_y` line) at
 * render time. The key is (default, palette line, H/V flip); the PNG is in
 * SCREEN orientation (the dump already applies the flip) and can be any size.
 * The sample is confined to the cell: with HD filter enabled (default) and the
 * PNG larger than the cell in OUTPUT (w > 8*scale), it uses box average by
 * coverage on the subpixel (nothing comes from the neighboring cell; alpha
 * premultiplied); otherwise it is nearest-neighbor (sx = x*w/8, sy = y*h/8).
 * 16x16/32x32/48x48 fill the cell without invading neighbors and sizes not
 * multiples of 8 (e.g., 10x10) are also accepted. Alpha 0 leaves the original
 * VDP pixel (transparency for cutouts); alpha != 0 replaces. */
typedef struct VdpHdTex {
    uint32_t key;                 /* pattern | pal<<11 | flip<<13 | row<<15     */
    uint16_t pattern;
    uint8_t  pal;
    uint8_t  flip;                /* bit0 = H, bit1 = V                          */
    uint8_t  row;                 /* 0xFF = entire block; otherwise line 0..7      */
    int      w, h;
    uint32_t *rgba;               /* 0xAARRGGBB                                  */
    int      stride;              /* pixels por linha (0 = w; atlas > w)         */
    uint8_t  owned;               /* 1 = `rgba` is malloc (free on clear); 0 =
                                   * region of an atlas (owner = v->atlas_rgba)   */
    /* Hash of the default content in VRAM when the PNG was dumped (name
     * `..._%08X.png`). 0 = old pack, no hash: the override always applies.
     * With hash != 0 the override is applied ONLY if the VRAM still has that
     * content — this prevents the animated default (the player/enemy reusing
     * the same default numbers in different frames) from drawing the wrong
     * frame over the correct one ("overlapping poses"). */
    uint32_t thash;
    /* Hash of the 16 colors of the palette line in CRAM (`..._c%08X.png`). 0 =
     * pack without CRAM (valid for any palette; it is the old format). With
     * CRAM != 0 the override is valid only when the palette line is that one:
     * two enemies sharing the SAME default and recolored by CRAM
     * (e.g., the green $31 and purple $32 of Stage 1) get distinct PNGs
     * instead of one overwriting the other. */
    uint32_t cram;
    uint32_t seen_hash;           /* first content seen (pack without hash)         */
    uint8_t  ambiguous;           /* content changed: disable override          */
    uint32_t *filtered;           /* amostras box da escala atual, sob demanda */
    int filtered_scale;
} VdpHdTex;

/* lightweight index of an actor pack: stores only the key and the PNG name.
 * Pixels are read only when the corresponding default appears in the SAT. */
typedef struct VdpHdFile {
    uint16_t pattern;
    uint8_t pal, flip, row;
    uint32_t thash, cram;
    char name[96];
} VdpHdFile;

/* smoke particle system (src/core/ga_smoke.c) — optional: NULL =
 * render identical to the console (byte-perfect parity). The host calls
 * `ga_smoke_frame` before `vdp_render`, which only composes the layers. */
struct GaSmoke;

/* full HD image of an object (see objhd.h): drawn over the frame after
 * composition, with the object's cells hidden (spr_hide). */
#define VDP_MAX_OBJDRAW 64
typedef struct VdpObjDraw {
    const uint32_t *rgba;             /* imagem HD (ARGB)                       */
    int w, h, scale;                  /* tamanho e fator da imagem              */
    int ox, oy;                       /* pixel da imagem no canto da caixa 1x   */
    int box_x, box_y, box_w, box_h;   /* object bounding box on SCREEN (1x, no xoff) */
    int mirror;                       /* 1 = desenha espelhada                  */
    int first;                        /* 1a entrada da SAT (ordem de frente)    */
    int prio;                         /* bit de prioridade do sprite            */
    uint32_t tint;                    /* != 0: paint with this color (blink)      */
} VdpObjDraw;

typedef struct Vdp {
    uint16_t reg[24];                 /* registradores 0..19 (janela/plano/tamanho)*/
    uint8_t  vram[VDP_VRAM_SIZE];     /* VRAM (planes, defaults, sprite table)*/
    uint16_t cram[VDP_CRAM_COLORS];   /* cor 9 bits: ----BBB0 GGG0 RRR0         */
    int32_t  vsram[VDP_VSRAM_WORDS];  /* scroll vertical por linha (pixels)      */
    int16_t  hscroll[256];            /* scroll horizontal do plano A por linha   */
    int16_t  hscroll_b[256];          /* horizontal scroll of plane B (2nd word)*/

    /* estado/controle */
    uint32_t ctrl_addr;               /* current VRAM/CRAM/VSRAM address          */
    int      ctrl_mem;                /* 0=VRAM 1=CRAM 2=VSRAM (bits 15-14 do cmd)*/
    uint32_t dma_src;                 /* fonte da DMA (68k->VDP)                 */
    uint32_t dma_len;
    int      display_enable;          /* r1 bit 7                                */
    int      vblank_flag;             /* status: VBlank                          */
    int      sprite_overflow;         /* status: >20 sprites numa linha (H40)    */
    int      sprite_collision;        /* status: sprite collision                */
    double   frame_seconds;           /* frame period (1/60 or 1/50)            */

    /* HD texture pack (optional; NULL = renders identical to the default) */
    VdpHdTex *hd;                     /* vetor de texturas carregadas            */
    int       hd_count, hd_cap;
    int       hd_sprites_only;        /* actor pack does not affect planes      */
    VdpHdFile *hd_lazy;                /* index of PNGs loaded on demand        */
    int       hd_lazy_count, hd_lazy_cap;
    char      hd_lazy_dir[1024];
    int      *hd_hash;                /* hash table of indices (8192 slots)    */
    uint32_t  pat_hash[2048];         /* hash of each pattern's content (cache)*/
    uint8_t   pat_hash_ok[2048];      /* 1 = pat_hash[] valid in this frame    */
    uint32_t  hd_cram[4];             /* hash of each palette line's CRAM      */
    uint8_t   hd_cram_ok[4];          /* per-frame cache (vdp_render clears)   */
    uint32_t  hd_resolved_key[1024];  /* key+1; zero = empty slot in frame     */
    const VdpHdTex *hd_resolved[1024]; /* includes searches without matches     */
    int       hd_sem_hash;            /* 1 = pack without content hash (warning) */
    int       hd_used;                /* texture used in the frame (for dump)  */
    int       hd_dump_on;             /* 1 = collects keys seen in the frame   */
    uint32_t  hd_seen[2048];          /* keys collected in the frame           */
    int       hd_seen_n;
    int       hd_dump_spr;            /* 1 = dump only SPRITE keys             */
    uint32_t  hd_seen_spr[2048];      /* chaves de sprite (personagens)          */
    int       hd_seen_spr_n;

    /* Atlas pack (optional): ONE PNG per scene with cells in a grid + a
     * keys.txt (`cell=... x= y= w= h= key=`). Registered textures point
     * into this buffer (do not copy pixels); `atlas_scale` is the
     * factor derived from the PNG vs. the 1x base of keys.txt (e.g., atlas 4x = 4). */
    uint32_t *atlas_rgba;
    int       atlas_w, atlas_h;
    int       atlas_scale;            /* fator derivado (1 = 1:1)                */

    /* single PNG background per scene (optional; NULL = no background override).
     * The PNG is sampled at the SAME plane coordinates the renderer uses for
     * the name table (px = x - hscroll, py = y + vsram), with repetition at
     * the edges; alpha 0 falls back to the original drawing. `bg_planes`: bit0 = plane A,
     * bit1 = plane B (default 2: only the world; Stage 1 HUD is plane A).
     * `bg_world_w/h` = world size in px (given by host): when the PNG is an
     * integer multiple of the world (e.g., 4x), the sample becomes `px * bg_scale`
     * — the 4x PNG is reduced to the world WITHOUT stretching and WITHOUT losing
     * camera alignment (see docs/MODS-BACKGROUND.md). 0 = 1:1 (legacy behavior). */
    uint32_t *bg_rgba;
    int       bg_w, bg_h;
    int       bg_planes;
    int       bg_world_w, bg_world_h;
    int       bg_scale;               /* fator inteiro derivado (1 = 1:1)    */
    int       bg_filter;              /* 1 = box average when output < factor  */
    int       hd_filter;              /* 1 = box average on tiles/atlas/sprites
                                       * when the output < texture factor   */
    int       hd_sky_stage1;          /* HD sky/clouds behind Stage 1        */
    uint32_t  hd_sky_tick;            /* deterministic cloud advancement        */
    int       out_scale;              /* escala do framebuffer (1 = console)  */

    /* optional widescreen: extra width (px) beyond the console's 320; 0 =
     * console frame. The 320 px frame stays CENTERED (the world and sprites
     * shift by wide_extra/2) and plane A (HUD) follows the same shift, staying
     * anchored like on the console. */
    int       wide_extra;

    /* World limits in px (optional; 0 = disabled): only valid for widescreen. The edge of the widescreen frame can fall OUTSIDE the world strip
     * (e.g., at the start/end of Stage 1, camera 0 or $C228); instead of showing
     * the "rolled" plane (the mod 512 of the plane would bring the other end of the map),
     * the B plane sample is pinned in [0, world_w-1] x [0, world_h-1] —
     * the edge column repeats and the rest of the frame remains identical. */
    int       world_w, world_h;
    /* optional instrumentation (geometry proof): when `hd_cell_mask` is not
     * NULL, the renderer marks with 1 each 8x8 screen cell where a PNG from the
     * package replaced a pixel. `hd_cell_stride` = cells per line. NULL = no collection. */
    uint8_t  *hd_cell_mask;
    int       hd_cell_stride;

    /* smoke/dust/fog (mod): layers already rasterized by the host via
     * `ga_smoke_frame`; the render only composes them. NULL or mode 0 = parity. */
    struct GaSmoke *smoke;

    /* entire HD image per object (objhd.c); objdraw_n = 0 -> render identical */
    uint8_t    spr_hide[VDP_MAX_SPRITES];   /* 1 = HD object cell (skip)   */
    VdpObjDraw objdraw[VDP_MAX_OBJDRAW];
    int        objdraw_n;
    /* magic of plane A as full image (objhd_plane): hidden cells
     * of plane A, by index of the name table (cy*nx+cx); pa_hide_on = 0 -> nothing */
    uint8_t    pa_hide[8192];
    int        pa_hide_on;
    uint8_t   *tag_hi;                /* por pixel base: plano prio 1 opaco      */
    int8_t    *tag_spr;               /* per pixel basis: SAT of the visible sprite   */
    int        tag_cap;
    int        objhd_off;             /* 1 = desliga a imagem por objeto (tecla) */
    /* HD background only where plan B is still the phase map (host builds each
     * frame the expected word for each world cell; dialog boxes and other
     * direct VRAM writes retain the original drawing). NULL = no check. */
    const uint16_t *bg_expect;
    int        bg_expect_w, bg_expect_h;   /* in 8x8 cells */
} Vdp;

/* Initializes with the Golden Axe boot registers (table $D64). */
void vdp_init(Vdp *v);
/* Writes a register value (r = 0..15, val = byte). */
void vdp_write_reg(Vdp *v, int r, uint8_t val);

/* Portas do VDP: $C00004 (controle) e $C00000 (dados). */
void vdp_write_ctrl(Vdp *v, uint16_t cmd);
void vdp_write_data(Vdp *v, uint16_t val);
/* Writes a sequence of bytes to VRAM starting from address `addr`. */
void vdp_write_vram(Vdp *v, uint32_t addr, const uint8_t *src, uint32_t len);

/* Clears all VRAM ("off" state, like a video clear). */
void vdp_clear_vram(Vdp *v);

/* Hides the 80 sprites from the table (y off-screen), so that an empty table does not draw garbage. */
void vdp_hide_sprites(Vdp *v);

/* Converts chunky 4bpp cells (Nemesis stream format from Golden Axe: 1 nibble
 * per pixel, byte y*4 + x/2, high nibble = even pixel) to the planar VRAM format
 * (4 bytes per line of 8 pixels: planes 0..3, bit 7 = leftmost pixel). */
void vdp_upload_chunky(Vdp *v, uint32_t vram_addr, const uint8_t *chunky, uint32_t n_cells);

/* Fills a line of CRAM (16 colors) from 9-bit words. */
void vdp_load_palette_line(Vdp *v, int line, const uint16_t *words16);

/* Renders a full frame (planes A/B + window + sprites) to `fb`
   (XRGB8888, `w`x`h`, pitch in uint32). Returns the number of sprites drawn.
   With `vdp_set_out_scale(S)` > 1, the framebuffer is `base_w*S` x `base_h*S` and the
   HD background and HD textures (tiles/atlas/sprites) are sampled at the output
   subpixel (box average when S < factor; see `vdp_set_hd_filter`). */
int vdp_render(Vdp *v, uint32_t *fb, int w, int h);

/* Convert a 9-bit CRAM color to XRGB8888. */
uint32_t vdp_cram_rgb(const Vdp *v, uint16_t color_index);

/* ---- HD texture pack (optional) --------------------------------
 * The pack is a directory with PNGs named by the key:
 *   p%03X_pal%u_f%u.png        8x8 block (flip: bit0 = H, bit1 = V)
 *   p%03X_pal%u_f%u_y%u.png    only line y (8x1; optional, has priority)
 * Without the pack, `vdp_render` draws exactly as before. */
void vdp_hd_tex_clear(Vdp *v);                      /* solta o pacote atual  */
int  vdp_hd_tex_load(Vdp *v, const char *dir);      /* reads the PNGs from the directory */
/* Same, but does NOT drop the current package: it adds the PNGs on top (the keys
 * of the same file become hash variants, chosen at render time). This is what
 * allows combining the package by tile with the atlas of the same scene—in this
 * case the atlas skips the keys already covered by the by-tile (by-tile wins). */
int  vdp_hd_tex_load_add(Vdp *v, const char *dir);
/* Adds only PNGs from directories whose keys are in the visible sprites
 * now. The index of names stays in memory; PNGs remain on demand. */
int  vdp_hd_tex_load_sprites_used(Vdp *v, const char *dir);
void vdp_hd_tex_set_sprites_only(Vdp *v, int on);
int  vdp_hd_tex_count(const Vdp *v);
void vdp_hd_tex_free(Vdp *v);

/* ---- pacote-atlas (optional) ------------------------------
 * A single PNG grid + the keys.txt generated by `tile_atlas`/`--dump-atlas`:
 * each line `celula=... x= y= w= h= chave=p...png` becomes a virtual texture
 * that samples the REGION of the atlas (without cutting into files per tile). The factor is
 * derived from the PNG vs. the 1x base documented in the header
 * (`# atlas=WxH base=BWxBH ...`): atlas 4x = each tile has 4x the base size.
 * The PNG must be an integer multiple of the base (e.g., 448x432 -> 1792x1728).
 * `_load` releases the current package; `_load_add` adds (keys already present —
 * per tile — win). Returns the number of registered cells (0 = failed). */
int  vdp_hd_atlas_load(Vdp *v, const char *png_path, const char *keys_path);
int  vdp_hd_atlas_load_add(Vdp *v, const char *png_path, const char *keys_path);
int  vdp_hd_atlas_scale(const Vdp *v);              /* fator derivado (>= 1) */

/* Builds an atlas + keys.txt from the PNG keys of `dirs` (same layout as `tile_atlas`: dedup by content, 4 px padding with stretched border, `scale` = nearest). Used by the host's `--dump-atlas`; returns the number of unique tiles (0 = nothing found / failure). */
int  vdp_hd_atlas_build(const char *out_png, const char *out_keys, int scale,
                        int cols, int ndirs, const char *const *dirs);

/* Builds the atlas + keys.txt directly from the collected keys in `v->hd_seen`
 * (VRAM/CRAM), without writing 8x8 PNGs per tile — this is the new `--dump-atlas`.
 * Writes the 1x PNG, the 4x PNG (if `out_png4x`), and keys.txt. If `merge_png`/
 * `merge_keys` exist, tiles from the previous atlas are included (accumulates
 * across sessions in a directory containing only the 3 files); the current run
 * wins when the key name matches. `pasta` is the informative text for keys.txt.
 * Returns the number of unique tiles (0 = nothing / failure). */
int  vdp_hd_atlas_build_seen(const Vdp *v, const char *out_png,
                             const char *out_png4x, const char *out_keys,
                             const char *merge_png, const char *merge_keys,
                             const char *pasta);

/* ---- composite sprite (the "full sprite" to edit in Gigapixel) --------
 * A Mega Drive sprite is a SAT (OAM) entry with 1..4 x 1..4 cells
 * 8x8, palette, flip, and priority. To edit/upscale the entire character
 * (instead of 8x8 cut tiles), the host scans the frame's SAT with
 * `vdp_sprite_scan`, builds the sprite PNG with `vdp_sprite_compose` (flip
 * already resolved, alpha 0 where transparent) and writes the tile metadata.
 * On return, `vdp_sprite_split_tiles` cuts the edited PNG (any integer
 * factor k) back into the key PNGs consumed by the HD package. */

typedef struct VdpSprite {
    int x, y;              /* screen corner (OAM - 128), in px           */
    int w, h;              /* tamanho do sprite em px (8..32)            */
    uint8_t index;         /* index in SAT (0..79)                      */
    uint8_t hsz, vsz;      /* size in cells (1..4)                  */
    uint16_t pattern;      /* base standard (attr & 0x7FF)                 */
    uint8_t pal;           /* linha de paleta (0..3)                     */
    uint8_t flip;          /* bit0 = H, bit1 = V                         */
    uint8_t prio;          /* bit 15 do atributo                         */
} VdpSprite;

typedef struct VdpSpriteTile {
    int x, y;              /* screen corner of the cell                    */
    uint16_t pattern;      /* cell standard (post-flip, like the render) */
    uint8_t pal;           /* linha de paleta                            */
    uint8_t flip;          /* flip do SPRITE (a chave do pacote)         */
    uint32_t hash;         /* hash FNV of the pattern content in VRAM     */
    uint32_t cram;         /* hash of the 16 colors of the palette line  */
    uint64_t mask;         /* bit (y*8+x) = pixel of the OWN pattern (1 = opaque).
                            * The sprite_split uses the mask to avoid writing to the
                            * tile the pixel of a LATER sprite that covers the
                            * cell (otherwise the same key would come out with different
                            * contents and the roundtrip would no longer be 0 px). */
} VdpSpriteTile;

/* Scans the SAT link chain and returns the visible sprites on screen
 * (1x = 320x224), in list order. Returns the count (<= max). Does not alter the
 * render: it is dump instrumentation. */
int vdp_sprite_scan(const Vdp *v, VdpSprite *out, int max);

/* Builds the composite sprite in RGBA (malloc in *out; free with free()). Applies
 * the sprite flip as the render (the pattern pixel is read at the screen position)
 * and returns 1 on success. */
int vdp_sprite_compose(const Vdp *v, const VdpSprite *s, uint32_t **out,
                       int *w, int *h);

/* Lists the 8x8 tiles of the sprite in scan order (line by line), with the
 * pattern already resolved by the flip and the content hash in VRAM. Returns the count. */
int vdp_sprite_tiles(const Vdp *v, const VdpSprite *s, VdpSpriteTile *out,
                     int max);

/* Connected components of sprites (safety net for dump clustering):
 * two sprites enter the same component when their boxes touch with a gap
 * of `gap` px. Fills `comp[i]` (id 0..nc-1) and returns the number of components.
 * `vdp_sprite_main_component` marks in `keep[i]` (1 = kept) the main component
 * — the one containing the anchor (actor foot; anc_x/anc_y < -16384 ignored)
 * or, without an anchor, the one with the largest area (the dominant palette of the group breaks ties) — and
 * returns the number of sprites kept. This is what discards islands of ANOTHER actor that
 * the proximity heuristic glued to the figure. */
int vdp_sprite_components(const VdpSprite *sp, int n, int gap, int *comp);
int vdp_sprite_main_component(const VdpSprite *sp, int n, int gap, int anc_x,
                              int anc_y, uint8_t *keep);

/* Connected components PIXEL by PIXEL of an already composed figure (RGBA): two
 * opaque pixels enter the same component when they are within `gap` px (Chebyshev gap;
 * gap 0 = 8-connected). Fills `label[i]` (id 0..nc-1; -1 in transparents) and returns the number of components. This is the fine cut of
 * `--dump-sprites`: sprite boxes may touch with a gap without their
 * PIXELS touching (the Tyris jump case, where the body box touches the hammer of another actor). */
int vdp_sprite_rgba_components(const uint32_t *rgba, int w, int h, int gap,
                               int *label);
/* Marks in `mask` (w*h bytes) only the pixels of the main component — the one
 * containing the anchor (anc_x/anc_y in figure coords; values < -16384 ignored)
 * or, without an anchor, the one with the largest area. Returns the number of opaque pixels kept.
 * After applying the mask, the figure has exactly 1 component (gap `gap`). */
int vdp_sprite_mask_main(const uint32_t *rgba, int w, int h, int gap,
                         int anc_x, int anc_y, uint8_t *mask);

/* ---- package per character (--hd-char) ------------------------------------
 * The dump organizes figures by actor (`ax`/`tyris`/`gilius`, `inimigos`,
 * `hud`) and the host loads the selected character's set. These
 * helpers are used by the host and the dump; they stay in the core for the
 * `decomp_test` to verify the parse. */
const char *vdp_hd_char_name(int idx);          /* 0..2 -> ax/tyris/gilius */
int  vdp_hd_char_parse(const char *s);          /* "0".."2" / "auto" (-1 = erro) */
/* Subfolder of the dump for the JSON `character` field ("inimXX" -> "inimigos";
 * empty/NULL -> "hud"). Returns a stable literal. */
const char *vdp_sprite_actor_folder(const char *personagem);

/* Crops the edited sprite (`edited` w x h, factor k >= 1) into k*8 x
 * k*8 cells and writes one PNG per key into the `dir` directory (which must exist), in
 * the HD package format: p%03X_pal%u_f%u_%08X.png. Returns the number of PNGs. */
int vdp_sprite_split_tiles(const uint32_t *edited, int w, int h, int k,
                           const VdpSpriteTile *tiles, int ntiles,
                           const char *dir);

/* Dump: enables collection of keys seen in the next `vdp_render` and writes one PNG
 * per key + keys.txt into the directory (creates if it does not exist). Returns the number of PNGs. */
void vdp_hd_tex_dump_begin(Vdp *v);
int  vdp_hd_tex_dump_flush(Vdp *v, const char *dir, const char *rom_path);
/* Same, but collects only SPRITE keys (the characters/actors drawn
 * in the SAT) — this is the basis of --dump-chars. Keys accumulate between frames. */
void vdp_hd_chars_dump_begin(Vdp *v);
int  vdp_hd_chars_dump_count(const Vdp *v);
/* --dump-magic: also dumps the PLANE patterns seen in the window (the full-screen
 * magic art is drawn on plane A). Call AFTER flushing the sprites, with character collection enabled; keys.txt is rewritten with the whole dir. */
int  vdp_hd_tex_dump_flush_planes(Vdp *v, const char *dir);

/* ---- single PNG background per scene (optional) --------------------------------
 * `data/hd_bg/<scene>.png`: one PNG per scene with the full background (e.g., the strip of
 * the Stage 1 world, 1536x224). Pixels of the planes chosen by `bg_planes`
 * (bit0 = A, bit1 = B; default B) are sampled from the PNG at the same plane
 * coordinates as the render — px = x - hscroll, py = y + vsram — with repetition
 * (modulo) at the edges; alpha 0 leaves the original VDP pixel (sky/backdrop holes and HUD/sprite remain normal). Without PNG, render is identical. */
int  vdp_hd_bg_load(Vdp *v, const char *path);   /* reads 1 PNG; 1 = loaded   */
void vdp_hd_bg_clear(Vdp *v);                    /* releases the current background      */
int  vdp_hd_bg_on(const Vdp *v);                 /* 1 = there is a loaded background   */
void vdp_hd_bg_set_planes(Vdp *v, int mask);     /* bit0 = A, bit1 = B       */
void vdp_hd_bg_size(const Vdp *v, int *w, int *h);
/* World size in px (e.g., 1536x224 in Stage 1). Derive the integer factor
 * of the PNG vs. the world (minimum of divisions; 1 = 1:1) so the 4x PNG
 * can be reduced without stretching. Call after load and whenever the scene/world changes. */
void vdp_hd_bg_set_world(Vdp *v, int w, int h);
int  vdp_hd_bg_scale(const Vdp *v);              /* fator derivado (>= 1)    */
int  vdp_hd_bg_world(const Vdp *v, int *w, int *h);
/* Procedural layer used only for the transparent sky background of Stage 1 HD. */
void vdp_hd_sky_stage1_set(Vdp *v, int on, uint32_t tick);
/* Enable/disable the HD background filter (default 1). With the filter enabled, output
 * less than the factor (e.g., PNG 6x in a 4x window) samples the block via box average
 * instead of skipping pixels; output >= factor remains nearest (1:1/enlargement).
 * With the filter disabled it is always nearest — this is the A/B test. */
void vdp_set_bg_filter(Vdp *v, int on);
int  vdp_bg_filter(const Vdp *v);
/* Enables/disables the HD TEXTURE filter (plane tiles, atlas, and sprites;
 * default 1). With the filter enabled, each cell whose PNG is larger than the
 * output cell (w > 8*S, e.g., 16x font with 5x output) is sampled by box
 * average per subpixel coverage — the remaster detail doesn't become blocky.
 * Output >= factor remains nearest (1:1/upscaling). With the filter disabled
 * it is always nearest (--hd-nearest). Without the HD package, nothing
 * changes (byte-by-byte parity). */
void vdp_set_hd_filter(Vdp *v, int on);
int  vdp_hd_filter(const Vdp *v);
/* Framebuffer render scale: `vdp_render` writes `w = base*scale` x
 * `h = height*scale` pixels and samples the HD background and HD textures
 * at the output subpixel. Scale 1 is the console frame (old behavior). */
void vdp_set_out_scale(Vdp *v, int scale);
int  vdp_out_scale(const Vdp *v);

/* Widescreen: total extra width in px (0 = console). Odd values round down in the offset (extra/2). The effective value in the render is this. */
void vdp_set_wide(Vdp *v, int extra);
int  vdp_wide(const Vdp *v);

/* World limits in px (host provides; 0/0 = off). In widescreen, the B-plane sample is clamped to this rectangle so that the extra area does not show the rolled-up plane outside the world (see `world_w` in the struct). */
void vdp_set_world(Vdp *v, int w, int h);
void vdp_world(const Vdp *v, int *w, int *h);

/* Color of a single pixel in a block (x,y = SCREEN position in the cell, 0..7; the H/V flip of the word is applied here). Returns 0xAARRGGBB with alpha 0 at index 0 — this is what the background exporter uses to build the PNG of the scene. */
uint32_t vdp_tile_pixel_rgba(const Vdp *v, uint16_t pattern, uint8_t pal,
                             uint8_t flip, int x, int y);

/* Derived addresses from registers (useful for those assembling content in VRAM). */
uint32_t vdp_plane_a_base(const Vdp *v);
uint32_t vdp_plane_b_base(const Vdp *v);
uint32_t vdp_window_base(const Vdp *v);
uint32_t vdp_sprite_base(const Vdp *v);
void     vdp_plane_size(const Vdp *v, int *nx, int *ny);

#ifdef __cplusplus
}
#endif
#endif /* VDP_H */
