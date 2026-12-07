/* ga_mode_fim.c — modes 9..12 ($4528/$462C/$46C2/$63EC): game over and final sequence
 * Each line cites the address of the original ROM (cartridge CRC32 E8182B90) and the
 * screen is checked frame by frame against the ROM by the screen oracle
 * (tools/oracle_modo.py + src/tools/modo_paridade.c). See ga_modes.c for the
 * pattern (`bset #7,$C172 / beq <init>`) and the helpers.
 *
 * How the game gets here (measured in ROM):
 *   - mode 9 ($24): $2598, branch from $23DA when the level ends ($C2A2 bit4)
 *     in the LAST scene ($FE2D == 7). Sets up scene $24 (the castle), the 4 hostages
 *     (type $9F, which is just `rts` in table $B76C) and the players in state $74
 *     ($81E2, the final walk). State $74 shows the sign $14 and sets
 *     the $C104 bit4; mode 9 then requests the MAP (mode 6, $18) with $FE2C = 0.
 *   - mode 11 ($2C): the map ($5626) with $FE2C == 0 requests the $2C (and sums
 *     $FE76/$FE7A) in place of the $0C — it is the only path to mode 11.
 *   - mode 12 ($30): requested by mode 11 itself ($4730) after the last
 *     page of the script $C320 ($4C).
 *   - mode 10 ($28): $25D8, same branch from $23DA, outside scene 7 and with the
 *     $C104 bit2 (BEGINNER). Goes to the scoreboard (mode 8).
 */
#include "ga_boot.h"
#include "ga_nemesis.h"

/* ------------------------------------------------------------------ */
/* Helpers (faithful copies of `static` routines from other files)    */
/* ------------------------------------------------------------------ */

/* $2B1E: clears objects ($B43C), zeroes the SAT shadow ($CB00, $140 words)
 * and the SAT in VRAM ($A800, $140 bytes via $2B64). Copy from ga_modes.c. */
static void fim_sprites_clear(GaMachine *m) {
    u32 i;
    ga_objects_clear(m);                          /* $2B1E jsr $B43C */
    for (i = 0; i < 0x140; i++)                   /* $2B24..$2B30 */
        ga_write16(m, 0xFFCB00 + i * 2, 0);
    ga_vdp_fill(m, 0x68000002u, 0x140, 0);        /* $2B34..$2B3E bra $2B64 */
}

/* $2E60: Nemesis in `pos` for the current VDP address (the caller already
 * issued the command); also writes the code table in $C900 ($2F1C). */
static void fim_nemesis_vdp(GaMachine *m, u32 pos) {
    static u8 buf[0x10000];
    u32 used = 0, out, i;
    ga_nemesis_ram_table(m, pos);
    if (ga_nemesis_decode(m->rom + pos, m->rom_size - pos, buf, sizeof buf, &used) != 0)
        return;
    out = (u32)(((m->rom[pos] << 8) | m->rom[pos + 1]) & 0x7FFF) * 32u;
    for (i = 0; i < out; i += 2)
        ga_vdp_data(m, (u16)((buf[i] << 8) | buf[i + 1]));
}

/* $2E72: Nemesis to RAM (a4 = dst, auto-increment). Copy of
 * ga_stage_nemesis_to_ram (ga_stage.c). */
static void fim_nemesis_ram(GaMachine *m, u32 pos, u32 dst) {
    static u8 buf[0x10000];
    u32 used = 0, out, i;
    ga_nemesis_ram_table(m, pos);                 /* $2F1C: tabela em $C900 */
    if (ga_nemesis_decode(m->rom + pos, m->rom_size - pos, buf, sizeof buf, &used) != 0)
        return;
    out = (u32)(((m->rom[pos] << 8) | m->rom[pos + 1]) & 0x7FFF) * 32u;
    for (i = 0; i < out; i++)
        ga_write8(m, dst + i, buf[i]);
}

/* $2D90: like $2D8A, but WITHOUT the `bset #0,$C17C` (does not request the palette). */
static void fim_queue_ram_nobset(GaMachine *m, u32 pos) {
    u32 off = m->rom[pos++];                      /* $2D94 move.b (a6)+,d0 */
    u16 n = m->rom[pos++];                        /* $2D9C move.b (a6)+,d0 */
    for (;;) {                                    /* $2D9E move.w (a6)+,(a1)+ / dbra */
        ga_write16(m, 0xFFC000u + off, ga_read16(m, pos));
        pos += 2;
        off += 2;
        if (n == 0)
            break;
        n--;
    }
}

/* $2D8A: ROM palette to $C000+off and requests the upload ($C17C bit0). */
static void fim_queue_ram(GaMachine *m, u32 pos) {
    ga_queue_ram(m, &pos);
}

/* $8628: a1 = ($E(a0), d0.w), with offset +$7C when $44 bit0. */
static u32 fim_anim_entry(GaMachine *m, u32 a0, u16 d0) {
    u32 a1 = ga_read32(m, a0 + 0x0E);             /* $8628 */
    if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)      /* $862C */
        d0 = (u16)(d0 + ga_read16(m, a0 + 0x7C)); /* $8634 */
    return ga_read32(m, a1 + (u32)(s32)(s16)d0);  /* $8638 movea.l (a1,d0.w),a1 */
}

/* $85C4..$85FC: advances the animation frame (a1 = input). */
static void fim_anim_tick(GaMachine *m, u32 a0, u32 a1) {
    u8 f;
    m->ram[(a0 + 0x16) & 0xFFFF]--;               /* $85C6 subq.b #1,$16 */
    if (m->ram[(a0 + 0x16) & 0xFFFF] == 0) {
        m->ram[(a0 + 0x16) & 0xFFFF] = ga_read8(m, a1 + 3);   /* $85CC */
        m->ram[(a0 + 0x14) & 0xFFFF]++;                       /* $85D2 */
    }
    if (m->ram[(a0 + 0x14) & 0xFFFF] >= ga_read8(m, a1 + 2))  /* $85D8..$85E0 */
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;                     /* $85E2 */
    f = m->ram[(a0 + 0x14) & 0xFFFF];                         /* $85E8 */
    a1 = ga_read32(m, a1 + 4 + (u32)f * 4u);                  /* $85EE */
    a1++;                                                     /* $85F2 */
    m->ram[(a0 + 0x71) & 0xFFFF] = ga_read8(m, a1);           /* $85F4 */
    a1++;
    ga_write32(m, a0 + 0x0A, a1);                             /* $85F8 */
}

/* $85BE: advances animation d0. */
static void fim_anim_advance(GaMachine *m, u32 a0, u16 d0) {
    fim_anim_tick(m, a0, fim_anim_entry(m, a0, d0));
}

/* $85B4: zeroes the frame ($14 = 0, $16 = 1) and falls through to $85BE. */
static void fim_anim_init(GaMachine *m, u32 a0, u16 d0) {
    m->ram[(a0 + 0x14) & 0xFFFF] = 0;             /* $85B4 */
    m->ram[(a0 + 0x16) & 0xFFFF] = 1;             /* $85B8 */
    fim_anim_advance(m, a0, d0);
}

/* $8642: positions animation d0 on the current frame ($14). */
static void fim_anim_set_frame(GaMachine *m, u32 a0, u16 d0) {
    u32 a1;
    u8 f;
    ga_write16(m, a0 + 0x72, 0xFFFF);             /* $8642 */
    a1 = fim_anim_entry(m, a0, d0);               /* $8648 bsr $8628 */
    f = m->ram[(a0 + 0x14) & 0xFFFF];             /* $864A */
    m->ram[(a0 + 0x15) & 0xFFFF] = ga_read8(m, a1 + 3);       /* $8650 */
    m->ram[(a0 + 0x16) & 0xFFFF] = m->ram[(a0 + 0x15) & 0xFFFF];   /* $8656 */
    a1 = ga_read32(m, a1 + 4 + (u32)f * 4u);      /* $865C */
    m->ram[(a0 + 0x05) & 0xFFFF] = ga_read8(m, a1++);         /* $8660 */
    m->ram[(a0 + 0x71) & 0xFFFF] = ga_read8(m, a1++);         /* $8664 */
    ga_write32(m, a0 + 0x0A, a1);                 /* $8668 */
}

/* $863E: restarts animation d0 ($14 = 0 and $8642). */
static void fim_anim_reset(GaMachine *m, u32 a0, u16 d0) {
    m->ram[(a0 + 0x14) & 0xFFFF] = 0;             /* $863E */
    fim_anim_set_frame(m, a0, d0);
}

/* ------------------------------------------------------------------ */
/* $13E0/$104E: scene loader (faithful copy)                        */
/* ------------------------------------------------------------------ */
/* The ga_scene_load_d0/ga_rle_map of ga_stage.c write ZEROS to the rest of
 * each map line (128 - column width); the ROM only advances a1
 * (`adda.l d6,a1`, $1078/$10AA/$10BC). In mode 3 this does not appear because the
 * $129A clears $FF4000..$FF5FFF before, but mode 9 loads scene $24 OVER
 * the previous level map (width $1A): columns $1A..$7F hold the old map and
 * the $FC8 reads them. Hence the copy here. */
typedef struct FimRle {
    GaMachine *m;
    u32 a1, a2, d6;
    u16 d2, d3, d5;
} FimRle;

/* `dbra d3,...` / `move.w d5,d3` / `adda.l d6,a1` (fim de linha do mapa). */
static void fim_rle_adv(FimRle *r) {
    r->d3 = (u16)(r->d3 - 1);
    if (r->d3 == 0xFFFF) {
        r->d3 = r->d5;
        r->a1 += r->d6;
    }
}

/* $106A: a control code (d4 = byte - 1, word). */
static void fim_rle_op(FimRle *r, u32 d4) {
    GaMachine *m = r->m;
    if (!(d4 & 0x80)) {                           /* $106A bclr #7,d4 / bne $1082 */
        do {
            ga_write8(m, r->a1++, ga_read8(m, r->a2));   /* $1070 move.b (a2),(a1)+ */
            fim_rle_adv(r);                       /* $1072..$1078 */
            d4 = (d4 & 0xFFFF0000u) | (u16)(d4 - 1);
        } while ((u16)d4 != 0xFFFF);              /* $107A dbra d4 */
        r->a2++;                                  /* $107E addq.l #1,a2 */
        return;
    }
    d4 &= ~0x80u;
    if (!(d4 & 0x40)) {                           /* $1082 bclr #6,d4 / bne $109C */
        r->d2 = (u16)d4;                          /* $1088 move.w d4,d2 */
        do {
            u32 k = ga_read8(m, r->a2++);         /* $108A..$108C */
            k = (u16)(k - 1);                     /* $108E subq.w #1,d4 */
            fim_rle_op(r, k);                     /* $1090 bsr $106A */
            r->a2 -= 2;                           /* $1092 subq.w #2,a2 */
            r->d2 = (u16)(r->d2 - 1);
        } while (r->d2 != 0xFFFF);                /* $1094 dbra d2 */
        r->a2 += 2;                               /* $1098 addq.w #2,a2 */
        return;
    }
    d4 &= ~0x40u;
    if (!(d4 & 0x20)) {                           /* $109C bclr #5,d4 / bne $10B2 */
        do {
            ga_write8(m, r->a1++, ga_read8(m, r->a2++));   /* $10A2 */
            fim_rle_adv(r);                       /* $10A4..$10AA */
            d4 = (d4 & 0xFFFF0000u) | (u16)(d4 - 1);
        } while ((u16)d4 != 0xFFFF);              /* $10AC dbra d4 */
        return;
    }
    d4 &= ~0x20u;
    {
        u8 d7 = ga_read8(m, r->a2++);             /* $10B2 move.b (a2)+,d7 */
        do {
            ga_write8(m, r->a1++, d7);            /* $10B4 */
            fim_rle_adv(r);                       /* $10B6..$10BC */
            d7++;                                 /* $10BE addq.b #1,d7 */
            d4 = (d4 & 0xFFFF0000u) | (u16)(d4 - 1);
        } while ((u16)d4 != 0xFFFF);              /* $10C0 dbra d4 */
    }
}

/* $104E: RLE map (a2 = source in ROM) to a1 (RAM), width $C202. */
static void fim_rle_map(GaMachine *m, u32 a2, u32 a1) {
    FimRle r;
    u16 w = ga_read16(m, 0xFFC202);               /* $1054 move.w $C202,d5 */
    r.m = m;
    r.a1 = a1;
    r.a2 = a2;
    r.d2 = 0;
    r.d6 = (u32)(u16)(0x80 - w);                  /* $104E/$1058: d6 = $80 - d5 */
    r.d5 = (u16)(w - 1);                          /* $105A */
    r.d3 = r.d5;                                  /* $105C */
    for (;;) {
        u16 d4 = ga_read8(m, r.a2++);             /* $105E/$1060 */
        if (d4 == 0)                              /* $1062 subq.w #1 / bcs $1080 */
            return;
        fim_rle_op(&r, (u16)(d4 - 1));            /* $1066 bsr $106A */
    }
}

