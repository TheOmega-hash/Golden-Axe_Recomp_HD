/* ga_mode_duel.c — modes 13..15 ($49B2/$4B64/$4E46): THE DUEL
 * Each line cites the address of the original ROM (cartridge CRC32 E8182B90) and
 * the screen is checked frame by frame against the ROM by the screen oracle
 * (tools/oracle_modo.py + src/tools/modo_paridade.c). See ga_modes.c for the
 * standard (`bset #7,$C172 / beq <init>`) and the helpers.
 *
 * THE DUEL flow (title menu: $C104 bit1; selection requests mode 13 in
 * $4108):
 *   mode 13 ($49B2) — fight presentation: fight number ($FE2A + 1, BCD,
 *       on plane B), text 0 from table $3A1BC and the current player and
 *       opponent figures ($FE2B, script $13888) assembled in init; $12C
 *       frames or a button and requests mode 14 ($49DA).
 *   mode 14 ($4B64) — the fight: arena (scene $20/4 = 8), players from $12E0, the
 *       opponent comes from the spawner ($C27A = $3832E[$FE2B]); the clock ($FE72,
 *       BCD) is $4BD0 and the mode VBlank ($4E40 -> $203A) redraws the
 *       health bars. Ends ($4BB6) when someone falls and requests mode 15.
 *   mode 15 ($4E46) — result: on 1P victory sums points ($37C4),
 *       advances the opponent and goes directly back to mode 13 ($4F2E); on defeat (or
 *       after 12 opponents) shows the message and requests the scoreboard (mode 8)
 *       or the ending (mode 12, $C320).
 *
 * The `static` helper routines from other files were copied here (with
 * the ROM address), as per the script: the original does not change.
 */
#include "ga_boot.h"
#include "ga_nemesis.h"

/* ------------------------------------------------------------------ */
/* Helpers (faithful copies of ROM routines)                        */
/* ------------------------------------------------------------------ */

/* abcd / sbcd of a byte with X = 0 (`move.w #0,ccr` before): sums/subtracts
 * in BCD as the 68000 does for valid digits. */
static u8 duel_abcd(u8 dst, u8 src) {
    int lo = (dst & 0x0F) + (src & 0x0F);
    int hi = (dst >> 4) + (src >> 4);
    if (lo > 9) { lo -= 10; hi++; }
    if (hi > 9) hi -= 10;
    return (u8)((hi << 4) | (lo & 0x0F));
}

static u8 duel_sbcd(u8 dst, u8 src) {
    int lo = (dst & 0x0F) - (src & 0x0F);
    int hi = (dst >> 4) - (src >> 4);
    if (lo < 0) { lo += 10; hi--; }
    if (hi < 0) hi += 10;
    return (u8)((hi << 4) | (lo & 0x0F));
}

/* $3468: music command WITHOUT the $345E test — always writes to
 * $A01C05 and stores in $C126 (the Z80 bus is requested/released around). */
static void duel_sound_3468(GaMachine *m, u8 d7) {
    ga_write16(m, 0xA11100, 0x0100);              /* $3468 */
    ga_write8(m, 0xA01C05, d7);                   /* $347A */
    m->ram[0xC126] = d7;                          /* $3480 */
    ga_write16(m, 0xA11100, 0x0000);              /* $3484 */
    /* $348C andi.w #$F8FF,sr */
}

/* $2E60: Nemesis in `pos` for the current VDP address (the caller already
 * issued the command); also writes the code table in $C900 ($2F1C). */
static void duel_nemesis_vdp(GaMachine *m, u32 pos) {
    static u8 buf[0x10000];
    u32 used = 0, out, i;
    ga_nemesis_ram_table(m, pos);
    if (ga_nemesis_decode(m->rom + pos, m->rom_size - pos, buf, sizeof buf, &used) != 0)
        return;
    out = (u32)(((m->rom[pos] << 8) | m->rom[pos + 1]) & 0x7FFF) * 32u;
    for (i = 0; i < out; i += 2)
        ga_vdp_data(m, (u16)((buf[i] << 8) | buf[i + 1]));
}

/* $2E72: Nemesis with destination in RAM (a4, auto-increment). */
static void duel_nemesis_ram(GaMachine *m, u32 pos, u32 dst) {
    static u8 buf[0x10000];
    u32 used = 0, out, i;
    ga_nemesis_ram_table(m, pos);
    if (ga_nemesis_decode(m->rom + pos, m->rom_size - pos, buf, sizeof buf, &used) != 0)
        return;
    out = (u32)(((m->rom[pos] << 8) | m->rom[pos + 1]) & 0x7FFF) * 32u;
    for (i = 0; i < out; i++)
        ga_write8(m, dst + i, buf[i]);
}

/* $2D90: palette (a6 in ROM: offset, count-1, words) to $C000+off,
 * WITHOUT the `bset #0,$C17C` of $2D8A. */
static void duel_pal_c000(GaMachine *m, u32 a6) {
    u32 off = ga_read8(m, a6);                    /* $2D94 */
    u16 n = ga_read8(m, a6 + 1);                  /* $2D9C */
    a6 += 2;
    for (;;) {                                    /* $2D9E move.w (a6)+,(a1)+ / dbra */
        ga_write16(m, 0xFFC000u + off, ga_read16(m, a6));
        a6 += 2;
        off += 2;
        if (n == 0)
            break;
        n--;
    }
}

/* $50CA: zera o staging da CRAM ($C080, 32 longs), pede a paleta e espera o
 * VBlank (`bra $CBC`). */
static void duel_black_wait(GaMachine *m) {
    u32 i;
    for (i = 0; i < 0x20; i++)                    /* $50CA..$50D2 */
        ga_write32(m, 0xFFC080 + i * 4, 0);
    m->ram[0xC17C] |= 0x01;                       /* $50D6 */
    ga_wait_vblank(m);                            /* $50DC bra $CBC */
}

/* $2B1E: limpa os objetos ($B43C), zera a sombra da SAT ($CB00, 320 words) e
 * a SAT na VRAM ($A800, $140 bytes via $2B64). */
static void duel_sprites_clear(GaMachine *m) {
    u32 i;
    ga_objects_clear(m);                          /* $2B1E jsr $B43C */
    for (i = 0; i < 0x140; i++)                   /* $2B24..$2B30 */
        ga_write16(m, 0xFFCB00 + i * 2, 0);
    ga_vdp_fill(m, 0x68000002u, 0x140, 0);        /* $2B34..$2B3E bra $2B64 */
}

/* $4FA0: clears the screen (screen off, hscroll[0], VSRAM, sprites, plane B). */
static void duel_clear_screen(GaMachine *m) {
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
    duel_sprites_clear(m);                        /* $4FB0 bsr $2B1E */
    ga_vdp_fill(m, 0x60000003u, 0x2000, 0);       /* $4FB4 bra $2B4C: plano B */
}

/* $36F0: HUD font — fills plane A (VRAM $C000, $800 longs) with
 * $855E | (d1 & $6000) and writes the $55E block (VRAM $ABC0) via $3722/$2DDC
 * with the two longs of $3744: bit 1 -> nibble d1.b, bit 0 -> nibble d2 = 0. */
static void duel_font_setup(GaMachine *m, u16 d1) {
    u16 d2 = (u16)(d1 & 0x6000);                  /* $36F4/$36F6 */
    u16 d5 = (u16)(0x855E | d2);                  /* $36FC..$3706 */
    u32 i;
    int l, w, k;
    /* $36F0 ori.w #$700,sr */
    ga_vdp_ctrl(m, 0x4000);                       /* $3708: VRAM $C000 */
    ga_vdp_ctrl(m, 0x0003);
    for (i = 0; i <= 0x7FF; i++) {                /* $371C move.l d5,(a6) / dbra */
        ga_vdp_data(m, d5);
        ga_vdp_data(m, d5);
    }
    ga_vdp_ctrl(m, 0x6BC0);                       /* $3728: VRAM $ABC0 */
    ga_vdp_ctrl(m, 0x0002);
    for (l = 0; l < 2; l++) {                     /* $3738 moveq #1,d7 */
        u32 d3 = ga_read32(m, 0x3744u + (u32)l * 4u);   /* $2DE2 */
        for (w = 0; w < 8; w++) {                 /* $2DE4 moveq #7,d0 */
            u16 v = 0;                            /* $2DE8 */
            for (k = 0; k < 4; k++) {             /* $2DE6 moveq #3,d4 */
                u32 carry;
                v = (u16)((v << 4) | (v >> 12));  /* $2DEA rol.w #4 */
                carry = d3 >> 31;                 /* $2DEC rol.l #1 */
                d3 = (d3 << 1) | carry;
                v = (u16)(v | (carry ? (u8)d1 : 0));   /* $2DF0 or.b d1 / $2DF4 or.b d2 */
            }
            ga_vdp_data(m, v);                    /* $2DFA */
        }
    }
}

