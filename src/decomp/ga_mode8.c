/* ga_mode8.c — mode 8 ($5A94): scoreboard/end-game statistics.
 *
 * Requested by GAME OVER ($520A: $C170 = $20). Displays "TOTAL SCORE" and the
 * player numbers (P2 also in 2-player mode, $C105 bit0), calculates the score
 * ($61F4: $FE74 / $FE76 + $12C), scrolls the leaderboard up by scrolling plane
 * A ($C218/$C21C in VSRAM during VBlank $5F0E), waits $2EE frames or a button
 * press, and returns to mode 0 (restart). 8 sub-states via table $5AB0,
 * index in $C320 (0,4,..,$1C).
 *
 * Each line cites the original ROM address (cartridge CRC32 E8182B90) and the
 * screen is checked frame-by-frame against the ROM by the screen oracle
 * (tools/oracle_modo.py + src/tools/modo_paridade.c). No port flags:
 * the state lives in RAM ($C320 sub-state, $C322 counter, $C326 letters).
 *
 * The `ori.w #$700,sr` / `andi.w #$F8FF,sr` from the ROM have no effect on the
 * port (the ISR only runs inside ga_wait_vblank) and are merely cited.
 */
#include "ga_boot.h"
#include "ga_nemesis.h"

/* ------------------------------------------------------------------ */
/* Generic helpers (faithful static copies of routines from other          */
/* files/addresses)                                                         */
/* ------------------------------------------------------------------ */

/* move.l d7,$C00004: comando de 32 bits na porta de controle. */
static void m8_ctrl32(GaMachine *m, u32 d7) {
    ga_vdp_ctrl(m, (u16)(d7 >> 16));
    ga_vdp_ctrl(m, (u16)d7);
}

/* $2E60: Nemesis in `pos` for the current VDP address (the caller already
 * issued the command); also writes the code table in $C900 ($2F1C). */
static void m8_nemesis_vdp(GaMachine *m, u32 pos) {
    static u8 buf[0x10000];
    u32 used = 0, out, i;
    ga_nemesis_ram_table(m, pos);
    if (ga_nemesis_decode(m->rom + pos, m->rom_size - pos, buf, sizeof buf, &used) != 0)
        return;
    out = (u32)(((m->rom[pos] << 8) | m->rom[pos + 1]) & 0x7FFF) * 32u;
    for (i = 0; i < out; i += 2)
        ga_vdp_data(m, (u16)((buf[i] << 8) | buf[i + 1]));
}

/* $2BD4: RLE map ($3120, base d0, a1 = $FF2000) and copy of (d6+1) x (d5+1)
 * words to VRAM starting from command d7 ($2BE6). */
static void m8_rle_to_plane(GaMachine *m, u32 src, u16 d0, u32 d7, u16 d5,
                            u16 d6) {
    u32 pos = src;
    ga_plane_words_decode(m, &pos, d0, &m->ram[0x2000], 0x1000);  /* $2BDE bsr $3120 */
    ga_row_copy_words(m, d7, &m->ram[0x2000], (u32)d6 + 1u, (u32)d5 + 1u);  /* $2BE6 */
}

/* $2D90: the $2D8A without the `bset #0,$C17C` — lists (offset, n-1, words...)
 * from a6 to $C000+offset. */
static void m8_queue_ram_nobset(GaMachine *m, u32 *pos) {
    u32 a6 = *pos, a1;
    u16 d0;
    a1 = 0xFFC000u + ga_read8(m, a6); a6++;       /* $2D94..$2D9A */
    d0 = ga_read8(m, a6); a6++;                   /* $2D9C */
    do {                                          /* $2D9E..$2DA0 dbra */
        ga_write16(m, a1, ga_read16(m, a6));
        a1 += 2; a6 += 2;
    } while (d0-- != 0);
    *pos = a6;
}

/* $2DA6: clears $C000..$C0FF (64 longs), enables palette request and falls to
 * $2DB8, which handles it IMMEDIATELY: bclr #0,$C17C and DMA from $C080 (now
 * cleared) to CRAM via $F400. */
static void m8_clear_palettes(GaMachine *m) {
    u32 i;
    for (i = 0; i < 0x40; i++)                    /* $2DA6..$2DAE */
        ga_write32(m, 0xFFC000u + i * 4u, 0);
    m->ram[0xC17C] |= 0x01;                       /* $2DB2 bset #0,$C17C */
    if (m->ram[0xC17C] & 0x01) {                  /* $2DB8 bclr #0,$C17C / beq */
        m->ram[0xC17C] &= (u8)~0x01;
        ga_vdp_dma_burst(m, 0x94009340u, 0x96E09540u, 0x977F, 0xC0000080u,
                         &m->ram[0xC080]);        /* $2DC0..$2DD6 jsr $F400 */
    }
}

/* $3808: scales d0 by difficulty $FE35 (0 = same, 1 = 75%, other = 60%):
 * mulu.w / divu.w #$64 (the move.w saves only the quotient). */
static u16 m8_scale(GaMachine *m, u16 d0) {
    u32 d1, prod, q;
    if (m->ram[0xFE35] == 0)                      /* $380A tst.b / beq */
        return d0;
    d1 = (m->ram[0xFE35] == 1) ? 0x4B : 0x3C;     /* $3810..$381A */
    prod = (u32)d0 * d1;                          /* $381C mulu.w d1,d0 */
    q = prod / 0x64u;                             /* $381E divu.w #$64,d0 */
    if (q > 0xFFFFu)                              /* estouro: d0 intacto */
        return (u16)prod;
    return (u16)q;
}

/* $37E6: fora do modo de 2 jogadores-duelo ($C104 bit1), aplica a escala
 * da dificuldade em $FE74 e $FE78. */
