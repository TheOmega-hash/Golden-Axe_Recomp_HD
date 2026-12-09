/* vdp.c — VDP model for the Mega Drive (mode 5), sufficient to reproduce the Golden Axe frames from VRAM/CRAM/VSRAM, as the hardware would do.
 * 
 * What this model covers:
 *   - registers 0..19 (with Golden Axe boot values);
 *   - 64 KiB VRAM with auto-increment and address commands (VRAM/CRAM/VSRAM);
 *   - Planes A and B with name tables (priority, palette line, flips),
 *     repetition dimensions/mask (register 16) and line-by-line scrolling (VSRAM);
 *   - Window plane (registers 17/18 define the starting corner);
 *   - Sprites: table in VRAM, sizes 8x8/8x16/16x16/32x32 (register 1 bits
 *     5-4), limit of 80 per frame and 20 per line (H40) / 16 (H32);
 *   - Mixing with priority: B < A < sprites, respecting the priority bit and the
 *     transparency (palette index 0).
 * 
 * Honestly simplified points (documented for the parity phase):
 *   - Horizontal window per line uses only the global limit (r17/r18);
 *   - Horizontal scrolling is maintained per line in `hscroll[]` (in hardware it comes
 *     from writes during HBlank; the port fills this vector directly);
 *   - Shadows/highlights and interlacing are not yet implemented.
 */
#include "vdp.h"
#include "png.h"
#include "ga_smoke.h"

/* Tools that link vdp.c without the smoke module (e.g., verify_tex)
 * continue compiling: without ga_smoke.c the linker resolves these weak symbols
 * and the render is exactly like the console (no layer is composited). With the
 * module present, the strong definitions of ga_smoke.c win. */
#if defined(__GNUC__)
__attribute__((weak)) int ga_smoke_sample(const struct GaSmoke *s, int layer,
                                          int x, int y, uint32_t *out)
{
    (void)s; (void)layer; (void)x; (void)y; (void)out;
    return 0;
}
__attribute__((weak)) int ga_smoke_sample_base(const struct GaSmoke *s,
                                               int layer, int x, int y,
                                               uint32_t *out)
{
    (void)s; (void)layer; (void)x; (void)y; (void)out;
    return 0;
}
__attribute__((weak)) int ga_smoke_mode(const struct GaSmoke *s)
{
    (void)s;
    return 0;
}
__attribute__((weak)) int ga_smoke_additive(const struct GaSmoke *s)
{
    (void)s;
    return 0;
}
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _OPENMP
#include <omp.h>
#endif

/* Multithreaded render (vdp_render splits the screen rows between threads).
 * Caches written during the frame must be safe:
 *  - pattern/CRAM hashes: all computed at the start of the frame (read-only after);
 *  - texture lookup cache: one per thread, invalidated by g_hd_gen (new frame or new pack);
 *  - filtered samples: allocation under g_filt_lock (values are deterministic).
 * GA_THREADS=N sets the thread count (1 = old single-thread path). */
static unsigned g_hd_gen = 1;
static _Thread_local uint32_t tl_rkey[1024];
static _Thread_local unsigned tl_rgen[1024];
static _Thread_local const struct VdpHdTex *tl_rval[1024];
static volatile int g_filt_lock;
#include <dirent.h>

/* Valores de registradores do boot do Golden Axe (tabela em $D64). */
static const uint16_t kGaBootRegs[] = {
    0x8004, 0x8134, 0x9011, 0x8B00, 0x8C81, 0x832C, 0x8554, 0x8D2B,
    0x8230, 0x8407, 0x8600, 0x8700, 0x8A00, 0x8E00, 0x8F02, 0x9100, 0x9200
};

static uint32_t sprite_base(const Vdp *v);

void vdp_write_reg(Vdp *v, int r, uint8_t val)
{
    if (r < 0 || r >= (int)(sizeof(v->reg) / sizeof(v->reg[0]))) return;
    v->reg[r] = val;
    if (r == 1) {
        v->display_enable = (val & 0x80) ? 1 : 0;
        /* bits 5-4: sprite size (0=8x8, 1=8x16, 2=16x16, 3=32x32) */
    }
}

void vdp_init(Vdp *v)
{
    memset(v, 0, sizeof(*v));
    for (size_t i = 0; i < sizeof(kGaBootRegs) / sizeof(kGaBootRegs[0]); ++i) {
        uint16_t w = kGaBootRegs[i];
        vdp_write_reg(v, (w >> 8) & 0x1F, w & 0xFF);
    }
    v->ctrl_mem = 0;
    v->ctrl_addr = 0;
    v->frame_seconds = 1.0 / 60.0;          /* NTSC; PAL = 1/50 (r1 bit 3 decide) */
    v->bg_planes = 2;                       /* background = plane B (world) by default */
    v->bg_scale = 1;                        /* background PNG 1:1 (no rescale)    */
    v->bg_filter = 1;                       /* downsample with box average by default   */
    v->hd_filter = 1;                       /* tiles/atlas/sprites same as background   */
    v->out_scale = 1;                       /* framebuffer 1x (console frame) */
    v->atlas_scale = 1;                     /* no atlas: factor 1 (neutral)        */
}

void vdp_write_ctrl(Vdp *v, uint16_t cmd)
{
    if ((cmd & 0x8000) && !(cmd & 0x4000)) {         /* 0b10rrrrrrr vvvvvvvv */
        vdp_write_reg(v, (cmd >> 8) & 0x1F, cmd & 0xFF);
        return;
    }
    switch ((cmd >> 14) & 3) {
    case 0:                                          /* high bits of the address */
        v->ctrl_addr = (v->ctrl_addr & 0x3FFFu) | (((uint32_t)(cmd & 0x3Fu)) << 14);
        break;
    case 1:                                          /* VRAM: bits baixos (14) */
        v->ctrl_mem = 0;
        v->ctrl_addr = cmd & 0x3FFFu;
        break;
    case 2:                                          /* VSRAM (0b10 with bit 15 cleared) */
        v->ctrl_mem = 2;
        v->ctrl_addr = cmd & 0x7Eu;
        break;
    default:                                         /* CRAM */
        v->ctrl_mem = 1;
        v->ctrl_addr = cmd & 0x7Eu;
        break;
    }
}

void vdp_write_data(Vdp *v, uint16_t val)
{
    if (v->ctrl_mem == 1) {                          /* CRAM */
        uint32_t i = (v->ctrl_addr >> 1) & (VDP_CRAM_COLORS - 1);
        v->cram[i] = val & 0x1FF;
        v->ctrl_addr += 2;
    } else if (v->ctrl_mem == 2) {                   /* VSRAM */
        uint32_t i = (v->ctrl_addr >> 1) % VDP_VSRAM_WORDS;
        v->vsram[i] = (int16_t)(val & 0x3FF);
        if (v->vsram[i] > 511 - 256) v->vsram[i] -= 512;   /* sinal em 9 bits */
        v->ctrl_addr += 2;
    } else {                                         /* VRAM (auto-incremento r15) */
        uint32_t a = v->ctrl_addr & 0xFFFF;
        v->vram[a] = (uint8_t)(val >> 8);
        if ((v->reg[15] & 1) == 0) {                 /* incremento par: escreve os 2 bytes */
            v->vram[(a + 1) & 0xFFFF] = (uint8_t)(val & 0xFF);
            v->ctrl_addr += 2;
        } else {
            v->ctrl_addr += 1;                       /* odd increment: only the high byte */
        }
    }
}

void vdp_write_vram(Vdp *v, uint32_t addr, const uint8_t *src, uint32_t len)
{
    for (uint32_t i = 0; i < len; ++i) v->vram[(addr + i) & 0xFFFF] = src[i];
}

void vdp_clear_vram(Vdp *v)
{
    if (v) memset(v->vram, 0, sizeof(v->vram));
}

/* Remove all sprites from the screen, like a game does: moving the sprite out
 * of the visible area. The position field has modulo 512 wrapping, so "hiding" is not
 * simply using a large value — with y = 511 the sprite would reappear at the
 * first lines (py = y + 1). We use y = -32 (0x1E0), which keeps even the largest
 * sprite (32x32) entirely above the screen: py = y + 32 ≥ 32 for any visible line. */
void vdp_hide_sprites(Vdp *v)
{
    if (!v) return;
    const uint32_t st = sprite_base(v);
    for (uint32_t s = 0; s < VDP_MAX_SPRITES; ++s) {
        const uint32_t a = (st + s * 8u) & 0xFFFFu;
        v->vram[a] = 0x01;                    v->vram[(a + 1u) & 0xFFFFu] = 0xE0;   /* y = -32 */
        v->vram[(a + 2u) & 0xFFFFu] = 0x00;   v->vram[(a + 3u) & 0xFFFFu] = 0x00;   /* standard/attributes */
        v->vram[(a + 4u) & 0xFFFFu] = 0x00;   v->vram[(a + 5u) & 0xFFFFu] = 0x00;   /* x */
        v->vram[(a + 6u) & 0xFFFFu] = 0x00;   v->vram[(a + 7u) & 0xFFFFu] = 0x00;   /* link */
    }
}

/* Copies cells to VRAM. Capture data is already in native mode 5 format
 * (4bpp packed: 2 pixels per byte) — unlike the Master System, the Mega Drive
 * VDP does NOT use bitplanes (confirmed in jgenesis and Genesis Plus GX,
 * update_bg_pattern_cache_m5). The name "chunky" remains due to tool heritage. */
void vdp_upload_chunky(Vdp *v, uint32_t vram_addr, const uint8_t *chunky, uint32_t n_cells)
{
    vdp_write_vram(v, vram_addr, chunky, n_cells * 32u);
}

void vdp_load_palette_line(Vdp *v, int line, const uint16_t *words16)
{
    if (line < 0 || line > 3) return;
    for (int i = 0; i < 16; ++i) v->cram[line * 16 + i] = words16[i] & 0x1FF;
}

/* Mega Drive CRAM format: ----BBB0 GGG0 RRR0 (9 bits used). Each channel has
 * 8 levels; conversion to 8 bits uses the NON-LINEAR scaling of the hardware used by
 * jgenesis (vdp/colors.rs) and tools/galayers.py — without it colors come out ~30 %
 * darker than the capture (old tools used 5 bits). */
static const uint8_t NL[8] = { 0, 52, 87, 116, 144, 172, 206, 255 };

uint32_t vdp_cram_rgb(const Vdp *v, uint16_t idx)
{
    uint32_t c = v->cram[idx & (VDP_CRAM_COLORS - 1)];
    uint32_t r = (c >> 1) & 7u;                      /* bits 3-1 = R */
    uint32_t g = (c >> 5) & 7u;                      /* bits 7-5 = G */
    uint32_t b = (c >> 9) & 7u;                      /* bits 11-9 = B */
    return 0xFF000000u | ((uint32_t)NL[r] << 16)
                       | ((uint32_t)NL[g] << 8)
                       |  (uint32_t)NL[b];
}

/* ---- derived addresses from registers --------------------------------- */

static int vdp_h32(const Vdp *v) { return (v->reg[12] & 0x01) ? 0 : 1; }   /* R12 RS1 */

static uint32_t plane_a_base(const Vdp *v) { return ((uint32_t)((v->reg[2] >> 3) & 7)) << 13; }
static uint32_t plane_b_base(const Vdp *v) { return ((uint32_t)(v->reg[4] & 7)) << 13; }
static uint32_t window_base(const Vdp *v)   { return ((uint32_t)((v->reg[3] >> 1) & 0x3F)) << 11; }
static uint32_t sprite_base(const Vdp *v)   { return ((uint32_t)(v->reg[5] & 0xFE)) << 9; }

/* Plane dimensions (register 16): bits 1-0 = width, bits 5-4 = height;
 * 00=32, 01=64, 10/11=128 cells (the stride of the name table is the width). */
static void plane_size(const Vdp *v, int *nx, int *ny)
{
    static const int sz[4] = {32, 64, 128, 128};
    *nx = sz[v->reg[16] & 3];
    *ny = sz[(v->reg[16] >> 4) & 3];
}

static uint16_t rd_word_le(const Vdp *v, uint32_t a)
{
    a &= 0xFFFF;
    return (uint16_t)((v->vram[a] << 8) | v->vram[(a + 1) & 0xFFFF]);
}

/* Public accessor for derived addresses. */
uint32_t vdp_plane_a_base(const Vdp *v) { return plane_a_base(v); }
uint32_t vdp_plane_b_base(const Vdp *v) { return plane_b_base(v); }
uint32_t vdp_window_base(const Vdp *v)  { return window_base(v); }
uint32_t vdp_sprite_base(const Vdp *v)  { return sprite_base(v); }
void     vdp_plane_size(const Vdp *v, int *nx, int *ny) { plane_size(v, nx, ny); }

/* ---- pacote de texturas HD (opcional) ------------------------------------ */

#define HD_HASH_SIZE 8192

static uint32_t hd_key(uint16_t pattern, uint8_t pal, uint8_t flip, uint8_t row) {
    return (uint32_t)(pattern & 0x7FF) | ((uint32_t)(pal & 3) << 11) |
           ((uint32_t)(flip & 3) << 13) | ((uint32_t)row << 15);
}

/* Key file name: p%03X_pal%u_f%u_%08X[_c%08X].png. The suffix `_c`
 * (CRAM hash) only appears in new dumps; old packages continue without it. */
static void hd_name(char *out, size_t n, uint16_t pattern, uint8_t pal,
                    uint8_t flip, uint32_t thash, uint32_t cram) {
    if (cram)
        snprintf(out, n, "p%03X_pal%u_f%u_%08X_c%08X.png", pattern, pal, flip,
                 thash, cram);
    else
        snprintf(out, n, "p%03X_pal%u_f%u_%08X.png", pattern, pal, flip, thash);
}

/* Hash of the standard CONTENT (32 bytes) in VRAM. This is what binds a PNG from
 * the package to the animation frame from which it was dumped: the player/enemy
 * reuses the same pattern numbers in different frames, so without the hash the
 * override would draw the old frame over the current one. */
static uint32_t hd_pattern_hash(const Vdp *v, uint16_t pattern) {
    uint32_t a = ((uint32_t)(pattern & 0x7FF) << 5) & 0xFFFF;
    uint32_t h = 2166136261u;
    int i;
    for (i = 0; i < 32; i++) {
        h ^= v->vram[(a + (uint32_t)i) & 0xFFFF];
        h *= 16777619u;
    }
    return h ? h : 1u;
}

static uint32_t hd_pat_hash_cached(const Vdp *v, uint16_t pattern) {
    uint32_t p = (uint32_t)(pattern & 0x7FF);
    Vdp *m = (Vdp *)v;                       /* mutable cache (const for outside) */
    if (!m->pat_hash_ok[p]) {
        m->pat_hash[p] = hd_pattern_hash(v, pattern);
        m->pat_hash_ok[p] = 1;
    }
    return m->pat_hash[p];
}

/* Hash for the 16 colors of the palette line (CRAM). The SAME standard can be
 * recolored by CRAM (the $31 green and $32 purple of Stage 1 share the
 * art): without this hash both dumps would have contested the same key and an
 * enemy would exit with the other's color. The dump writes `_c%08X` in the
 * name; the loader only applies when the palette line is still that one (in a
 * flash the color changes and the override falls back to the VDP — the safe
 * behavior). */
static uint32_t hd_cram_hash_calc(const Vdp *v, uint8_t pal) {
    uint32_t h = 2166136261u;
    int i;
    for (i = 0; i < 16; i++) {
        uint16_t c = v->cram[((uint16_t)(pal & 3) * 16u + (uint16_t)i) & 63u];
        h ^= (uint32_t)(c & 0xFF); h *= 16777619u;
        h ^= (uint32_t)(c >> 8);   h *= 16777619u;
    }
    return h ? h : 1u;
}

/* Frame-based caching version (the renderer samples thousands of cells; CRAM
 * only changes between frames, and `vdp_render` clears the cache at the start). */
static uint32_t hd_cram_hash(const Vdp *v, uint8_t pal) {
    Vdp *m = (Vdp *)v;
    if (!m->hd_cram_ok[pal & 3]) {
        m->hd_cram[pal & 3] = hd_cram_hash_calc(v, pal);
        m->hd_cram_ok[pal & 3] = 1;
    }
    return m->hd_cram[pal & 3];
}