/* $3506: full-screen wipe — 14 passes (d1 = $D), 4 VBlanks each ($CBE
 * with d0 = 1); the rectangle grows by 2 every 2 and the table walks $10
 * backwards starting from $36E0. The $5970 wait of each only acts in mode $18. */
static void duel_wipe_full(GaMachine *m) {
    int d1, d7;
    u16 d3 = 0x0001, d4 = 0x000D;                 /* $3508/$350A */
    u32 a5 = 0x36E0;                              /* $350C */
    ga_write16(m, 0xFFC1B4, 0x0000);              /* $3512 */
    for (d1 = 0x0D; d1 >= 0; d1--) {              /* $3548 dbra d1,$3518 */
        ga_write32(m, 0xFFC1B6, a5);              /* $3518 */
        m->ram[0xC1B2] = (u8)d3;                  /* $351C */
        m->ram[0xC1B3] = (u8)d4;                  /* $3520 */
        if (!(m->ram[0xC11D] & 0x01))             /* $3526 btst #0,$C11D / bne */
            m->ram[0xC1B3] = (u8)(m->ram[0xC1B3] - 8);   /* $352E */
        for (d7 = 3; d7 >= 0; d7--) {             /* $3524/$353C dbra d7 */
            ga_wait_vblank_n(m, 1);               /* $3532 moveq #1,d0 / bsr $CBE */
            /* $3538 bsr $5970: only in mode $18 ($C172 = $8018) — nothing here */
        }
        a5 -= 0x10;                               /* $3540 */
        d3 = (u16)(d3 + 2);                       /* $3544 */
        d4 = (u16)(d4 + 2);                       /* $3546 */
        m->wipe_passes++;
    }
}

/* $4E2E: text d0 from table $3A1BC (longs) via $2E10 with d6 = 0: long =
 * command, bytes until $FF ($FE drops a line). */
static void duel_text(GaMachine *m, u16 d0) {
    u32 a6 = ga_read32(m, 0x3A1BCu + (u32)(s16)d0);   /* $4E2E/$4E34 */
    ga_emit_commands_base(m, &a6, 0);             /* $4E38 move.w #0,d6 / bra $2E10 */
}

/* $8628: a1 = animation table +$E [d0 (+$7C if flipped)]. */
static u32 duel_anim_entry(GaMachine *m, u32 a0, u16 *pd0) {
    u16 d0 = *pd0;
    u32 a1 = ga_read32(m, a0 + 0x0E);             /* $8628 */
    if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)      /* $862C btst #0,$44 */
        d0 = (u16)(d0 + ga_read16(m, a0 + 0x7C)); /* $8634 */
    *pd0 = d0;
    return ga_read32(m, a1 + (u32)(s32)(s16)d0);  /* $8638 */
}

/* $8642 (and $863E with the `clr.b $14` before): positions animation d0 in the
 * frame +$14. The frame index is `move.b $14,d0 / asl.w #2` — the high byte of d0
 * (after +$7C) enters the shift, as in the ROM. */
static void duel_anim_set(GaMachine *m, u32 a0, u16 d0) {
    u32 a1;
    ga_write16(m, a0 + 0x72, 0xFFFF);             /* $8642 */
    a1 = duel_anim_entry(m, a0, &d0);             /* $8648 bsr $8628 */
    d0 = (u16)((d0 & 0xFF00) | m->ram[(a0 + 0x14) & 0xFFFF]);   /* $864A */
    d0 = (u16)(d0 << 2);                          /* $864E asl.w #2 */
    m->ram[(a0 + 0x15) & 0xFFFF] = ga_read8(m, a1 + 3);         /* $8650 */
    m->ram[(a0 + 0x16) & 0xFFFF] = m->ram[(a0 + 0x15) & 0xFFFF]; /* $8656 */
    a1 = ga_read32(m, a1 + 4 + (u32)(s32)(s16)d0);              /* $865C */
    m->ram[(a0 + 0x05) & 0xFFFF] = ga_read8(m, a1);             /* $8660 */
    a1++;
    m->ram[(a0 + 0x71) & 0xFFFF] = ga_read8(m, a1);             /* $8664 */
    a1++;
    ga_write32(m, a0 + 0x0A, a1);                 /* $8668 */
}

static void duel_anim_reset(GaMachine *m, u32 a0, u16 d0) {
    m->ram[(a0 + 0x14) & 0xFFFF] = 0;             /* $863E clr.b $14 */
    duel_anim_set(m, a0, d0);
}

/* $B4EC: publishes frame +$14 of the +$E table script [+ $12 (+$7C)] without
 * advancing ($B4CA): passed the end -> returns to 0. */
static void duel_anim_publish(GaMachine *m, u32 a0) {
    u16 d0 = ga_read16(m, a0 + 0x12);             /* $B4EC */
    u32 a1;
    u8 f;
    if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)      /* $B4F0 */
        d0 = (u16)(d0 + ga_read16(m, a0 + 0x7C)); /* $B4F8 */
    a1 = ga_read32(m, ga_read32(m, a0 + 0x0E) + (u32)(s32)(s16)d0);   /* $B4FC/$B500 */
    f = m->ram[(a0 + 0x14) & 0xFFFF];             /* $B4CE */
    if (f >= ga_read8(m, a1)) {                   /* $B4D2 cmp.b (a1),d0 / bcs */
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;         /* $B4D6 */
        f = 0;
    }
    ga_write32(m, a0 + 0x0A, ga_read32(m, a1 + 2u + (u32)f * 4u));   /* $B4DE/$B4E0 */
}

/* $8460: arte do personagem d0 (tabela $8484, 12 bytes por personagem). */
static void duel_player_art(GaMachine *m, u32 a0, u8 d0) {
    u32 a6 = 0x8484u + (u32)d0 * 12u;             /* $8464 mulu / $8468 */
    ga_write32(m, a0 + 0x0E, ga_read32(m, a6));   /* $846C */
    ga_write32(m, a0 + 0x78, ga_read32(m, a6 + 4));   /* $8470 */
    ga_write32(m, a0 + 0x74, ga_read32(m, a6 + 8));   /* $8474 */
    ga_write16(m, a0 + 0x7C, 0x007C);             /* $8478 */
}

/* $84FA: floor height from scene table $FE2C ($8528): pairs (limit,
 * value); returns the value of the 1st pair with d0 < limit, else d0 itself.
 * d0 = X ($1C) - $80 (0 if borrowed) + $C210. */
static u16 duel_ground_lookup(GaMachine *m, u32 a0) {
    u16 x = ga_read16(m, a0 + 0x1C);              /* $84FA */
    u16 d0 = (u16)(x < 0x80 ? 0 : x - 0x80);      /* $84FE subi / bcc / moveq #0 */
    u32 a6;
    u16 d7;
    d0 = (u16)(d0 + ga_read16(m, 0xFFC210));      /* $8506 */
    a6 = ga_read32(m, 0x8528u + (u32)ga_read16(m, 0xFFFE2C) * 4u);   /* $850A..$8510 */
    d7 = ga_read16(m, a6);                        /* $8514 */
    a6 += 2;
    for (;;) {
        if (d0 < ga_read16(m, a6))                /* $8516 cmp.w (a6),d0 / bcs $8522 */
            return ga_read16(m, a6 + 2);          /* $8522/$8524 */
        a6 += 4;                                  /* $851A */
        if (d7 == 0)                              /* $851C dbra d7 */
            return d0;                            /* $8520 rts */
        d7--;
    }
}