static void m8_difficulty(GaMachine *m) {
    if (m->ram[0xC104] & 0x02)                    /* $37E6 btst #1 / bne rts */
        return;
    ga_write16(m, 0xFFFE74, m8_scale(m, ga_read16(m, 0xFFFE74)));  /* $37EE..$37F6 */
    ga_write16(m, 0xFFFE78, m8_scale(m, ga_read16(m, 0xFFFE78)));  /* $37FA..$3802 */
}

/* $42D8 (character selection art, reused by the scoreboard): a6 palette
 * ($2D90), 3 portraits via DMA ($4330 -> $F410), Nemesis font $2F1FC in
 * VRAM $0000, two RLE maps on plane B and full-screen hscroll ($2CA2). */
static void m8_select_art(GaMachine *m, u32 a6) {
    u32 pos = a6;
    m8_queue_ram_nobset(m, &pos);                 /* $42D8 bsr $2D90 */
    ga_dma_f410(m, 0x60000001u, 0x4C548, 0x180);  /* $4330..$4340 */
    ga_dma_f410(m, 0x63000001u, 0x66326, 0x140);  /* $4344..$4354 */
    ga_dma_f410(m, 0x65800001u, 0x55ED2, 0x1F0);  /* $4358..$4368 */
    m8_ctrl32(m, 0x40000000u);                    /* $42E0: VRAM $0000 */
    m8_nemesis_vdp(m, 0x2F1FC);                   /* $42EA/$42F0 bsr $2E60 */
    m8_rle_to_plane(m, 0x2E89C, 0x6000, 0x64180003u, 0x0A, 0x07);  /* $42F4..$430C */
    m8_rle_to_plane(m, 0x2E8C8, 0x6000, 0x69800003u, 0x08, 0x1F);  /* $4310..$4328 */
    ga_vdp_hscroll_full(m);                       /* $432C bra $2CA2 */
}

/* ------------------------------------------------------------------ */
/* Auxiliares do modo 8                                                */
/* ------------------------------------------------------------------ */

/* abcd.b (X enters and exits). Operands here are always valid BCD. */
static u8 m8_abcd(u8 src, u8 dst, int *x) {
    u32 res = (u32)(src & 0x0F) + (dst & 0x0F) + (u32)*x;
    if (res > 9)
        res += 6;
    res += (u32)(src & 0xF0) + (dst & 0xF0);
    *x = res > 0x99;
    if (*x)
        res -= 0xA0;
    return (u8)res;
}

/* $61C4: binary (d0.w) to BCD (long): for each bit (ror.l #1, 28
 * times) sums in BCD, byte-by-byte with X ($44FC: ccr = 0), the power of 2
 * from table $2F0FE. Returns d0 = d1. */
static u32 m8_bcd(GaMachine *m, u32 d0) {
    u32 d1 = 0, a1 = 0x2F0FE;                     /* $61CA/$61CC */
    int d4, d3;
    d0 &= 0xFFFFu;                                /* $61C4 andi.l #$FFFF */
    for (d4 = 0; d4 <= 0x1B; d4++) {              /* $61D2 moveq #$1B / $61EC dbra */
        u32 c = d0 & 1u;
        d0 = (d0 >> 1) | (c << 31);               /* $61D4 ror.l #1,d0 */
        if (c) {                                  /* $61D6 bcc */
            u32 d2 = ga_read32(m, a1);            /* $61D8 */
            int x = 0;                            /* $61DC move.w #0,ccr */
            for (d3 = 0; d3 <= 3; d3++) {         /* $61DA moveq #3 / $61E6 dbra */
                u8 r = m8_abcd((u8)d2, (u8)d1, &x);              /* $61E0 abcd */
                d1 = (d1 & 0xFFFFFF00u) | r;
                d2 = (d2 >> 8) | (d2 << 24);      /* $61E2 ror.l #8,d2 */
                d1 = (d1 >> 8) | (d1 << 24);      /* $61E4 ror.l #8,d1 */
            }
        }
        a1 += 4;                                  /* $61EA */
    }
    return d1;                                    /* $61F0 move.l d1,d0 */
}

/* $63A4: d6+1 letters from a6 (bytes) with base $500 | d5 starting from
 * command d7 (d0 preserved by movem). */
static void m8_text(GaMachine *m, u32 d7, u32 a6, u16 d6, u16 d5) {
    /* $63A4 movem / $63A8 ori.w #$700,sr */
    m8_ctrl32(m, d7);                             /* $63AC */
    do {
        u16 d0 = (u16)(0x0500 | ga_read8(m, a6)); /* $63B2/$63B6 add.b (a6)+,d0 */
        a6++;
        d0 |= d5;                                 /* $63B8 or.w d5,d0 */
        ga_vdp_data(m, d0);                       /* $63BA */
    } while (d6-- != 0);                          /* $63C0 dbra d6 */
    /* $63C4 movem / $63C8 andi.w #$F8FF,sr */
}

/* $5F3A: 14 colors from $2EFB8+d0 to $C0C2 and $C042 (target and current),
 * color $EEE in $C04C/$C0CC and palette request. */
static void m8_palette(GaMachine *m, u16 d0) {
    u32 a1 = 0x2EFB8u + (u32)(s32)(s16)d0;        /* $5F3A/$5F40 adda.w */
    u32 a2 = 0xFFC0C2u, a3 = 0xFFC042u;           /* $5F42/$5F46 */
    int i;
    for (i = 0; i <= 0x0D; i++) {                 /* $5F4A moveq #$D / $5F52 dbra */
        u16 w = ga_read16(m, a1);
        ga_write16(m, a2, w); a2 += 2;            /* $5F4E move.w (a1),(a2)+ */
        ga_write16(m, a3, w); a3 += 2;            /* $5F50 move.w (a1)+,(a3)+ */
        a1 += 2;
    }
    ga_write16(m, 0xFFC04C, 0x0EEE);              /* $5F56 */
    ga_write16(m, 0xFFC0CC, 0x0EEE);              /* $5F5C */
    m->ram[0xC17C] |= 0x01;                       /* $5F62 bset #0,$C17C */
}

