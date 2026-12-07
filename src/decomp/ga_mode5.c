/* ga_mode5.c — mode 5 ($5276): interlude of the attraction (the text story
 * between the demos).
 * Each line cites the address of the original ROM (cartridge CRC32 E8182B90) and
 * the screen is checked frame by frame against the ROM by the screen oracle
 * (tools/oracle_modo.py + src/tools/modo_paridade.c).
 *
 * Flow: the demo ($1808) requests mode 5 in $183E. The input ($52D2) clears
 * the screen, raises the arts, unpacks the text map in $FF2000 and copies
 * the frame of the story chosen by $FE08; per frame the $537A "typewriter"
 * types the text (one column every 4 frames). Start returns to the title;
 * at the end of the time ($C180 = $12C) it requests the demo again (or
 * the title every 3 stories).
 */
#include "ga_boot.h"
#include "ga_nemesis.h"

/* $2E60: Nemesis at `pos` for the current VDP address (the caller issued
 * the command); also writes the code table at $C900 ($2F1C). */
static void m5_nemesis_vdp(GaMachine *m, u32 pos) {
    static u8 buf[0x10000];
    u32 used = 0, out, i;
    ga_nemesis_ram_table(m, pos);
    if (ga_nemesis_decode(m->rom + pos, m->rom_size - pos, buf, sizeof buf, &used) != 0)
        return;
    out = (u32)(((m->rom[pos] << 8) | m->rom[pos + 1]) & 0x7FFF) * 32u;
    for (i = 0; i < out; i += 2)
        ga_vdp_data(m, (u16)((buf[i] << 8) | buf[i + 1]));
}

/* $4FA0: clears the screen (VBlank disabled, hscroll, VSRAM, sprites, plane B). */
static void m5_clear(GaMachine *m) {
    u32 i;
    /* $4FA0 ori.w #$700,sr */
    ga_vdp_vblank_off(m);                         /* $4FA4 bsr $2C84 */
    ga_vdp_ctrl(m, 0x6C00);                       /* $4FA8 bsr $2B08: VRAM $AC00 */
    ga_vdp_ctrl(m, 0x0002);
    ga_vdp_data(m, 0);                            /* $2B12 move.l #0 */
    ga_vdp_data(m, 0);
    ga_vdp_ctrl(m, 0x4000);                       /* $4FAC bsr $2BB8: VSRAM */
    ga_vdp_ctrl(m, 0x0010);
    for (i = 0; i <= 0x28; i++)                   /* $2BBE moveq #$28 / dbra */
        ga_vdp_data(m, 0);
    ga_objects_clear(m);                          /* $4FB0 bsr $2B1E: jsr $B43C */
    for (i = 0; i < 0x140; i++)                   /* $2B24..$2B30 */
        ga_write16(m, 0xFFCB00 + i * 2, 0);
    ga_vdp_fill(m, 0x68000002u, 0x140, 0);        /* $2B34..$2B3E */
    ga_vdp_fill(m, 0x60000003u, 0x2000, 0);       /* $4FB4 bra $2B4C: plano B */
}

/* $9954: VRAM address d7 -> write command (A13-A0 | $4000, A15-A14). */
static u32 m5_vram_cmd(u16 d7) {
    u32 d6 = (u32)((d7 & 0xC000) >> 14);          /* $9954..$995A andi / rol.w #2 */
    u32 c = (u32)((d7 & 0x3FFF) | 0x4000);        /* $995C andi.l / $9962 bset #14 */
    return (c << 16) | d6;                        /* $9966 swap / $9968 or.w */
}

/* $537A: every 4 frames ($C17B & 3 == 0) write one column of text. The
 * script in $FE1A is: [0][lines-1][VRAM position (word)][pointer (long)]
 * ...; a non-null byte ends ($FE24 = -1). Each column is a list of
 * words terminated by a negative word; $FE22 advances 2 per column. */
static void m5_text_step(GaMachine *m) {
    u32 a0;
    if (m->ram[0xC17B] & 3)                       /* $537A..$5382 bne $539A */
        return;
    {
        u32 d0 = ga_read32(m, 0xFFFE24);          /* $5384 */
        if (d0 & 0x80000000u)                     /* $5388 bmi $53E8 */
            goto fim;
        if (d0 == 0) {                            /* $538C bne $53AC */
            a0 = ga_read32(m, 0xFFFE1A);          /* $538E */
            if (ga_read8(m, a0) != 0) {           /* $5392 tst.b (a0)+ / beq */
                ga_write32(m, 0xFFFE24, ~ga_read32(m, 0xFFFE24));   /* $5396 not.l */
                return;
            }
            a0++;
            m->ram[0xFE1E] = ga_read8(m, a0); a0 += 1;           /* $539C */
            ga_write16(m, 0xFFFE20, ga_read16(m, a0)); a0 += 2;  /* $53A0 */
            ga_write32(m, 0xFFFE24, ga_read32(m, a0)); a0 += 4;  /* $53A4 */
            ga_write32(m, 0xFFFE1A, a0);                         /* $53A8 */
        }
    }
    a0 = ga_read32(m, 0xFFFE24);                  /* $53AC */
    if (ga_read16(m, a0) & 0x8000)                /* $53B0 move.w (a0),d1 / bmi */
        goto fim;
    {
        u32 d7 = m5_vram_cmd((u16)(ga_read16(m, 0xFFFE20) +
                                   ga_read16(m, 0xFFFE22)));   /* $53B4..$53BC */
        int d0 = m->ram[0xFE1E];                  /* $53C0/$53C2 */
        for (; d0 >= 0; d0--) {                   /* $53CC..$53DA dbra */
            ga_vdp_ctrl(m, (u16)(d7 >> 16));
            ga_vdp_ctrl(m, (u16)d7);
            ga_vdp_data(m, ga_read16(m, a0));     /* $53D2 move.w (a0)+ */
            a0 += 2;
            d7 += 0x00800000u;                    /* $53C6/$53D8 add.l #$800000 */
        }
    }
    ga_write32(m, 0xFFFE24, a0);                  /* $53DE */
    ga_write16(m, 0xFFFE22, (u16)(ga_read16(m, 0xFFFE22) + 2));   /* $53E2 */
    return;
fim:
    ga_write16(m, 0xFFFE22, 0);                   /* $53E8 */
    ga_write32(m, 0xFFFE24, 0);                   /* $53EC */
}