/* $84A8: places the object on the floor. ATTENTION to the loop: the `moveq #0,d2`
 * of $84BA stays INSIDE it (the `bra $84AC` returns before the `add.w d2,d0`),
 * so only the 1st pass sums the caller's d2; subsequent passes sum 0. This is what
 * makes the duel player (X = $70, Y = $140 of scene 8) stop at X = $60 after
 * ONE retreat of $10. (The ga_stage_ground_snap of ga_stage.c sums d2 in all
 * passes — see the report.) */
static void duel_ground_snap(GaMachine *m, u32 a0, u16 d0, u16 d2, u16 d3) {
    ga_write16(m, a0 + 0x1C, d0);                 /* $84A8 */
    for (;;) {                                    /* $84AC movem.l d3,-(a7) */
        u16 d7, v;
        d0 = duel_ground_lookup(m, a0);           /* $84B0 bsr $84FA */
        d0 = (u16)(d0 + d2);                      /* $84B4 */
        ga_write16(m, a0 + 0x20, d0);             /* $84B6 */
        d2 = 0;                                   /* $84BA moveq #0,d2 */
        d7 = ga_stage_bfd6(m, a0, 0, -8, NULL, NULL, NULL);   /* $84BC moveq #$F8,d3 / bsr $BFD6 */
        /* $84C2 movem.l (a7)+,d3 */
        if (d7 == 0x8200 || d7 == 0x7E00) {       /* $84C6..$84D0 */
            ga_write16(m, a0 + 0x1C, (u16)(ga_read16(m, a0 + 0x1C) - 0x10));   /* $84D2 */
            continue;                             /* $84D8 bra $84AC */
        }
        v = (u16)(ga_read16(m, a0 + 0x20) - ga_read16(m, 0xFFC20C));   /* $84DA/$84DE */
        ga_write16(m, a0 + 0x24, d7);             /* $84E2 */
        v = (u16)(v + (u16)(d7 - 0x8000));        /* $84E6/$84EA */
        v = (u16)(v + 0x80);                      /* $84EC */
        ga_write16(m, a0 + 0x18, v);              /* $84F0 */
        if (v >= d3) {                            /* $84F4 cmp.w d3,d0 / bcc $84D2 */
            ga_write16(m, a0 + 0x1C, (u16)(ga_read16(m, a0 + 0x1C) - 0x10));
            continue;
        }
        return;                                   /* $84F8 */
    }
}

/* $85B4: animation 0 from frame 0 (+$16 = 1 and the step of $85BE). */
static void duel_anim_start(GaMachine *m, u32 a0) {
    u16 d0 = 0;
    u32 a1;
    m->ram[(a0 + 0x14) & 0xFFFF] = 0;             /* $85B4 */
    m->ram[(a0 + 0x16) & 0xFFFF] = 1;             /* $85B8 */
    a1 = duel_anim_entry(m, a0, &d0);             /* $85BE/$85C2 bsr $8628 */
    m->ram[(a0 + 0x16) & 0xFFFF]--;               /* $85C6 subq.b #1,$16 */
    if (m->ram[(a0 + 0x16) & 0xFFFF] == 0) {      /* $85CA bne */
        m->ram[(a0 + 0x16) & 0xFFFF] = ga_read8(m, a1 + 3);   /* $85CC */
        m->ram[(a0 + 0x14) & 0xFFFF]++;           /* $85D2 */
    }
    if (m->ram[(a0 + 0x14) & 0xFFFF] >= ga_read8(m, a1 + 2))  /* $85D8/$85DC bcs */
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;         /* $85E2 */
    a1 = ga_read32(m, a1 + 4 + (u32)m->ram[(a0 + 0x14) & 0xFFFF] * 4u);   /* $85E8..$85EE */
    a1++;                                         /* $85F2 */
    m->ram[(a0 + 0x71) & 0xFFFF] = ga_read8(m, a1);   /* $85F4 */
    a1++;
    ga_write32(m, a0 + 0x0A, a1);                 /* $85F8 */
}

/* $12E0: creates active players ($C105 bit1 = P1 in $D000, bit4 = P2 in
 * $D080) in state d1 and runs one frame of the engine ($B662). Faithful copy of
 * ga_stage_spawn_players of ga_stage.c, but with the $84A8 faithful (above). */
static void duel_spawn_players(GaMachine *m, u8 d1) {
    int p;
    for (p = 0; p < 2; p++) {
        u32 a0 = p ? 0xFFD080u : 0xFFD000u;
        if (!(m->ram[0xC105] & (p ? 0x10 : 0x02)))    /* $12E0 / $1342 btst */
            continue;
        duel_player_art(m, a0, m->ram[p ? 0xFE93 : 0xFE83]);   /* $12EE..$12F4 bsr $8460 */
        ga_write16(m, a0 + 0x7C, 0x007C);         /* $12F8 */
        m->ram[(a0 + 0x42) & 0xFFFF] = d1;        /* $12FE */
        ga_write32(m, a0 + 0x6C, 0x000399ACu);    /* $1304 */
        m->ram[a0 & 0xFFFF] = 8;                  /* $130C: tipo 8 */
        ga_write16(m, a0 + 0x08, p ? 0x05D0 : 0x05A0);   /* $1310 */
        duel_ground_snap(m, a0, ga_read16(m, a0 + 0x1C),
                         ga_read16(m, a0 + 0x18), 0x0168);   /* $1316..$1322 jsr $84A8 */
        ga_write16(m, a0 + 0x5A, ga_read16(m, a0 + 0x18));   /* $1328 */
        ga_write16(m, a0 + 0x5A, (u16)(ga_read16(m, a0 + 0x5A) - 0x80));   /* $132E */
        duel_anim_start(m, a0);                   /* $1334..$133A jsr $85B4 (d0 = 0) */
    }
    /* $139E jsr $872C: rts */
    ga_stage_objects_run(m);                      /* $13A4 jmp $B662 */
}

/* $4B40: player figure of the presentation (a2 = register $FE7C/$FE8C). */
static void duel_player_figure(GaMachine *m, u32 a0, u32 a2) {
    u8 ch = m->ram[(a2 + 7) & 0xFFFF];
    u16 d0;
    m->ram[a0 & 0xFFFF] |= 0x80;                  /* $4B40 bset #7,(a0) */
    duel_player_art(m, a0, ch);                   /* $4B44..$4B4A bsr $8460 */
    ga_write16(m, a0 + 0x18, 0x0128);             /* $4B4E */
    d0 = 0x54;                                    /* $4B54 */
    if (ch == 2)                                  /* $4B56 cmpi.b #2,$7(a2) */
        d0 = 0x34;                                /* $4B5E */
    duel_anim_reset(m, a0, d0);                   /* $4B60 bra $863E */
}

/* $50B4: registro de 14 bytes da tabela $50E0 + d1: +$7C, +$E, +$78, +$74. */
static void duel_enemy_art(GaMachine *m, u32 a0, u16 d1) {
    u32 a3 = 0x50E0u + (u32)(s32)(s16)d1;         /* $50B4 lea $50E0(pc,d1.w) */
    ga_write16(m, a0 + 0x7C, ga_read16(m, a3));   /* $50B8 */
    ga_write32(m, a0 + 0x0E, ga_read32(m, a3 + 2));   /* $50BC */
    ga_write32(m, a0 + 0x78, ga_read32(m, a3 + 6));   /* $50C0 */
    ga_write32(m, a0 + 0x74, ga_read32(m, a3 + 10));  /* $50C4 */
}

/* $9954: VRAM address d7 -> write command (A13-A0 | $4000, A15-A14). */
static u32 duel_vram_cmd(u16 d7) {
    u32 d6 = (u32)((d7 & 0xC000) >> 14);          /* $9954..$995A andi / rol.w #2 */
    u32 c = (u32)((d7 & 0x3FFF) | 0x4000);        /* $995C andi.l / $9962 bset #14 */
    return (c << 16) | d6;                        /* $9966 swap / $9968 or.w */
}

/* $4FC4: opponent of the presentation (1P) — script $13888[$FE2B]: 2 bytes of
 * palette ($1373E -> $2D90), pairs (VRAM, Nemesis art $13758) up to 0 and the
 * figures in $D100.. up to the word 0. d0 arrives with 0 (the $863E of $4B40). */