/* $5F6A: small "MMMC.D" number — thousand and hundred only if there is a
 * significant digit ($C324 bit0 marks), ten always, dot ($527), unit. */
static void m8_num_dot(GaMachine *m, u16 d0w, u32 d7, u16 d5) {
    u32 d0 = m8_bcd(m, d0w);                      /* $5F6A bsr $61C4 */
    u16 d1;
    m->ram[0xC324] &= (u8)~0x01;                  /* $5F6E bclr #0,$C324 */
    /* $5F74 ori.w #$700,sr */
    m8_ctrl32(m, d7);                             /* $5F78 */
    d1 = (u16)(d0 & 0xF000);                      /* $5F7E/$5F80 */
    if (d1) {                                     /* $5F84 beq */
        m->ram[0xC324] |= 0x01;                   /* $5F86 */
        d1 >>= 12;                                /* $5F8C/$5F8E lsr.w #6 x2 */
        ga_vdp_data(m, (u16)(d1 + 0x501 + d5));   /* $5F90..$5F96 */
    }
    d1 = (u16)(d0 & 0x0F00);                      /* $5F9C/$5F9E */
    if (d1 || (m->ram[0xC324] & 0x01)) {          /* $5FA2 bne / $5FA4 btst / beq */
        d1 >>= 8;                                 /* $5FAC */
        ga_vdp_data(m, (u16)(d1 + 0x501 + d5));   /* $5FAE..$5FB4 */
    }
    d1 = (u16)((d0 & 0x00F0) >> 4);               /* $5FBA..$5FC0 */
    ga_vdp_data(m, (u16)(d1 + 0x501 + d5));       /* $5FC2..$5FC8 */
    ga_vdp_data(m, (u16)(0x527 + d5));            /* $5FCE..$5FD4: o ponto */
    d1 = (u16)(d0 & 0x000F);                      /* $5FDA/$5FDC */
    ga_vdp_data(m, (u16)(d1 + 0x501 + d5));       /* $5FE0..$5FE6 */
    /* $5FEC andi.w #$F8FF,sr */
}

/* A large digit of 2 cells ($5FF2/$616A): top = $2E9CC[d1], bottom =
 * $2E9CC[d1 + $14] (d1 = digit * 2). */
static u16 m8_big_cell(GaMachine *m, u16 d1, u16 d5) {
    return (u16)(ga_read16(m, 0x2E9CCu + (u32)(s32)(s16)d1) + d5);   /* (a4,d1.w) + d5 */
}

/* $5FF2: large "MMMC.D" number (2 lines). Each digit scrolls up a line
 * (d7 - $800000), writes the top cell, scrolls down and writes the bottom one;
 * the skipped thousand does not move the column (stays blank). Dot $108 only
 * at the bottom. */
static void m8_num_big(GaMachine *m, u16 d0w, u32 d7, u16 d5) {
    u32 d0 = m8_bcd(m, d0w);                      /* $5FF2 bsr $61C4 */
    u16 d1;
    m->ram[0xC324] &= (u8)~0x01;                  /* $5FF6 bclr #0,$C324 */
    /* $5FFC lea $2E9CC,a4 / $6002 ori.w #$700,sr */
    d1 = (u16)(d0 & 0xF000);                      /* $6006/$6008 */
    if (d1) {                                     /* $600C beq $604E */
        m->ram[0xC324] |= 0x01;                   /* $600E */
        d1 >>= 12;                                /* $6014/$6016 */
        d1 = (u16)(d1 + d1);                      /* $6018 */
        d7 += 0xFF800000u;                        /* $6020 */
        m8_ctrl32(m, d7);                         /* $6026 */
        ga_vdp_data(m, m8_big_cell(m, d1, d5));   /* $601A..$602C */
        d1 = (u16)(d1 + 0x14);                    /* $6032 */
        d7 += 0x00800000u;                        /* $603C */
        m8_ctrl32(m, d7);                         /* $6042 */
        ga_vdp_data(m, m8_big_cell(m, d1, d5));   /* $6036..$6048 */
    }
    d1 = (u16)(d0 & 0x0F00);                      /* $604E/$6050 */
    if (d1 || (m->ram[0xC324] & 0x01)) {          /* $6054 bne / $6056 btst / beq $6096 */
        d1 >>= 8;                                 /* $605E */
        d1 = (u16)(d1 + d1);                      /* $6060 */
        d7 += 0xFF820000u;                        /* $6068 */
        m8_ctrl32(m, d7);                         /* $606E */
        ga_vdp_data(m, m8_big_cell(m, d1, d5));   /* $6062..$6074 */
        d1 = (u16)(d1 + 0x14);                    /* $607A */
        d7 += 0x00800000u;                        /* $6084 */
        m8_ctrl32(m, d7);                         /* $608A */
        ga_vdp_data(m, m8_big_cell(m, d1, d5));   /* $607E..$6090 */
    }
    d1 = (u16)((d0 & 0x00F0) >> 4);               /* $6096..$609C */
    d1 = (u16)(d1 + d1);                          /* $609E */
    d7 += 0xFF820000u;                            /* $60A6 */
    m8_ctrl32(m, d7);                             /* $60AC */
    ga_vdp_data(m, m8_big_cell(m, d1, d5));       /* $60A0..$60B2 */
    d1 = (u16)(d1 + 0x14);                        /* $60B8 */
    d7 += 0x00800000u;                            /* $60C2 */
    m8_ctrl32(m, d7);                             /* $60C8 */
    ga_vdp_data(m, m8_big_cell(m, d1, d5));       /* $60BC..$60CE */
    d7 += 0x00020000u;                            /* $60DA */
    m8_ctrl32(m, d7);                             /* $60E0 */
    ga_vdp_data(m, (u16)(0x108 + d5));            /* $60D4..$60E6: o ponto */
    d1 = (u16)(d0 & 0x000F);                      /* $60EC/$60EE */
    d1 = (u16)(d1 + d1);                          /* $60F2 */
    d7 += 0xFF820000u;                            /* $60FA */
    m8_ctrl32(m, d7);                             /* $6100 */
    ga_vdp_data(m, m8_big_cell(m, d1, d5));       /* $60F4..$6106 */
    d1 = (u16)(d1 + 0x14);                        /* $610C */
    d7 += 0x00800000u;                            /* $6116 */
    m8_ctrl32(m, d7);                             /* $611C */
    ga_vdp_data(m, m8_big_cell(m, d1, d5));       /* $6110..$6122 */
    /* $6128 andi.w #$F8FF,sr */
}