/* Searches for the key texture. `cur` is the content hash of the pattern in VRAM and
 * `cram` is the palette line hash: with MORE THAN ONE entry for the same
 * key (animated pattern and/or recolored), prefer the one that matches both —
 * without this the choice depended on load order and one of the frames would come out with the
 * art/color of the other. Entries without content hash (`thash == 0`, old package)
 * still count. `cram == 0` searches for the old format (without CRAM in the
 * name), which applies to any palette. Returns -1 if it does not exist. */
static int hd_find(const Vdp *v, uint32_t key, uint32_t cur, uint32_t cram) {
    uint32_t h;
    int first = -1;
    if (!v->hd_hash || !v->hd_count)
        return -1;
    h = (key * 2654435761u) >> 19;                 /* 13 bits -> 8192 */
    for (;;) {
        int idx = v->hd_hash[h & (HD_HASH_SIZE - 1)];
        if (idx == 0)
            return first;
        if (v->hd[idx - 1].key == key && v->hd[idx - 1].cram == cram) {
            if (cur == 0)
                return idx - 1;              /* "a chave existe?" (atlas) */
            if (v->hd[idx - 1].thash == cur)
                return idx - 1;
            if (v->hd[idx - 1].thash == 0 && first < 0)
                first = idx - 1;
        }
        h++;
    }
}

static void hd_insert(Vdp *v, int idx) {
    uint32_t h = (v->hd[idx].key * 2654435761u) >> 19;
    while (v->hd_hash[h & (HD_HASH_SIZE - 1)] != 0)
        h++;
    v->hd_hash[h & (HD_HASH_SIZE - 1)] = idx + 1;
}

void vdp_hd_tex_clear(Vdp *v) {
    if (!v) return;
    g_hd_gen++;                                  /* drop per-thread lookups */
    if (v->hd_hash) {
        free(v->hd_hash);
        v->hd_hash = NULL;
    }
    if (v->hd) {
        int i;
        for (i = 0; i < v->hd_count; i++) {
            free(v->hd[i].filtered);
            if (v->hd[i].owned)
                free(v->hd[i].rgba);       /* atlas: pixels are from atlas_rgba */
        }
        free(v->hd);
        v->hd = NULL;
    }
    free(v->atlas_rgba);
    v->atlas_rgba = NULL;
    v->atlas_w = v->atlas_h = 0;
    v->atlas_scale = 1;
    v->hd_count = 0;
    v->hd_cap = 0;
    v->hd_sprites_only = 0;
    v->hd_sem_hash = 0;
}

void vdp_hd_tex_free(Vdp *v) {
    if (!v) return;
    vdp_hd_tex_clear(v);
    free(v->hd_lazy);
    v->hd_lazy = NULL;
    v->hd_lazy_count = v->hd_lazy_cap = 0;
    v->hd_lazy_dir[0] = '\0';
}

int vdp_hd_tex_count(const Vdp *v) { return v ? v->hd_count : 0; }
void vdp_hd_tex_set_sprites_only(Vdp *v, int on) { if (v) v->hd_sprites_only = on ? 1 : 0; }

/* HD texture resolved for a single 8x8 cell, in SCREEN coordinates. `tex` NULL
 * = no override; (dx,dy) = screen position within the cell (0..7). The PNG from
 * the package is saved "as is" (the dump already applies the flip), and the renderer
 * passes the screen position — NOT the already-mirrored standard pixel, otherwise the
 * flip would be applied twice (that was the stretching bug). */
typedef struct HdCell {
    const VdpHdTex *tex;
    int dx, dy;
} HdCell;

/* Resolve the texture of the key (same rules as the old `hd_sample`): hash of
 * content and CRAM choose the right variant and disable the override when the
 * VRAM/CRAM changed. Returns NULL if there is no texture (the pixel falls to the VDP). */
static const VdpHdTex *hd_resolve_uncached(const Vdp *v, uint16_t pattern, uint8_t pal,
                                  uint8_t flip, int dy, HdCell *out) {
    int idx;
    VdpHdTex *t;                  /* mutable: stores seen_hash/ambiguous */
    uint32_t cur;

    if (!v->hd_count || dy < 0 || dy > 7)
        return NULL;
    /* The hash of the pattern content and the CRAM hash are used for lookups: with
     * repeated keys (frames of the same animation and recolored enemies) they
     * choose the correct entry. Priority: line+CRAM, block+CRAM, and then the
     * old package without CRAM (which applies to any palette). */
    cur = hd_pat_hash_cached(v, pattern);
    {
        uint32_t cram = hd_cram_hash(v, pal);
        idx = hd_find(v, hd_key(pattern, pal, flip, (uint8_t)dy), cur, cram);
        if (idx < 0)
            idx = hd_find(v, hd_key(pattern, pal, flip, 0xFF), cur, cram);
        if (idx < 0)
            idx = hd_find(v, hd_key(pattern, pal, flip, (uint8_t)dy), cur, 0);
        if (idx < 0)
            idx = hd_find(v, hd_key(pattern, pal, flip, 0xFF), cur, 0);
    }
    if (idx < 0)
        return NULL;
    t = &v->hd[idx];
    if (t->w <= 0 || t->h <= 0)
        return NULL;
    /* Package with hash (new dump): only valid if the VRAM still contains the content of
     * the dumped frame. Package without hash: always applies, but if the default
     * content changes (animated default) the override is disabled immediately — before it
     * was drawing the wrong frame over the correct one. */
    if (t->thash) {
        if (cur != t->thash)
            return NULL;
    } else if (t->ambiguous) {
        return NULL;
    } else if (t->seen_hash == 0) {
        t->seen_hash = cur;
    } else if (t->seen_hash != cur) {
        t->ambiguous = 1;
        return NULL;
    }
    out->tex = t;
    return t;
}

/* VRAM/CRAM and the packet are constants during a render. It even reuses pixel neighbor misses; the frame start invalidates all slots. */
static const VdpHdTex *hd_resolve(const Vdp *v, uint16_t pattern, uint8_t pal,
                                 uint8_t flip, int dy, HdCell *out) {
    uint32_t key = hd_key(pattern, pal, flip, (uint8_t)dy) + 1u;
    unsigned slot = (key * 2654435761u) >> 22;
    if (tl_rgen[slot] != g_hd_gen || tl_rkey[slot] != key) {
        tl_rval[slot] = hd_resolve_uncached(v, pattern, pal, flip, dy, out);
        tl_rkey[slot] = key;
        tl_rgen[slot] = g_hd_gen;
    }
    out->tex = tl_rval[slot];
    return out->tex;
}

/* NEAREST sample of the cell (old rule): sx = dx*w/8, sy = dy*h/8, with
 * clamp to fit within the PNG. In the line variant (`_y`), only the 1st
 * line of the file is used. */
static uint32_t hd_nearest(const VdpHdTex *t, int dx, int dy) {
    int stride = t->stride ? t->stride : t->w;
    int sx = dx * t->w / 8;
    int sy = (t->row == 0xFF) ? (dy * t->h / 8) : 0;
    if (sx >= t->w) sx = t->w - 1;
    if (sy >= t->h) sy = t->h - 1;
    return t->rgba[(size_t)sy * (size_t)stride + (size_t)sx];
}

/* Samples the cell for the subpixel (rx,ry) of the base pixel, with output scale
 * S. With HD filter enabled and the PNG larger than the cell in OUTPUT (w > 8*S on
 * the axis), performs box average by COVERAGE of that subpixel: the interval covered
 * in PNG units is [g*w, (g+1)*w) with g = dx*S+rx and denominator 8*S — the
 * same continuous mapping of the cell, WITHOUT clamp/bleed from neighboring edges
 * (the last subpixel ends exactly at the end of the region). Alpha is
 * premultiplied (transparent does not pull RGB). The returned color maintains the
 * average alpha of the area: the final compositor blends the semi-transparent edge
 * with the scene, instead of drawing it as an opaque block.
 * Axes smaller or equal to output and filter disabled continue nearest — with the
 * HD package absent the path is not even called (byte-by-byte parity). */
static int hd_cell_sample_uncached(const Vdp *v, const HdCell *hc, int rx, int ry, int S,
                          uint32_t *out) {
    const VdpHdTex *t = hc->tex;
    const int D = 8 * S;
    int box_x, box_y, jx0, jx1, jy0, jy1, jx, jy;
    int nx = 0, ny = 0;
    int x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    uint64_t sr = 0, sg = 0, sb = 0, sa = 0, sw = 0;

    if (!t)
        return 0;
    box_x = (t->w > D);
    box_y = (t->row == 0xFF) && (t->h > D);
    if (!v->hd_filter || (!box_x && !box_y)) {
        *out = hd_nearest(t, hc->dx, hc->dy);
        return ((*out >> 24) & 0xFF) != 0;
    }
    if (box_x) {
        x0 = (hc->dx * S + rx) * t->w;
        x1 = x0 + t->w;
        jx0 = x0 / D;
        jx1 = (x1 - 1) / D;
    } else {
        nx = hc->dx * t->w / 8;
        if (nx >= t->w) nx = t->w - 1;
        jx0 = jx1 = 0;
    }
    if (box_y) {
        y0 = (hc->dy * S + ry) * t->h;
        y1 = y0 + t->h;
        jy0 = y0 / D;
        jy1 = (y1 - 1) / D;
    } else {
        ny = (t->row == 0xFF) ? (hc->dy * t->h / 8) : 0;
        if (ny >= t->h) ny = t->h - 1;
        jy0 = jy1 = 0;
    }
    {
        const int stride = t->stride ? t->stride : t->w;
        for (jx = jx0; jx <= jx1; jx++) {
            int wx = 1, sx;
            if (box_x) {
                int lox = (x0 > jx * D) ? x0 : jx * D;
                int hix = (x1 < (jx + 1) * D) ? x1 : (jx + 1) * D;
                wx = hix - lox;
                if (wx <= 0)
                    continue;
                sx = jx;
            } else {
                sx = nx;
            }
            for (jy = jy0; jy <= jy1; jy++) {
                int wy = 1, sy;
                uint32_t c;
                int a;
                if (box_y) {
                    int loy = (y0 > jy * D) ? y0 : jy * D;
                    int hiy = (y1 < (jy + 1) * D) ? y1 : (jy + 1) * D;
                    wy = hiy - loy;
                    if (wy <= 0)
                        continue;
                    sy = jy;
                } else {
                    sy = ny;
                }
                c = t->rgba[(size_t)sy * (size_t)stride + (size_t)sx];
                a = (int)((c >> 24) & 0xFF);
                sr += (uint64_t)((c >> 16) & 0xFF) * (uint64_t)a *
                      (uint64_t)(wx * wy);
                sg += (uint64_t)((c >> 8) & 0xFF) * (uint64_t)a *
                      (uint64_t)(wx * wy);
                sb += (uint64_t)(c & 0xFF) * (uint64_t)a *
                      (uint64_t)(wx * wy);
                sa += (uint64_t)a * (uint64_t)(wx * wy);
                sw += (uint64_t)(wx * wy);
            }
        }
    }
    if (sa == 0 || sw == 0)
        return 0;
    *out = ((uint32_t)(sa / sw) << 24) | ((uint32_t)(sr / sa) << 16) |
           ((uint32_t)(sg / sa) << 8) | (uint32_t)(sb / sa);
    return ((*out >> 24) & 0xFF) != 0;
}

/* `top` uses conventional alpha (not premultiplied) and sits above `bottom`.
 * The framebuffer remains opaque; the transparency of the HD PNGs only defines how much
 * of the art enters over the pixel that the Mega Drive already rendered underneath. */