static void duel_enemy_preview(GaMachine *m) {
    u16 d0 = (u16)(m->ram[0xFE2B] << 2);          /* $4FC4/$4FC8 asl.w #2 */
    u32 a5 = ga_read32(m, 0x13888u + d0);         /* $4FCA/$4FD0 */
    u32 a0;
    int d7;
    for (d7 = 1; d7 >= 0; d7--) {                 /* $4FD4 moveq #1,d7 / $4FE6 dbra */
        u8 b = ga_read8(m, a5++);                 /* $4FD8 move.b (a5)+,d0 */
        if (b)                                    /* $4FDA beq */
            duel_pal_c000(m, ga_read32(m, 0x389E8u + (u32)b * 4u));   /* $1373E + $2D90 */
    }
    for (;;) {                                    /* $4FEA */
        u16 w = ga_read16(m, a5);
        u32 cmd;
        a5 += 2;
        if (w == 0)                               /* $4FEC beq $5010 */
            break;
        cmd = duel_vram_cmd(w);                   /* $4FEE bsr $9954 */
        ga_vdp_ctrl(m, (u16)(cmd >> 16));         /* $4FF2 */
        ga_vdp_ctrl(m, (u16)cmd);
        d0 = ga_read16(m, a5);                    /* $4FF8 */
        a5 += 2;
        duel_nemesis_vdp(m, ga_read32(m, 0x13758u + (u32)(s32)(s16)d0));  /* $1374C + $2E60 */
    }
    m->ram[0xC17B] &= (u8)~0x01;                  /* $5010 bclr #0,$C17B */
    a0 = 0xFFD100;                                /* $5016 */
    for (;;) {                                    /* $501A */
        u16 d7w = ga_read16(m, a5);
        a5 += 2;
        if (d7w == 0)                             /* $501C beq $507E */
            return;
        if (d7w & 0x0200) {                       /* $5026 btst #9,d7 / bne $5080 */
            u32 a4 = a0 - 0x80;                   /* $5080/$5082 */
            ga_write32(m, a0 + 0x0A, ga_read32(m, a4 + 0x0A));   /* $5086 */
            m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01; /* $508C */
            m->ram[a0 & 0xFFFF] |= 0x80;          /* $5092 */
            m->ram[(a0 + 0x14) & 0xFFFF] = (u8)d7w;   /* $5096 */
            m->ram[(a0 + 0x17) & 0xFFFF] = (u8)((d7w >> 8) & 0x60);   /* $509A..$50A2 */
            ga_write16(m, a0 + 0x08, ga_read16(m, a5)); a5 += 2;   /* $50A6 */
            ga_write16(m, a0 + 0x1C, ga_read16(m, a5)); a5 += 2;   /* $50AA */
            ga_write16(m, a0 + 0x18, ga_read16(m, a5)); a5 += 2;   /* $50AE */
        } else {
            u16 d1;
            m->ram[a0 & 0xFFFF] |= 0x80;          /* $502C */
            m->ram[(a0 + 0x14) & 0xFFFF] = (u8)d7w;   /* $5030 */
            m->ram[(a0 + 0x17) & 0xFFFF] = (u8)((d7w >> 8) & 0x60);   /* $5034..$503C */
            ga_write16(m, a0 + 0x08, ga_read16(m, a5)); a5 += 2;   /* $5040 */
            ga_write16(m, a0 + 0x1C, ga_read16(m, a5)); a5 += 2;   /* $5044 */
            ga_write16(m, a0 + 0x18, ga_read16(m, a5)); a5 += 2;   /* $5048 */
            d0 = ga_read16(m, a5);                /* $504C */
            ga_write16(m, a0 + 0x12, d0); a5 += 2;                 /* $504E */
            m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;             /* $5052 */
            if (ga_read16(m, a0 + 0x1C) >= 0x0120)                 /* $5058 cmpi / bcs */
                m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;              /* $5060 */
            d1 = ga_read16(m, a5); a5 += 2;       /* $5066 */
            duel_enemy_art(m, a0, d1);            /* $5068 bsr $50B4 */
            if (d7w & 0x0100)                     /* $506C btst #8,d7 */
                duel_anim_set(m, a0, d0);         /* $5070 bne $8642 */
            else
                duel_anim_publish(m, a0);         /* $5074 bra $B4EC */
        }
        a0 += 0x80;                               /* $5078 lea $80(a0),a0 / bra $501A */
    }
}

/* $2BE6 with the font in ROM: d6+1 words per line, d5+1 lines. */
static void duel_rom_rows(GaMachine *m, u32 d7, u32 src, int d6, int d5) {
    int r, c;
    for (r = 0; r <= d5; r++) {
        ga_vdp_ctrl(m, (u16)(d7 >> 16));          /* $2BF2 */
        ga_vdp_ctrl(m, (u16)d7);
        for (c = 0; c <= d6; c++) {               /* $2BFA dbra d2 */
            ga_vdp_data(m, ga_read16(m, src));
            src += 2;
        }
        d7 += 0x800000u;                          /* $2C00 */
    }
}

/* $1FF0: 2x2 icon of the character (table $1740E, index +7 of the register). */
static void duel_icon(GaMachine *m, u32 a0, u32 d7) {
    u32 a6 = 0x1740Eu + (u32)m->ram[(a0 + 7) & 0xFFFF] * 8u;   /* $1FF0..$1FFE */
    duel_rom_rows(m, d7, a6, 1, 1);               /* $2000..$2004 jmp $2BE6 */
}

/* $2068: d0 = high nibble of +2 (+1 when the low nibble is not 0). */
static u16 duel_life_index(GaMachine *m, u32 a0) {
    u16 d0 = m->ram[(a0 + 2) & 0xFFFF];           /* $2068..$206A */
    u16 d1 = (u16)(d0 & 0x0F);                    /* $206E/$2076 */
    d0 = (u16)((d0 & 0xF0) >> 4);                 /* $2070/$2074 */
    if (d1 != 0)
        d0++;                                     /* $207C */
    return d0;
}

/* $2096: d6+1 cells of 3 words from table $20B6 (bytes in a6). */
static void duel_bar_cells(GaMachine *m, u32 d7, u32 a6, int d6) {
    int i;
    ga_vdp_ctrl(m, (u16)(d7 >> 16));              /* $2096 */
    ga_vdp_ctrl(m, (u16)d7);
    for (i = 0; i <= d6; i++) {                   /* $20B0 dbra d6 */
        u32 a5 = 0x20B6u + ga_read8(m, a6++);     /* $209E/$20A0 */
        ga_vdp_data(m, ga_read16(m, a5));         /* $20A4 move.l (a5)+ */
        ga_vdp_data(m, ga_read16(m, a5 + 2));
        ga_vdp_data(m, ga_read16(m, a5 + 4));     /* $20AA move.w (a5) */
    }
}

/* $B5CE: emits the cells of the object (frame in +$A) in the shadow of the SAT a
 * starting from cursor $C184; writes +$4/+$5 with the header bytes of the frame.
 * Faithful copy of obj_emit_cells from ga_objects.c (including the trail
 * oam_slot_* from --dump-sprites). */