/* $13E0: loads the scene by offset d0 (= scene*4) from table $148E. */
static void fim_scene_load_d0(GaMachine *m, u32 d0) {
    u32 a5 = ga_read32(m, 0x148Eu + d0);          /* $13E0/$13E6 */
    for (;;) {                                    /* $13EA: paletas ($2D8A) */
        u32 p = ga_read32(m, a5);
        a5 += 4;
        if (!p)
            break;
        fim_queue_ram(m, p);                      /* $13F0 bsr $2D8A */
    }
    for (;;) {                                    /* $13F6: arte Nemesis */
        u32 d7 = ga_read32(m, a5);
        a5 += 4;
        if (!d7)
            break;
        ga_vdp_ctrl(m, (u16)(d7 >> 16));          /* $13FA */
        ga_vdp_ctrl(m, (u16)d7);
        fim_nemesis_vdp(m, ga_read32(m, a5));     /* $1400/$1406 jsr $2E60 */
        a5 += 4;
    }
    ga_write32(m, 0xFFC214, ga_read32(m, a5));    /* $1412 */
    a5 += 4;
    {
        u32 a2 = ga_read32(m, a5);                /* $1416 */
        u16 w0 = ga_read16(m, a5 + 4);            /* $1418 */
        u16 w1 = ga_read16(m, a5 + 6);            /* $141A */
        a5 += 8;
        ga_write16(m, 0xFFC202, w1);              /* $141C */
        ga_write16(m, 0xFFC226, (u16)((u16)(w0 << 4) - 0x00E0));   /* $1420..$1426 */
        ga_write16(m, 0xFFC228, (u16)((u16)(w1 << 4) - 0x0140));   /* $142A..$1430 */
        fim_rle_map(m, a2, 0xFF4000);             /* $1434/$143A jsr $104E */
    }
    {
        u16 e0 = ga_read16(m, a5);                /* $1440 */
        u16 e1 = ga_read16(m, a5 + 2);            /* $1442 */
        ga_write32(m, 0xFFC22A, ga_read32(m, a5 + 4));   /* $1444 */
        a5 += 8;
        ga_stage_map_upload(m, e0, e1);           /* $144C jsr $FC8 */
    }
    {
        u32 p = ga_read32(m, a5);                 /* $1456 */
        a5 += 4;
        if (p) {
            ga_write32(m, 0xFFC194, ga_read32(m, a5));   /* $145C */
            a5 += 4;
            fim_rle_map(m, p, 0xFF5000);          /* $1460/$1466 jsr $104E */
        }
    }
    ga_write32(m, 0xFFC26E, ga_read32(m, a5)); a5 += 4;   /* $146C */
    ga_write16(m, 0xFFD018, ga_read16(m, a5)); a5 += 2;   /* $1470 */
    ga_write16(m, 0xFFD01C, ga_read16(m, a5)); a5 += 2;   /* $1474 */
    ga_write16(m, 0xFFD098, ga_read16(m, a5)); a5 += 2;   /* $1478 */
    ga_write16(m, 0xFFD09C, ga_read16(m, a5)); a5 += 2;   /* $147C */
    {
        u8 d7 = (u8)ga_read16(m, a5);             /* $1480 move.w (a5)+,d7 */
        m->ram[0xC12C] = d7;                      /* $1482 */
        if (d7)                                   /* $1486 beq */
            ga_stage_sound_cmd(m, d7);            /* $1488 bsr $345E */
    }
}

/* ------------------------------------------------------------------ */
/* Mode 9 ($4528): the castle after the last boss                    */
/* ------------------------------------------------------------------ */

/* $47AC: the 4 hostages ($18, $1C, $20 and the frame +$A). */
static const u32 k_refens = 0x47ACu;

void ga_mode_09(GaMachine *m) {
    if (m->ram[0xC172] & 0x80) {                  /* $4528 bset #7,$C172 / beq $4576 */
        if (!(m->ram[0xC104] & 0x10)) {           /* $4530 btst #4,$C104 / bne $4548 */
            ga_stage_objects_run(m);              /* $4538 jsr $B662 */
            /* $453E jsr $872C: rts */
            ga_wait_vblank(m);                    /* $4544 jmp $CBC */
            return;
        }
        ga_stage_sound_cmd(m, 0xE0);              /* $4548/$454A bsr $345E */
        ga_write16(m, 0xFFC170, 0x0018);          /* $454E: modo 6 (mapa) */
        ga_write16(m, 0xFFFE2C, 0);               /* $4554 clr.w $FE2C */
        ga_vdp_ctrl(m, 0xC03E);                   /* $4558: CRAM $3E */
        ga_vdp_ctrl(m, 0x0000);
        ga_vdp_data(m, 0);                        /* $4562 */
        ga_wipe_start_color(m, 0x200F);           /* $456A/$456E bsr $354E */
        ga_fade_to_black(m);                      /* $4572 bra $3068 */
        return;
    }
    m->ram[0xC172] |= 0x80;
    /* $4576 ori.w #$700,sr */
    ga_vdp_vblank_off(m);                         /* $457A bsr $2C84 */
    fim_sprites_clear(m);                         /* $457E bsr $2B1E */
    ga_stage_plan_a_fill(m);                      /* $4582 bsr $2B42 */
    ga_vdp_fill(m, 0x60000003u, 0x2000, 0);       /* $4586 bsr $2B4C: plano B */
    fim_scene_load_d0(m, 0x24);                   /* $458A/$458C jsr $13E0 (d0 = $24) */
    ga_write32(m, 0xFFC320, 0);                   /* $4592 clr.l $C320 */
    {
        u32 a0 = 0xFFD100, a1 = k_refens;         /* $4596/$459A */
        int d0;
        for (d0 = 3; d0 >= 0; d0--) {             /* $45A0 moveq #3,d0 / dbra */
            ga_write16(m, a0 + 0x18, ga_read16(m, a1)); a1 += 2;   /* $45A2 */
            ga_write16(m, a0 + 0x1C, ga_read16(m, a1)); a1 += 2;   /* $45A6 */
            ga_write16(m, a0 + 0x20, ga_read16(m, a1)); a1 += 2;   /* $45AA */
            ga_write32(m, a0 + 0x0A, ga_read32(m, a1)); a1 += 4;   /* $45AE */
            m->ram[a0 & 0xFFFF] = 0x9F;                            /* $45B2 */
            ga_write16(m, a0 + 0x08, 0x00C8);                      /* $45B6 */
            m->ram[(a0 + 0x17) & 0xFFFF] = 0x20;                   /* $45BC */
            a0 += 0x80;                                            /* $45C2 */
        }
    }
    ga_vdp_ctrl(m, 0x5900);                       /* $45D0: VRAM $1900 */
    ga_vdp_ctrl(m, 0x0000);
    fim_nemesis_vdp(m, 0x7EC7A);                  /* $45CA/$45DA jsr $2E60 */
    ga_stage_spawn_players(m, 0x74);              /* $45E0/$45E2 bsr $12E0 (d1 = $74) */
    m->ram[0xD0C4] |= 0x01;                       /* $45E6 bset #0,$D0C4 */
    ga_vblank_mode3(m);                           /* $45EC bsr $13CC */
    {
        int d0;
        for (d0 = 0; d0 < 8; d0++) {              /* $45F0..$45FE */
            ga_write32(m, 0xFFC000 + (u32)d0 * 4, 0);
            ga_write32(m, 0xFFC080 + (u32)d0 * 4, 0);
        }
    }
    ga_vdp_vblank_on(m);                          /* $4602 bsr $2C7C */
    fim_queue_ram_nobset(m, 0x38584);             /* $4606/$460C bsr $2D90 */
    /* $4616 andi.w #$F8FF,sr */
    ga_stage_palette_fade(m, 0x3F, 0, 4);         /* $4610..$461A bsr $2FA2 */
    /* $461E ori.w #$700,sr */
    fim_queue_ram(m, 0x38492);                    /* $4622/$4628 bra $2D8A */
}

/* ------------------------------------------------------------------ */
/* Modo 10 ($462C): fim do BEGINNER                                    */
/* ------------------------------------------------------------------ */

/* $469E: fonte ($7F852 -> VRAM 0, $C110 = 0) e a paleta $38492. */
static void fim_font_setup(GaMachine *m) {
    ga_write16(m, 0xFFC110, 0);                   /* $469E clr.w $C110 */
    ga_vdp_ctrl(m, 0x4000);                       /* $46A2: VRAM 0 */
    ga_vdp_ctrl(m, 0x0000);
    fim_nemesis_vdp(m, 0x7F852);                  /* $46AC/$46B2 jsr $2E60 */
    fim_queue_ram(m, 0x38492);                    /* $46B8/$46BE bra $2D8A */
}

void ga_mode_10(GaMachine *m) {
    if (m->ram[0xC172] & 0x80) {                  /* $462C bset #7,$C172 / beq $4656 */
        u16 c;
        if (!(m->ram[0xC177] & 0xF0)) {           /* $4634..$463C */
            c = (u16)(ga_read16(m, 0xFFC180) - 1);
            ga_write16(m, 0xFFC180, c);           /* $463E subq.w #1,$C180 */
            if (c != 0) {                         /* $4642 beq $4648 */
                ga_wait_vblank(m);                /* $4644 jmp $CBC */
                return;
            }
        }
        ga_write16(m, 0xFFC170, 0x0020);          /* $4648: modo 8 (placar) */
        /* $464E andi.w #$F8FF,sr */
        ga_fade_to_black(m);                      /* $4652 bra $3068 */
        return;
    }
    m->ram[0xC172] |= 0x80;
    /* $4656 ori.w #$700,sr */
    ga_vdp_vblank_off(m);                         /* $465A bsr $2C84 */
    ga_clear_c000(m);                             /* $465E bsr $2DA6 */
    ga_vdp_clear_screen(m);                       /* $4662 bsr $D40 */
    ga_vdp_hscroll_full(m);                       /* $4666 bsr $2CA2 */
    ga_write16(m, 0xFFC180, 0x04B0);              /* $466A */
    fim_font_setup(m);                            /* $4670 bsr $469E */
    ga_write16(m, 0xFFC060, 0x0E00);              /* $4674 */
    {
        u32 pos = 0x39412;                        /* $467A/$4680 bsr $2E0C */
        ga_emit_commands(m, &pos);
    }
    ga_write16(m, 0xFFFE76, (u16)(ga_read16(m, 0xFFFE76) + 1));   /* $4684 */
    ga_write16(m, 0xFFFE7A, (u16)(ga_read16(m, 0xFFFE7A) + 1));   /* $4688 */
    /* $468C andi.w #$F8FF,sr */
    ga_vdp_vblank_on(m);                          /* $4690 bsr $2C7C */
    ga_cram_lerp(m);                              /* $4694 bra $2FBE */
}

/* ------------------------------------------------------------------ */
/* Mode 11 ($46C2): epilogue in pages (script $13A2C[$C320])       */
/* ------------------------------------------------------------------ */
/* Each page lasts $258 frames: fade to white, clear the screen, build the 4
 * palettes, the art (Nemesis), the texts ($484C) and the objects ($501A) of
 * the page, run one frame of the object engine, and fade back. After page $48
 * ($C320 == $4C) the fade goes to black and requests mode 12. */

/* $9954: comando "antigo" (Y*$80 + X*2 + $C000) -> comando de escrita. */
static u32 fim_cmd_fix(u32 d7) {
    u16 d6 = (u16)(d7 & 0xC000);                  /* $9954/$9956 */
    d6 = (u16)((d6 << 2) | (d6 >> 14));           /* $995A rol.w #2 */
    d7 &= 0x3FFFu;                                /* $995C */
    d7 |= 0x4000u;                                /* $9962 bset #14 */
    d7 = (d7 << 16) | (d7 >> 16);                 /* $9966 swap */
    return d7 | d6;                               /* $9968 or.w d6,d7 */
}

/* $4738: 64-color fade with d2 = 3 ($2FA2). */
static void fim_fade3(GaMachine *m) {
    /* $473E andi.w #$F8FF,sr */
    ga_stage_palette_fade(m, 0x3F, 0, 3);         /* $4738..$4742 bsr $2FA2 */
    /* $4746 ori.w #$700,sr */
}

/* $495A: d0+1 bytes de a4 viram words no port de dados. */
static u32 fim_bytes_out(GaMachine *m, u32 a4, int d0) {
    for (; d0 >= 0; d0--)                         /* $495A..$4960 dbra d0 */
        ga_vdp_data(m, ga_read8(m, a4++));        /* $495C/$495E */
    return a4;
}

/* $2E12 with d6 = 0: writes the d7 command and the stream from a6 (up to $FF).
 * Returns the final d7 (each $FE adds a line; the $484C continues from it). */
static u32 fim_emit(GaMachine *m, u32 d7, u32 a6) {
    for (;;) {
        ga_vdp_ctrl(m, (u16)(d7 >> 16));          /* $2E12 */
        ga_vdp_ctrl(m, (u16)d7);
        for (;;) {
            u8 d5 = ga_read8(m, a6++);            /* $2E18/$2E1A */
            if (d5 == 0xFF)                       /* $2E1C */
                return d7;
            if (d5 == 0xFE) {                     /* $2E22 -> $2E34 */
                d7 += 0x800000u;
                break;
            }
            ga_vdp_data(m, d5);                   /* $2E28/$2E2A (d6 = 0) */
        }
    }
}

/* $484C: a text block. a1 -> [border, Y, X, bytes...]. The border
 * ($179EE[byte]) is 2 lines below; the text uses codes $FF (end),
 * $FE..$FB (base lines d4 + offset), $FA (+1 line), $F9/$F8 (character
 * names, region-specific table $FE00 bit7). Returns the final a1. */