/* $612E: small 2-digit number; zero ten is skipped (the unit
 * falls into the 1st position). */
static void m8_num2(GaMachine *m, u16 d0w, u32 d7, u16 d5) {
    u32 d0 = m8_bcd(m, d0w);                      /* $612E bsr $61C4 */
    u16 d1;
    /* $6132 ori.w #$700,sr */
    m8_ctrl32(m, d7);                             /* $6136 */
    d1 = (u16)(d0 & 0x00F0);                      /* $613C/$613E */
    if (d1) {                                     /* $6142 beq */
        d1 >>= 4;                                 /* $6144 */
        ga_vdp_data(m, (u16)(d1 + 0x501 + d5));   /* $6146..$614C */
    }
    d1 = (u16)(d0 & 0x000F);                      /* $6152/$6154 */
    ga_vdp_data(m, (u16)(d1 + 0x501 + d5));       /* $6158..$615E */
    /* $6164 andi.w #$F8FF,sr */
}

/* $616A: 2 large digits in the map buffer in RAM (a2): top at (a2) and
 * 2(a2), bottom at $1C(a2) and $1E(a2) (14-word line). The d7 += $800000
 * from $61B4 is lost in the caller's movem. */
static void m8_big2_ram(GaMachine *m, u16 d0w, u16 d5, u32 a2) {
    u32 d0 = m8_bcd(m, d0w);                      /* $616A bsr $61C4 */
    u16 d1;
    /* $616E lea $2E9CC,a4 / $6174 ori.w #$700,sr */
    d1 = (u16)((d0 & 0x00F0) >> 4);               /* $6178..$617E */
    d1 = (u16)(d1 + d1);                          /* $6180 */
    ga_write16(m, a2, m8_big_cell(m, d1, d5));    /* $6182..$6188 */
    d1 = (u16)(d1 + 0x14);                        /* $618A */
    ga_write16(m, a2 + 0x1C, m8_big_cell(m, d1, d5));   /* $618E..$6194 */
    d1 = (u16)(d0 & 0x000F);                      /* $6198/$619A */
    d1 = (u16)(d1 + d1);                          /* $619E */
    ga_write16(m, a2 + 0x02, m8_big_cell(m, d1, d5));   /* $61A0..$61A6 */
    d1 = (u16)(d1 + 0x14);                        /* $61AA */
    ga_write16(m, a2 + 0x1E, m8_big_cell(m, d1, d5));   /* $61AE..$61BA */
    /* $61BE andi.w #$F8FF,sr */
}

/* $6380: classification count table according to game mode
 * ($C104 bit2 / bit1): $FE3C, $FE4C or $FE5C (bit1 wins). */
static u32 m8_rank_table(GaMachine *m) {
    u32 d0 = 0xFFFFFE3Cu;                         /* $6380 */
    if (m->ram[0xC104] & 0x04)                    /* $6386 btst #2 */
        d0 = 0xFFFFFE4Cu;                         /* $638E */
    if (m->ram[0xC104] & 0x02)                    /* $6394 btst #1 */
        d0 = 0xFFFFFE5Cu;                         /* $639C */
    return d0;
}

/* $6352: the 8 counts of the table ($6380) in large digits ($616A,
 * d5 = $6000) on the map at $FF2032, one every 2 lines ($38 bytes). */
static void m8_rank_counts(GaMachine *m) {
    u32 a1 = m8_rank_table(m), a2 = 0xFF2032u;    /* $6356..$635C */
    int d4;
    for (d4 = 0; d4 <= 7; d4++) {                 /* $6352 move.w #7,d4 / $637A dbra */
        u16 d0 = m->ram[a1 & 0xFFFF];             /* $6362 clr.l / $6364 move.b (a1)+ */
        a1++;
        m8_big2_ram(m, d0, 0x6000, a2);           /* $6366..$636E bsr $616A */
        a2 += 0x38;                               /* $6376 */
    }
}

/* $61F4: note = $FE74 / ($FE76 & $FF) + $12C in $C328 (P2: $FE78/$FE7A in
 * $C32A). divs.w: with overflow d0 remains intact; divisor 0 jumps to vector 5 ($20E: bra $20E, console freezes) — the port behaves as in the checksum. */
static int m8_rating(GaMachine *m, u16 num, u16 den, u16 *out) {
    s32 d0 = (s32)(u32)num;                       /* andi.l #$FFFF,d0 */
    s16 d1 = (s16)(den & 0xFF);                   /* andi.w #$FF,d1 */
    u16 lo = num;
    if (d1 == 0) {                                /* divs.w por zero: $20E */
        m->boot_halted = 1;
        return 0;
    }
    {
        s32 q = d0 / d1;                          /* divs.w d1,d0 */
        if (q >= -32768 && q <= 32767)
            lo = (u16)q;
    }
    *out = (u16)(lo + 0x12C);                     /* addi.w #$12C,d0 */
    return 1;
}

static void m8_ratings(GaMachine *m) {
    u16 v;
    if (!m8_rating(m, ga_read16(m, 0xFFFE74), ga_read16(m, 0xFFFE76), &v))   /* $61F4..$6206 */
        return;
    ga_write16(m, 0xFFC328, v);                   /* $6208/$620C */
    if (!(m->ram[0xC105] & 0x01))                 /* $6210 btst #0,$C105 / beq rts */
        return;
    if (!m8_rating(m, ga_read16(m, 0xFFFE78), ga_read16(m, 0xFFFE7A), &v))   /* $6218..$622A */
        return;
    ga_write16(m, 0xFFC32A, v);                   /* $622C/$6230 */
}