/* $52D2: entrada do modo 5. */
static void m5_init(GaMachine *m) {
    u32 a2, d7, a6, pos;
    u16 d5, d6;

    m5_clear(m);                                  /* $52D2 bsr $4FA0 */
    ga_vdp_fill(m, 0x40000003u, 0x2000, 0);       /* $52D6 bsr $2B42: plano A */
    ga_vdp_hscroll_full(m);                       /* $52DA bsr $2CA2 */
    ga_vdp_ctrl(m, 0x4000);                       /* $52E4: VRAM $0000 */
    ga_vdp_ctrl(m, 0x0000);
    m5_nemesis_vdp(m, 0x30938);                   /* $52DE/$52EE jsr $2E60 */
    ga_vdp_ctrl(m, 0x6000);                       /* $52FA: VRAM $6000 */
    ga_vdp_ctrl(m, 0x0001);
    m5_nemesis_vdp(m, 0x7F852);                   /* $52F4/$5304 jsr $2E60 */
    pos = 0x3066A;                                /* $530A..$5318 bsr $3120 (base 0) */
    ga_plane_words_decode(m, &pos, 0x0000, &m->ram[0x2000], 0x1000);
    ga_write16(m, 0xFFC180, 0x012C);              /* $531C */
    ga_write32(m, 0xFFFE1A, 0);                   /* $5322..$532C: 4 longs */
    ga_write32(m, 0xFFFE1E, 0);
    ga_write32(m, 0xFFFE22, 0);
    ga_write32(m, 0xFFFE26, 0);
    a2 = 0x305ECu + (u32)m->ram[0xFE08] * 16u;    /* $532E..$533C */
    d7 = ga_read32(m, a2);                        /* $533E */
    d5 = ga_read16(m, a2 + 4);                    /* $5340 */
    d6 = ga_read16(m, a2 + 6);                    /* $5342 */
    ga_write32(m, 0xFFFE1A, ga_read32(m, a2 + 8));   /* $5344 */
    a6 = ga_read32(m, a2 + 12);                   /* $534A */
    ga_row_copy_words(m, d7,                      /* $534C bsr $2BE6 */
                      (a6 & 0xFFFFFF) >= 0xFF0000u ? &m->ram[a6 & 0xFFFF] : m->rom + (a6 & 0xFFFFFF),
                      (u32)d6 + 1u, (u32)d5 + 1u);
    ga_stage_sound_cmd(m, 0x89);                  /* $5350/$5352 jsr $345E */
    ga_vdp_ctrl(m, 0x8700);                       /* $5358: background color 0 */
    /* $5360 andi.w #$F8FF,sr */
    ga_vdp_vblank_on(m);                          /* $5364 bsr $2C7C */
    pos = 0x3090E;                                /* $5368/$536E bsr $2D8A */
    ga_queue_ram(m, &pos);
    ga_cram_lerp(m);                              /* $5372 jmp $2FBE */
}

void ga_mode_attract_interlude(GaMachine *m) {
    if (!(m->ram[0xC172] & 0x80)) {               /* $5276 bset #7,$C172 / beq $52D2 */
        m->ram[0xC172] |= 0x80;
        m5_init(m);
        return;
    }
    ga_wait_vblank(m);                            /* $527E bsr $CBC */
    if ((m->ram[0xC177] | m->ram[0xC179]) & 0x80) {   /* $5282..$528E: Start */
        ga_write16(m, 0xFFC170, 0x0004);          /* $52A4: title */
        ga_fade_to_black(m);                      /* $52AA jmp $3068 */
        return;
    }
    m5_text_step(m);                              /* $5292 bsr $537A */
    ga_write16(m, 0xFFC180, (u16)(ga_read16(m, 0xFFC180) - 1));   /* $5296 */
    if (ga_read16(m, 0xFFC180) == 0) {            /* $529A beq $52B0 */
        u16 d0 = 0x0010;                          /* $52B4: demo */
        ga_fade_to_black(m);                      /* $52B0 bsr $3068 */
        m->ram[0xFE08]++;                         /* $52B8 */
        if (m->ram[0xFE08] == 3) {                /* $52BC */
            m->ram[0xFE08] = 0;                   /* $52C4 */
            d0 = 0x0004;                          /* $52C8: title */
        }
        ga_write16(m, 0xFFC170, d0);              /* $52CC */
        return;
    }
    ga_objects_run(m);                            /* $529C jmp $B638 */
}