static u32 fim_text_block(GaMachine *m, u32 a1) {
    u32 a6, d7, d4;
    u16 w;
    u8 d0 = ga_read8(m, a1++);                    /* $484C/$484E */
    a6 = ga_read32(m, 0x179EEu + d0);             /* $4850..$485E (adda.w d0) */
    w = (u16)(ga_read8(m, a1++) << 7);            /* $4864/$4866 lsl.w #7 */
    w = (u16)(w + ga_read8(m, a1++));             /* $4868/$486A */
    w = (u16)(w + 0xC000);                        /* $486C */
    d7 = fim_cmd_fix(w);                          /* $4870 bsr $9954 */
    d4 = d7;                                      /* $4874 */
    d7 += 0x01000000u;                            /* $4876 */
    d7 = fim_emit(m, d7, a6);                     /* $487C/$487E bsr $2E12 (d6 = 0) */
    ga_vdp_ctrl(m, (u16)(d4 >> 16));              /* $4882 */
    ga_vdp_ctrl(m, (u16)d4);
    for (;;) {
        u8 c = ga_read8(m, a1++);                 /* $4888/$488A */
        u32 add;
        switch (c) {
        case 0xFF:                                /* $488C: rts */
            return a1;
        case 0xFE: add = 0x01140000u; goto base;  /* $48C6 */
        case 0xFD: add = 0x029A0000u; goto base;  /* $48D6 */
        case 0xFC: add = 0x03060000u; goto base;  /* $48E6 */
        case 0xFB: add = 0x02980000u; goto base;  /* $48F6 */
        base:
            d7 = d4 + add;
            ga_vdp_ctrl(m, (u16)(d7 >> 16));
            ga_vdp_ctrl(m, (u16)d7);
            break;
        case 0xFA:                                /* $4906 */
            d7 += 0x00800000u;
            ga_vdp_ctrl(m, (u16)(d7 >> 16));
            ga_vdp_ctrl(m, (u16)d7);
            break;
        case 0xF9: {                              /* $4916 */
            u32 n = ga_read8(m, a1++);            /* $4918 */
            if (m->ram[0xFE00] & 0x80) {          /* $491A btst #7,$FE00 */
                u32 a4 = 0x17E96u + (u32)(u16)(n << 2);   /* $4922..$492A */
                a4 = fim_bytes_out(m, a4, 1);     /* $492C/$492E */
                ga_vdp_data(m, 0x002C);           /* $4930 */
                (void)fim_bytes_out(m, a4, 1);    /* $4934/$4936 */
            } else {
                u32 a4 = 0x17ED2u + n * 3u;       /* $493C..$4946 */
                (void)fim_bytes_out(m, a4, 2);    /* $4948/$494A */
                ga_vdp_data(m, 0x0000);           /* $494C */
                ga_vdp_data(m, 0x000D);           /* $4950 move.l #$D0017 */
                ga_vdp_data(m, 0x0017);
            }
            break;
        }
        case 0xF8: {                              /* $4966 */
            u32 n = ga_read8(m, a1++);            /* $4968 */
            if (m->ram[0xFE00] & 0x80) {          /* $496A */
                u32 a4 = 0x17F00u + (u32)(u16)(n << 2);   /* $4972..$497A */
                (void)fim_bytes_out(m, a4, 3);    /* $497C/$497E */
                ga_vdp_data(m, 0x0000);           /* $4980 */
                ga_vdp_data(m, 0x0016);           /* $4984 move.l #$16000C */
                ga_vdp_data(m, 0x000C);
                ga_vdp_data(m, 0x001D);           /* $498A move.l #$1D0027 */
                ga_vdp_data(m, 0x0027);
            } else {
                u32 a4 = 0x17F44u + n * 3u;       /* $4994..$499E */
                (void)fim_bytes_out(m, a4, 2);    /* $49A0/$49A2 */
                ga_vdp_data(m, 0x0000);           /* $49A4 */
                ga_vdp_data(m, 0x0015);           /* $49A8 move.l #$150011 */
                ga_vdp_data(m, 0x0011);
            }
            break;
        }
        default:
            ga_vdp_data(m, c);                    /* $48C2 move.w d0,(a5) */
            break;
        }
    }
}

/* $50B4: object art via table $50E0 (+$7C, +$E, +$78, +$74). */
static void fim_obj_art(GaMachine *m, u32 a0, u16 d1) {
    u32 a3 = 0x50E0u + (u32)(s32)(s16)d1;         /* $50B4 lea $50E0(pc,d1.w),a3 */
    ga_write16(m, a0 + 0x7C, ga_read16(m, a3));   /* $50B8 */
    ga_write32(m, a0 + 0x0E, ga_read32(m, a3 + 2));   /* $50BC */
    ga_write32(m, a0 + 0x78, ga_read32(m, a3 + 6));   /* $50C0 */
    ga_write32(m, a0 + 0x74, ga_read32(m, a3 + 10));  /* $50C4 */
}

/* $B4EC: publishes the +$14 frame of the +$12 animation (with the mirror +$7C). */
static void fim_anim_publish(GaMachine *m, u32 a0) {
    u16 d0 = ga_read16(m, a0 + 0x12);             /* $B4EC */
    u32 a1;
    u8 f;
    if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)      /* $B4F0 */
        d0 = (u16)(d0 + ga_read16(m, a0 + 0x7C)); /* $B4F8 */
    a1 = ga_read32(m, ga_read32(m, a0 + 0x0E) + (u32)(s32)(s16)d0);   /* $B4FC/$B500 */
    f = m->ram[(a0 + 0x14) & 0xFFFF];             /* $B4CA..$B4CE */
    if (f >= ga_read8(m, a1)) {                   /* $B4D2 cmp.b (a1),d0 / bcs */
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;         /* $B4D6 */
        f = 0;                                    /* $B4DC */
    }
    ga_write32(m, a0 + 0x0A, ga_read32(m, a1 + 2 + (u32)f * 4u));   /* $B4DE/$B4E0 */
}

/* $501A: page objects starting from a0 = $D000, read from stream a5:
 * control word d7 (0 = end; bit9 = copy of previous frame,
 * mirrored; bit8 = animation by $8642; bits 13-14 -> +$17; low byte ->
 * +$14), then +$8, +$1C, +$18 and (without bit9) +$12 and the art ($50B4). */
static void fim_page_objects(GaMachine *m, u32 a0, u32 a5) {
    for (;;) {
        u16 d7 = ga_read16(m, a5); a5 += 2;       /* $501A move.w (a5)+,d7 */
        if (d7 == 0)                              /* $501C beq $507E: rts */
            return;
        /* $5020 pea $5078: each case returns to $5078 (a0 += $80) */
        if (d7 & 0x0200) {                        /* $5026 btst #9,d7 / bne $5080 */
            u32 a4 = a0 - 0x80;                   /* $5080/$5082 lea -$80(a0),a4 */
            ga_write32(m, a0 + 0x0A, ga_read32(m, a4 + 0x0A));   /* $5086 */
            m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01; /* $508C */
            m->ram[a0 & 0xFFFF] |= 0x80;          /* $5092 bset #7,(a0) */
            m->ram[(a0 + 0x14) & 0xFFFF] = (u8)d7;               /* $5096 */
            m->ram[(a0 + 0x17) & 0xFFFF] = (u8)((d7 >> 8) & 0x60);   /* $509A..$50A2 */
            ga_write16(m, a0 + 0x08, ga_read16(m, a5)); a5 += 2; /* $50A6 */
            ga_write16(m, a0 + 0x1C, ga_read16(m, a5)); a5 += 2; /* $50AA */
            ga_write16(m, a0 + 0x18, ga_read16(m, a5)); a5 += 2; /* $50AE */
        } else {
            u16 d0, d1;
            m->ram[a0 & 0xFFFF] |= 0x80;          /* $502C bset #7,(a0) */
            m->ram[(a0 + 0x14) & 0xFFFF] = (u8)d7;               /* $5030 */
            m->ram[(a0 + 0x17) & 0xFFFF] = (u8)((d7 >> 8) & 0x60);   /* $5034..$503C */
            ga_write16(m, a0 + 0x08, ga_read16(m, a5)); a5 += 2; /* $5040 */
            ga_write16(m, a0 + 0x1C, ga_read16(m, a5)); a5 += 2; /* $5044 */
            ga_write16(m, a0 + 0x18, ga_read16(m, a5)); a5 += 2; /* $5048 */
            d0 = ga_read16(m, a5);                               /* $504C */
            ga_write16(m, a0 + 0x12, d0); a5 += 2;               /* $504E */
            m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;           /* $5052 */
            if (ga_read16(m, a0 + 0x1C) >= 0x0120)               /* $5058 cmpi.w #$120 / bcs */
                m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;            /* $5060 */
            d1 = ga_read16(m, a5); a5 += 2;                      /* $5066 */
            fim_obj_art(m, a0, d1);                              /* $5068 bsr $50B4 */
            if (d7 & 0x0100)                                     /* $506C btst #8,d7 */
                fim_anim_set_frame(m, a0, d0);                   /* $5070 bne $8642 */
            else
                fim_anim_publish(m, a0);                         /* $5074 bra $B4EC */
        }
        a0 += 0x80;                               /* $5078 lea $80(a0),a0 / bra $501A */
    }
}

/* $47D4: mounts page $C320 (palettes, art, text, and objects). */
static void fim_page_build(GaMachine *m) {
    u32 a0 = ga_read32(m, 0x13A2Cu + (u32)(s32)(s16)ga_read16(m, 0xFFC320));   /* $47D4..$47E0 */
    u32 a5 = 0xFFC000;                            /* $47E2 */
    int d7;
    for (d7 = 3; d7 >= 0; d7--) {                 /* $47E6 moveq #3,d7 / dbra $4808 */
        u8 d0 = ga_read8(m, a0++);                /* $47E8/$47EA */
        if (d0 == 0xFF) {                         /* $47EC */
            a5 += 0x20;                           /* $47F2 */
            continue;
        }
        {
            u32 a6 = ga_read32(m, 0x389E8u + (u32)(u16)(d0 << 2));   /* $47F8 jsr $1373E */
            int i;
            a6 += 2;                              /* $47FE addq.l #2,a6 */
            for (i = 0; i < 8; i++) {             /* $4800/$4802 move.l (a6)+,(a5)+ */
                ga_write32(m, a5, ga_read32(m, a6));
                a5 += 4;
                a6 += 4;
            }
        }
    }
    for (;;) {                                    /* $480C: page art */
        u16 w = ga_read16(m, a0); a0 += 2;        /* $480C move.w (a0)+,d7 */
        u16 d0;
        u32 cmd;
        if (w == 0)                               /* $480E beq $482E */
            break;
        cmd = fim_cmd_fix(w);                     /* $4810 bsr $9954 */
        ga_vdp_ctrl(m, (u16)(cmd >> 16));         /* $4814 */
        ga_vdp_ctrl(m, (u16)cmd);
        d0 = ga_read16(m, a0); a0 += 2;           /* $481A */
        /* $481C move.l a0,-(a7); $481E jsr $1374C: a0 = $13758(d0.w) */
        fim_nemesis_vdp(m, ga_read32(m, 0x13758u + (u32)(s32)(s16)d0));   /* $4824 jsr $2E60 */
        /* $482A movea.l (a7)+,a0 */
    }
    {
        int n = (s16)ga_read16(m, a0); a0 += 2;   /* $482E move.w (a0)+,d7 */
        do {
            u32 a1 = ga_read32(m, a0); a0 += 4;   /* $4830 movea.l (a0)+,a1 */
            (void)fim_text_block(m, a1);          /* $4836 bsr $484C */
            n = (s16)(n - 1);
        } while ((u16)n != 0xFFFF);               /* $483E dbra d7,$4830 */
    }
    fim_page_objects(m, 0xFFD000, a0);            /* $4842..$4848 bra $501A (a5 = a0) */
}