/* $631C: object of type $1F (draws only; $B7E8 = rts) in a0 with the art of
 * entry d2 from table $63CE (6 bytes: long $A, word 8), X = d0 ($1C),
 * Y = d1 ($18). Returns a0 + $80. */
static u32 m8_spawn(GaMachine *m, u32 a0, u16 d0, u16 d1, u8 d2) {
    u32 a1 = 0x63CEu + (u32)d2 * 6u;              /* $631C..$632A (d2 & $FF) * 6 */
    m->ram[a0 & 0xFFFF] = 0x1F;                   /* $632C */
    ga_write32(m, a0 + 0x0A, ga_read32(m, a1));   /* $6330 */
    ga_write16(m, a0 + 0x08, ga_read16(m, a1 + 4));   /* $6334 */
    ga_write16(m, a0 + 0x1C, d0);                 /* $6338 */
    ga_write16(m, a0 + 0x18, d1);                 /* $633C */
    ga_write16(m, a0 + 0x20, 0);                  /* $6340 */
    m->ram[(a0 + 0x17) & 0xFFFF] = 0;             /* $6346 */
    return a0 + 0x80;                             /* $634C */
}

/* $624E..$6266: finds the note band (BCD) in table $2EF1A (limit, index,
 * Y), adds 1 (up to 99) to the count a2+index and returns Y. */
static u16 m8_rank_of(GaMachine *m, u16 nota, u32 a2) {
    u32 d0 = m8_bcd(m, nota);                     /* bsr $61C4 */
    u32 a1 = 0x2EF1A;                             /* lea $2EF1A,a1 */
    u16 d1;
    for (;;) {
        u16 lim = ga_read16(m, a1); a1 += 2;      /* cmp.w (a1)+,d0 */
        if ((u16)d0 < lim)                        /* bcs */
            break;
        a1 += 4;                                  /* adda.w #4,a1 */
    }
    d1 = ga_read16(m, a1); a1 += 2;               /* move.w (a1)+,d1 */
    {
        u32 p = (a2 + (u32)(s32)(s16)d1) & 0xFFFF;
        if (m->ram[p] != 0x63)                    /* cmpi.b #$63,(a2,d1.w) */
            m->ram[p]++;                          /* addq.b #1 */
    }
    return ga_read16(m, a1);                      /* move.w (a1)+,d1 */
}

/* $6236: classification — counts each player's score range, creates the
 * objects (label $63CE[3/4] and portrait $63CE[$FE83/$FE93]) and redraws the
 * scoreboard ($2E8FA + $6352) on plane A. */
static void m8_rank(GaMachine *m) {
    u32 a0 = 0xFFD000u;                           /* $6236 */
    u32 a2 = m8_rank_table(m);                    /* $623A/$623E */
    u16 d1;
    d1 = m8_rank_of(m, ga_read16(m, 0xFFC328), a2);   /* $6240..$6266 */
    a0 = m8_spawn(m, a0, 0x00B0, d1, 3);          /* $6268..$6270 */
    a0 = m8_spawn(m, a0, 0x00A8, 0x0140, m->ram[0xFE83]);   /* $6274..$6280 */
    if (m->ram[0xC105] & 0x01) {                  /* $6284 btst #0,$C105 */
        d1 = m8_rank_of(m, ga_read16(m, 0xFFC32A), a2);   /* $628C..$62B2 */
        a0 = m8_spawn(m, a0, 0x0150, d1, 4);      /* $62B4..$62BC */
        a0 = m8_spawn(m, a0, 0x0158, 0x0140, m->ram[0xFE93]);   /* $62C0..$62CC */
    }
    /* $62D0 ori.w #$700,sr */
    {
        u32 i, pos = 0x2E8FA;                     /* $62D4 lea $2E8FA,a0 */
        for (i = 0; i <= 0x8B; i++)               /* $62E0..$62EC: zera $FF2000 */
            ga_write32(m, 0xFF2000u + i * 4u, 0);
        ga_plane_words_decode(m, &pos, 0x6000, &m->ram[0x2000], 0x1000);   /* $62F0..$62FE */
        m8_rank_counts(m);                        /* $6302 bsr $6352 */
        ga_row_copy_words(m, 0x48920003u, &m->ram[0x2000], 0x0D + 1, 0x12 + 1);   /* $6306..$6312 */
    }
    /* $6316 andi.w #$F8FF,sr */
}

/* $5E0A: next substate. */
static void m8_next(GaMachine *m) {
    ga_write16(m, 0xFFC320, (u16)(ga_read16(m, 0xFFC320) + 4));   /* $5E0A */
    ga_write16(m, 0xFFC326, 0);                                    /* $5E0E */
}

/* subq.w #1,$C322 / bcc: true when the counter WAS 0 (loan). */
static int m8_tick(GaMachine *m) {
    u16 v = ga_read16(m, 0xFFC322);
    ga_write16(m, 0xFFC322, (u16)(v - 1));
    return v == 0;
}

/* ------------------------------------------------------------------ */
/* Subestados ($5AB0)                                                  */
/* ------------------------------------------------------------------ */

/* 0 ($5AD0): "TOTAL SCORE" ($2EF4A, 11 letters) one letter every 3 tiles;
 * at the end, the small score ($5F6A) of $FE74 (P2: $FE78). */