static inline uint32_t rgba_over(uint32_t top, uint32_t bottom)
{
    const unsigned a = top >> 24;
    /* HD backgrounds and almost all internal sprite pixels are opaque.
     * Avoids three divisions per pixel in the dominant 4x/6x render case. */
    if (a == 255u) return top;
    if (a == 0u) return bottom;
    const unsigned ia = 255u - a;
    const unsigned r = (((top >> 16) & 0xFFu) * a +
                        ((bottom >> 16) & 0xFFu) * ia + 127u) / 255u;
    const unsigned g = (((top >> 8) & 0xFFu) * a +
                        ((bottom >> 8) & 0xFFu) * ia + 127u) / 255u;
    const unsigned b = ((top & 0xFFu) * a + (bottom & 0xFFu) * ia + 127u) / 255u;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static int hd_cell_varies(const Vdp *v, const HdCell *hc, int S) {
    return hc->tex && v->hd_filter &&
        (hc->tex->w > 8 * S || (hc->tex->row == 0xFF && hc->tex->h > 8 * S));
}

/* Filters only the actually seen samples. 0 = pending, 1 = transparent;
 * opaque box samples always have alpha FF. The package releases the cache along
 * with the texture; changing scale discards the previous size. */
static int hd_cell_sample(const Vdp *v, const HdCell *hc, int rx, int ry, int S,
                          uint32_t *out) {
    VdpHdTex *t = (VdpHdTex *)hc->tex;
    int D = 8 * S;
    size_t pos;
    uint32_t c;
    if (!hd_cell_varies(v, hc, S))
        return hd_cell_sample_uncached(v, hc, rx, ry, S, out);
    if (t->filtered_scale != S) {
        while (__sync_lock_test_and_set(&g_filt_lock, 1)) { }
        if (t->filtered_scale != S) {
            free(t->filtered);
            t->filtered = (uint32_t *)calloc((size_t)D * D, sizeof(uint32_t));
            __sync_synchronize();
            t->filtered_scale = S;
        }
        __sync_lock_release(&g_filt_lock);
    }
    if (!t->filtered)
        return hd_cell_sample_uncached(v, hc, rx, ry, S, out);
    pos = (size_t)(hc->dy * S + ry) * D + hc->dx * S + rx;
    c = t->filtered[pos];
    if (!c) {
        if (!hd_cell_sample_uncached(v, hc, rx, ry, S, &c)) c = 1;
        t->filtered[pos] = c;
    }
    if (c == 1) return 0;
    *out = c;
    return 1;
}

/* Marks the key (of the block) as used in the frame (for the dump). */
static void hd_mark(Vdp *v, uint16_t pattern, uint8_t pal, uint8_t flip) {
    uint32_t key;
    int i;
    if (!v->hd_dump_on ||
        v->hd_seen_n >= (int)(sizeof v->hd_seen / sizeof v->hd_seen[0]))
        return;
    key = hd_key(pattern, pal, flip, 0xFF);
    for (i = 0; i < v->hd_seen_n; i++)
        if (v->hd_seen[i] == key)
            return;
    v->hd_seen[v->hd_seen_n++] = key;
}

/* Marks the key as coming from a SPRITE (character). Accumulates between frames
 * when the --dump-chars mode is on (the list is not cleared every frame). */
static void hd_mark_spr(Vdp *v, uint16_t pattern, uint8_t pal, uint8_t flip) {
    uint32_t key;
    int i;
    if (!v->hd_dump_on || !v->hd_dump_spr ||
        v->hd_seen_spr_n >= (int)(sizeof v->hd_seen_spr /
                                  sizeof v->hd_seen_spr[0]))
        return;
    key = hd_key(pattern, pal, flip, 0xFF);
    for (i = 0; i < v->hd_seen_spr_n; i++)
        if (v->hd_seen_spr[i] == key)
            return;
    v->hd_seen_spr[v->hd_seen_spr_n++] = key;
}

/* Key name accepted by the loader:
 *   p%x_pal%u_f%u[_y%u][_%x][_c%x].png
 * The `_c%x` is the hash of the CRAM of the palette line (optional; old package does
 * not have it and applies to any palette). */
static int hd_parse_name(const char *name, unsigned *pattern, unsigned *pal,
                         unsigned *flip, unsigned *row, unsigned *thash,
                         unsigned *cram) {
    unsigned p, pa, fl, r = 0xFF, th = 0, cr = 0;

    if (sscanf(name, "p%x_pal%u_f%u_y%u_%x_c%x.png",
               &p, &pa, &fl, &r, &th, &cr) == 6) {
        if (r > 7) return 0;
    } else if (sscanf(name, "p%x_pal%u_f%u_%x_c%x.png",
                      &p, &pa, &fl, &th, &cr) == 5) {
        r = 0xFF;
    } else if (sscanf(name, "p%x_pal%u_f%u_y%u_%x.png", &p, &pa, &fl, &r,
                      &th) == 5) {
        if (r > 7) return 0;
    } else if (sscanf(name, "p%x_pal%u_f%u_%x.png", &p, &pa, &fl, &th) == 4) {
        r = 0xFF;
    } else if (sscanf(name, "p%x_pal%u_f%u_y%u.png", &p, &pa, &fl, &r) == 4) {
        if (r > 7) return 0;
    } else {
        r = 0xFF;
        if (sscanf(name, "p%x_pal%u_f%u.png", &p, &pa, &fl) != 3)
            return 0;
    }
    if (p > 0x7FF || pa > 3 || fl > 3)
        return 0;
    *pattern = p; *pal = pa; *flip = fl; *row = r; *thash = th; *cram = cr;
    return 1;
}

/* Ensures the hash table and space in the package vector. 1 = ok. */
static int hd_reserve(Vdp *v) {
    if (!v->hd_hash) {
        v->hd_hash = calloc(HD_HASH_SIZE, sizeof(int));
        if (!v->hd_hash)
            return 0;
    }
    if (v->hd_count == v->hd_cap) {
        int cap = v->hd_cap ? v->hd_cap * 2 : 64;
        VdpHdTex *n = realloc(v->hd, (size_t)cap * sizeof *n);
        if (!n)
            return 0;
        v->hd = n;
        v->hd_cap = cap;
    }
    return 1;
}

/* Reads a file named "p%03X_pal%u_f%u[_y%u][_hash][_cCRAM].png" and
 * adds it to the package. */
static int hd_load_file(Vdp *v, const char *dir, const char *name) {
    char path[1024];
    unsigned pattern, pal, flip, row, thash, cram;
    uint32_t *rgba = NULL;
    int w = 0, h = 0;
    VdpHdTex *t;

    if (!hd_parse_name(name, &pattern, &pal, &flip, &row, &thash, &cram))
        return 0;
    /* On-demand loading visits the index more than once during animations.
     * If this exact variant is already in memory, it does not decode the PNG again. */
    if (hd_find(v, hd_key((uint16_t)pattern, (uint8_t)pal, (uint8_t)flip,
                          (uint8_t)row), (uint32_t)thash, (uint32_t)cram) >= 0)
        return 0;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (!ga_png_read_rgba(path, &rgba, &w, &h) || w <= 0 || h <= 0)
        return 0;
    if (!hd_reserve(v)) { free(rgba); return 0; }
    t = &v->hd[v->hd_count];
    memset(t, 0, sizeof *t);
    t->key = hd_key((uint16_t)pattern, (uint8_t)pal, (uint8_t)flip,
                    (uint8_t)row);
    t->pattern = (uint16_t)pattern;
    t->pal = (uint8_t)pal;
    t->flip = (uint8_t)flip;
    t->row = (uint8_t)row;
    t->w = w;
    t->h = h;
    t->stride = w;
    t->owned = 1;
    t->rgba = rgba;
    t->thash = (uint32_t)thash;
    t->cram = (uint32_t)cram;
    if (!t->thash)
        v->hd_sem_hash = 1;       /* pacote antigo: o render avisa e protege */
    hd_insert(v, v->hd_count);
    v->hd_count++;
    return 1;
}

static int hd_load_dir(Vdp *v, const char *dir, int clear) {
    DIR *d;
    struct dirent *e;
    int n = 0;

    if (!v || !dir)
        return 0;
    if (clear)
        vdp_hd_tex_clear(v);
    d = opendir(dir);
    if (!d)
        return 0;
    while ((e = readdir(d)) != NULL) {
        char sub[1024];
        DIR *d2;
        struct dirent *e2;
        if (e->d_name[0] == '.')
            continue;
        if (strstr(e->d_name, ".png")) {
            n += hd_load_file(v, dir, e->d_name);
            continue;
        }
        /* subfolder (e.g., title/, select/, stage1/): loads a level */
        snprintf(sub, sizeof sub, "%s/%s", dir, e->d_name);
        d2 = opendir(sub);
        if (!d2)
            continue;
        while ((e2 = readdir(d2)) != NULL) {
            if (e2->d_name[0] == 'p' && strstr(e2->d_name, ".png"))
                n += hd_load_file(v, sub, e2->d_name);
        }
        closedir(d2);
    }
    closedir(d);
    return n;
}

int vdp_hd_tex_load(Vdp *v, const char *dir) {
    return hd_load_dir(v, dir, 1);
}

int vdp_hd_tex_load_add(Vdp *v, const char *dir) {
    return hd_load_dir(v, dir, 0);
}

/* Builds the name index without opening the PNGs. The enemy dump may have
 * thousands of variants; listing the names costs little, decoding all of them
 * on the startup screen costs gigabytes. */
static int hd_lazy_index(Vdp *v, const char *dir) {
    DIR *d;
    struct dirent *e;

    if (!v || !dir) return 0;
    if (v->hd_lazy_dir[0] && !strcmp(v->hd_lazy_dir, dir))
        return v->hd_lazy_count;
    free(v->hd_lazy);
    v->hd_lazy = NULL;
    v->hd_lazy_count = v->hd_lazy_cap = 0;
    v->hd_lazy_dir[0] = '\0';
    d = opendir(dir);
    if (!d) return 0;
    while ((e = readdir(d)) != NULL) {
        unsigned p, pa, fl, row, th, cr;
        VdpHdFile *f;
        if (e->d_name[0] == '.') continue;
        if (!hd_parse_name(e->d_name, &p, &pa, &fl, &row, &th, &cr)) continue;
        if (v->hd_lazy_count == v->hd_lazy_cap) {
            int cap = v->hd_lazy_cap ? v->hd_lazy_cap * 2 : 256;
            VdpHdFile *n = realloc(v->hd_lazy, (size_t)cap * sizeof *n);
            if (!n) break;
            v->hd_lazy = n;
            v->hd_lazy_cap = cap;
        }
        f = &v->hd_lazy[v->hd_lazy_count++];
        f->pattern = (uint16_t)p; f->pal = (uint8_t)pa;
        f->flip = (uint8_t)fl; f->row = (uint8_t)row;
        f->thash = (uint32_t)th; f->cram = (uint32_t)cr;
        snprintf(f->name, sizeof f->name, "%s", e->d_name);
    }
    closedir(d);
    snprintf(v->hd_lazy_dir, sizeof v->hd_lazy_dir, "%s", dir);
    return v->hd_lazy_count;
}

int vdp_hd_tex_load_sprites_used(Vdp *v, const char *dir) {
    VdpSprite spr[VDP_MAX_SPRITES];
    uint8_t want[2048][4][4] = {{{0}}};
    uint32_t phash[2048] = {0}, chash[4] = {0};
    int ns, i, tx, ty, n = 0;

    if (!v || !dir || hd_lazy_index(v, dir) <= 0) return 0;
    ns = vdp_sprite_scan(v, spr, VDP_MAX_SPRITES);
    for (i = 0; i < ns; i++) {
        const VdpSprite *s = &spr[i];
        for (ty = 0; ty < s->vsz; ty++) for (tx = 0; tx < s->hsz; tx++) {
            uint16_t p = (uint16_t)((s->pattern + tx * s->vsz + ty) & 0x7FF);
            want[p][s->pal & 3][s->flip & 3] = 1;
            if (!phash[p]) phash[p] = hd_pattern_hash(v, p);
            if (!chash[s->pal & 3]) chash[s->pal & 3] = hd_cram_hash_calc(v, s->pal);
        }
    }
    for (i = 0; i < v->hd_lazy_count; i++) {
        const VdpHdFile *f = &v->hd_lazy[i];
        if (want[f->pattern][f->pal][f->flip] &&
            f->thash == phash[f->pattern] && f->cram == chash[f->pal])
            n += hd_load_file(v, dir, f->name);
    }
    return n;
}

/* ---- pacote-atlas (a PNG + keys.txt per scene) ---------------------------- */

/* Registers the cells of an already loaded atlas. Iterates the lines
 * `celula=... x= y= w= h= chave=p...png pasta=...` of keys.txt; x/y/w/h are
 * in the BASE geometry (1x) and are multiplied by the factor k derived from the PNG
 * (atlas_editado / base). Keys already covered by the package per tile are skipped
 * (the per-tile, loaded before, wins); variants of the same key within the
 * atlas all enter. Returns the number of registered cells. */
static int hd_atlas_cells(Vdp *v, const char *keys_path, int base_w, int base_h,
                          int k) {
    char line[2048];
    FILE *f = fopen(keys_path, "rb");
    int n = 0;

    if (!f)
        return 0;
    while (fgets(line, sizeof line, f)) {
        int x, y, w, h;
        char chave[512], pasta[512];
        unsigned pattern, pal, flip, row, thash, cram;
        uint32_t key;
        VdpHdTex *t;

        if (strncmp(line, "celula=", 7) != 0)
            continue;
        if (sscanf(line, "celula=%*d x=%d y=%d w=%d h=%d chave=%511s pasta=%511s",
                   &x, &y, &w, &h, chave, pasta) != 6)
            continue;
        if (!hd_parse_name(chave, &pattern, &pal, &flip, &row, &thash, &cram))
            continue;
        if (x < 0 || y < 0 || w <= 0 || h <= 0 ||
            x + w > base_w || y + h > base_h)
            continue;
        key = hd_key((uint16_t)pattern, (uint8_t)pal, (uint8_t)flip,
                     (uint8_t)row);
        /* Key already covered by the package per tile: it wins. Duplicates of the
         * same atlas (same key, different frame hashes) all enter
         * — the search chooses the one that fits VRAM. */
        {
            int ex = hd_find(v, key, 0, (uint32_t)cram);
            if (ex < 0)
                ex = hd_find(v, key, 0, 0);
            if (ex >= 0 && v->hd[ex].owned)
                continue;
        }
        if (!hd_reserve(v))
            break;
        t = &v->hd[v->hd_count];
        memset(t, 0, sizeof *t);
        t->key = key;
        t->pattern = (uint16_t)pattern;
        t->pal = (uint8_t)pal;
        t->flip = (uint8_t)flip;
        t->row = (uint8_t)row;
        t->w = w * k;                     /* cell size in the atlas     */
        t->h = h * k;
        t->stride = v->atlas_w;           /* pixels por linha do atlas      */
        t->owned = 0;                     /* pixels are from v->atlas_rgba    */
        t->rgba = v->atlas_rgba + (size_t)(y * k) * (size_t)v->atlas_w +
                  (size_t)(x * k);
        t->thash = (uint32_t)thash;
        t->cram = (uint32_t)cram;
        if (!t->thash)
            v->hd_sem_hash = 1;
        hd_insert(v, v->hd_count);
        v->hd_count++;
        n++;
    }
    fclose(f);
    return n;
}

static int hd_atlas_load_ex(Vdp *v, const char *png_path, const char *keys_path,
                            int clear) {
    uint32_t *rgba = NULL;
    int aw = 0, ah = 0, base_w = 0, base_h = 0, k, n;
    char line[2048];
    FILE *f;

    if (!v || !png_path || !keys_path)
        return 0;
    if (!ga_png_read_rgba(png_path, &rgba, &aw, &ah) || aw <= 0 || ah <= 0)
        return 0;
    f = fopen(keys_path, "rb");
    if (!f) {
        free(rgba);
        return 0;
    }
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "# atlas=", 8) == 0) {
            if (sscanf(line, "# atlas=%*dx%*d base=%dx%d", &base_w, &base_h) != 2)
                base_w = base_h = 0;
            break;
        }
    }
    if (base_w <= 0 || base_h <= 0 || (aw % base_w) || (ah % base_h)) {
        fprintf(stderr, "[atlas] %s: cabecalho `# atlas=... base=...` ausente "
                        "ou PNG %dx%d nao e multiplo inteiro da base\n",
                keys_path, aw, ah);
        fclose(f);
        free(rgba);
        return 0;
    }
    k = aw / base_w;
    if (k != ah / base_h || k < 1) {
        fprintf(stderr, "[atlas] %s: fator inconsistente (W %d, H %d)\n",
                keys_path, aw / base_w, ah / base_h);
        fclose(f);
        free(rgba);
        return 0;
    }
    if (clear)
        vdp_hd_tex_clear(v);
    else if (v->atlas_rgba)
        vdp_hd_tex_clear(v);              /* troca de atlas: substitui tudo */
    v->atlas_rgba = rgba;
    v->atlas_w = aw;
    v->atlas_h = ah;
    v->atlas_scale = k;
    n = hd_atlas_cells(v, keys_path, base_w, base_h, k);
    fclose(f);
    return n;
}

int vdp_hd_atlas_load(Vdp *v, const char *png_path, const char *keys_path) {
    return hd_atlas_load_ex(v, png_path, keys_path, 1);
}

int vdp_hd_atlas_load_add(Vdp *v, const char *png_path, const char *keys_path) {
    return hd_atlas_load_ex(v, png_path, keys_path, 0);
}

int vdp_hd_atlas_scale(const Vdp *v) { return v ? v->atlas_scale : 1; }

/* ---- builds an atlas from PNGs of key (--dump-atlas) -------------- */

#define ATLAS_MAX_TILES 8192
#define ATLAS_MAX_RECS  (ATLAS_MAX_TILES * 4)
#define ATLAS_PAD 4

typedef struct {
    uint32_t *rgba;
    int w, h;
    uint64_t hash;
    int cx, cy;
} AtlasTile;

typedef struct {
    char file[512];
    char dir[512];
    int cell;
} AtlasKeyRec;