static void duel_emit_cells(GaMachine *m, u32 a0) {
    s16 d2 = (s16)ga_read16(m, a0 + 0x18);        /* $B5CE */
    s16 d3 = (s16)ga_read16(m, a0 + 0x1C);        /* $B5D2 */
    u32 d1 = ga_read32(m, a0 + 0x0A);             /* $B5D6 */
    u32 a1, a2, first;
    u16 cells;
    u8 d7;
    u32 slot = (a0 - 0xFFD000u) >> 7;
    if (d1 == 0)                                  /* $B5DA beq $B636 */
        return;
    a1 = d1;                                      /* $B5DE */
    cells = ga_read8(m, a1); a1 += 1;             /* $B5E2 */
    m->ram[(a0 + 0x04) & 0xFFFF] = ga_read8(m, a1); a1 += 1;   /* $B5E4 */
    m->ram[(a0 + 0x05) & 0xFFFF] = ga_read8(m, a1); a1 += 1;   /* $B5E8 */
    a2 = 0xFF0000u + ga_read16(m, 0xFFC184);      /* $B5EC movea.w */
    first = (a2 - 0xFFCB00u) >> 3;
    d7 = m->sat_link;
    do {
        s32 d0 = (s16)(s8)ga_read8(m, a1); a1 += 1;            /* $B5F0/$B5F2 */
        ga_write16(m, a2, (u16)(d0 + d2)); a2 += 2;            /* $B5F4/$B5F6 */
        m->ram[a2 & 0xFFFF] = ga_read8(m, a1); a1 += 1;        /* $B5F8 */
        a2 += 1;
        m->ram[a2 & 0xFFFF] = d7; a2 += 1;                     /* $B5FA */
        d7 = (u8)((d7 + 1) & 0x7F);                            /* $B5FC/$B5FE */
        {
            u8 lo = ga_read8(m, a1); a1 += 1;                  /* $B602 */
            u8 hi = ga_read8(m, a1); a1 += 1;                  /* $B604 */
            u16 sum = (u16)(hi + m->ram[(a0 + 0x09) & 0xFFFF]);/* $B606 add.b */
            u8 x = (sum > 0xFF) ? 1 : 0;
            m->ram[a2 & 0xFFFF] = (u8)((lo + m->ram[(a0 + 0x08) & 0xFFFF] + x) |
                                       m->ram[(a0 + 0x17) & 0xFFFF]);   /* $B60E..$B618 */
            m->ram[(a2 + 1) & 0xFFFF] = (u8)sum;               /* $B60A */
            a2 += 2;                                           /* $B61A */
        }
        {
            s32 d0 = (s16)(s8)ga_read8(m, a1); a1 += 1;        /* $B61C/$B61E */
            d0 = (d0 + d3) & 0x1FF;                            /* $B620/$B622 */
            if (d0 == 0)
                d0 = 1;                                        /* $B626..$B62A */
            ga_write16(m, a2, (u16)d0); a2 += 2;               /* $B62C */
        }
    } while (cells-- != 0);                       /* dbra d1 */
    m->sat_link = d7;
    ga_write16(m, 0xFFC184, (u16)a2);             /* $B632 */
    if (slot < 64) {
        u32 last = (a2 - 0xFFCB00u) >> 3;
        m->oam_slot_first[slot] = (u8)(first > 0xFFu ? 0xFFu : first);
        m->oam_slot_count[slot] =
            (u8)((last > first && last <= 0xFFu) ? last - first : 0);
    }
}

/* $B506: priority list in $FF6000 (256 buckets of $20 bytes, byte 0 =
 * count) for visible objects and back-to-front emission ($B5CE);
 * closes with 2 zeroed longs. Faithful copy of obj_build_list from ga_objects.c. */
static void duel_build_list(GaMachine *m) {
    u32 i;
    int pass;
    for (i = 0; i < 0x100; i++)                   /* $B506..$B516 */
        m->ram[(0x6000 + i * 0x20) & 0xFFFF] = 0;
    for (i = 0; i < 64; i++) {
        m->oam_slot_first[i] = 0xFF; m->oam_frame = m->frames;
        m->oam_slot_count[i] = 0;
    }
    for (i = 0; i < 64; i++) {                    /* $B52C..$B57E */
        u32 a0 = 0xFFD000 + i * 0x80;
        s16 d3, d4;
        u32 bucket, cnt;
        if (!m->ram[a0 & 0xFFFF])                 /* $B52C tst.b (a0) */
            continue;
        if (m->ram[(a0 + 0x02) & 0xFFFF] & 0x80)  /* $B530 btst #7,$2(a0) */
            continue;
        d3 = (s16)(ga_read16(m, a0 + 0x18) - 0x70);   /* $B538..$B546 */
        if ((u16)d3 > 0x130)
            continue;
        d4 = (s16)(ga_read16(m, a0 + 0x1C) - 0x20);   /* $B548..$B55C */
        if ((u16)d4 >= 0x1E0 || (u16)d4 < 0x20)
            continue;
        bucket = 0x6000u + (((u32)ga_read16(m, a0 + 0x20) & 0x1FEu) << 4);   /* $B55E..$B568 */
        cnt = m->ram[bucket & 0xFFFF];            /* $B56E */
        m->ram[(bucket + 1 + cnt) & 0xFFFF] = (u8)i;   /* $B570/$B574 */
        m->ram[bucket & 0xFFFF] = (u8)(cnt + 1);  /* $B576 */
    }
    m->sat_link = 1;                              /* $B58C moveq #1,d7 */
    for (pass = 0; pass < 256; pass++) {          /* $B58E..$B5BC */
        u32 bucket = 0x6000u + (u32)(255 - pass) * 0x20u;
        u32 cnt = m->ram[bucket & 0xFFFF];
        u32 k;
        if (!cnt)                                 /* $B594 */
            continue;
        cnt--;                                    /* $B59C */
        if (cnt >= 0x20)                          /* $B59E..$B5A4 */
            cnt = 0x1F;
        for (k = 0; k <= cnt; k++) {              /* $B5A6..$B5B4 */
            u32 obj = m->ram[(bucket + 1 + k) & 0xFFFF];
            duel_emit_cells(m, 0xFFD000 + obj * 0x80);
        }
    }
    {
        u32 cur = 0xFF0000u + ga_read16(m, 0xFFC184);   /* $B5C0 movea.w */
        ga_write32(m, cur, 0);                    /* $B5C4 */
        ga_write32(m, cur + 4, 0);                /* $B5C6 */
        ga_write16(m, 0xFFC184, (u16)(cur + 8));  /* $B5C8 */
    }
}

/* $B638 on duel screens: cursor $C184 = $CB00, dispatch by type of
 * each of the 64 objects ($B73A -> table $B76C) and the $B506 (tail call by
 * `pea`). Modes 13/15 only have objects of type $80 (the $2B1E clears everything and
 * the $4B40/$4FC4 only turn on bit 7), and type 0 of the table is `bra $B70E` =
 * rts: the ROM does not animate anything here. The ga_objects_run from ga_objects.c animates
 * ($B456) the type 0 ones with +$E != 0, which diverges from the ROM — hence the
 * copy; if another type of object appears, it uses the common dispatch. */
static void duel_objects_run(GaMachine *m) {
    u32 i;
    for (i = 0; i < 64; i++) {
        u8 type = m->ram[(0xD000 + i * 0x80) & 0xFFFF];
        if (type & 0x7F) {
            ga_objects_run(m);
            return;
        }
    }
    ga_write16(m, 0xFFC184, 0xCB00);              /* $B642 */
    /* $B648..$B65C: type 0 -> $B76C bra $B70E (rts) for all */
    duel_build_list(m);                           /* $B660 rts -> $B506 */
}

/* ------------------------------------------------------------------ */
/* Mode 13 ($49B2): fight presentation                               */
/* ------------------------------------------------------------------ */

