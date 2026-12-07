/* objhd.h — one whole HD image per object (X-Men HD model).
 *
 * Instead of replacing tile by tile, each game object (player, enemy, effect)
 * is composed at 1x from the sprite table entries it occupied
 * (the port records this in `obj_emit_cells`, $B5CE: oam_slot_first/count).
 * The 1x shape becomes a key; if the pack has an image for it, the VDP
 * hides the object's cells (whatever is behind is composed normally) and
 * draws the whole image on top.
 *
 * Key: `shape` = FNV-1a of (w, h, color index of each pixel) and `colors` =
 * FNV-1a of the RGB colors of the palette lines used. Pack files:
 *   <shape>_<colors>.png  exact match (8+8 hex digits)
 *   <shape>.png           valid for any palette (damage flash etc.)
 *   + optional .txt: "scale ox oy" (image pixel that lands on the top-left
 *     corner of the 1x box). Without .txt: scale = width/box, 0 0.
 * The image also serves the MIRRORED object (the mirrored shape hash is
 * looked up and the image is drawn flipped).
 */
#ifndef GA_OBJHD_H
#define GA_OBJHD_H
#include <stdint.h>
#include "vdp.h"

typedef struct ObjHdInfo {            /* a frame object (game data)   */
    uint8_t first, count;             /* entradas da SAT (oam_slot_*)         */
    uint8_t type;                     /* byte 0 do objeto ($D000 + 128*slot)  */
    uint8_t group;                    /* 0 ax, 1 tyris, 2 gilius, 0xFF outro  */
    uint32_t frame;                   /* +$0A: pointer to frame in ROM      */
    int16_t org_x, org_y;             /* object origin on SCREEN (1x, without xoff):
                                       * +$1C - 128 and +$18 - 128 ($B5CE)       */
} ObjHdInfo;

struct ObjHd;
typedef struct ObjHd ObjHd;

ObjHd *objhd_new(void);
void   objhd_free(ObjHd *o);
/* Indexes the PNGs in `dir` (and subfolders); loads on demand. Returns the count. */
int    objhd_load_dir(ObjHd *o, const char *dir);
int    objhd_count(const ObjHd *o);
/* Mounts the images of the frame on the VDP (v->objdraw / v->spr_hide). `n` objects.
 * With `o` NULL or empty, clears (render identical to the original). */
int    objhd_frame(ObjHd *o, Vdp *v, const ObjHdInfo *info, int n);
/* Capture: records each previously unseen shape in `dir/<group>/<shape>_<colors>.png`
 * (1x, RGBA) + .json. Returns how many new ones it recorded on the board. */
int    objhd_dump(ObjHd *o, const Vdp *v, const ObjHdInfo *info, int n,
                  const char *dir, const char *scene, uint32_t frame_no);
/* Magic of Plan A: each explosion (cell component) becomes the full image
 * (package: <shape>.png; see tools/pahd_comp.py). Call AFTER objhd_frame. */
int    objhd_plane(ObjHd *o, Vdp *v);
/* statistics of the last frame: objects with image / without image */
void   objhd_stats(const ObjHd *o, int *hit, int *miss);

#endif
