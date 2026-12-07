/* ga_vblank.c — VBlank ISR for Golden Axe ($C0C).
 *
 * Translates what the boot and splash screen observe:
 *   $C0C  saves registers; $C2AE += 4 (& $2FFFF)
 *   $C1C  bsr $359E (pending transfer from $C1B2 — not translated)
 *   $C20  bsr $2DB8: if $C17C bit0, uploads 64 words from $C080 to CRAM
 *   $C24  bsr $3282: joypad read (stub)
 *   $C28  if $C183 bit0, DMA of sprite shadow ($CB00 -> VRAM $A800)
 *   $C4A  jsr $8774 (game animation hook — not translated)
 *   $C50  if $C183 bit1 and bit15 mode enabled in $C172, dispatches $C78
 *   $C6E  clr.b $C183
 */
#include "ga_boot.h"

/* Table $C78: 4-byte offsets per mode (index is ($C172 & $FC) >> 2). */
static const u32 k_vblank_addrs[17] = {
    0x000CCC, 0x003FEE, 0x0044A4, 0x0013CC, 0x001980, 0x005378, 0x00576E,
    0x00289A, 0x005F0E, 0x004698, 0x00469C, 0x00469C, 0x00664E, 0x004F9E,
    0x004E40, 0x004F9E,
    0x005274,   /* $CB8 (modo $40, GAME OVER): rts */
};

void ga_vblank_isr(GaMachine *m) {
    /* $C10: frame counter in $C2AE */
    ga_write32(m, 0xFFC2AE, (ga_read32(m, 0xFFC2AE) + 4) & 0x2FFFF);

    /* $C1C: pending transfer of screen "wipe" ($359E) */
    ga_wipe_step(m);

    /* $C20 / $2DB8: palette — 64 words from $C080 to CRAM (0..63) */
    if (m->ram[0xC17C] & 0x01) {
        m->ram[0xC17C] &= (u8)~0x01;
        ga_vdp_dma_burst(m, 0x94009340, 0x96E09540, 0x977F, 0xC0000080,
                         &m->ram[0xC080]);
    }

    /* $C24 / $3282: joypad -> $C176/$C177 (P1) e $C178/$C179 (P2) */
    ga_joypad_read(m);

    /* $C28: 320 words from $CB00 to VRAM $A800 (sprite table) */
    if (m->ram[0xC183] & 0x01)
        ga_vdp_dma_burst(m, 0x94019340, 0x96E59580, 0x977F, 0x68000082,
                         &m->ram[0xCB00]);

    /* $C4A: game animation streamer ($8774) — players and enemies */
    ga_vblank_anim_upload(m);

    /* $C50: VBlank for mode ($C78) when $C183 bit1 and $C172 bit15 are
     * enabled. The index is ($C172 & $FC) >> 2; entry 1 (mode 1, title) is
     * $3FEE, which writes $C218/$C21C to VSRAM and $C21A to hscroll[0]. */
    if (m->ram[0xC183] & 0x02) {
        u16 mode = ga_read16(m, 0xFFC172);
        if (mode & 0x8000) {
            u16 idx = (u16)((mode & 0x00FC) >> 2);
            if (idx == 1 || idx == 9)
                ga_vblank_mode1_scrolls(m);         /* $C7C -> $3FEE; $C9C -> $4698 bra $3FEE */
            else if (idx == 3)
                ga_vblank_mode3(m);                 /* $C84 -> $13CC (stage) */
            else if (idx == 4)
                ga_vblank_mode4(m);                 /* $C88 -> $1980 (demo) */
            else if (idx == 8)
                ga_vblank_mode8(m);                 /* $C98 -> $5F0E (placar) */
            else if (idx == 14)
                ga_vblank_mode14(m);                /* $CB0 -> $4E40 jmp $203A */
            else if (idx == 7) {                    /* $C94 -> $289A (STAGE CLEAR) */
                ga_hud_vblank(m);                   /* $289A bsr $1DFE */
                ga_vblank_stage_scrolls(m);         /* $289E jmp $F56 */
            }
            m->vblank_mode_entry = idx <= 16 ? k_vblank_addrs[idx] : 0;
            m->vblank_mode_calls++;
            ga_write16(m, 0xFFC17A, (u16)(ga_read16(m, 0xFFC17A) + 1));
        }
    }

    m->ram[0xC183] = 0;          /* $C6E */
    m->vblank_flag = 0;
    m->frames++;
}