static uint64_t atlas_fnv1a(const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    size_t i;
    for (i = 0; i < n; i++) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

/* Adds a file to the atlas (dedup by content) and writes the keys.txt record.
 * Returns 1 if the file entered (new or duplicate). */
static int atlas_add_file(AtlasTile *tiles, int *n_tiles, AtlasKeyRec *recs,
                          int *n_recs, const char *dir, const char *name) {
    char path[1024];
    unsigned pattern, pal, flip, row, thash, cram;
    uint32_t *rgba = NULL;
    int w = 0, h = 0, i;
    uint64_t hash;
    size_t bytes;

    if (!hd_parse_name(name, &pattern, &pal, &flip, &row, &thash, &cram))
        return 0;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (!ga_png_read_rgba(path, &rgba, &w, &h) || w <= 0 || h <= 0)
        return 0;
    bytes = (size_t)w * (size_t)h * 4u;
    hash = atlas_fnv1a((const uint8_t *)rgba, bytes);
    for (i = 0; i < *n_tiles; i++) {
        if (tiles[i].hash == hash && tiles[i].w == w && tiles[i].h == h &&
            memcmp(tiles[i].rgba, rgba, bytes) == 0) {
            free(rgba);
            goto record;
        }
    }
    if (*n_tiles >= ATLAS_MAX_TILES) {
        free(rgba);
        return 0;
    }
    tiles[*n_tiles].rgba = rgba;
    tiles[*n_tiles].w = w;
    tiles[*n_tiles].h = h;
    tiles[*n_tiles].hash = hash;
    i = (*n_tiles)++;
record:
    if (*n_recs < ATLAS_MAX_RECS) {
        snprintf(recs[*n_recs].file, sizeof recs[*n_recs].file, "%s", name);
        snprintf(recs[*n_recs].dir, sizeof recs[*n_recs].dir, "%s", dir);
        recs[*n_recs].cell = i;
        (*n_recs)++;
    }
    return 1;
}

/* Layout + writing (PNG at the requested `scale` + keys.txt) from the tiles already in
 * memory. It is the common body of `vdp_hd_atlas_build` (directories) and of
 * `vdp_hd_atlas_build_seen` (VRAM); it does not release the tiles. */
static int atlas_layout_write(const char *out_png, const char *out_keys,
                              int scale, int cols, AtlasTile *tiles,
                              int n_tiles, AtlasKeyRec *recs, int n_recs) {
    int i, j, x, y, cell = 8, rows;
    int base_w, base_h, atlas_w, atlas_h;
    uint32_t *base = NULL, *atlas = NULL;
    FILE *f;

    if (!out_png || !out_keys || n_tiles <= 0)
        return 0;
    if (scale < 1 || scale > 16)
        scale = 1;
    for (i = 0; i < n_tiles; i++) {
        if (tiles[i].w > cell) cell = tiles[i].w;
        if (tiles[i].h > cell) cell = tiles[i].h;
    }
    if (cols <= 0) {
        cols = 1;
        while (cols * cols < n_tiles)
            cols++;
    }
    rows = (n_tiles + cols - 1) / cols;
    base_w = cols * (cell + 2 * ATLAS_PAD);
    base_h = rows * (cell + 2 * ATLAS_PAD);
    base = calloc((size_t)base_w * (size_t)base_h, 4);
    if (!base)
        return 0;
    for (i = 0; i < n_tiles; i++) {
        int ox = (cell - tiles[i].w) / 2;
        int oy = (cell - tiles[i].h) / 2;
        int cx = (i % cols) * (cell + 2 * ATLAS_PAD) + ATLAS_PAD;
        int cy = (i / cols) * (cell + 2 * ATLAS_PAD) + ATLAS_PAD;
        tiles[i].cx = cx;
        tiles[i].cy = cy;
        /* padding = stretched border (clamp) for the upscaler not to bleed */
        for (y = -ATLAS_PAD; y < cell + ATLAS_PAD; y++) {
            for (x = -ATLAS_PAD; x < cell + ATLAS_PAD; x++) {
                int tx = x - ox, ty = y - oy;
                if (tx < 0) tx = 0;
                if (tx >= tiles[i].w) tx = tiles[i].w - 1;
                if (ty < 0) ty = 0;
                if (ty >= tiles[i].h) ty = tiles[i].h - 1;
                base[(size_t)(cy + y) * (size_t)base_w + (size_t)(cx + x)] =
                    tiles[i].rgba[(size_t)ty * (size_t)tiles[i].w + (size_t)tx];
            }
        }
    }
    atlas_w = base_w * scale;
    atlas_h = base_h * scale;
    if (scale == 1) {
        atlas = base;
    } else {
        atlas = malloc((size_t)atlas_w * (size_t)atlas_h * 4u);
        if (!atlas) {
            free(base);
            return 0;
        }
        for (y = 0; y < atlas_h; y++)
            for (x = 0; x < atlas_w; x++)
                atlas[(size_t)y * (size_t)atlas_w + (size_t)x] =
                    base[(size_t)(y / scale) * (size_t)base_w + (size_t)(x / scale)];
    }
    if (!ga_png_write_rgba(out_png, atlas, atlas_w, atlas_h)) {
        if (atlas != base) free(atlas);
        free(base);
        return 0;
    }
    if (atlas != base)
        free(atlas);
    free(base);
    f = fopen(out_keys, "wb");
    if (f) {
        fprintf(f, "# atlas de tiles do Golden Axe (port descompilado)\n");
        fprintf(f, "# gerado por vdp_hd_atlas_build (--dump-atlas)\n");
        fprintf(f, "# tiles unicos=%d arquivos=%d\n", n_tiles, n_recs);
        fprintf(f, "# atlas=%dx%d base=%dx%d escala=%d celula=%d pad=%d cols=%d "
                   "linhas=%d\n", atlas_w, atlas_h, base_w, base_h, scale, cell,
                ATLAS_PAD, cols, rows);
        fprintf(f, "# x/y = canto do tile no atlas BASE (1x); o loader deriva o "
                   "fator do PNG\n");
        fprintf(f, "# formato: celula=<i> x=<X> y=<Y> w=<W> h=<H> chave=<arquivo.png> "
                   "pasta=<pasta>\n");
        for (j = 0; j < n_recs; j++) {
            AtlasTile *t = &tiles[recs[j].cell];
            fprintf(f, "celula=%d x=%d y=%d w=%d h=%d chave=%s pasta=%s\n",
                    recs[j].cell, t->cx, t->cy, t->w, t->h, recs[j].file,
                    recs[j].dir);
        }
        fclose(f);
    }
    return n_tiles;
}

int vdp_hd_atlas_build(const char *out_png, const char *out_keys, int scale,
                       int cols, int ndirs, const char *const *dirs) {
    AtlasTile *tiles;
    AtlasKeyRec *recs;
    int n_tiles = 0, n_recs = 0, d, i, n;

    if (!out_png || !out_keys || !dirs || ndirs <= 0)
        return 0;
    tiles = calloc(ATLAS_MAX_TILES, sizeof *tiles);
    recs = calloc(ATLAS_MAX_RECS, sizeof *recs);
    if (!tiles || !recs) {
        free(tiles);
        free(recs);
        return 0;
    }
    for (d = 0; d < ndirs; d++) {
        DIR *dp = opendir(dirs[d]);
        struct dirent *e;
        if (!dp)
            continue;
        while ((e = readdir(dp)) != NULL) {
            if (e->d_name[0] != 'p' || !strstr(e->d_name, ".png"))
                continue;
            atlas_add_file(tiles, &n_tiles, recs, &n_recs, dirs[d], e->d_name);
        }
        closedir(dp);
    }
    n = atlas_layout_write(out_png, out_keys, scale, cols, tiles, n_tiles,
                           recs, n_recs);
    for (i = 0; i < n_tiles; i++)
        free(tiles[i].rgba);
    free(tiles);
    free(recs);
    return n;
}

/* ---- --dump-atlas without saving the 8x8 PNGs ---------------------------
 * The new mode builds the atlas directly from keys collected in `v->hd_seen`
 * (VRAM/CRAM) and, to accumulate across sessions, merges the already saved atlas
 * in the folder (PNG + keys.txt): the directory ends up with only <scene>_atlas.png,
 * <scene>_atlas_4x.png and <scene>_atlas_keys.txt. The old mode (PNGs per tile +
 * atlas built from disk) remains in --dump-tiles. */

typedef struct {
    char file[512];                  /* nome de chave p%03X_pal%u_f%u_%08X.png */
    char dir[512];                   /* pasta informativa do keys.txt          */
    uint32_t *rgba;
    int w, h;
} AtlasSrc;

/* Sorts by filename: this is the order `readdir` returned in the old mode
 * (NTFS lists in alphabetical order), so the atlas comes out identical. */
static int atlas_src_cmp(const void *a, const void *b) {
    return strcmp(((const AtlasSrc *)a)->file, ((const AtlasSrc *)b)->file);
}

/* Adds a font to the atlas (dedup by content, like `atlas_add_file`).
 * Consumes `s->rgba` (releases if repeated); returns 1 if added. */
static int atlas_add_src(AtlasTile *tiles, int *n_tiles, AtlasKeyRec *recs,
                         int *n_recs, AtlasSrc *s) {
    uint64_t hash;
    size_t bytes;
    int i;

    if (!s->rgba || s->w <= 0 || s->h <= 0)
        return 0;
    bytes = (size_t)s->w * (size_t)s->h * 4u;
    hash = atlas_fnv1a((const uint8_t *)s->rgba, bytes);
    for (i = 0; i < *n_tiles; i++) {
        if (tiles[i].hash == hash && tiles[i].w == s->w &&
            tiles[i].h == s->h &&
            memcmp(tiles[i].rgba, s->rgba, bytes) == 0) {
            free(s->rgba);
            s->rgba = NULL;
            goto record;
        }
    }
    if (*n_tiles >= ATLAS_MAX_TILES)
        return 0;                    /* no space: the caller frees */
    tiles[*n_tiles].rgba = s->rgba;
    tiles[*n_tiles].w = s->w;
    tiles[*n_tiles].h = s->h;
    tiles[*n_tiles].hash = hash;
    s->rgba = NULL;
    i = (*n_tiles)++;
record:
    if (*n_recs < ATLAS_MAX_RECS) {
        snprintf(recs[*n_recs].file, sizeof recs[*n_recs].file, "%s", s->file);
        snprintf(recs[*n_recs].dir, sizeof recs[*n_recs].dir, "%s", s->dir);
        recs[*n_recs].cell = i;
        (*n_recs)++;
    }
    return 1;
}

/* Reads an already saved atlas (PNG + keys.txt) and returns the tiles as fonts in
 * memory, for the next round to accumulate. `skip` are the names of the current
 * round (expire — equivalent to the last save of the old mode). Returns the number of
 * fonts read. */
static int atlas_merge_existing(const char *png_path, const char *keys_path,
                                AtlasSrc *src, int max, const AtlasSrc *skip,
                                int n_skip) {
    uint32_t *rgba = NULL;
    int aw = 0, ah = 0, base_w = 0, base_h = 0, k, n = 0;
    char line[2048];
    FILE *f;

    if (!png_path || !keys_path || !src || max <= 0)
        return 0;
    f = fopen(keys_path, "rb");
    if (!f)
        return 0;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "# atlas=", 8) == 0) {
            if (sscanf(line, "# atlas=%*dx%*d base=%dx%d", &base_w, &base_h) != 2)
                base_w = base_h = 0;
            break;
        }
    }
    fclose(f);
    if (base_w <= 0 || base_h <= 0)
        return 0;
    if (!ga_png_read_rgba(png_path, &rgba, &aw, &ah) || aw <= 0 || ah <= 0)
        return 0;
    if ((aw % base_w) || (ah % base_h)) {
        free(rgba);
        return 0;
    }
    k = aw / base_w;
    if (k < 1 || k != ah / base_h) {
        free(rgba);
        return 0;
    }
    f = fopen(keys_path, "rb");
    if (!f) {
        free(rgba);
        return 0;
    }
    while (n < max && fgets(line, sizeof line, f)) {
        int x, y, w, h, i, dup = 0, xx, yy;
        char chave[512], pasta[512];
        uint32_t *tile;

        if (strncmp(line, "celula=", 7) != 0)
            continue;
        if (sscanf(line, "celula=%*d x=%d y=%d w=%d h=%d chave=%511s pasta=%511s",
                   &x, &y, &w, &h, chave, pasta) != 6)
            continue;
        if (x < 0 || y < 0 || w <= 0 || h <= 0 ||
            (x + w) * k > aw || (y + h) * k > ah)
            continue;
        for (i = 0; i < n_skip; i++)
            if (!strcmp(skip[i].file, chave)) {
                dup = 1;
                break;
            }
        if (dup)
            continue;                /* a rodada atual vence */
        tile = malloc((size_t)w * (size_t)h * 4u);
        if (!tile)
            continue;
        for (yy = 0; yy < h; yy++)
            for (xx = 0; xx < w; xx++)
                tile[(size_t)yy * (size_t)w + (size_t)xx] =
                    rgba[(size_t)(y * k + yy * k) * (size_t)aw +
                         (size_t)(x * k + xx * k)];
        snprintf(src[n].file, sizeof src[n].file, "%s", chave);
        snprintf(src[n].dir, sizeof src[n].dir, "%s", pasta);
        src[n].rgba = tile;
        src[n].w = w;
        src[n].h = h;
        n++;
    }
    fclose(f);
    free(rgba);
    return n;
}

static int tile_index(const Vdp *v, uint16_t pattern, int x, int y);

/* Extracts the 8x8 tile from the key (VRAM/CRAM), same as `vdp_hd_tex_dump_flush`. */
static uint32_t *atlas_tile_from_vdp(const Vdp *v, uint32_t key, int *w, int *h) {
    uint16_t pattern = (uint16_t)(key & 0x7FF);
    uint8_t pal = (uint8_t)((key >> 11) & 3);
    uint8_t flip = (uint8_t)((key >> 13) & 3);
    uint32_t *rgba = malloc(64u * 4u);
    int x, y;

    if (!rgba)
        return NULL;
    for (y = 0; y < 8; y++) {
        for (x = 0; x < 8; x++) {
            int sx = (flip & 1) ? 7 - x : x;
            int sy = (flip & 2) ? 7 - y : y;
            int idx = tile_index(v, pattern, sx, sy);
            rgba[y * 8 + x] = idx
                ? vdp_cram_rgb(v, (uint16_t)(pal * 16 + idx)) : 0u;
        }
    }
    *w = *h = 8;
    return rgba;
}

int vdp_hd_atlas_build_seen(const Vdp *v, const char *out_png,
                            const char *out_png4x, const char *out_keys,
                            const char *merge_png, const char *merge_keys,
                            const char *pasta) {
    AtlasSrc *src;
    AtlasTile *tiles;
    AtlasKeyRec *recs;
    int cap, n_src = 0, n_seen, n_tiles = 0, n_recs = 0, i, n;

    if (!v || !out_png || !out_keys)
        return 0;
    cap = ATLAS_MAX_RECS + 2048;
    src = calloc((size_t)cap, sizeof *src);
    tiles = calloc(ATLAS_MAX_TILES, sizeof *tiles);
    recs = calloc(ATLAS_MAX_RECS, sizeof *recs);
    if (!src || !tiles || !recs) {
        free(src);
        free(tiles);
        free(recs);
        return 0;
    }
    for (i = 0; i < v->hd_seen_n && n_src < cap; i++) {
        uint32_t key = v->hd_seen[i];
        int w = 0, h = 0;
        uint32_t *tile = atlas_tile_from_vdp(v, key, &w, &h);
        if (!tile)
            break;
        hd_name(src[n_src].file, sizeof src[n_src].file,
                (uint16_t)(key & 0x7FF), (uint8_t)((key >> 11) & 3),
                (uint8_t)((key >> 13) & 3),
                hd_pattern_hash(v, (uint16_t)(key & 0x7FF)),
                hd_cram_hash_calc(v, (uint8_t)((key >> 11) & 3)));
        snprintf(src[n_src].dir, sizeof src[n_src].dir, "%s",
                 pasta ? pasta : "");
        src[n_src].rgba = tile;
        src[n_src].w = w;
        src[n_src].h = h;
        n_src++;
    }
    n_seen = n_src;
    if (merge_png && merge_keys)
        n_src += atlas_merge_existing(merge_png, merge_keys, src + n_src,
                                      cap - n_src, src, n_seen);
    if (!n_src) {
        free(src);
        free(tiles);
        free(recs);
        return 0;
    }
    qsort(src, (size_t)n_src, sizeof *src, atlas_src_cmp);
    for (i = 0; i < n_src; i++)
        atlas_add_src(tiles, &n_tiles, recs, &n_recs, &src[i]);
    for (i = 0; i < n_src; i++)
        free(src[i].rgba);
    free(src);
    if (!n_tiles) {
        free(tiles);
        free(recs);
        return 0;
    }
    n = atlas_layout_write(out_png, out_keys, 1, 0, tiles, n_tiles, recs,
                           n_recs);
    if (n > 0 && out_png4x)
        atlas_layout_write(out_png4x, out_keys, 4, 0, tiles, n_tiles, recs,
                           n_recs);
    for (i = 0; i < n_tiles; i++)
        free(tiles[i].rgba);
    free(tiles);
    free(recs);
    return n;
}

/* ---- dump of seen keys -------------------------------------------------------- */

void vdp_hd_tex_dump_begin(Vdp *v) {
    if (!v) return;
    v->hd_dump_on = 1;
    v->hd_dump_spr = 0;
    v->hd_seen_n = 0;
}

/* --dump-chars: collects ONLY sprite keys and accumulates across frames. */
void vdp_hd_chars_dump_begin(Vdp *v) {
    if (!v) return;
    v->hd_dump_on = 1;
    v->hd_dump_spr = 1;
    v->hd_seen_spr_n = 0;
}

int vdp_hd_chars_dump_count(const Vdp *v) {
    return v ? v->hd_seen_spr_n : 0;
}

/* Palette index of the pixel (x,y) of block `pattern` (no flip). */
static int tile_index(const Vdp *v, uint16_t pattern, int x, int y) {
    uint32_t pa = ((uint32_t)(pattern & 0x7FF) << 5) + (uint32_t)y * 4u;
    uint8_t b = v->vram[(pa + (uint32_t)(x >> 1)) & 0xFFFF];
    return (x & 1) ? (b & 0x0F) : (b >> 4);
}