static void m8_state0(GaMachine *m) {
    u16 c326;
    if (!m8_tick(m))                              /* $5AD0/$5AD4 bcc $5B1C */
        return;
    c326 = ga_read16(m, 0xFFC326);
    m8_text(m, 0x44840003u, 0x2EF4A, c326, 0x2000);   /* $5AD8..$5AE2 bsr $5AFA */
    if (m->ram[0xC105] & 0x01)                    /* $5AE4 */
        m8_text(m, 0x44A60003u, 0x2EF4A, c326, 0x4000);   /* $5AEC..$5AF6 */
    ga_write16(m, 0xFFC326, (u16)(ga_read16(m, 0xFFC326) + 1));   /* $5B08 */
    if (ga_read16(m, 0xFFC326) != 0x000B) {       /* $5B0C/$5B12 */
        ga_write16(m, 0xFFC322, 0x0002);          /* $5B16 */
        return;
    }
    ga_write16(m, 0xFFC322, 0x0032);              /* $5B1E */
    m8_num_dot(m, ga_read16(m, 0xFFFE74), 0x450A0003u, 0x2000);   /* $5B24..$5B32 */
    if (m->ram[0xC105] & 0x01)                    /* $5B36 */
        m8_num_dot(m, ga_read16(m, 0xFFFE78), 0x452C0003u, 0x4000);   /* $5B40..$5B4E */
    m8_next(m);                                   /* bra $5E0A */
}

/* 1 ($5B56): 2nd line ($2EF56, 11 letters; $2EF6A, 12, in the duel $C104
 * bit1) and the 2-digit number ($612E): $FE76 (duel: $FE2B + 1). */
static void m8_state1(GaMachine *m) {
    u16 c326, d0;
    u32 a6;
    if (!m8_tick(m))                              /* $5B56/$5B5A bcc $5BB2 */
        return;
    /* $5B80: a6/d0 conforme $C104 bit1 (d0 sobrevive ao $63A4) */
    if (m->ram[0xC104] & 0x02) { a6 = 0x2EF6A; d0 = 0x0C; }   /* $5B80/$5B86 */
    else                       { a6 = 0x2EF56; d0 = 0x0B; }   /* $5B90/$5B96 */
    c326 = ga_read16(m, 0xFFC326);                /* $5B98 */
    m8_text(m, 0x46040003u, a6, c326, 0x2000);    /* $5B5E..$5B68 */
    if (m->ram[0xC105] & 0x01)                    /* $5B6A */
        m8_text(m, 0x46260003u, a6, c326, 0x4000);    /* $5B72..$5B7C */
    ga_write16(m, 0xFFC326, (u16)(ga_read16(m, 0xFFC326) + 1));   /* $5BA0 */
    if (ga_read16(m, 0xFFC326) != d0) {           /* $5BA4 cmp.w $C326,d0 / beq */
        ga_write16(m, 0xFFC322, 0x0002);          /* $5BAC */
        return;
    }
    ga_write16(m, 0xFFC322, 0x0032);              /* $5BB4 */
    d0 = (u16)(m->ram[0xFE2B] + 1);               /* $5BBA..$5BC0 */
    if (!(m->ram[0xC104] & 0x02))                 /* $5BC2 btst #1 / bne */
        d0 = ga_read16(m, 0xFFFE76);              /* $5BCA */
    m8_num2(m, d0, 0x468E0003u, 0x2000);          /* $5BCE..$5BD8 */
    if (m->ram[0xC105] & 0x01)                    /* $5BDC */
        m8_num2(m, ga_read16(m, 0xFFFE7A), 0x46B00003u, 0x4000);   /* $5BE6..$5BF4 */
    m8_next(m);                                   /* bra $5E0A */
}

/* 2 ($5BFC): 3rd line ($2EF62, 8 letters), calculates the score ($61F4) and
 * displays it in large digits ($5FF2). */
static void m8_state2(GaMachine *m) {
    u16 c326;
    if (!m8_tick(m))                              /* $5BFC/$5C00 bcc $5C48 */
        return;
    c326 = ga_read16(m, 0xFFC326);                /* $5C2C */
    m8_text(m, 0x47840003u, 0x2EF62, c326, 0x2000);   /* $5C04..$5C0E bsr $5C26 */
    if (m->ram[0xC105] & 0x01)                    /* $5C10 */
        m8_text(m, 0x47AC0003u, 0x2EF62, c326, 0x4000);   /* $5C18..$5C22 */
    ga_write16(m, 0xFFC326, (u16)(ga_read16(m, 0xFFC326) + 1));   /* $5C34 */
    if (ga_read16(m, 0xFFC326) != 0x0008) {       /* $5C38/$5C3E */
        ga_write16(m, 0xFFC322, 0x0002);          /* $5C42 */
        return;
    }
    ga_write16(m, 0xFFC322, 0x0078);              /* $5C4A */
    m8_ratings(m);                                /* $5C50 bsr $61F4 */
    if (m->boot_halted)                           /* divs por zero ($20E) */
        return;
    m8_num_big(m, ga_read16(m, 0xFFC328), 0x48860003u, 0x2000);   /* $5C54..$5C62 */
    if (m->ram[0xC105] & 0x01)                    /* $5C66 */
        m8_num_big(m, ga_read16(m, 0xFFC32A), 0x48B00003u, 0x4000);   /* $5C70..$5C7E */
    m8_next(m);                                   /* bra $5E0A */
}

/* 3 ($5C86): every frame the plane A ($C218++, $C21C += 3) rises and redraws
 * the border ($2E8EE, 5x2) and, when $C218 >= $10, the count frame
 * ($2E8FA + $6352, 14x19) on the line that follows the scrolling. */