void ga_mode_11(GaMachine *m) {
    if (m->ram[0xC172] & 0x80) {                  /* $46C2 bset #7,$C172 / beq $474C */
        u16 c = (u16)(ga_read16(m, 0xFFC180) - 1);
        ga_write16(m, 0xFFC180, c);               /* $46CC subq.w #1,$C180 */
        if (c != 0) {                             /* $46D0 bne $4728 */
            ga_wait_vblank(m);                    /* $4728 jmp $CBC */
            return;
        }
        {
            int i;
            for (i = 0; i < 0x20; i++)            /* $46D2..$46E0: $C000 = $0EEE */
                ga_write32(m, 0xFFC000 + (u32)i * 4, 0x0EEE0EEEu);
        }
        fim_fade3(m);                             /* $46E4 bsr $4738 */
        if (ga_read16(m, 0xFFC320) == 0x004C) {   /* $46E8 cmpi.w #$4C,$C320 / beq $472C */
            ga_fade_to_black(m);                  /* $472C bsr $3068 */
            ga_write16(m, 0xFFC170, 0x0030);      /* $4730: modo 12 */
            return;                               /* $4736 rts */
        }
        fim_sprites_clear(m);                     /* $46F2 bsr $2B1E */
        ga_stage_plan_a_fill(m);                  /* $46F6 bsr $2B42 */
        fim_nemesis_ram(m, 0x7A25A, 0xFF8000);    /* $46FA..$4706 bsr $2E72 */
        fim_page_build(m);                        /* $470A bsr $47D4 */
        ga_stage_objects_run(m);                  /* $470E jsr $B662 */
        ga_write16(m, 0xFFC000, 0x0000);          /* $4714 */
        fim_fade3(m);                             /* $471A bsr $4738 */
        ga_write16(m, 0xFFC180, 0x0258);          /* $471E */
        ga_write16(m, 0xFFC320, (u16)(ga_read16(m, 0xFFC320) + 4));   /* $4724 */
        ga_wait_vblank(m);                        /* $4728 jmp $CBC */
        return;
    }
    m->ram[0xC172] |= 0x80;
    /* $474C ori.w #$700,sr */
    ga_vdp_vblank_off(m);                         /* $4750 bsr $2C84 */
    ga_clear_c000(m);                             /* $4754 bsr $2DA6 */
    ga_vdp_clear_screen(m);                       /* $4758 bsr $D40 */
    ga_vdp_hscroll_cell(m);                       /* $475C bsr $2C94 */
    ga_vdp_ctrl(m, 0x8700);                       /* $4760: R7 = 0 */
    ga_stage_sound_cmd(m, 0x8E);                  /* $4768/$476A bsr $345E */
    ga_write16(m, 0xFFC320, 0);                   /* $476E clr.w $C320 */
    ga_write16(m, 0xFFC180, 0x0258);              /* $4772 */
    fim_font_setup(m);                            /* $4778 bsr $469E */
    ga_write16(m, 0xFFC000, 0x0000);              /* $477C */
    (void)fim_emit(m, 0x46A00003u, 0x17AA9);      /* $4782..$4790 bsr $2E12 (d6 = 0) */
    ga_write32(m, 0xFFC218, 0);                   /* $4794 clr.l $C218 */
    ga_write32(m, 0xFFC21C, 0);                   /* $4798 clr.l $C21C */
    ga_vblank_mode1_scrolls(m);                   /* $479C bsr $3FEE */
    /* $47A0 andi.w #$F8FF,sr */
    ga_vdp_vblank_on(m);                          /* $47A4 bsr $2C7C */
    ga_cram_lerp(m);                              /* $47A8 bra $2FBE */
}

/* ------------------------------------------------------------------ */
/* Mode 12 ($63EC): the final scene (the heroes, the crowd, and the fireworks)    */
/* ------------------------------------------------------------------ */
/* The objects in this scene are types $58..$5F from table $B76C, whose
 * handlers are located alongside the mode ($6650..$6B8A). The port dispatcher
 * (ga_objects.c, $B662) does not yet know about them, so the mode uses a faithful
 * copy of $B662 (fim_objects_run) to dispatch them. If the shared dispatcher
 * starts calling ga_obj_type58.. from here, the copy will be removed. */

/* $8460: arte do personagem d0 (tabela $8484, 12 bytes por personagem). */
static void fim_player_art(GaMachine *m, u32 a0, u16 d0) {
    u32 a6 = 0x8484u + (u32)d0 * 12u;             /* $8464 mulu #$C / $8468 lea $8484(pc,d0.w) */
    ga_write32(m, a0 + 0x0E, ga_read32(m, a6));   /* $846C */
    ga_write32(m, a0 + 0x78, ga_read32(m, a6 + 4));   /* $8470 */
    ga_write32(m, a0 + 0x74, ga_read32(m, a6 + 8));   /* $8474 */
    ga_write16(m, a0 + 0x7C, 0x007C);             /* $8478 */
}

/* $6B66: builds a sprite frame in RAM (a2) from the table a1
 * indexed by $C33E: [n] and n+1 cells (Y 0, size 0, attribute
 * 1:(a3)+, X 0). */
static void fim_cells_build(GaMachine *m, u32 a1, u32 a2) {
    u16 d0 = (u16)(ga_read16(m, 0xFFC33E) << 2);  /* $6B66..$6B6C */
    u32 a3 = ga_read32(m, a1 + (u32)(s32)(s16)d0);   /* $6B6E */
    d0 = (u16)((d0 & 0xFF00) | ga_read8(m, a3++));   /* $6B72 move.b (a3)+,d0 */
    m->ram[a2 & 0xFFFF] = (u8)d0;                 /* $6B74 */
    a2 += 3;                                      /* $6B76 */
    do {
        m->ram[a2++ & 0xFFFF] = 0;                /* $6B78 */
        m->ram[a2++ & 0xFFFF] = 0;                /* $6B7A */
        m->ram[a2++ & 0xFFFF] = 1;                /* $6B7C */
        m->ram[a2++ & 0xFFFF] = ga_read8(m, a3++);   /* $6B80 */
        m->ram[a2++ & 0xFFFF] = 0;                /* $6B82 */
        d0 = (u16)(d0 - 1);
    } while (d0 != 0xFFFF);                       /* $6B84 dbra d0 */
}

/* $6B8A: adds d7 to the Y of each cell in frame +$A and copies the X from the
 * position table $C341 (4-byte chunks, centered by the count). */
static void fim_cells_move(GaMachine *m, u32 a0, u8 d7) {
    u32 a1 = ga_read32(m, a0 + 0x0A);             /* $6B8A */
    u16 d0 = ga_read8(m, a1);                     /* $6B8E/$6B90 */
    u16 d1 = d0;                                  /* $6B92 */
    u16 d2;
    u32 a2;
    a1 += 3;                                      /* $6B94 */
    d1 = (u16)((u16)(d1 + 1) >> 1);               /* $6B96/$6B98 */
    d2 = (u16)(0x000A - d1);                      /* $6B9A/$6B9C */
    d2 = (u16)(d2 << 2);                          /* $6B9E/$6BA0 */
    a2 = 0xFFC341u + (u32)(s32)(s16)d2;           /* $6BA2/$6BA6 */
    do {
        ga_write8(m, a1, (u8)(ga_read8(m, a1) + d7));   /* $6BA8 add.b d7,(a1) */
        a1 += 4;                                  /* $6BAA */
        ga_write8(m, a1, ga_read8(m, a2));        /* $6BAC move.b (a2),(a1)+ */
        a1++;
        a2 += 4;                                  /* $6BAE */
        d0 = (u16)(d0 - 1);
    } while (d0 != 0xFFFF);                       /* $6BB0 dbra d0 */
}

/* $6650 (type $58, $D000): the front hero. Walks up to X $E0 and waits for
 * the other ($D098 = $148); after the wave ($C32C/$C33C) releases the 3 balloons
 * ($5A in $D580..) and, every 3 steps of the cycle, the fireworks ($5C). */
void ga_obj_type58(GaMachine *m, u32 a0) {
    if (ga_read16(m, 0xFFC32C) != 0) {            /* $6650 tst.w $C32C / beq $66EA */
        u8 d0;
        if (ga_read16(m, 0xFFC33C) != 0) {        /* $6658 tst.w $C33C / beq $6666 */
            ga_write16(m, 0xFFC33C, (u16)(ga_read16(m, 0xFFC33C) - 1));   /* $665E */
            d0 = 1;                               /* $6662 */
        } else {
            ga_write16(m, 0xFFC32C, 0x0002);      /* $6666 */
            d0 = 0;                               /* $666C */
        }
        m->ram[(a0 + 0x14) & 0xFFFF] = d0;        /* $666E */
        fim_anim_set_frame(m, a0, 0x34);          /* $6672/$6674 bsr $8642 */
        {
            u32 a1 = 0xFFD580;                    /* $6678 */
            if (m->ram[a1 & 0xFFFF] != 0)         /* $667C tst.b (a1) / bne $66E8 */
                return;
            m->ram[(a1 + 0x000) & 0xFFFF] = 0x5A; /* $6680 */
            m->ram[(a1 + 0x080) & 0xFFFF] = 0x5A; /* $6686 */
            m->ram[(a1 + 0x100) & 0xFFFF] = 0x5A; /* $668C */
            ga_write16(m, a1 + 0x018, 0x010C);    /* $6692 */
            ga_write16(m, a1 + 0x098, 0x010C);    /* $6698 */
            ga_write16(m, a1 + 0x118, 0x010C);    /* $669E */
            ga_write16(m, a1 + 0x01C, 0x00D4);    /* $66A4 */
            ga_write16(m, a1 + 0x09C, 0x0128);    /* $66AA */
            ga_write16(m, a1 + 0x11C, 0x015A);    /* $66B0 */
            ga_write16(m, a1 + 0x020, 0x0080);    /* $66B6 */
            ga_write16(m, a1 + 0x0A0, 0x0080);    /* $66BC */
            ga_write16(m, a1 + 0x120, 0x0080);    /* $66C2 */
            ga_write16(m, a1 + 0x060, 0x0000);    /* $66C8 */
            ga_write16(m, a1 + 0x0E0, 0x0001);    /* $66CE */
            ga_write16(m, a1 + 0x160, 0x0002);    /* $66D4 */
            ga_write16(m, a1 + 0x088, 0);         /* $66DA clr.w $88(a1) */
            m->ram[(a1 + 0x097) & 0xFFFF] = 0;    /* $66DE clr.b $97(a1) */
            ga_sound_cmd6(m, 0xAE);               /* $66E2/$66E4 bsr $34C8 */
        }
        return;
    }
    if (ga_read16(m, 0xFFC32A) != 0) {            /* $66EA tst.w $C32A / beq $6728 */
        u8 was = m->ram[a0 & 0xFFFF];
        m->ram[a0 & 0xFFFF] = (u8)(was | 0x80);   /* $66F0 bset #7,(a0) */
        if (!(was & 0x80))                        /* $66F6 bne $66FE */
            fim_anim_init(m, a0, 0);              /* $66F8/$66FA bsr $85B4 */
        fim_anim_advance(m, a0, 0);               /* $66FE/$6700 bsr $85BE */
        if (ga_read16(m, a0 + 0x1C) != 0x00E0) {  /* $6704 cmpi.w #$E0,$1C / bne $6722 */
            ga_write16(m, a0 + 0x1C, (u16)(ga_read16(m, a0 + 0x1C) + 1));   /* $6722 */
            return;
        }
        if (ga_read16(m, a0 + 0x98) != 0x0148)    /* $670C cmpi.w #$148,$98(a0) / bne rts */
            return;
        ga_write16(m, 0xFFC32C, 0x0001);          /* $6714 */
        ga_write16(m, 0xFFC33C, 0x003C);          /* $671A */
        return;
    }
    if (ga_read16(m, a0 + 0x60) == 0) {           /* $6728 tst.w $60 / bne $6754 */
        ga_write16(m, a0 + 0x1C, (u16)(ga_read16(m, a0 + 0x1C) + 1));   /* $672E */
        if (ga_read16(m, a0 + 0x1C) != 0x00B0) {  /* $6732 cmpi.w #$B0 / beq $6746 */
            m->ram[(a0 + 0x62) & 0xFFFF] = 0x1E;  /* $673A */
            fim_anim_advance(m, a0, 0);           /* $6740/$6742 bra $85BE */
            return;
        }
        goto l_6746;
    }
    if (--m->ram[(a0 + 0x62) & 0xFFFF] != 0)      /* $6754 subq.b #1,$62 / bne rts */
        return;
    m->ram[(a0 + 0x62) & 0xFFFF] = 0x0F;          /* $675A */
    if (ga_read16(m, 0xFFC320) != 0)              /* $6760 tst.w $C320 / bne $6746 */
        goto l_6746;
    if (m->ram[0xD580] == 0) {                    /* $6766 tst.b $D580 / bne $6782 */
        if (ga_read16(m, 0xFFC33E) == 0x0015) {   /* $676C cmpi.w #$15,$C33E / bne $677C */
            ga_write16(m, 0xFFC32A, 0xFFFF);      /* $6774 */
            return;
        }
        m->ram[0xD580] = 0x5C;                    /* $677C: fogos */
    }
    m->ram[(a0 + 0x14) & 0xFFFF] = m->ram[(a0 + 0x63) & 0xFFFF];   /* $6784 */
    fim_anim_set_frame(m, a0, 0x20);              /* $6782/$678A bsr $8642 */
    m->ram[(a0 + 0x63) & 0xFFFF] = (u8)((m->ram[(a0 + 0x63) & 0xFFFF] + 1) & 3);   /* $678E/$6792 */
    if (m->ram[(a0 + 0x63) & 0xFFFF] != 0)        /* $6798 bne rts */
        return;
    ga_write16(m, 0xFFC320, 0xFFFF);              /* $679A */
    return;
l_6746:
    fim_anim_reset(m, a0, 0);                     /* $6746/$6748 bsr $863E */
    ga_write16(m, a0 + 0x60, 0xFFFF);             /* $674C */
}

/* $67A2 (type $59, $D080/$D100): companions. They signal at the end and walk
 * until +$66 / Y $148. */