int vdp_hd_tex_dump_flush(Vdp *v, const char *dir, const char *rom_path) {
    FILE *keys;
    char path[1024], name[64];
    int i, n = 0;
    int spr = v ? v->hd_dump_spr : 0;
    uint32_t *seen = v ? (spr ? v->hd_seen_spr : v->hd_seen) : NULL;
    int seen_n = v ? (spr ? v->hd_seen_spr_n : v->hd_seen_n) : 0;

    if (!v || !dir)
        return 0;
    v->hd_dump_on = 0;
    v->hd_dump_spr = 0;
#ifdef _WIN32
    {
        char cmd[1200];
        snprintf(cmd, sizeof cmd, "if not exist \"%s\" mkdir \"%s\"", dir, dir);
        if (system(cmd) != 0) { /* the fopen below fails if it does not succeed */ }
    }
#endif
    snprintf(path, sizeof path, "%s/keys.txt", dir);
    keys = fopen(path, "wb");
    if (keys) {
        if (spr)
            fprintf(keys, "# SPRITES dos personagens do Golden Axe (--dump-chars)\n");
        else
            fprintf(keys, "# pacote de texturas HD do Golden Axe (port descompilado)\n");
        fprintf(keys, "# formato: p<hex do padrao>_pal<linha 0-3>_f<flip>[_y<linha 0-7>].png\n");
        fprintf(keys, "# flip: bit0 = horizontal, bit1 = vertical (o PNG ja sai como aparece)\n");
        fprintf(keys, "# o PNG pode ser 8x8 (nativo) ou maior (ex.: 32x32); alfa 0 deixa o pixel do VDP\n");
        if (spr)
            fprintf(keys, "# edite o PNG e rode com --hd-tex <esta pasta> para o override\n");
        if (rom_path)
            fprintf(keys, "# origem: %s\n", rom_path);
        fprintf(keys, "#\n");
    }
    for (i = 0; i < seen_n; i++) {
        uint32_t key = seen[i];
        uint16_t pattern = (uint16_t)(key & 0x7FF);
        uint8_t pal = (uint8_t)((key >> 11) & 3);
        uint8_t flip = (uint8_t)((key >> 13) & 3);
        uint32_t rgba[64];
        int x, y;
        for (y = 0; y < 8; y++) {
            for (x = 0; x < 8; x++) {
                int sx = (flip & 1) ? 7 - x : x;
                int sy = (flip & 2) ? 7 - y : y;
                int idx = tile_index(v, pattern, sx, sy);
                rgba[y * 8 + x] =
                    idx ? vdp_cram_rgb(v, (uint16_t)(pal * 16 + idx)) : 0u;
            }
        }
        /* The content hash and the CRAM hash go into the name: the loader only applies the
         * override when the VRAM still has that content and the palette line
         * is still that one (default animated/recolored = correct frame). */
        hd_name(name, sizeof name, pattern, pal, flip,
                hd_pattern_hash(v, pattern), hd_cram_hash_calc(v, pal));
        snprintf(path, sizeof path, "%s/%s", dir, name);
        if (ga_png_write_rgba(path, rgba, 8, 8))
            n++;
    }
    /* keys.txt lists the entire directory (all scenes already dumped) */
    if (keys) {
        DIR *d = opendir(dir);
        struct dirent *e;
        if (d) {
            while ((e = readdir(d)) != NULL) {
                unsigned pattern, pal, flip, row = 0xFF;
                int got;
                if (e->d_name[0] != 'p')
                    continue;
                got = sscanf(e->d_name, "p%x_pal%u_f%u_y%u.png", &pattern, &pal,
                             &flip, &row);
                if (got < 3)
                    continue;
                fprintf(keys, "%s\tpadrao=$%03X paleta=%u flip=%u%s\n",
                        e->d_name, pattern, pal, flip,
                        got == 4 ? " (linha)" : "");
            }
            closedir(d);
        }
        fclose(keys);
    }
    if (spr)
        v->hd_seen_spr_n = 0;
    return n;
}

/* --dump-magic: besides sprites, dumps the accumulated PATTERN patterns in the
 * window (the Golden Axe full-screen magic is drawn on plane A as a
 * VRAM block, not as a sprite). Same path as normal flush, just forces the
 * list of planes (`hd_seen`), which --dump-chars was already filling. */
int vdp_hd_tex_dump_flush_planes(Vdp *v, const char *dir)
{
    if (!v)
        return 0;
    v->hd_dump_spr = 0;
    return vdp_hd_tex_dump_flush(v, dir, NULL);
}

/* ---- sprite composto: varredura, montagem e recorte ----------------------- */

int vdp_sprite_scan(const Vdp *v, VdpSprite *out, int max)
{
    const uint32_t st = sprite_base(v);
    int sidx = 0, guard = 0, n = 0;

    if (!v || !out || max <= 0)
        return 0;
    /* Same link chain as render; here the list is for the WHOLE FRAME
     * (not just a line). Only sprites touching the 320x224 screen enter,
     * with a 32 px margin for those entering/exiting. */
    while (sidx < (int)VDP_MAX_SPRITES && guard++ < (int)VDP_MAX_SPRITES) {
        const uint32_t e = st + (uint32_t)sidx * 8u;
        const int sy = (rd_word_le(v, e) & 0x1FF) - 128;
        const uint16_t w1 = rd_word_le(v, e + 2);
        const uint16_t attr = rd_word_le(v, e + 4);
        const int sx = (rd_word_le(v, e + 6) & 0x1FF) - 128;
        const int vsz = ((w1 >> 8) & 3) + 1;
        const int hsz = ((w1 >> 10) & 3) + 1;
        const int W = hsz * 8, H = vsz * 8;

        if (n < max && sx + W > -32 && sx < 352 && sy + H > -32 && sy < 256) {
            VdpSprite *s = &out[n++];
            s->x = sx;
            s->y = sy;
            s->w = W;
            s->h = H;
            s->index = (uint8_t)sidx;
            s->hsz = (uint8_t)hsz;
            s->vsz = (uint8_t)vsz;
            s->pattern = (uint16_t)(attr & 0x7FF);
            s->pal = (uint8_t)((attr >> 13) & 3);
            s->flip = (uint8_t)((attr >> 11) & 3);
            s->prio = (uint8_t)((attr >> 15) & 1);
        }
        {
            const uint32_t link = (uint32_t)v->vram[(e + 3u) & 0xFFFFu] & 0x7Fu;
            if (link == 0 || link == (uint32_t)sidx)
                break;
            sidx = (int)link;
        }
    }
    return n;
}

int vdp_sprite_compose(const Vdp *v, const VdpSprite *s, uint32_t **out,
                       int *w, int *h)
{
    int dx, dy;

    if (!v || !s || !out || s->w <= 0 || s->h <= 0)
        return 0;
    *out = calloc((size_t)s->w * (size_t)s->h, 4u);
    if (!*out)
        return 0;
    for (dy = 0; dy < s->h; dy++) {
        for (dx = 0; dx < s->w; dx++) {
            /* SCREEN position -> pattern pixel (the flip is for the whole sprite,
             * like in render; the cell comes out from the already mirrored position) */
            int px = (s->flip & 1) ? s->w - 1 - dx : dx;
            int py = (s->flip & 2) ? s->h - 1 - dy : dy;
            uint16_t pat = (uint16_t)((s->pattern +
                                       (uint16_t)((px >> 3) * s->vsz) +
                                       (uint16_t)(py >> 3)) & 0x7FF);
            (*out)[(size_t)dy * (size_t)s->w + (size_t)dx] =
                vdp_tile_pixel_rgba(v, pat, s->pal, 0, px & 7, py & 7);
        }
    }
    if (w) *w = s->w;
    if (h) *h = s->h;
    return 1;
}

int vdp_sprite_tiles(const Vdp *v, const VdpSprite *s, VdpSpriteTile *out,
                     int max)
{
    int tx, ty, n = 0;

    if (!v || !s || !out)
        return 0;
    for (ty = 0; ty < s->vsz; ty++) {
        for (tx = 0; tx < s->hsz; tx++) {
            int px = tx * 8, py = ty * 8;
            uint16_t pat;
            int bx, by;
            if (n >= max)
                return n;
            if (s->flip & 1) px = s->w - 8 - px;
            if (s->flip & 2) py = s->h - 8 - py;
            pat = (uint16_t)((s->pattern + (uint16_t)((px >> 3) * s->vsz) +
                              (uint16_t)(py >> 3)) & 0x7FF);
            out[n].x = tx * 8;
            out[n].y = ty * 8;
            out[n].pattern = pat;
            out[n].pal = s->pal;
            out[n].flip = s->flip;
            out[n].hash = hd_pattern_hash(v, pat);
            out[n].cram = hd_cram_hash_calc(v, s->pal);
            /* mask of the OWN pattern, in the SCREEN orientation of the cell (it's the
             * same that sprite_split cuts out): the pixel of the block (bx,by) comes
             * from the pattern at position (px&7,py&7) already resolved by the flip. */
            out[n].mask = 0;
            for (by = 0; by < 8; by++)
                for (bx = 0; bx < 8; bx++) {
                    int sx = tx * 8 + bx, sy = ty * 8 + by, sp2;
                    if (s->flip & 1) sx = s->w - 1 - sx;
                    if (s->flip & 2) sy = s->h - 1 - sy;
                    sp2 = (s->pattern + (sx >> 3) * s->vsz + (sy >> 3)) & 0x7FF;
                    if (tile_index(v, (uint16_t)sp2, sx & 7, sy & 7))
                        out[n].mask |= 1ull << (by * 8 + bx);
                }
            n++;
        }
    }
    return n;
}

/* ---- connected components of sprites (safety net for dump) ----------
 * Clustering by proximity can glue sprites of ANOTHER actor into the figure
 * (e.g.: the sprite's foot in the air gets close to an enemy's head). These
 * functions give the fine cut: separate sprites into connected components (boxes
 * touching with a loose `gap` px) and point to the main component — the one
 * containing the anchor (actor's foot) or, without anchor, the largest area (the
 * dominant palette of the group is the tie-breaker). The dump uses this to discard
 * disconnected islands; see sprite_group_prune in src/host/main_intro.c. */

static int spr_touch(const VdpSprite *a, const VdpSprite *b, int gap)
{
    return a->x - gap <= b->x + b->w - 1 &&
           b->x - gap <= a->x + a->w - 1 &&
           a->y - gap <= b->y + b->h - 1 &&
           b->y - gap <= a->y + a->h - 1;
}

static int spr_has_point(const VdpSprite *s, int x, int y, int gap)
{
    return x >= s->x - gap && x <= s->x + s->w - 1 + gap &&
           y >= s->y - gap && y <= s->y + s->h - 1 + gap;
}

int vdp_sprite_components(const VdpSprite *sp, int n, int gap, int *comp)
{
    int i, j, k, next = 0;

    if (!sp || !comp || n <= 0)
        return 0;
    for (i = 0; i < n; i++)
        comp[i] = -1;
    for (i = 0; i < n; i++) {
        int changed = 1;
        if (comp[i] >= 0)
            continue;
        comp[i] = next;
        while (changed) {               /* fecha o componente em cadeia */
            changed = 0;
            for (j = 0; j < n; j++) {
                if (comp[j] >= 0)
                    continue;
                for (k = 0; k < n; k++)
                    if (comp[k] == next && spr_touch(&sp[j], &sp[k], gap)) {
                        comp[j] = next;
                        changed = 1;
                        break;
                    }
            }
        }
        next++;
    }
    return next;
}

int vdp_sprite_main_component(const VdpSprite *sp, int n, int gap, int anc_x,
                              int anc_y, uint8_t *keep)
{
    int comp[VDP_MAX_SPRITES];
    int pal_count[4] = { 0, 0, 0, 0 };
    int pal_dom = 0, nc, i, j, best = -1, best_score = -1, nk = 0;
    const int has_anchor = (anc_x > -16384 && anc_y > -16384);

    if (!sp || !keep || n <= 0 || n > (int)VDP_MAX_SPRITES)
        return 0;
    memset(keep, 0, (size_t)n);
    nc = vdp_sprite_components(sp, n, gap, comp);
    if (nc <= 0)
        return 0;
    for (i = 0; i < n; i++)
        if (sp[i].pal < 4)
            pal_count[sp[i].pal]++;
    for (i = 1; i < 4; i++)
        if (pal_count[i] > pal_count[pal_dom])
            pal_dom = i;
    for (i = 0; i < nc; i++) {
        int area = 0, npal = 0, anc = 0, score;
        for (j = 0; j < n; j++) {
            if (comp[j] != i)
                continue;
            area += sp[j].w * sp[j].h;
            if (sp[j].pal == pal_dom)
                npal++;
            if (has_anchor && spr_has_point(&sp[j], anc_x, anc_y, gap))
                anc = 1;
        }
        /* the anchor dominates; the area decides; the dominant palette breaks ties */
        score = (anc ? (1 << 28) : 0) + area + npal * 256;
        if (score > best_score) {
            best_score = score;
            best = i;
        }
    }
    for (j = 0; j < n; j++)
        if (comp[j] == best) {
            keep[j] = 1;
            nk++;
        }
    return nk;
}

/* ---- connected components PIXEL by PIXEL of the composite figure -----------------
 * The cut by sprite boxes (`vdp_sprite_main_component`) does not separate what
 * the figure shows separately: two boxes can touch with a loose 3 px gap and the
 * PIXELS cannot (it was Tyris's jump, with the head and the enemy's hammer in the
 * same box as the body). Here the label is by opaque pixel, with a `gap` px loose
 * in Chebyshev (8-connected + dilation): pieces up to `gap` px become the same
 * component (the sword/trail of the effect sticks to the body), distant pieces
 * (another actor) become islands and are discarded by `vdp_sprite_mask_main`. */

int vdp_sprite_rgba_components(const uint32_t *rgba, int w, int h, int gap,
                               int *label)
{
    int *stack;
    int i, nc = 0;

    if (!rgba || !label || w <= 0 || h <= 0 || gap < 0)
        return 0;
    if (gap > 8)
        gap = 8;
    for (i = 0; i < w * h; i++)
        label[i] = -1;
    stack = malloc((size_t)w * (size_t)h * sizeof *stack);
    if (!stack)
        return 0;
    for (i = 0; i < w * h; i++) {
        int sp = 0;
        if (((rgba[i] >> 24) & 0xFF) == 0 || label[i] >= 0)
            continue;
        label[i] = nc;
        stack[sp++] = i;
        while (sp > 0) {
            int p = stack[--sp];
            int px = p % w, py = p / w, dx, dy;
            for (dy = -gap; dy <= gap; dy++)
                for (dx = -gap; dx <= gap; dx++) {
                    int qx = px + dx, qy = py + dy, q;
                    if (qx < 0 || qx >= w || qy < 0 || qy >= h)
                        continue;
                    q = qy * w + qx;
                    if (label[q] >= 0 || ((rgba[q] >> 24) & 0xFF) == 0)
                        continue;
                    label[q] = nc;
                    stack[sp++] = q;
                }
        }
        nc++;
    }
    free(stack);
    return nc;
}

int vdp_sprite_mask_main(const uint32_t *rgba, int w, int h, int gap,
                         int anc_x, int anc_y, uint8_t *mask)
{
    int *label, *count;
    int i, nc, best, kept = 0;
    const int has_anchor = (anc_x > -16384 && anc_y > -16384);

    if (!rgba || !mask || w <= 0 || h <= 0)
        return 0;
    label = malloc((size_t)w * (size_t)h * sizeof *label);
    if (!label)
        return 0;
    nc = vdp_sprite_rgba_components(rgba, w, h, gap, label);
    if (nc <= 0) {
        free(label);
        return 0;
    }
    count = calloc((size_t)nc, sizeof *count);
    if (!count) {
        free(label);
        return 0;
    }
    for (i = 0; i < w * h; i++)
        if (label[i] >= 0)
            count[label[i]]++;
    if (has_anchor && anc_x >= 0 && anc_x < w && anc_y >= 0 && anc_y < h &&
        label[anc_y * w + anc_x] >= 0) {
        best = label[anc_y * w + anc_x];
    } else {
        best = 0;
        for (i = 1; i < nc; i++)
            if (count[i] > count[best])
                best = i;
    }
    for (i = 0; i < w * h; i++) {
        int keep = (label[i] == best && ((rgba[i] >> 24) & 0xFF) != 0);
        mask[i] = (uint8_t)keep;
        kept += keep;
    }
    free(count);
    free(label);
    return kept;
}