static void m8_state3(GaMachine *m) {
    u32 d7;
    u16 d1;
    if (!m8_tick(m))                              /* $5C86/$5C8A bcc $5D2E */
        return;
    ga_write16(m, 0xFFC322, 0);                   /* $5C8E */
    d7 = 0x571A0003u;                             /* $5C98 */
    d1 = (u16)(ga_read16(m, 0xFFC218) >> 1);      /* $5CA4/$5CA8 */
    for (;;) {                                    /* $5CAA sub.l d0,d7 / dbra d1 */
        d7 -= 0x00800000u;
        if (d1-- == 0) break;
    }
    /* $5CB8 ori.w #$700,sr */
    m8_rle_to_plane(m, 0x2E8EE, 0x6000, d7, 0x0001, 0x0004);   /* $5C92, $5CB0..$5CC0 */
    /* $5CC4 andi.w #$F8FF,sr */
    d7 = 0x58120003u;                             /* $5CCE */
    d1 = (u16)(ga_read16(m, 0xFFC218) >> 1);      /* $5CDA/$5CDE */
    for (;;) {                                    /* $5CE0 / dbra $5CE2 */
        d7 -= 0x00800000u;
        if (d1-- == 0) break;
    }
    if (ga_read16(m, 0xFFC218) >= 0x0010) {       /* $5CEE cmpi.w #$10 / bcs $5D1C */
        u32 pos = 0x2E8FA;                        /* $5CC8 lea $2E8FA,a0 */
        /* $5CF6 ori.w #$700,sr */
        ga_plane_words_decode(m, &pos, 0x6000, &m->ram[0x2000], 0x1000);   /* $5CFA..$5D08 */
        m8_rank_counts(m);                        /* $5D0C bsr $6352 */
        ga_row_copy_words(m, d7, &m->ram[0x2000], 0x0D + 1, 0x12 + 1);   /* $5D10/$5D14 bsr $2BE6 */
        /* $5D18 andi.w #$F8FF,sr */
    }
    ga_write16(m, 0xFFC218, (u16)(ga_read16(m, 0xFFC218) + 1));   /* $5D1C */
    ga_write16(m, 0xFFC21C, (u16)(ga_read16(m, 0xFFC21C) + 3));   /* $5D20 */
    if (ga_read16(m, 0xFFC218) == 0x003D)         /* $5D24/$5D2A */
        m8_next(m);
}

/* 5 ($5D3E): wait for $2EE frames or a button press (B/C/A/Start from any
 * controller); flash the palette every 4 frames ($5F3A). Secret: in 2
 * player mode with both notes in [$1C3,$1F3), P1 right takes the object
 * $D000 until X $144 or P2 left takes the $D100 until $BC -> swap the sound
 * bank ($340A, d7 of $B506) and play $FF. */
static void m8_state5(GaMachine *m) {
    u16 v = (u16)(ga_read16(m, 0xFFC322) - 1);    /* $5D3E subq.w #1,$C322 */
    int segredo = 0;
    ga_write16(m, 0xFFC322, v);
    if (v == 0) {                                 /* $5D42 bne $5D4A / bra $5E0A */
        m8_next(m);
        return;
    }
    if (m->ram[0xC176] & 0xF0) { m8_next(m); return; }   /* $5D4A..$5D52 */
    if (m->ram[0xC178] & 0xF0) { m8_next(m); return; }   /* $5D56..$5D5E */
    if ((m->ram[0xC105] & 0x01) &&                        /* $5D62 */
        ga_read16(m, 0xFFC328) >= 0x01C3 && ga_read16(m, 0xFFC328) < 0x01F3 &&   /* $5D6A..$5D78 */
        ga_read16(m, 0xFFC32A) >= 0x01C3 && ga_read16(m, 0xFFC32A) < 0x01F3) {   /* $5D7A..$5D88 */
        if (m->ram[0xC177] & 0x08) {                      /* $5D8A btst #3,$C177 */
            ga_write16(m, 0xFFD01C, (u16)(ga_read16(m, 0xFFD01C) + 2));   /* $5DC0 */
            if (ga_read16(m, 0xFFD01C) >= 0x0144)         /* $5DC4/$5DCA bcs $5D9E */
                segredo = 1;                              /* $5DCC bra $5DDA */
        } else if (m->ram[0xC179] & 0x04) {               /* $5D94 btst #2,$C179 */
            ga_write16(m, 0xFFD11C, (u16)(ga_read16(m, 0xFFD11C) - 2));   /* $5DCE */
            if (ga_read16(m, 0xFFD11C) < 0x00BC)          /* $5DD2/$5DD8 bcc $5D9E */
                segredo = 1;
        }
    }
    if (segredo) {
        ga_sound_load_driver(m, 0x1E0E8u, m->sat_link);   /* $5DDA bsr $340A (d7 = link do $B506) */
        ga_wait_vblank(m);                        /* $5DDE bsr $CBC */
        /* $5DE2 bsr $3458 (ccr = 1) / bcs $5DEC: exits on the 1st loop */
        ga_stage_sound_cmd(m, 0xFF);              /* $5DEC/$5DF0 */
        m8_next(m);                               /* bra $5E0A */
        return;
    }
    {                                             /* $5D9E */
        u16 c322 = ga_read16(m, 0xFFC322);
        if (c322 & 0x0003)                        /* $5DA2 andi.l #3 / bne rts */
            return;
        m8_palette(m, (u16)(((c322 & 0x001C) >> 2) * 0x1C));   /* $5DAA..$5DBA */
    }
}

/* 6 ($5DF8): $C322 = $5A, fade to black ($3068) and sound $E0. */
static void m8_state6(GaMachine *m) {
    ga_write16(m, 0xFFC322, 0x005A);              /* $5DF8 */
    ga_fade_to_black(m);                          /* $5DFE bsr $3068 */
    ga_stage_sound_cmd(m, 0xE0);                  /* $5E02/$5E06 */
    m8_next(m);                                   /* $5E0A */
}

/* 7 ($5E14): wait for $5A+1 frames and write $C172 = 0 directly (mode 0:
 * restart via $CCE, without passing through $C170). */
static void m8_state7(GaMachine *m) {
    if (!m8_tick(m))                              /* $5E14/$5E18 bcc $5E22 */
        return;
    ga_write16(m, 0xFFC172, 0x0000);              /* $5E1C */
}