void ga_obj_type59(GaMachine *m, u32 a0) {
    u16 d0 = ga_read16(m, 0xFFC32C);              /* $67A2 */
    if (d0 != 0) {                                /* $67A6 beq $67BA */
        if (d0 == 2)                              /* $67A8 cmpi.w #2 / bne $67B0 */
            d0 = 0;                               /* $67AE */
        m->ram[(a0 + 0x14) & 0xFFFF] = (u8)d0;    /* $67B0 */
        fim_anim_set_frame(m, a0, 0x34);          /* $67B4/$67B6 bra $8642 */
        return;
    }
    if (ga_read16(m, 0xFFC32A) == 0)              /* $67BA tst.w $C32A / beq rts */
        return;
    if (ga_read16(m, a0 + 0x62) == 0) {           /* $67C0 tst.w $62 / bne $67F2 */
        u16 t = (u16)(ga_read16(m, a0 + 0x60) - 1);
        ga_write16(m, a0 + 0x60, t);              /* $67C6 subq.w #1,$60 */
        if (t != 0)                               /* $67CA bne rts */
            return;
        ga_write16(m, a0 + 0x60, 0x0010);         /* $67CC */
        if (m->ram[(a0 + 0x64) & 0xFFFF] != 3) {  /* $67D2 cmpi.b #3,$64 / beq $67EC */
            m->ram[(a0 + 0x14) & 0xFFFF] = m->ram[(a0 + 0x64) & 0xFFFF];   /* $67DC */
            fim_anim_set_frame(m, a0, 0x44);      /* $67DA/$67E2 bsr $8642 */
            m->ram[(a0 + 0x64) & 0xFFFF]++;       /* $67E6 */
            return;
        }
        ga_write16(m, a0 + 0x62, 0xFFFF);         /* $67EC */
    }
    {
        u8 was = m->ram[a0 & 0xFFFF];
        m->ram[a0 & 0xFFFF] = (u8)(was | 0x80);   /* $67F2 bset #7,(a0) */
        if (!(was & 0x80))                        /* $67F8 bne $6800 */
            fim_anim_init(m, a0, 0);              /* $67FA/$67FC bsr $85B4 */
    }
    fim_anim_advance(m, a0, 0);                   /* $6800/$6802 bsr $85BE */
    if (ga_read16(m, a0 + 0x66) != ga_read16(m, a0 + 0x1C))   /* $6806..$680E */
        ga_write16(m, a0 + 0x1C, (u16)(ga_read16(m, a0 + 0x1C) + 1));   /* $6810 */
    if (ga_read16(m, a0 + 0x18) != 0x0148)        /* $6814 cmpi.w #$148,$18 / beq rts */
        ga_write16(m, a0 + 0x18, (u16)(ga_read16(m, a0 + 0x18) + 1));   /* $681C */
}

/* $6822 (type $5A, $D580..$D680): the 3 balloons. Rise (Y -4) until $50, then
 * fall with gravity (+$28 += $C00) until $E0; the first to reach touches $A4. */
void ga_obj_type5A(GaMachine *m, u32 a0) {
    if (m->ram[(a0 + 0x60) & 0xFFFF] == 0) {      /* $6822 tst.b $60 / bne $6856 */
        ga_write32(m, a0 + 0x0A, 0x000173CAu);    /* $6828 */
        ga_write16(m, a0 + 0x18, (u16)(ga_read16(m, a0 + 0x18) - 4));   /* $6830 */
        if (ga_read16(m, a0 + 0x18) < 0x0050)     /* $6834 cmpi.w #$50 / bcc rts */
            m->ram[(a0 + 0x60) & 0xFFFF] = 0xFF;  /* $683C */
        return;
    }
    {
        u8 was = m->ram[a0 & 0xFFFF];
        m->ram[a0 & 0xFFFF] = (u8)(was | 0x80);   /* $6856 bset #7,(a0) */
        if (!(was & 0x80)) {                      /* $685C bne $6890 */
            u16 d0;
            ga_write16(m, a0 + 0x08, 0x0140);     /* $685E */
            m->ram[(a0 + 0x17) & 0xFFFF] = 0x40;  /* $6864 */
            d0 = m->ram[(a0 + 0x61) & 0xFFFF];    /* $686A/$686C */
            d0 = (u16)(d0 * 6);                   /* $6870..$6876: d0*2, d1 = d0, d0*2 + d1 */
            ga_write16(m, a0 + 0x1C, ga_read16(m, 0x6844u + d0));       /* $6878 */
            ga_write32(m, a0 + 0x0A, ga_read32(m, 0x6846u + d0));       /* $687E */
            ga_write32(m, a0 + 0x28, 0x00010000u);                      /* $6884 */
            ga_write16(m, a0 + 0x1A, 0);                                /* $688C */
        }
    }
    if (ga_read16(m, a0 + 0x18) < 0x00E0) {       /* $6890 cmpi.w #$E0,$18 / bcc $68AC */
        u32 d0 = ga_read32(m, a0 + 0x28);         /* $6898 */
        ga_write32(m, a0 + 0x18, ga_read32(m, a0 + 0x18) + d0);   /* $689C */
        d0 += 0x00000C00u;                        /* $68A0 */
        ga_write32(m, a0 + 0x28, d0);             /* $68A6 */
        return;
    }
    if (ga_read16(m, 0xFFC332) != 0)              /* $68AC tst.w $C332 / bne rts */
        return;
    ga_write16(m, 0xFFC332, (u16)(ga_read16(m, 0xFFC332) + 1));   /* $68B2 */
    ga_sound_cmd6(m, 0xA4);                       /* $68B6/$68B8 bsr $34C8 */
}

/* $68BE (type $5B, $D200): the horse/ride that enters from the right until X
 * $180, waits for the balloon ($D59C >= $154) and jumps 5 times; at the end exits at $1F0. */
void ga_obj_type5B(GaMachine *m, u32 a0) {
    if (ga_read16(m, 0xFFC32A) != 0) {            /* $68BE tst.w $C32A / beq $68F2 */
        u8 was = m->ram[a0 & 0xFFFF];
        m->ram[a0 & 0xFFFF] = (u8)(was | 0x80);   /* $68C4 bset #7,(a0) */
        if (!(was & 0x80)) {                      /* $68CA bne $68D8 */
            m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;   /* $68CC */
            fim_anim_init(m, a0, 0);              /* $68D2/$68D4 bsr $85B4 */
        }
        fim_anim_advance(m, a0, 0);               /* $68D8/$68DA bsr $85BE */
        ga_write16(m, a0 + 0x1C, (u16)(ga_read16(m, a0 + 0x1C) + 1));   /* $68DE */
        if (ga_read16(m, a0 + 0x1C) >= 0x01F0)    /* $68E2 cmpi.w #$1F0 / bcs rts */
            ga_write16(m, a0 + 0x1C, 0x01F0);     /* $68EA */
        return;
    }
    if (ga_read16(m, a0 + 0x60) == 0) {           /* $68F2 tst.w $60 / bne $691C */
        ga_write16(m, a0 + 0x1C, (u16)(ga_read16(m, a0 + 0x1C) - 1));   /* $68F8 */
        if (ga_read16(m, a0 + 0x1C) != 0x0180) {  /* $68FC cmpi.w #$180 / beq $690A */
            fim_anim_advance(m, a0, 0);           /* $6904/$6906 bra $85BE */
            return;
        }
        goto l_690a;
    }
    if (ga_read16(m, a0 + 0x64) == 0) {           /* $691C tst.w $64 / bne $693A */
        if (ga_read16(m, 0xFFD59C) < 0x0154)      /* $6922 cmpi.w #$154,$D59C / bcs rts */
            return;
        ga_write16(m, a0 + 0x64, 1);              /* $692A/$692C */
        m->ram[(a0 + 0x62) & 0xFFFF] = 1;         /* $6930 */
        ga_write16(m, a0 + 0x66, 0x0005);         /* $6934 */
    }
    if (--m->ram[(a0 + 0x62) & 0xFFFF] != 0)      /* $693A subq.b #1,$62 / bne rts */
        return;
    m->ram[(a0 + 0x62) & 0xFFFF] = 7;             /* $6940 */
    {
        u16 t = (u16)(ga_read16(m, a0 + 0x66) - 1);
        ga_write16(m, a0 + 0x66, t);              /* $6946 subq.w #1,$66 */
        if (t == 0)                               /* $694A beq $690A */
            goto l_690a;
    }
    m->ram[(a0 + 0x14) & 0xFFFF] = m->ram[(a0 + 0x63) & 0xFFFF];   /* $694E */
    fim_anim_set_frame(m, a0, 0x08);              /* $694C/$6954 bsr $8642 */
    m->ram[(a0 + 0x63) & 0xFFFF] = (u8)((m->ram[(a0 + 0x63) & 0xFFFF] + 1) & 3);   /* $6958/$695C */
    return;
l_690a:
    fim_anim_reset(m, a0, 0x08);                  /* $690A/$690C bsr $863E */
    ga_write16(m, a0 + 0x60, 0xFFFF);             /* $6910 */
    ga_write16(m, a0 + 0x64, 0);                  /* $6916 */
}

/* $6964 (type $5C, $D580): the rocket. Follows the hero ($D000, table $6A24
 * per frame +$14), rises in an arc ($C322) and upon passing X $17C turns into
 * the explosion ($5D in +$80); then descends diagonally and releases the two letters
 * ($5E/$5F in +$100/+$180). */
void ga_obj_type5C(GaMachine *m, u32 a0) {
    if (ga_read16(m, 0xFFC324) != 0) {            /* $6964 tst.w $C324 / beq $69A0 */
        if (ga_read16(m, a0 + 0x60) != 0) {       /* $696A tst.w $60 / beq $697C */
            u16 t = (u16)(ga_read16(m, a0 + 0x60) - 1);
            ga_write16(m, a0 + 0x60, t);          /* $6970 subq.w #1,$60 */
            if (t != 0)                           /* $6974 bne rts */
                return;
            ga_write16(m, a0, 0);                 /* $6976 clr.w (a0) */
            return;
        }
        ga_write16(m, a0 + 0x18, (u16)(ga_read16(m, a0 + 0x18) - 5));   /* $697C */
        ga_write16(m, a0 + 0x1C, (u16)(ga_read16(m, a0 + 0x1C) - 5));   /* $6980 */
        if (ga_read16(m, a0 + 0x1C) >= 0x0110)    /* $6984 cmpi.w #$110 / bcc rts */
            return;
        ga_write16(m, a0 + 0x60, 0x0004);         /* $698C */
        m->ram[(a0 + 0x100) & 0xFFFF] = 0x5E;     /* $6992 */
        m->ram[(a0 + 0x180) & 0xFFFF] = 0x5F;     /* $6998 */
        return;
    }
    if (ga_read16(m, 0xFFC322) != 0) {            /* $69A0 tst.w $C322 / beq $69E8 */
        u32 d0;
        u8 was = m->ram[a0 & 0xFFFF];
        m->ram[a0 & 0xFFFF] = (u8)(was | 0x80);   /* $69A6 bset #7,(a0) */
        if (!(was & 0x80)) {                      /* $69AC bne $69BC */
            ga_write32(m, a0 + 0x28, 0xFFFF0000u);   /* $69AE */
            ga_sound_cmd6(m, 0xAD);               /* $69B6/$69B8 bsr $34C8 */
        }
        ga_write16(m, a0 + 0x1C, (u16)(ga_read16(m, a0 + 0x1C) + 3));   /* $69BC */
        d0 = ga_read32(m, a0 + 0x28);             /* $69C0 */
        ga_write32(m, a0 + 0x18, ga_read32(m, a0 + 0x18) + d0);   /* $69C4 */
        d0 += 0x00001200u;                        /* $69C8 */
        ga_write32(m, a0 + 0x28, d0);             /* $69CE */
        if (ga_read16(m, a0 + 0x1C) < 0x017C)     /* $69D2 cmpi.w #$17C / bcs rts */
            return;
        ga_write16(m, 0xFFC324, 0xFFFF);          /* $69DA */
        m->ram[(a0 + 0x80) & 0xFFFF] = 0x5D;      /* $69E0 */
        return;
    }
    {
        u32 a1 = 0xFFD000;                        /* $69F6 */
        u16 d0 = (u16)(m->ram[(a1 + 0x14) & 0xFFFF] << 2);   /* $69FA..$6A02 */
        ga_write32(m, a0 + 0x0A, 0xFFFFC420u);    /* $69E8: frame in RAM ($C420) */
        ga_write16(m, a0 + 0x20, 0x0010);         /* $69F0 */
        ga_write16(m, a0 + 0x18, (u16)(ga_read16(m, 0x6A24u + d0) + ga_read16(m, a1 + 0x18)));   /* $6A04..$6A0C */
        ga_write16(m, a0 + 0x1C, (u16)(ga_read16(m, 0x6A26u + d0) + ga_read16(m, a1 + 0x1C)));   /* $6A10..$6A18 */
        ga_write16(m, 0xFFC322, ga_read16(m, 0xFFC320));     /* $6A1C */
    }
}

/* $6A34 (type $5D): the explosion flash, $C frames. */
void ga_obj_type5D(GaMachine *m, u32 a0) {
    u8 was = m->ram[a0 & 0xFFFF];
    u16 t;
    m->ram[a0 & 0xFFFF] = (u8)(was | 0x80);       /* $6A34 bset #7,(a0) */
    if (!(was & 0x80)) {                          /* $6A3A bne $6A6E */
        ga_sound_cmd6(m, 0x94);                   /* $6A3C/$6A3E bsr $34C8 */
        ga_write16(m, a0 + 0x08, 0x0138);         /* $6A42 */
        ga_write32(m, a0 + 0x0A, 0x000171A6u);    /* $6A48 */
        ga_write16(m, a0 + 0x18, 0x0120);         /* $6A50 */
        ga_write16(m, a0 + 0x1C, 0x0184);         /* $6A56 */
        ga_write16(m, a0 + 0x20, 0x0018);         /* $6A5C */
        m->ram[(a0 + 0x17) & 0xFFFF] = 0x40;      /* $6A62 */
        ga_write16(m, a0 + 0x60, 0x000C);         /* $6A68 */
    }
    t = (u16)(ga_read16(m, a0 + 0x60) - 1);
    ga_write16(m, a0 + 0x60, t);                  /* $6A6E subq.w #1,$60 */
    if (t == 0)                                   /* $6A72 bne rts */
        ga_write16(m, a0, 0);                     /* $6A74 clr.w (a0) */
}