/* ---- pacote por personagem (--hd-char) ----------------------------------- */

const char *vdp_hd_char_name(int idx)
{
    static const char *nomes[3] = { "ax", "tyris", "gilius" };
    return (idx >= 0 && idx < 3) ? nomes[idx] : NULL;
}

int vdp_hd_char_parse(const char *s)
{
    if (!s || !*s)
        return -1;
    if (!strcmp(s, "auto"))
        return 3;
    if ((s[0] >= '0' && s[0] <= '2') && !s[1])
        return s[0] - '0';
    return -1;
}

const char *vdp_sprite_actor_folder(const char *personagem)
{
    if (!personagem || !*personagem)
        return "hud";
    if (!strcmp(personagem, "ax") || !strcmp(personagem, "tyris") ||
        !strcmp(personagem, "gilius"))
        return personagem;
    if (!strncmp(personagem, "inim", 4))
        return "inimigos";
    return "hud";
}

int vdp_sprite_split_tiles(const uint32_t *edited, int w, int h, int k,
                           const VdpSpriteTile *tiles, int ntiles,
                           const char *dir)
{
    int i, n = 0;

    if (!edited || !tiles || !dir || k < 1)
        return 0;
    for (i = 0; i < ntiles; i++) {
        const VdpSpriteTile *t = &tiles[i];
        const int cw = 8 * k, ch = 8 * k;
        const int x0 = t->x * k, y0 = t->y * k;
        uint32_t *cell;
        char path[1200], name[64];
        int yy;

        if (x0 < 0 || y0 < 0 || x0 + cw > w || y0 + ch > h)
            continue;
        cell = malloc((size_t)cw * (size_t)ch * 4u);
        if (!cell)
            continue;
        for (yy = 0; yy < ch; yy++)
            memcpy(cell + (size_t)yy * (size_t)cw,
                   edited + (size_t)(y0 + yy) * (size_t)w + (size_t)x0,
                   (size_t)cw * 4u);
        hd_name(name, sizeof name, t->pattern, t->pal, t->flip, t->hash,
                t->cram);
        snprintf(path, sizeof path, "%s/%s", dir, name);
        if (ga_png_write_rgba(path, cell, cw, ch))
            n++;
        free(cell);
    }
    return n;
}

/* ---- single background PNG per scene (optional) ------------------------------ */

void vdp_hd_bg_clear(Vdp *v)
{
    if (!v) return;
    free(v->bg_rgba);
    v->bg_rgba = NULL;
    v->bg_w = v->bg_h = 0;
    v->bg_world_w = v->bg_world_h = 0;
    v->bg_scale = 1;
}

int vdp_hd_bg_load(Vdp *v, const char *path)
{
    uint32_t *rgba = NULL;
    int w = 0, h = 0;

    if (!v || !path)
        return 0;
    if (!ga_png_read_rgba(path, &rgba, &w, &h) || w <= 0 || h <= 0) {
        vdp_hd_bg_clear(v);
        return 0;
    }
    vdp_hd_bg_clear(v);
    v->bg_rgba = rgba;
    v->bg_w = w;
    v->bg_h = h;
    return 1;
}

/* Derives the integer factor of the PNG vs. the exported world (the host knows the
 * real size — see `--dump-bg`). A 4x PNG (e.g., 6144x896 for a 1536x224 world)
 * is sampled as `px * 4`, i.e., reduced to the world without stretching/zooming
 * and maintaining camera alignment. The factor is the MINIMUM between width and
 * height (aspect preserved); a PNG smaller than the world becomes 1:1. */
void vdp_hd_bg_set_world(Vdp *v, int w, int h)
{
    int fx, fy;
    if (!v) return;
    v->bg_world_w = (w > 0) ? w : 0;
    v->bg_world_h = (h > 0) ? h : 0;
    v->bg_scale = 1;
    if (!v->bg_rgba || w <= 0 || h <= 0)
        return;
    fx = v->bg_w / w;
    fy = v->bg_h / h;
    if (fx >= 1 && fy >= 1) {
        int k = (fx < fy) ? fx : fy;
        v->bg_scale = (k >= 1) ? k : 1;
    }
}

int vdp_hd_bg_scale(const Vdp *v) { return v ? v->bg_scale : 1; }

void vdp_set_bg_filter(Vdp *v, int on) { if (v) v->bg_filter = on ? 1 : 0; }
int  vdp_bg_filter(const Vdp *v) { return (v && v->bg_filter) ? 1 : 0; }

/* HD texture filter (plane tiles, atlas, and sprites): same criterion as the
 * background. Disabled forces nearest (--hd-nearest); without the HD package
 * rendering is not sampled (byte-by-byte parity with the console). */
void vdp_set_hd_filter(Vdp *v, int on) { if (v) v->hd_filter = on ? 1 : 0; }
int  vdp_hd_filter(const Vdp *v) { return (v && v->hd_filter) ? 1 : 0; }

void vdp_set_out_scale(Vdp *v, int scale)
{
    if (!v) return;
    if (scale < 1) scale = 1;
    if (scale > 16) scale = 16;
    v->out_scale = scale;
}

int vdp_out_scale(const Vdp *v)
{
    return (v && v->out_scale > 0) ? v->out_scale : 1;
}

int vdp_hd_bg_world(const Vdp *v, int *w, int *h)
{
    if (w) *w = v ? v->bg_world_w : 0;
    if (h) *h = v ? v->bg_world_h : 0;
    return (v && v->bg_world_w > 0) ? 1 : 0;
}

void vdp_set_wide(Vdp *v, int extra) { if (v) v->wide_extra = (extra > 0) ? extra : 0; }
int  vdp_wide(const Vdp *v) { return v ? v->wide_extra : 0; }

void vdp_set_world(Vdp *v, int w, int h) {
    if (!v) return;
    v->world_w = (w > 0) ? w : 0;
    v->world_h = (h > 0) ? h : 0;
}
void vdp_world(const Vdp *v, int *w, int *h) {
    if (w) *w = v ? v->world_w : 0;
    if (h) *h = v ? v->world_h : 0;
}

int vdp_hd_bg_on(const Vdp *v) { return (v && v->bg_rgba) ? 1 : 0; }

void vdp_hd_bg_set_planes(Vdp *v, int mask) { if (v) v->bg_planes = mask & 3; }

void vdp_hd_sky_stage1_set(Vdp *v, int on, uint32_t tick)
{
    if (!v) return;
    v->hd_sky_stage1 = on ? 1 : 0;
    v->hd_sky_tick = tick;
}

/* Entire smooth disk (0..255), no floating point: used for the discrete clouds
 * of the first phase. The layer is drawn BEFORE the planes, therefore
 * the HD PNG of the scene covers the clouds where there are trees, walls, or ground. */
static int hd_sky_disc(int x, int y, int cx, int cy, int rx, int ry)
{
    int dx = x - cx, dy = y - cy;
    int d;
    if (dx < -rx || dx > rx || dy < -ry || dy > ry) return 0;
    d = (dx * dx * 255) / (rx * rx) + (dy * dy * 255) / (ry * ry);
    if (d >= 255) return 0;
    return 255 - d;
}

/* Stage 1 HD Sky: soft blue and three cloud banks that cross the screen.
 * The position in pixels uses the VBlank counter; 1 cycle lasts about 16 s. */
static uint32_t hd_stage1_sky_sample(const Vdp *v, int x, int y)
{
    int top, a = 0, i;
    static const int cloud_x[] = { 180, 480, 780 };
    static const int cloud_y[] = { 30, 58, 25 };

    if (!v->hd_sky_stage1 || y < 0 || y >= 118) return 0;
    top = 170 - (y * 42 / 118);
    /* clouds move to the left; the module continues off-screen */
    x = (x + (int)(v->hd_sky_tick / 3u)) % 960;
    if (x < 0) x += 960;
    for (i = 0; i < 3; i++) {
        int cx = cloud_x[i], cy = cloud_y[i];
        int q;
        q = hd_sky_disc(x, y, cx - 22, cy + 5, 30, 10);
        if (q > a) a = q;
        q = hd_sky_disc(x, y, cx + 4, cy - 2, 38, 16);
        if (q > a) a = q;
        q = hd_sky_disc(x, y, cx + 37, cy + 4, 28, 11);
        if (q > a) a = q;
    }
    /* blue with gradient; the white cloud receives a natural translucent border */
    {
        uint32_t sky = 0xFF000000u | ((uint32_t)(95 + top / 3) << 16) |
                       ((uint32_t)(185 + top / 3) << 8) | 235u;
        if (a > 0) {
            int ca = 80 + a * 150 / 255;
            uint32_t cloud = ((uint32_t)ca << 24) | 0x00F8FCFFu;
            return rgba_over(cloud, sky);
        }
        return sky;
    }
}

void vdp_hd_bg_size(const Vdp *v, int *w, int *h)
{
    if (w) *w = v ? v->bg_w : 0;
    if (h) *h = v ? v->bg_h : 0;
}

/* Floor division (C truncates to zero; here we need the real floor for
 * negative hscroll coordinates). */
static int bg_floor_div(int a, int b)
{
    int q = a / b, r = a % b;
    if (r != 0 && ((r < 0) != (b < 0)))
        q--;
    return q;
}

/* Samples the background PNG at the OUTPUT pixel. (px,py) = plane coordinates of the base pixel (same as the name table: px = x − hscroll, py = y + vsram);
 * (rx,ry) = subpixel within the base pixel (0..S-1); S = output scale.
 *
 * - factor F <= S (1:1 or zoom): nearest at the center of the output pixel. With
 *   F == S the sample falls exactly on the PNG pixel (1:1, 0 px difference);
 * - factor F > S (e.g., PNG 6x on a 4x output): box average by coverage. Each
 *   PNG pixel under the output pixel enters with the weight of the covered area — the
 *   detail of the AI upscale becomes an average instead of nearest skipping 1 of every
 *   N pixels. The color is the premultiplied alpha average (does not pull RGB from
 *   transparent pixels) and the result is only opaque if the opaque coverage passes
 *   half (otherwise the pixel falls to the VDP, like in alpha 0 of nearest).
 *   `vdp_set_bg_filter(0)` forces nearest in that case too (A/B of the proof).
 *
 * Repetition (modulo) at the edges, like a world strip; 1 when the pixel is
 * opaque (alpha != 0). */
static int bg_sample(const Vdp *v, int px, int py, int rx, int ry, int S,
                     uint32_t *out)
{
    int F, x0, x1, y0, y1, jx, jy;
    uint64_t sr = 0, sg = 0, sb = 0, sa = 0, sw = 0;

    if (!v->bg_rgba || v->bg_w <= 0 || v->bg_h <= 0)
        return 0;
    F = v->bg_scale;
    if (F < 1)
        F = 1;
    if (S < 1)
        S = 1;
    if (F == S) {
        /* Normal case of the current package (4x background in 4x output). The formula
         * below performs divisions for each subpixel; here the coordinate
         * is already exactly px*F+rx. The loops replace the expensive modulo and the
         * offsets never exceed one wrap in the map during the game. */
        int sx = px * F + rx;
        int sy = py * F + ry;
        while (sx < 0) sx += v->bg_w;
        while (sx >= v->bg_w) sx -= v->bg_w;
        while (sy < 0) sy += v->bg_h;
        while (sy >= v->bg_h) sy -= v->bg_h;
        *out = v->bg_rgba[(size_t)sy * (size_t)v->bg_w + (size_t)sx];
        return ((*out >> 24) & 0xFF) != 0;
    }
    if (F <= S || !v->bg_filter) {
        /* nearest at the center of the output pixel: in F == S gives px*F + rx */
        int bx = bg_floor_div((2 * (px * S + rx) + 1) * F, 2 * S);
        int by = bg_floor_div((2 * (py * S + ry) + 1) * F, 2 * S);
        int sx = bx % v->bg_w; if (sx < 0) sx += v->bg_w;
        int sy = by % v->bg_h; if (sy < 0) sy += v->bg_h;
        *out = v->bg_rgba[(size_t)sy * (size_t)v->bg_w + (size_t)sx];
        return ((*out >> 24) & 0xFF) != 0;
    }
    /* box average: intervalo coberto em unidades de 1/S pixel do PNG */
    x0 = (px * S + rx) * F;
    x1 = x0 + F;
    y0 = (py * S + ry) * F;
    y1 = y0 + F;
    for (jx = bg_floor_div(x0, S); jx <= bg_floor_div(x1 - 1, S); jx++) {
        int lox = (x0 > jx * S) ? x0 : jx * S;
        int hix = (x1 < (jx + 1) * S) ? x1 : (jx + 1) * S;
        int wx = hix - lox, sx;
        if (wx <= 0)
            continue;
        sx = jx % v->bg_w; if (sx < 0) sx += v->bg_w;
        for (jy = bg_floor_div(y0, S); jy <= bg_floor_div(y1 - 1, S); jy++) {
            int loy = (y0 > jy * S) ? y0 : jy * S;
            int hiy = (y1 < (jy + 1) * S) ? y1 : (jy + 1) * S;
            int wy = hiy - loy, sy;
            uint32_t c;
            int a;
            if (wy <= 0)
                continue;
            sy = jy % v->bg_h; if (sy < 0) sy += v->bg_h;
            c = v->bg_rgba[(size_t)sy * (size_t)v->bg_w + (size_t)sx];
            a = (int)((c >> 24) & 0xFF);
            sr += (uint64_t)((c >> 16) & 0xFF) * (uint64_t)a *
                  (uint64_t)(wx * wy);
            sg += (uint64_t)((c >> 8) & 0xFF) * (uint64_t)a *
                  (uint64_t)(wx * wy);
            sb += (uint64_t)(c & 0xFF) * (uint64_t)a * (uint64_t)(wx * wy);
            sa += (uint64_t)a * (uint64_t)(wx * wy);
            sw += (uint64_t)(wx * wy);
        }
    }
    if (sa == 0 || sw == 0)
        return 0;
    if (sa * 2 < sw * 128)          /* cobertura opaca < 50%: cai no VDP */
        return 0;
    *out = 0xFF000000u | ((uint32_t)(sr / sa) << 16) |
           ((uint32_t)(sg / sa) << 8) | (uint32_t)(sb / sa);
    return 1;
}

uint32_t vdp_tile_pixel_rgba(const Vdp *v, uint16_t pattern, uint8_t pal,
                             uint8_t flip, int x, int y)
{
    int sx = (flip & 1) ? 7 - x : x;
    int sy = (flip & 2) ? 7 - y : y;
    uint32_t pa = ((uint32_t)(pattern & 0x7FF) << 5) + (uint32_t)sy * 4u;
    uint8_t b = v->vram[(pa + (uint32_t)(sx >> 1)) & 0xFFFF];
    int idx = (sx & 1) ? (b & 0x0F) : (b >> 4);
    return idx ? vdp_cram_rgb(v, (uint16_t)(((pal & 3) * 16) + idx)) : 0u;
}

/* Reads the pixel (px,py) from a plane/window and returns the VDP color, priority,
 * whether the pixel is opaque, and the plane coordinates for the background sample
 * (`out_bg` = 1 when the PNG background can act on this plane). The HD texture of
 * the cell (if any) is resolved in `out_cell` — the subpixel sample is
 * performed in `vdp_render` (box average when S < texture factor), which allows
 * opacity to vary within the base pixel as in the background. */
