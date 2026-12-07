/* ga_smoke.h — smoke/dust/fog particle system for the port.
 *
 * OPTIONAL module and purely visual: it does not read or write the game's RAM and
 * does not know the VDP. The host feeds the EVENTS (player position/state,
 * magic, camera), the module ages the particles and rasterizes two overlay layers of
 * base resolution (mid and fog); `vdp_render` (src/core/vdp.c)
 * composes them on top of the console frame, upscaled by whole pixel together
 * with the rest of the frame, when the `Vdp.smoke` pointer is enabled. With mode
 * 0 (disabled) no pixel is altered — it's the byte-by-byte parity proof.
 *
 * Layers (render composition order):
 *   FOG_BACK  — behind the planes (only appears where the VDP is transparent);
 *   MID       — dust and magic: on top of the planes and BEHIND the sprites;
 *   FOG_FRONT — in front of everything (ambient fog, low alpha).
 *
 * Art: folder with PNGs `dust_*.png`, `magic_*.png`, `fog_*.png` (or
 * `dust_*`, `magic_*`, `fog_*`); any size, nearest neighbor sampling, frames in
 * alphabetical order. If no file of the type exists, the module GENERATES the
 * default art in memory (nothing depends on an external file). See data/mods/fumaca/README.md.
 *
 * Everything in SCREEN coordinates of the host frame (base, already with the
 * widescreen xoff when applicable): x in 0..base_w-1, y in 0..223.
 */
#ifndef GA_SMOKE_H
#define GA_SMOKE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bits do modo (F5 cicla 0 -> 1 -> 3 -> 7 -> 0). */
#define GA_SMOKE_OFF   0
#define GA_SMOKE_DUST  1     /* dust on feet (run/jump/land) */
#define GA_SMOKE_FOG   2     /* neblina ambiente                         */
#define GA_SMOKE_MAGIC 4     /* baforada nas magias                      */
#define GA_SMOKE_ALL   7

/* Composition layers (the render decides where each one goes). */
#define GA_SMOKE_LAYER_FOG_BACK  0
#define GA_SMOKE_LAYER_MID       1
#define GA_SMOKE_LAYER_FOG_FRONT 2

/* Particle types for events/art. */
#define GA_SMOKE_KIND_DUST  0
#define GA_SMOKE_KIND_MAGIC 1
#define GA_SMOKE_KIND_FOG   2

#define GA_SMOKE_MAX 128     /* hard particle limit (recycles)      */

typedef struct GaSmoke GaSmoke;

GaSmoke *ga_smoke_create(void);
void     ga_smoke_free(GaSmoke *s);

/* Modo (bits GA_SMOKE_*). */
void ga_smoke_set_mode(GaSmoke *s, int mode);
int  ga_smoke_mode(const GaSmoke *s);

/* Intensity in % (0..200; 100 = default). Applies to all particles. */
void ga_smoke_set_intensity(GaSmoke *s, int pct);
int  ga_smoke_intensity(const GaSmoke *s);

/* Fog layer: 0 = off, 1 = behind, 2 = in front. */
void ga_smoke_set_fog_layer(GaSmoke *s, int layer);
int  ga_smoke_fog_layer(const GaSmoke *s);
/* Toggle fog without changing the configured layer (the host only enables it
 * in game scenes; it does not appear in the title/selection). */
void ga_smoke_set_fog_active(GaSmoke *s, int on);
int  ga_smoke_fog_active(const GaSmoke *s);

/* Mistura: 0 = normal (alfa), 1 = aditiva (soma de cor). */
void ga_smoke_set_additive(GaSmoke *s, int on);
int  ga_smoke_additive(const GaSmoke *s);

/* Loads the `dir` art (NULL or folder without PNG of type = generates the default in
 * memory). Returns the total number of available textures (>= 3). */
int  ga_smoke_set_dir(GaSmoke *s, const char *dir);
int  ga_smoke_tex_count(const GaSmoke *s);
/* Writes the default artwork as PNGs in `dir` (creates the folder) — this is the starting point
 * for the user to edit. Returns the number of files written (0 = failure). */
int  ga_smoke_write_defaults(const char *dir);

/* Readable mode name ("OFF", "DUST", "DUST+FOG", "ALL"...).
 * Returns a static buffer; not thread-safe. */
const char *ga_smoke_mode_name(int mode);
/* "off/off/0", "dust/1", "fog/2", "magic/4",
 * "all/7" or combinations "dust+fog"/"1+2". -1 = invalid. */
int  ga_smoke_parse_mode(const char *str);

/* Game events (1x per frame). x/y in SCREEN px (base, with xoff). */
void ga_smoke_player(GaSmoke *s, int x, int y, int vx, int vy,
                     int state, int air, int facing);
void ga_smoke_player_off(GaSmoke *s);          /* jogador saiu de cena */
void ga_smoke_magic(GaSmoke *s, int x, int y, int power);
/* Rajada avulsa (kind GA_SMOKE_KIND_*); usada pelos testes. */
void ga_smoke_burst(GaSmoke *s, int kind, int x, int y, int vx, int vy);
/* Camera of the world (px) for the fog parallax. */
void ga_smoke_camera(GaSmoke *s, int camx, int camy);

/* Advance 1/60 s, update continuous emissions, and rasterize layers at
 * BASE resolution (w/scale x h/scale: 320x224 or widescreen). The cost does
 * NOT increase with output scale — `vdp_render` upscales the layer by whole
 * pixel along with the frame. Call BEFORE `vdp_render`. */
void ga_smoke_frame(GaSmoke *s, int w, int h, int scale);

/* Samples the layer at the OUTPUT coordinate (x,y): maps to the base pixel
 * (nearest) — the entire `scale` x `scale` block returns the same value. Returns 1
 * if a pixel exists (the value is output as 0xAARRGGBB with RGB PRE-MULTIPLIED by alpha). */
int ga_smoke_sample(const GaSmoke *s, int layer, int x, int y, uint32_t *out);

/* Same as before, but in BASE coordinates (this is what vdp_render uses: one base sample per pixel, reused in the output block). */
int ga_smoke_sample_base(const GaSmoke *s, int layer, int x, int y,
                         uint32_t *out);

/* Inspection/tests: returns the layer pointer (NULL if not yet rasterized) and the BASE dimensions in the output pointers. The pointer only changes when the base dimensions change — calls with the same output do not reallocate. */
const uint32_t *ga_smoke_layer(const GaSmoke *s, int layer, int *w, int *h);

/* Statistics (tests/logs). */
int ga_smoke_alive(const GaSmoke *s);
int ga_smoke_born(const GaSmoke *s);
int ga_smoke_limit(void);

#ifdef __cplusplus
}
#endif
#endif /* GA_SMOKE_H */