/* $6A7A (type $5E): the top letters (frame in RAM $FF8000) that fall and
 * spread across the positions of $C340 (summed from $391E8 per frame). */
void ga_obj_type5E(GaMachine *m, u32 a0) {
    u8 was = m->ram[a0 & 0xFFFF];
    m->ram[a0 & 0xFFFF] = (u8)(was | 0x80);       /* $6A7A bset #7,(a0) */
    if (!(was & 0x80)) {                          /* $6A80 bne $6AB8 */
        int i;
        ga_sound_cmd6(m, 0xA4);                   /* $6A82/$6A84 bsr $34C8 */
        for (i = 0; i < 0x14; i++)                /* $6A88..$6A90: $C340, 20 longs */
            ga_write32(m, 0xFFC340 + (u32)i * 4, 0);
        ga_write32(m, a0 + 0x0A, 0x00FF8000u);    /* $6A94 */
        ga_write16(m, a0 + 0x18, 0x00B8);         /* $6A9C */
        ga_write16(m, a0 + 0x1C, 0x011C);         /* $6AA2 */
        fim_cells_build(m, 0x39002, 0xFF8000);    /* $6AA8..$6AB4 bsr $6B66 */
    }
    if (ga_read16(m, 0xFFC326) != 0)              /* $6AB8 tst.w $C326 / bne rts */
        return;
    {
        u32 a1 = 0x391E8, a2 = 0xFFC340;          /* $6AC0/$6AC6 */
        int i;
        for (i = 0; i < 0x14; i++) {              /* $6ACA..$6AD0: (a2)+ += (a1)+ */
            ga_write32(m, a2, ga_read32(m, a2) + ga_read32(m, a1));
            a1 += 4;
            a2 += 4;
        }
    }
    fim_cells_move(m, a0, 0xFF);                  /* $6AD4/$6AD6 bra $6B8A (d7 = $FF) */
}

/* $6ADA (type $5F): the bottom letters ($FF8100). Rise 1 per frame ($E
 * times), wait $D2 frames ($C326) and exit to the right with the $5E; the
 * last to exit zeroes the script ($C320..$C328) and advances the $C33E. */
void ga_obj_type5F(GaMachine *m, u32 a0) {
    u8 was = m->ram[a0 & 0xFFFF];
    m->ram[a0 & 0xFFFF] = (u8)(was | 0x80);       /* $6ADA bset #7,(a0) */
    if (!(was & 0x80)) {                          /* $6AE0 bne $6B0C */
        ga_write32(m, a0 + 0x0A, 0x00FF8100u);    /* $6AE2 */
        ga_write16(m, a0 + 0x18, 0x00B8);         /* $6AEA */
        ga_write16(m, a0 + 0x1C, 0x011C);         /* $6AF0 */
        ga_write16(m, a0 + 0x60, 0x000E);         /* $6AF6 */
        fim_cells_build(m, 0x39056, 0xFF8100);    /* $6AFC..$6B08 bsr $6B66 */
    }
    if (ga_read16(m, 0xFFC328) != 0) {            /* $6B0C tst.w $C328 / beq $6B3A */
        ga_write16(m, a0 + 0x1C, (u16)(ga_read16(m, a0 + 0x1C) + 8));   /* $6B12 */
        ga_write16(m, a0 - 0x64, (u16)(ga_read16(m, a0 - 0x64) + 8));   /* $6B16 addq.w #8,-$64(a0) */
        if (ga_read16(m, a0 + 0x1C) < 0x0210)     /* $6B1A cmpi.w #$210 / bcs rts */
            return;
        ga_write16(m, a0, 0);                     /* $6B22 clr.w (a0) */
        ga_write16(m, a0 - 0x80, 0);              /* $6B24 clr.w -$80(a0) */
        ga_write32(m, 0xFFC320, 0);               /* $6B28 */
        ga_write32(m, 0xFFC324, 0);               /* $6B2C */
        ga_write16(m, 0xFFC328, 0);               /* $6B30 */
        ga_write16(m, 0xFFC33E, (u16)(ga_read16(m, 0xFFC33E) + 1));   /* $6B34 */
        return;
    }
    if (ga_read16(m, 0xFFC326) != 0) {            /* $6B3A tst.w $C326 / beq $6B52 */
        u16 t = (u16)(ga_read16(m, 0xFFC326) - 1);
        ga_write16(m, 0xFFC326, t);               /* $6B40 */
        if (t != 0)                               /* $6B44 bne rts */
            return;
        ga_write16(m, 0xFFC326, 0xFFFF);          /* $6B46/$6B48 */
        ga_write16(m, 0xFFC328, 0xFFFF);          /* $6B4C */
        return;
    }
    fim_cells_move(m, a0, 0x01);                  /* $6B52/$6B54 bsr $6B8A (d7 = 1) */
    {
        u16 t = (u16)(ga_read16(m, a0 + 0x60) - 1);
        ga_write16(m, a0 + 0x60, t);              /* $6B58 subq.w #1,$60 */
        if (t == 0)                               /* $6B5C bne rts */
            ga_write16(m, 0xFFC326, 0x00D2);      /* $6B5E */
    }
}

/* --- faithful copy of the $B662 object engine (to dispatch $58..$5F) --- */

/* Table $B76C restricted to what exists in mode 12; $00 ($B70E) and $1F
 * ($B76A) are `rts`. Another type here is an unhandled state: marks as the
 * shared dispatcher does with the pending ones. */
static void fim_obj_handler(GaMachine *m, u32 a0) {
    switch (m->ram[a0 & 0xFFFF] & 0x7F) {
    case 0x00: case 0x1F: break;                  /* $B70E / $B76A: rts */
    case 0x58: ga_obj_type58(m, a0); break;       /* $6650 */
    case 0x59: ga_obj_type59(m, a0); break;       /* $67A2 */
    case 0x5A: ga_obj_type5A(m, a0); break;       /* $6822 */
    case 0x5B: ga_obj_type5B(m, a0); break;       /* $68BE */
    case 0x5C: ga_obj_type5C(m, a0); break;       /* $6964 */
    case 0x5D: ga_obj_type5D(m, a0); break;       /* $6A34 */
    case 0x5E: ga_obj_type5E(m, a0); break;       /* $6A7A */
    case 0x5F: ga_obj_type5F(m, a0); break;       /* $6ADA */
    default: m->stage_player_states_vistos |= (1u << 11); break;
    }
}

/* $B1A6: mata o objeto; no modo $0C desconta o vivo de $D100..$D400. */
static void fim_obj_kill(GaMachine *m, u32 a0) {
    if (m->ram[0xC173] == 0x0C && a0 >= 0xFFD100 && a0 <= 0xFFD400) {   /* $B1A6..$B1C2 */
        u16 c = ga_read16(m, 0xFFC26C);
        ga_write16(m, 0xFFC26C, (u16)(c - 1));    /* $B1C6 subq.w #1,$C26C */
        if (c == 0)                               /* $B1CA bcc */
            ga_write16(m, 0xFFC26C, 0);           /* $B1CC */
    }
    ga_object_kill(m, a0);                        /* $B1D0 bra $B41C */
}

/* $B17E: Y by the camera ($C204) and death outside the vertical band. */
static void fim_obj_kill_y(GaMachine *m, u32 a0) {
    u32 d0;
    if (m->ram[(a0 + 2) & 0xFFFF] & 0x01)         /* $B17E btst #0,$2 / bne rts */
        return;
    d0 = ga_read32(m, a0 + 0x18) - ga_read32(m, 0xFFC204);   /* $B186..$B190 */
    ga_write32(m, a0 + 0x18, d0);                 /* $B192 */
    if ((u16)((u16)(d0 >> 16) + 0x70) > 0x02C0)   /* $B196..$B1A0 bhi $B1A6 */
        fim_obj_kill(m, a0);
}

/* $B1D4: X by the camera ($C208) and death outside the horizontal band. */
static void fim_obj_kill_x(GaMachine *m, u32 a0) {
    u32 d0;
    if (m->ram[(a0 + 2) & 0xFFFF] & 0x01)         /* $B1D4 btst #0,$2 / bne rts */
        return;
    d0 = ga_read32(m, a0 + 0x1C) - ga_read32(m, 0xFFC208);   /* $B1DC..$B1E4 */
    ga_write32(m, a0 + 0x1C, d0);                 /* $B1E6 */
    if ((u16)((u16)(d0 >> 16) + 0xE0) > 0x0500)   /* $B1EA..$B1F4 bhi $B1A6 */
        fim_obj_kill(m, a0);
}

/* $B5CE: object cells for the SAT shadow ($C184) — copy of
 * obj_emit_cells from ga_objects.c (with the host's oam_slot_* trail). */
static void fim_emit_cells(GaMachine *m, u32 a0) {
    s16 d2 = (s16)ga_read16(m, a0 + 0x18);        /* $B5CE */
    s16 d3 = (s16)ga_read16(m, a0 + 0x1C);        /* $B5D2 */
    u32 d1 = ga_read32(m, a0 + 0x0A);             /* $B5D6 */
    u32 a1, a2, first, slot = (a0 - 0xFFD000u) >> 7;
    u16 cells;
    u8 d7;
    if (d1 == 0)                                  /* $B5DA beq rts */
        return;
    a1 = d1;
    cells = ga_read8(m, a1++);                    /* $B5E2 */
    m->ram[(a0 + 0x04) & 0xFFFF] = ga_read8(m, a1++);   /* $B5E4 */
    m->ram[(a0 + 0x05) & 0xFFFF] = ga_read8(m, a1++);   /* $B5E8 */
    a2 = 0xFF0000u + ga_read16(m, 0xFFC184);      /* $B5EC movea.w $C184,a2 */
    first = (a2 - 0xFFCB00u) >> 3;
    d7 = m->sat_link;
    do {
        s32 d0 = (s8)ga_read8(m, a1++);           /* $B5F0/$B5F2 ext.w */
        ga_write16(m, a2, (u16)(d0 + d2)); a2 += 2;   /* $B5F4/$B5F6 */
        m->ram[a2++ & 0xFFFF] = ga_read8(m, a1++);    /* $B5F8 tamanho */
        m->ram[a2++ & 0xFFFF] = d7;               /* $B5FA link */
        d7 = (u8)((d7 + 1) & 0x7F);               /* $B5FC/$B5FE */
        {
            u8 lo = ga_read8(m, a1++);            /* $B602 */
            u8 hi = ga_read8(m, a1++);            /* $B604 */
            u16 sum = (u16)(hi + m->ram[(a0 + 0x09) & 0xFFFF]);   /* $B606 add.b $9(a0),d4 */
            m->ram[(a2 + 1) & 0xFFFF] = (u8)sum;  /* $B60A */
            m->ram[a2 & 0xFFFF] = (u8)((lo + m->ram[(a0 + 0x08) & 0xFFFF] + (sum > 0xFF)) |
                                       m->ram[(a0 + 0x17) & 0xFFFF]);   /* $B60E..$B618 addx/or */
            a2 += 2;                              /* $B61A */
        }
        {
            s32 d0x = (s8)ga_read8(m, a1++);      /* $B61C/$B61E */
            d0x = (d0x + d3) & 0x1FF;             /* $B620/$B622 */
            if (d0x == 0)                         /* $B626 */
                d0x = 1;
            ga_write16(m, a2, (u16)d0x); a2 += 2; /* $B62C */
        }
    } while (cells-- != 0);                       /* $B62E dbra d1 */
    m->sat_link = d7;
    ga_write16(m, 0xFFC184, (u16)a2);             /* $B632 */
    if (slot < 64) {
        u32 last = (a2 - 0xFFCB00u) >> 3;
        m->oam_slot_first[slot] = (u8)(first > 0xFFu ? 0xFFu : first);
        m->oam_slot_count[slot] = (u8)((last > first && last <= 0xFFu) ? last - first : 0);
    }
}

/* $B506: priority list in $FF6000 (256 buckets of $20, per +$20) and
 * back-to-front emission. Copy of obj_build_list from ga_objects.c. */
