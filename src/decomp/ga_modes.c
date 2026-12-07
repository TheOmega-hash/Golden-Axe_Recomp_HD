/* ga_modes.c — screens (modes from the $BB8 table) that were missing in the port: game over, score, ending, and THE DUEL. Each line cites the original ROM address (cartridge CRC32 E8182B90) and each screen is verified frame by frame against the ROM by the screen oracle (tools/oracle_modo.py + src/tools/modo_paridade.c).
 *
 * Pattern for all modes: `bset #7,$C172 / beq <init>` — the first call after the request ($C170 -> $C172 writes the mode WITHOUT bit 7) sets up the screen; the following ones run the frame. That's why there are no port-specific flags: the state lives in RAM, just like on the console.
 */
#include "ga_boot.h"
#include "ga_nemesis.h"

/* $2B1E: limpa os objetos ($B43C), zera a sombra da SAT ($CB00, 320 words) e
 * a SAT na VRAM ($A800, $140 bytes via $2B64). */
static void modes_sprites_clear(GaMachine *m) {
    u32 i;
    ga_objects_clear(m);                          /* $2B1E jsr $B43C */
    for (i = 0; i < 0x140; i++)                   /* $2B24..$2B30 */
        ga_write16(m, 0xFFCB00 + i * 2, 0);
    ga_vdp_fill(m, 0x68000002u, 0x140, 0);        /* $2B34..$2B3E bra $2B64 */
}

/* $2E60: Nemesis in `pos` for the current VDP address (the caller already
 * issued the command); also writes the code table in $C900 ($2F1C). */
static void modes_nemesis_vdp(GaMachine *m, u32 pos) {
    static u8 buf[0x10000];
    u32 used = 0, out, i;
    ga_nemesis_ram_table(m, pos);
    if (ga_nemesis_decode(m->rom + pos, m->rom_size - pos, buf, sizeof buf, &used) != 0)
        return;
    out = (u32)(((m->rom[pos] << 8) | m->rom[pos + 1]) & 0x7FFF) * 32u;
    for (i = 0; i < out; i += 2)
        ga_vdp_data(m, (u16)((buf[i] << 8) | buf[i + 1]));
}

/* $2BD4: RLE map ($3120, base d0) to $FF2000 and copy of (d6+1) x (d5+1)
 * words to VRAM starting from command d7 ($2BE6). */
static void modes_rle_to_plane(GaMachine *m, u32 src, u16 d0, u32 d7, u16 d5,
                               u16 d6) {
    u32 pos = src;
    ga_plane_words_decode(m, &pos, d0, &m->ram[0x2000], 0x1000);   /* $2BDE bsr $3120 */
    ga_row_copy_words(m, d7, &m->ram[0x2000], (u32)d6 + 1u, (u32)d5 + 1u);  /* $2BE6 */
}

/* ------------------------------------------------------------------ */
/* Mode 16 (index $40, input $BF8 -> $51C6): GAME OVER              */
/* ------------------------------------------------------------------ */
/* Requested by $219A when the last player runs out of continues. The $BB8 table
 * has 17 entries (the 17th, $BF8, is placed right after the 16 index entries). Shows
 * "GAME OVER" for $12C frames, flashing the palette, and requests mode 8 ($5A94). */
void ga_mode_game_over(GaMachine *m) {
    ga_wait_vblank(m);                            /* $51C6 bsr $CBC */
    if (!(m->ram[0xC172] & 0x80)) {               /* $51CA bset #7,$C172 / beq $5214 */
        u32 pos;
        m->ram[0xC172] |= 0x80;
        /* $5214 ori.w #$700,sr */
        ga_vdp_fill(m, 0x40000003u, 0x2000, 0);   /* $5218 bsr $2B42: plano A */
        modes_sprites_clear(m);                   /* $521C bsr $2B1E */
        ga_sound_reset(m);                        /* $5220 bsr $3332 */
        pos = 0x1778E;                            /* $5224/$522A bsr $2D6E */
        ga_queue_cram(m, &pos);
        pos = 0x1778E;                            /* $522E/$5234 bsr $2D8A */
        ga_queue_ram(m, &pos);
        ga_vdp_ctrl(m, 0x6800);                   /* $5238: VRAM $2800 */
        ga_vdp_ctrl(m, 0x0000);
        modes_nemesis_vdp(m, 0x177D0);         /* $5242/$5248 bsr $2E60 */
        modes_rle_to_plane(m, 0x17758, 0x2140, 0x46160003u, 3, 0x10);   /* $524C..$5260 */
        ga_write16(m, 0xFFC180, 0x012C);          /* $5264 */
        /* $526A andi.w #$F8FF,sr */
        ga_stage_sound_cmd(m, 0x88);              /* $526E/$5270 bra $345E */
        return;
    }
    /* $51D2 ori.w #$700,sr */
    ga_write16(m, 0xFFC180, (u16)(ga_read16(m, 0xFFC180) - 1));    /* $51D6 */
    if (ga_read16(m, 0xFFC180) == 0) {            /* $51DA beq $5202 */
        ga_wipe_start_color(m, 0x2009);           /* $5202/$5206 bsr $354E (d1 = $2009) */
        ga_write16(m, 0xFFC170, 0x0020);          /* $520A: modo 8 */
        ga_fade_to_black(m);                      /* $5210 bra $3068 */
        return;
    }
    {
        u8 d0 = m->ram[0xC17B];                   /* $51DC/$51DE */
        u16 d1 = d0;                              /* $51E2 */
        if ((d0 & 3) == 0)                        /* $51E4 andi.b #3 / beq $5200 */
            return;
        {
            u32 pos = 0x177A0u + (u32)((d1 & 0x0C) >> 2) * 12u;   /* $51EA..$51FA */
            ga_queue_cram(m, &pos);               /* $51FC bsr $2D6E */
        }
    }
}