/* ------------------------------------------------------------------ */
/* Init ($5E24) e entrada do modo ($5A94)                              */
/* ------------------------------------------------------------------ */
static void m8_init(GaMachine *m) {
    u32 pos;
    u16 d0;
    /* $5E24 ori.w #$700,sr */
    ga_vdp_vblank_off(m);                         /* $5E28 bsr $2C84 */
    ga_vdp_clear_screen(m);                       /* $5E2C bsr $D40 */
    m8_clear_palettes(m);                         /* $5E30 bsr $2DA6 */
    ga_vdp_ctrl(m, 0x8730);                       /* $5E34: R7 = $30 */
    ga_write16(m, 0xFFC320, 0);                   /* $5E3C */
    ga_write16(m, 0xFFC322, 0);                   /* $5E40 */
    ga_write16(m, 0xFFC326, 0);                   /* $5E44 */
    ga_write16(m, 0xFFC32C, 0);                   /* $5E48 */
    ga_write16(m, 0xFFC21A, 0);                   /* $5E4C */
    ga_write16(m, 0xFFC218, 0);                   /* $5E50 */
    ga_write16(m, 0xFFC21E, 0);                   /* $5E54 */
    ga_write16(m, 0xFFC21C, 0xFF49);              /* $5E58 */
    m8_difficulty(m);                             /* $5E5E bsr $37E6 */
    m8_select_art(m, 0x2F1DA);                    /* $5E62/$5E68 bsr $42D8 */
    m8_ctrl32(m, 0x60000002u);                    /* $5E6C: VRAM $A000 */
    ga_write16(m, 0xFFC110, 0x0500);              /* $5E76 */
    m8_nemesis_vdp(m, 0x7F852);                   /* $5E7C/$5E82 jsr $2E60 */
    pos = 0x2EF76;                                /* $5E88/$5E8E bsr $2D90 */
    m8_queue_ram_nobset(m, &pos);
    pos = 0x2F0BA;                                /* $5E92 */
    if (!(m->ram[0xC104] & 0x04)) {               /* $5E98 btst #2 / bne */
        pos = 0x2F0DC;                            /* $5EA0 */
        if (!(m->ram[0xC104] & 0x02))             /* $5EA6 btst #1 / bne */
            pos = 0x2F098;                        /* $5EAE */
    }
    ga_queue_ram(m, &pos);                        /* $5EB4 bsr $2D8A */
    m8_palette(m, 0);                             /* $5EB8/$5EBA bsr $5F3A */
    d0 = (u16)((m->ram[0xFE83] & 0xFF) << 1);     /* $5EC4..$5ECC */
    ga_write16(m, 0xFFC036, ga_read16(m, 0x2F16Au + d0));   /* $5ECE */
    ga_write16(m, 0xFFC03E, ga_read16(m, 0x2F16Au + d0));   /* $5ED4 */
    d0 = (u16)((m->ram[0xFE93] & 0xFF) << 1);     /* $5EDA..$5EE2 */
    ga_write16(m, 0xFFC056, ga_read16(m, 0x2F16Au + d0));   /* $5EE4 */
    ga_write16(m, 0xFFC05E, ga_read16(m, 0x2F16Au + d0));   /* $5EEA */
    ga_write16(m, 0xFFC04C, 0x0EEE);              /* $5EF0 */
    /* $5EF6 andi.w #$F8FF,sr */
    ga_vdp_vblank_on(m);                          /* $5EFA bsr $2C7C */
    ga_wait_vblank(m);                            /* $5EFE bsr $CBC */
    ga_cram_lerp(m);                              /* $5F02 bsr $2FBE */
    ga_stage_sound_cmd(m, 0x8D);                  /* $5F06/$5F0A bra $345E */
}

/* $5A94 (modo 8). */
void ga_mode_score(GaMachine *m) {
    u16 c320;
    if (!(m->ram[0xC172] & 0x80)) {               /* $5A94 bset #7,$C172 / beq $5E24 */
        m->ram[0xC172] |= 0x80;
        m8_init(m);
        return;
    }
    ga_wait_vblank(m);                            /* $5A9E bsr $CBC */
    ga_objects_run(m);                            /* $5AA2 bsr $B638 */
    c320 = ga_read16(m, 0xFFC320);                /* $5AA6 */
    switch (c320) {                               /* $5AAA jsr $5AB0(pc,d0.w) */
    case 0x00: m8_state0(m); break;               /* $5AB0 -> $5AD0 */
    case 0x04: m8_state1(m); break;               /* $5AB4 -> $5B56 */
    case 0x08: m8_state2(m); break;               /* $5AB8 -> $5BFC */
    case 0x0C: m8_state3(m); break;               /* $5ABC -> $5C86 */
    case 0x10: m8_rank(m);                        /* $5AC0 -> $5D30 bsr $6236 */
               ga_write16(m, 0xFFC322, 0x02EE);   /* $5D34 */
               m8_next(m); break;                 /* $5D3A bra $5E0A */
    case 0x14: m8_state5(m); break;               /* $5AC4 -> $5D3E */
    case 0x18: m8_state6(m); break;               /* $5AC8 -> $5DF8 */
    case 0x1C: m8_state7(m); break;               /* $5ACC -> $5E14 */
    default:   m->mode_unhandled |= 1u << 8; break;   /* index out of table */
    }
    /* $5AAE rts */
}

/* VBlank do modo ($5F0E, entrada $C98): VSRAM 0/1 = $C218/$C21C (planos
 * A/B) e hscroll[0] (VRAM $AC00) = $C21A/$C21E. */
void ga_vblank_mode8(GaMachine *m) {
    ga_vdp_ctrl(m, 0x4000);                       /* $5F14: VSRAM 0 */
    ga_vdp_ctrl(m, 0x0010);
    ga_vdp_data(m, ga_read16(m, 0xFFC218));       /* $5F1E */
    ga_vdp_data(m, ga_read16(m, 0xFFC21C));       /* $5F22 */
    ga_vdp_ctrl(m, 0x6C00);                       /* $5F26: VRAM $AC00 */
    ga_vdp_ctrl(m, 0x0002);
    ga_vdp_data(m, ga_read16(m, 0xFFC21A));       /* $5F30 */
    ga_vdp_data(m, ga_read16(m, 0xFFC21E));       /* $5F34 */
}