static void duel13_init(GaMachine *m) {
    duel_black_wait(m);                           /* $4A04 bsr $50CA */
    ga_vdp_ctrl(m, 0xC060);                       /* $4A08: CRAM $60 */
    ga_vdp_ctrl(m, 0x0000);
    ga_vdp_data(m, 0x0000);                       /* $4A12 */
    ga_vdp_ctrl(m, 0x8730);                       /* $4A1A: R7 = $30 (background) */
    duel_clear_screen(m);                         /* $4A22 bsr $4FA0 */
    ga_vdp_hscroll_full(m);                       /* $4A26 bsr $2CA2 */
    ga_write32(m, 0xFFC272, 0);                   /* $4A2A clr.l $C272 */
    ga_write16(m, 0xFFC26C, 0);                   /* $4A2E clr.w $C26C */
    duel_nemesis_ram(m, 0x7A25A, 0xFF8000);       /* $4A32..$4A3E bsr $2E72 */
    ga_vdp_ctrl(m, 0x4000);                       /* $4A42: VRAM $0000 */
    ga_vdp_ctrl(m, 0x0000);
    ga_write16(m, 0xFFC110, 0);                   /* $4A4C clr.w $C110 */
    duel_nemesis_vdp(m, 0x7F852);                 /* $4A50/$4A56 jsr $2E60 */
    duel_pal_c000(m, 0x38ACC);                    /* $4A5C/$4A62 bsr $2D90 */
    duel_pal_c000(m, 0x38492);                    /* $4A66/$4A6C bsr $2D90 */
    ga_write16(m, 0xFFC180, 0x012C);              /* $4A70 */
    duel_player_figure(m, 0xFFD000, 0xFFFE7C);    /* $4A76..$4A7E bsr $4B40 */
    ga_write16(m, 0xFFD01C, 0x00C0);              /* $4A82 */
    ga_write16(m, 0xFFD008, 0x05A0);              /* $4A88 */
    if (m->ram[0xC105] & 0x01) {                  /* $4A8E btst #0,$C105 / beq $4ABC */
        ga_write16(m, 0xFFD09C, 0x0140);          /* $4A9E */
        ga_write16(m, 0xFFD088, 0x05D0);          /* $4AA4 */
        m->ram[0xD0C4] |= 0x01;                   /* $4AAA bset #0,$44(a0) */
        duel_player_figure(m, 0xFFD080, 0xFFFE8C);/* $4AB0 bsr $4B40 */
        duel_objects_run(m);                      /* $4AB4 bsr $B638 */
    } else {
        duel_enemy_preview(m);                    /* $4ABC bsr $4FC4 */
        duel_objects_run(m);                      /* $4AC0 bsr $B638 */
    }
    ga_vdp_ctrl(m, 0x689E);                       /* $4AC4: VRAM $E89E */
    ga_vdp_ctrl(m, 0x0003);
    ga_vdp_data(m, 0x0020);                       /* $4ACE */
    ga_vdp_data(m, 0x001D);                       /* $4AD6 */
    ga_vdp_ctrl(m, 0x61A4);                       /* $4ADE: VRAM $E1A4 */
    ga_vdp_ctrl(m, 0x0003);
    {
        u16 d0, d1;
        d0 = duel_abcd(m->ram[0xFE2A], 1);        /* $4AE8..$4AF4 abcd (X = 0) */
        d1 = d0;                                  /* $4AF6 */
        d0 &= 0xF0;                               /* $4AF8 */
        if (d0 != 0) {                            /* $4AFC beq $4B02 */
            d0 >>= 4;                             /* $4AFE */
            d0++;                                 /* $4B00 */
        }
        ga_vdp_data(m, d0);                       /* $4B02 */
        d1 &= 0x0F;                               /* $4B08 */
        d1++;                                     /* $4B0C */
        ga_vdp_data(m, d1);                       /* $4B0E */
    }
    duel_text(m, 0);                              /* $4B14/$4B16 bsr $4E2E */
    duel_objects_run(m);                          /* $4B1A jsr $B638 */
    ga_write16(m, 0xFFC060, 0x0220);              /* $4B20 */
    duel_font_setup(m, 0x600F);                   /* $4B26/$4B2A jsr $36F0 */
    /* $4B30 andi.w #$F8FF,sr */
    ga_vdp_vblank_on(m);                          /* $4B34 bsr $2C7C */
    ga_cram_lerp(m);                              /* $4B38 bsr $2FBE */
    duel_wipe_full(m);                            /* $4B3C bra $3506 */
}

void ga_mode_13(GaMachine *m) {
    if (!(m->ram[0xC172] & 0x80)) {               /* $49B2 bset #7,$C172 / beq $4A04 */
        m->ram[0xC172] |= 0x80;
        duel13_init(m);
        return;
    }
    if (!(m->ram[0xC177] & 0xF0) &&               /* $49BC..$49C4 */
        !(m->ram[0xC179] & 0xF0)) {               /* $49C6..$49CE */
        u16 t = (u16)(ga_read16(m, 0xFFC180) - 1);
        ga_write16(m, 0xFFC180, t);               /* $49D0 subq.w #1,$C180 */
        if (t != 0) {                             /* $49D4 beq $49DA */
            ga_wait_vblank(m);                    /* $49D6 bra $CBC */
            return;
        }
    }
    ga_write16(m, 0xFFC170, 0x0038);              /* $49DA: modo 14 */
    duel_sound_3468(m, 0xE0);                     /* $49E0/$49E2 jsr $3468 */
    ga_wipe_start_color(m, 0x600F);               /* $49E8/$49EC bsr $354E */
    ga_vdp_ctrl(m, 0xC060);                       /* $49F0: CRAM $60 */
    ga_vdp_ctrl(m, 0x0000);
    ga_vdp_data(m, 0x0000);                       /* $49FA */
}                                                 /* $4A02 rts */

/* ------------------------------------------------------------------ */
/* Modo 14 ($4B64): a luta                                             */
/* ------------------------------------------------------------------ */

/* $4BD0: fight clock. $FE70 != 0 forces redrawing; otherwise, if $FE72
 * (BCD) has not finished, every 60 frames ($FE73 from $3B to 0) subtracts 1. */
static void duel_clock(GaMachine *m) {
    u16 d0, d1;
    if (m->ram[0xC104] & 0x01)                    /* $4BD0 btst #0,$C104 / bne */
        return;
    if (ga_read16(m, 0xFFFE70) == 0) {            /* $4BDA tst.w $FE70 / bne $4C06 */
        u8 t;
        if (ga_read16(m, 0xFFFE72) == 0)          /* $4BE0 beq $4C40 */
            return;
        t = m->ram[0xFE73];
        m->ram[0xFE73] = (u8)(t - 1);             /* $4BE8 subq.b #1,$FE73 */
        if (t != 0)                               /* $4BEC bcc $4C40 */
            return;
        m->ram[0xFE73] = 0x3B;                    /* $4BEE */
        m->ram[0xFE72] = duel_sbcd(m->ram[0xFE72], 1);   /* $4BF4..$4C02 sbcd (X = 0) */
    }
    d0 = m->ram[0xFE72];                          /* $4C06/$4C08 */
    ga_vdp_ctrl(m, 0x4244);                       /* $4C0C: VRAM $C244 */
    ga_vdp_ctrl(m, 0x0003);
    d1 = d0;                                      /* $4C16 */
    d0 &= 0xF0;                                   /* $4C18 */
    if (d0 != 0) {                                /* $4C1C beq $4C28 */
        d0 >>= 4;                                 /* $4C1E */
        d0 = (u16)(d0 + ga_read16(m, 0xFFC110));  /* $4C20 */
        d0 = (u16)(d0 + 0x8001);                  /* $4C24 */
    }
    ga_vdp_data(m, d0);                           /* $4C28 */
    d1 &= 0x0F;                                   /* $4C2E */
    d1 = (u16)(d1 + ga_read16(m, 0xFFC110));      /* $4C32 */
    d1 = (u16)(d1 + 0x8001);                      /* $4C36 */
    ga_vdp_data(m, d1);                           /* $4C3A */
}

/* $26D6: pausa (Start do jogador ativo). Devolve 1 se pausado ($C175). */
static int duel_pause_check(GaMachine *m) {
    int hit = 0;
    if ((m->ram[0xC105] & 0x02) && (m->ram[0xC177] & 0x80))   /* $26D6..$26E4 */
        hit = 1;
    else if ((m->ram[0xC105] & 0x10) && (m->ram[0xC179] & 0x80))   /* $26E6..$26F4 */
        hit = 1;
    if (hit) {
        m->ram[0xC175] = (u8)~m->ram[0xC175];     /* $26F8 not.b $C175 */
        /* $26FC..$2704: d0 = 1 if paused, $80 if exited pause; $32FC writes
         * d0 in $A01C0B with the Z80 bus request. */
        ga_write16(m, 0xA11100, 0x0100);          /* $32FC */
        ga_write8(m, 0xA01C0B, m->ram[0xC175] ? 0x01 : 0x80);   /* $330E */
        ga_write16(m, 0xA11100, 0x0000);          /* $3314 */
        m->stage_pauses++;
    }
    return m->ram[0xC175] != 0;                   /* $270C tst.b $C175 */
}