static void fim_build_list(GaMachine *m) {
    u32 i;
    int pass;
    for (i = 0; i < 0x100; i++)                   /* $B506..$B516 */
        m->ram[(0x6000 + i * 0x20) & 0xFFFF] = 0;
    for (i = 0; i < 64; i++) {
        m->oam_slot_first[i] = 0xFF; m->oam_frame = m->frames;
        m->oam_slot_count[i] = 0;
    }
    for (i = 0; i < 64; i++) {                    /* $B51A..$B57E */
        u32 a0 = 0xFFD000 + i * 0x80, bucket, cnt;
        if (!m->ram[a0 & 0xFFFF])                 /* $B52C */
            continue;
        if (m->ram[(a0 + 0x02) & 0xFFFF] & 0x80)  /* $B530 */
            continue;
        if ((u16)(ga_read16(m, a0 + 0x18) - 0x70) > 0x130)   /* $B538..$B546 bhi */
            continue;
        {
            u16 d4 = (u16)(ga_read16(m, a0 + 0x1C) - 0x20);  /* $B548..$B54E */
            if (d4 >= 0x1E0 || d4 < 0x20)         /* $B552/$B558 */
                continue;
        }
        bucket = 0x6000u + (((u32)ga_read16(m, a0 + 0x20) & 0x1FEu) << 4);   /* $B55E..$B568 */
        cnt = m->ram[bucket & 0xFFFF];            /* $B56E */
        m->ram[(bucket + 1 + cnt) & 0xFFFF] = (u8)i;   /* $B570/$B574 */
        m->ram[bucket & 0xFFFF] = (u8)(cnt + 1);  /* $B576 */
    }
    m->sat_link = 1;                              /* $B58C moveq #1,d7 */
    for (pass = 0; pass < 256; pass++) {          /* $B582..$B5BC */
        u32 bucket = 0x6000u + (u32)(255 - pass) * 0x20u;
        u32 cnt = m->ram[bucket & 0xFFFF], k;
        if (!cnt)                                 /* $B594 */
            continue;
        cnt--;                                    /* $B59C */
        if (cnt >= 0x20)                          /* $B59E/$B5A2 */
            cnt = 0x1F;
        for (k = 0; k <= cnt; k++)                /* $B5A6..$B5B4 */
            fim_emit_cells(m, 0xFFD000 + (u32)m->ram[(bucket + 1 + k) & 0xFFFF] * 0x80);
    }
    {
        u32 cur = 0xFF0000u + ga_read16(m, 0xFFC184);   /* $B5C0 */
        ga_write32(m, cur, 0);                    /* $B5C4 */
        ga_write32(m, cur + 4, 0);                /* $B5C6 */
        ga_write16(m, 0xFFC184, (u16)(cur + 8));  /* $B5C8 */
    }
}

/* $BD7C: push between $D000 and $D080 when they are less than 8 in +$20. */
static void fim_duel_collide(GaMachine *m) {
    u32 a0 = 0xFFD000, a3 = 0xFFD080, a2;
    u16 d0 = (u16)(ga_read16(m, a0 + 0x20) - ga_read16(m, a3 + 0x20));   /* $BD84/$BD88 */
    if (ga_read16(m, a0 + 0x20) < ga_read16(m, a3 + 0x20))   /* $BD8C bcc */
        d0 = (u16)-d0;                            /* $BD8E neg.w */
    if (d0 >= 8)                                  /* $BD90 cmpi.w #8 / bcc rts */
        return;
    if ((m->ram[(a0 + 2) & 0xFFFF] & 0x02) &&     /* $BD98 */
        !(m->ram[(a3 + 2) & 0xFFFF] & 0x04) &&    /* $BDA0 */
        !(m->ram[(a3 + 3) & 0xFFFF] & 0x01)) {    /* $BDA8 */
        a2 = a3 - 0x180;                          /* $BDB0 */
        if (ga_read16(m, a0 - 0x176) <= ga_read16(m, a2) &&       /* $BDB4..$BDBA bhi */
            ga_read16(m, a0 - 0x178) >= ga_read16(m, a2 + 2) &&   /* $BDBC..$BDC2 bcs */
            ga_read16(m, a0 - 0x172) <= ga_read16(m, a2 + 4) &&   /* $BDC4..$BDCA bhi */
            ga_read16(m, a0 - 0x174) >= ga_read16(m, a2 + 6)) {   /* $BDCC..$BDD2 bcs */
            ga_write32(m, a3 + 0x38, a0);         /* $BE46 */
            ga_write32(m, a0 + 0x38, a3);         /* $BE4A */
            m->ram[(a3 + 2) & 0xFFFF] &= (u8)~0x02;   /* $BE4E */
            m->ram[(a0 + 3) & 0xFFFF] |= 0x80;    /* $BE54 */
            m->ram[(a3 + 3) & 0xFFFF] |= 0x40;    /* $BE5A */
            if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)   /* $BE60 */
                m->ram[(a3 + 0x44) & 0xFFFF] &= (u8)~0x01;   /* $BE68 */
            else
                m->ram[(a3 + 0x44) & 0xFFFF] |= 0x01;        /* $BE70 */
            return;
        }
    }
    if (!(m->ram[(a3 + 2) & 0xFFFF] & 0x02))      /* $BDD8 */
        return;
    if (m->ram[(a0 + 2) & 0xFFFF] & 0x04)         /* $BDE0 */
        return;
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x01)         /* $BDE8 */
        return;
    a2 = a0 - 0x180;                              /* $BDF0 */
    if (ga_read16(m, a3 - 0x176) > ga_read16(m, a2) ||        /* $BDF4..$BDFA */
        ga_read16(m, a3 - 0x178) < ga_read16(m, a2 + 2) ||    /* $BDFC..$BE02 */
        ga_read16(m, a3 - 0x172) > ga_read16(m, a2 + 4) ||    /* $BE04..$BE0A */
        ga_read16(m, a3 - 0x174) < ga_read16(m, a2 + 6))      /* $BE0C..$BE12 */
        return;
    ga_write32(m, a0 + 0x38, a3);                 /* $BE14 */
    ga_write32(m, a3 + 0x38, a0);                 /* $BE18 */
    m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;       /* $BE1C */
    m->ram[(a3 + 3) & 0xFFFF] |= 0x80;            /* $BE22 */
    m->ram[(a0 + 3) & 0xFFFF] |= 0x40;            /* $BE28 */
    if (m->ram[(a3 + 0x44) & 0xFFFF] & 0x01)      /* $BE2E */
        m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;   /* $BE36 */
    else
        m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;     /* $BE3E */
}

/* $B662 (copy): players by $B710 (without $B17E/$B1D4), $B1F8, $BD7C, 8
 * objects of $D100 by $B74A (handler skipped with $C1C1 bit0) and 54 of
 * $D500 by $B720; ends at $B506 (the `pea`). The $B1F8 only acts in modes
 * $0C/$1C/$34/$38/$24/$10 ($B1F8..$B22C bne $B33A): in mode $30 is `rts`. */
static void fim_objects_run(GaMachine *m) {
    int i;
    m->stage_obj_runs++;
    ga_write16(m, 0xFFC184, 0xCB00);              /* $B668 */
    m->sat_link = 1;
    if (ga_read8(m, 0xFFD0C2) != 0xA6 && m->ram[0xD000])   /* $B66E / $B710 */
        fim_obj_handler(m, 0xFFD000);
    if (ga_read8(m, 0xFFD042) != 0xA6 && m->ram[0xD080])   /* $B686 / $B710 */
        fim_obj_handler(m, 0xFFD080);
    /* $B69E bsr $B1F8: rts no modo $30 */
    fim_duel_collide(m);                          /* $B6A2 bsr $BD7C */
    for (i = 0; i < 8; i++) {                     /* $B6A6..$B6C2: $B74A */
        u32 a0 = 0xFFD100 + (u32)i * 0x80;
        if (!m->ram[a0 & 0xFFFF])                 /* $B74E beq rts */
            continue;
        if (!(m->ram[0xC1C1] & 0x01))             /* $B750 btst #0,$C1C1 */
            fim_obj_handler(m, a0);               /* $B75E */
        fim_obj_kill_y(m, a0);                    /* $B762 bsr $B17E */
        fim_obj_kill_x(m, a0);                    /* $B766 bsr $B1D4 */
    }
    for (i = 0; i < 0x36; i++) {                  /* $B6C6..$B6DC: $B720 */
        u32 a0 = 0xFFD500 + (u32)i * 0x80;
        if (!m->ram[a0 & 0xFFFF])                 /* $B724 beq rts */
            continue;
        fim_obj_handler(m, a0);                   /* $B72C */
        fim_obj_kill_y(m, a0);                    /* $B730 bsr $B17E */
        fim_obj_kill_x(m, a0);                    /* $B734 bsr $B1D4 */
    }
    fim_build_list(m);                            /* $B6E0 rts -> $B506 */
}

/* $36F0: HUD font — full plane A of ($855E | d1&$6000) and 16 words of
 * the font in VRAM $ABC0 by $2DDC (d1 = bit on, d2 = 0 = off). */
static void fim_font_hud(GaMachine *m, u16 d1) {
    u16 d2 = (u16)(d1 & 0x6000);                  /* $36F4/$36F6 */
    u16 d5 = (u16)(0x855E | d2);                  /* $36FC..$3706 */
    u32 a5 = 0x3744u;
    int i, d7;
    ga_vdp_ctrl(m, 0x4000);                       /* $3708: VRAM $C000 */
    ga_vdp_ctrl(m, 0x0003);
    for (i = 0; i <= 0x7FF; i++) {                /* $3712..$371E: move.l d5,(a6) */
        ga_vdp_data(m, d5);
        ga_vdp_data(m, d5);
    }
    d2 = 0;                                       /* $3726 moveq #0,d2 */
    ga_vdp_ctrl(m, 0x6BC0);                       /* $3728: VRAM $ABC0 */
    ga_vdp_ctrl(m, 0x0002);
    for (d7 = 1; d7 >= 0; d7--) {                 /* $3738 moveq #1,d7 -> $2DDC */
        u32 d3 = ga_read32(m, a5);                /* $2DE2 */
        int d0;
        a5 += 4;
        for (d0 = 7; d0 >= 0; d0--) {             /* $2DE4 */
            u16 v = 0;                            /* $2DE8 */
            int d4;
            for (d4 = 3; d4 >= 0; d4--) {         /* $2DE6 */
                u32 c = d3 >> 31;
                v = (u16)((v << 4) | (v >> 12));  /* $2DEA rol.w #4 */
                d3 = (d3 << 1) | c;               /* $2DEC rol.l #1 */
                v = (u16)(v | (c ? (u8)d1 : (u8)d2));   /* $2DEE..$2DF4 or.b */
            }
            ga_vdp_data(m, v);                    /* $2DFA */
        }
    }
}

/* $3506: full-screen "wipe" (14 passes x 4 VBlanks). The blit $5970 only
 * acts with $C172 == $8018 (the map) and d7 == 3: in mode 12 does nothing. */
static void fim_wipe_full(GaMachine *m) {
    int d1;
    u8 d3 = 1, d4 = 0x0D;                         /* $3506..$350A */
    u32 a5 = 0x36E0;                              /* $350C */
    ga_write16(m, 0xFFC1B4, 0x0000);              /* $3512 (once: the dbra returns to $3518) */
    for (d1 = 0x0D; d1 >= 0; d1--) {              /* $3548 dbra d1,$3518 */
        int d7;
        ga_write32(m, 0xFFC1B6, a5);              /* $3518 */
        m->ram[0xC1B2] = d3;                      /* $351C */
        m->ram[0xC1B3] = d4;                      /* $3520 */
        if (!(m->ram[0xC11D] & 0x01))             /* $3526 btst #0,$C11D / bne */
            m->ram[0xC1B3] = (u8)(m->ram[0xC1B3] - 8);   /* $352E */
        for (d7 = 3; d7 >= 0; d7--) {             /* $3524 moveq #3,d7 / $353C dbra */
            ga_wait_vblank_n(m, 1);               /* $3532/$3534 bsr $CBE */
            /* $3538 bsr $5970: `cmpi.w #$8018,$C172 / bne` -> nada no modo 12 */
            (void)d7;
        }
        a5 -= 0x10;                               /* $3540 */
        d3 = (u8)(d3 + 2);                        /* $3544 */
        d4 = (u8)(d4 + 2);                        /* $3546 */
        m->wipe_passes++;
    }
}