static uint32_t plane_pixel_color(const Vdp *v, uint32_t nametable, int px, int py,
                                  int nx, int ny, int bg_plane, int *out_prio,
                                  int *out_op, int *out_bg,
                                  int *out_bpx, int *out_bpy, HdCell *out_cell, int restore_world) {
    int cx = ((px >> 3) % nx + nx) % nx;
    int cy = ((py >> 3) % ny + ny) % ny;
    uint16_t e = rd_word_le(v, nametable + (uint32_t)(cy * nx + cx) * 2u);
    /* In extra area, VRAM may contain a dialog box that the console
     * would not display. In the original visual, it reconstructs the map's own tile. */
    if (restore_world && v->bg_expect && v->bg_expect_w > 0 && v->bg_expect_h > 0) {
        int wx = ((px >> 3) % v->bg_expect_w + v->bg_expect_w) % v->bg_expect_w;
        int wy = ((py >> 3) % v->bg_expect_h + v->bg_expect_h) % v->bg_expect_h;
        e = v->bg_expect[wy * v->bg_expect_w + wx];
    }
    int dx = px & 7, dy = py & 7;                    /* position on SCREEN (for the PNG) */
    int x = dx, y = dy;                              /* pixel of the standard (for VRAM) */
    int pal, prio;

    out_cell->tex = NULL;
    out_cell->dx = dx;
    out_cell->dy = dy;
    if (bg_plane == 1 && v->pa_hide_on && !v->objhd_off &&
        v->pa_hide[(cy * nx + cx) & 8191]) {        /* entire explosion drawn */
        *out_bg = 0; *out_bpx = px; *out_bpy = py;
        *out_prio = 0; *out_op = 0;
        return 0;
    }
    *out_bg = (bg_plane && (v->bg_planes & bg_plane)) ? 1 : 0;
    if (*out_bg && v->bg_expect && v->bg_expect_w > 0 && v->bg_expect_h > 0) {
        int wx = ((px >> 3) % v->bg_expect_w + v->bg_expect_w) % v->bg_expect_w;
        int wy = ((py >> 3) % v->bg_expect_h + v->bg_expect_h) % v->bg_expect_h;
        if (v->bg_expect[wy * v->bg_expect_w + wx] != e) {
            /* cell outside the map: the game wrote over it (dialogue box, magic).
             * Default VAZIO = the game only cleared the scenery (Tyris dragon): on HD the
             * scenery remains. */
            const uint8_t *pp = &v->vram[((uint32_t)(e & 0x7FF) << 5) & 0xFFFF];
            int vazio = 1;
            for (int i = 0; i < 32; i++) if (pp[i]) { vazio = 0; break; }
            if (!vazio) *out_bg = 0;
        }
    }
    *out_bpx = px;
    *out_bpy = py;
    if (e & 0x1000) y = 7 - y;                       /* bit 12 = flip vertical */
    if (e & 0x0800) x = 7 - x;                       /* bit 11 = flip horizontal */
    pal = (e >> 13) & 3;
    prio = (e >> 15) & 1;
    hd_mark((Vdp *)v, (uint16_t)(e & 0x7FF), (uint8_t)pal, (uint8_t)((e >> 11) & 3));
    if (v->hd_count && !v->hd_sprites_only)
        hd_resolve(v, (uint16_t)(e & 0x7FF), (uint8_t)pal,
                   (uint8_t)((e >> 11) & 3), dy, out_cell);
    {
        uint32_t pa = ((uint32_t)(e & 0x7FF) << 5) + (uint32_t)y * 4u;
        uint8_t b = v->vram[(pa + (uint32_t)(x >> 1)) & 0xFFFF];
        int value = (x & 1) ? (b & 0x0F) : (b >> 4);
        *out_prio = prio;
        *out_op = value != 0;
        return vdp_cram_rgb(v, (uint16_t)(pal * 16 + value));
    }
}

/* VDP color of an 8x8 sprite pixel within the cell and the resolved HD texture.
 * (dx,dy) = SCREEN position within the cell (for the PNG, which is "how it looks");
 * (x,y) = standard pixel to read from VRAM (already with flip applied).
 * `out_op` = VDP opacity; `out_hd` = the NEAREST sample of the texture has
 * alpha != 0 (it is the sprite selection criterion for the base pixel, the same as
 * before); the final color/opacity of each subpixel comes from `hd_cell_sample`. */
static uint32_t sprite_pixel_color(const Vdp *v, uint16_t pattern, int pal,
                                   int flip, int dx, int dy, int x, int y,
                                   int *out_op, int *out_hd, HdCell *out_cell) {
    out_cell->tex = NULL;
    out_cell->dx = dx;
    out_cell->dy = dy;
    *out_hd = 0;
    hd_mark((Vdp *)v, pattern, (uint8_t)pal, (uint8_t)flip);
    hd_mark_spr((Vdp *)v, pattern, (uint8_t)pal, (uint8_t)flip);
    if (v->hd_count && hd_resolve(v, pattern, (uint8_t)pal, (uint8_t)flip,
                                  dy, out_cell))
        *out_hd = ((hd_nearest(out_cell->tex, dx, dy) >> 24) & 0xFF) != 0;
    {
        uint32_t pa = ((uint32_t)(pattern & 0x7FF) << 5) + (uint32_t)y * 4u;
        uint8_t b = v->vram[(pa + (uint32_t)(x >> 1)) & 0xFFFF];
        int idx = (x & 1) ? (b & 0x0F) : (b >> 4);
        *out_op = idx != 0;
        return vdp_cram_rgb(v, (uint16_t)(pal * 16 + idx));
    }
}

/* Composes a smoke color (RGB already premultiplied by alpha) over the VDP pixel
 * Normal = source-over; additive = adds with saturation. No smoke on the
 * pixel (a == 0) returns the destination intact — this ensures parity with the
 * disabled mode.
 *
 * `always_inline`: in the output loop (up to 2.6M pixels in 6x) the function
 * call dominated the blend cost; callers only reach here when the sample has
 * alpha (a != 0).
 *
 * Normal in SWAR: multiplies the R/B and G channels together (2 32-bit muls
 * instead of 3 divisions per channel) with >> 8 instead of /255 — the error
 * is at most 1 LSB per channel and there is no overflow between bytes (each
 * lane stays <= 65025 and the final sum <= 255). */
static inline __attribute__((always_inline))
uint32_t smoke_blend(uint32_t sc, uint32_t dst, int additive)
{
    uint32_t a = (sc >> 24) & 0xFF;
    uint32_t r, g, b;

    if (additive) {
        r = ((dst >> 16) & 0xFF) + ((sc >> 16) & 0xFF);
        g = ((dst >> 8) & 0xFF) + ((sc >> 8) & 0xFF);
        b = (dst & 0xFF) + (sc & 0xFF);
        if (r > 255) r = 255;
        if (g > 255) g = 255;
        if (b > 255) b = 255;
        return 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    {
        uint32_t ia = 255 - a;
        uint32_t rb = (((dst & 0x00FF00FFu) * ia) >> 8) & 0x00FF00FFu;
        uint32_t gg = (((dst & 0x0000FF00u) * ia) >> 8) & 0x0000FF00u;
        return 0xFF000000u | (rb + (sc & 0x00FF00FFu)) |
               (gg + (sc & 0x0000FF00u));
    }
}

static int fdiv(int a, int b) { return (a >= 0) ? a / b : -((-a + b - 1) / b); }

/* Draws the entire HD images of objects (objhd.c) over the frame.
 * Order: from the largest SAT input (back) to the smallest (front). A pixel is
 * not painted when, at the base pixel, there is an opaque priority 1 plane and
 * the object has priority 0, or when a non-hidden sprite of a smaller index
 * (more front) is visible. The sample is from the center of the output pixel;
 * with the image larger than the output it averages the block. */
static void objdraw_pass(Vdp *v, uint32_t *fb, int w, int h, int S,
                         int bw, int bh, int xoff)
{
    int order[VDP_MAX_OBJDRAW], n = v->objdraw_n;
    for (int i = 0; i < n; i++) order[i] = i;
    for (int i = 1; i < n; i++) {                 /* insertion sort por first */
        int t = order[i], j = i - 1;
        while (j >= 0 && v->objdraw[order[j]].first < v->objdraw[t].first) {
            order[j + 1] = order[j]; j--;
        }
        order[j + 1] = t;
    }
    for (int oi = 0; oi < n; oi++) {
        const VdpObjDraw *d = &v->objdraw[order[oi]];
        const int K = d->scale > 0 ? d->scale : 1;
        const int bxs = d->box_x + xoff, bys = d->box_y;
        const int Xlo = d->mirror ? d->ox + d->box_w * K - d->w : -d->ox;
        const int Ylo = -d->oy;
        int x0 = fdiv((Xlo + bxs * K) * S, K) - 1;
        int x1 = fdiv((Xlo + d->w + bxs * K) * S, K) + 2;
        int y0 = fdiv((Ylo + bys * K) * S, K) - 1;
        int y1 = fdiv((Ylo + d->h + bys * K) * S, K) + 2;
        const int blk = (K > S) ? K / S : 1;      /* block average (reduction) */
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > w) x1 = w;
        if (y1 > h) y1 = h;
        for (int y = y0; y < y1; y++) {
            const int by = y / S;
            int Yc, iy;
            if (by >= bh) break;
            Yc = fdiv((2 * y + 1) * K, 2 * S) - bys * K;
            iy = d->oy + Yc - blk / 2;
            if (iy + blk <= 0 || iy >= d->h) continue;
            for (int x = x0; x < x1; x++) {
                const int bx = x / S;
                const size_t ti = (size_t)by * (size_t)bw + (size_t)bx;
                int Xc, ix;
                uint32_t px;
                if (bx >= bw) break;
                if (v->tag_hi[ti] && !d->prio) continue;
                if (v->tag_spr[ti] >= 0 && v->tag_spr[ti] < d->first) continue;
                Xc = fdiv((2 * x + 1) * K, 2 * S) - bxs * K;
                ix = d->mirror ? d->ox + d->box_w * K - 1 - Xc : d->ox + Xc;
                ix -= blk / 2;
                if (ix + blk <= 0 || ix >= d->w) continue;
                if (blk <= 1) {
                    px = d->rgba[(size_t)iy * (size_t)d->w + (size_t)ix];
                } else {
                    unsigned sa = 0, sr = 0, sg = 0, sb = 0, cnt = 0;
                    for (int yy = iy; yy < iy + blk; yy++) {
                        if (yy < 0 || yy >= d->h) continue;
                        for (int xx = ix; xx < ix + blk; xx++) {
                            uint32_t q;
                            unsigned a;
                            if (xx < 0 || xx >= d->w) continue;
                            q = d->rgba[(size_t)yy * (size_t)d->w + (size_t)xx];
                            a = q >> 24;
                            sa += a; sr += ((q >> 16) & 0xFF) * a;
                            sg += ((q >> 8) & 0xFF) * a; sb += (q & 0xFF) * a;
                            cnt++;
                        }
                    }
                    if (!cnt || !sa) continue;
                    px = ((sa / cnt) << 24) | ((sr / sa) << 16) |
                         ((sg / sa) << 8) | (sb / sa);
                }
                if ((d->tint >> 24) == 0x01 && (px >> 24)) {   /* flash colorido da magia: */
                    const uint32_t t = d->tint;                /* HD x color, maintains volume */
                    unsigned l = (((px >> 16) & 0xFF) * 3u + ((px >> 8) & 0xFF) * 6u + (px & 0xFF)) / 10u;
                    unsigned r = ((t >> 16) & 0xFF) * l / 160u, g = ((t >> 8) & 0xFF) * l / 160u,
                             b = (t & 0xFF) * l / 160u;
                    px = (px & 0xFF000000u) | ((r > 255 ? 255 : r) << 16) |
                         ((g > 255 ? 255 : g) << 8) | (b > 255 ? 255 : b);
                } else if (d->tint && (px >> 24)) {   /* blink: silhouette of the game color */
                    const uint32_t t = d->tint;
                    px = (px & 0xFF000000u) |
                         ((((t >> 16) & 0xFF) * 4u + ((px >> 16) & 0xFF)) / 5u << 16) |
                         ((((t >> 8) & 0xFF) * 4u + ((px >> 8) & 0xFF)) / 5u << 8) |
                         (((t & 0xFF) * 4u + (px & 0xFF)) / 5u);
                }
                if (px >> 24)
                    fb[(size_t)y * (size_t)w + (size_t)x] =
                        rgba_over(px, fb[(size_t)y * (size_t)w + (size_t)x]);
            }
        }
    }
}