static void duel14_init(GaMachine *m) {
    u32 i;
    u16 d0;
    duel_black_wait(m);                           /* $4C42 bsr $50CA */
    /* $4C46 ori.w #$700,sr */
    ga_vdp_vblank_off(m);                         /* $4C4A bsr $2C84 */
    ga_vdp_fill(m, 0x60000003u, 0x2000, 0);       /* $4C4E bsr $2B4C: plano B */
    duel_sprites_clear(m);                        /* $4C52 bsr $2B1E */
    ga_vdp_hscroll_cell(m);                       /* $4C56 bsr $2C94 */
    for (i = 0; i <= 0x35; i++)                   /* $4C5A..$4C62: $C200..$C26B */
        ga_write16(m, 0xFFC200 + i * 2, 0);
    ga_write32(m, 0xFFC218, 0);                   /* $4C66 */
    ga_write32(m, 0xFFC21C, 0);                   /* $4C6A */
    ga_vdp_ctrl(m, 0x6C20);                       /* $4C74: VRAM $AC20 */
    ga_vdp_ctrl(m, 0x0002);
    duel_nemesis_vdp(m, 0x174D4);                 /* $4C6E/$4C7E jsr $2E60 */
    ga_vdp_ctrl(m, 0x7000);                       /* $4C84: VRAM $B000 */
    ga_vdp_ctrl(m, 0x0002);
    ga_write16(m, 0xFFC110, 0x0580);              /* $4C8E */
    duel_nemesis_vdp(m, 0x7FAB6);                 /* $4C94/$4C9A jsr $2E60 */
    ga_scene_load_d0(m, 0x20);                    /* $4CA0/$4CA2 jsr $13E0 (d0 = $20) */
    duel_spawn_players(m, 0x68);                  /* $4CA8/$4CAA jsr $12E0 */
    duel_font_setup(m, 0x600F);                   /* $4CB0/$4CB4 jsr $36F0 */
    ga_write16(m, 0xFFFE80, 0);                   /* $4CBA */
    ga_write16(m, 0xFFFE90, 0);                   /* $4CBE */
    ga_write16(m, 0xFFFE7C, 0x0100);              /* $4CC2 */
    ga_write16(m, 0xFFFE8C, 0x0100);              /* $4CC8 */
    if (m->ram[0xFE2B] == 0) {                    /* $4CCE tst.b $FE2B / bne $4CE0 */
        ga_write16(m, 0xFFFE7E, 0x8000);          /* $4CD4 */
        ga_write16(m, 0xFFFE8E, 0x8000);          /* $4CDA */
    }
    m->ram[0xD580] = 0x9F;                        /* $4CE0 */
    ga_write32(m, 0xFFD58A, 0x00041DB6);          /* $4CE6 */
    ga_write16(m, 0xFFD598, 0x00EA);              /* $4CEE */
    ga_write16(m, 0xFFD59C, 0x00CC);              /* $4CF4 */
    ga_write16(m, 0xFFD588, 0x00C8);              /* $4CFA */
    m->ram[0xD597] = 0x40;                        /* $4D00 */
    m->ram[0xD600] = 0x9F;                        /* $4D06 */
    ga_write32(m, 0xFFD60A, 0x00041FC7);          /* $4D0C */
    ga_write16(m, 0xFFD618, 0x00EA);              /* $4D14 */
    ga_write16(m, 0xFFD61C, 0x016C);              /* $4D1A */
    ga_write16(m, 0xFFD608, 0x00C8);              /* $4D20 */
    m->ram[0xD617] = 0x40;                        /* $4D26 */
    d0 = (u16)((m->ram[0xFE2B] & 0x0E) >> 1);     /* $4D2C..$4D36 */
    duel_pal_c000(m, 0x38DE6u + (u32)d0 * 0x18u); /* $4D38..$4D44 mulu #$18 / bsr $2D90 */
    d0 = (u16)((m->ram[0xFE2B] & 0x0E) >> 1);     /* $4D48..$4D52 */
    duel_pal_c000(m, 0x38D7Au + (u32)d0 * 0x12u); /* $4D54..$4D60 muls #$12 / bsr $2D90 */
    /* $4D64 andi.w #$F8FF,sr */
    ga_vdp_vblank_on(m);                          /* $4D68 bsr $2C7C */
    ga_cram_lerp(m);                              /* $4D6C bsr $2FBE */
    duel_wipe_full(m);                            /* $4D70/$4D74 bsr $3506 (d1 = $600F) */
    duel_icon(m, 0xFFFE7C, 0x408A0003u);          /* $4D78..$4D82 bsr $1FF0 */
    if (m->ram[0xC105] & 0x10) {                  /* $4D86 btst #4,$C105 / beq $4DA0 */
        ga_write16(m, 0xFFFE72, 0);               /* $4D8E */
        duel_icon(m, 0xFFFE8C, 0x418A0003u);      /* $4D92..$4D9C bra $1FF0 */
        return;
    }
    ga_write32(m, 0xFFC27A, ga_read32(m, 0x3832Eu + (u32)m->ram[0xFE2B] * 4u));   /* $4DA0..$4DB0 */
    ga_vdp_ctrl(m, 0x4186);                       /* $4DBA: VRAM $C186 */
    ga_vdp_ctrl(m, 0x0003);
    ga_vdp_data(m, 0x858E);                       /* $4DC4 */
    ga_vdp_data(m, 0x8592);
    ga_vdp_data(m, 0x858E);
    ga_vdp_data(m, 0x8591);
    ga_vdp_data(m, 0x8599);                       /* $4DD4 */
    ga_vdp_ctrl(m, 0x4238);                       /* $4DD8: VRAM $C238 */
    ga_vdp_ctrl(m, 0x0003);
    ga_vdp_data(m, 0x8596);                       /* $4DE2 */
    ga_vdp_data(m, 0x8590);
    ga_vdp_data(m, 0x8591);
    ga_vdp_data(m, 0x858E);
    ga_vdp_data(m, 0x8594);                       /* $4DF2 */
    d0 = ga_read8(m, 0x4E22u + m->ram[0xFE2B]);   /* $4DF6..$4DFC move.b $4E22(pc,d0.w) */
    ga_write16(m, 0xFFFE8E, (u16)(d0 << 8));      /* $4E00/$4E02 */
    d0 = 0x6000;                                  /* $4E06 */
    if (m->ram[0xFE2B] < 7)                       /* $4E0A cmpi.b #7 / bcc $4E16 */
        d0 = 0x3000;                              /* $4E12 */
    ga_write16(m, 0xFFFE72, d0);                  /* $4E16 */
    ga_write16(m, 0xFFFE70, 0xFFFF);              /* $4E1A */
}                                                 /* $4E20 rts */

void ga_mode_14(GaMachine *m) {
    if (!(m->ram[0xC172] & 0x80)) {               /* $4B64 bset #7,$C172 / beq $4C42 */
        m->ram[0xC172] |= 0x80;
        duel14_init(m);
        return;
    }
    if (duel_pause_check(m)) {                    /* $4B6E bsr $26D6 / bne $4BB2 */
        ga_wait_vblank(m);                        /* $4BB2 jmp $CBC */
        return;
    }
    ga_stage_spawner(m);                          /* $4B74 jsr $135E2 */
    if (!(m->ram[0xC104] & 0x01) &&               /* $4B7A btst #0,$C104 / bne $4BB6 */
        ((m->ram[0xC105] & 0x01) ||               /* $4B82 btst #0,$C105 / bne $4B96 */
         m->ram[0xFE8E] != 0 ||                   /* $4B8A tst.b $FE8E / bne $4B96 */
         ga_read16(m, 0xFFC26C) != 0)) {          /* $4B90 tst.w $C26C / beq $4BB6 */
        ga_stage_objects_run(m);                  /* $4B96 jsr $B662 */
        ga_stage_targets_enemies(m);              /* $4B9C jsr $C2C2 */
        ga_stage_targets_players(m);              /* $4BA2 jsr $C0EC */
        /* $4BA8 jsr $872C: rts */
        duel_clock(m);                            /* $4BAE bsr $4BD0 */
        ga_wait_vblank(m);                        /* $4BB2 jmp $CBC */
        return;
    }
    ga_write16(m, 0xFFC170, 0x003C);              /* $4BB6: modo 15 */
    duel_sound_3468(m, 0xE0);                     /* $4BBC/$4BBE jsr $3468 */
    ga_wipe_start_color(m, 0x600F);               /* $4BC4/$4BC8 bsr $354E */
    ga_clear_c000(m);                             /* $4BCC bra $2DA6 (zera $C000, CRAM na hora) */
}