void ga_mode_12(GaMachine *m) {
    if (m->ram[0xC172] & 0x80) {                  /* $63EC bset #7,$C172 / beq $641C */
        u16 t;
        fim_objects_run(m);                       /* $63F4 bsr $B662 */
        /* $63F8 jsr $872C: rts */
        t = (u16)(ga_read16(m, 0xFFC334) - 1);
        ga_write16(m, 0xFFC334, t);               /* $63FE subq.w #1,$C334 */
        if (t != 0) {                             /* $6402 beq $6408 */
            ga_wait_vblank(m);                    /* $6404 bra $CBC */
            return;
        }
        ga_write16(m, 0xFFC170, 0x0020);          /* $6408: modo 8 (placar) */
        ga_stage_sound_cmd(m, 0xE0);              /* $640E/$6410 bsr $345E */
        /* $6414 andi.w #$F8FF,sr */
        ga_fade_to_black(m);                      /* $6418 bra $3068 */
        return;
    }
    m->ram[0xC172] |= 0x80;
    /* $641C ori.w #$700,sr */
    ga_vdp_vblank_off(m);                         /* $6420 bsr $2C84 */
    ga_vdp_clear_screen(m);                       /* $6424 bsr $D40 */
    ga_clear_c000(m);                             /* $6428 bsr $2DA6 */
    ga_vdp_ctrl(m, 0x8730);                       /* $642C: R7 = $30 */
    ga_vdp_ctrl(m, 0x4000);                       /* $6434: VRAM $0000 */
    ga_vdp_ctrl(m, 0x0000);
    fim_nemesis_vdp(m, 0x2833E);                  /* $643E/$6444 */
    ga_vdp_ctrl(m, 0x6000);                       /* $6450: VRAM $2000 */
    ga_vdp_ctrl(m, 0x0000);
    fim_nemesis_vdp(m, 0x7F852);                  /* $644A/$645A */
    ga_vdp_ctrl(m, 0x6700);                       /* $6466: VRAM $2700 */
    ga_vdp_ctrl(m, 0x0000);
    fim_nemesis_vdp(m, 0x171B4);                  /* $6460/$6470 */
    ga_vdp_ctrl(m, 0x6A80);                       /* $647C: VRAM $AA80 */
    ga_vdp_ctrl(m, 0x0002);
    fim_nemesis_vdp(m, 0x17426);                  /* $6476/$6486 */
    ga_vdp_ctrl(m, 0x6800);                       /* $6492: VRAM $2800 */
    ga_vdp_ctrl(m, 0x0000);
    fim_nemesis_vdp(m, 0x16CFC);                  /* $648C/$649C */
    fim_queue_ram_nobset(m, 0x38492);             /* $64A2/$64A8 bsr $2D90 */
    fim_queue_ram_nobset(m, 0x38B54);             /* $64AC/$64B2 bsr $2D90 */
    fim_queue_ram_nobset(m, 0x171AE);             /* $64B6/$64BC bsr $2D90 */
    fim_queue_ram_nobset(m, 0x38F30);             /* $64C0/$64C6 bsr $2D90 */
    fim_queue_ram(m, 0x38DE6 + 0x48);             /* $64CA..$64D4 bsr $2D8A */
    ga_write32(m, 0xFFC05C, 0x000E0EEEu);         /* $64D8 */
    ga_write32(m, 0xFFC214, 0x00029A72u);         /* $64E0 */
    {
        u16 d0 = 0x10, d1 = 0x14;                 /* $64EE/$64F0 */
        ga_write16(m, 0xFFC202, d1);              /* $64F2 */
        ga_write16(m, 0xFFC226, (u16)((u16)(d0 << 4) - 0x00E0));   /* $64F6..$64FC */
        ga_write16(m, 0xFFC228, (u16)((u16)(d1 << 4) - 0x0140));   /* $6500..$6506 */
        fim_rle_map(m, 0x2E7F0, 0xFF4000);        /* $64E8/$650A/$6510 jsr $104E */
    }
    ga_write32(m, 0xFFC22A, 0x000398D0u);         /* $651A */
    ga_stage_map_upload(m, 0, 0);                 /* $6516/$6518/$6522 jsr $FC8 */
    {
        int i;
        for (i = 0; i < 0x80; i++)                /* $6528..$6530: $C320, 128 longs */
            ga_write32(m, 0xFFC320 + (u32)i * 4, 0);
    }
    ga_write16(m, 0xFFC334, 0x2184);              /* $6534 */
    ga_objects_clear(m);                          /* $653A bsr $B43C */
    {
        u32 a0 = 0xFFD000;                        /* $653E */
        m->ram[a0 & 0xFFFF] = 0x58;               /* $6542 */
        ga_write16(m, a0 + 0x18, 0x0148);         /* $6546 */
        ga_write16(m, a0 + 0x1C, 0x0050);         /* $654C */
        ga_write16(m, a0 + 0x20, 0x0018);         /* $6552 */
        fim_player_art(m, a0, 2);                 /* $6558/$655A bsr $8460 */
        ga_write16(m, a0 + 0x08, 0x05A0);         /* $655E */
        fim_anim_init(m, a0, 0);                  /* $6564/$6566 bsr $85B4 */
        a0 += 0x80;                               /* $656A: $D080 */
        m->ram[a0 & 0xFFFF] = 0x59;               /* $656E */
        ga_write16(m, a0 + 0x18, 0x0118);         /* $6572 */
        ga_write16(m, a0 + 0x1C, 0x00F8);         /* $6578 */
        fim_player_art(m, a0, 0);                 /* $657E/$6580 bsr $8460 */
        ga_write16(m, a0 + 0x08, 0x05D0);         /* $6584 */
        fim_anim_reset(m, a0, 0x44);              /* $658A/$658C bsr $863E */
        ga_write16(m, a0 + 0x60, 0x0010);         /* $6590 */
        ga_write16(m, a0 + 0x66, 0x0120);         /* $6596 */
        a0 += 0x80;                               /* $659C: $D100 */
        m->ram[a0 & 0xFFFF] = 0x59;               /* $65A0 */
        ga_write16(m, a0 + 0x18, 0x0118);         /* $65A4 */
        ga_write16(m, a0 + 0x1C, 0x0140);         /* $65AA */
        fim_player_art(m, a0, 1);                 /* $65B0/$65B2 bsr $8460 */
        ga_write16(m, a0 + 0x08, 0x04C0);         /* $65B6 */
        fim_anim_reset(m, a0, 0x44);              /* $65BC/$65BE bsr $863E */
        ga_write16(m, a0 + 0x60, 0x0010);         /* $65C2 */
        ga_write16(m, a0 + 0x66, 0x0160);         /* $65C8 */
        a0 = 0xFFD200;                            /* $65CE */
        m->ram[a0 & 0xFFFF] = 0x5B;               /* $65D2 */
        ga_write16(m, a0 + 0x18, 0x0148);         /* $65D6 */
        ga_write16(m, a0 + 0x1C, 0x01E0);         /* $65DC */
        ga_write16(m, a0 + 0x20, 0x0008);         /* $65E2 */
        ga_write32(m, a0 + 0x0E, 0x00071F72u);    /* $65E8 */
        ga_write32(m, a0 + 0x78, 0x0006D5E0u);    /* $65F0 */
        ga_write32(m, a0 + 0x74, 0x0006D772u);    /* $65F8 */
        ga_write16(m, a0 + 0x08, 0x0500);         /* $6600 */
        ga_write16(m, a0 + 0x7C, 0x0070);         /* $6606 */
        m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;     /* $660C */
        m->ram[(a0 + 0x17) & 0xFFFF] = 0x20;      /* $6612 */
        fim_anim_init(m, a0, 0);                  /* $6618/$661A bsr $85B4 */
    }
    {
        int i;
        for (i = 0; i <= 0x6C; i++)               /* $661E..$662E: $38F96 -> $C420 */
            m->ram[(0xC420 + i) & 0xFFFF] = ga_read8(m, 0x38F96u + (u32)i);
    }
    fim_objects_run(m);                           /* $6632 bsr $B662 */
    fim_font_hud(m, 0x600F);                      /* $6636/$663A bsr $36F0 */
    /* $663E andi.w #$F8FF,sr */
    ga_vdp_vblank_on(m);                          /* $6642 bsr $2C7C */
    ga_cram_lerp(m);                              /* $6646 bsr $2FBE */
    fim_wipe_full(m);                             /* $664A bsr $3506 */
}                                                 /* $664E rts */

/* ------------------------------------------------------------------ */
/* $81E2: estado $74 do jogador — a caminhada do final (modo 9)        */
/* ------------------------------------------------------------------ */
/* Called by obj_type8 (ga_objects.c) after $BE7E, like the `jmp
 * $6D68(pc,d0.w)` in the original. a2 = $FE7C/$FE8C, a6 = $C176/$C178.
 * Phases (+$42 bit7 = init done; +$41 bit0/bit1 = walking phase):
 *   init: waits for text $27 ($D580) to disappear, shows the player and does the fade
 *         $2FA2 (16 colors, d2 = 6) with $C320 = 1 -> 2;
 *   0: walks +$18 until $138 (vel. +$30 = $8000), turns and chooses target +$5E
 *      ($C0 for P1, $190 for P2);
 *   1: walks +$1C (vel. +$2C = +-$10000) until +$5E, turns and stops ($34);
 *   2: $C320 = 3 for one frame, 4 next with sign $14 ($53F2), the
 *      B-plane back and the $C104 bit4 (which makes mode 9 request the map). */
void ga_player_state74(GaMachine *m, u32 a0, u32 a2, u32 a6) {
    (void)a2; (void)a6;
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) { /* $81E2 btst #7,$42 / beq $82D8 */
        if (ga_read16(m, 0xFFD580) != 0) {        /* $82D8 tst.w $D580 / bne $82F0 */
            m->ram[(a0 + 2) & 0xFFFF] |= 0x80;    /* $82F0 bset #7,$2 */
            fim_anim_reset(m, a0, 0);             /* $82F6/$82F8 bra $863E */
            return;
        }
        if (m->ram[0xC320] == 0) {                /* $82DE tst.b $C320 / bne $82FC */
            m->ram[0xC320] = 1;                   /* $82E4 */
            ga_write16(m, 0xFFD580, 0x2700);      /* $82EA: texto do fim (tipo $27) */
            m->ram[(a0 + 2) & 0xFFFF] |= 0x80;    /* $82F0 bset #7,$2 */
            fim_anim_reset(m, a0, 0);             /* $82F8 bra $863E */
            return;
        }
        {
            u8 was = m->ram[(a0 + 2) & 0xFFFF];
            m->ram[(a0 + 2) & 0xFFFF] = (u8)(was & ~0x80);   /* $82FC bclr #7,$2 */
            if (was & 0x80)                       /* $8302 bne $832A: rts */
                return;
        }
        if (m->ram[0xC320] == 2) {                /* $8304 cmpi.b #2,$C320 / beq $832C */
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80; /* $832C bset #7,$42 */
            return;
        }
        m->ram[0xC320] = 2;                       /* $830C */
        /* $8312 move.l a0,-(a7); $831A andi.w #$F8FF,sr */
        ga_stage_palette_fade(m, 0x0F, 0, 6);     /* $8314..$831E jsr $2FA2 */
        /* $8324 ori.w #$700,sr; $8328 movea.l (a7)+,a0 */
        return;
    }
    if (m->ram[(a0 + 0x41) & 0xFFFF] & 0x02) {    /* $81EC btst #1,$41 / bne $826E */
        if (m->ram[0xC320] == 4)                  /* $826E cmpi.b #4 / beq rts */
            return;
        if (m->ram[0xC320] != 3) {                /* $8276 cmpi.b #3 / beq $8286 */
            m->ram[0xC320] = 3;                   /* $827E */
            return;
        }
        /* $8286 cmpi.b #4,$C320: never equal here */
        m->ram[0xC320] = 4;                       /* $828E */
        ga_write16(m, 0xFFC218, ga_read16(m, 0xFFC21C));   /* $8294 */
        ga_write16(m, 0xFFC21A, ga_read16(m, 0xFFC21E));   /* $829A */
        /* $82A0 movem.l a0,-(a7) */
        ga_stage_banner(m, 0x14);                 /* $82A4/$82A6 bsr $53F2 (d0 = $14) */
        ga_stage_plan_a_fill(m);                  /* $82AA jsr $2B42 */
        ga_stage_plan_b_upload(m);                /* $82B0..$82C0 jsr $F410 ($FF0000 -> $E000) */
        /* $82C4 movem.l (a7)+,a0 */
        m->ram[0xC104] |= 0x10;                   /* $82C8 bset #4,$C104 */
        ga_write16(m, 0xFFC218, 0);               /* $82CE */
        ga_write16(m, 0xFFC21A, 0);               /* $82D2 */
        return;
    }
    {
        u32 d0, d1;
        if (!(m->ram[(a0 + 0x41) & 0xFFFF] & 0x01)) {   /* $81F4 btst #0,$41 / bne $822E */
            d1 = 0;                               /* $81FC */
            d0 = 0x8000;                          /* $81FE */
            if (ga_read16(m, a0 + 0x18) == 0x0138) {      /* $8204 cmpi.w #$138,$18 */
                m->ram[(a0 + 0x41) & 0xFFFF] |= 0x01;     /* $820C */
                d0 = 0x00C0;                      /* $8212 move.w #$C0,d0 */
                m->ram[(a0 + 0x44) & 0xFFFF] ^= 0x01;     /* $8216 eori.b #1,$44 */
                if (a0 != 0xFFD000u)              /* $821C cmpa.l #$FFFFD000,a0 */
                    d0 = 0x0190;                  /* $8224 */
                ga_write16(m, a0 + 0x5E, (u16)d0);        /* $8228 */
            }
        } else {
            d0 = 0;                               /* $822E */
            d1 = 0x00010000u;                     /* $8230 */
            if (ga_read16(m, a0 + 0x1C) < 0x0120) /* $8236 cmpi.w #$120,$1C / bcc */
                d1 = (u32)-(s32)d1;               /* $823E neg.l d1 */
            if (ga_read16(m, a0 + 0x5E) == ga_read16(m, a0 + 0x1C)) {   /* $8240..$8248 */
                m->ram[(a0 + 0x41) & 0xFFFF] |= 0x02;     /* $824A */
                ga_write32(m, a0 + 0x2C, 0);              /* $8250 */
                m->ram[(a0 + 0x44) & 0xFFFF] ^= 0x01;     /* $8256 */
                fim_anim_reset(m, a0, 0x34);              /* $8254/$825C bra $863E */
                return;
            }
        }
        ga_write32(m, a0 + 0x30, d0);             /* $8260 */
        ga_write32(m, a0 + 0x2C, d1);             /* $8264 */
        fim_anim_advance(m, a0, 0);               /* $8268/$826A bra $85BE */
    }
}