int vdp_render(Vdp *v, uint32_t *fb, int w, int h)
{
    if (!v || !fb) return 0;

    /* `out_scale` > 1: the host renders at window size (e.g., 4x) and the HD
     * background is sampled at the output subpixel — without this the 6x PNG
     * would be reduced to the 320x224 frame and upscale detail would be lost.
     * The VDP content (planes/window/sprites) is resolved per BASE pixel and
     * replicated; only the background sample varies within the pixel. */
    const int S = (v->out_scale > 0) ? v->out_scale : 1;
    const int bw = (w + S - 1) / S;                  /* largura do console   */
    const int bh = (h + S - 1) / S;                  /* altura do console    */

    /* The content hash cache for patterns is valid per frame: VRAM can change
     * (animation upload) between frames. The same applies to CRAM (magic/damage
     * flash), which decides the `_c` variant of the key. */
    if (v->hd_count) {
        /* computed up front: the threads below only read them */
        for (int p = 0; p < 2048; p++) {
            v->pat_hash[p] = hd_pattern_hash(v, (uint16_t)p);
            v->pat_hash_ok[p] = 1;
        }
        for (int l = 0; l < 4; l++) {
            v->hd_cram[l] = hd_cram_hash_calc(v, (uint8_t)l);
            v->hd_cram_ok[l] = 1;
        }
        g_hd_gen++;
    }

    int pnx, pny;
    plane_size(v, &pnx, &pny);

    const uint32_t abase = plane_a_base(v);
    const uint32_t bbase = plane_b_base(v);
    const uint32_t wbase = window_base(v);
    const int win_x = v->reg[17] & 0xFF;             /* 0 = window starts at column 0 */
    const int win_y = v->reg[18] & 0xFF;
    /* R7: bits 5-4 = palette line, bits 3-0 = background color */
    const uint32_t backdrop =
        vdp_cram_rgb(v, ((v->reg[7] >> 4) & 3) * 16 + (v->reg[7] & 0x0F));
    const int max_per_line = vdp_h32(v) ? 16 : 20;
    const uint32_t st = sprite_base(v);
    /* widescreen: the console's 320 px frame is centered — all content (planes,
     * window, and sprites) shifts by xoff. With 0, identical. */
    const int xoff = v->wide_extra / 2;
    /* smoke: global mix (0 normal, 1 additive); NULL/mode 0 = disabled.
     * `smoke_on` avoids even the per-pixel sample call in disabled mode. */
    const int smoke_on = (v->smoke && ga_smoke_mode(v->smoke)) ? 1 : 0;
    const int smoke_add = v->smoke ? ga_smoke_additive(v->smoke) : 0;

    int drawn_total = 0;
    v->sprite_overflow = 0;

    /* HD image per object (objhd.c): only with images on the frame. Without them
     * nothing below changes (parity with console render). */
    const int objhd = (v->objdraw_n > 0 && !v->objhd_off) ? 1 : 0;
    if (objhd && v->tag_cap < bw * bh) {
        free(v->tag_hi); free(v->tag_spr);
        v->tag_hi = malloc((size_t)bw * (size_t)bh);
        v->tag_spr = malloc((size_t)bw * (size_t)bh);
        v->tag_cap = (v->tag_hi && v->tag_spr) ? bw * bh : 0;
    }
    const int objtag = objhd && v->tag_cap >= bw * bh;

    int nthreads = 1;
#ifdef _OPENMP
    {
        static int nth = -1;
        if (nth < 0) {
            const char *s = getenv("GA_THREADS");
            nth = s ? atoi(s) : omp_get_num_procs();
            if (nth > 8) nth = 8;
            if (nth < 1) nth = 1;
        }
        nthreads = (v->hd_dump_on || bh < 16) ? 1 : nth;   /* dump marks keys: single thread */
    }
#endif
#ifdef _OPENMP
#pragma omp parallel for schedule(dynamic, 2) reduction(+:drawn_total) num_threads(nthreads) if(nthreads > 1)
#endif
    for (int by = 0; by < bh; ++by) {
        /* vertical scroll: R11 bit 2 = 0 -> full screen, with VSRAM[0] for plane A
     * and VSRAM[1] for plane B (case of title/options);
     * 1 -> per 16 px column (2 words per column). */
        const int vs_two_cell = (v->reg[11] & 0x04) != 0;
        const int vy_a = (int)v->vsram[0];
        const int vy_b = (int)v->vsram[1];
        /* horizontal scroll: the mode is bits 1-0 of R11 (R12 only has H40 size and
     * RS0):
     *   00 = full screen; 01 = invalid (repeats first 8 lines);
     *   10 = per cell (every 8 lines); 11 = per line.
     * The table has TWO words per entry: the 1st for plane A and the 2nd for
     * plane B. The host fills `hscroll[]` per line (base+4*y). */
        const int hmode = v->reg[11] & 0x03;
        const int hidx = (hmode == 0) ? 0
                       : (hmode == 1) ? (by & 7)
                       : (hmode == 2) ? (by & ~7) : by;
        const int hmax = (int)(sizeof(v->hscroll) / sizeof(v->hscroll[0]));
        const int hs = (hidx < hmax) ? (int)v->hscroll[hidx] : 0;
        const int hs_b = (hidx < hmax) ? (int)v->hscroll_b[hidx] : 0;
        /* Composition base: only exists when the host confirmed the Stage 1 HD
     * background. In other modes it remains exactly the VDP backdrop. */
        const uint32_t sky_col = hd_stage1_sky_sample(v, 0, by);

        /* sprite line scan: follows the link chain starting from sprite 0.
     * Size per sprite: word1 bits 8-9 = height-1 cells, bits 10-11 = width-1;
     * x=0 (SAT) is 128 px left of the screen, so x=0 hides the sprite. */
        int list[VDP_MAX_SPRITES];
        int n = 0;
        {
            int sidx = 0, guard = 0;
            while (sidx < (int)VDP_MAX_SPRITES && guard++ < (int)VDP_MAX_SPRITES) {
                const uint32_t e = st + (uint32_t)sidx * 8u;
                const int sy = (rd_word_le(v, e) & 0x1FF) - 128;   /* bias de 128 px */
                const uint16_t w1 = rd_word_le(v, e + 2);
                const int vsz = ((w1 >> 8) & 3) + 1;
                int py = by - sy; if (py < 0) py += 512;
                if (py < vsz * 8) {
                    list[n++] = sidx;
                    if (n >= max_per_line) { v->sprite_overflow = 1; break; }
                }
                {
                    const uint32_t link = (uint32_t)v->vram[(e + 3u) & 0xFFFFu] & 0x7Fu;
                    if (link == 0 || link == (uint32_t)sidx) break;
                    sidx = (int)link;
                }
            }
        }

        for (int bx = 0; bx < bw; ++bx) {
            /* Candidates per layer (color, opacity, and bit 15 of the table/attribute).
             * The winner comes from the hardware's EFFECTIVE CODE, the same as
             * `determine_pixel_color` in jgenesis (oracle):
             *   sprite prio1 = 3 > plane A prio1 = plane B prio1 = 2
             *   > sprite prio0 = 1 > plane A prio0 = plane B prio0 = 0,
             * with plane A winning ties against B (A is always in front of B when
             * both have the same bit). This was the case for the title menu:
             * plane A prio0 over clouds (plane B prio0) — the old rule left B on
             * top and the text disappeared behind the clouds.
             * Plane A/B coordinates are stored for the HD background sample, which
             * varies per output subpixel. */
            uint32_t a_col = 0, b_col = 0, s_col = 0;
            int a_op = 0, b_op = 0, s_op = 0;
            int s_vdp_op = 0;                /* VDP opacity (no override) */
            int a_prio = 0, b_prio = 0, s_prio = 0;
            int a_bg = 0, b_bg = 0;
            int a_bpx = 0, a_bpy = 0, b_bpx = 0, b_bpy = 0;
            HdCell a_cell, b_cell, s_cell;   /* HD texture for each layer */
            int hd_hit = 0;                  /* override HD aplicado neste pixel */

            a_cell.tex = b_cell.tex = s_cell.tex = NULL;
            const int in_window = ((win_x == 0 || bx + 1 >= win_x) &&
                                   (win_y == 0 || by + 1 >= win_y) &&
                                   (win_x != 0 || win_y != 0) &&
                                   (xoff == 0 || (bx >= xoff && bx < xoff + (vdp_h32(v) ? 256 : 320))));
            if (in_window) {
                /* the window replaces plane A (same buffer in hardware) */
                a_col = plane_pixel_color(v, wbase, bx - xoff, by, pnx, pny, 0,
                                          &a_prio, &a_op,
                                          &a_bg, &a_bpx, &a_bpy, &a_cell, 0);
            } else {
                int vya = vy_a, vyb = vy_b;
                int bpx = bx - xoff - hs_b;
                if (xoff > 0 && v->world_w <= 0 && vdp_h32(v)) {
                    /* H32 screens (opening/title/selection) in 16:9: art outside the 256 px
                     * does not exist -> Plan B is REFLECTED on the screen edge (clouds/sky
                     * continue). Plans A and sprites do not change. */
                    int rel = bx - xoff;
                    if (rel < 0) rel = -rel - 1;
                    if (rel >= 256) rel = 511 - rel;
                    if (rel < 0) rel = 0;
                    bpx = rel - hs_b;
                }
                int bpy = by + vyb;
                if (vs_two_cell) {
                    int col = bx >> 4;
                    vya = (int)v->vsram[(2 * col) % VDP_VSRAM_WORDS];
                    vyb = (int)v->vsram[(2 * col + 1) % VDP_VSRAM_WORDS];
                    bpy = by + vyb;
                }
                /* Widescreen + known world: outside the world strip (start/
                 * end of the level) the B-plan sample is REFLECTED at the edge — the
                 * plan is a 512 px ring and, without this, the extra area would show
                 * the other end of the map. The 320 px center is never touched
                 * (the console camera never leaves the world). The reflection (period
                 * 2*world) gives a visual continuation of the scene; without the
                 * known world nothing is changed. */
                if (xoff > 0 && v->world_w > 0) {
                    int period = 2 * v->world_w;
                    bpx %= period;
                    if (bpx < 0) bpx += period;
                    if (bpx >= v->world_w) bpx = period - 1 - bpx;
                    if (v->world_h > 0) {
                        period = 2 * v->world_h;
                        bpy %= period;
                        if (bpy < 0) bpy += period;
                        if (bpy >= v->world_h) bpy = period - 1 - bpy;
                    }
                }
                b_col = plane_pixel_color(v, bbase, bpx, bpy, pnx, pny,
                                          2, &b_prio, &b_op,
                                          &b_bg, &b_bpx, &b_bpy, &b_cell,
                                          xoff > 0 && v->world_w > 0 && !v->bg_rgba &&
                                          (bx < xoff || bx >= xoff + 320));
                /* widescreen sides: the B-plane reflection cannot bring what the game wrote over the map (dialog box) -> only HD art */
                if (xoff > 0 && (bx < xoff || bx >= xoff + 320) && !b_bg &&
                    (v->bg_planes & 2) && v->bg_rgba && v->bg_expect)
                    b_bg = 1;
                /* Widescreen: Plan A is a SCREEN (HUD/signage) layer
                 * drawn by the console for x = 0..319. Outside the console
                 * frame it does NOT exist: without the crop, the sample
                 * would wrap around the plane (512 px) and bring the dead
                 * fill of the HUD (the "wedge" $A55E) into the extra area —
                 * black bars at the beginning/end of the level. With the
                 * crop, the extra area shows Plan B (world) and the 320 px
                 * middle remains identical. */
                if (xoff == 0 || (bx >= xoff && bx < xoff + (vdp_h32(v) ? 256 : 320)))
                    a_col = plane_pixel_color(v, abase, bx - xoff - hs,
                                              by + vya, pnx, pny, 1,
                                              &a_prio, &a_op,
                                              &a_bg, &a_bpx, &a_bpy, &a_cell, 0);
            }

            /* Sprites: the list is in link order (lower index = higher
             * priority), so the "top" pixel is the first non-transparent
             * pixel scanning from the START — it is that one (with its priority
             * bit) that enters the contest against the planes. */
            int s_win = -1;                  /* visible SAT input           */
            for (int k = 0; k < n && !s_op; ++k) {
                if (objtag && v->spr_hide[list[k]])
                    continue;                    /* HD object cell          */
                const uint32_t e = st + (uint32_t)list[k] * 8u;
                const uint16_t w1 = rd_word_le(v, e + 2);
                const uint16_t attr = rd_word_le(v, e + 4);
                const int sy = (rd_word_le(v, e) & 0x1FF) - 128;   /* bias de 128 px */
                const int hsz = ((w1 >> 10) & 3) + 1;
                const int vsz = ((w1 >> 8) & 3) + 1;
                const int W = hsz * 8, H = vsz * 8;
                const int sx = (rd_word_le(v, e + 6) & 0x1FF) - 128;
                int lx = bx - xoff - sx; if (lx < 0) lx += 512;    /* local, screen position */
                int ly = by - sy; if (ly < 0) ly += 512;
                int flip = (int)((attr >> 11) & 3);
                int pal = (int)((attr >> 13) & 3);
                int px, py;
                int op, hd_s = 0;
                if (lx >= W || ly >= H) continue;
                /* sprite attribute: bit 15 = priority, bits 14-13 = palette line,
                 * bit 12 = vertical flip, bit 11 = horizontal flip,
                 * bits 10-0 = pattern index. */
                px = lx; py = ly;                                   /* pixel of the standard */
                if (attr & 0x0800) px = W - 1 - px;                  /* flip X (bit 11) */
                if (attr & 0x1000) py = H - 1 - py;                  /* flip Y (bit 12) */
                /* 8x8 cells in "column-first" order: TL, BL, ..., TR, ... */
                s_col = sprite_pixel_color(v, (uint16_t)((attr & 0x7FF) + (px >> 3) * vsz + (py >> 3)),
                                           pal, flip, lx & 7, ly & 7, px & 7, py & 7,
                                           &op, &hd_s, &s_cell);
                /* The "on top" sprite is the first opaque one in the base pixel — by
                 * the VDP or by the nearest texture HD sample (same criterion as
                 * before). The color/opacity of each SUBPIXEL comes from
                 * `hd_cell_sample` in the output loop. */
                if (!op && !hd_s) continue;                          /* transparente */
                s_op = 1;
                /* The HD texture is a complete RGBA cutout. When it exists,
                 * its alpha also decides the voids: leaving the VDP pixel
                 * underneath would make the brown/red outline of the 16-bit
                 * sprite leak as a grid-like aura behind the character. */
                s_vdp_op = s_cell.tex ? 0 : op;
                s_prio = (attr >> 15) & 1;
                s_win = list[k];
            }
            if (objtag) {
                const size_t ti = (size_t)by * (size_t)bw + (size_t)bx;
                v->tag_hi[ti] = (uint8_t)((a_op && a_prio) || (b_op && b_prio));
                v->tag_spr[ti] = (int8_t)(s_op ? s_win : -1);
            }

            /* Smoke: layers are in BASE resolution, so every `scale` x `scale` block of this base pixel shares the SAME sample —
             * reading once per base pixel (and not per output pixel) removes the
             * bottleneck of the 4x/6x blend without changing any pixel. */
            uint32_t sm_back = 0, sm_mid = 0, sm_front = 0;
            int sm_back_on = 0, sm_mid_on = 0, sm_front_on = 0;
            if (smoke_on) {
                sm_back_on = ga_smoke_sample_base(v->smoke,
                                                  GA_SMOKE_LAYER_FOG_BACK,
                                                  bx, by, &sm_back);
                sm_mid_on = ga_smoke_sample_base(v->smoke,
                                                 GA_SMOKE_LAYER_MID,
                                                 bx, by, &sm_mid);
                sm_front_on = ga_smoke_sample_base(v->smoke,
                                                   GA_SMOKE_LAYER_FOG_FRONT,
                                                   bx, by, &sm_front);
            }

            /* Output pixel: the HD background and HD textures (tiles/atlas/sprites)
             * are sampled at subpixel — box average when the factor exceeds the
             * scale — and priority is resolved with the effective opacity of
             * each layer. Without HD pack (`tex == NULL`) none of this changes the
             * result: byte-for-byte parity with the console render. */
            const int uniform = !a_bg && !b_bg &&
                !hd_cell_varies(v, &a_cell, S) &&
                !hd_cell_varies(v, &b_cell, S) &&
                !hd_cell_varies(v, &s_cell, S);
            uint32_t block_color = 0;
            for (int ry = 0; ry < S; ++ry) {
                const int y = by * S + ry;
                uint32_t *row;
                if (y >= h) break;
                row = fb + (size_t)y * (size_t)w;
                for (int rx = 0; rx < S; ++rx) {
                    const int x = bx * S + rx;
                    uint32_t ac = a_col, bc = b_col, sc = s_col;
                    int ao = a_op, bo = b_op, so = s_vdp_op;
                    uint32_t c;
                    int best = -1, best_code = -1;   /* 0 = A, 1 = B, 2 = sprite */
                    if (x >= w) break;
                    if (uniform && (rx || ry)) {
                        row[x] = block_color;
                        continue;
                    }
                    /* Override HD of the cell: apply before the background (the background,
                     * when present, wins — this is the old behavior). */
                    if (a_cell.tex && hd_cell_sample(v, &a_cell, rx, ry, S, &c)) {
                        ac = c; ao = 1; hd_hit = 1;
                    }
                    if (b_cell.tex && hd_cell_sample(v, &b_cell, rx, ry, S, &c)) {
                        bc = c; bo = 1; hd_hit = 1;
                    }
                    if (a_bg && bg_sample(v, a_bpx, a_bpy, rx, ry, S, &c)) {
                        ac = c; ao = 1; hd_hit = 1;
                    }
                    if (b_bg && bg_sample(v, b_bpx, b_bpy, rx, ry, S, &c)) {
                        bc = c; bo = 1; hd_hit = 1;
                    }
                    if (s_cell.tex && hd_cell_sample(v, &s_cell, rx, ry, S, &c)) {
                        sc = c; so = 1; hd_hit = 1;
                    }
                    /* Composes from back to front. The original VDP only has
                     * opaque pixels, but the remastered PNGs bring a
                     * partial alpha band for anti-aliasing. Before any
                     * alpha != 0 would erase the scene completely, leaving
                     * dark rectangles at the tile boundaries. The order is
                     * the same as the effective hardware code: B, A (wins
                     * ties), sprite prio 0, B/A prio 1 and sprite prio 1. */
                    c = sky_col ? hd_stage1_sky_sample(v, bx - xoff, by)
                                : backdrop;
                    if (bo && !b_prio) c = rgba_over(bc, c);
                    if (ao && !a_prio) c = rgba_over(ac, c);
                    if (so && !s_prio) c = rgba_over(sc, c);
                    if (bo &&  b_prio) c = rgba_over(bc, c);
                    if (ao &&  a_prio) c = rgba_over(ac, c);
                    if (so &&  s_prio) c = rgba_over(sc, c);

                    /* Smoke continues using the winning front layer to determine
                     * whether to stay behind or in front of the sprite. */
                    if (bo) { best_code = b_prio ? 2 : 0; best = 1; }
                    if (ao) { int p = a_prio ? 2 : 0;
                              if (p >= best_code) { best_code = p; best = 0; } }
                    if (so) { int p = s_prio ? 3 : 1;
                              if (p > best_code) { best_code = p; best = 2; } }
                    /* smoke (mod): dust/magic above the planes and BEHIND
                     * sprites (middle layer); fog behind (only where the
                     * VDP fell on the backdrop) or in front of everything. Without
                     * the system (or with mode 0) no pixel changes. The samples
                     * are from the base pixel (apply to the whole block). */
                    if (smoke_on) {
                        if (best == 2) {
                            if (sm_front_on)
                                c = smoke_blend(sm_front, c, smoke_add);
                        } else {
                            if (best == -1 && sm_back_on)
                                c = smoke_blend(sm_back, c, smoke_add);
                            if (sm_mid_on)
                                c = smoke_blend(sm_mid, c, smoke_add);
                            if (sm_front_on)
                                c = smoke_blend(sm_front, c, smoke_add);
                        }
                    }
                    row[x] = c;
                    block_color = c;
                }
            }

            /* optional instrumentation: screen cell where the HD packet acted */
            if (hd_hit && v->hd_cell_mask)
                v->hd_cell_mask[(by >> 3) * v->hd_cell_stride + (bx >> 3)] = 1;
        }
        drawn_total += n;
    }
    if (objtag)
        objdraw_pass(v, fb, w, h, S, bw, bh, xoff);
    return drawn_total;
}