/* VBlank of mode 14 ($4E40 jmp $203A): life bars of both registers
 * ($FE7C -> VRAM $C092, $FE8C -> $C192), 8 cells from table $173F6 minus the
 * life index ($2068). */
void ga_vblank_mode14(GaMachine *m) {
    u32 a6;
    a6 = 0x173F6u - duel_life_index(m, 0xFFFE7C); /* $203A..$2062 */
    duel_bar_cells(m, 0x40920003u, a6, 7);        /* $2060 moveq #7,d6 / bra $2096 */
    a6 = 0x173F6u - duel_life_index(m, 0xFFFE8C); /* $204C..$2062 */
    duel_bar_cells(m, 0x41920003u, a6, 7);        /* $2064 bra $2096 */
}

/* ------------------------------------------------------------------ */
/* Modo 15 ($4E46): resultado da luta                                  */
/* ------------------------------------------------------------------ */

/* $37C4: fight points — $FE74 += $FE6C * 10 * ($FE2B + 1) (with remaining
 * time; without time, * 10) and zeroes $FE6C. */
static void duel_score(GaMachine *m) {
    u32 d7 = ga_read16(m, 0xFFFE6C);              /* $37C4 */
    u32 d4 = 0x0A;                                /* $37CA */
    if (ga_read16(m, 0xFFFE72) != 0) {            /* $37CC tst.w $FE72 / beq $37DA */
        u32 d5 = (u32)m->ram[0xFE2B] + 1u;        /* $37D2/$37D6 */
        d4 = (d4 & 0xFFFF) * (d5 & 0xFFFF);       /* $37D8 mulu.w d5,d4 */
    }
    d7 = (d7 & 0xFFFF) * (d4 & 0xFFFF);           /* $37DA mulu.w d4,d7 */
    ga_write16(m, 0xFFFE74, (u16)(ga_read16(m, 0xFFFE74) + (u16)d7));   /* $37DC add.w */
    ga_write16(m, 0xFFFE6C, 0);                   /* $37E0 */
}

/* $4F64..$4F9A + $4FB8: font back in VRAM $0000, palette $38492 in
 * CRAM staging, colors $242 and the entry wipe. */
static void duel15_finish(GaMachine *m) {
    u32 pos;
    ga_vdp_ctrl(m, 0x4000);                       /* $4F64: VRAM $0000 */
    ga_vdp_ctrl(m, 0x0000);
    ga_write16(m, 0xFFC110, 0);                   /* $4F6E */
    duel_nemesis_vdp(m, 0x7F852);                 /* $4F72/$4F78 jsr $2E60 */
    pos = 0x38492;                                /* $4F7E/$4F84 jsr $2D6E */
    ga_queue_cram(m, &pos);
    ga_write16(m, 0xFFC0E0, 0x0242);              /* $4F8A */
    ga_write16(m, 0xFFC060, 0x0242);              /* $4F90 */
    /* $4F96 d1 = $600F / bra $4FB8: andi.w #$F8FF,sr */
    ga_vdp_vblank_on(m);                          /* $4FBC bsr $2C7C */
    duel_wipe_full(m);                            /* $4FC0 bra $3506 */
}

static void duel15_init(GaMachine *m) {
    u16 d0;
    u8 d7;
    duel_clear_screen(m);                         /* $4EB2 bsr $4FA0 */
    ga_vdp_hscroll_cell(m);                       /* $4EB6 bsr $2C94 */
    duel_font_setup(m, 0x600F);                   /* $4EBA/$4EBE jsr $36F0 */
    ga_write16(m, 0xFFC180, 0x012C);              /* $4EC4 */
    ga_write32(m, 0xFFC320, 0);                   /* $4ECA clr.l $C320 */
    if (m->ram[0xC105] & 0x01) {                  /* $4ECE btst #0,$C105 / beq $4F02 */
        duel_text(m, 0x10);                       /* $4ED6/$4ED8 bsr $4E2E */
        ga_vdp_ctrl(m, 0x661E);                   /* $4EDC: VRAM $E61E */
        ga_vdp_ctrl(m, 0x0003);
        d0 = 2;                                   /* $4EE6 */
        if (m->ram[0xC105] & 0x04)                /* $4EEA btst #2,$C105 / beq */
            d0++;                                 /* $4EF2 */
        ga_vdp_data(m, d0);                       /* $4EF4 */
        ga_stage_sound_cmd(m, 0x8D);              /* $4EFA/$4EFC bsr $345E */
        duel15_finish(m);                         /* $4F00 bra $4F64 */
        return;
    }
    d0 = 0x0C;                                    /* $4F02 */
    d7 = 0x88;                                    /* $4F04 */
    if (!(m->ram[0xC105] & 0x04)) {               /* $4F06 btst #2,$C105 / bne $4F58 */
        duel_score(m);                            /* $4F0E bsr $37C4 */
        m->ram[0xFE2A] = duel_abcd(m->ram[0xFE2A], 1);   /* $4F12..$4F1E abcd (X = 0) */
        m->ram[0xFE2B]++;                         /* $4F22 */
        if (m->ram[0xFE2B] != 0x0C) {             /* $4F26 cmpi.b #$C / beq $4F40 */
            ga_write16(m, 0xFFC170, 0x0034);      /* $4F2E: mode 13 (next opponent) */
            ga_stage_sound_cmd(m, 0x89);          /* $4F34/$4F36 bsr $345E */
            /* $4F3A andi.w #$F8FF,sr */
            return;                               /* $4F3E rts */
        }
        m->ram[0xFE2B]--;                         /* $4F40 */
        ga_write16(m, 0xFFFE76, (u16)(ga_read16(m, 0xFFFE76) + 1));   /* $4F44 */
        duel_text(m, 4);                          /* $4F48/$4F4A bsr $4E2E */
        d0 = 8;                                   /* $4F4E */
        d7 = 0x8D;                                /* $4F50 */
        ga_write16(m, 0xFFC320, 0xFFFF);          /* $4F52 */
    }
    duel_text(m, d0);                             /* $4F58..$4F5E bsr $4E2E (d7 salvo) */
    ga_stage_sound_cmd(m, d7);                    /* $4F60 bsr $345E */
    duel15_finish(m);                             /* $4F64 */
}

void ga_mode_15(GaMachine *m) {
    u16 d0;
    if (!(m->ram[0xC172] & 0x80)) {               /* $4E46 bset #7,$C172 / beq $4EB2 */
        m->ram[0xC172] |= 0x80;
        duel15_init(m);
        return;
    }
    if (!(m->ram[0xC177] & 0xF0) &&               /* $4E50..$4E58 */
        !(m->ram[0xC179] & 0xF0)) {               /* $4E5A..$4E62 */
        u16 t = (u16)(ga_read16(m, 0xFFC180) - 1);
        ga_write16(m, 0xFFC180, t);               /* $4E64 subq.w #1,$C180 */
        if (t != 0) {                             /* $4E68 beq $4E6E */
            ga_wait_vblank(m);                    /* $4E6A bra $CBC */
            return;
        }
    }
    d0 = 0x20;                                    /* $4E6E: modo 8 (placar) */
    if (m->ram[0xC105] & 0x01) {                  /* $4E70 btst #0,$C105 / beq $4E7E */
        d0 = 0;                                   /* $4E78: modo 0 */
        ga_write16(m, 0xFFC104, 0);               /* $4E7A clr.w $C104 */
    }
    if (ga_read16(m, 0xFFC320) != 0)              /* $4E7E tst.w $C320 / beq $4E86 */
        d0 = 0x30;                                /* $4E84: modo 12 (final) */
    ga_write16(m, 0xFFC170, d0);                  /* $4E86 */
    duel_sound_3468(m, 0xE0);                     /* $4E8A/$4E8C jsr $3468 */
    ga_wipe_start_color(m, 0x600F);               /* $4E92/$4E96 bsr $354E */
    ga_fade_to_black(m);                          /* $4E9A bsr $3068 */
    if (ga_read16(m, 0xFFC320) != 0)              /* $4E9E tst.w $C320 / beq $4EAC */
        duel_sound_3468(m, 0x8E);                 /* $4EA4/$4EA6 jsr $3468 */
    ga_write32(m, 0xFFC320, 0);                   /* $4EAC clr.l $C320 */
}                                                 /* $4EB0 rts */
