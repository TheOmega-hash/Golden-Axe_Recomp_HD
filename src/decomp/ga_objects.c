/* ga_objects.c — engine object parts and VDP queue emitters.
 *
 * Golden Axe objects: 64 slots of 128 bytes in RAM $D000 (plus 62 in $D100,
 * used by menus), with the TYPE in byte 0; the dispatcher is $B73A/$B74A, which
 * jumps through the handler table in $B76C. Each slot has a byte at +$16 that
 * the "clear objects" increments (generation counter used by handlers).
 */
#include "ga_boot.h"
#include "ga_nemesis.h"

/* VDP register shadows in $C114 (defined below). */
static void ga_vblank_shadow_off(GaMachine *m);    /* $2C84 */
static void ga_vblank_shadow_on(GaMachine *m);     /* $2C7C */
static void ga_hscroll_shadow_full(GaMachine *m);  /* $2CA2 */

/* $B41C: clears a 128-byte object at a0 and increments the +$16 byte. */
void ga_object_kill(GaMachine *m, u32 base)
{
    u32 i;
    for (i = 0; i < 0x80; i++)
        m->ram[(base + i) & 0xFFFF] = 0;
    m->ram[(base + 0x16) & 0xFFFF]++;
}

/* $B43C: limpa os 64 objetos de $D000. */
void ga_objects_clear(GaMachine *m)
{
    int i;
    for (i = 0; i < 64; i++)
        ga_object_kill(m, 0xFFD000 + (u32)i * 0x80);
}

/* $B42E: limpa 62 objetos a partir de $D100 (d5 = $3D). */
void ga_objects_clear_2(GaMachine *m)
{
    int i;
    for (i = 0; i < 62; i++)
        ga_object_kill(m, 0xFFD100 + (u32)i * 0x80);
}

/* $2D8A — requests palette upload and copies N+1 words from (a6) to $C000+off.
 * Block format: offset byte; byte N; (N+1) words. Advances `*pos`. */
void ga_queue_ram(GaMachine *m, u32 *pos)
{
    u32 off;
    u16 n;
    m->ram[0xC17C] |= 0x01;
    off = m->rom[(*pos)++];
    n = m->rom[(*pos)++];
    for (;;) {
        ga_write16(m, 0xFFC000u + off, ga_read16(m, *pos));
        *pos += 2;
        off += 2;
        if (n == 0)
            break;
        n--;
    }
}

/* $2D6E — same, but for CRAM staging at $C080. */
void ga_queue_cram(GaMachine *m, u32 *pos)
{
    u32 off;
    u16 n;
    m->ram[0xC17C] |= 0x01;
    off = m->rom[(*pos)++];
    n = m->rom[(*pos)++];
    for (;;) {
        ga_write16(m, 0xFFC080u + off, ga_read16(m, *pos));
        *pos += 2;
        off += 2;
        if (n == 0)
            break;
        n--;
    }
}

/* $2E0C/$2E12 — emits VDP commands from a script in ROM:
 * long = command; then bytes until $FF: $FE advances the address on a line of
 * plane (+$80), any other becomes a word = base + byte on the data port.
 * The command is written ONCE per line ($2E12); following words go through
 * VDP auto-increment (R15). `base` is d6 (HUD uses $C110 | $8000). */
void ga_emit_commands_base(GaMachine *m, u32 *pos, u16 base)
{
    u32 cmd = ga_read32(m, *pos);

    *pos += 4;
    ga_vdp_ctrl(m, (u16)(cmd >> 16));
    ga_vdp_ctrl(m, (u16)cmd);
    for (;;) {
        u8 b = m->rom[(*pos)++];
        if (b == 0xFF)
            return;
        if (b == 0xFE) {                      /* $2E34: next plane line */
            cmd += 0x800000u;
            ga_vdp_ctrl(m, (u16)(cmd >> 16));
            ga_vdp_ctrl(m, (u16)cmd);
            continue;
        }
        ga_vdp_data(m, (u16)(base + b));
    }
}

void ga_emit_commands(GaMachine *m, u32 *pos)
{
    ga_emit_commands_base(m, pos, ga_read16(m, 0xFFC110));
}

/* $2080: 5 registers of 6 bytes (table at $20B6, index in ROM $173E9-3+region)
 * for VRAM at $C4D4 (command $44D40003). The original writes each register
 * as `move.l (a5)+,$C00000` + `move.w (a5),$C00000` = 3 words per register
 * (the port wrote byte-by-byte, which misaligned the LIFE METER bar). */
void ga_title_patch(GaMachine *m)
{
    u32 idx = 3u + m->ram[0xFE35];
    u32 src = 0x173E9u - idx;
    int i, k;

    ga_vdp_ctrl(m, 0x44D4);
    ga_vdp_ctrl(m, 0x0003);
    for (i = 0; i < 5; i++) {
        u32 a = 0x20B6u + m->rom[src + (u32)i];
        for (k = 0; k < 6; k += 2)
            ga_vdp_data(m, (u16)((m->rom[a + (u32)k] << 8) |
                                 m->rom[a + (u32)k + 1]));
    }
}

/* $B472: common body of object animations — publishes frame +$14 of
 * script a1 at +$A and returns d7 = $FF when the frame passed the end (the
 * console uses this to kill effects from a single shot). The script has the
 * number of frames in byte 0 and, from +2, 4 bytes per frame. */
static int anim_script_body(GaMachine *m, u32 a0, u32 a1)
{
    u8 frame = m->ram[(a0 + 0x14) & 0xFFFF];
    int d7 = 0;

    if (frame >= ga_read8(m, a1)) {             /* $B47C: bcs */
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;
        frame = 0;
        d7 = 0xFF;                              /* $B482: moveq #$FF,d7 */
    }
    ga_write32(m, a0 + 0x0A, ga_read32(m, a1 + 2u + (u32)frame * 4u));
    return d7;
}

/* $B462: advances frame wait (+$16/+ $15) and calls the body. Used by magic
 * effects that already resolve the script on their own (a1). */
static int anim_ptr_advance(GaMachine *m, u32 a0, u32 a1)
{
    u8 t = m->ram[(a0 + 0x16) & 0xFFFF];
    t--;
    if (t == 0) {
        t = m->ram[(a0 + 0x15) & 0xFFFF];
        m->ram[(a0 + 0x14) & 0xFFFF]++;
    }
    m->ram[(a0 + 0x16) & 0xFFFF] = t;
    return anim_script_body(m, a0, a1);
}

/* $B456/$B4A2: resolves the script in table +$E by index +$12; with `mirror`
 * and the object flipped (+$44 bit0) adds offset +$7C (mirrored table).
 * Returns the d7 of the body ($FF = end of animation). */
static int anim_tbl_advance(GaMachine *m, u32 a0, int mirror)
{
    u16 d0 = ga_read16(m, a0 + 0x12);
    u32 tbl = ga_read32(m, a0 + 0x0E);

    if (mirror && (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))
        d0 = (u16)(d0 + ga_read16(m, a0 + 0x7C));
    return anim_ptr_advance(m, a0, ga_read32(m, tbl + d0));
}

/* $B490/$B4E8: zeroes the frame (+$14) and publishes the first (used by magic
 * effect inits). */
static void anim_tbl_reset(GaMachine *m, u32 a0, int mirror)
{
    u16 d0 = ga_read16(m, a0 + 0x12);
    u32 tbl = ga_read32(m, a0 + 0x0E);

    m->ram[(a0 + 0x14) & 0xFFFF] = 0;
    if (mirror && (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))
        d0 = (u16)(d0 + ga_read16(m, a0 + 0x7C));
    (void)anim_script_body(m, a0, ga_read32(m, tbl + d0));
}

void ga_object_anim(GaMachine *m, u32 a0)
{
    (void)anim_tbl_advance(m, a0, 0);
}

/* Angle table of $B94C (128 words, in half-wave steps; helper
 * $B926 adds $400 to the index for cosine and $B92E/$B942 handle the mirror).
 * Transcribed from ROM. */
static s32 angle_val(GaMachine *m, u16 a)
{
    /* $B926: d7 = (a & $FF8) >> 3 (9 bits); bit 7 = espelho, bit 8 = nega */
    u16 d6 = (u16)((a & 0xFF8) >> 3);
    u16 idx = d6;
    s32 v;
    if (d6 & 0x0080)
        idx = (u16)((~idx) & 0x007F);          /* $B934: not.w + andi #$7F */
    else
        idx &= 0x007F;
    v = (s16)ga_read16(m, 0xB94Cu + (u32)idx * 2u);   /* tabela $B94C na ROM */
    if (d6 & 0x0100)
        v = -v;                                /* $B948: neg.l */
    return v;
}

/* $B8F4: object position along the orbit: advances angle ($60) in d5, calculates
 * X = sin(ang+$400) * $62 >> 8 + $66  ->  $18(a0)
 * Y = sin(ang)       * $64 >> 8 + $68  ->  $1C(a0) */
void ga_object_orbit(GaMachine *m, u32 a0, s16 step)
{
    u16 ang = (u16)(ga_read16(m, a0 + 0x60) + (u16)step);
    s32 v;
    ga_write16(m, a0 + 0x60, ang);
    v = angle_val(m, (u16)(ang + 0x400));
    v = (v * (s16)ga_read16(m, a0 + 0x62)) >> 8;
    ga_write16(m, a0 + 0x18, (u16)(v + (s16)ga_read16(m, a0 + 0x66)));
    v = angle_val(m, ang);
    v = (v * (s16)ga_read16(m, a0 + 0x64)) >> 8;
    ga_write16(m, a0 + 0x1C, (u16)(v + (s16)ga_read16(m, a0 + 0x68)));
}

/* $B5CE ($B5F0): emits object cells to the SAT shadow at $CB00 from cursor at
 * $C184 (VBlank performs DMA to VRAM $A800).
 * Frame data layout ($A(a0)): byte = num cells-1; +2 bytes; per
 * cell: Y(signed), size, low attribute, high attribute, X(signed).
 * The generated input is the hardware SAT: [Y][size|link][attribute][X].
 * $18(a0) = Y (visibility check at $B538 uses the vertical range),
 * $1C(a0) = X; $8(a0)/$9(a0) = base bytes of the attribute ($0162 in title);
 * $17(a0) = priority/palette bits OR-ed into the attribute. */
static void obj_emit_cells(GaMachine *m, u32 a0)
{
    s16 d2 = (s16)ga_read16(m, a0 + 0x18);          /* $B5CE: Y */
    s16 d3 = (s16)ga_read16(m, a0 + 0x1C);          /* $B5D2: X */
    u32 d1 = ga_read32(m, a0 + 0x0A);               /* $B5D6 */
    u32 a1, a2;
    u16 cells;
    u8 d7;
    u32 slot = (a0 - 0xFFD000u) >> 7;               /* 0..63 (cell owner) */
    u32 first = 0;

    if (d1 == 0)                                    /* $B5DA: no art, exit */
        return;
    a1 = d1;
    cells = ga_read8(m, a1); a1 += 1;               /* $B5E2: cells-1 */
    m->ram[(a0 + 0x04) & 0xFFFF] = ga_read8(m, a1); a1 += 1;   /* $B5E4 */
    m->ram[(a0 + 0x05) & 0xFFFF] = ga_read8(m, a1); a1 += 1;   /* $B5E8 */
    a2 = 0xFF0000u + ga_read16(m, 0xFFC184);        /* $B5EC: movea.w (sinal) */
    first = (a2 - 0xFFCB00u) >> 3;                  /* 1a cell of this object */
    d7 = m->sat_link;                               /* $B58C: d7 = 1 */

    do {
        s32 d0 = (s16)(s8)ga_read8(m, a1); a1 += 1;
        ga_write16(m, a2, (u16)(d0 + d2)); a2 += 2;             /* $B5F0: Y */
        m->ram[a2 & 0xFFFF] = ga_read8(m, a1); a1 += 1;         /* $B5F8: tamanho */
        a2 += 1;
        m->ram[a2 & 0xFFFF] = d7; a2 += 1;                      /* $B5FA: link */
        d7 = (u8)((d7 + 1) & 0x7F);                             /* $B5FC/$B5FE */
        {
            u8 attr_lo = ga_read8(m, a1); a1 += 1;              /* $B602 */
            u8 attr_hi = ga_read8(m, a1); a1 += 1;              /* $B604 */
            u16 sum = (u16)(attr_hi + m->ram[(a0 + 0x09) & 0xFFFF]);
            u8 carry = (sum > 0xFF) ? 1 : 0;                    /* $B606: X */
            m->ram[a2 & 0xFFFF] =
                (u8)((attr_lo + m->ram[(a0 + 0x08) & 0xFFFF] + carry) |
                     m->ram[(a0 + 0x17) & 0xFFFF]);             /* $B612/$B614 */
            a2 += 1;
            m->ram[a2 & 0xFFFF] = (u8)sum; a2 += 1;             /* $B60A */
        }
        {
            s32 d0 = (s16)(s8)ga_read8(m, a1); a1 += 1;
            d0 = (d0 + d3) & 0x1FF;                             /* $B61C-$B622 */
            if (d0 == 0) d0 = 1;                                /* $B626 */
            ga_write16(m, a2, (u16)d0); a2 += 2;                /* $B62C: X */
        }
    } while (cells-- != 0);

    m->sat_link = d7;                               /* d7 segue vivo entre objetos */
    ga_write16(m, 0xFFC184, (u16)a2);               /* $B632 */
    /* trace of --dump-sprites: which SAT cells exited this object */
    if (slot < 64) {
        u32 last = (a2 - 0xFFCB00u) >> 3;
        m->oam_slot_first[slot] = (u8)(first > 0xFFu ? 0xFFu : first);
        m->oam_slot_count[slot] =
            (u8)((last > first && last <= 0xFFu) ? last - first : 0);
    }
}

/* $B506: builds the priority list in RAM $FF6000 (256 buckets of 32 bytes,
 * byte 0 = count) for visible objects, then traverses the buckets from
 * back to front emitting cells ($B5CE). Visibility uses the vertical band
 * in $18 ($70..$1A0) and the horizontal band in $1C ($20..$1FF). */
static void obj_build_list(GaMachine *m)
{
    u32 i;
    int pass;

    for (i = 0; i < 0x100; i++)                   /* $B510: clr.b (a6) / +$20 */
        m->ram[(0x6000 + i * 0x20) & 0xFFFF] = 0; /* only the count of each bucket */
    for (i = 0; i < 64; i++) {                    /* rastro do --dump-sprites */
        m->oam_slot_first[i] = 0xFF; m->oam_frame = m->frames;
        m->oam_slot_count[i] = 0;
    }

    for (i = 0; i < 64; i++) {                    /* $B52C: insere por $20 */
        u32 a0 = 0xFFD000 + i * 0x80;
        s16 d3, d4;
        u32 bucket, cnt;
        if (!m->ram[a0 & 0xFFFF])
            continue;
        if (m->ram[(a0 + 0x02) & 0xFFFF] & 0x80)  /* $B530: bit7 = escondido */
            continue;
        d3 = (s16)(ga_read16(m, a0 + 0x18) - 0x70);      /* $B538: Y */
        if ((u16)d3 > 0x130)                             /* $B542: bhi */
            continue;
        d4 = (s16)(ga_read16(m, a0 + 0x1C) - 0x20);      /* $B548: X */
        if ((u16)d4 >= 0x1E0 || (u16)d4 < 0x20)          /* $B552/$B558 */
            continue;
        bucket = 0x6000u + (((u32)ga_read16(m, a0 + 0x20) & 0x1FEu) << 4);
        cnt = m->ram[bucket & 0xFFFF];
        m->ram[(bucket + 1 + cnt) & 0xFFFF] = (u8)i;
        m->ram[bucket & 0xFFFF] = (u8)(cnt + 1);
    }

    m->sat_link = 1;                              /* $B58C: d7 = 1 (1o link) */
    for (pass = 0; pass < 256; pass++) {          /* $B592: buckets from back to front */
        u32 bucket = 0x6000u + (u32)(255 - pass) * 0x20u;
        u32 cnt = m->ram[bucket & 0xFFFF];
        u32 k;
        if (!cnt)
            continue;                             /* $B594: tst.b (a5) */
        cnt--;                                    /* $B59C */
        if (cnt >= 0x20)                          /* $B59E: cmpi #$20 */
            cnt = 0x1F;                           /* $B5A4 */
        for (k = 0; k <= cnt; k++) {
            u32 obj = m->ram[(bucket + 1 + k) & 0xFFFF];
            obj_emit_cells(m, 0xFFD000 + obj * 0x80);    /* $B5B0 */
        }
    }
    /* $B5C0: closes the list (2 zeroed longs) and advances the cursor */
    {
        u32 cur = 0xFF0000u + ga_read16(m, 0xFFC184);
        ga_write32(m, cur, 0);
        ga_write32(m, cur + 4, 0);
        ga_write16(m, 0xFFC184, (u16)(cur + 8));
    }
}

/* $88FA: chooses the "side/attribute" $17(a0) by comparing X(a0) with the base $66(a0)
 * in bands of $14 (values $60/$40/$20) and sets the $80 bit when X >= base. */
static void obj_facing(GaMachine *m, u32 a0)
{
    s16 x = (s16)ga_read16(m, a0 + 0x18);
    s16 base = (s16)ga_read16(m, a0 + 0x66);
    u16 band = (u16)(base - 0x14);
    u8 d0;
    if ((u16)x < band) {
        d0 = 0x60;
    } else if ((u16)x < (u16)(band + 0x14)) {
        d0 = 0x40;
    } else if ((u16)x < (u16)(band + 0x28)) {
        d0 = 0x20;
    } else {
        d0 = 0x00;
    }
    if ((u16)x >= (u16)base)
        d0 |= 0x80;
    m->ram[(a0 + 0x17) & 0xFFFF] = d0;
}

/* Tipo 1 ($885A): despacha por byte 1 ($0 = ativo, $4 = espera, $8 = fim). */
static void obj_type1(GaMachine *m, u32 a0)
{
    u8 b1 = m->ram[(a0 + 1) & 0xFFFF];
    s16 ang;

    if (b1 == 0x04) {                               /* $88EC */
        if (m->ram[0xD680] != 0)
            m->ram[(a0 + 1) & 0xFFFF] = 0x08;
        return;
    }
    if (b1 == 0x08)                                 /* $88D2: rts */
        return;

    /* $8870: `moveq #$C0,d5` — MOVEQ SIGNALS the 8-bit immediate, so
     * d5 = -$40: the angle of the attractor piece DECREASES $40 per frame. */
    ga_object_orbit(m, a0, -0x40);                  /* $8870: jsr $B8F4 */
    ga_write16(m, a0 + 0x20, (u16)(ga_read16(m, a0 + 0x18) - 0x80));
    obj_facing(m, a0);                              /* $8884: bsr $88FA */

    ang = (s16)ga_read16(m, a0 + 0x60);
    if (ang == (s16)0xFC00) {                       /* $88A0 */
        ga_write16(m, a0 + 0x62, 0x0028);
        ga_write16(m, a0 + 0x64, 0x0080);
        ga_write16(m, a0 + 0x66, 0x00F0);
        ga_write16(m, a0 + 0x68, 0x0100);
    } else if (ang == (s16)0xE400) {                /* $88BA */
        ga_write16(m, a0 + 0x64, (u16)(0x0180 - ga_read16(m, a0 + 0x6A)));
        ga_write16(m, a0 + 0x62, ga_read16(m, a0 + 0x6C));
        ga_write16(m, a0 + 0x68, ga_read16(m, a0 + 0x6A));
    } else if (ang == (s16)0xE000) {                /* $889C -> $88D4 */
        m->ram[(a0 + 1) & 0xFFFF] = 0x04;
        m->ram[0xC25D]++;
        if (m->ram[0xC25D] == 0x0D)
            m->ram[0xC25F] = 0;
    }
}

/* Tipo 2 ($8932): inicializador puro — arte em $155BA. */
static void obj_type2(GaMachine *m, u32 a0)
{
    ga_write32(m, a0 + 0x0A, 0x000155BA);
}

/* Tipo 3 ($893C): inicializador puro — arte $170AA, posicao fixa. */
static void obj_type3(GaMachine *m, u32 a0)
{
    ga_write32(m, a0 + 0x0A, 0x000170AA);
    ga_write16(m, a0 + 0x18, 0x0150);
    ga_write16(m, a0 + 0x1C, 0x0120);
    ga_write16(m, a0 + 0x20, 0x0200);
}

/* Type 4 ($8958): initializer + blink. First pass: $A = $170DA,
 * +$16 = $18, position; every $18 frames invert the $80 bit of +$2. */
static void obj_type4(GaMachine *m, u32 a0)
{
    u8 was = m->ram[a0 & 0xFFFF];
    m->ram[a0 & 0xFFFF] = (u8)(was | 0x80);        /* $8958: bset #7,(a0) */
    if (!(was & 0x80)) {                           /* $895C: bne -> pula */
        ga_write32(m, a0 + 0x0A, 0x000170DA);
        m->ram[(a0 + 0x16) & 0xFFFF] = 0x18;
        ga_write16(m, a0 + 0x18, 0x0128);
        ga_write16(m, a0 + 0x1C, 0x00CC);
        ga_write16(m, a0 + 0x20, 0x0200);
    }
    m->ram[(a0 + 0x16) & 0xFFFF] =
        (u8)(m->ram[(a0 + 0x16) & 0xFFFF] - 1);   /* $897E */
    if (m->ram[(a0 + 0x16) & 0xFFFF] & 0x80) {    /* $8982: bcc -> pula */
        m->ram[(a0 + 0x16) & 0xFFFF] = 0x18;
        m->ram[(a0 + 0x02) & 0xFFFF] ^= 0x80;      /* $898A */
    }
}

/* Type 5 ($8992): menu cursor — X exits the table pointed to by +$3C,
 * indexed by the byte pointed to by +$38. */
static void obj_type5(GaMachine *m, u32 a0)
{
    u8 was = m->ram[a0 & 0xFFFF];
    u32 a1, a2;
    m->ram[a0 & 0xFFFF] = (u8)(was | 0x80);        /* $8992: bset #7,(a0) */
    if (!(was & 0x80))
        ga_write32(m, a0 + 0x0A, 0x000170A2);      /* $8998 */
    a1 = ga_read32(m, a0 + 0x38);                  /* $89A0: (+$38) */
    a2 = ga_read32(m, a0 + 0x3C);                  /* $89A4: (+$3C) */
    a2 += (u32)ga_read8(m, a1) * 2u;               /* $89A8-$89AE */
    ga_write16(m, a0 + 0x18, ga_read16(m, a2));    /* $89B0 */
}

/* ------------------------------------------------------------------ */
/* Support: fade to black, wipe, blink, and presets                       */
/* ------------------------------------------------------------------ */

/* $3068: fade from staging $C080 to black, 8 passes x 2 uploads ($C11E).
 * Used by the title menu and the options screen before switching modes. */
void ga_fade_to_black(GaMachine *m)
{
    int outer;
    for (outer = 7; outer >= 0; outer--) {
        u32 a1 = 0xFFC080;
        int k;
        for (k = 0; k < 0x40; k++) {           /* $309C: 64 cores (d0 = $3F) */
            u16 c = ga_read16(m, a1);
            if (c != 0) {
                u16 r = c & 0x000E;
                u16 g = c & 0x00E0;
                u16 b = c & 0x0E00;
                if (r) r = (u16)(r - 2);       /* $30B6 */
                if (g) g = (u16)(g - 0x20);    /* $30BC */
                if (b) b = (u16)(b - 0x200);   /* $30C4 */
                ga_write16(m, a1, (u16)(r | g | b));
            }
            a1 += 2;
        }
        m->ram[0xC11E] = 2;                    /* $307A */
        do {
            m->ram[0xC17C] |= 0x01;
            ga_wait_vblank_n(m, 1);            /* $3088 bsr $CBE (d0 = 1) */
            m->ram[0xC11E]--;
        } while (m->ram[0xC11E] != 0);
    }
}

/* $359E: pending transfer of the "wipe" ($C1B2 = height-1, $C1B3 = width-1,
 * $C1B4 = value, $C1B6 = input of 4 commands). Called by ISR ($C1C).
 *
 * Each step draws the 1-cell border of the growing (the wipe
 * $3506) or shrinking ($354E) rectangle: top edge (cmd0, horizontal, width+1),
 * bottom edge (cmd1, horizontal, width+1) and the sides (cmd0/cmd3,
 * vertical, height+1). The vertical step is R15 = $80 (128 bytes = 1 line of the
 * 64-cell name table) and the horizontal step is R15 = 2 — therefore $8F02 is
 * rewritten before the 3rd write: with R15 = $80 inherited from $35C8 the
 * bottom edge would exit vertically and the border would not close (it was the
 * black "step" remaining on plane A; confirmed against ga_st1full f1390/f1400). */
void ga_wipe_step(GaMachine *m)
{
    u8 d3 = m->ram[0xC1B2];
    u8 d4;
    u16 d5;
    u32 a4, cmds[4];
    int i;

    if (!d3)
        return;
    d4 = m->ram[0xC1B3];
    ga_write16(m, 0xFFC1B2, 0);                /* $35AC clr.w: zera $C1B2 E $C1B3 */
    d5 = ga_read16(m, 0xFFC1B4);
    a4 = ga_read32(m, 0xFFC1B6);
    for (i = 0; i < 4; i++)
        cmds[i] = ga_read32(m, a4 + (u32)i * 4u);

    ga_vdp_ctrl(m, (u16)(cmds[0] >> 16));      /* $35C4 */
    ga_vdp_ctrl(m, (u16)cmds[0]);
    for (i = 0; i <= (int)d4; i++)             /* $35C6 bsr $3606: largura+1 */
        ga_vdp_data(m, d5);
    ga_vdp_ctrl(m, 0x8F80);                    /* $35C8: R15 = $80 */
    ga_vdp_ctrl(m, (u16)(cmds[0] >> 16));      /* $35D0 */
    ga_vdp_ctrl(m, (u16)cmds[0]);
    for (i = 0; i <= (int)d3; i++)             /* $35D2 bsr $35F4: altura+1 */
        ga_vdp_data(m, d5);
    ga_vdp_ctrl(m, 0x8F02);                    /* R15 = 2 (see the comment) */
    ga_vdp_ctrl(m, (u16)(cmds[1] >> 16));      /* $35D4 */
    ga_vdp_ctrl(m, (u16)cmds[1]);
    for (i = 0; i <= (int)d4; i++)             /* $35D8 bsr $3606: largura+1 */
        ga_vdp_data(m, d5);
    ga_vdp_ctrl(m, 0x8F80);                    /* $35DA: R15 = $80 */
    {
        u32 cmd = (m->ram[0xC11D] & 0x01) ? cmds[3] : cmds[2];  /* $35E2 */
        ga_vdp_ctrl(m, (u16)(cmd >> 16));
        ga_vdp_ctrl(m, (u16)cmd);
    }
    for (i = 0; i <= (int)d3; i++)             /* altura+1 */
        ga_vdp_data(m, d5);
    ga_vdp_ctrl(m, 0x8F02);                    /* $35FC: R15 = 2 */
}

/* $354E: arms the wipe — 14 passes x 4 VBlanks, shrinking the rectangles.
 * Receives d1 from the caller as in the ROM: the low byte is the color of block $ABC0
 * ($3722/$2DDC) and d1 & $6000 the palette ($C1B4 = $855E | (d1 & $6000)). The
 * selection uses d1 = $600F, the demo/phase $200F, the GAME OVER $2009, the STAGE
 * CLEAR $4001. */
void ga_wipe_start_color(GaMachine *m, u16 d1)
{
    u16 color = (u16)(0x855E | (d1 & 0x6000));  /* $3552..$355C */
    u32 a5 = 0x3610;
    int pass, i;
    u16 d3 = 0x001B, d4 = 0x0027;

    /* $3722: wipe block in VRAM $ABC0 (block $55E) by $2DDC with the two
     * longs from $3744 ($FFFFFFFF): each bit 1 becomes nibble d1 (caller's color, low byte & $F) and each bit 0 becomes nibble d2 = 0. */
    ga_vdp_ctrl(m, 0x6BC0);                    /* $3728 */
    ga_vdp_ctrl(m, 0x0002);
    {
        u8 nib1 = (u8)d1, nib0 = 0;              /* $2DF0 or.b d1 / $3726 moveq #0,d2 */
        int l;
        for (l = 0; l < 2; l++) {              /* $3738 moveq #1,d7 */
            u32 d3 = ga_read32(m, 0x3744u + (u32)l * 4u);   /* $2DE2 */
            for (i = 0; i < 8; i++) {          /* $2DE4 moveq #7,d0 */
                u16 d5 = 0;
                int k;
                for (k = 0; k < 4; k++) {      /* $2DE6 moveq #3,d4 */
                    d5 = (u16)(d5 << 4);       /* $2DEA rol.w #4 */
                    d5 = (u16)(d5 | ((d3 & 0x80000000u) ? nib1 : nib0));   /* $2DEC rol.l / or.b */
                    d3 <<= 1;
                }
                ga_vdp_data(m, d5);            /* $2DFA */
            }
        }
    }
    ga_write16(m, 0xFFC1B4, color);            /* $3552..$355C */
    for (pass = 13; pass >= 0; pass--) {       /* $3560 moveq #$D,d1 */
        int k;
        ga_write32(m, 0xFFC1B6, a5);           /* $356C */
        m->ram[0xC1B2] = (u8)d3;               /* $3570 */
        m->ram[0xC1B3] = (u8)d4;               /* $3574 */
        if (!(m->ram[0xC11D] & 0x01))          /* $357A btst #0,$C11D / bne */
            m->ram[0xC1B3] = (u8)(m->ram[0xC1B3] - 8);   /* $3582 subq.b #8 */
        for (k = 3; k >= 0; k--)               /* $3578 d7 = 3 */
            ga_wait_vblank_n(m, 1);            /* $3586/$3588 bsr $CBE (d0 = 1) */
        a5 += 0x10;                            /* $3590 */
        d3 = (u16)(d3 - 2);                    /* $3594 */
        d4 = (u16)(d4 - 2);                    /* $3596 */
    }
}

/* $354E with the character selection d1 ($40F4/$410E: d1 = $600F). */
void ga_wipe_start(GaMachine *m)
{
    ga_wipe_start_color(m, 0x600F);            /* $4100: d1 = $600F */
}

/* $3D54: blink color 14 of the CRAM with table $3D8A (menu and options). */
static void ga_title_blink(GaMachine *m)
{
    m->ram[0xC1AE] = (u8)(m->ram[0xC1AE] - 1);
    if (!(m->ram[0xC1AE] & 0x80))
        return;
    m->ram[0xC1AE] = 4;
    {
        u8 d0 = m->ram[0xC1AF];
        ga_vdp_ctrl(m, 0xC01C);                /* $3D66: CRAM[$1C] */
        ga_vdp_ctrl(m, 0x0000);
        ga_vdp_data(m, ga_read16(m, 0x3D8Au + (u32)d0));
        m->ram[0xC1AF] = (u8)((m->ram[0xC1AF] + 2) & 0x1E);
    }
}

/* $3BA4: applies the control preset $FE36 — rewrites the 3 lines of
 * VRAM $0764/$3E64/$4640 (offsets at $17182 + preset*3, data at $1716C)
 * with base tile $C110 and points $FE38 to the remap $17194. */
static void ga_options_control(GaMachine *m)
{
    u32 d0 = (u32)m->ram[0xFE36] * 3u;
    u32 a1 = 0x17182u + d0;
    u32 cmds[3];
    int i;

    ga_write32(m, 0xFFFE38, 0x17194u + d0);
    cmds[0] = 0x47640003u;
    cmds[1] = 0x47E40003u;
    cmds[2] = 0x48640003u;
    for (i = 0; i < 3; i++) {
        u32 p = 0x1716Cu + m->rom[a1 + (u32)i];
        ga_vdp_ctrl(m, (u16)(cmds[i] >> 16));
        ga_vdp_ctrl(m, (u16)cmds[i]);
        for (;;) {
            u8 b = m->rom[p++];
            if (b == 0xFF)
                break;
            if (b == 0xFE) {                   /* $2E34: next line */
                cmds[i] += 0x800000u;
                ga_vdp_ctrl(m, (u16)(cmds[i] >> 16));
                ga_vdp_ctrl(m, (u16)cmds[i]);
                continue;
            }
            ga_vdp_data(m, (u16)(ga_read16(m, 0xFFC110) + b));
        }
    }
}

/* $3D1E: displays $C1A4+1 in 2 digits in VRAM $DA60 (base font $C110). */
static void ga_soundtest_display(GaMachine *m)
{
    u8 d0 = (u8)(m->ram[0xC1A4] + 1);
    s16 d2 = -1;

    ga_vdp_ctrl(m, 0x5A60);                    /* $3D24: VRAM $DA60 */
    ga_vdp_ctrl(m, 0x0003);
    do {
        d2++;
        d0 = (u8)(d0 - 10);                    /* $3D34 subi.b */
    } while (!(d0 & 0x80));
    d0 = (u8)(d0 + 10);
    ga_vdp_data(m, (u16)(d2 + 0x301));         /* $3D3E/$3D42 */
    ga_vdp_data(m, (u16)(d0 + 0x301));         /* $3D48/$3D4C */
}

/* ------------------------------------------------------------------ */
/* Mode 2 — character selection ($4016)                              */
/* ------------------------------------------------------------------ */

/* $F410: DMA of `words` words from ROM (a6) to the VDP (command d7).
 * The original program R19..R23 triggers the DMA; here the transfer is
 * synchronous — the final VRAM state is the same. */
static void ga_dma_rom(GaMachine *m, u32 cmd, u32 src, u32 words)
{
    ga_dma_f410(m, cmd, src, words);
}

/* $2E60: decodes Nemesis into `pos` and writes to the current VDP address
 * (the caller emits the command before). */
static void ga_nemesis_to_vdp(GaMachine *m, u32 pos, u8 *buf, u32 bufsz)
{
    u32 used = 0, out, i;
    ga_nemesis_ram_table(m, pos);   /* $2F1C: tabela em $C900 */
    if (ga_nemesis_decode(m->rom + pos, m->rom_size - pos, buf, bufsz, &used) != 0)
        return;
    out = (u32)(((m->rom[pos] << 8) | m->rom[pos + 1]) & 0x7FFF) * 32u;
    for (i = 0; i < out; i += 2)
        ga_vdp_data(m, (u16)((buf[i] << 8) | buf[i + 1]));
}

/* $436E: the 3 type 7 objects (characters) from the selection in $D000 (P1) and, in
 * 2-player mode ($C105 bit4), 3 more in $D180 (P2). Each stores in
 * +$38/+$3C the players' states, the orbit center in +$66/+$68, the
 * radius in +$62/+$64 and the character index (1..3) in +$5E. */
static void ga_select_objects(GaMachine *m)
{
    int set;
    for (set = 0; set < 2; set++) {
        u32 a0, a1p, a2p;
        u16 cx, cy;
        int k;
        if (set && !(m->ram[0xC105] & 0x10))
            break;
        a0 = set ? 0xFFD180u : 0xFFD000u;
        a1p = set ? 0xFFFFC1A8u : 0xFFFFC1A0u; /* $38 (full RAM address) */
        a2p = set ? 0xFFFFC1A0u : 0xFFFFC1A8u; /* $3C */
        cx = 0x0130;                           /* d0 -> +$66 */
        cy = set ? 0x0140 : 0x00C0;            /* d1 -> +$68 */
        for (k = 0; k < 3; k++) {
            u32 tbl = 0x440Cu + (u32)k * 8u;
            m->ram[a0 & 0xFFFF] = 7;           /* $43B8 */
            ga_write32(m, a0 + 0x0A, ga_read32(m, tbl));
            ga_write16(m, a0 + 0x08, ga_read16(m, tbl + 4));
            ga_write16(m, a0 + 0x60, ga_read16(m, tbl + 6));
            ga_write32(m, a0 + 0x38, a1p);
            ga_write32(m, a0 + 0x3C, a2p);
            m->ram[(a0 + 0x5E) & 0xFFFF] = (u8)(k + 1);
            ga_write16(m, a0 + 0x66, cx);
            ga_write16(m, a0 + 0x68, cy);
            ga_write16(m, a0 + 0x62, 0x0010);
            ga_write16(m, a0 + 0x64, 0x0018);
            ga_object_orbit(m, a0, 0);         /* $43EA: jsr $B8F4 (d5=0) */
            ga_write16(m, a0 + 0x20, (u16)(ga_read16(m, a0 + 0x18) - 0x80));
            a0 += 0x80;                        /* $4400 */
        }
    }
}

/* Type 7 ($4424): character rotating around the center. The step comes from
 * +$2 of the player's state ($10 = right, $F0 = left). When the angle
 * crosses a multiple of $1000 (front), lock the character (+$4) and stop the
 * rotation; if the object is confirmed by the player (or the other player
 * grabbed the same character), hide it (bit7 of +$2). */
static void obj_type7(GaMachine *m, u32 a0)
{
    u32 a1, a2;
    s16 step;
    u8 me;

    m->ram[a0 & 0xFFFF] = (u8)(m->ram[a0 & 0xFFFF] | 0x80);   /* $4424 bset */
    a1 = ga_read32(m, a0 + 0x38);              /* $4428: estado do jogador */
    a2 = ga_read32(m, a0 + 0x3C);              /* $442C: estado do outro */
    step = (s16)ga_read16(m, a1 + 0x02);       /* $4430 */
    ga_object_orbit(m, a0, step);              /* $4434 */

    if ((ga_read16(m, a0 + 0x60) & 0x0FF0) == 0) {     /* $443A-$4442 */
        if (m->ram[(a0 + 0x02) & 0xFFFF] & 0x80) {     /* $4444: escondido */
            ga_write16(m, a1 + 0x02, 0x0010);          /* $444C */
        } else {
            m->ram[(a1 + 0x04) & 0xFFFF] = m->ram[(a0 + 0x5E) & 0xFFFF];
            ga_write16(m, a1 + 0x02, 0);               /* $445A */
        }
    }
    me = m->ram[(a0 + 0x5E) & 0xFFFF];
    {
        u8 d0 = m->ram[(a2 + 0x05) & 0xFFFF];          /* $445E */
        if (d0 != 0 && d0 == me) {
            m->ram[(a0 + 0x02) & 0xFFFF] |= 0x80;      /* $4476 */
        } else {
            d0 = m->ram[(a1 + 0x05) & 0xFFFF];         /* $446A */
            if (d0 != 0 && d0 != me)
                m->ram[(a0 + 0x02) & 0xFFFF] |= 0x80;  /* $4476 */
        }
    }
    ga_write16(m, a0 + 0x20, (u16)(ga_read16(m, a0 + 0x18) - 0x80));  /* $447C */
    {
        u16 d0 = 0x0040;                           /* $4488: prioridade por Y */
        if (ga_read16(m, a0 + 0x18) >= 0x0128)
            d0 = (ga_read16(m, a0 + 0x18) >= 0x0138) ? 0 : 0x0020;
        m->ram[(a0 + 0x17) & 0xFFFF] = (u8)d0;
    }
}

/* $42A0: scene selection dashboard (secret phase selection code) —
 * up/down changes $FE2C (0..7) and writes $C110 + $FE2C + 2 to VRAM $C082.
 * Only runs when $C1B0 != 0 ($4298 tst.w / bne). */
static void ga_select_scene_display(GaMachine *m)
{
    u16 d0 = m->ram[0xC177];
    u32 a0 = 0xFFFE2C;

    if (d0 & 0x01)                         /* $42AA: cima */
        ga_write16(m, a0, (u16)((ga_read16(m, a0) + 1) & 7));
    if (d0 & 0x02)                         /* $42B4: baixo */
        ga_write16(m, a0, (u16)((ga_read16(m, a0) - 1) & 7));
    ga_vdp_ctrl(m, 0x4082);                /* $42C6: VRAM $C082 */
    ga_vdp_ctrl(m, 0x0003);
    ga_vdp_data(m, (u16)(ga_read16(m, 0xFFC110) +
                         ga_read16(m, a0) + 2));   /* $42BE-$42D0 */
}

/* $4116: (a6) = (($FE35*$10)+$30)<<8 (base da arte do personagem). */
static void ga_select_art_base(GaMachine *m, u32 a6)
{
    u16 d0 = (u16)((m->ram[0xFE35] * 0x10) + 0x30);
    ga_write16(m, a6, (u16)(d0 << 8));
}

/* $412A: d0 = confirmed character (1..3); writes index-1 to +$7 and the 2
 * art pointers from table $4140 to +$8/+$C of list a1. */
static void ga_select_char_art(GaMachine *m, u8 d0, u32 a1)
{
    u32 a2;
    if (d0 == 0)
        d0 = 1;
    d0--;
    m->ram[(a1 + 0x07) & 0xFFFF] = d0;
    a2 = 0x4140u + (u32)d0 * 8u;
    ga_write32(m, a1 + 0x08, ga_read32(m, a2));
    ga_write32(m, a1 + 0x0C, ga_read32(m, a2 + 4));
}

/* Initialization equivalent to player confirmation on the selection screen. */
void ga_direct_player_init(GaMachine *m, u8 character)
{
    ga_write16(m, 0xFFFE7C, 0x0300);
    ga_write16(m, 0xFFFE80, 0x0100);
    ga_select_art_base(m, 0xFFFE7E);
    ga_select_char_art(m, (u8)(character + 1), 0xFFFE7C);
}

/* $4158/$4182: read the 2 players. State per player ($C1A0/$C1A8):
 * +0 bit0 = selecting, +2 = spin step (0 = stopped), +4 = current character
 * (of the object in front), +5 = confirmed. */
static void ga_select_input(GaMachine *m)
{
    int p;
    for (p = 0; p < 2; p++) {
        u32 a5 = p ? 0xFFC1A8u : 0xFFC1A0u;
        u32 a3 = p ? 0xFFC1A0u : 0xFFC1A8u;
        u32 a6 = p ? 0xFFC178u : 0xFFC176u;
        u32 a4 = p ? 0xFFFE8Bu : 0xFFFE83u;

        if (p == 1 && !(m->ram[0xC105] & 0x10))
            break;
        if (m->ram[(a5 + 0x05) & 0xFFFF] != 0)         /* $4182: confirmado */
            continue;
        if (m->ram[a5 & 0xFFFF] & 0x01) {              /* $4188 */
            goto commit;
        }
        if (ga_read16(m, a5 + 0x02) != 0)              /* $4190: girando */
            goto rotate;
        if (!(m->ram[(a6 + 0x01) & 0xFFFF] & 0xF0))    /* $4196: borda */
            goto rotate;
        if (m->ram[(a3 + 0x05) & 0xFFFF] ==
            m->ram[(a5 + 0x04) & 0xFFFF])              /* $41A0 */
            goto rotate;
        m->ram[a5 & 0xFFFF] |= 0x01;                   /* $41AA bset #0 */
        ga_write8(m, 0xA01C06, 0xAE);                  /* $41B0: som $AE */
    commit:                                            /* $41B6 */
        m->ram[(a5 + 0x05) & 0xFFFF] = m->ram[(a5 + 0x04) & 0xFFFF];
        m->ram[a4 & 0xFFFF] = (u8)(m->ram[(a5 + 0x04) & 0xFFFF] - 1);
        continue;
    rotate:                                            /* $41C4 */
        {
            u16 d0 = 0;
            if (m->ram[a6 & 0xFFFF] & 0x04)            /* esquerda */
                d0 = 0xFFF0;
            else if (m->ram[a6 & 0xFFFF] & 0x08)       /* direita */
                d0 = 0x0010;
            if (d0)
                ga_write16(m, a5 + 0x02, d0);          /* $41D6 */
        }
    }
}

/* $41DC: init of mode 2 — clears, loads font/art/palettes, builds the
 * name table for plane B ($E186/$E418/$E980), creates type 7 objects, enables
 * VBlank, performs the fade, and requests music $89. */
static void ga_select_init(GaMachine *m)
{
    static u8 nbuf[0x4000];
    u32 pos, i;

    ga_vblank_shadow_off(m);                   /* $41E0 bsr $2C84 */
    ga_vdp_clear_screen(m);                    /* $41E4 bsr $D40 */
    ga_clear_c000(m);                          /* $41E8 bsr $2DA6 */
    ga_vdp_ctrl(m, 0x8700);                    /* $41EC: R7 = $00 */
    for (i = 0; i < 16; i++)                   /* $41F4-$4206 */
        m->ram[0xC1A0 + i] = 0;
    m->ram[0xC1A4] = 1;                        /* $4208 */
    m->ram[0xC1AC] = 1;                        /* $420E */
    for (i = 0; i < 8; i++)                    /* $4214: $FE7C..$FE9B */
        ga_write32(m, 0xFFFE7C + i * 4, 0);

    ga_vdp_ctrl(m, 0x6400);                    /* $4222: VRAM $0000, 32 words */
    ga_vdp_ctrl(m, 0x0000);
    for (i = 0; i < 0x20; i++)
        ga_vdp_data(m, 0);

    ga_write16(m, 0xFFC110, 0x012C);           /* $424A */
    ga_vdp_ctrl(m, 0x6580);                    /* $423A: Nemesis $7F852 -> $2580 */
    ga_vdp_ctrl(m, 0x0000);
    ga_nemesis_to_vdp(m, 0x7F852, nbuf, sizeof nbuf);

    pos = 0x44A6;                              /* $4254: paleta 0..2 */
    ga_queue_ram(m, &pos);

    pos = 0x2F1DA;                             /* $4262 bsr $42D8: paleta 3 */
    ga_queue_ram(m, &pos);
    ga_dma_rom(m, 0x60000001u, 0x4C548, 0x180);    /* $4330: personagem 1 */
    ga_dma_rom(m, 0x63000001u, 0x66326, 0x140);    /* personagem 2 */
    ga_dma_rom(m, 0x65800001u, 0x55ED2, 0x1F0);    /* personagem 3 */
    ga_vdp_ctrl(m, 0x4000);                    /* $42E0: Nemesis $2F1FC -> $0000 */
    ga_vdp_ctrl(m, 0x0000);
    ga_nemesis_to_vdp(m, 0x2F1FC, nbuf, sizeof nbuf);
    pos = 0x2E89C;                             /* $42F4: RLE -> $E418 (8x11) */
    ga_plane_words_decode(m, &pos, 0x6000, &m->ram[0x2000], 0x1000);   /* a1 = $FF2000 as in ROM */
    ga_row_copy_words(m, 0x64180003u, &m->ram[0x2000], 8, 11);
    pos = 0x2E8C8;                             /* $4310: RLE -> $E980 (32x9) */
    ga_plane_words_decode(m, &pos, 0x6000, &m->ram[0x2000], 0x1000);   /* a1 = $FF2000 as in ROM */
    ga_row_copy_words(m, 0x69800003u, &m->ram[0x2000], 32, 9);
    ga_hscroll_shadow_full(m);                 /* $432C bra $2CA2 */

    pos = 0x2E87A;                             /* $4266: RLE -> $E186 (25x3) */
    ga_plane_words_decode(m, &pos, 0x6000, &m->ram[0x2000], 0x1000);   /* a1 = $FF2000 as in ROM */
    ga_row_copy_words(m, 0x61860003u, &m->ram[0x2000], 25, 3);

    ga_select_objects(m);                      /* $427E bsr $436E */
    ga_vblank_shadow_on(m);                    /* $4286 bsr $2C7C */
    ga_wait_vblank(m);                         /* $428A bsr $CBC */
    ga_cram_lerp(m);                           /* $428E bsr $2FBE */
    ga_stage_sound_cmd(m, 0x89);                     /* $4292: music $89 */
}

/* $4016: mode 2 (character selection). */
void ga_mode_select(GaMachine *m)
{
    u8 was = m->ram[0xC172];
    m->ram[0xC172] = (u8)(was | 0x80);         /* $4016: bset #7,$C172 */
    if (!(was & 0x80)) {                       /* $401C beq: toda entrada no modo */
        m->select_first = 1;                   /* (just for logging tests) */
        ga_select_init(m);                     /* $41DC */
        return;
    }
    ga_wait_vblank(m);                         /* $4020 bsr $CBC */
    ga_select_input(m);                        /* $4028 bsr $4158 */
    ga_objects_run(m);                         /* $402C jsr $B638 */

    if (m->ram[0xC1A5] != 0) {                 /* $4032: P1 confirmou */
        if (!(m->ram[0xC105] & 0x10) || m->ram[0xC1AD] != 0)
            goto start;                        /* $407A */
    }
    if (!(ga_read16(m, 0xFFC104) & 0x0601)) {  /* $4046-$404E */
        u8 d0 = m->ram[0xC176];
        if (!(d0 & 0x09) && d0 == 0x96)        /* $4050-$4062 */
            m->ram[0xC1B0] = 1;
        if (d0 == 0x66)                        /* $4068-$406E */
            m->ram[0xFE34] = 9;
    }
    /* $4074 bsr $4298: `tst.w $C1B0 / bne $42A0` — the scene selector only
     * appears with the secret code ($C1B0 = 1 by the $96 combo). (The trainer
     * swapped the `tst` with `bra.b $429C`, bypassing the previous Z branch.) */
    if (ga_read16(m, 0xFFC1B0) != 0)
        ga_select_scene_display(m);
    return;

start:                                         /* $407A */
    if (m->ram[0xC105] & 0x01) {               /* 2 jogadores */
        m->ram[0xC105] |= 0x10;                /* $4082 */
        ga_write16(m, 0xFFFE8C, 0x0300);       /* $4088 */
        ga_write16(m, 0xFFFE90, 0x0100);       /* $408E */
        ga_select_art_base(m, 0xFFFE8E);       /* $4094 bsr $4116 */
        ga_select_char_art(m, m->ram[0xC1AD], 0xFFFE8C);   /* $409C bsr $412A */
    }
    m->ram[0xC105] |= 0x02;                    /* $40AA bset #1 */
    ga_write16(m, 0xFFFE7C, 0x0300);           /* $40B0 */
    ga_write16(m, 0xFFFE80, 0x0100);           /* $40B6 (o trainer usava $0400) */
    ga_select_art_base(m, 0xFFFE7E);           /* $40BC bsr $4116 */
    ga_select_char_art(m, m->ram[0xC1A5], 0xFFFE7C);       /* $40C4 bsr $412A */
    ga_write16(m, 0xFFC1B0, 0);                /* $40D2 */
    if (m->ram[0xC104] & 0x04) {               /* $40D6: BEGINNER */
        if (ga_read16(m, 0xFFFE2C) >= 3)
            ga_write16(m, 0xFFFE2C, 2);        /* $40E6 */
    }
    if (m->ram[0xC104] & 0x02) {               /* $40EC: THE DUEL */
        ga_write16(m, 0xFFC170, 0x0034);       /* $4108: modo 13 */
    } else {
        ga_write16(m, 0xFFC170, 0x000C);       /* $40F4: modo 3 */
        ga_stage_sound_cmd(m, 0xE0);                 /* $40FA: music $E0 */
    }
    ga_wipe_start(m);                          /* $4100/$410E bra $354E */
}

/* $5790 (type 6): the character that walks on the map in mode $18. The init
 * points to the art $14316, weapon counter $C324 and initial position from
 * the table $57CC[scene]; the frame reads the path points in $5950[scene]
 * (d6,d7 pairs ending with a byte with bit7), draws the map block
 * ($FF2000) on plane A and moves 1 px in the direction of the table $58D3. */
static void obj_type6(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {           /* $5790 bset/beq */
        u16 scene;
        m->ram[a0 & 0xFFFF] |= 0x80;
        ga_write16(m, 0xFFC324, 1);                /* $5796 */
        ga_write32(m, a0 + 0x0A, 0x00014316u);     /* $579C */
        ga_write16(m, a0 + 0x20, 0x0080);          /* $57A4 */
        scene = ga_read16(m, 0xFFFE2C);
        ga_write16(m, a0 + 0x1C,
                   ga_read16(m, 0x57CCu + (u32)scene * 4u));   /* $57B2 */
        ga_write16(m, a0 + 0x28,
                   ga_read16(m, 0x57CEu + (u32)scene * 4u));   /* $57B8 */
        ga_write16(m, a0 + 0x18, 0x0080);          /* $57BE */
        ga_write16(m, a0 + 0x2C, 0x0028);          /* $57C4 */
        return;
    }
    if (ga_read16(m, a0 + 0x2C) != 0) {            /* $57EC */
        ga_write16(m, a0 + 0x2C, (u16)(ga_read16(m, a0 + 0x2C) - 1));
        return;
    }
    if (ga_read16(m, a0 + 0x2A) != 0) {            /* $57F8 */
        ga_write16(m, a0 + 0x1C, (u16)(ga_read16(m, a0 + 0x1C) + 2));
        ga_write16(m, a0 + 0x18, (u16)(ga_read16(m, a0 + 0x18) - 4));
        if ((s16)ga_read16(m, a0 + 0x18) < 0)
            ga_write16(m, a0 + 0x18, 0x0070);
        return;
    }
    if (ga_read16(m, a0 + 0x28) != 0) {            /* $5810 */
        ga_write16(m, a0 + 0x28, (u16)(ga_read16(m, a0 + 0x28) - 2));
        ga_write16(m, a0 + 0x18, (u16)(ga_read16(m, a0 + 0x18) + 4));
        ga_write16(m, a0 + 0x1C, (u16)(ga_read16(m, a0 + 0x1C) - 2));
        return;
    }
    if ((s16)ga_read16(m, 0xFFC324) < 0)           /* $5824 */
        return;
    {
        u16 c = (u16)(ga_read16(m, 0xFFC324) - 1);
        ga_write16(m, 0xFFC324, c);
        if (c != 0)
            goto l_58c0;
        ga_write16(m, 0xFFC324, 6);                /* $5834 */
        {
            u16 scene = ga_read16(m, 0xFFFE2C);
            u32 a6 = ga_read32(m, 0x5950u + (u32)scene * 4u) +
                     ga_read16(m, 0xFFC326);
            u16 d6, d7;
            ga_write16(m, 0xFFC326, (u16)(ga_read16(m, 0xFFC326) + 2));
            d6 = ga_read8(m, a6); a6++;
            d7 = ga_read8(m, a6);
            if (d6 & 0x80) {                       /* $5858 */
                ga_write16(m, 0xFFC324, 0xFFFF);
                ga_write16(m, a0 + 0x2A, 0xFFFF);
                return;
            }
            ga_write16(m, a0 + 0x18, (u16)(d6 * 8 + 0x80));   /* $586A */
            ga_write16(m, a0 + 0x1C, (u16)(d7 * 8 + 0x80));
            {
                u32 cmd = (u32)d6 * 0x80u + (u32)d7 * 2u + 0xC000u;
                u32 idx = (u32)(d6 - 4) * 20u + (u32)(d7 - 3) * 2u;
                cmd = ((cmd & 0x3FFFu) | 0x4000u) << 16;   /* VRAM write */
                cmd |= 0x0003u;                    /* A16-A14 = 3 ($C000) */
                ga_vdp_ctrl(m, (u16)(cmd >> 16));
                ga_vdp_ctrl(m, (u16)cmd);
                ga_vdp_data(m, ga_read16(m, 0xFF2000 + idx));   /* $58B8 */
            }
        }
l_58c0:
        {
            s8 d0 = (s8)ga_read8(m, 0x58D3u +
                                 (u16)ga_read16(m, 0xFFC324));
            ga_write16(m, a0 + 0x1C,
                       (u16)(ga_read16(m, a0 + 0x1C) + (s16)d0));
            ga_write16(m, a0 + 0x18,
                       (u16)(ga_read16(m, a0 + 0x18) + 1));
        }
    }
}

/* $B638: sprite list cursor at $C184 ($CB00), iterates through the 64 objects and
 * "returns" to the list builder $B506 (in the original, it's the pea tail call). */
static void stage_obj_dispatch_other(GaMachine *m, u32 a0, int frozen_check);

void ga_objects_run(GaMachine *m)
{
    int i;
    ga_write16(m, 0xFFC184, 0xCB00);
    m->sat_link = 1;                            /* $B58C: 1o link da lista */
    for (i = 0; i < 64; i++) {
        u32 base = 0xFFD000 + (u32)i * 0x80;
        u8 type = m->ram[base & 0xFFFF];
        if (!type)
            continue;
        m->last_object_type = type & 0x7F;
        if ((type & 0x7F) == 1)
            obj_type1(m, base);                 /* $885A */
        else if ((type & 0x7F) == 2)
            obj_type2(m, base);                 /* $8932 */
        else if ((type & 0x7F) == 3)
            obj_type3(m, base);                 /* $893C */
        else if ((type & 0x7F) == 4)
            obj_type4(m, base);                 /* $8958 */
        else if ((type & 0x7F) == 5)
            obj_type5(m, base);                 /* $8992 */
        else if ((type & 0x7F) == 6)
            obj_type6(m, base);                 /* $5790 (mapa do modo $18) */
        else if ((type & 0x7F) == 7)
            obj_type7(m, base);                 /* $4424 (character selection) */
        else if ((type & 0x7F) != 0)            /* $B76C[0] = $B70E: rts */
            stage_obj_dispatch_other(m, base, 0);   /* $B73A: jmp $B76C(pc,d0) */
    }
    obj_build_list(m);                          /* tail call -> $B506 */
}

/* ================================================================== */
/* Motor do stage ($B662) — jogadores, alvos e objetos de $D100/$D500  */
/* ================================================================== */

/* $B17E: destroys the object when it leaves the vertical range ($18 + $70 > $2C0).
 * Only acts in modes $0C/$1C/$34/$38/$24/$10 and within $D100..$D400; in stage modes it decrements the live object counter ($C26C). */
static void stage_obj_kill_y(GaMachine *m, u32 a0) {
    u32 d0;
    if (m->ram[(a0 + 2) & 0xFFFF] & 0x01)
        return;
    d0 = ga_read32(m, a0 + 0x18) - ga_read32(m, 0xFFC204);   /* $B186-$B192 */
    ga_write32(m, a0 + 0x18, d0);
    if ((u16)((u16)(d0 >> 16) + 0x70) <= 0x02C0)             /* $B196-$B1A0 */
        return;
    if (m->ram[0xC173] != 0x0C)
        goto kill;
    if (a0 < 0xFFD100 || a0 > 0xFFD400)
        goto kill;
    {
        u16 c = (u16)(ga_read16(m, 0xFFC26C) - 1);           /* $B1C6 */
        ga_write16(m, 0xFFC26C, c);
        if (c & 0x8000)
            ga_write16(m, 0xFFC26C, 0);
    }
kill:
    ga_object_kill(m, a0);                      /* $B41C */
}

/* $B1D4: same for the X axis ($1C + $E0 > $500). */
static void stage_obj_kill_x(GaMachine *m, u32 a0) {
    u32 d0;
    if (m->ram[(a0 + 2) & 0xFFFF] & 0x01)
        return;
    d0 = ga_read32(m, a0 + 0x1C) - ga_read32(m, 0xFFC208);
    ga_write32(m, a0 + 0x1C, d0);
    if ((u16)((u16)(d0 >> 16) + 0xE0) <= 0x0500)
        return;
    if (m->ram[0xC173] != 0x0C)
        goto kill;
    if (a0 < 0xFFD100 || a0 > 0xFFD400)
        goto kill;
    {
        u16 c = (u16)(ga_read16(m, 0xFFC26C) - 1);
        ga_write16(m, 0xFFC26C, c);
        if (c & 0x8000)
            ga_write16(m, 0xFFC26C, 0);
    }
kill:
    ga_object_kill(m, a0);
}

/* $BD7C: collision between the two players (2-player mode). Compares the
 * distance in $20 and, if < 8, enables the "push" (marks +$38/+44). */
static void stage_duel_collide(GaMachine *m) {
    u32 a0 = 0xFFD000, a3 = 0xFFD080;
    s32 d0 = (s16)(ga_read16(m, a0 + 0x20) - ga_read16(m, a3 + 0x20));
    if (d0 < 0) d0 = -d0;
    if (d0 >= 8)
        return;
    /* $BD98: only when both are "alive" and without the $2 status bit */
    if ((m->ram[(a0 + 2) & 0xFFFF] & 0x02) &&
        !(m->ram[(a3 + 2) & 0xFFFF] & 0x04) &&
        !(m->ram[(a3 + 3) & 0xFFFF] & 0x01)) {
        u32 a2 = a3 - 0x180;
        s32 v0 = (s16)ga_read16(m, a0 - 0x176);
        s32 v1 = (s16)ga_read16(m, a0 - 0x178);
        s32 v2 = (s16)ga_read16(m, a0 - 0x172);
        s32 v3 = (s16)ga_read16(m, a0 - 0x174);
        if (v0 <= (s16)ga_read16(m, a2) && v1 >= (s16)ga_read16(m, a2 + 2) &&
            v2 <= (s16)ga_read16(m, a2 + 4) && v3 >= (s16)ga_read16(m, a2 + 6))
            goto push_a3;
    }
    if (!(m->ram[(a3 + 2) & 0xFFFF] & 0x02))
        return;
    if (m->ram[(a0 + 2) & 0xFFFF] & 0x04)
        return;
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x01)
        return;
    {
        u32 a2 = a0 - 0x180;
        s32 v0 = (s16)ga_read16(m, a3 - 0x176);
        s32 v1 = (s16)ga_read16(m, a3 - 0x178);
        s32 v2 = (s16)ga_read16(m, a3 - 0x172);
        s32 v3 = (s16)ga_read16(m, a3 - 0x174);
        if (v0 > (s16)ga_read16(m, a2) || v1 < (s16)ga_read16(m, a2 + 2) ||
            v2 > (s16)ga_read16(m, a2 + 4) || v3 < (s16)ga_read16(m, a2 + 6))
            return;
    }
    ga_write32(m, a0 + 0x38, a3);               /* $BE14 */
    ga_write32(m, a3 + 0x38, a0);
    m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;
    m->ram[(a3 + 3) & 0xFFFF] |= 0x80;
    m->ram[(a0 + 3) & 0xFFFF] |= 0x40;
    if (m->ram[(a3 + 0x44) & 0xFFFF] & 0x01)
        m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;
    else
        m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
    return;
push_a3:
    ga_write32(m, a3 + 0x38, a0);               /* $BE46 */
    ga_write32(m, a0 + 0x38, a3);
    m->ram[(a3 + 2) & 0xFFFF] &= (u8)~0x02;
    m->ram[(a0 + 3) & 0xFFFF] |= 0x80;
    m->ram[(a3 + 3) & 0xFFFF] |= 0x40;
    if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)
        m->ram[(a3 + 0x44) & 0xFFFF] &= (u8)~0x01;
    else
        m->ram[(a3 + 0x44) & 0xFFFF] |= 0x01;
}

/* $B39A: integrates the object's position (vx/vy and the "floor"), with the camera offset ($C204/$C208) applied when the object is not locked to the world. */
static void stage_obj_integrate(GaMachine *m, u32 a0) {
    u32 d1 = 0;
    u32 d0;

    if (m->ram[0xC1C1] & 0x01)                  /* $B39A: frozen game */
        return;
    if (!(m->ram[(a0 + 2) & 0xFFFF] & 0x01))
        d1 = (u32)0 - ga_read32(m, 0xFFC204);   /* d1 = -$C204 */
    d0 = ga_read32(m, a0 + 0x28);
    d0 += d1;
    ga_write32(m, a0 + 0x5A, ga_read32(m, a0 + 0x5A) + d0);     /* $B3B8 add.l */
    ga_write16(m, a0 + 0x5A,
               (u16)(ga_read16(m, a0 + 0x5A) & 0x3FF));         /* $B3BC andi.w: only the upper word */
    d0 = ga_read32(m, a0 + 0x30);
    ga_write32(m, a0 + 0x20, ga_read32(m, a0 + 0x20) + d0);
    d0 += d1;
    {
        u32 d2 = ga_read32(m, a0 + 0x34);
        ga_write32(m, a0 + 0x24, ga_read32(m, a0 + 0x24) + d2);
        d0 += d2;
    }
    ga_write32(m, a0 + 0x18, ga_read32(m, a0 + 0x18) + d0);
    /* $B3DA..$B400: on the diagonal (+$30 and +$2C are non-zero) the ROM subtracts $8000 from
     * the velocity X. `bmi $B3F8` SKIPS the negation when vx < 0; with vx >= 0 it negates
     * d1 and d0 ($B3F4/$B3F6). The `cmpi.l #$10000 / bcc` is unsigned: with d0
     * negative (in both cases) d1 remains. With vz or vx zero, d0 is what remains
     * from the sum of Y ($B3D6) and d1 = 0 anyway. */
    d1 = 0;                                         /* $B3DA */
    if (ga_read32(m, a0 + 0x30) != 0 &&             /* $B3DC tst.l $30 */
        ga_read32(m, a0 + 0x2C) != 0) {             /* $B3E2 tst.l $2C */
        d1 = 0x00008000;                            /* $B3E8 */
        d0 = ga_read32(m, a0 + 0x2C);               /* $B3EE */
        if (!(d0 & 0x80000000u)) {                  /* $B3F2 bmi $B3F8 */
            d1 = (u32)-(s32)d1;                     /* $B3F4 neg.l d1 */
            d0 = (u32)-(s32)d0;                     /* $B3F6 neg.l d0 */
        }
    }
    if (d0 < 0x00010000u)                           /* $B3F8 cmpi.l / bcc */
        d1 = 0;                                     /* $B400 clr.l d1 */
    d0 = ga_read32(m, a0 + 0x2C) + d1;
    if (!(m->ram[(a0 + 2) & 0xFFFF] & 0x01))
        d0 -= ga_read32(m, 0xFFC208);
    ga_write32(m, a0 + 0x1C, ga_read32(m, a0 + 0x1C) + d0);
}

/* $B33C: pins the object to the floor of the vertical lane ($18 < $15C pushes
 * downward) and at the horizontal limits ($B0..$190). */
static void stage_obj_floor_clamp(GaMachine *m, u32 a0) {
    u16 d7 = ga_stage_bfd6(m, a0, 0, -8, NULL, NULL, NULL);
    if (d7 != 0x8200) {
        u16 d2 = (u16)(0x015C - ga_read16(m, a0 + 0x18));
        if (d2 & 0x8000) {                      /* bcc: $18 <= $15C */
            int carry = 0;
            u16 h = ga_read16(m, a0 + 0x24);
            u16 d7b = ga_stage_bfd6(m, a0, (s16)d2, -8, NULL, NULL,
                                    &carry);
            if (!(!carry && (s16)(d7b - h) < 0)) {   /* $B35A: bmi -> pula */
                ga_write16(m, a0 + 0x18,
                           (u16)(ga_read16(m, a0 + 0x18) + d2));
                ga_write16(m, a0 + 0x20,
                           (u16)(ga_read16(m, a0 + 0x20) + d2));
                ga_write16(m, a0 + 0x5A,
                           (u16)(ga_read16(m, a0 + 0x5A) + d2) & 0x3FF);
            }
        }
    }
    if ((u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F) != 0x68) {
        /* Widescreen: the console screen clamp ($B0..$190 = 48 px margin
         * in a 320-frame) follows xoff; otherwise the player stops 48 px
         * INSIDE the wide view ("invisible wall") and the extra area becomes
         * unreachable. With xoff = 0 are the original values. */
        u16 lo = (u16)(0x00B0 - (u16)ga_wide_xoff(m));
        u16 hi = (u16)(0x0190 + (u16)ga_wide_xoff(m));
        if (ga_read16(m, a0 + 0x1C) >= hi)
            ga_write16(m, a0 + 0x1C, hi);
        else if (ga_read16(m, a0 + 0x1C) < lo)
            ga_write16(m, a0 + 0x1C, lo);
    }
}

/* $B1F8: moves the camera to the player (speed of 1 px/frame in 16.16) and
 * applies the script overrides ($C23E/$C242); $10C6 clips to the bounds. */
static void stage_obj_camera_lead(GaMachine *m) {
    u8 mode = m->ram[0xC173];
    int b312 = 0;

    if (mode == 0x0C || mode == 0x1C || mode == 0x10) {
        /* $B230 */
        if (!(m->ram[0xC104] & 0x08)) {
            u16 d2 = 0x0120;
            u16 d0 = 0, d1 = 0;
            if (m->ram[0xC105] & 0x02)
                d0 = (u16)(ga_read16(m, 0xFFD01C) - d2);
            if (m->ram[0xC105] & 0x10)
                d1 = (u16)(ga_read16(m, 0xFFD09C) - d2);
            ga_write32(m, 0xFFC208, 0);         /* $B262 */
            if (!(m->ram[0xC201] & 0x01)) {     /* $B266 */
                u16 s = (u16)(d1 + d0);
                if (s != 0 && (s16)s >= 0 && !(m->ram[0xC200] & 0x01))
                    ga_write32(m, 0xFFC208, 0x00010000);   /* $B27C */
            }
            {
                u32 d2b = 0x8E0000u;
                u32 dd0 = 0, dd1 = 0;
                if (m->ram[0xFE2D] == 0x05)
                    d2b = 0xB00000u;
                if (m->ram[0xC105] & 0x02)
                    dd0 = ga_read32(m, 0xFFD05A) - d2b;
                if (m->ram[0xC105] & 0x10)
                    dd1 = ga_read32(m, 0xFFD0DA) - d2b;
                ga_write32(m, 0xFFC204, 0);     /* $B2B8 */
                dd0 += dd1;
                if ((s32)dd0 < 0) {             /* $B2BE */
                    if (dd0 < 0xFFFF0000u &&
                        !(m->ram[0xC201] & 0x08))
                        ga_write32(m, 0xFFC204, 0xFFFF0000u);   /* $B2E8 */
                } else if (dd0 >= 0x00010000u &&
                           !(m->ram[0xC201] & 0x04)) {
                    ga_write32(m, 0xFFC204, 0x00010000);        /* $B2D0 */
                }
            }
            /* $10C6: grampeia $C204 nos limites */
            {
                u32 d0 = ga_read32(m, 0xFFC20C);
                u32 d2v = ga_read32(m, 0xFFC204);
                if (d2v != 0) {
                    if ((s32)d2v >= 0) {
                        u16 hi = (u16)((d0 + d2v) >> 16);
                        if (hi < ga_read16(m, 0xFFC226)) {
                            m->ram[0xC201] &= (u8)~0x08;
                        } else {
                            m->ram[0xC201] |= 0x04;
                            ga_write32(m, 0xFFC204, 0);
                        }
                    } else {
                        u16 hi = (u16)((d0 + d2v) >> 16);
                        u16 d4 = ga_read16(m, 0xFFC224);
                        if (hi == d4 || (s16)hi < 0) {
                            m->ram[0xC201] |= 0x08;
                            ga_write32(m, 0xFFC204, 0);
                        } else {
                            m->ram[0xC201] &= (u8)~0x04;
                        }
                    }
                }
            }
        }
        /* $B2F4 */
        if (!(m->ram[0xC104] & 0x08)) {
            if (ga_read32(m, 0xFFC208) == 0)
                ga_write32(m, 0xFFC208, ga_read32(m, 0xFFC242));
            ga_write32(m, 0xFFC204,
                       ga_read32(m, 0xFFC204) - ga_read32(m, 0xFFC23E));
        }
        b312 = 1;
    } else if (mode == 0x34 || mode == 0x38 || mode == 0x24) {
        b312 = 1;
    }

    if (b312) {
        if (m->ram[0xC105] & 0x02) {
            stage_obj_integrate(m, 0xFFD000);   /* $B39A */
            stage_obj_floor_clamp(m, 0xFFD000); /* $B33C */
        }
        if (m->ram[0xC105] & 0x10) {
            stage_obj_integrate(m, 0xFFD080);
            stage_obj_floor_clamp(m, 0xFFD080);
        }
    }
}

/* $C3CA: for each active object of `a1` (d7+1 slots, stride $80) with the flag
 * $48 bit5, store (distance², pointer, side) in list `a2`; otherwise -1. */
static void stage_target_scan(GaMachine *m, u32 a0, u32 a1, u32 a2, int d7,
                              int d4) {
    int i;
    for (i = 0; i <= d7; i++) {
        if ((m->ram[a1 & 0xFFFF] & 0x80) &&
            (m->ram[(a1 + 0x48) & 0xFFFF] & 0x20)) {
            s32 dx = (s16)(ga_read16(m, a0 + 0x20) - ga_read16(m, a1 + 0x20));
            s32 dy = (s16)(ga_read16(m, a0 + 0x1C) - ga_read16(m, a1 + 0x1C));
            u32 d0;
            if (dx < 0) dx = -dx;
            if (dy < 0) dy = -dy;
            d0 = (u32)(dx * dx) + (u32)(dy * dy);
            ga_write32(m, a2, d0);
            ga_write32(m, a2 + 4, a1);
            ga_write16(m, a2 + 8, (u16)d4);
            a2 += 10;
        } else {
            ga_write32(m, a2, 0xFFFFFFFFu);      /* $C404 */
            a2 += 10;
        }
        a1 += 0x80;
    }
}

/* $C0EC: player targets ($D000/$D080 against $D100).
 *
 * The $C1A8 selects FOUR targets (two per player): d3/d4 = 1st/2nd of P1
 * (go to $C700/$C708), d5/d6 = 1st/2nd of P2 ($C73C/$C744). The port only had
 * d3/d5b and wrote the SECOND target of P1 to $C73C (P2 slot): with 1 player
 * the $46 of wave 4 was marked as P2 target (+$48 bit3) and the AI aimed at the
 * empty $D080 — the direction came out wrong (the pair walked to the back and fell
 * into the scene). See docs/PLANO-JOGO.md §5.16. */
void ga_stage_targets_players(GaMachine *m) {
    int d5 = 0;
    int i;
    m->stage_target_runs++;
    for (i = 0; i < 64; i++)                     /* $C0F0: clr.l $C700..$C7FF */
        ga_write32(m, 0xFFC700 + (u32)i * 4u, 0);
    if (m->ram[0xD000] != 0 && !(m->ram[0xD002] & 0x08)) {
        stage_target_scan(m, 0xFFD000, 0xFFD100, 0xFFC700, 5, 0);
        d5 = 5;
    }
    if (m->ram[0xD080] != 0 && !(m->ram[0xD082] & 0x08)) {
        stage_target_scan(m, 0xFFD080, 0xFFD100, 0xFFC73C, 5, 1);
        d5 = 0x0B;
    }
    ga_write16(m, 0xFFC7F0, (u16)d5);            /* $C146 */
    if (d5 == 0)
        return;
    {
        int n = d5 + 1;                          /* entradas de 10 bytes */
        u32 sorted = 0xFFC778;
        for (i = 0; i < n; i++) {                /* $C166: selection */
            u32 a0 = 0xFFC700;
            u32 d0 = 0xFFFFFFFFu, d2 = 0xFFFFFFFFu;
            u16 d3i = 0xFFFF;
            u8 d4 = 0;
            int d6 = 0;
            while (d6 != n * 10) {
                u32 d1 = ga_read32(m, a0); a0 += 4;
                if (d0 <= d1) {
                    a0 += 6;
                } else {
                    d0 = d1;
                    d2 = ga_read32(m, a0); a0 += 4;
                    d3i = ga_read16(m, a0); a0 += 2;
                    d4 = (u8)d6;
                }
                d6 += 10;
            }
            ga_write32(m, sorted, d0);
            ga_write32(m, sorted + 4, d2);
            ga_write16(m, sorted + 8, d3i);
            sorted += 10;
            if (d0 == 0xFFFFFFFFu)
                break;
            ga_write32(m, 0xFFC700 + d4, 0xFFFFFFFFu);
        }
        {   /* $C1A8: quatro alvos (2 por jogador) */
            u32 a2 = 0xFFC778;
            u32 d3 = 0, d4 = 0, d5b = 0, d6b = 0;
            for (;;) {
                u32 d0 = ga_read32(m, a2);
                u32 d1;
                u16 d2;
                if (d0 == 0xFFFFFFFFu)
                    break;
                d1 = ga_read32(m, a2 + 4);
                d2 = ga_read16(m, a2 + 8);
                a2 += 10;
                if (d2 == 0) {                       /* lado do P1 */
                    if (m->ram[(d1 + 0x48) & 0xFFFF] & 0x01)
                        continue;
                    if (d1 == d5b || d1 == d6b)
                        continue;
                    if (d3 == 0) { d3 = d1; continue; }
                    if (d4 == 0) { d4 = d1; continue; }
                } else {                             /* lado do P2 */
                    if (m->ram[(d1 + 0x48) & 0xFFFF] & 0x01)
                        continue;
                    if (d1 == d3 || d1 == d4)
                        continue;
                    if (d5b == 0) { d5b = d1; continue; }
                    if (d6b == 0) { d6b = d1; continue; }
                }
            }
            ga_write32(m, 0xFFC700, d3);         /* $C20C */
            ga_write32(m, 0xFFC708, d4);         /* $C210 */
            ga_write32(m, 0xFFC73C, d5b);        /* $C214 */
            ga_write32(m, 0xFFC744, d6b);        /* $C218 */
            if (d3 != 0) {                       /* $C21C: lado do P1 */
                if (d4 != 0) {
                    if ((s16)ga_read16(m, d3 + 0x1C) <=
                        (s16)ga_read16(m, d4 + 0x1C)) {
                        m->ram[0xC704] = 1;
                        m->ram[0xC70C] = 0;
                    } else {
                        m->ram[0xC704] = 0;
                        m->ram[0xC70C] = 1;
                    }
                } else {
                    if ((s16)ga_read16(m, 0xFFD01C) <
                        (s16)ga_read16(m, d3 + 0x1C))
                        m->ram[0xC704] = 0;
                    else
                        m->ram[0xC704] = 1;
                }
            }
            if (d5b != 0) {                      /* $C26E: lado do P2 */
                if (d6b != 0) {
                    if ((s16)ga_read16(m, d5b + 0x1C) <=
                        (s16)ga_read16(m, d6b + 0x1C)) {
                        m->ram[0xC740] = 1;
                        m->ram[0xC748] = 0;
                    } else {
                        m->ram[0xC740] = 0;
                        m->ram[0xC748] = 1;
                    }
                } else {
                    if ((s16)ga_read16(m, 0xFFD080) <
                        (s16)ga_read16(m, d5b + 0x1C))
                        m->ram[0xC740] = 0;
                    else
                        m->ram[0xC740] = 1;
                }
            }
        }
    }
}

/* $C2C2: targets for enemies ($D400/$D480 against $D100). */
void ga_stage_targets_enemies(GaMachine *m) {
    int d5 = 0;
    int k;
    m->stage_target_runs++;
    for (k = 0; k < 64; k++)                     /* $C2C2..$C2CC: clr.l $C800..$C8FF */
        ga_write32(m, 0xFFC800 + (u32)k * 4u, 0);
    if (m->ram[0xD400] != 0 && (m->ram[0xD449] & 0x80)) {
        stage_target_scan(m, 0xFFD400, 0xFFD100, 0xFFC800, 5, 0);
        d5 = 5;
    }
    if (m->ram[0xD480] != 0 && (m->ram[0xD4C9] & 0x80)) {
        stage_target_scan(m, 0xFFD480, 0xFFD100, 0xFFC83C, 5, 1);
        d5 = 0x0B;
    }
    ga_write16(m, 0xFFC8F0, (u16)d5);            /* $C31C */
    if (d5 == 0)
        return;
    {
        int n = d5 + 1;
        u32 sorted = 0xFFC878;
        int i;
        u32 d3 = 0, d5b = 0;
        for (i = 0; i < n; i++) {                /* $C33A */
            u32 a0 = 0xFFC800;
            u32 d0 = 0xFFFFFFFFu, d2 = 0xFFFFFFFFu;
            u16 d3i = 0xFFFF;
            u8 d4 = 0;
            int d6 = 0;
            while (d6 != n * 10) {
                u32 d1 = ga_read32(m, a0); a0 += 4;
                if (d0 <= d1) {
                    a0 += 6;
                } else {
                    d0 = d1;
                    d2 = ga_read32(m, a0); a0 += 4;
                    d3i = ga_read16(m, a0); a0 += 2;
                    d4 = (u8)d6;
                }
                d6 += 10;
            }
            ga_write32(m, sorted, d0);
            ga_write32(m, sorted + 4, d2);
            ga_write16(m, sorted + 8, d3i);
            sorted += 10;
            if (d0 == 0xFFFFFFFFu)
                break;
            ga_write32(m, 0xFFC800 + d4, 0xFFFFFFFFu);
        }
        {   /* $C37C: dois alvos (flag bit1) */
            u32 a2 = 0xFFC878;
            for (;;) {
                u32 d0 = ga_read32(m, a2);
                u32 d1;
                u16 d2;
                if (d0 == 0xFFFFFFFFu)
                    break;
                d1 = ga_read32(m, a2 + 4);
                d2 = ga_read16(m, a2 + 8);
                a2 += 10;
                if (d2 == 0) {
                    if (!(m->ram[(d1 + 0x48) & 0xFFFF] & 0x02))
                        continue;
                    if (d1 == d5b)
                        continue;
                    if (d3 == 0) { d3 = d1; continue; }
                } else {
                    if (!(m->ram[(d1 + 0x48) & 0xFFFF] & 0x02))
                        continue;
                    if (d1 == d3)
                        continue;
                    if (d5b == 0) { d5b = d1; continue; }
                }
            }
        }
        ga_write32(m, 0xFFC800, d3);             /* $C3C0 */
        ga_write32(m, 0xFFC83C, d5b);
    }
}

/* ------------------------------------------------------------------ */
/* $8774 — animation frame streamer (called by ISR)          */
/* ------------------------------------------------------------------ */

/* $F410: DMA of `words` words from a 68k address (ROM or RAM) to
 * the VDP with command d7 (the caller issues the command first). */
static void ga_dma_words(GaMachine *m, u32 cmd, u32 src, u32 words) {
    ga_dma_f410(m, cmd, src, words);
}

/* $87EA: an animation streamer. a1 = requested/current pair ($D070/$D072),
 * a4 = base-source/entry pair ($D074/$D078). When the requested index changes,
 * traverse the table entry: (count word, offset word)
 * until a negative count, lifting each part to VRAM with command
 * d7 (which advances 2*count words per part). */
static void stage_anim_streamer(GaMachine *m, u32 d7, u32 a1, u32 a4) {
    u16 req = ga_read16(m, a1);
    u32 a6, table, p;

    if (req == ga_read16(m, a1 + 2))
        return;                                   /* $87EC: already updated */
    ga_write16(m, a1 + 2, req);                   /* $87F0 */
    a6 = ga_read32(m, a4);                        /* $87F4 */
    table = ga_read32(m, a4 + 4);                 /* $87F6 */
    p = ga_read32(m, table + (u32)req * 4u);      /* $87F8 */
    for (;;) {
        s16 cnt = (s16)ga_read16(m, p); p += 2;   /* $87FC */
        if (cnt < 0)
            break;                                /* $87FE bpl -> $8800 rts */
        {
            u16 off = ga_read16(m, p); p += 2;    /* $8808 */
            ga_dma_words(m, d7, a6 + off, (u32)cnt);  /* $880E jsr $F410 */
        }
        d7 += (u32)cnt << 17;                     /* $8814/$8816: +2*contagem */
        m->anim_uploads++;
    }
}

/* $8774: VBlank animation hook (jsr $C4A). Increments player animation frames (VRAM $B400/$BA00) and the two enemy banks
 * ($9800/$9C00 or $A000/$A400, alternated by bit0 of counter $C17B). */
void ga_vblank_anim_upload(GaMachine *m) {
    if (m->ram[0xC173] == 0x2C || m->ram[0xC173] == 0x30) {   /* $877A */
        stage_anim_streamer(m, 0x74000002u, 0xFFD070, 0xFFD074);
        stage_anim_streamer(m, 0x7A000002u, 0xFFD0F0, 0xFFD0F4);
        stage_anim_streamer(m, 0x58000002u, 0xFFD170, 0xFFD174);
        stage_anim_streamer(m, 0x60000002u, 0xFFD270, 0xFFD274);
        return;
    }
    stage_anim_streamer(m, 0x74000002u, 0xFFD070, 0xFFD074);
    stage_anim_streamer(m, 0x7A000002u, 0xFFD0F0, 0xFFD0F4);
    if (!(m->ram[0xC17B] & 0x01)) {               /* $87A4 */
        stage_anim_streamer(m, 0x58000002u, 0xFFD170, 0xFFD174);
        stage_anim_streamer(m, 0x5C000002u, 0xFFD1F0, 0xFFD1F4);
    } else {
        stage_anim_streamer(m, 0x60000002u, 0xFFD270, 0xFFD274);
        stage_anim_streamer(m, 0x64000002u, 0xFFD2F0, 0xFFD2F4);
    }
}

/* ------------------------------------------------------------------ */
/* HUD ($1ECE/$1DFE/$20C2/$2260) — text, bars, and credits on plane A */
/* ------------------------------------------------------------------ */

/* $2E12: writes the d7 command and the byte stream in `pos` (table in ROM):
 * $FE advances a line (+$800000), $FF ends; any other byte becomes the
 * word `base + byte` on the data port. */
static void hud_emit_stream(GaMachine *m, u32 d7, u32 pos, u16 base)
{
    ga_vdp_ctrl(m, (u16)(d7 >> 16));
    ga_vdp_ctrl(m, (u16)d7);
    for (;;) {
        u8 b = m->rom[pos++];
        if (b == 0xFF)
            return;
        if (b == 0xFE) {
            d7 += 0x800000u;
            ga_vdp_ctrl(m, (u16)(d7 >> 16));
            ga_vdp_ctrl(m, (u16)d7);
            continue;
        }
        ga_vdp_data(m, (u16)(base + b));
    }
}

/* $1F88: writes a string of HUD words: $FFFF ends, $FFFE goes down a
 * line, $FFFD goes down two, $FFFC clears 3 lines of (word+1) zeros and ends. */
static void hud_text_run(GaMachine *m, u32 d7, u32 p)
{
    ga_vdp_ctrl(m, (u16)(d7 >> 16));
    ga_vdp_ctrl(m, (u16)d7);
    for (;;) {
        u16 v = ga_read16(m, p);
        p += 2;
        if (v == 0xFFFF)
            return;
        if (v == 0xFFFE) {
            d7 += 0x800000u;
            ga_vdp_ctrl(m, (u16)(d7 >> 16));
            ga_vdp_ctrl(m, (u16)d7);
            continue;
        }
        if (v == 0xFFFD) {                   /* cai no caso do $FFFE: 2 linhas */
            d7 += 0x800000u;
            d7 += 0x800000u;
            ga_vdp_ctrl(m, (u16)(d7 >> 16));
            ga_vdp_ctrl(m, (u16)d7);
            continue;
        }
        if (v == 0xFFFC) {
            u16 cnt = ga_read16(m, p);
            int k3;
            for (k3 = 0; k3 < 3; k3++) {
                int k;
                for (k = 0; k <= (int)cnt; k++)
                    ga_vdp_data(m, 0);
                d7 += 0x800000u;
                ga_vdp_ctrl(m, (u16)(d7 >> 16));
                ga_vdp_ctrl(m, (u16)d7);
            }
            return;
        }
        ga_vdp_data(m, v);
    }
}

/* $1F62: magic bar — table $1FE4 by index +7 (character) and entry
 * +4 (level); if level != 0, draw entry 1 (the base of the bar) first. */
static void hud_magic_bar(GaMachine *m, u32 d7, u32 a0)
{
    u32 a1 = ga_read32(m, 0x1FE4u + (u32)m->ram[(a0 + 7) & 0xFFFF] * 4u);
    u16 d0 = (u16)((u16)m->ram[(a0 + 4) & 0xFFFF] << 2);
    if (d0 != 0)
        hud_text_run(m, d7, ga_read32(m, a1 + 4));
    hud_text_run(m, d7, ga_read32(m, a1 + d0));
}

/* $2BE6 with the font in ROM: d6+1 words per line, d5+1 lines. */
static void hud_rom_rows(GaMachine *m, u32 d7, u32 src, int d6, int d5)
{
    int r, c;
    for (r = 0; r <= d5; r++) {
        ga_vdp_ctrl(m, (u16)(d7 >> 16));
        ga_vdp_ctrl(m, (u16)d7);
        for (c = 0; c <= d6; c++) {
            ga_vdp_data(m, ga_read16(m, src));
            src += 2;
        }
        d7 += 0x800000u;
    }
}

/* $1FF0: 2x2 block of the $1740E table (index +7) — the character icon. */
static void hud_blocks_1ff0(GaMachine *m, u32 d7, u32 a0)
{
    u32 a6 = 0x1740Eu + (u32)m->ram[(a0 + 7) & 0xFFFF] * 8u;
    hud_rom_rows(m, d7, a6, 1, 1);
}

/* $1F48: 1x2 block of table $173FE (index +0) — icon border. */
static void hud_blocks_1f48(GaMachine *m, u32 d7, u32 a0)
{
    u32 a6 = 0x173FEu + (u32)m->ram[a0 & 0xFFFF] * 4u;
    hud_rom_rows(m, d7, a6, 0, 1);
}

/* $2096: d6+1 cells of 3 words from table $20B6 (bytes in a6). */
static void hud_bar_cells(GaMachine *m, u32 d7, u32 a6, int d6)
{
    int i;
    ga_vdp_ctrl(m, (u16)(d7 >> 16));
    ga_vdp_ctrl(m, (u16)d7);
    for (i = 0; i <= d6; i++) {
        u32 a5 = 0x20B6u + m->rom[a6++];
        ga_vdp_data(m, ga_read16(m, a5));
        ga_vdp_data(m, ga_read16(m, a5 + 2));
        ga_vdp_data(m, ga_read16(m, a5 + 4));
    }
}

/* $2068: d0 = high nibble of +2 (+1 when the low nibble is not 0). */
static u16 hud_life_index(GaMachine *m, u32 a0)
{
    u16 d0 = m->ram[(a0 + 2) & 0xFFFF];
    u16 d1 = (u16)(d0 & 0x0F);
    d0 = (u16)(d0 >> 4);
    if (d1 != 0)
        d0++;
    return d0;
}

/* $200A: barra de vida do P1 em $CC82 (tabela $173DA). */
static void hud_life_p1(GaMachine *m, u32 a0)
{
    u32 a6 = 0x173DAu + hud_life_index(m, a0);
    hud_bar_cells(m, 0x4C820003u, a6, 4);
}

/* $2022: P2 life bar at $CCB0 (table $173E9, subtract index). */
static void hud_life_p2(GaMachine *m, u32 a0)
{
    u32 a6 = 0x173E9u - hud_life_index(m, a0);
    hud_bar_cells(m, 0x4CB00003u, a6, 4);
}

/* $20C2: "MAGIC" + phase number ($C110 + $FE2C + 2, with priority). */
static void hud_top(GaMachine *m)
{
    u16 d6 = (u16)(ga_read16(m, 0xFFC110) | 0x8000);
    hud_emit_stream(m, 0x41820003u, 0x17164u, d6);
    ga_vdp_data(m, (u16)(ga_read16(m, 0xFFC110) +
                         ga_read16(m, 0xFFFE2C) + 2 + 0x8000));
}

/* $2324: limpa 13 words no comando d7. */
static void hud_clear13(GaMachine *m, u32 d7)
{
    int i;
    ga_vdp_ctrl(m, (u16)(d7 >> 16));
    ga_vdp_ctrl(m, (u16)d7);
    for (i = 0; i < 13; i++)
        ga_vdp_data(m, 0);
}

/* $2388: credits (streams $1713F/$17146) — only with $C105 bit5 or bit2. */
static void hud_credits(GaMachine *m)
{
    u8 d0;
    u16 d6;
    if (!(m->ram[0xC105] & 0x24))
        return;
    d0 = m->ram[0xFE34];
    if (d0 == 0)
        return;
    d6 = (u16)(ga_read16(m, 0xFFC110) | 0x8000);
    ga_vdp_ctrl(m, 0x4C1E);
    ga_vdp_ctrl(m, 0x0003);
    ga_vdp_data(m, (u16)(d6 + (d0 & 0x0F) + 1));      /* $23CE: digit */
    hud_emit_stream(m, 0x4C220003u, (d0 <= 1) ? 0x1713Fu : 0x17146u, d6);
}

/* $22BA: "CONTINUE?" (stream $17128) + count digit. */
static void hud_continue_count(GaMachine *m, u32 d7, u8 d0)
{
    u16 d6 = (u16)(ga_read16(m, 0xFFC110) | 0x8000);
    if (!(m->ram[0xC17B] & 0x20)) {
        hud_clear13(m, d7);
        return;
    }
    hud_emit_stream(m, d7, 0x17128u, d6);
    if (d0 >= 10)
        d0 = 9;
    ga_vdp_data(m, (u16)(ga_read16(m, 0xFFC110) + d0 + 1));
}

/* $22F2/$22F8: texto "PLAYER" piscando (stream $17133). */
static void hud_player_blink(GaMachine *m, u32 a0, u32 d7)
{
    if (m->ram[a0 & 0xFFFF] == 0)
        return;
    if (m->ram[0xC17B] & 0x07)
        return;
    m->ram[a0 & 0xFFFF]--;
    if (m->ram[a0 & 0xFFFF] & 0x01)
        hud_emit_stream(m, d7, 0x17133u,
                        (u16)(ga_read16(m, 0xFFC110) | 0x8000));
    else
        hud_clear13(m, d7);
}

/* $233A/$234A: "PRESS BUTTON" (streams $1714E/$17159) — left/right
 * invert the line; byte zero clears the area. */
static void hud_press_button(GaMachine *m, u32 a0, u32 d7, u8 d0)
{
    u32 a6;
    if (m->ram[a0 & 0xFFFF] == 0) {
        hud_clear13(m, d7);
        return;
    }
    if (d0 & 0x0C)
        m->ram[(a0 + 1) & 0xFFFF] ^= 0xFF;
    a6 = (m->ram[(a0 + 1) & 0xFFFF] != 0) ? 0x17159u : 0x1714Eu;
    hud_emit_stream(m, d7, a6, (u16)(ga_read16(m, 0xFFC110) | 0x8000));
}

/* $2260: credits + player continue/"GAME OVER" count. */
void ga_hud_2260(GaMachine *m)
{
    hud_credits(m);
    if (m->ram[0xC105] & 0x08) {                 /* $22F2: P1 morto */
        hud_player_blink(m, 0xFFC108, 0x4C840003u);
        return;
    }
    if (m->ram[0xC105] & 0x04) {                 /* $22A2: P1 na contagem */
        hud_continue_count(m, 0x4C840003u, m->ram[0xC106]);
        hud_press_button(m, 0xFFC106, 0x4D080003u, m->ram[0xC177]);
        return;
    }
    if (!(m->ram[0xC105] & 0x01))                /* $2282 */
        return;
    if (m->ram[0xC105] & 0x40) {                 /* $22F8: P2 morto */
        hud_player_blink(m, 0xFFC10C, 0x4CB20003u);
        return;
    }
    if (m->ram[0xC105] & 0x20) {                 /* $22AE: P2 na contagem */
        hud_continue_count(m, 0x4CB20003u, m->ram[0xC10A]);
        hud_press_button(m, 0xFFC10A, 0x4D340003u, m->ram[0xC179]);
    }
}

/* $1ECE: montagem inicial do HUD (chamado no fim do init do modo 3). */
void ga_hud_setup(GaMachine *m)
{
    ga_write16(m, 0xFFC110, 0x0580);
    hud_top(m);                                  /* $20C2 */
    if (!(m->ram[0xC105] & 0x08)) {
        u32 a0 = 0xFFFE7Cu;
        hud_magic_bar(m, 0x40940003u, a0);       /* $1F62 */
        hud_blocks_1ff0(m, 0x4CA20003u, a0);     /* $1FF0 */
        hud_life_p1(m, a0);                      /* $200A */
        hud_blocks_1f48(m, 0x4CA00003u, a0);     /* $1F48 */
    }
    if ((m->ram[0xC105] & 0x01) && !(m->ram[0xC105] & 0x40)) {
        u32 a0 = 0xFFFE8Cu;
        hud_magic_bar(m, 0x40AA0003u, a0);
        hud_blocks_1ff0(m, 0x4CAA0003u, a0);
        hud_life_p2(m, a0);
        hud_blocks_1f48(m, 0x4CAE0003u, a0);
    }
    ga_hud_2260(m);
}

/* $1DFE: VBlank update — only redraw what changed. */
void ga_hud_vblank(GaMachine *m)
{
    m->hud_updates++;
    if (m->ram[0xC105] & 0x80)                   /* $1DFE: game over */
        return;
    if (m->ram[0xC104] & 0x08)                   /* demo */
        return;
    if (!(m->ram[0xC105] & 0x08)) {
        u32 a0 = 0xFFFE7Cu;
        u8 d0 = m->ram[(a0 + 4) & 0xFFFF];       /* magia */
        if (d0 != m->ram[(a0 + 5) & 0xFFFF]) {
            m->ram[(a0 + 5) & 0xFFFF] = d0;
            hud_magic_bar(m, 0x40940003u, a0);
        }
        d0 = m->ram[(a0 + 2) & 0xFFFF];          /* vida */
        if (d0 != m->ram[(a0 + 3) & 0xFFFF]) {
            m->ram[(a0 + 3) & 0xFFFF] = d0;
            hud_life_p1(m, a0);
        }
        d0 = m->ram[a0 & 0xFFFF];                /* icon */
        if (d0 != m->ram[(a0 + 1) & 0xFFFF]) {
            m->ram[(a0 + 1) & 0xFFFF] = d0;
            hud_blocks_1f48(m, 0x4CA00003u, a0);
        }
    }
    if ((m->ram[0xC105] & 0x01) && !(m->ram[0xC105] & 0x40)) {
        u32 a0 = 0xFFFE8Cu;
        u8 d0 = m->ram[(a0 + 4) & 0xFFFF];
        if (d0 != m->ram[(a0 + 5) & 0xFFFF]) {
            m->ram[(a0 + 5) & 0xFFFF] = d0;
            hud_magic_bar(m, 0x40AA0003u, a0);
        }
        d0 = m->ram[(a0 + 2) & 0xFFFF];
        if (d0 != m->ram[(a0 + 3) & 0xFFFF]) {
            m->ram[(a0 + 3) & 0xFFFF] = d0;
            hud_life_p2(m, a0);
        }
        d0 = m->ram[a0 & 0xFFFF];
        if (d0 != m->ram[(a0 + 1) & 0xFFFF]) {
            m->ram[(a0 + 1) & 0xFFFF] = d0;
            hud_blocks_1f48(m, 0x4CAE0003u, a0);
        }
    }
    ga_hud_2260(m);
}

/* ------------------------------------------------------------------ */
/* Jogador (tipo 8, $6BB6) — estados $68 (chegada) e $00 (input)       */
/* ------------------------------------------------------------------ */

/* $8628: a1 = ($E(a0), d0.w), with offset +$7C when $44 bit0. */
static u32 stage_anim_entry(GaMachine *m, u32 a0, u16 d0) {
    u32 a1 = ga_read32(m, a0 + 0x0E);
    if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)
        d0 = (u16)(d0 + ga_read16(m, a0 + 0x7C));
    return ga_read32(m, a1 + d0);
}

/* $85C4: advances the animation frame (a1 = input) and returns d2 = $FF
 * when the frame index restarted. */
static int stage_anim_tick(GaMachine *m, u32 a0, u32 a1) {
    int d2 = 0;

    m->ram[(a0 + 0x16) & 0xFFFF]--;
    if (m->ram[(a0 + 0x16) & 0xFFFF] == 0) {          /* $85C6 */
        m->ram[(a0 + 0x16) & 0xFFFF] = ga_read8(m, a1 + 3);
        m->ram[(a0 + 0x14) & 0xFFFF]++;
    }
    {
        u16 d0 = m->ram[(a0 + 0x14) & 0xFFFF];
        if (d0 >= ga_read8(m, a1 + 2)) {              /* $85DC */
            m->ram[(a0 + 0x14) & 0xFFFF] = 0;
            d2 = 0xFF;
        }
    }
    {
        u16 d0 = m->ram[(a0 + 0x14) & 0xFFFF];
        a1 = ga_read32(m, a1 + 4 + (u32)d0 * 4u);     /* $85EE */
    }
    a1++;
    m->ram[(a0 + 0x71) & 0xFFFF] = ga_read8(m, a1);   /* $85F4 */
    a1++;
    ga_write32(m, a0 + 0x0A, a1);                     /* $85F8 */
    return d2;
}

/* $85BE: advances the animation frame d0 and updates +$71/+$A. */
static void stage_anim_advance(GaMachine *m, u32 a0, u16 d0) {
    u32 a1 = stage_anim_entry(m, a0, d0);
    (void)stage_anim_tick(m, a0, a1);
}

/* $8608: like $85BE, but returns d2 != 0 when the cycle ended
 * (index restarted) and sets bit 1 of $2 on the last frame. */
static int stage_anim_step(GaMachine *m, u32 a0, u16 d0) {
    u32 a1 = stage_anim_entry(m, a0, d0);
    u8 f;

    m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;           /* $860A */
    f = m->ram[(a0 + 0x14) & 0xFFFF];
    if (f == ga_read8(m, a1 + 1))                     /* $8614 */
        m->ram[(a0 + 2) & 0xFFFF] |= 0x02;
    if (f != ga_read8(m, a1 + 0))                     /* $8620 */
        return stage_anim_tick(m, a0, a1);
    return 0xFF;                                      /* $8624 */
}

/* $863E: restarts the animation at index d0. */
static void stage_anim_reset(GaMachine *m, u32 a0, u16 d0) {
    u32 a1;
    m->ram[(a0 + 0x14) & 0xFFFF] = 0;
    ga_write16(m, a0 + 0x72, 0xFFFF);
    a1 = stage_anim_entry(m, a0, d0);
    m->ram[(a0 + 0x15) & 0xFFFF] = ga_read8(m, a1 + 3);
    m->ram[(a0 + 0x16) & 0xFFFF] = m->ram[(a0 + 0x15) & 0xFFFF];
    a1 = ga_read32(m, a1 + 4);
    m->ram[(a0 + 0x05) & 0xFFFF] = ga_read8(m, a1);
    a1++;
    m->ram[(a0 + 0x71) & 0xFFFF] = ga_read8(m, a1);
    a1++;
    ga_write32(m, a0 + 0x0A, a1);
}

/* $863E public: the $2950 of mode $1C restarts the player animation. */
void ga_object_anim_reset(GaMachine *m, u32 a0, u16 d0) {
    stage_anim_reset(m, a0, d0);
}

/* $8642: positions the animation on the current frame ($14) and updates +$5/+$71/+$A. */
static void stage_anim_set_frame(GaMachine *m, u32 a0, u16 d0) {
    u32 a1;

    ga_write16(m, a0 + 0x72, 0xFFFF);
    a1 = stage_anim_entry(m, a0, d0);
    {
        u16 f = m->ram[(a0 + 0x14) & 0xFFFF];
        m->ram[(a0 + 0x15) & 0xFFFF] = ga_read8(m, a1 + 3);
        m->ram[(a0 + 0x16) & 0xFFFF] = m->ram[(a0 + 0x15) & 0xFFFF];
        a1 = ga_read32(m, a1 + 4 + (u32)f * 4u);
    }
    m->ram[(a0 + 5) & 0xFFFF] = ga_read8(m, a1);
    a1++;
    m->ram[(a0 + 0x71) & 0xFFFF] = ga_read8(m, a1);
    a1++;
    ga_write32(m, a0 + 0x0A, a1);
}

/* $8846: d0 = byte de ($60(a0) + d0). */
static u8 stage_anim_index(GaMachine *m, u32 a0, u16 d0) {
    u32 a5 = ga_read32(m, a0 + 0x60);
    return ga_read8(m, a5 + d0);
}

/* $8834: zera as velocidades e os deslocamentos. */
static void stage_obj_zero_vel(GaMachine *m, u32 a0) {
    ga_write32(m, a0 + 0x34, 0);
    ga_write32(m, a0 + 0x28, 0);
    ga_write32(m, a0 + 0x30, 0);
    ga_write32(m, a0 + 0x2C, 0);
}

/* $8348: step adjustment — with the object stopped on the same floor (+$52), without
 * depth/vertical speed and the floor above the limit, try to "drop" the
 * object d1 pixels and check the floor again; then $83B8 corrects +$5A.
 * If calling $BFD6, returns in *pd4 the new d4 (ROM does not preserve it). */
static void stage_obj_8348(GaMachine *m, u32 a0, u16 d7, u16 *pd4) {
    u16 d1;
    if (d7 != ga_read16(m, a0 + 0x52)) goto l_83b8;          /* $8348 cmp.w / bne */
    if (ga_read32(m, a0 + 0x30) != 0) goto l_83b8;           /* $8350 */
    if (ga_read32(m, a0 + 0x34) != 0) goto l_83b8;           /* $8358 */
    d1 = d7;                                                 /* $8360 */
    if (d1 >= 0x8200) goto l_83b8;                           /* $8362 bcc */
    if (d1 >= 0x7E00) goto l_83b8;                           /* $8368 bcc */
    if (d1 < ga_read16(m, a0 + 0x24)) goto l_83b8;           /* $836E sub.w / bcs */
    d1 = (u16)(d1 - ga_read16(m, a0 + 0x24));
    d1 = (u16)(d1 + ga_read16(m, a0 + 0x18));                /* $8374 add.w */
    if (d1 < 0x015C) goto l_83b8;                            /* $8378 subi.w / bcs */
    d1 = (u16)(d1 - 0x015C);
    ga_write16(m, a0 + 0x5A, (u16)((ga_read16(m, a0 + 0x5A) - d1) & 0x3FF));  /* $837E/$8382 */
    ga_write16(m, a0 + 0x18, (u16)(ga_read16(m, a0 + 0x18) - d1));   /* $8388 */
    ga_write16(m, a0 + 0x20, (u16)(ga_read16(m, a0 + 0x20) - d1));   /* $838C */
    {
        u16 nd7 = ga_stage_bfd6(m, a0, 0, -8, pd4, NULL, NULL);   /* $8390..$8398 */
        if (nd7 != ga_read16(m, a0 + 0x54))                  /* $839C cmp.w $54 / bne */
            goto l_83b8;
    }
    ga_write16(m, a0 + 0x5A, (u16)((ga_read16(m, a0 + 0x5A) + d1) & 0x3FF));  /* $83A6/$83AA */
    ga_write16(m, a0 + 0x18, (u16)(ga_read16(m, a0 + 0x18) + d1));   /* $83B0 */
    ga_write16(m, a0 + 0x20, (u16)(ga_read16(m, a0 + 0x20) + d1));   /* $83B4 */
l_83b8:
    if (d7 == 0x8200) return;                                /* $83BA */
    d1 = (u16)(d7 - ga_read16(m, a0 + 0x52));                /* $83C2 */
    if (d1 == 0) return;                                     /* $83C6 */
    ga_write16(m, a0 + 0x5A, (u16)((ga_read16(m, a0 + 0x5A) + d1) & 0x3FF));  /* $83CA/$83CE */
}

/* $83D6: saves the new floor (+$54/+$52/+$50) when not "no floor". */
static void stage_obj_83d6(GaMachine *m, u32 a0, u16 d7) {
    if (d7 == 0x8200 || d7 == 0x7E00) return;
    ga_write16(m, a0 + 0x54, d7);
    ga_write16(m, a0 + 0x52, ga_read16(m, a0 + 0x50));
    ga_write16(m, a0 + 0x50, d7);
}

/* $7BD8: knockout (fell in the hole, +$24 >= $8100) — invulnerable and "injured",
 * ZERO energy ($7BE4 clr.b $2(a2); the trainer jumped this line) and enter
 * state $40 (death) with animation $1B. a2 = $FE7C (P1) / $FE8C (P2). */
static void stage_player_knockout(GaMachine *m, u32 a0) {
    u32 a2 = (a0 == 0xFFD080u) ? 0xFFFE8Cu : 0xFFFE7Cu;
    m->ram[(a0 + 2) & 0xFFFF] |= 0x08;                 /* $7BD8 bset #3,$2 */
    m->ram[(a0 + 3) & 0xFFFF] |= 0x01;                 /* $7BDE bset #0,$3 */
    m->ram[(a2 + 2) & 0xFFFF] = 0;                     /* $7BE4 clr.b $2(a2) */
    ga_write16(m, a0 + 0x42, 0x401B);                  /* $7BE8 */
}

/* $72C4: if on the floor, zero speeds and update +$50/$52/$54.
 * The original zeros +$30/+$28 (depth) when there is NO penetration
 * (`bcs` jumps) AND the sampled block is not below +$24 (`bmi` jumps):
 * i.e., !carry && d7 >= +$24. On flat floor d7 == +$24 == $8000 falls
 * in the penetration window (carry=1) and depth speed
 * survives — that's what allows moving up/down.
 * WARNING: the original `moveq #$f8,d3` is SIGN EXTENDED (d3 = -8); passing
 * 0x00F8 added +248 and sampled the map 16 blocks below (the "fly"). */
static void stage_player_ground(GaMachine *m, u32 a0) {
    int carry = 0;
    u16 d7 = ga_stage_bfd6(m, a0, 0, -8, NULL, NULL, &carry);
    if (!carry && (s16)(d7 - ga_read16(m, a0 + 0x24)) >= 0) {
        m->ram[(a0 + 0x03) & 0xFFFF] |= 0x20;         /* $72D6 */
        ga_write32(m, a0 + 0x30, 0);
        ga_write32(m, a0 + 0x28, 0);
    }
    /* $83D6 */
    if (d7 != 0x8200 && d7 != 0x7E00) {
        ga_write16(m, a0 + 0x54, d7);
        ga_write16(m, a0 + 0x52, ga_read16(m, a0 + 0x50));
        ga_write16(m, a0 + 0x50, d7);
    }
    /* $83B8 */
    if (d7 != 0x8200) {
        u16 d1 = (u16)(d7 - ga_read16(m, a0 + 0x52));
        if (d1 != 0) {
            ga_write16(m, a0 + 0x5A,
                       (u16)(ga_read16(m, a0 + 0x5A) + d1) & 0x3FF);
        }
    }
}

/* $72EE: gravity/fall (when $3 bit5 = "in air") and landing.
 *
 * Landing is the `bcs $7338` of $72EE, i.e., the CARRY of $BFD6 (d7 inside the
 * penetration window [h, h+4)), NOT the value $8200. The port used
 * `d7 != $8200` and the object never landed on flat floor (d7 = $8000):
 * it fell forever — that was the "fly out" when hit in air. The $7338
 * uses the d4 that $BFD6 (or $8348) left and the `add.w d4,$18` of the original.
 * Both paths call $83D6 (floor history) and $8348 — besides
 * $stage_player_ground. The `$7BD8` (knockout when +$24 >= $8100) also enters. */
static void stage_player_fall(GaMachine *m, u32 a0) {
    int carry = 0;
    u16 d7, d4 = 0;

    if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x20))      /* $72EE btst #5 / beq */
        return;
    d7 = ga_stage_bfd6(m, a0, 0, -8, &d4, NULL, &carry);   /* $72F6..$72FA */
    stage_obj_83d6(m, a0, d7);                    /* $7300 / $7338 bsr $83D6 */
    stage_obj_8348(m, a0, d7, &d4);               /* $7304 / $733C bsr $8348 (pode trocar d4) */
    if (!carry) {                                 /* $72FE bcs $7338 */
        u32 d2 = ga_read32(m, a0 + 0x34);
        if (d2 < 0x00080000u)                     /* $7308: cmpi.l #$80000 */
            ga_write32(m, a0 + 0x34, d2 + 0x4000);
        else
            ga_write32(m, a0 + 0x34, 0x00080000u);
        if (ga_read16(m, a0 + 0x24) >= 0x8100) {  /* $732C -> $7BD8 */
            stage_player_knockout(m, a0);         /* $7BD8 */
        }
    } else {
        ga_write16(m, a0 + 0x18,
                   (u16)(ga_read16(m, a0 + 0x18) + d4));   /* $7340 add.w d4,$18 */
        ga_write16(m, a0 + 0x24, d7);             /* $7344 */
        ga_write32(m, a0 + 0x34, 0);              /* $7348 */
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x20;   /* $734C */
    }
}

/* $6F08: double touch detection in direction (left/right) -> state $08. */
/* d0 returns MODIFIED as in original: the caller tests C/B ($6E18/$6E20)
 * with the d0 remaining here — in $6F32 it becomes (d0 & $C) ^ d2. */
static int stage_player_double_tap(GaMachine *m, u32 a0, u8 *pd0) {
    u8 d0 = *pd0;
    if (!(d0 & 0x0C)) {                          /* $6F08..$6F12 */
        u8 v = m->ram[(a0 + 0x4C) & 0xFFFF];
        m->ram[(a0 + 0x4C) & 0xFFFF] = (u8)(v - 1);   /* $6F14 subq.b */
        if (v == 0)                              /* $6F18 bcc: borrow */
            ga_write16(m, a0 + 0x4C, 0);         /* $6F1A clr.w */
        return 0;
    }
    {
        u8 d2 = m->ram[(a0 + 0x4D) & 0xFFFF];
        if (d2 == 0) {                           /* $6F24 */
            m->ram[(a0 + 0x4D) & 0xFFFF] = d0;   /* $6F26 */
            m->ram[(a0 + 0x4C) & 0xFFFF] = 0x10;
            return 0;
        }
        d0 = (u8)((d0 & 0x0C) ^ d2);             /* $6F32/$6F36 */
        *pd0 = d0;
        if (d0 != 0) {                           /* $6F38 beq */
            ga_write16(m, a0 + 0x4C, 0);         /* $6F3A */
            return 0;
        }
        ga_write16(m, a0 + 0x42, 0x0801);        /* $6F40: estado $08 */
        ga_write16(m, a0 + 0x4C, 0);
        return 1;                                /* $6F4A ori #1,ccr */
    }
}

/* $6D52: timer for the flag $3 bit0 (used when exiting a state). */
static void stage_player_timer(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x01))
        return;
    m->ram[(a0 + 0x46) & 0xFFFF]--;
    if (m->ram[(a0 + 0x46) & 0xFFFF] == 0)
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x01;
}

/* $71E8/$726C: the wall probe adds velocity to position — `swap d3 /
 * move.w $1E(a0),d3 / add.l $2C(a0),d3 / swap d3`: d3 = d3 + integer part
 * of (fraction of X + vx). The old port used only the fixed offset. */
static s16 stage_probe_d3(GaMachine *m, u32 a0, s16 d3) {
    u32 t = ((u32)(u16)d3 << 16) | ga_read16(m, a0 + 0x1E);
    t += ga_read32(m, a0 + 0x2C);
    return (s16)(t >> 16);
}

/* $71C4: body of leftward movement (d1 = target velocity, d2/d3 =
 * wall probe data provided by the caller; the $71B4 uses d2 = 0, d3 = -12 and
 * the damage recoil $7D14 enters here with d3 = -$10). */
static void stage_player_hbody_left(GaMachine *m, u32 a0, u32 d1, s16 d2,
                                    s16 d3) {
    {
        u32 vx = ga_read32(m, a0 + 0x2C);
        int sub = 1;
        if (vx & 0x80000000u) {                   /* $71C4 btst #7 / beq $71DA */
            if (vx == d1)                         /* $71CC cmp.l / beq $71E8 */
                sub = 0;
            else if (!(d1 < vx)) {                /* $71D2 bcs $71DA */
                ga_write32(m, a0 + 0x2C, d1);     /* $71D4: passou do limite */
                sub = 0;
            }
        }
        if (sub && ga_read32(m, a0 + 0x2C) != d1) /* $71DA cmp.l / beq */
            ga_write32(m, a0 + 0x2C,
                       ga_read32(m, a0 + 0x2C) - 0x8000);   /* $71E0 subi.l */
    }
    if (ga_stage_bfbc(m, a0, d2, stage_probe_d3(m, a0, d3))) {   /* $71E8..$71F8 */
        m->ram[(a0 + 0x44) & 0xFFFF] |= 0x20;     /* $722A bset #5,$44 */
        ga_write32(m, a0 + 0x2C, 0);              /* $7230 */
    } else {
        /* Widescreen: the original screen "wall" ($B0 = 48 px from the edge)
         * recoils with the xoff; with 0 it is the console value. */
        u16 lo = (u16)(0x00B0 - (u16)ga_wide_xoff(m));
        m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x10;        /* $71FC bclr #4 */
        if ((s16)ga_read16(m, a0 + 0x1C) > (s16)lo) {     /* $7202 cmpi / ble */
            m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x20;    /* $720A bclr #5 */
        } else {
            ga_write32(m, a0 + 0x1C, (u32)lo << 16);       /* $7214 */
            m->ram[(a0 + 0x44) & 0xFFFF] |= 0x20;         /* $721C bset #5 */
            ga_write32(m, a0 + 0x2C, 0);                   /* $7222 */
        }
    }
    stage_player_ground(m, a0);                   /* bra $72C4 */
}

/* $7248: body of rightward movement (the $7238 uses d2 = 0, d3 = 12; the
 * damage recoil $7D0A enters with d3 = $10). */
static void stage_player_hbody_right(GaMachine *m, u32 a0, u32 d1, s16 d2,
                                     s16 d3) {
    {
        u32 vx = ga_read32(m, a0 + 0x2C);
        int add = 1;
        if (!(vx & 0x80000000u)) {                /* $7248 btst #7 / bne $725E */
            if (vx == d1)                         /* $7250 cmp.l / beq $726C */
                add = 0;
            else if (!(d1 >= vx)) {               /* $7256 bcc $725E */
                ga_write32(m, a0 + 0x2C, d1);     /* $7258: passou do limite */
                add = 0;
            }
        }
        if (add && ga_read32(m, a0 + 0x2C) != d1) /* $725E cmp.l / beq */
            ga_write32(m, a0 + 0x2C,
                       ga_read32(m, a0 + 0x2C) + 0x8000);   /* $7264 addi.l */
    }
    if (ga_stage_bfbc(m, a0, d2, stage_probe_d3(m, a0, d3))) {   /* $726C..$7280 */
        m->ram[(a0 + 0x44) & 0xFFFF] |= 0x10;     /* $72BA bset #4,$44 (o port usava o bit 5) */
        ga_write32(m, a0 + 0x2C, 0);              /* $72C0 */
    } else {
        /* Widescreen: the original right "wall" ($190 = 48 px from the edge)
         * advances with the xoff; with 0 it is the console value. */
        u16 hi = (u16)(0x0190 + (u16)ga_wide_xoff(m));
        m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x20;        /* $7284 bclr #5 */
        if ((s16)ga_read16(m, a0 + 0x1C) < (s16)hi) {     /* $728A cmpi / bge */
            m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x10;    /* $7292 bclr #4 */
        } else {
            ga_write32(m, a0 + 0x1C, (u32)hi << 16);       /* $729C */
            m->ram[(a0 + 0x44) & 0xFFFF] |= 0x10;         /* $72A4 bset #4 */
            /* $72AA: only STOP (zero vx) with the camera locked ($C201 bit0); with
             * the camera free the velocity continues and the screen scrolls. (The
             * old port always zeroed vx and also zeroed the $C204.) */
            if (m->ram[0xC201] & 0x01)
                ga_write32(m, a0 + 0x2C, 0);               /* $72B2 */
        }
    }
    stage_player_ground(m, a0);                   /* bra $72C4 */
}

/* $71B4: accelerates leftward (d1 = -$18000). The $71BA (turn left)
 * receives d1: the dash (state $08) enters with -$40000. */
static void stage_player_left_d1(GaMachine *m, u32 a0, u32 d1) {
    m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;        /* $71BA bset #0,$44 */
    stage_player_hbody_left(m, a0, d1, 0, -12);  /* $71C0 moveq #$F4,d3 / $71C2 moveq #0,d2 */
}

static void stage_player_left(GaMachine *m, u32 a0) {
    stage_player_left_d1(m, a0, 0xFFFE8000u);
}

/* $7238: accelerates rightward (d1 = $18000); the $723E (turn right)
 * receives d1: the dash (state $08) enters with $40000. */
static void stage_player_right_d1(GaMachine *m, u32 a0, u32 d1) {
    m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;   /* $723E bclr #0,$44 */
    stage_player_hbody_right(m, a0, d1, 0, 12);  /* $7244 moveq #$C,d3 / $7246 moveq #0,d2 */
}

static void stage_player_right(GaMachine *m, u32 a0) {
    stage_player_right_d1(m, a0, 0x00018000u);
}

/* $7354: floor loop — walk/stop animation and the $48 timer. */
static void stage_player_walk_anim(GaMachine *m, u32 a0, u32 a6) {
    u16 d0 = 0;
    stage_player_fall(m, a0);
    /* $7356/$7358: reads the animation table at +$60; only valid when assembled. */
    d0 = stage_anim_index(m, a0, 0);             /* $8846 */
    if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x04)) {
        d0 = 0;                                  /* $7364: not assembled */
        if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x02)
            d0 = 4;
    }
    {
        u8 d1 = (u8)(m->ram[a6 & 0xFFFF] & 0x0F);
        if (d1 != 0) {                           /* $737A: andando */
            m->ram[(a0 + 0x48) & 0xFFFF] = 0x28;
            stage_anim_advance(m, a0, d0);       /* $7380 bra $85BE -> rts */
            /* The `+$16 = 1` ($73C4) does NOT belong to this path: in the original the
             * `bra.w $85BE` returns via the rts of $85BE and the tick counter
             * ($16) follows the animation frame delay (entry[3]). Forcing it
             * here would make the walk animation advance 1 frame PER FRAME. */
            return;
        }
    }
    if (m->ram[(a0 + 0x48) & 0xFFFF] == 0xFF) {  /* $7384 */
        m->ram[(a0 + 0x16) & 0xFFFF] = 1;
        return;
    }
    m->ram[(a0 + 0x48) & 0xFFFF]--;
    if (!(m->ram[(a0 + 0x48) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x16) & 0xFFFF] = 1;
        return;
    }
    m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;      /* $7392 */
    m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x40;
    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x80;
    m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x02;
    m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x08;
    {
        u16 dd = 0x54;
        if (m->ram[(a0 + 3) & 0xFFFF] & 0x04) {
            dd = 0;
            dd = stage_anim_index(m, a0, 0);
        }
        stage_anim_reset(m, a0, dd);             /* $863E */
    }
    m->ram[(a0 + 0x16) & 0xFFFF] = 1;
}

/* $6E92: gravity on the floor (applies $34 to +$18/+$24 and stops at the block). */
static void stage_player_gravity(GaMachine *m, u32 a0) {
    u32 d0 = ga_read32(m, a0 + 0x2C);
    if (d0 == 0)
        return;
    {
        /* $6E9C: d3 = -12 ($F4) if vx < 0, otherwise +12; the bit of $44 is 5
         * (left) or 4 (right) — both were swapped. */
        s16 b = (s16)((d0 & 0x80000000u) ? -12 : 12);
        u16 d1 = (u16)((d0 & 0x80000000u) ? 0x0005 : 0x0004);
        /* $6EAC..$6EB6: swap d3 / move.w $1E,d3 / add.l $2C,d3 / swap d3 — the
         * X probed is the integer part of (±12: fraction of X) + vx, that is, where
         * the player will be in the next frame (not just ±12). */
        u32 t = (((u32)(u16)b) << 16) | ga_read16(m, a0 + 0x1E);
        s16 d3 = (s16)((t + d0) >> 16);
        if (ga_stage_bfbc(m, a0, 0, d3)) {         /* $6EB8 bsr $BFBC / bcc */
            m->ram[(a0 + 0x44) & 0xFFFF] |= (u8)(1u << d1);
            ga_write32(m, a0 + 0x2C, 0);
            return;
        }
    }
    {
        /* $6ECE/$6ED4: bit7 of the low byte of v2c ON -> adds +$8000;
         * OFF -> neg.l d1 (adds -$8000). The port added +$8000 in both
         * cases and ACCELERATED positive velocity upon releasing the button. */
        u32 d1 = (m->ram[(a0 + 0x2C) & 0xFFFF] & 0x80)
                     ? 0x00008000u : 0xFFFF8000u;
        ga_write32(m, a0 + 0x2C, ga_read32(m, a0 + 0x2C) + d1);
    }
}

/* ------------------------------------------------------------------ */
/* Player (type 8): hitboxes, attacks, and reactions                */
/* ------------------------------------------------------------------ */

/* $BE90: builds an 8-byte box in a5 from the table $399AC
 * (d0 = index*8). The object a0 gives the center (x at +$1C, y at +$18). */
static void stage_box_build(GaMachine *m, u32 a5, u32 a0, u16 d0) {
    u32 a4;
    s16 v;

    if (d0 == 0) {                               /* $BEC0 */
        ga_write32(m, a5, 0);
        ga_write32(m, a5 + 4, 0);
        return;
    }
    a4 = 0x399ACu + d0;
    v = (s16)(ga_read16(m, a0 + 0x1C) + (s16)ga_read16(m, a4));
    ga_write16(m, a5 + 2, (u16)v);               /* $BEA2 */
    v = (s16)(v + (s16)ga_read16(m, a4 + 2));
    ga_write16(m, a5 + 0, (u16)v);               /* $BEA8 */
    v = (s16)(ga_read16(m, a0 + 0x18) + (s16)ga_read16(m, a4 + 4));
    ga_write16(m, a5 + 6, (u16)v);               /* $BEB2 */
    v = (s16)(v + (s16)ga_read16(m, a4 + 6));
    ga_write16(m, a5 + 4, (u16)v);               /* $BEB8 */
}

/* $BE78: attack box in a0-$178 (only the index a0[+$4], with d0 = index). */
static void stage_boxes_178(GaMachine *m, u32 a0, u16 d0) {
    stage_box_build(m, a0 - 0x178, a0, (u16)(d0 << 3));
}

/* $BE7E: boxes in a0-$180 from the indices a0[+$4] and a0[+$5]. */
static void stage_boxes_180(GaMachine *m, u32 a0) {
    stage_box_build(m, a0 - 0x180, a0,
                    (u16)((u16)m->ram[(a0 + 4) & 0xFFFF] << 3));
    stage_box_build(m, a0 - 0x178, a0,
                    (u16)((u16)m->ram[(a0 + 5) & 0xFFFF] << 3));
}

/* Overlap test of an attacker box (a0-$178) against the defender boxes
 * (a3-$180, via table a3[+$6C] + a3[+$4]*8) — body of $BB3E. */
static int stage_box_overlap(GaMachine *m, u32 a0, u32 a3) {
    u32 a2 = a0 - 0x178;
    u32 a1 = ga_read32(m, a3 + 0x6C) + (u32)m->ram[(a3 + 4) & 0xFFFF] * 8u;
    s16 v = (s16)(ga_read16(m, a3 + 0x1C) + (s16)ga_read16(m, a1));
    a1 += 2;
    if ((u16)v > ga_read16(m, a2)) return 0;             /* $BB82 */
    v = (s16)(v + (s16)ga_read16(m, a1)); a1 += 2;
    if ((u16)v < ga_read16(m, a2 + 2)) return 0;         /* $BB88 */
    v = (s16)(ga_read16(m, a3 + 0x18) + (s16)ga_read16(m, a1)); a1 += 2;
    if ((u16)v > ga_read16(m, a2 + 4)) return 0;         /* $BB92 */
    v = (s16)(v + (s16)ga_read16(m, a1));
    if ((u16)v < ga_read16(m, a2 + 6)) return 0;         /* $BB98 */
    return 1;
}

/* $BB3E: looks for a hit enemy in $D100..$D4FF (6 slots). Returns 1 and
 * fills a0[+$38] and d7 = |dx| + 0 (the caller adds 4), or 0 on miss. */
static int stage_hit_enemies(GaMachine *m, u32 a0, u16 d0, s16 *pd7) {
    u32 a3 = 0xFFD100u;
    int i;

    stage_boxes_178(m, a0, d0);
    for (i = 0; i < 6; i++, a3 += 0x80) {
        u16 d2 = 8;
        s16 dx;
        if ((u8)(ga_read8(m, a3) & 0x7F) == 0x1E)
            d2 = 0x10;                           /* $BB56 */
        dx = (s16)(ga_read16(m, a3 + 0x20) - ga_read16(m, a0 + 0x20));
        if (dx < 0) dx = (s16)-dx;
        if ((u16)dx >= d2)
            continue;
        if (stage_box_overlap(m, a0, a3)) {      /* $BBAC */
            stage_boxes_180(m, a0);              /* $BBAC bsr $BE7E */
            ga_write32(m, a0 + 0x38, a3);
            *pd7 = (s16)(ga_read16(m, a3 + 0x1C) -
                         ga_read16(m, a0 + 0x1C));
            if (*pd7 < 0) *pd7 = (s16)-*pd7;
            return 1;
        }
    }
    stage_boxes_180(m, a0);                      /* $BBA4 */
    return 0;
}

/* $BBF8: attacker box a0 (index d0) against defender a3-$180. */
static int stage_hit_vs_box(GaMachine *m, u32 a0, u32 a3, u16 d0) {
    s16 dx = (s16)(ga_read16(m, a3 + 0x20) - ga_read16(m, a0 + 0x20));
    u32 a2, a1;
    s16 v;

    if (dx < 0) dx = (s16)-dx;
    if (dx >= 8) return 0;                       /* $BC08 */
    a2 = a3 - 0x180;
    a1 = ga_read32(m, a0 + 0x6C) + (u32)d0 * 8u;
    v = (s16)(ga_read16(m, a0 + 0x1C) + (s16)ga_read16(m, a1)); a1 += 2;
    if ((u16)v > ga_read16(m, a2)) return 0;
    v = (s16)(v + (s16)ga_read16(m, a1)); a1 += 2;
    if ((u16)v < ga_read16(m, a2 + 2)) return 0;
    v = (s16)(ga_read16(m, a0 + 0x18) + (s16)ga_read16(m, a1)); a1 += 2;
    if ((u16)v > ga_read16(m, a2 + 4)) return 0;
    v = (s16)(v + (s16)ga_read16(m, a1));
    if ((u16)v < ga_read16(m, a2 + 6)) return 0;
    return 1;
}

/* $BAC6: caixa de ataque de a0 contra os jogadores ($D000/$D080). */
static int stage_hit_players(GaMachine *m, u32 a0, u16 d0, s16 *pd7) {
    u32 a3 = (a0 == 0xFFD000u) ? 0xFFD080u : 0xFFD000u;
    s16 dx;

    if (m->ram[(a3 + 3) & 0xFFFF] & 0x01)
        return 0;                                /* $BADC */
    dx = (s16)(ga_read16(m, a3 + 0x20) - ga_read16(m, a0 + 0x20));
    if (dx < 0) dx = (s16)-dx;
    if ((u16)dx >= 8)
        return 0;                                /* $BAF0 */
    if (!stage_hit_vs_box(m, a0, a3, d0))
        return 0;
    *pd7 = (s16)(ga_read16(m, a3 + 0x1C) - ga_read16(m, a0 + 0x1C));
    if (*pd7 < 0) *pd7 = (s16)-*pd7;
    ga_write32(m, a0 + 0x38, a3);
    return 1;
}

/* $70C2: resolves the attack with the box index d0. Returns 1 (carry) with
 * d7 adjusted (+4 in case of enemy), or 0. */
static int stage_attack_resolve(GaMachine *m, u32 a0, u16 d0, s16 *pd7) {
    if (stage_hit_enemies(m, a0, d0, pd7)) {
        *pd7 = (s16)(*pd7 + 4);                  /* $70E8 */
        return 1;
    }
    if (stage_hit_players(m, a0, d0, pd7))
        return 1;
    return 0;
}

/* $7098: B ATTACK MOUNTED. Notifies the mount (+$49 bit2) and enters state
 * $60 (mount $4F) or $64 (mounts $4D/$4E). The damage itself comes from
 * the mount's own attack (state $60/$64 only fires and waits).
 * The +$43 of the state loads the sub-code ($13/$14) as in knight $46. */
static void stage_player_mounted_attack(GaMachine *m, u32 a0) {
    u32 a3 = ga_read32(m, a0 + 0x3C);            /* $7098: parceiro/montaria */
    u16 d0;

    if (m->ram[(a3 + 0x49) & 0xFFFF] & 0x04)     /* $709E: already attacking */
        return;
    d0 = 0x6013;                                 /* $70A6: montaria $4F */
    if (m->ram[(a3 + 0x5C) & 0xFFFF] != 7)       /* $70AA: $4D/$4E (5C=8/9) */
        d0 = 0x6414;
    m->ram[(a3 + 0x49) & 0xFFFF] |= 0x04;        /* $70B6 */
    ga_write16(m, a0 + 0x42, d0);                /* $70BC */
}

/* $6F6E: B ATTACK. Tests the target and chooses the hit state according to
 * the enemy's state/action (a3[+$43]) and the distance (d7). */
static void stage_player_attack_b(GaMachine *m, u32 a0, u32 a2) {
    u16 d0;
    s16 d7 = 0;
    stage_obj_zero_vel(m, a0);                   /* $6F6E bsr $8834 */
    m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x08;
    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x01;
    m->ram[(a0 + 0x4D) & 0xFFFF] = 0;
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x04) {      /* $6F82: montado -> $7098 */
        stage_player_mounted_attack(m, a0);
        return;
    }
    d0 = m->rom[0x6F50 + (u32)m->ram[(a2 + 7) & 0xFFFF] * 2u +
                (m->ram[(a0 + 0x44) & 0xFFFF] & 1)];
    if (!stage_attack_resolve(m, a0, d0, &d7)) { /* $6F96 bcc $6FE2 */
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x40;
        ga_write16(m, a0 + 0x42, 0x0C00);
        return;
    }
    m->ram[(a0 + 0x14) & 0xFFFF] = 0;            /* $6F9A */
    {
        u32 a3 = ga_read32(m, a0 + 0x38);
        u8 d0s = m->ram[(a3 + 0x43) & 0xFFFF];
        if (d0s >= 0x18) {
            m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x40;
            ga_write16(m, a0 + 0x42, 0x0C00);
            return;
        }
        if (d0s <= 0x0D) {                       /* $7074: golpe leve */
            u16 d1 = 0x1003;
            m->ram[(a0 + 2) & 0xFFFF] ^= 0x40;
            if (!(m->ram[(a0 + 2) & 0xFFFF] & 0x40))
                d1 = 0x1404;
            ga_write16(m, a0 + 0x42, d1);
            ga_write8(m, a0 + 1, 2);
            return;
        }
        if (d7 < 0x1C) {                         /* $6FF0 */
            if (d0s == 0x17)
                goto heavy;                      /* $7036 */
            if (d0s >= 0x12) {
                u16 d1 = 0x1003;
                m->ram[(a0 + 2) & 0xFFFF] ^= 0x40;
                if (!(m->ram[(a0 + 2) & 0xFFFF] & 0x40))
                    d1 = 0x1404;
                ga_write16(m, a0 + 0x42, d1);
                ga_write8(m, a0 + 1, 2);
                return;
            }
            {
                u32 a5 = ga_read32(m, a0 + 0x38);
                if ((u8)ga_read8(m, a5 + 0x5C) >= 5)
                    goto heavy;                  /* $7036 */
                m->ram[(a5 + 3) & 0xFFFF] |= 0x08;
            }
            d0 = m->rom[0x6F56 + (u32)m->ram[(a2 + 7) & 0xFFFF] * 2u +
                        (m->ram[(a0 + 0x44) & 0xFFFF] & 1)];
            if (!stage_attack_resolve(m, a0, d0, &d7)) {
                u16 d1 = 0x1003;
                m->ram[(a0 + 2) & 0xFFFF] ^= 0x40;
                if (!(m->ram[(a0 + 2) & 0xFFFF] & 0x40))
                    d1 = 0x1404;
                ga_write16(m, a0 + 0x42, d1);
                ga_write8(m, a0 + 1, 2);
                return;
            }
            ga_write16(m, a0 + 0x42, 0x2407);    /* $701C */
            m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x40;
            m->ram[(a0 + 3) & 0xFFFF] |= 0x01;
            ga_write8(m, a0 + 1, 4);
            return;
        }
        if (d7 < 0x2C)
            goto heavy;                          /* $7036 */
        d0 = m->rom[0x6F5C + (u32)m->ram[(a2 + 7) & 0xFFFF] * 2u +
                    (m->ram[(a0 + 0x44) & 0xFFFF] & 1)];
        if (!stage_attack_resolve(m, a0, d0, &d7)) {
            u16 d1 = 0x1003;
            m->ram[(a0 + 2) & 0xFFFF] ^= 0x40;
            if (!(m->ram[(a0 + 2) & 0xFFFF] & 0x40))
                d1 = 0x1404;
            ga_write16(m, a0 + 0x42, d1);
            ga_write8(m, a0 + 1, 2);
            return;
        }
        ga_write16(m, a0 + 0x42, 0x1805);        /* $6FCE */
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x40;
        ga_write8(m, a0 + 1, 4);
        return;
heavy:                                           /* $7036 */
        {
            u16 d1 = 0x2008;
            u8 d2 = 2;
            if (d0s >= 0x10) { d1 = 0x1C06; d2 = 4; }
            d0 = m->rom[(d0s >= 0x10 ? 0x6F62 : 0x6F68) +
                        (u32)m->ram[(a2 + 7) & 0xFFFF] * 2u +
                        (m->ram[(a0 + 0x44) & 0xFFFF] & 1)];
            if (!stage_attack_resolve(m, a0, d0, &d7)) {
                u16 d3 = 0x1003;
                m->ram[(a0 + 2) & 0xFFFF] ^= 0x40;
                if (!(m->ram[(a0 + 2) & 0xFFFF] & 0x40))
                    d3 = 0x1404;
                ga_write16(m, a0 + 0x42, d3);
                ga_write8(m, a0 + 1, 2);
                return;
            }
            ga_write16(m, a0 + 0x42, d1);
            ga_write8(m, a0 + 1, d2);
            m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x40;
        }
    }
}

/* $70F0: ataque C (voadora) — zera as velocidades e entra no estado $04. */
static void stage_player_attack_c(GaMachine *m, u32 a0) {
    ga_write32(m, a0 + 0x28, 0);
    ga_write32(m, a0 + 0x30, 0);
    ga_write32(m, a0 + 0x2C, 0);
    ga_write32(m, a0 + 0x56, 0xFFFA8000u);
    ga_write16(m, a0 + 0x42, 0x0402);
}

/* $6CC4: subtracts d7 from life (a2[+2]) and enters reaction state d1. */
static void stage_player_damage(GaMachine *m, u32 a0, u32 a2, u16 d1, u8 d7) {
    u8 life = m->ram[(a2 + 2) & 0xFFFF];
    /* $6CC4 sub.b d7,$2(a2) / bcc / clr.b: d7 is the damage as it came (the port
     * old swapped 0 for 2, which doesn't exist in the ROM) */
    if (life < d7) life = 0; else life = (u8)(life - d7);
    m->ram[(a2 + 2) & 0xFFFF] = life;            /* $6CC4 */
    m->ram[(a0 + 3) & 0xFFFF] |= 0x01;
    ga_write16(m, a0 + 0x42, d1);
    m->ram[(a0 + 0x14) & 0xFFFF] = 0;
}

/* $6C90/$6CB6/$6CBA/$6CBE: releases the grab (+$3 bit2) and forces action $4C1A;
 * the sound ($34C8) and the $8834 (zeros +$34/+$28/+$30/+$2C) run for ANY
 * damage — the port only ran them when d1 == $4C1A, and the +$30 of the walk
 * survived the fall (the player slid to the bottom of the screen on taking
 * the hit while walking). The real damage comes from the +$1 of the attacker (a5 = +$38), not from
 * the sound value. */
static void stage_player_damage_full(GaMachine *m, u32 a0, u32 a2, u16 d1,
                                     u8 d7) {
    u32 a5 = ga_read32(m, a0 + 0x38);
    u8 dmg = ga_read8(m, a5 + 1);                /* $6CC0 move.b $1(a5),d7 */
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x04) {      /* $6C90 btst #2,$3 */
        u32 a3 = ga_read32(m, a0 + 0x3C);
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x04;
        m->ram[(a3 + 0x49) & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x18,
                   (u16)(ga_read16(m, a0 + 0x18) - 0x18));
        ga_write16(m, a0 + 0x24,
                   (u16)(ga_read16(m, a0 + 0x24) - 0x18));
        d1 = 0x4C1A;
    }
    ga_sound_cmd6(m, d7);                        /* $6CB6 bsr $34C8 */
    stage_obj_zero_vel(m, a0);                   /* $6CBA bsr $8834 */
    stage_player_damage(m, a0, a2, d1, dmg);     /* $6CBE */
}

/* ================================================================== */
/* Player magic (button A) — $79E6, type $0A ($8EB6), finishers  */
/* $96D0/$9776/$99B2/$938A/$9BE6/$9E10 e o restauro comum $8B7A.        */
/*                                                                     */
/* O $6D1C arma o estado $3C e liga as travas $C104 bit3 e $C1C1 bit0   */
/* (the $D86 and the $B39A stop running). Who returns the locks is the object */
/* finisher, which runs in $D500; without it the game would freeze in   */
/* magic pose forever. The per-character effects that depend on */
/* handlers still not ported ($10/$11/$19/$1A/$1B/$21/$22) continue  */
/* registered in `stage_player_states_vistos` (bit 11) and are cleared    */
/* by the $B41C of the finalizer itself.                                   */
/* ================================================================== */

static u16 magic_rom16(GaMachine *m, u32 off) {
    return (u16)((m->rom[off] << 8) | m->rom[off + 1]);
}

static u32 magic_rom32(GaMachine *m, u32 off) {
    return ((u32)m->rom[off] << 24) | ((u32)m->rom[off + 1] << 16) |
           ((u32)m->rom[off + 2] << 8) | (u32)m->rom[off + 3];
}

/* $8820: first free object from $D580 (52 slots). */
static u32 magic_free_580(GaMachine *m) {
    u32 a5 = 0xFFD580u;
    int d7;
    for (d7 = 0x33; d7 >= 0; d7--) {
        if (m->ram[a5 & 0xFFFF] == 0)
            break;
        a5 += 0x80;
    }
    return a5;
}

/* $8820 public: used by mode $1C ("STAGE CLEAR" screen) to create the
 * object type $1C and the $1D shadows of the players. */
u32 ga_object_alloc_580(GaMachine *m) {
    return magic_free_580(m);
}

/* $2E60: decodes the Nemesis from the ROM and writes to VRAM (the command has already
 * been issued by the caller). */
static void magic_nemesis_to_vdp(GaMachine *m, u32 src) {
    static u8 buf[0x4000];
    ga_nemesis_to_vdp(m, src, buf, sizeof buf);
}

/* $8C7A: reaction of enemies (finalizer of P1) or of players (P2). */
static void magic_stun(GaMachine *m, u32 a0) {
    if (m->ram[(a0 + 1) & 0xFFFF] == 0) {            /* $8C7A */
        int i;
        for (i = 0; i < 8; i++) {                    /* $8C80: 8 objetos $D100 */
            u32 a6 = 0xFFD100u + (u32)i * 0x80u;
            if (m->ram[a6 & 0xFFFF] != 0) {          /* $8C86 */
                u16 x = ga_read16(m, a6 + 0x1C);     /* $8C8A/$8C92 */
                if (x >= 0x0040 && x < 0x01F0) {
                    m->ram[(a6 + 3) & 0xFFFF] |= 0x02;   /* $8C9A */
                    m->ram[(a6 + 7) & 0xFFFF] = m->ram[0xC12F];  /* $8CA0 */
                }
            }
            m->ram[(a6 + 2) & 0xFFFF] &= (u8)~0x80;  /* $8CA6 */
        }
    } else {
        u32 a6 = 0xFFD000u;                          /* $8CB6 */
        if (m->ram[0xC105] & 0x02) {                 /* $8CBA */
            m->ram[(a6 + 7) & 0xFFFF] = m->ram[(a0 + 1) & 0xFFFF];
            m->ram[(a6 + 3) & 0xFFFF] |= 0x02;
            m->ram[(a6 + 2) & 0xFFFF] &= (u8)~0x80;
        }
        if (m->ram[0xC105] & 0x10) {                 /* $8CD4 */
            a6 += 0x80;
            m->ram[(a6 + 7) & 0xFFFF] = m->ram[(a0 + 1) & 0xFFFF];
            m->ram[(a6 + 3) & 0xFFFF] |= 0x02;
            m->ram[(a6 + 2) & 0xFFFF] &= (u8)~0x80;
        }
    }
}

/* $8C46: flashes objects (2 from P2 or 6 from enemies) every 2 frames. */
static void magic_flicker(GaMachine *m, u32 a0) {
    u32 a6;
    int d0, i;
    if (m->ram[(a0 + 1) & 0xFFFF] != 0) {            /* $8C46/$8C4C */
        a6 = 0xFFD000u;
        d0 = 1;
    } else {
        a6 = 0xFFD100u;
        d0 = 5;
    }
    m->ram[(a0 + 0x7F) & 0xFFFF]--;                  /* $8C58 */
    if (!(m->ram[(a0 + 0x7F) & 0xFFFF] & 0x80))
        return;
    m->ram[(a0 + 0x7F) & 0xFFFF] = 1;                /* $8C5E */
    for (i = 0; i <= d0; i++) {                      /* $8C64 */
        if (m->ram[a6 & 0xFFFF] & 0x80)
            m->ram[(a6 + 2) & 0xFFFF] ^= 0x80;       /* $8C6A */
        a6 += 0x80;
    }
}

/* $8CF4/$8CFC: animation of the CRAM background ($C2A6 moves by $30 in $30). */
static void magic_cram_anim(GaMachine *m, int alt) {
    u32 a6 = alt ? 0x38958u : 0x386FAu;              /* $8CF4/$8CFC */
    m->ram[0xC2A7]--;                                /* $8D02 */
    if (!(m->ram[0xC2A7] & 0x80))                    /* $8D06 */
        return;
    m->ram[0xC2A7] = 2;
    a6 += m->ram[0xC2A6];                            /* $8D0E */
    {
        u32 pos = a6;
        ga_queue_cram(m, &pos);                      /* $8D16 jmp $2D6E */
    }
    m->ram[0xC2A6] = (u8)(m->ram[0xC2A6] + 0x30);    /* $8D1C */
    if (m->ram[0xC2A6] >= 0x90)                      /* $8D22 */
        m->ram[0xC2A6] = 0;
}

/* $8E28: aligns the scrolls with the object position (center $E8/$180). Used
 * by magic projectiles $14..$1B (still not carried). */
static void magic_scroll_sync(GaMachine *m, u32 a0) __attribute__((unused));
static void magic_scroll_sync(GaMachine *m, u32 a0) {
    ga_write16(m, 0xFFC218,
               (u16)((u16)(0x00E8 - ga_read16(m, a0 + 0x18)) & 0x01FF));
    ga_write16(m, 0xFFC21A,
               (u16)((u16)(ga_read16(m, a0 + 0x1C) - 0x0180) & 0x01FF));
}

/* $8B7A: restauro do fim da magia — limpa o plano A, recoloca a paleta e o
 * HUD e, principalmente, devolve as travas $C1C1 bit0 / $C104 bit3. */
static void magic_finale_restore(GaMachine *m, u32 a0) {
    int i;
    static u8 nbuf[0x4000];

    ga_vdp_fill(m, 0x40000003u, 0x2000, 0);          /* $8B7A jsr $2B42 */
    if ((m->ram[0xC104] & 0x04) && m->ram[0xFE2D] == 0x02) {    /* $8B80 */
        ga_vdp_ctrl(m, 0x6800);
        ga_vdp_ctrl(m, 0x0000);
        ga_nemesis_to_vdp(m, 0x5FC1Au, nbuf, sizeof nbuf);      /* $8B90 */
    }
    if (m->ram[0xFE2D] == 0x05 || m->ram[0xFE2D] == 0x07) {     /* $8BAC */
        ga_vdp_ctrl(m, 0x67C0);
        ga_vdp_ctrl(m, 0x0000);
        ga_nemesis_to_vdp(m, 0x32C8Eu, nbuf, sizeof nbuf);      /* $8BBC */
    }
    ga_write16(m, 0xFFC2A6, 0);                      /* $8BDA */
    magic_stun(m, a0);                               /* $8BDE bsr $8C7A */
    ga_write16(m, 0xFFC218, 0);                      /* $8BE2 clr.l $C218 */
    ga_write16(m, 0xFFC21A, 0);
    m->ram[0xC1C1] &= (u8)~0x01;                     /* $8BE6 */
    m->ram[0xC104] &= (u8)~0x08;                     /* $8BEC */
    for (i = 0; i < 32; i++) {                       /* $8BF2..$8BFE: 32 × move.l = $80 bytes */
        ga_write32(m, 0xFFC080 + (u32)i * 4,
                   ga_read32(m, 0xFFC000 + (u32)i * 4));
    }
    m->ram[0xC17C] |= 0x01;                          /* $8C02 */
    ga_object_kill(m, a0);                           /* $8C08 jsr $B41C */
    ga_hud_setup(m);                                 /* $8C0E jmp $1ECE */
}

/* $2C08: fills a VRAM block with zeros (d6+1 words x d5+1 lines).
 * Used by magic projectile art (still not carried). */
static void magic_vram_fill_rows(GaMachine *m, u32 cmd, u16 words, u16 rows) {
    u16 r, c;
    for (r = 0; r <= rows; r++) {
        ga_vdp_ctrl(m, (u16)(cmd >> 16));
        ga_vdp_ctrl(m, (u16)cmd);
        for (c = 0; c <= words; c++)
            ga_vdp_data(m, 0);
        cmd += 0x800000u;
    }
}

/* $94EA: animates the background art (script in a6; d7 = VRAM command). The
 * current frame sizes (d5 = lines-1, d6 = words-1) come out alive to the
 * caller — the $9906 of type $15/$16 uses the SAME ones for the $2C08 cleanup. */
static void magic_art_anim(GaMachine *m, u32 a0, u32 a6, u32 d7, u8 *pd5,
                           u8 *pd6) {
    u8 c = (u8)(m->ram[(a0 + 0x16) & 0xFFFF] - 1);
    m->ram[(a0 + 0x16) & 0xFFFF] = c;
    if (c != 0xFF)   /* bcc: no loan */                                 /* $94EE */
        return;
    m->ram[(a0 + 0x16) & 0xFFFF] = m->ram[(a0 + 0x15) & 0xFFFF];
    {
        u16 d0 = m->ram[(a0 + 0x14) & 0xFFFF];
        u16 d1 = (u16)(d0 + 1);
        if (d1 >= m->rom[a6])                        /* $9504 cmp.b (a6),d1 */
            d1 = 0;
        m->ram[(a0 + 0x14) & 0xFFFF] = (u8)d1;
        a6 += 2;
        {
            u8 d5 = m->rom[a6];                      /* $9514: linhas-1 */
            u8 d6 = m->rom[a6 + 1];                  /* $9516: words-1  */
            a6 = magic_rom32(m, a6 + 2 + (u32)d0 * 4u);     /* $951A */
            ga_row_copy_words(m, d7, m->rom + a6, (u32)d6 + 1, (u32)d5 + 1);
            if (pd5) *pd5 = d5;
            if (pd6) *pd6 = d6;
        }
    }
}

/* $97F0: releases a sprite from the table (6 bytes: type, wait, Y, X). */
static void magic_spawn_sprites(GaMachine *m, u32 a0, u32 table, u8 d1, u8 d2) {
    u8 c = (u8)(m->ram[(a0 + 0x63) & 0xFFFF] - 1);
    m->ram[(a0 + 0x63) & 0xFFFF] = c;
    if (c != 0xFF)   /* bcc: no loan */                                 /* $97F4 */
        return;
    m->ram[(a0 + 0x63) & 0xFFFF] = d2;
    {
        u32 d0 = (u32)m->ram[(a0 + 0x62) & 0xFFFF] * 6u;
        m->ram[(a0 + 0x62) & 0xFFFF] =
            (u8)((m->ram[(a0 + 0x62) & 0xFFFF] + 1) & d1);
        table += d0;
        {
            u32 a5 = magic_free_580(m);
            m->ram[a5 & 0xFFFF] = m->rom[table];             /* $9812 */
            m->ram[(a5 + 0x63) & 0xFFFF] = m->rom[table + 1];
            ga_write16(m, a5 + 0x18, magic_rom16(m, table + 2));
            ga_write16(m, a5 + 0x1C, magic_rom16(m, table + 4));
        }
    }
}

/* $96B6 + $917A: every 3 frames mirrors the axis and pushes the world. */
static void magic_flip_shift(GaMachine *m, u32 a0) {
    u8 c = (u8)(m->ram[(a0 + 0x70) & 0xFFFF] - 1);
    m->ram[(a0 + 0x70) & 0xFFFF] = c;
    if (c != 0xFF)   /* bcc: no loan */                                 /* $96BA */
        return;
    m->ram[(a0 + 0x70) & 0xFFFF] = 3;
    {
        u16 d1 = ga_read16(m, a0 + 0x66);            /* $96C2 */
        ga_write16(m, a0 + 0x66, (u16)-d1);          /* $96C6 */
        ga_write16(m, 0xFFC21C, (u16)(ga_read16(m, 0xFFC21C) - d1));  /* $917A */
        {
            int i;
            for (i = 0; i < 10; i++) {               /* $9184: 10 objetos $D000 */
                u32 a1 = 0xFFD000u + (u32)i * 0x80u;
                if (m->ram[a1 & 0xFFFF] != 0)
                    ga_write16(m, a1 + 0x18,
                               (u16)(ga_read16(m, a1 + 0x18) + d1));
            }
        }
    }
}

/* $947C: releases two objects of type $10 around the object. */
static void magic_spawn_type10(GaMachine *m, u32 a0) {
    u8 c = (u8)(m->ram[(a0 + 0x70) & 0xFFFF] - 1);
    m->ram[(a0 + 0x70) & 0xFFFF] = c;
    if (c != 0xFF)   /* bcc: no loan */                                 /* $9480 */
        return;
    m->ram[(a0 + 0x70) & 0xFFFF] = 5;
    {
        s16 d0 = 0x18;
        u32 a5 = magic_free_580(m);
        m->ram[a5 & 0xFFFF] = 0x10;
        ga_write16(m, a5 + 0x18, ga_read16(m, a0 + 0x18));
        ga_write16(m, a5 + 0x1C, ga_read16(m, a0 + 0x1C));
        if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)     /* $94A0 */
            d0 = (s16)-d0;
        ga_write16(m, a5 + 0x1C, (u16)(ga_read16(m, a5 + 0x1C) + d0));
        ga_write16(m, a5 + 0x18, (u16)(ga_read16(m, a5 + 0x18) + 0x10));
    }
    {
        s16 d0 = (s16)0xFFF4;
        u32 a5 = magic_free_580(m);
        m->ram[a5 & 0xFFFF] = 0x10;
        ga_write16(m, a5 + 0x18, ga_read16(m, a0 + 0x18));
        ga_write16(m, a5 + 0x1C, ga_read16(m, a0 + 0x1C));
        if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)     /* $94D0 */
            d0 = (s16)-d0;
        ga_write16(m, a5 + 0x1C, (u16)(ga_read16(m, a5 + 0x1C) + d0));
        ga_write16(m, a5 + 0x18, (u16)(ga_read16(m, a5 + 0x18) - 0x10));
    }
}

/* $9720: init of Ax magic (art $32C8E in VRAM $27C0 — the command
 * $67C00000 has CD=01 and A13-0 = $27C0). */
static void magic_ax_init(GaMachine *m, u32 a0) {
    m->ram[(a0 + 2) & 0xFFFF] |= 0x80;               /* $9722 */
    m->ram[(a0 + 0x61) & 0xFFFF] = 0;
    m->ram[(a0 + 0x62) & 0xFFFF] = 0;
    ga_write16(m, a0 + 0x72, 0x00E0);                /* $9730 */
    ga_write16(m, a0 + 0x68, ga_read16(m, 0xFFC21C));
    ga_write16(m, 0xFFC218, 0);                      /* $973C */
    ga_write16(m, 0xFFC21A, 0);                      /* $9740 */
    ga_vdp_fill(m, 0x40000003u, 0x2000, 0);          /* $9744 bsr $2B42 */
    ga_write16(m, a0 + 0x66, 0xFFFC);                /* $974A */
    ga_vdp_ctrl(m, 0x67C0);                          /* $9756 */
    ga_vdp_ctrl(m, 0x0000);
    magic_nemesis_to_vdp(m, 0x32C8Eu);               /* $9760 */
    {
        u32 pos = 0x32C7Cu;                          /* $9766 */
        ga_queue_cram(m, &pos);
    }
}

static void magic_effect1A_init(GaMachine *m, u32 a0);   /* $9AAA */

/* $9A64: init of Gilius magic (art $372AC in VRAM $2760) and, by
 * FALL-THROUGH, the init of $9AAA ($9AA8 `movea.l (a7)+,a0` falls directly into
 * $9AAA): the finalizer also gains +$50/+$54/+$58/+$5C calculated from the
 * player position. Without this fall-through the $9B26 would draw the curtain with
 * command $00000000 and write the table $36E9A over the VRAM $0000 —
 * the clean A plane (cells $0000) would start displaying garbage as horizontal
 * stripes across the entire screen. */
static void magic_gilius_init(GaMachine *m, u32 a0) {
    ga_write16(m, a0 + 0x68, ga_read16(m, 0xFFC21C));
    ga_write16(m, 0xFFC218, 0x0080);                 /* $9A6A */
    ga_write16(m, 0xFFC21A, 0x0180);                 /* $9A70 */
    ga_vdp_fill(m, 0x40000003u, 0x2000, 0);          /* $9A76 bsr $2B42 */
    m->ram[(a0 + 0x15) & 0xFFFF] = 1;                /* $9A7C */
    ga_vdp_ctrl(m, 0x6760);                          /* $9A8C */
    ga_vdp_ctrl(m, 0x0000);
    magic_nemesis_to_vdp(m, 0x372ACu);               /* $9A96 */
    {
        u32 pos = 0x372A0u;                          /* $9A9C */
        ga_queue_cram(m, &pos);
    }
    magic_effect1A_init(m, a0);                      /* $9AA8 fall-through */
}

/* $99F0: releases 8 projectiles of type $19 around the player (callback of $9B26). */
static void magic_gilius_spawn19(GaMachine *m, u32 a0) {
    int i;
    u32 a1 = ga_read32(m, a0 + 0x38);
    u32 a2 = 0x9A24u;
    for (i = 7; i >= 0; i--) {
        u32 a5 = magic_free_580(m);
        m->ram[a5 & 0xFFFF] = 0x19;                  /* $9A00 */
        ga_write16(m, a5 + 0x18, ga_read16(m, a1 + 0x18));
        ga_write16(m, a5 + 0x20, ga_read16(m, a1 + 0x20));
        ga_write16(m, a5 + 0x1C, ga_read16(m, a1 + 0x1C));
        ga_write32(m, a5 + 0x30, magic_rom32(m, a2));       /* $9A16 */
        ga_write32(m, a5 + 0x2C, magic_rom32(m, a2 + 4));
        a2 += 8;
    }
}

/* $9C40: targets nearby enemies (like $1A) and completes with type $1B. */
static void magic_gilius_spawn1A1B(GaMachine *m, u32 a0) {
    int d0 = 3, d1 = 8;
    u32 a1 = 0xFFD100u;
    u32 a2 = 0x9C30u;
    for (;;) {
        if (d1 == 0) {                               /* $9C4E/$9C7E */
            u32 a5 = magic_free_580(m);
            ga_write32(m, a5 + 0x38, a5);            /* $9C82 */
            m->ram[a5 & 0xFFFF] = 0x1B;              /* $9C86 */
            ga_write16(m, a5 + 0x18, magic_rom16(m, a2));
            ga_write16(m, a5 + 0x1C, magic_rom16(m, a2 + 2));
            a2 += 4;
            if (--d0 < 0)
                return;
            continue;
        }
        if (m->ram[a1 & 0xFFFF] != 0) {              /* $9C52 */
            u16 y = ga_read16(m, a1 + 0x18);
            u16 x = ga_read16(m, a1 + 0x1C);
            if (y >= 0x0040 && y < 0x0180 && x >= 0x0080 && x < 0x01E0) {
                u32 a5 = magic_free_580(m);          /* $9C98 */
                ga_write32(m, a5 + 0x38, a1);
                m->ram[a5 & 0xFFFF] = 0x1A;
                ga_write16(m, a0 + 0x18, y);         /* o original escreve em a0 */
                ga_write16(m, a0 + 0x1C, x);
                /* $9FB6/$9CB0 `dbra d0,$9C76`: the spawn of $1A ALSO consumes
                 * one of the 4 slots (d0) — without this the port would release a $1A per
                 * enemy on screen + 4 $1B (the original limits the total to 4). */
                if (--d0 < 0)
                    return;
            }
        }
        a1 += 0x80;                                  /* $9C76 */
        d1--;
    }
}

/* $9DE4: callback for type $1B — when the first phase ends, reconfigures
 * the object itself for the second (art $371EA) and publishes the 1st frame. */
static void magic_effect1B_phase2(GaMachine *m, u32 a0) {
    ga_write16(m, a0 + 0x08, 0x013B);
    ga_write8(m, a0 + 0x17, 0xC0);
    m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x80;
    m->ram[(a0 + 0x14) & 0xFFFF] = 0;
    m->ram[(a0 + 0x15) & 0xFFFF] = 2;
    m->ram[(a0 + 0x16) & 0xFFFF] = 1;
    (void)anim_script_body(m, a0, 0x371EAu);         /* $9E0C bra $B472 */
}

/* $9B26: draws the background art line by line; when reaching target d1 it calls the
 * callback (a1 from original) — cb 0 = $99F0 (spawn19), cb 1 = $9C40
 * (spawn1A1B), cb 2 = $9694 (rts, type $1A) and cb 3 = $9DE4 (type $1B). */
static void magic_gilius_anim(GaMachine *m, u32 a0, u8 d1, int cb) {
    u32 a6 = 0x36E9Au + ga_read16(m, a0 + 0x54);
    u32 d7 = ga_read32(m, a0 + 0x50);
    u8 d5;
    d1 = (u8)(d1 - m->ram[(a0 + 0x58) & 0xFFFF]);    /* $9B34 */
    d5 = m->ram[(a0 + 0x5A) & 0xFFFF];               /* $9B3A */
    if (d5 == d1) {                                  /* $9B40 */
        m->ram[(a0 + 2) & 0xFFFF] |= 0x10;           /* $9B42 */
        if (cb == 0)
            magic_gilius_spawn19(m, a0);
        else if (cb == 1)
            magic_gilius_spawn1A1B(m, a0);
        else if (cb == 3)
            magic_effect1B_phase2(m, a0);
    }
    if ((s8)d5 > (s8)d1)                             /* $9B56 */
        return;
    m->ram[(a0 + 0x5A) & 0xFFFF] = (u8)(d5 + 1);     /* $9B58 */
    ga_row_copy_words(m, d7, m->rom + a6, 4, (u32)d5 + 1);  /* $9B5E */
}

/* $9B64: second background drawing (alternates tables $36E9A/$36FCA). */
static void magic_gilius_anim_alt(GaMachine *m, u32 a0) {
    u8 c = (u8)(m->ram[(a0 + 0x56) & 0xFFFF] - 1);
    m->ram[(a0 + 0x56) & 0xFFFF] = c;
    if (c != 0xFF)   /* bcc: no loan */                                 /* $9B68 */
        return;
    m->ram[(a0 + 0x56) & 0xFFFF] = 2;
    {
        u32 a6 = 0x36E9Au;                           /* $9B70 */
        u32 a4 = 0x370FAu;
        m->ram[(a0 + 0x57) & 0xFFFF] ^= 0x01;        /* $9B7C */
        if (!(m->ram[(a0 + 0x57) & 0xFFFF] & 0x01)) {
            a6 = 0x36FCAu;                           /* $9B84 */
            a4 = 0x37172u;
        }
        a6 += ga_read16(m, a0 + 0x54);               /* $9B90 */
        ga_row_copy_words(m, ga_read32(m, a0 + 0x50), m->rom + a6, 4,
                          (u32)(u8)(0x1B - m->ram[(a0 + 0x58) & 0xFFFF]) + 1);
        ga_row_copy_words(m, ga_read32(m, a0 + 0x5C), m->rom + a4, 6, 10);
    }
}

/* $9BB2: background drawing for the 2nd phase of type $1B — only the main line
 * (up to $25 - $58), without the extra block from $9B64. */
static void magic_gilius_anim_alt25(GaMachine *m, u32 a0) {
    u8 c = (u8)(m->ram[(a0 + 0x56) & 0xFFFF] - 1);
    m->ram[(a0 + 0x56) & 0xFFFF] = c;
    if (c != 0xFF)   /* bcc: no loan */                                 /* $9BB6 */
        return;
    m->ram[(a0 + 0x56) & 0xFFFF] = 2;
    {
        u32 a6 = 0x36E9Au;                           /* $9BBE */
        m->ram[(a0 + 0x57) & 0xFFFF] ^= 0x01;        /* $9BC4 */
        if (!(m->ram[(a0 + 0x57) & 0xFFFF] & 0x01))
            a6 = 0x36FCAu;                           /* $9BCC */
        a6 += ga_read16(m, a0 + 0x54);               /* $9BD2 */
        ga_row_copy_words(m, ga_read32(m, a0 + 0x50), m->rom + a6, 4,
                          (u32)(u8)(0x25 - m->ram[(a0 + 0x58) & 0xFFFF]) + 1);
    }
}

/* $9E92: 3-frame animation of the CRAM (table $3878A). */
static void magic_tyris_cram(GaMachine *m, u32 a0) {
    u8 c = (u8)(m->ram[(a0 + 0x15) & 0xFFFF] - 1);
    m->ram[(a0 + 0x15) & 0xFFFF] = c;
    if (c != 0xFF)   /* bcc: no loan */                                 /* $9E96 */
        return;
    m->ram[(a0 + 0x15) & 0xFFFF] = 4;
    {
        u16 d0 = m->ram[(a0 + 0x14) & 0xFFFF];
        u8 v = (u8)(m->ram[(a0 + 0x14) & 0xFFFF] + 0x0C);   /* $9EA4 */
        m->ram[(a0 + 0x14) & 0xFFFF] = v;
        if (v == 0x18)                               /* $9EAA */
            m->ram[(a0 + 0x14) & 0xFFFF] = 0;
        {
            u32 pos = 0x3878Au + d0;                 /* $9EB6 */
            ga_queue_cram(m, &pos);
        }
    }
}

/* $9EC2: releases a wave of type $21 projectiles around the player. */
static void magic_tyris_spawn(GaMachine *m, u32 a0) {
    if (m->ram[(a0 + 0x40) & 0xFFFF] == 0)           /* $9EC2 */
        return;
    {
        u8 c = (u8)(m->ram[(a0 + 0x16) & 0xFFFF] - 1);
        m->ram[(a0 + 0x16) & 0xFFFF] = c;
        if (c != 0)                                  /* $9ECA */
            return;
        m->ram[(a0 + 0x16) & 0xFFFF] = 3;            /* $9ED0 */
        {
            u8 n = m->ram[(a0 + 0x40) & 0xFFFF];
            s16 d0, d1, d2, d3, d4;
            u32 a1, a5;
            m->ram[(a0 + 0x40) & 0xFFFF] = (u8)(n - 1);   /* $9EDC */
            a1 = ga_read32(m, a0 + 0x38);            /* $9EE0 */
            a5 = magic_free_580(m);                  /* $9EE4 */
            m->ram[(a5 + 0x40) & 0xFFFF] = (u8)(n - 1);   /* $9EE8 */
            d0 = (s16)(ga_read16(m, a1 + 0x18) - 0x28);
            d1 = (s16)ga_read16(m, a1 + 0x1C);
            ga_write16(m, a5 + 0x68, (u16)d1);       /* $9EFA */
            d2 = 0x0090;
            d3 = 0x0120;
            ga_write16(m, a5 + 0x66, (u16)d2);       /* $9F06 */
            d2 = (s16)(d2 - d0);
            ga_write16(m, a5 + 0x62, (u16)d2);       /* $9F0C */
            d4 = (s16)0xFFE0;                        /* $9F10 */
            d3 = (s16)(d3 - d1);                     /* $9F14 */
            if (d3 < 0) { d3 = (s16)-d3; d4 = (s16)-d4; }   /* $9F16 */
            ga_write16(m, a5 + 0x64, (u16)d3);       /* $9F1C */
            ga_write16(m, a5 + 0x6E, (u16)d4);       /* $9F20 */
            ga_write16(m, a5 + 0x60, 0x0800);        /* $9F24 */
            m->ram[a5 & 0xFFFF] = 0x21;              /* $9F2A */
        }
    }
}

/* $96D0/$9776: finalizador do Ax (magia 1-2 usa $9822, 3-4 usa $9882). */
static void magic_ax_finale(GaMachine *m, u32 a0, u32 table, u8 d1) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $96D0/$9776 */
        m->ram[a0 & 0xFFFF] |= 0x80;
        magic_ax_init(m, a0);                        /* $9720 */
        ga_sound_sfx(m, 0xA1);                       /* $9702/$97AA */
        return;
    }
    {
        u16 t = (u16)(ga_read16(m, a0 + 0x72) - 1);  /* $96D6/$977C */
        ga_write16(m, a0 + 0x72, t);
        if (t == 0) {
            m->ram[(a0 + 2) & 0xFFFF] |= 0x20;       /* $96DC/$9782 */
            magic_finale_restore(m, a0);             /* $96E2/$9788 */
            return;
        }
    }
    magic_spawn_sprites(m, a0, table, d1, 3);        /* $96E6/$978C */
    magic_flip_shift(m, a0);                         /* $96F4/$979A */
    magic_cram_anim(m, 0);                           /* $96F6/$979E */
    magic_flicker(m, a0);                            /* $96FA/$97A2 */
}

/* $99B2/$9BE6: finalizador do Gilius (1 e 4). */
static void magic_gilius_finale(GaMachine *m, u32 a0, int level) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $99B2/$9BE6 */
        m->ram[a0 & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x72, 0x0130);            /* $99E0/$9C1E */
        magic_gilius_init(m, a0);                    /* $9A64 */
        ga_sound_sfx(m, 0xAF);                       /* $99EA/$9C28 */
        return;
    }
    {
        u16 t = (u16)(ga_read16(m, a0 + 0x72) - 1);  /* $99B8/$9BEC */
        ga_write16(m, a0 + 0x72, t);
        if (t == 0) {
            if (level == 4)
                m->ram[(a0 + 2) & 0xFFFF] |= 0x20;   /* $9BF2 */
            magic_finale_restore(m, a0);             /* $99BC/$9BF8 */
            return;
        }
    }
    if (!(m->ram[(a0 + 2) & 0xFFFF] & 0x10)) {       /* $99C0/$9BFC */
        if (level == 1)
            magic_gilius_anim(m, a0, 0x11, 0);       /* $99C8/$99D0 */
        else
            magic_gilius_anim(m, a0, 0x1B, 1);       /* $9C04/$9C0C */
        return;
    }
    magic_cram_anim(m, 1);                           /* $99D4/$9C10 */
    magic_flicker(m, a0);                            /* $99D8/$9C14 */
    magic_gilius_anim_alt(m, a0);                    /* $99DC/$9C18 */
}

/* $938A: finalizer for Gilius 2-3 (scans the screen with $94EA/$947C). */
static void magic_gilius_sweep(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $938A */
        m->ram[a0 & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x1C, 0x0048);            /* $9426 */
        ga_write16(m, a0 + 0x18, 0x0140);
        ga_write16(m, a0 + 0x68, ga_read16(m, 0xFFC21C));
        ga_write16(m, 0xFFC218, 0x0020);             /* $9438 */
        ga_write16(m, 0xFFC21A, 0);
        ga_vdp_fill(m, 0x40000003u, 0x2000, 0);      /* $9442 bsr $2B42 */
        m->ram[(a0 + 0x15) & 0xFFFF] = 1;
        ga_vdp_ctrl(m, 0x6760);                      /* $9458 */
        ga_vdp_ctrl(m, 0x0000);
        magic_nemesis_to_vdp(m, 0x36964u);
        {
            u32 pos = 0x35F16u;                      /* $9468 */
            ga_queue_cram(m, &pos);
        }
        ga_sound_sfx(m, 0xAF);                       /* $9476 */
        return;
    }
    if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)) {    /* $9392 */
        if (ga_read16(m, a0 + 0x1C) >= 0x01D0) {     /* $939C */
            ga_sound_sfx(m, 0xAF);                   /* $93DA */
            m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
        } else {
            magic_art_anim(m, a0, 0x35EFEu, 0x40680003u, NULL, NULL);   /* $93A4 */
            ga_write16(m, 0xFFC21A,
                       (u16)(ga_read16(m, 0xFFC21A) + 4) & 0x01FF);
            ga_write16(m, a0 + 0x1C,
                       (u16)(ga_read16(m, a0 + 0x1C) + 4) & 0x01FF);
            magic_spawn_type10(m, a0);               /* $93C8 */
            if (!m->ram[(a0 + 1) & 0xFFFF])          /* $93CC */
                magic_cram_anim(m, 1);               /* $93D2 */
            magic_flicker(m, a0);                    /* $93D6 */
            return;
        }
    }
    if (ga_read16(m, a0 + 0x1C) < 0x0008) {          /* $93E6 */
        magic_finale_restore(m, a0);                 /* $93EC */
        return;
    }
    magic_art_anim(m, a0, 0x35F0Au, 0x40680003u, NULL, NULL);    /* $93F0 */
    ga_write16(m, 0xFFC21A, (u16)(ga_read16(m, 0xFFC21A) - 4) & 0x01FF);
    ga_write16(m, a0 + 0x1C, (u16)(ga_read16(m, a0 + 0x1C) - 4) & 0x01FF);
    magic_spawn_type10(m, a0);                       /* $9414 */
    if (!m->ram[(a0 + 1) & 0xFFFF])
        magic_cram_anim(m, 1);
    magic_flicker(m, a0);                            /* $9422 */
}

/* $9F30: second wave of Tyris's magic. When 9 waves of type $21 close the
 * cycle (+$45 from finalizer == 9), sets bit6 of $D502 — the stopped waves
 * in state $08 ($9FCC) move to $0C and die when the magic ends — and
 * releases up to 4 objects of type $22: at the 4 anchors of table $9FBC (placed on
 * the ground by $84A8, d3 = $168) and/or above enemies on screen (Y $40..$180,
 * X $80..$1E0). Without this call bit6 never sets and the fire waves stay
 * stuck in state $08 forever (the $8B7A doesn't kill them). */
static void magic_tyris_wave2(GaMachine *m, u32 a0) {
    u8 old = m->ram[(a0 + 2) & 0xFFFF];
    int d0 = 3, d1 = 6;
    u32 a1 = 0xFFD100u;
    u32 a2 = 0x9FBCu;

    m->ram[(a0 + 2) & 0xFFFF] = (u8)(old | 0x40);    /* $9F30 bset #6,$2 */
    if (old & 0x40)                                  /* $9F36 bne -> rts */
        return;
    for (;;) {
        if (d1 == 0) {                               /* $9F46/$9F76 */
            u32 a5 = magic_free_580(m);
            u16 d0v = magic_rom16(m, a2);            /* $9F88 move.w (a2)+,d0 */
            u16 d2v = magic_rom16(m, a2 + 2);        /* $9F8A move.w (a2)+,d2 */
            a2 += 4;
            ga_write32(m, a5 + 0x38, a5);            /* $9F80 parent = itself */
            m->ram[a5 & 0xFFFF] = 0x22;              /* $9F84 */
            ga_stage_ground_snap(m, a5, d0v, d2v, 0x0168);  /* $9F90 bsr $84A8 */
            if (--d0 < 0)                            /* $9F98 dbra d0,$9F76 */
                return;
            continue;
        }
        if (m->ram[a1 & 0xFFFF] != 0) {              /* $9F4A */
            u16 y = ga_read16(m, a1 + 0x18);
            u16 x = ga_read16(m, a1 + 0x1C);
            if (y >= 0x0040 && y < 0x0180 &&
                x >= 0x0080 && x < 0x01E0) {         /* $9F66 bcs $9F9E */
                u32 a5 = magic_free_580(m);
                ga_write32(m, a5 + 0x38, a1);        /* $9FA2 */
                m->ram[a5 & 0xFFFF] = 0x22;          /* $9FA6 */
                ga_write16(m, a5 + 0x18, y);         /* $9FAA */
                ga_write16(m, a5 + 0x1C, x);         /* $9FB0 */
                if (--d0 < 0)                        /* $9FB6 dbra d0,$9F6E */
                    return;
            }
        }
        a1 += 0x80;                                  /* $9F6E */
        d1--;
    }
}

static void enemy_ca0a(GaMachine *m, u32 a0);

static void magic_8e60(GaMachine *m);

/* $B90E: only the Y half of the orbit (+$18 = sin(ang+$400) * +$62 >> 8 + +$66). */
static void ga_object_orbit_y(GaMachine *m, u32 a0, u16 ang) {
    s32 v = angle_val(m, (u16)(ang + 0x400));
    v = (v * (s16)ga_read16(m, a0 + 0x62)) >> 8;
    ga_write16(m, a0 + 0x18, (u16)(v + (s16)ga_read16(m, a0 + 0x66)));
}

static void enemy_ca0a(GaMachine *m, u32 a0);

/* $AE50 (type $29): scenery object that moves left and disappears at X < $60. */
static void obj_type29(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {                         /* $AE50 bset / bne $AE78 */
        m->ram[a0 & 0xFFFF] |= 0x80;
        ga_write32(m, a0 + 0x0A, 0x2784Bu);                      /* $AE56/$AE5C */
        ga_write16(m, a0 + 0x2C, 0xFFF6);                        /* $AE60 move.w: palavra alta */
        ga_write16(m, a0 + 0x34, 0x0003);                        /* $AE66 */
        ga_write16(m, a0 + 0x08, 0x190);
        m->ram[(a0 + 0x17) & 0xFFFF] = 0x60;
    }
    if (ga_read16(m, a0 + 0x1C) < 0x60) {                        /* $AE78 bcs $B41C */
        ga_object_kill(m, a0);
        return;
    }
    enemy_ca0a(m, a0);                                           /* $AE82 jmp $CA0A */
}

/* $AE88 (type $2A): pair of scenery objects that sway in Y and follow the
 * camera ($C204/$C208). The init creates the second ($D580+) and falls into the per-frame. */
static void obj_type2A(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {                         /* $AE8E bset / bne $AF08 */
        u32 a5;
        u16 d0;
        m->ram[a0 & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x1C, 0xC0);                          /* $AE94 */
        ga_write16(m, a0 + 0x20, 0x158);
        m->ram[(a0 + 0x15) & 0xFFFF] = 4;
        ga_write16(m, a0 + 0x08, 0x190);
        m->ram[(a0 + 0x17) & 0xFFFF] = 0x60;
        d0 = (u16)(ga_read16(m, a0 + 0x20) - ga_read16(m, 0xFFC20C) + 0x80);   /* $AEB2..$AEBA */
        ga_write16(m, a0 + 0x18, d0);
        ga_write16(m, a0 + 0x66, d0);
        ga_write16(m, a0 + 0x62, 4);                             /* $AEC6 */
        a5 = magic_free_580(m);                                  /* $AECC bsr $8820 */
        ga_write16(m, a5, ga_read16(m, a0));                     /* $AED0 move.w (a0),(a5) */
        m->ram[(a5 + 1) & 0xFFFF] = 1;                           /* $AED2 */
        ga_write16(m, a5 + 0x1C, 0x180);
        m->ram[(a5 + 0x15) & 0xFFFF] = m->ram[(a0 + 0x15) & 0xFFFF];
        ga_write16(m, a5 + 0x08, ga_read16(m, a0 + 0x08));
        m->ram[(a5 + 0x17) & 0xFFFF] = m->ram[(a0 + 0x17) & 0xFFFF];
        ga_write16(m, a5 + 0x20, ga_read16(m, a0 + 0x20));
        ga_write16(m, a5 + 0x18, ga_read16(m, a0 + 0x18));
        ga_write16(m, a5 + 0x66, ga_read16(m, a0 + 0x66));
        ga_write16(m, a5 + 0x62, 4);                             /* $AF02 */
    }
    (void)anim_ptr_advance(m, a0, 0x236DAu);                     /* $AF08 bsr $B462 */
    ga_write32(m, a0 + 0x2C, ga_read32(m, 0xFFC208));            /* $AF0C */
    ga_write16(m, a0 + 0x60, (u16)(ga_read16(m, a0 + 0x60) + 0x18));   /* $AF12/$AF14 */
    ga_object_orbit_y(m, a0, ga_read16(m, a0 + 0x60));           /* $AF18/$AF1C bsr $B90E */
    ga_write32(m, a0 + 0x28, ga_read32(m, 0xFFC204));            /* $AF20 */
    ga_write32(m, a0 + 0x66, ga_read32(m, a0 + 0x66) - ga_read32(m, 0xFFC204));   /* $AF26..$AF2E */
    enemy_ca0a(m, a0);                                           /* $AF32 jmp $CA0A */
}

static void magic_spawn_particle(GaMachine *m, u32 a0, u8 d2, u16 d3, u16 d4);
static void magic_8e30(GaMachine *m, u32 a0, u16 d1, u16 d2);
static void magic_particle_move(GaMachine *m, u32 a0);

/* $917A: shakes the screen — $C21C -= d1 and the 10 objects of $D000 move d1 in Y. */
static void magic_shake(GaMachine *m, u16 d1) {
    int i;
    ga_write16(m, 0xFFC21C, (u16)(ga_read16(m, 0xFFC21C) - d1));   /* $917A */
    for (i = 0; i < 10; i++) {                                   /* $9182..$9190 */
        u32 a1 = 0xFFD000u + (u32)i * 0x80u;
        if (m->ram[a1 & 0xFFFF])
            ga_write16(m, a1 + 0x18, (u16)(ga_read16(m, a1 + 0x18) + d1));
    }
}

/* $9196 (type $0C): stone of Ax's magic ($32274) that falls as a particle. */
static void magic_rock0c(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {                         /* $9196 bset / beq $91AA */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->ram[(a0 + 2) & 0xFFFF] |= 0x01;                       /* $91AA */
        ga_write16(m, a0 + 0x08, 0x13B);
        m->ram[(a0 + 0x17) & 0xFFFF] = 0x40;
        m->ram[(a0 + 0x15) & 0xFFFF] = 5;
        m->ram[(a0 + 0x16) & 0xFFFF] = 1;
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;
        (void)anim_script_body(m, a0, 0x32274u);                 /* $91CC..$91D2 bra $B472 */
        return;
    }
    (void)anim_ptr_advance(m, a0, 0x32274u);                     /* $919C..$91A2 bsr $B462 */
    magic_particle_move(m, a0);                                  /* $91A6 bra $91D6 */
}

/* $8F8C (type $0B): Ax's magic with 6 pots — the earthquake. */
static void magic_ax0b(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {                         /* $8F8C bset / beq $90D8 */
        u32 pos;
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->ram[(a0 + 2) & 0xFFFF] |= 0x80;                       /* $90DA */
        m->ram[(a0 + 0x61) & 0xFFFF] = 0;
        m->ram[(a0 + 0x62) & 0xFFFF] = 0;
        ga_write16(m, 0xFFC218, 0);
        ga_write16(m, 0xFFC21A, 0);
        ga_vdp_fill(m, 0x40000003u, 0x2000, 0);                  /* $90F0 jsr $2B42 */
        ga_stage_ground_snap(m, a0, 0x120, 0x18, 0x190);         /* $90F6..$9100 bsr $84A8 */
        ga_write16(m, a0 + 0x18, (u16)((ga_read16(m, a0 + 0x18) + 0x10) & 0x1FF));
        magic_8e30(m, a0, 0x160, 0x120);                         /* $9110..$9118 */
        ga_write16(m, a0 + 0x68, ga_read16(m, 0xFFC21C));        /* $911C */
        ga_write16(m, a0 + 0x66, 0xFFFC);                        /* $9122 */
        pos = 0x322BEu;                                          /* $9128..$9138 bsr $3120 */
        ga_plane_words_decode(m, &pos, 0xC13B, &m->ram[0x2000], 0x1000);
        pos = 0x3263Cu;                                          /* $913C..$914C bsr $3120 */
        ga_plane_words_decode(m, &pos, 0xC13B, &m->ram[0x2948], 0x1000);
        ga_vdp_ctrl(m, 0x6760);                                  /* $9156 */
        ga_vdp_ctrl(m, 0x0000);
        magic_nemesis_to_vdp(m, 0x31B8Au);                       /* $9160 */
        pos = 0x31B68u;
        ga_queue_cram(m, &pos);                                  /* $9166/$916C jsr $2D6E */
        ga_sound_sfx(m, 0xA5);                                   /* $9174/$9176 */
        return;
    }
    if (m->ram[(a0 + 0x60) & 0xFFFF]-- == 0) {                   /* $8F94 subq.b / bcc $8FDA */
        u8 d0;
        u16 d1;
        u32 src;
        m->ram[(a0 + 0x60) & 0xFFFF] = 3;                        /* $8F9A */
        d0 = ga_read8(m, 0x8F2Au + m->ram[(a0 + 0x61) & 0xFFFF]);   /* $8FA0..$8FA6 */
        if (d0 == 0xFF) {                                        /* $8FAA beq $8FE6 */
            m->ram[(a0 + 0x15) & 0xFFFF] = 0;                    /* $8FE6 */
            magic_finale_restore(m, a0);                         /* $8FEA bra $8B7A */
            return;
        }
        m->ram[(a0 + 0x63) & 0xFFFF] = d0;                       /* $8FB0 */
        src = ga_read32(m, 0x8F70u + d0);                        /* $8FB4 movea.l $8F70(pc,d0.w) */
        ga_row_copy_words(m, 0x45120003u, &m->ram[src & 0xFFFF], 0x16, 0x12);   /* $8FB8..$8FC6 bsr $2BE6 */
        m->ram[(a0 + 0x61) & 0xFFFF]++;                          /* $8FCA */
        d1 = ga_read16(m, a0 + 0x66);                            /* $8FCE */
        ga_write16(m, a0 + 0x66, (u16)-(s16)d1);                 /* $8FD2 neg.w */
        magic_shake(m, d1);                                      /* $8FD6 bsr $917A */
    }
    if (m->ram[(a0 + 0x63) & 0xFFFF] >= 0x0C)                    /* $8FEE..$8FFE: only after step $0C */
        magic_spawn_particle(m, a0, 0x0C, 0, 0xFFA8);            /* cai no $9000 */
    magic_cram_anim(m, 0);                                       /* $8FDE bsr $8CF4 */
    magic_flicker(m, a0);                                        /* $8FE2 bra $8C46 */
}

/* $8C14: background palette ($8CF4), blink objects ($8C46) and animate the palette
 * $387A2 (3 steps of $12 bytes, +$14). */
static void magic09_tick(GaMachine *m, u32 a0) {
    u32 pos;
    magic_cram_anim(m, 0);                                       /* $8C14 bsr $8CF4 */
    magic_flicker(m, a0);                                        /* $8C18 bsr $8C46 */
    pos = 0x387A2u + (u32)m->ram[(a0 + 0x14) & 0xFFFF] * 0x12u;  /* $8C1C..$8C2C */
    ga_queue_cram(m, &pos);                                      /* $8C2E jsr $2D6E */
    if (++m->ram[(a0 + 0x14) & 0xFFFF] == 3)                     /* $8C34/$8C38 */
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;
}

/* $2BD4 with the font in ROM: RLE ($3120, base d0) -> $FF2000 -> plane (d7). */
static void magic_rle_to_plane(GaMachine *m, u32 src, u16 d0, u32 d7, u16 d6, u16 d5) {
    u32 pos = src;
    ga_plane_words_decode(m, &pos, d0, &m->ram[0x2000], 0x1000);
    ga_row_copy_words(m, d7, &m->ram[0x2000], (u32)d6 + 1u, (u32)d5 + 1u);
}

/* FE2D 1..4 or 6: these scenes store/replace the half palette $C060 in $C300. */
static int magic09_scene_pal(GaMachine *m) {
    u8 c = m->ram[0xFE2D];
    return c != 0 && (c == 6 || c < 5);                          /* $8D32..$8D46 / $8B20..$8B34 */
}

/* $89B6 (type $09): Tyris magic with 9 pots — the phoenix. */
static void magic_tyris09(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {                         /* $89B6 bset / beq $8D30 */
        u32 pos;
        int i;
        m->ram[a0 & 0xFFFF] |= 0x80;
        if (magic09_scene_pal(m)) {
            for (i = 0; i < 8; i++)                              /* $8D4C..$8D58: $C060 -> $C300 */
                ga_write32(m, 0xFFC300u + (u32)i * 4u, ga_read32(m, 0xFFC060u + (u32)i * 4u));
            pos = ga_read32(m, 0x38CCAu + (u32)ga_read16(m, 0xFFFE2C) * 4u);   /* $8D5C..$8D6A */
            ga_queue_ram(m, &pos);                               /* $8D6C jsr $2D8A */
            ga_fade_core(m, 0x0F, 0xFFC060u, 0xFFC0E0u, 2);      /* $8D72 bsr $2FB0 */
        }
        ga_vdp_fill(m, 0x40000003u, 0x2000, 0);                  /* $8D7A jsr $2B42 */
        magic_8e60(m);                                           /* $8D80 */
        ga_dma_f410(m, 0x60000003u, 0xFF2000u, 0x1000);          /* $8D84..$8D94 jsr $F410 */
        ga_vdp_ctrl(m, 0x5900);                                  /* $8D9E */
        ga_vdp_ctrl(m, 0x0000);
        magic_nemesis_to_vdp(m, 0x333AAu);                       /* $8DA8 */
        pos = m->ram[0xD501] ? 0x33388u : 0x33366u;              /* $8DAE..$8DBA */
        ga_queue_cram(m, &pos);                                  /* $8DC0 jsr $2D6E */
        ga_write32(m, a0 + 0x0A, 0x33220u);                      /* $8DC8 */
        m->ram[(a0 + 2) & 0xFFFF] |= 0x81;                       /* $8DD0/$8DD6 */
        ga_write16(m, a0 + 0x18, 0xF8);
        ga_write16(m, a0 + 0x1C, 0x180);
        ga_write16(m, a0 + 0x20, 0xC0);
        m->ram[(a0 + 0x16) & 0xFFFF] = 0x5A;
        m->ram[(a0 + 0x42) & 0xFFFF] = 0;
        ga_write16(m, a0 + 0x60, 0xFC00);
        ga_write16(m, a0 + 0x08, 0xC8);
        m->ram[(a0 + 0x17) & 0xFFFF] = 0xA0;
        ga_write16(m, a0 + 0x62, 0x68);
        ga_write16(m, a0 + 0x64, 0x40);
        ga_write16(m, a0 + 0x66, 0x80);
        ga_write16(m, a0 + 0x68, 0x1A0);
        ga_object_orbit(m, a0, 0);                               /* $8E22/$8E24 */
        magic_scroll_sync(m, a0);                                /* cai no $8E28 */
        return;
    }
    switch (m->ram[(a0 + 0x42) & 0xFFFF]) {                      /* $89BE..$89C4 */
    case 0x00:                                                   /* $89E0 */
        m->ram[(a0 + 0x42) & 0xFFFF] = 4;
        magic_rle_to_plane(m, 0x33238u, 0xC0C8, 0x402E0003u, 0x0F, 0x0C);
        return;
    case 0x04:                                                   /* $8A04 */
        ga_object_orbit(m, a0, 0x20);
        if (ga_read16(m, a0 + 0x60) == 0) {                      /* $8A0A */
            m->ram[(a0 + 0x42) & 0xFFFF] = 8;
            ga_write16(m, a0 + 0x2C, 2);                         /* $8A16 move.w: only the high word */
        }
        magic_scroll_sync(m, a0);                                /* $8A1C bra $8E28 */
        return;
    case 0x08: {                                                 /* $8A20 */
        u32 d0 = ga_read32(m, a0 + 0x2C);
        if (d0 == 0) {
            m->ram[(a0 + 0x42) & 0xFFFF] = 0x0C;                 /* $8A36 */
            return;
        }
        ga_write32(m, a0 + 0x1C, ga_read32(m, a0 + 0x1C) + d0);  /* $8A26 */
        ga_write32(m, a0 + 0x2C, d0 - 0x4000);                   /* $8A2A */
        magic_scroll_sync(m, a0);                                /* $8A32 bra $8E28 */
        return;
    }
    case 0x0C: {                                                 /* $8A3E */
        u32 pos;
        m->ram[(a0 + 0x42) & 0xFFFF] = 0x10;
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x80;                  /* $8A44 */
        magic_rle_to_plane(m, 0x33256u, 0xA0C8, 0x441C0003u, 0x0F, 0x0D);
        magic_rle_to_plane(m, 0x33314u, 0xA0C8, 0x46BC0003u, 0x03, 0x07);
        pos = 0x33344u;
        ga_queue_cram(m, &pos);                                  /* $8A84 jsr $2D6E */
        ga_sound_sfx(m, 0xA0);                                   /* $8A8A/$8A8C */
        return;
    }
    case 0x10:                                                   /* $8A90 */
        ga_write16(m, a0 + 0x1C, (u16)(ga_read16(m, a0 + 0x1C) - 1));
        magic_scroll_sync(m, a0);                                /* $8A94 bsr $8E28 */
        if (ga_read16(m, a0 + 0x1C) < 0x120) {                   /* $8A98/$8A9E bcc $8AD0 */
            ga_write16(m, a0 + 0x68, ga_read16(m, a0 + 0x1C));   /* $8AA0 */
            m->ram[(a0 + 0x42) & 0xFFFF] = 0x14;
            m->ram[(a0 + 2) & 0xFFFF] |= 0x80;
            magic_vram_fill_rows(m, 0x441C0003u, 0x0F, 0x0D);    /* $8AB2..$8ABC */
            magic_vram_fill_rows(m, 0x46BC0003u, 0x03, 0x07);    /* $8AC0..$8ACA */
        }
        magic09_tick(m, a0);                                     /* $8AD0 bra $8C14 */
        return;
    case 0x14: {                                                 /* $8AD4 */
        ga_object_orbit(m, a0, -0x20);
        magic_scroll_sync(m, a0);                                /* $8ADA */
        if (ga_read16(m, a0 + 0x60) != 0xF800) {                 /* $8ADE */
            magic09_tick(m, a0);                                 /* $8AE4 bne $8C14 */
            return;
        }
        {                                                        /* $8AE8: returns the phase artifact */
            u32 src = ga_read32(m, 0x8E96u + (u32)ga_read16(m, 0xFFFE2C) * 4u);
            int i;
            ga_vdp_ctrl(m, 0x4000);                              /* $8AFC */
            ga_vdp_ctrl(m, 0x0000);
            magic_nemesis_to_vdp(m, src);                        /* $8B06 */
            ga_dma_f410(m, 0x60000003u, 0xFF0000u, 0x1000);      /* $8B0C..$8B1C */
            if (magic09_scene_pal(m)) {
                for (i = 0; i < 8; i++)                          /* $8B36..$8B42: $C300 -> $C060 */
                    ga_write32(m, 0xFFC060u + (u32)i * 4u, ga_read32(m, 0xFFC300u + (u32)i * 4u));
                ga_fade_core(m, 0x0F, 0xFFC060u, 0xFFC0E0u, 2);  /* $8B4A bsr $2FB0 */
            }
            if (m->ram[0xFE2D] == 5 || m->ram[0xFE2D] == 7) {    /* $8B52..$8B60 */
                ga_vdp_ctrl(m, 0x5900);
                ga_vdp_ctrl(m, 0x0000);
                magic_nemesis_to_vdp(m, 0x5FC1Au);               /* $8B72 */
            }
        }
        magic_finale_restore(m, a0);                             /* cai no $8B7A */
        return;
    }
    default:
        return;
    }
}

static void magic_8e30(GaMachine *m, u32 a0, u16 d1, u16 d2);

/* $935C: particle frame by +$2C/+ $28 signs (table $937A). */
static void magic_particle_frame(GaMachine *m, u32 a0) {
    u32 d0 = (m->ram[(a0 + 0x2C) & 0xFFFF] & 0x80) ? 0u : 8u;   /* $935C..$9366 */
    if (m->ram[(a0 + 0x28) & 0xFFFF] & 0x80)                      /* $9368 */
        d0 += 4;
    ga_write32(m, a0 + 0x0A, ga_read32(m, 0x937Au + d0));        /* $9372 */
}

/* $91D6: particle falls (+$28 until $80000, +$2000 per frame) and moves with +$2C;
 * exits outside $40..$1DF or when the magic ends ($C104 bit3). */
static void magic_particle_move(GaMachine *m, u32 a0) {
    u32 d0 = ga_read32(m, a0 + 0x28);
    if (!(d0 & 0x80000000u)) {                                   /* $91DA btst #31 */
        m->ram[(a0 + 0x17) & 0xFFFF] = 0xC0;                     /* $91E0 */
        if (d0 > 0x80000u) {                                     /* $91EC cmp.l / bcc */
            ga_write32(m, a0 + 0x28, 0x80000u);                  /* $91F0 */
            goto l_9200;
        }
    }
    ga_write32(m, a0 + 0x28, d0 + 0x2000);                       /* $91F6 */
l_9200:
    ga_write32(m, a0 + 0x18, ga_read32(m, a0 + 0x18) + ga_read32(m, a0 + 0x28));   /* $9204 */
    if (ga_read16(m, a0 + 0x18) < 0x40 || ga_read16(m, a0 + 0x18) >= 0x1E0) {
        ga_object_kill(m, a0);                                   /* $920E/$9218 */
        return;
    }
    ga_write32(m, a0 + 0x1C, ga_read32(m, a0 + 0x1C) + ga_read32(m, a0 + 0x2C));   /* $9220 */
    if (ga_read16(m, a0 + 0x1C) < 0x40 || ga_read16(m, a0 + 0x1C) >= 0x1E0) {
        ga_object_kill(m, a0);                                   /* $922A/$9234 */
        return;
    }
    if (!(m->ram[0xC104] & 0x08))                                /* $9238 */
        ga_object_kill(m, a0);
}

/* $933C (type $0E): magic particle $0D. */
static void magic_particle0e(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {                         /* $933C bset / beq $934A */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->ram[(a0 + 2) & 0xFFFF] |= 0x01;                       /* $934A */
        ga_write16(m, a0 + 0x08, 0x140);
        m->ram[(a0 + 0x17) & 0xFFFF] = 0x40;
        magic_particle_frame(m, a0);                             /* cai no $935C */
        return;
    }
    magic_particle_frame(m, a0);                                 /* $9342 bsr $935C */
    magic_particle_move(m, a0);                                  /* $9346 bra $91D6 */
}

/* $9000: every 4 frames (+$64) releases a particle of type d2 in
 * (+$1C + d3, +$18 + d4), with the velocity from table $9058[+$62]. */
static void magic_spawn_particle(GaMachine *m, u32 a0, u8 d2, u16 d3, u16 d4) {
    u32 a5, a2;
    u8 d0;
    if (m->ram[(a0 + 0x64) & 0xFFFF]-- != 0)                     /* $9000 subq.b / bcc */
        return;
    m->ram[(a0 + 0x64) & 0xFFFF] = 3;                            /* $9006 */
    a5 = magic_free_580(m);                                      /* $900C bsr $8820 */
    ga_write16(m, a5 + 0x20, (u16)(0x1B0 + ((m->ram[(a0 + 0x61) & 0xFFFF] & 3) << 2)));   /* $9010..$9020 */
    m->ram[a5 & 0xFFFF] = d2;                                    /* $9024 */
    ga_write16(m, a5 + 0x1C, (u16)(ga_read16(m, a0 + 0x1C) + d3));
    ga_write16(m, a5 + 0x18, (u16)(ga_read16(m, a0 + 0x18) + d4));
    d0 = m->ram[(a0 + 0x62) & 0xFFFF];                           /* $903C */
    m->ram[(a0 + 0x62) & 0xFFFF] = (u8)((d0 + 8) & 0x78);        /* $9040/$9044 */
    a2 = 0x9058u + d0;
    ga_write32(m, a5 + 0x28, ga_read32(m, a2));                  /* $904E */
    ga_write32(m, a5 + 0x2C, ga_read32(m, a2 + 4));              /* $9052 */
}

/* $930A: animates the palette ($387D8, 6 steps of $40 bytes every 3 frames). */
static void magic_cram_cycle(GaMachine *m, u32 a0) {
    u32 pos;
    if (m->ram[(a0 + 0x70) & 0xFFFF]-- != 0)                     /* $930A subq.b / bcc */
        return;
    m->ram[(a0 + 0x70) & 0xFFFF] = 2;
    pos = 0x387D8u + ((u32)m->ram[(a0 + 0x71) & 0xFFFF] << 6);   /* $9316..$9324 */
    ga_queue_cram(m, &pos);                                      /* $9326 bsr $2D6E */
    if (++m->ram[(a0 + 0x71) & 0xFFFF] == 6)                     /* $932A/$932E */
        m->ram[(a0 + 0x71) & 0xFFFF] = 0;
}

/* $9244 (type $0D): Tyris magic with 8 pots — fire rain for $100 frames. */
static void magic_tyris0d(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {                         /* $9244 bset / beq $9268 */
        u32 pos;
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->ram[(a0 + 2) & 0xFFFF] |= 0x80;                       /* $926A */
        ga_write16(m, a0 + 0x72, 0x100);
        ga_write16(m, a0 + 0x1C, 0x120);
        ga_write16(m, a0 + 0x18, 0x160);
        ga_write16(m, a0 + 0x68, ga_read16(m, 0xFFC21C));        /* $9282 */
        ga_write16(m, 0xFFC218, 0);
        ga_write16(m, 0xFFC21A, 0);
        ga_vdp_fill(m, 0x40000003u, 0x2000, 0);                  /* $9290 jsr $2B42 */
        ga_stage_ground_snap(m, a0, 0x120, 0x18, 0x190);         /* $9296..$92A0 bsr $84A8 */
        ga_write16(m, a0 + 0x18, (u16)((ga_read16(m, a0 + 0x18) + 0x10) & 0x1FF));   /* $92A4/$92AA */
        magic_8e30(m, a0, 0x160, 0x120);                         /* $92B0..$92B8 */
        ga_vdp_ctrl(m, 0x6800);                                  /* $92C2 */
        ga_vdp_ctrl(m, 0x0000);
        magic_nemesis_to_vdp(m, 0x344D2u);                       /* $92CC */
        pos = 0x3449Eu; ga_queue_cram(m, &pos);                  /* $92D8 jsr $2D74 */
        pos = 0x344B8u; ga_queue_cram(m, &pos);                  /* $92E4 jsr $2D6E */
        pos = 0x3439Au;                                          /* $92EA..$92FE bsr $2BD4 */
        ga_plane_words_decode(m, &pos, 0xA140, &m->ram[0x2000], 0x1000);
        ga_row_copy_words(m, 0x46900003u, &m->ram[0x2000], 0x18, 0x0F);
        ga_sound_sfx(m, 0xA2);                                   /* $9304/$9306 */
        return;
    }
    {
        u16 t = (u16)(ga_read16(m, a0 + 0x72) - 1);              /* $924A subq.w */
        ga_write16(m, a0 + 0x72, t);
        if (t == 0) {
            magic_finale_restore(m, a0);                         /* $924E beq $8B7A */
            return;
        }
    }
    magic_spawn_particle(m, a0, 0x0E, 0, 0xFF80);                /* $9252..$925C */
    magic_cram_cycle(m, a0);                                     /* $9260 */
    magic_flicker(m, a0);                                        /* $9264 bra $8C46 */
}

/* $8E30: packs the scrolls ($C218/$C21A) with the object position, center (d1,d2). */
static void magic_8e30(GaMachine *m, u32 a0, u16 d1, u16 d2) {
    ga_write16(m, 0xFFC218, (u16)(-(s16)(ga_read16(m, a0 + 0x18) - d1) & 0x1FF));
    ga_write16(m, 0xFFC21A, (u16)((ga_read16(m, a0 + 0x1C) - d2) & 0x1FF));
}

/* $8E60: copies the map $FF0000 -> $FF2000 only with tiles below the scene limit
 * ($8E50[$FE2C]); the rest become 0 (the scenery disappears under magic). */
static void magic_8e60(GaMachine *m) {
    s16 d3 = (s16)ga_read16(m, 0x8E50u + (u32)ga_read16(m, 0xFFFE2C) * 2u);
    int i;
    for (i = 0; i < 0x1000; i++) {
        u16 v = ga_read16(m, 0xFF0000u + (u32)i * 2u);
        ga_write16(m, 0xFF2000u + (u32)i * 2u, ((s16)(v & 0x7FF) < d3) ? v : 0);
    }
}

/* $A55C: dragon frame at half orbit (+$60 & $FFF). */
static void magic_dragon_frame(GaMachine *m, u32 a0) {
    u32 d0 = ((ga_read16(m, a0 + 0x60) & 0xFFF) >= 0x800) ? 0x35890u : 0x35878u;
    ga_write32(m, a0 + 0x0A, d0);
}

/* $A50C: orbit backward (-$40) and, until the vertical radius reaches $C0,
 * increases every 5 frames (+$62 += 1, +$64 += 2, +$66 -= 1). */
static void magic_dragon_orbit(GaMachine *m, u32 a0) {
    ga_object_orbit(m, a0, -0x40);                   /* $A50C/$A50E */
    magic_dragon_frame(m, a0);                       /* $A512 */
    if (ga_read16(m, a0 + 0x64) >= 0xC0)             /* $A516 bcc */
        return;
    if (m->ram[(a0 + 0x46) & 0xFFFF]-- != 0)         /* $A51E subq.b / bcc */
        return;
    m->ram[(a0 + 0x46) & 0xFFFF] = 4;                /* $A524 */
    ga_write16(m, a0 + 0x62, (u16)(ga_read16(m, a0 + 0x62) + 1));
    ga_write16(m, a0 + 0x64, (u16)(ga_read16(m, a0 + 0x64) + 2));
    ga_write16(m, a0 + 0x66, (u16)(ga_read16(m, a0 + 0x66) - 1));
}

/* $A4FC (type $26): second dragon head, orbits until $25 exits ($D542 = 8). */
static void magic_dragon26(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $A4FC bset / beq $A538 */
        m->ram[a0 & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x66, 0x100);             /* $A538 */
        ga_write16(m, a0 + 0x68, 0x120);
        ga_write16(m, a0 + 0x08, 0x13B);
        m->ram[(a0 + 0x17) & 0xFFFF] = 0xC0;
        ga_write16(m, a0 + 0x20, 0x170);
        ga_object_orbit(m, a0, 0);                   /* $A556/$A558 */
        magic_dragon_frame(m, a0);                   /* cai no $A55C */
        return;
    }
    if (m->ram[0xD542] == 8) {                       /* $A502 */
        ga_object_kill(m, a0);
        return;
    }
    magic_dragon_orbit(m, a0);                       /* $A50C */
}

/* $A4CA: animates the dragon palette ($3597A, 3 steps of 12 bytes every 4 frames). */
static void magic_dragon_cram(GaMachine *m, u32 a0) {
    u16 d0;
    u32 pos;
    if (m->ram[(a0 + 0x16) & 0xFFFF]-- != 0)         /* $A4CA subq.b / bcc */
        return;
    m->ram[(a0 + 0x16) & 0xFFFF] = 3;                /* $A4D0 */
    d0 = ga_read16(m, a0 + 0x12);                    /* $A4DC */
    ga_write16(m, a0 + 0x12, (u16)(d0 + 0x0C));      /* $A4E0 */
    pos = 0x3597Au + d0;
    ga_queue_cram(m, &pos);                          /* $A4E8 jsr $2D6E */
    if (ga_read16(m, a0 + 0x12) == 0x24)             /* $A4EE */
        ga_write16(m, a0 + 0x12, 0);
}

/* $A338 (type $25): Tyris fire dragon (6 pots). */
static void magic_dragon25(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $A338 bset / beq $A43A */
        u32 a1, pos;
        u16 d0, d1;
        m->ram[a0 & 0xFFFF] |= 0x80;
        ga_vdp_fill(m, 0x40000003u, 0x2000, 0);      /* $A43C jsr $2B42 */
        ga_write16(m, 0xFFC218, 0x100);              /* $A442 */
        ga_write16(m, 0xFFC21A, 0);                  /* $A448 */
        magic_8e60(m);                               /* $A44C */
        ga_vdp_ctrl(m, 0x6760);                      /* $A450 */
        ga_vdp_ctrl(m, 0x0000);
        magic_nemesis_to_vdp(m, 0x3599Eu);           /* $A45A/$A460 */
        pos = 0x3597Au;
        ga_queue_cram(m, &pos);                      /* $A464/$A46A */
        hud_rom_rows(m, 0x40000003u, 0x358A8u, 0x0E, 6);   /* $A46E..$A47E bsr $2BE6 */
        a1 = ga_read32(m, a0 + 0x38);                /* $A484 */
        d0 = (u16)(ga_read16(m, a1 + 0x18) - 0x20);
        d1 = ga_read16(m, a1 + 0x1C);
        ga_write16(m, a0 + 0x18, d0);
        ga_write16(m, a0 + 0x66, d0);
        ga_write16(m, a0 + 0x1C, d1);
        ga_write16(m, a0 + 0x68, d1);
        ga_write16(m, a0 + 0x08, 0x13B);             /* $A4A4 */
        m->ram[(a0 + 0x17) & 0xFFFF] = 0xC0;
        ga_object_orbit(m, a0, 0);                   /* $A4B0/$A4B2 */
        ga_write32(m, a0 + 0x0A, 0x35878u);          /* $A4B6 */
        ga_write16(m, a0 + 0x20, 0x170);             /* $A4BE */
        ga_sound_sfx(m, 0x9D);                       /* $A4C4/$A4C6 */
        return;
    }
    magic_dragon_cram(m, a0);                        /* $A340 */
    magic_flicker(m, a0);                            /* $A344 bsr $8C46 */
    magic_cram_anim(m, 0);                           /* $A348 bsr $8CF4 */
    switch (m->ram[(a0 + 0x42) & 0xFFFF]) {          /* $A34C..$A352 */
    case 0x00: {                                     /* $A362: voa ao centro */
        u16 y = ga_read16(m, a0 + 0x18), x = ga_read16(m, a0 + 0x1C);
        u32 d0 = y, d1 = x;
        if (x >= 0x11E && x < 0x122 && y >= 0xFE && y < 0x102) {   /* $A36C..$A384 */
            u32 a5;
            ga_write16(m, a0 + 0x66, y);             /* $A3B4 */
            ga_write16(m, a0 + 0x68, x);
            ga_write16(m, a0 + 0x60, 0);
            a5 = magic_free_580(m);                  /* $A3C6 bsr $8820 */
            m->ram[a5 & 0xFFFF] = 0x26;              /* $A3CA */
            ga_write16(m, a5 + 0x60, 0x800);
            ga_write32(m, a5 + 0x38, a0);
            m->ram[(a0 + 0x42) & 0xFFFF] = 4;        /* $A3D8 */
            return;
        }
        ga_ba4c(&d0, &d1, 0x100, 0x120, 0);          /* $A386..$A390 (d5 medido = 0) */
        ga_write32(m, a0 + 0x18, ga_read32(m, a0 + 0x18) + d0);   /* $A396 add.l */
        ga_write32(m, a0 + 0x1C, ga_read32(m, a0 + 0x1C) + d1);   /* $A39A */
        ga_write32(m, a0 + 0x0A, ((s32)d1 < 0) ? 0x35878u : 0x35890u);   /* $A39E..$A3AE */
        return;
    }
    case 0x04:                                       /* $A3E0: both heads rotate */
        magic_dragon_orbit(m, a0);                   /* $A3E0 bsr $A50C */
        if ((ga_read16(m, a0 + 0x60) & 0x7FF) == 0)  /* $A3E4..$A3EC */
            ga_sound_sfx(m, 0x9F);
        if (ga_read16(m, a0 + 0x60) == 0x8400) {     /* $A3F4 */
            m->ram[(a0 + 2) & 0xFFFF] |= 0x80;       /* $A3FC */
            m->ram[(a0 + 0x42) & 0xFFFF] = 8;
            ga_write16(m, a0 + 0x62, 0x70);
            ga_write16(m, a0 + 0x64, 0xC0);
            ga_sound_sfx(m, 0x9E);                   /* $A414/$A416 */
        }
        return;
    case 0x08:                                       /* $A41C: scans the scene */
        ga_object_orbit(m, a0, -8);                  /* $A41C/$A41E */
        magic_8e30(m, a0, 0xB0, 0xB0);               /* $A422..$A42A */
        if (ga_read16(m, a0 + 0x60) == 0x8000)       /* $A42E */
            magic_finale_restore(m, a0);             /* $A434 beq $8B7A */
        return;
    default:
        return;
    }
}

/* $A1F8: every 5 frames it releases a fireball type $24 at $D580+
 * (+$40 = how many left, from 5 to 1; +$3C from table $A24A[+$40]). */
static void magic_tyris23_spawn(GaMachine *m, u32 a0) {
    u8 n = m->ram[(a0 + 0x40) & 0xFFFF];
    u32 a5;
    if (n == 0)                                      /* $A1F8 tst.b / beq */
        return;
    if (m->ram[(a0 + 0x16) & 0xFFFF]-- != 0)         /* $A1FE subq.b / bcc */
        return;
    m->ram[(a0 + 0x16) & 0xFFFF] = 4;                /* $A204 */
    a5 = magic_free_580(m);                          /* $A21A bsr $8820 */
    m->ram[(a5 + 1) & 0xFFFF] = n;                   /* $A21E */
    ga_write32(m, a5 + 0x38, a5);                    /* $A22A */
    m->ram[a5 & 0xFFFF] = 0x24;                      /* $A22E */
    ga_write16(m, a5 + 0x3C, ga_read16(m, 0xA24Au + (u32)n * 2u));   /* $A20A..$A232 */
    ga_stage_ground_snap(m, a5, 0x60, 0x10, 0x180);  /* $A236..$A23E bsr $84A8 */
    m->ram[(a0 + 0x40) & 0xFFFF] = (u8)(n - 1);      /* $A246 */
}

/* $A184 (type $23): Tyris magic (high levels) — 180 frames, releases 5
 * fireballs $24 and restores everything at the end ($8B7A). */
static void magic_tyris23(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $A184 bset / beq $A1A0 */
        m->ram[a0 & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x12, 0x00B4);            /* $A1A0 */
        m->ram[(a0 + 2) & 0xFFFF] |= 0x80;           /* $A1A6 */
        m->ram[(a0 + 0x40) & 0xFFFF] = 5;            /* $A1AC */
        ga_write16(m, 0xFFC218, 0);                  /* $A1B6 */
        ga_write16(m, 0xFFC21A, 0);                  /* $A1BA */
        ga_vdp_fill(m, 0x40000003u, 0x2000, 0);      /* $A1BE jsr $2B42 */
        ga_vdp_ctrl(m, 0x6760);                      /* $A1CA */
        ga_vdp_ctrl(m, 0x0000);
        magic_nemesis_to_vdp(m, 0x353BAu);           /* $A1D4 jsr $2E60 */
        {
            u32 pos = 0x353AEu;                      /* $A1DA/$A1E0 jsr $2D6E */
            ga_queue_cram(m, &pos);
        }
        m->ram[(a0 + 0x16) & 0xFFFF] = 4;            /* $A1EA */
        ga_sound_sfx(m, 0x9E);                       /* $A1F0/$A1F2 */
        return;
    }
    {
        u16 t = (u16)(ga_read16(m, a0 + 0x12) - 1);  /* $A18A */
        ga_write16(m, a0 + 0x12, t);
        if (t == 0) {
            magic_finale_restore(m, a0);             /* $A18E beq $8B7A */
            return;
        }
    }
    magic_tyris23_spawn(m, a0);                      /* $A192 bsr $A1F8 */
    magic_flicker(m, a0);                            /* $A196 bsr $8C46 */
    magic_cram_anim(m, 0);                           /* $A19A bsr $8CF4 */
}

/* $A256 (type $24): fireball magic spell $23 — runs on the ground toward the
 * target depth (+$3C), climbs stairs and disappears when leaving the screen. The
 * entire body ends at $CA0A (pea at $A260), including the init. */
static void magic_fireball24(GaMachine *m, u32 a0) {
    u16 d7 = 0;
    int c;
    if (ga_read16(m, a0 + 0x1C) >= 0x01E0) {         /* $A256 bcc $B41C */
        ga_object_kill(m, a0);
        return;
    }
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $A26C bset / beq $A31E */
        m->ram[a0 & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x08, 0x013B);            /* $A31E */
        m->ram[(a0 + 0x17) & 0xFFFF] = 0xC0;
        m->ram[(a0 + 0x15) & 0xFFFF] = 2;
        m->ram[(a0 + 0x16) & 0xFFFF] = 1;
        enemy_ca0a(m, a0);                           /* rts → $CA0A (pea) */
        return;
    }
    (void)anim_ptr_advance(m, a0, 0x35302u);         /* $A274 bsr $B462 */
    {
        u16 x = ga_read16(m, a0 + 0x1C), d0;
        s16 d1 = 4, d2 = 4;
        ga_write16(m, a0 + 0x1C, (u16)(x + 0x30));   /* $A27C */
        d0 = ga_stage_84fa(m, a0);                   /* $A282 bsr $84FA */
        ga_write16(m, a0 + 0x1C, x);                 /* $A286 */
        d0 = (u16)(d0 + ga_read16(m, a0 + 0x3C));    /* $A28A */
        if (d0 == ga_read16(m, a0 + 0x20)) {         /* $A292 beq $A2AA */
            ga_write32(m, a0 + 0x30, 0);
        } else {
            if (d0 < ga_read16(m, a0 + 0x20)) {      /* $A298 bcc */
                d1 = -4; d2 = -4;                    /* $A29A/$A29C neg */
            }
            ga_write16(m, a0 + 0x30, (u16)d1);       /* $A29E */
            (void)ga_stage_bfbc_d7(m, a0, d2, 0x30, &d7);   /* $A2A2/$A2A4 */
            if (d7 != ga_read16(m, a0 + 0x24))       /* $A2A8 beq $A2AE */
                ga_write32(m, a0 + 0x30, 0);         /* $A2AA */
        }
    }
    ga_write32(m, a0 + 0x34, 0);                     /* $A2AE */
    ga_write16(m, a0 + 0x2C, 4);                     /* $A2B2 */
    c = ga_stage_bfbc_d7(m, a0, 0, 0x1C, &d7);       /* $A2B8..$A2BC */
    if (d7 == ga_read16(m, a0 + 0x24)) {             /* $A2C0 beq $A2EC */
    } else if (c) {                                  /* $A2C2 bcc $A2EE (here: C=1) */
        if (d7 == 0x7E00)                            /* $A2C4 */
            ga_write16(m, a0 + 0x30, 4);             /* $A2DC */
        else if (d7 == 0x8100)                       /* $A2CA */
            ga_write16(m, a0 + 0x30, 0xFFFA);        /* $A2E4 */
        else {
            ga_write32(m, a0 + 0x2C, 0);             /* $A2D0 */
            ga_write16(m, a0 + 0x34, 0xFFFC);        /* $A2D4 */
        }
    } else {
        int sai = 1;
        if (d7 == 0x8200) {                          /* $A2EE */
            (void)ga_stage_bfbc_d7(m, a0, 0, 0x50, &d7);   /* $A2F4..$A2F8 */
            sai = (d7 == 0x8200);                    /* $A2FC beq $A306 */
        }
        if (sai) {
            ga_write16(m, a0 + 0x34, 4);             /* $A306 */
            ga_write16(m, a0 + 0x2C, 1);             /* $A30C */
            if (ga_read16(m, a0 + 0x18) >= 0x01C0)   /* $A312 bcc $B41C */
                ga_object_kill(m, a0);
        }
    }
    enemy_ca0a(m, a0);                               /* rts → $CA0A (pea $A260) */
}

/* $9E10: finalizador da Tyris (onda de tipo $21 e CRAM $3878A). */
static void magic_tyris_finale(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $9E10 */
        m->ram[a0 & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x12, 0x0168);            /* $9E3A */
        m->ram[(a0 + 2) & 0xFFFF] |= 0x80;           /* $9E40 */
        m->ram[(a0 + 0x40) & 0xFFFF] = 0x0A;         /* $9E46 */
        ga_write16(m, 0xFFC218, 0);                  /* $9E50 */
        ga_write16(m, 0xFFC21A, 0);
        ga_vdp_fill(m, 0x40000003u, 0x2000, 0);      /* $9E58 bsr $2B42 */
        ga_vdp_ctrl(m, 0x6760);                      /* $9E64 */
        ga_vdp_ctrl(m, 0x0000);
        magic_nemesis_to_vdp(m, 0x3507Au);           /* $9E6E */
        {
            u32 pos = 0x3506Eu;                      /* $9E74 */
            ga_queue_cram(m, &pos);
        }
        m->ram[(a0 + 0x16) & 0xFFFF] = 4;            /* $9E84 */
        ga_sound_sfx(m, 0x9D);                       /* $9E8A */
        return;
    }
    {
        u16 t = (u16)(ga_read16(m, a0 + 0x12) - 1);  /* $9E16 */
        ga_write16(m, a0 + 0x12, t);
        if (t == 0) {
            magic_finale_restore(m, a0);             /* $9E1A */
            return;
        }
    }
    magic_tyris_cram(m, a0);                         /* $9E1E */
    magic_flicker(m, a0);                            /* $9E22 */
    magic_cram_anim(m, 0);                           /* $9E26 */
    magic_tyris_spawn(m, a0);                        /* $9E2A */
    if (m->ram[(a0 + 0x45) & 0xFFFF] == 0x09)        /* $9E2E */
        magic_tyris_wave2(m, a0);                    /* $9F30 */
}

/* ------------------------------------------------------------------ */
/* Efeitos visuais da magia (tipos $10/$11/$14/$15/$16/$19/$1A/$1B/     */
/* $21/$22) — handlers faithful to the $B76C table.                          */
/* ------------------------------------------------------------------ */

/* $9954: converts the "old" address ((Y&$1F8)<<4 + (X&$1F8)>>2 + $C000)
 * to the VRAM write command (CD=VRAM, A13-0 in the 1st word). */
static u32 magic_vram_cmd(u16 v) {
    u16 d6 = (u16)(v & 0xC000);
    u32 d7 = v & 0x3FFFu;
    d6 = (u16)((d6 << 2) | (d6 >> 14));
    d7 |= 0x4000u;
    d7 <<= 16;
    d7 |= d6;
    return d7;
}

/* $9530 (type $10): animated effect that lives while magic is running and dies
 * when the animation closes the cycle (d7 = $FF of $B4A2). */
static void magic_effect10(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $954C init */
        m->ram[a0 & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x15, 6);
        ga_write8(m, a0 + 0x16, 6);
        ga_write32(m, a0 + 0x0E, 0x35F28u);          /* animation table */
        ga_write16(m, a0 + 0x7C, 8);                 /* espelho da tabela  */
        ga_write16(m, a0 + 0x20, 0x00C0);            /* profundidade       */
        ga_write8(m, a0 + 0x17, 0xC0);
        anim_tbl_reset(m, a0, 1);                    /* $9574 bra $B4E8    */
        return;
    }
    if (!(m->ram[0xC104] & 0x08)) {                  /* $9536: magia acabou */
        ga_object_kill(m, a0);
        return;
    }
    if (anim_tbl_advance(m, a0, 1) != 0)             /* $9540 bsr $B4A2 */
        ga_object_kill(m, a0);                       /* $9546 */
}

/* $9648: raises the "curtain" of type $11 — every frame consumes one byte from
 * the $95F6 table (0/$04/$08/$0C = art from the $9638 table, $10 = clear) and
 * draws 16 lines of 9 words in the 4 $95E6 commands. Returns carry = 1
 * when the table ends ($FF). */
static int magic_effect11_rows(GaMachine *m, u32 a0) {
    static const u32 cmds[4] = { 0x43020003u, 0x44140003u,
                                 0x43260003u, 0x44380003u };
    u8 c = (u8)(m->ram[(a0 + 0x16) & 0xFFFF] - 1);
    m->ram[(a0 + 0x16) & 0xFFFF] = c;
    if (c != 0xFF)   /* bcc: no loan */                                 /* $964C: bcc $9694 */
        return 0;
    m->ram[(a0 + 0x16) & 0xFFFF] = 1;                /* $9650 */
    {
        u16 idx = m->ram[(a0 + 0x15) & 0xFFFF];
        u8 d0;
        int i;
        m->ram[(a0 + 0x15) & 0xFFFF] = (u8)(idx + 1);   /* $965C */
        d0 = m->rom[0x95F6u + idx];                  /* $9660 */
        if (d0 == 0xFF) {                            /* $9668 -> $96AC */
            m->ram[(a0 + 0x15) & 0xFFFF] = 0;
            return 1;                                /* carry */
        }
        for (i = 0; i < 4; i++) {
            if (d0 == 0x10)
                magic_vram_fill_rows(m, cmds[i], 8, 15);        /* $9696 */
            else
                ga_row_copy_words(m, cmds[i],
                                  m->rom + ga_read32(m, 0x9638u + d0),
                                  9, 16);                       /* $9686 */
        }
    }
    return 0;
}

/* $9578 (type $11): art curtain that rises using 4 VRAM commands and, at the end of the table, calls the restore $8B7A. */
static void magic_effect11(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $958E init */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->ram[(a0 + 2) & 0xFFFF] |= 0x80;           /* $9590 */
        ga_write16(m, a0 + 0x72, 0x0100);            /* $9596 */
        ga_write16(m, a0 + 0x1C, 0x0120);            /* $959C */
        ga_write16(m, a0 + 0x18, 0x0160);            /* $95A2 */
        ga_write16(m, a0 + 0x68, ga_read16(m, 0xFFC21C));    /* $95A8 */
        ga_write16(m, 0xFFC218, 0);                  /* $95AE */
        ga_write16(m, 0xFFC21A, 0);                  /* $95B2 */
        ga_vdp_fill(m, 0x40000003u, 0x2000, 0);      /* $95B6 bsr $2B42 */
        ga_vdp_ctrl(m, 0x6800);                      /* $95C2 VRAM $2800 */
        ga_vdp_ctrl(m, 0x0000);
        magic_nemesis_to_vdp(m, 0x34E76u);           /* $95CC jsr $2E60 */
        {
            u32 pos = 0x34E6Au;                      /* $95D2 */
            ga_queue_cram(m, &pos);
        }
        ga_sound_sfx(m, 0x9E);                       /* $95E0/$95E2 */
        return;
    }
    if (magic_effect11_rows(m, a0)) {                /* $957E: bcs */
        magic_finale_restore(m, a0);                 /* $9582 -> $8B7A */
        return;
    }
    magic_cram_anim(m, 0);                           /* $9586 bsr $8CF4 */
    magic_flicker(m, a0);                            /* $958A bra $8C46 */
}

/* $97B0 (type $14): like the terminator $13, but with the sprite table
 * $98B2 (d1 = 7, d2 = 5) and the same timer $E0. */
static void magic_effect14(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $97E6 init */
        m->ram[a0 & 0xFFFF] |= 0x80;
        magic_ax_init(m, a0);                        /* $9720 */
        ga_sound_sfx(m, 0xA2);                       /* $97EA/$97EC */
        return;
    }
    {
        u16 t = (u16)(ga_read16(m, a0 + 0x72) - 1);  /* $97B6 */
        ga_write16(m, a0 + 0x72, t);
        if (t == 0) {
            m->ram[(a0 + 2) & 0xFFFF] |= 0x20;       /* $97BC */
            magic_finale_restore(m, a0);             /* $97C2 bra $8B7A */
            return;
        }
    }
    magic_spawn_sprites(m, a0, 0x98B2u, 7, 5);       /* $97C6-$97D0 */
    magic_flip_shift(m, a0);                         /* $97D4 bsr $96B6 */
    if (m->ram[(a0 + 1) & 0xFFFF] == 0)              /* $97D8 tst.b +$1 */
        magic_cram_anim(m, 0);                       /* $97DE bsr $8CF4 */
    magic_flicker(m, a0);                            /* $97E2 bra $8C46 */
}

/* $9914: common init for types $15/$16 — calculates the VRAM command for the block
 * ((Y&$1F8)<<4 + (X&$1F8)>>2) and stores it in +$6C. Bit7 of (a0) is only set
 * after the wait on +$63. */
static void magic_effect1516_init(GaMachine *m, u32 a0) {
    m->ram[(a0 + 2) & 0xFFFF] |= 0x80;               /* $9914 */
    {
        u8 c = (u8)(m->ram[(a0 + 0x63) & 0xFFFF] - 1);
        m->ram[(a0 + 0x63) & 0xFFFF] = c;
        if (c != 0xFF)   /* bcc: no loan */                             /* $991E: bcc $9952 */
            return;
    }
    m->ram[a0 & 0xFFFF] |= 0x80;                     /* $9922 */
    {
        u16 d7 = (u16)((u16)(ga_read16(m, a0 + 0x18) & 0x01F8) << 4);
        u16 d6 = (u16)((u16)(ga_read16(m, a0 + 0x1C) & 0x01F8) >> 2);
        d7 = (u16)(d7 + d6 + 0xC000);                /* $993C */
        ga_write32(m, a0 + 0x6C, magic_vram_cmd(d7));/* $9940/$9944 */
        m->ram[(a0 + 0x15) & 0xFFFF] = 4;            /* $9948 */
        m->ram[(a0 + 0x16) & 0xFFFF] = 0;            /* $994E */
    }
}

/* $98E2 (type $15): animated background art in the +$6C block; when the
 * animation returns to frame 0, clear the block with the SAME size as $94EA
 * (d5/d6) and die. */
static void magic_effect15(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $98E2 */
        magic_effect1516_init(m, a0);
        return;
    }
    if (!(m->ram[0xC104] & 0x08)) {                  /* $98E8 */
        ga_object_kill(m, a0);
        return;
    }
    {
        u8 d5 = 0, d6 = 0;
        magic_art_anim(m, a0, 0x32918u, ga_read32(m, a0 + 0x6C), &d5, &d6);
        if (m->ram[(a0 + 0x14) & 0xFFFF] != 0)       /* $9900 tst.b +$14 */
            return;
        magic_vram_fill_rows(m, ga_read32(m, a0 + 0x6C), d6, d5);  /* $990A */
        ga_object_kill(m, a0);                       /* $990E */
    }
}

/* $996C (type $16): like $15 but with the $3292C table and the magic check direction inverted when $C105 bit7 (2 players). */
static void magic_effect16(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $996C */
        magic_effect1516_init(m, a0);
        return;
    }
    if (m->ram[0xC105] & 0x80) {                     /* $9972 */
        if (m->ram[0xC104] & 0x08) {                 /* $997A */
            ga_object_kill(m, a0);
            return;
        }
    } else if (!(m->ram[0xC104] & 0x08)) {           /* $9986 */
        ga_object_kill(m, a0);
        return;
    }
    {
        u8 d5 = 0, d6 = 0;
        magic_art_anim(m, a0, 0x3292Cu, ga_read32(m, a0 + 0x6C), &d5, &d6);
        if (m->ram[(a0 + 0x14) & 0xFFFF] != 0)       /* $999E */
            return;
        magic_vram_fill_rows(m, ga_read32(m, a0 + 0x6C), d6, d5);  /* $99A8 */
        ga_object_kill(m, a0);                       /* $99AC */
    }
}

/* $9D3A: init of the $19 type projectile — samples the floor ($BFD6 with d2=0,
 * d3=$F8), selects the sprite based on the sign of velocity +$2C and publishes the 1st
 * frame ($B472). */
static void magic_effect19_init(GaMachine *m, u32 a0) {
    u16 d7 = ga_stage_bfd6(m, a0, 0, -8, NULL, NULL, NULL);
    u32 a1 = (m->ram[(a0 + 0x2C) & 0xFFFF] & 0x80) ? 0x37226u : 0x37210u;

    ga_write16(m, a0 + 0x40, d7);                    /* $9D42 */
    ga_write8(m, a0 + 0x17, 0xC0);                   /* $9D46 */
    ga_write16(m, a0 + 0x08, 0x013B);                /* $9D4C */
    m->ram[(a0 + 0x15) & 0xFFFF] = 5;                /* $9D52 */
    m->ram[(a0 + 0x16) & 0xFFFF] = 1;                /* $9D58 */
    (void)anim_script_body(m, a0, a1);               /* $9D72 bra $B472 */
}

/* $9CB6 (type $19): Gilius magic projectile — moves in depth/X,
 * dies at edges and at block $7E00/$8200, and rises/falls with the floor. */
static void magic_effect19(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $9CBA */
        m->ram[a0 & 0xFFFF] |= 0x80;
        magic_effect19_init(m, a0);
        return;
    }
    {
        u32 a1 = (m->ram[(a0 + 0x2C) & 0xFFFF] & 0x80) ? 0x37226u : 0x37210u;
        (void)anim_ptr_advance(m, a0, a1);           /* $9CD0 bsr $B462 */
    }
    {
        u32 d0 = ga_read32(m, a0 + 0x30);            /* $9CD4 */
        ga_write32(m, a0 + 0x20, ga_read32(m, a0 + 0x20) + d0);
        ga_write32(m, a0 + 0x18, ga_read32(m, a0 + 0x18) + d0);
    }
    if (ga_read16(m, a0 + 0x18) < 0x0040 ||           /* $9CE0/$9CEA */
        ga_read16(m, a0 + 0x18) >= 0x01C0) {
        ga_object_kill(m, a0);
        return;
    }
    {
        u32 d0 = ga_read32(m, a0 + 0x2C);            /* $9CF4 */
        ga_write32(m, a0 + 0x1C, ga_read32(m, a0 + 0x1C) + d0);
    }
    if (ga_read16(m, a0 + 0x1C) < 0x0040 ||           /* $9CFC/$9D06 */
        ga_read16(m, a0 + 0x1C) >= 0x01E0) {
        ga_object_kill(m, a0);
        return;
    }
    {
        u16 d7 = 0;
        u16 d6;
        if (ga_stage_bfbc_d7(m, a0, 0, 0, &d7))       /* $9D14 bsr $BFBC */
            return;                                   /* (carry unused) */
        if (d7 == 0x8200 || d7 == 0x7E00) {           /* $9D1A/$9D22 */
            ga_object_kill(m, a0);
            return;
        }
        d6 = (u16)(d7 - ga_read16(m, a0 + 0x40));     /* $9D2A */
        if (d6 != 0) {
            ga_write16(m, a0 + 0x18,
                       (u16)(ga_read16(m, a0 + 0x18) + d6));
            ga_write16(m, a0 + 0x40, d7);             /* $9D34 */
        }
    }
}

/* $9AAA: init of Gilius background effects (types $1A/$1B) — copies the
 * parent position, converts the two anchors ((Y,X) and (Y-$48,X-$18)) into
 * VRAM commands (+$50/+$5C) and stores the table offset (+$54) and the
 * initial frame (+$58). */
static void magic_effect1A_init(GaMachine *m, u32 a0) {
    u32 a1 = ga_read32(m, a0 + 0x38);                /* $9AAA: pai */
    u16 d7, d1 = 0, d2 = 0;

    ga_write16(m, a0 + 0x18, ga_read16(m, a1 + 0x18));   /* $9AAE */
    ga_write16(m, a0 + 0x1C, ga_read16(m, a1 + 0x1C));   /* $9AB4 */
    d7 = (u16)(ga_read16(m, a0 + 0x18) - 0x128);     /* $9AC2 */
    if ((s16)d7 < 0) {                               /* $9AC6: bcc */
        d1 = (u16)(-(s16)d7);                        /* $9ACA */
        d1 = (u16)(d1 & 0x01F8);                     /* $9ACC */
        d7 = 0;
        d2 = (u16)(d1 >> 3);                         /* $9AD4 */
    }
    m->ram[(a0 + 0x58) & 0xFFFF] = (u8)d2;           /* $9AD6 */
    ga_write16(m, a0 + 0x54, d1);                    /* $9AE2 */
    {
        u16 d0 = (u16)(ga_read16(m, a0 + 0x1C) - 0x10);
        ga_write32(m, a0 + 0x50,
                   magic_vram_cmd((u16)((u16)((d7 & 0x01F8) << 4) +
                                        (u16)((d0 & 0x01F8) >> 2) +
                                        0xC000)));   /* $9AEE/$9AF2 */
    }
    {
        u16 y = (u16)(ga_read16(m, a0 + 0x18) - 0x48);
        u16 d0 = (u16)(ga_read16(m, a0 + 0x1C) - 0x18);
        ga_write32(m, a0 + 0x5C,
                   magic_vram_cmd((u16)((u16)((y & 0x01F8) << 4) +
                                        (u16)((d0 & 0x01F8) >> 2) +
                                        0xC000)));   /* $9B02/$9B0A */
    }
}

/* $9D76 (tipo $1A): cortina de arte do Gilius 1 (callback no-op). */
static void magic_effect1A(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $9DA0 bra $9AAA */
        m->ram[a0 & 0xFFFF] |= 0x80;
        magic_effect1A_init(m, a0);
        return;
    }
    if (!(m->ram[0xC104] & 0x08)) {                  /* $9D7C */
        ga_object_kill(m, a0);
        return;
    }
    if (m->ram[(a0 + 2) & 0xFFFF] & 0x10) {          /* $9D86 */
        magic_gilius_anim_alt(m, a0);                /* $9D9A bsr $9B64 */
        return;
    }
    magic_gilius_anim(m, a0, 0x1B, 2);               /* $9D96 bra $9B26 */
}

/* $9DA6 (type $1B): Gilius 4 art curtain in two phases — the first
 * until line $25 (callback $9DE4 reconfigures the object), the second with
 * art $371EA. */
static void magic_effect1B(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $9DE0 bra $9AAA */
        m->ram[a0 & 0xFFFF] |= 0x80;
        magic_effect1A_init(m, a0);
        return;
    }
    if (!(m->ram[0xC104] & 0x08)) {                  /* $9DAC */
        ga_object_kill(m, a0);
        return;
    }
    if (m->ram[(a0 + 2) & 0xFFFF] & 0x10) {          /* $9DB6 */
        magic_cram_anim(m, 1);                       /* $9DCA bsr $8CFC */
        magic_flicker(m, a0);                        /* $9DCE bsr $8C46 */
        magic_gilius_anim_alt25(m, a0);              /* $9DD2 bsr $9BB2 */
        (void)anim_ptr_advance(m, a0, 0x371EAu);     /* $9DDC bra $B462 */
        return;
    }
    magic_gilius_anim(m, a0, 0x25, 3);               /* $9DC6 bra $9B26 */
}

/* $9FCC (type $21): Tyris shockwave — orbits until the target angle,
 * grows, and on impact ($D502 bit6) jumps to the table parameters
 * $A0E2[+$40]; dies when the magic ends. */
static void magic_effect21(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $A12A init */
        m->ram[a0 & 0xFFFF] |= 0x80;
        ga_write32(m, a0 + 0x0E, 0x34FD8u);          /* $A12A */
        m->ram[(a0 + 0x15) & 0xFFFF] = 2;            /* $A132 */
        ga_write8(m, a0 + 0x17, 0xC0);               /* $A138 */
        ga_write16(m, a0 + 0x08, 0x013B);            /* $A13E */
        ga_write16(m, a0 + 0x12, 4);                 /* $A146 */
        anim_tbl_reset(m, a0, 0);                    /* $A14C bra $B490 */
        return;
    }
    u8 estado = m->ram[(a0 + 0x42) & 0xFFFF];
    switch (m->ram[(a0 + 0x42) & 0xFFFF]) {
    case 0x00:                                       /* $9FEE */
        {
            u16 target = (m->ram[(a0 + 0x6E) & 0xFFFF] & 0x80) ? 0x0400
                                                               : 0x0C00;
            if ((u16)(ga_read16(m, a0 + 0x60) & 0x0FFF) == target) {
                ga_write16(m, a0 + 0x62, 0);         /* $A012 */
                ga_write16(m, a0 + 0x64, 0);
                ga_write16(m, a0 + 0x66, 0x0090);
                ga_write16(m, a0 + 0x68, 0x0120);
                ga_write8(m, a0 + 0x42, 4);
                ga_write16(m, a0 + 0x6E, 0x0080);
            }
        }
        break;
    case 0x04:                                       /* $A062 */
        {
            u8 c0 = m->ram[(a0 + 0x70) & 0xFFFF];
            m->ram[(a0 + 0x70) & 0xFFFF] = (u8)(c0 - 1);   /* $A068 subq.b */
            if (c0 == 0) {                           /* $A06C bcs: loan */
                m->ram[(a0 + 0x70) & 0xFFFF] = 4;    /* $A070 */
                if (ga_read16(m, a0 + 0x66) != 0x00C0) {
                    ga_write16(m, a0 + 0x66,
                               (u16)(ga_read16(m, a0 + 0x66) + 2));
                    ga_write16(m, a0 + 0x64,
                               (u16)(ga_read16(m, a0 + 0x64) + 3));
                    ga_write16(m, a0 + 0x62,
                               (u16)(ga_read16(m, a0 + 0x62) + 2));
                } else {
                    ga_write8(m, a0 + 0x42, 8);      /* $A08C */
                    m->ram[0xD545]++;                /* $A092 */
                }
            }
        }
        break;
    case 0x08:                                       /* $A098 */
        if (m->ram[0xD502] & 0x40) {                 /* $A09E */
            u32 a1 = 0xA0E2u +
                     ((u32)m->ram[(a0 + 0x40) & 0xFFFF] << 3);
            ga_write16(m, a0 + 0x62, ga_read16(m, a1));      /* $A0B2 */
            ga_write16(m, a0 + 0x64, ga_read16(m, a1 + 2));
            ga_write16(m, a0 + 0x66, ga_read16(m, a1 + 4));
            ga_write16(m, a0 + 0x68, ga_read16(m, a1 + 6));
            ga_write16(m, a0 + 0x6E, 0x0040);        /* $A0C2 */
            ga_write8(m, a0 + 0x42, 0x0C);           /* $A0C8 */
        }
        break;
    default:                                         /* $A0D0 (estado $0C) */
        if (!(m->ram[0xC104] & 0x08))                /* $A0D6 beq $B41C */
            ga_object_kill(m, a0);                   /* the rts from $B41C returns to $A034 (pea): */
        break;                                       /* the continuation runs on the zeroed object */
    }
    /* continuation $A034/$A04E: animation index by angle (only in states
     * 4/8/C, which stack $A034; state 0 stacks $A04E), orbit,
     * depth = Y and animation. */
    if (estado != 0x00) {
        u16 ang = (u16)((u16)(ga_read16(m, a0 + 0x60) + 0x400) & 0x0FFF);
        ga_write16(m, a0 + 0x12, (ang < 0x800) ? 0 : 4);     /* $A034 */
    }
    ga_object_orbit(m, a0, (s16)ga_read16(m, a0 + 0x6E));    /* $A04E */
    ga_write16(m, a0 + 0x20, ga_read16(m, a0 + 0x18));       /* $A056 */
    (void)anim_tbl_advance(m, a0, 0);                        /* $A05E */
}

/* $A150 (type $22): simple animated effect (art $34FF4) that dies along
 * with the magic. */
static void magic_effect22(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $A16A init */
        m->ram[a0 & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x17, 0xC0);               /* $A16A */
        ga_write16(m, a0 + 0x08, 0x013B);
        m->ram[(a0 + 0x15) & 0xFFFF] = 3;
        m->ram[(a0 + 0x16) & 0xFFFF] = 1;
        return;
    }
    if (!(m->ram[0xC104] & 0x08)) {                  /* $A15C */
        ga_object_kill(m, a0);
        return;
    }
    (void)anim_ptr_advance(m, a0, 0x34FF4u);         /* $A166 bra $B462 */
}

/* $8EB6: objeto tipo $0A — orbita o jogador, conta em $C130 e solta o
 * finalizador (tipo em $C12E) em $D500. */
static void obj_type0A(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {             /* $8EB6 */
        m->ram[a0 & 0xFFFF] |= 0x80;
        ga_write32(m, a0 + 0x0A, 0x173CAu);          /* $8F12 */
        ga_object_orbit(m, a0, 0);                   /* $8F1C */
        return;
    }
    ga_object_orbit(m, a0, (s16)ga_read16(m, a0 + 0x6E));   /* $8EBC */
    {
        u16 ang = ga_read16(m, a0 + 0x60);
        if (ang == 0x0900 || ang == 0x0700) {        /* $8EC6/$8ECE */
            ga_write32(m, a0 + 0x0A, 0x173D2u);      /* $8EE0 */
            return;
        }
        if (ang != 0x0800)                           /* $8ED6 */
            return;
    }
    m->ram[0xC130]--;                                /* $8EEA */
    if (m->ram[0xC130] != 0) {                       /* $8EEE */
            ga_object_kill(m, a0);                       /* $8F0C */
        return;
    }
    m->ram[0xD500] = m->ram[0xC12E];                 /* $8EF0: tipo do finalizador */
    m->ram[0xD501] = 0;                              /* $8EF6 */
    m->ram[0xC105] &= (u8)~0x80;                     /* $8EFA */
    ga_write32(m, 0xFFD538, ga_read32(m, a0 + 0x38));   /* $8F00 */
    ga_sound_sfx(m, 0xAE);                           /* $8F06 */
    ga_object_kill(m, a0);                           /* $8F0C */
}

/* $79E6-$7AAA: fires the magic — chooses the character table in $79D4 and
 * releases `magic` objects of type $0A orbiting the player (2 in 2, in the two
 * parities of the index). The $C130 stores the number of objects and the $C12E the
 * finalizer type. */
static void magic_spawn(GaMachine *m, u32 a0, u32 a2) {
    u32 a3 = a2 + 4;
    u8 mag = m->ram[a3 & 0xFFFF];
    u32 d0 = m->ram[(a2 + 7) & 0xFFFF];
    u16 d5;
    u32 a4;
    s16 d6;
    int i;

    ga_write32(m, 0xFFC204, 0);                      /* $79E6 */
    ga_write32(m, 0xFFC208, 0);
    ga_write32(m, 0xFFC23E, 0);
    ga_write32(m, 0xFFC242, 0);
    m->ram[0xC130] = mag;                            /* $79FA */
    d0 *= 6;
    d5 = magic_rom16(m, 0x79D4u + d0);               /* $7A08 */
    a4 = magic_rom32(m, 0x79D6u + d0);               /* $7A0E */
    d0 = mag;
    d0 <<= 1;
    a4 += d0;
    ga_write16(m, 0xFFC12E, magic_rom16(m, a4));     /* $7A1A */
    d6 = (s16)(ga_read16(m, a0 + 0x18) - 0x18);      /* $7A1E */
    if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)         /* $7A26 */
        d5 = (u16)-(s16)d5;
    d5 = (u16)(d5 + ga_read16(m, a0 + 0x1C));        /* $7A30 */
    d0 = mag;
    if (m->ram[0xC104] & 0x04) {                     /* $7A38: BEGINNER */
        u8 v = m->ram[a3 & 0xFFFF];
        if (v) {
            v = (u8)(v - 2);
            if (v & 0x80) v = 0;
            m->ram[a3 & 0xFFFF] = v;
        }
    } else {
        /* $7A40 from ORIGINAL: `clr.b (a3)` — in ARCADE the magic consumes the
         * entire bar. The project dump has a NOP at this point (patch of
         * "infinite magic": the bar started at 4 and never fell), so the
         * port continued without consuming and every cast exited at the max level. The
         * ROM original oracle (SMD) confirms: FE80 4 -> 0 on cast. */
        m->ram[a3 & 0xFFFF] = 0;
    }
    d0 &= 0x0F;                                      /* $7A4E */
    a4 = (d0 & 1) ? 0x7AAEu : 0x7AB2u;               /* $7A52 */
    d0--;                                            /* $7A64 */
    for (i = (int)d0; i >= 0; i--) {                 /* $7A66 */
        u32 a5 = magic_free_580(m);                  /* $8820 */
        u16 d1;
        s16 d2, d3;
        ga_write32(m, a5 + 0x38, a0);                /* $7A6A */
        m->ram[a5 & 0xFFFF] = 0x0A;                  /* $7A6E */
        ga_write16(m, a5 + 0x66, (u16)d6);           /* $7A72 */
        ga_write16(m, a5 + 0x20, 0x00E0);            /* $7A76 */
        ga_write16(m, a5 + 0x1C, d5);                /* $7A7C */
        d1 = magic_rom16(m, a4);                     /* $7A80 */
        d1 = (u16)(d1 + d5);
        ga_write16(m, a5 + 0x68, d1);                /* $7A84 */
        d3 = (s16)0xFFE0;                            /* $7A88: moveq #$E0 = -32 */
        d2 = (s16)magic_rom16(m, a4);                /* $7A8A */
        a4 += 2;
        if (d2 >= 0) {                               /* $7A8C */
            d2 = (s16)-d2;
            d3 = 0x0020;
        }
        ga_write16(m, a5 + 0x64, (u16)d2);           /* $7A92 */
        ga_write16(m, a5 + 0x62, 0x0060);            /* $7A96 */
        ga_write16(m, a5 + 0x60, magic_rom16(m, a4));/* $7A9C */
        a4 += 2;
        ga_write16(m, a5 + 0x6E, (u16)d3);           /* $7AA0 */
    }
}

/* $7598 (state $08): sprint — double-tap in direction. Accelerates until $40000,
 * animates index $18 and returns to state $00 when releasing/hitting. The B (edge)
 * sets +$41 bit0 and the $7646 (continuation of $72EE) goes to state $34
 * (sprint jump); C enters the flyer with impulse ($402). */
static void stage_player_run(GaMachine *m, u32 a0, u32 a6) {
    u8 edge = m->ram[(a6 + 1) & 0xFFFF];
    u8 d0;

    ga_write32(m, a0 + 0x28, 0);                 /* $7598 */
    ga_write32(m, a0 + 0x30, 0);
    if (edge & 0x10) {                           /* $75A8: B */
        m->ram[(a0 + 0x41) & 0xFFFF] |= 0x01;
    } else if (edge & 0x20) {                    /* $75B0: C -> impulso */
        ga_write32(m, a0 + 0x30, 0);
        ga_write32(m, a0 + 0x2C, 0);
        ga_write32(m, a0 + 0x56, 0xFFF90000u);
        ga_write16(m, a0 + 0x42, 0x0402);        /* estado 4 + +$43 = 2 */
        return;
    }
    if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)) {
        if (!(m->ram[a6 & 0xFFFF] & 0x08))       /* $75C8: direita */
            goto l_7614;
        stage_player_right_d1(m, a0, 0x00040000u);
        if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x10) /* $75DA: parede */
            goto l_7614;
    } else {
        if (!(m->ram[a6 & 0xFFFF] & 0x04))       /* $75E4: esquerda */
            goto l_7614;
        stage_player_left_d1(m, a0, 0xFFFC0000u);
        if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x20)
            goto l_7614;
    }
    d0 = 0x18;                                   /* $75FC */
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x04) {
        d0 = 0;
        d0 = stage_anim_index(m, a0, 0);
    }
    stage_anim_advance(m, a0, d0);
    stage_player_fall(m, a0);                    /* $7610 bra $72EE */
    goto l_7646;
l_7614:
    ga_write16(m, a0 + 0x42, 0);                 /* $7614: returns to state 0 */
    d0 = 0;
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x04)
        d0 = stage_anim_index(m, a0, 0);
    stage_anim_reset(m, a0, d0);                 /* $863E (the rts returns to $7646) */
l_7646:
    /* $7646: the `pea $7646` from $75BA makes ALL paths after it
     * (including the $7614 of stopping sprint) pass through here. */
    {
        u8 old = m->ram[(a0 + 0x41) & 0xFFFF];
        m->ram[(a0 + 0x41) & 0xFFFF] = (u8)(old & (u8)~0x01);   /* $7646 bclr #0 */
        if (!(old & 0x01))
            return;
        m->ram[(a0 + 0x41) & 0xFFFF] &= (u8)~0x02;              /* $764E */
        if (ga_read32(m, a0 + 0x2C) == 0)                       /* $7654 */
            return;
        ga_write16(m, a0 + 0x42, 0x3409);        /* $765A: estado $34 + anim 9 */
        m->ram[(a0 + 1) & 0xFFFF] = 0x04;        /* $7660 */
    }
}

/* $77C2 (state $34): sprint jump (B during sprint). Rises with
 * $FFFDE000, gravity $2000/$4000, moves with $40000 and lands at $7528. */
static void stage_player_run_jump(GaMachine *m, u32 a0) {
    u16 d7 = 0;
    int carry = 0;

    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {   /* $78B4: primeira vez */
        u16 d0;
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x54, ga_read16(m, a0 + 0x24));
        /* $78BA: `bset.b #1,$2(a0)` — the hit window stays open during
         * the entire sprint jump (this is what knocks down the enemy in the charge).
         * The port set bit0 and $BC5C never saw the attack box. */
        m->ram[(a0 + 2) & 0xFFFF] |= 0x02;
        if (ga_stage_bfbc(m, a0, 0,
                          (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)
                              ? (s16)0x000D : (s16)-0x000D))
            ga_write32(m, a0 + 0x2C, 0);
        ga_write32(m, a0 + 0x34, 0xFFFDE000u);
        d0 = 0x24;
        if (m->ram[(a0 + 3) & 0xFFFF] & 0x04) {
            u32 a3 = ga_read32(m, a0 + 0x3C);
            m->ram[(a3 + 0x49) & 0xFFFF] |= 0x08;
            d0 = 1;
            d0 = stage_anim_index(m, a0, 1);
        }
        stage_anim_reset(m, a0, d0);             /* $863E */
        return;
    }
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x80) {      /* $77CC bclr #7,$3 */
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x80;
        ga_write32(m, a0 + 0x2C, 0);
        m->ram[(a0 + 0x41) & 0xFFFF] |= 0x02;
        ga_sound_cmd6(m, 0x95);                  /* $77E0 bsr $34C8 */
    }
    {
        u32 d1 = 0x2000;
        u32 d0 = ga_read32(m, a0 + 0x34);
        if (!(d0 & 0x80000000u)) {               /* $77EE btst #$1f,d0 */
            d7 = ga_stage_bfd6(m, a0, 0, -8, NULL, NULL, &carry);
            if (carry || (s16)(d7 - ga_read16(m, a0 + 0x24)) < 0)
                goto l_787c;
            if (d0 < 0x00020000u)
                d1 = 0x4000;
            if (d0 >= 0x00080000u)
                d0 = 0x00080000u;                /* $781C */
            else
                d0 += d1;
        } else {
            d0 += d1;                            /* $7824 */
        }
        ga_write32(m, a0 + 0x34, d0);            /* $7826 */
    }
    if (ga_read16(m, a0 + 0x24) >= 0x8100u) {    /* $782A -> $7BD8 */
        stage_player_knockout(m, a0);                 /* $7BD8 */
    }
    {
        u32 d1 = 0;                              /* $7836 */
        if (!(m->ram[(a0 + 0x41) & 0xFFFF] & 0x02))
            d1 = 0x00040000u;
        if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) {
            stage_player_left_d1(m, a0, (u32)-(s32)d1);
            /* $7854/$786C: the run stop at edges follows xoff
             * (on console the values are $A0/$1A0). */
            if ((s16)ga_read16(m, a0 + 0x1C) <
                (s16)(0x00A0 - (u16)ga_wide_xoff(m))) {
                ga_write32(m, a0 + 0x2C, 0);
                m->ram[(a0 + 0x41) & 0xFFFF] |= 0x02;
            }
        } else {
            stage_player_right_d1(m, a0, d1);
            if ((s16)ga_read16(m, a0 + 0x1C) >=
                (s16)(0x01A0 + (u16)ga_wide_xoff(m)))
                m->ram[(a0 + 0x41) & 0xFFFF] |= 0x02;
        }
    }
    return;
l_787c:
    {
        u16 d4 = (u16)(d7 - ga_read16(m, a0 + 0x24));   /* $7528 */
        ga_write16(m, a0 + 0x18, (u16)(ga_read16(m, a0 + 0x18) + d4));
        ga_write16(m, a0 + 0x24, d7);
    }
    ga_write32(m, a0 + 0x34, 0);                 /* $7880 */
    m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;      /* $7884 bclr #1 (janela) */
    m->ram[(a0 + 0x48) & 0xFFFF] = 0x10;
    ga_write16(m, a0 + 0x42, 0);                 /* $788E clr.w $42 */
    {
        u16 d0 = 0;                              /* $7894 */
        if (m->ram[(a0 + 3) & 0xFFFF] & 0x04) {
            u32 a3 = ga_read32(m, a0 + 0x3C);
            m->ram[(a3 + 0x49) & 0xFFFF] &= (u8)~0x08;
            d0 = stage_anim_index(m, a0, 0);
        }
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;        /* $85FE */
        m->ram[(a0 + 0x16) & 0xFFFF] = 1;
        (void)stage_anim_step(m, a0, d0);
    }
}

/* $7532: air control — without left/right vx is zero; with direction, moves
 * $1000 per frame until +/--$18000 (zeroes if hit a wall: +$44 bit5/bit4)
 * and enters the movement body ($71BA/$723E) with d1 = the speed. */
static void stage_player_air_control(GaMachine *m, u32 a0, u32 a6) {
    u8 pad = m->ram[a6 & 0xFFFF];
    u32 d1;
    if (!(pad & 0x0C))                                  /* $7532..$7538 */
        ga_write32(m, a0 + 0x2C, 0);                    /* $753A */
    d1 = ga_read32(m, a0 + 0x2C);                       /* $753E */
    if (pad & 0x04) {                                   /* $7542: esquerda */
        if (d1 != 0xFFFE8000u) {                        /* $7550 */
            if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x20)    /* $7558: parede */
                ga_write32(m, a0 + 0x2C, 0);            /* $7560 */
            else {
                d1 -= 0x1000;                           /* $7566 */
                ga_write32(m, a0 + 0x2C, d1);           /* $756C */
            }
        }
        stage_player_left_d1(m, a0, d1);                /* $7570 bra $71BA */
        return;
    }
    if (pad & 0x08) {                                   /* $7548: direita */
        if (d1 != 0x00018000u) {                        /* $7574 */
            if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x10)    /* $757C: parede */
                ga_write32(m, a0 + 0x2C, 0);            /* $7584 */
            else {
                d1 += 0x1000;                           /* $758A */
                ga_write32(m, a0 + 0x2C, d1);           /* $7590 */
            }
        }
        stage_player_right_d1(m, a0, d1);               /* $7594 bra $723E */
    }
}

/* $7458: jump physics. With +$2 bit6 (on ground / landed) counts +$48 and
 * returns 1 (carry) when done; otherwise: falling, tests the landing ($C028);
 * then air control ($7532), the knockout ($7BD8, which does NOT interrupt), the
 * "in air" (+$2 bit4) and gravity (+$4000, ceiling $80000). */
static int stage_player_jump_phys(GaMachine *m, u32 a0, u32 a6) {
    if (m->ram[(a0 + 2) & 0xFFFF] & 0x40) {             /* $7458 btst #6 / beq */
        if (--m->ram[(a0 + 0x48) & 0xFFFF] != 0)        /* $7460 subq.b / bne $7486 */
            return 0;
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x40;         /* $7466 */
        ga_write32(m, a0 + 0x34, ga_read32(m, a0 + 0x56));   /* $746C */
        ga_write32(m, a0 + 0x56, 0);                    /* $7472 */
        if (ga_read32(m, a0 + 0x34) != 0)               /* $7476 tst.l / bne */
            return 0;
        ga_write32(m, a0 + 0x2C, 0);                    /* $747C */
        return 1;                                       /* $7480 ccr = 1 */
    }
    if (!(m->ram[(a0 + 0x34) & 0xFFFF] & 0x80)) {       /* $748A btst #7,$34 / bne $74A6 */
        u16 d7 = 0, d4;
        if (ga_stage_c028(m, a0, 0, -8, &d7)) {         /* $7496 bsr $C028 / bcs $751A */
            d4 = (u16)(d7 - ga_read16(m, a0 + 0x24));   /* d4 do $C028 ($C05E/$C060) */
            stage_obj_83d6(m, a0, d7);                  /* $751A */
            stage_obj_8348(m, a0, d7, &d4);             /* $751E */
            ga_write16(m, a0 + 0x18, (u16)(ga_read16(m, a0 + 0x18) + d4));   /* $7528 */
            ga_write16(m, a0 + 0x24, d7);               /* $752C */
            ga_write32(m, a0 + 0x2C, 0);                /* $74E4 */
            ga_write32(m, a0 + 0x34, 0);                /* $74E8 */
            m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x10;     /* $74EC */
            ga_write16(m, a0 + 0x54, ga_read16(m, a0 + 0x24));   /* $74F2 */
            m->ram[(a0 + 2) & 0xFFFF] |= 0x40;          /* $74F8 */
            m->ram[(a0 + 0x48) & 0xFFFF] = 1;           /* $74FE */
            if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x04)) {  /* $7504 btst #2,$3 / bne */
                m->ram[(a0 + 0x14) & 0xFFFF] = 0;       /* $750E */
                stage_anim_set_frame(m, a0, 0x48);      /* $750C/$7512 bsr $8642 */
            }
            return 0;                                   /* $7516 moveq #0,d7 */
        }
        stage_obj_83d6(m, a0, d7);                      /* $749E */
        d4 = 0;
        stage_obj_8348(m, a0, d7, &d4);                 /* $74A2 */
    }
    stage_player_air_control(m, a0, a6);                /* $74A6 bsr $7532 */
    {
        u32 d1 = ga_read32(m, a0 + 0x34);               /* $74AA */
        if (ga_read16(m, a0 + 0x24) >= 0x8100u)         /* $74AE cmpi / bcs $74BA */
            stage_player_knockout(m, a0);               /* $74B6 bsr $7BD8 (e segue) */
        m->ram[(a0 + 2) & 0xFFFF] |= 0x10;              /* $74BA bset #4,$2: no ar */
        /* $74C0: `btst #$1f,d1` = bit 31 (BTST with register is always long):
         * rising, +$4000; falling, +$4000 until the ceiling $80000. */
        if (d1 & 0x80000000u)
            d1 += 0x4000;                               /* $74D6 */
        else if (d1 < 0x00080000u)
            d1 += 0x4000;
        else
            d1 = 0x00080000u;                           /* $74CE */
        ga_write32(m, a0 + 0x34, d1);                   /* $74DC */
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Montaria do jogador: $7902 (montar), $7F46/$7F82/$7FD8 (estados $38, */
/* $60 and $64) and attack B $7098. The `move.w #$12,$42` at the end of the moves */
/* mounted saves state $00 and +$43 = $12 (big-endian), not a state    */
/* $12 (the table $6D68 only has entries multiples of 4).                  */
/* ------------------------------------------------------------------ */

/* $BF50: box test of $BF40 — object a0 against a3 (stride $80).
 * Unsigned comparisons (bhi/bcs from the original); d4 = tolerance of +$20. */
static int stage_mount_box_overlap(GaMachine *m, u32 a0, u32 a3, u16 d4) {
    s16 d0;
    u32 a2, a1;
    u16 d2, d3;

    d0 = (s16)(ga_read16(m, a3 + 0x20) - ga_read16(m, a0 + 0x20));
    if (d0 < 0) d0 = (s16)-d0;
    if ((u16)d0 >= d4) return 0;                 /* $BF5E bcc $BFB8 */
    a2 = ga_read32(m, a3 + 0x6C) + (u32)m->ram[(a3 + 4) & 0xFFFF] * 8u;
    a1 = ga_read32(m, a0 + 0x6C) + (u32)m->ram[(a0 + 4) & 0xFFFF] * 8u;
    d2 = (u16)(ga_read16(m, a3 + 0x1C) + (s16)ga_read16(m, a2)); a2 += 2;
    d3 = d2;
    d2 = (u16)(d2 + (s16)ga_read16(m, a2)); a2 += 2;
    d0 = (s16)(ga_read16(m, a0 + 0x1C) + (s16)ga_read16(m, a1)); a1 += 2;
    if ((u16)d0 > d2) return 0;
    d0 = (s16)(d0 + (s16)ga_read16(m, a1)); a1 += 2;
    if ((u16)d0 < d3) return 0;
    d2 = (u16)(ga_read16(m, a3 + 0x18) + (s16)ga_read16(m, a2)); a2 += 2;
    d3 = d2;
    d2 = (u16)(d2 + (s16)ga_read16(m, a2));
    d0 = (s16)(ga_read16(m, a0 + 0x18) + (s16)ga_read16(m, a1)); a1 += 2;
    if ((u16)d0 > d2) return 0;
    d0 = (s16)(d0 + (s16)ga_read16(m, a1));
    if ((u16)d0 < d3) return 0;
    return 1;
}

/* $7902: tries to mount. Called at the end of the frame of state $00 (the `pea $7902`
 * before the `bsr $72C4`). Searches for an available mount (+$49 bit7) in
 * $D400/$D480, requires the SAME depth (+$24) and overlapping box, and then:
 *   - sets +$3 bit2 (mounted) and +$3 bit0;
 *   - clears the +$49 bit7 of the mount;
 *   - saves the mount in +$3C and the player in the +$60 of it;
 *   - +$43 = $12, state $38; zeroes the speeds;
 *   - copies direction/X/depth and corrects Y by the depth difference;
 *   - +$60 of the player = $8852 (mount $4F) or $8856 ($4D/$4E), the table
 *     of mounted animation indices (the $8846 reads from this table).
 * Returns 1 (carry) when mounted. */
static int stage_player_try_mount(GaMachine *m, u32 a0) {
    u32 a3 = 0xFFD400u;
    int i;
    int found = 0;

    if (m->ram[(a0 + 3) & 0xFFFF] & 0x04)        /* $7902: already mounted */
        return 0;
    for (i = 0; i < 2; i++, a3 += 0x80) {        /* $BF40 with d7=1 */
        if (stage_mount_box_overlap(m, a0, a3, 8)) {
            found = 1;
            break;
        }
    }
    if (!found) return 0;
    if ((u16)ga_read16(m, a3 + 0x24) != (u16)ga_read16(m, a0 + 0x24))
        return 0;                                /* $791E: mesma profundidade */
    if (!(m->ram[(a3 + 0x49) & 0xFFFF] & 0x80))
        return 0;                                /* $792A: available */
    m->ram[(a0 + 3) & 0xFFFF] |= 0x04;           /* $792C */
    m->ram[(a3 + 0x49) & 0xFFFF] &= (u8)~0x80;   /* $7932 */
    ga_write32(m, a0 + 0x3C, a3);                /* $7938 */
    ga_write32(m, a3 + 0x60, a0);                /* $793C */
    ga_write8(m, a0 + 0x43, 0x12);               /* $7940 */
    ga_write16(m, a0 + 0x42, 0x3812);            /* $7946 */
    m->ram[(a0 + 3) & 0xFFFF] |= 0x01;           /* $794C */
    stage_obj_zero_vel(m, a0);                   /* $7952 bsr $8834 */
    m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;   /* $7956 */
    m->ram[(a0 + 0x44) & 0xFFFF] |=
        (u8)(m->ram[(a3 + 0x44) & 0xFFFF] & 0x01);   /* $795C-$7964 */
    {
        u32 d0 = ga_read32(m, a3 + 0x20) - ga_read32(m, a0 + 0x20);
        ga_write32(m, a0 + 0x18, ga_read32(m, a0 + 0x18) + d0);  /* $7968 */
        ga_write32(m, a0 + 0x20, ga_read32(m, a3 + 0x20));       /* $7974 */
        ga_write32(m, a0 + 0x1C, ga_read32(m, a3 + 0x1C));       /* $797A */
    }
    {
        u32 d0 = 0x00008852u;                    /* $7980 */
        if (m->ram[(a3 + 0x5C) & 0xFFFF] != 7)   /* $7986 */
            d0 += 4;
        ga_write32(m, a0 + 0x60, d0);            /* $7990 */
    }
    return 1;
}

/* $7F46 (state $38): mount the mount — animates index 2 and, at the end, returns
 * to state 0, clears the +$2 bit3 and notifies the mount (+$49 bit4). */
static void stage_player_mount_state(GaMachine *m, u32 a0) {
    u32 a3 = ga_read32(m, a0 + 0x3C);
    u16 d0 = stage_anim_index(m, a0, 2);         /* $7F4A/$7F4C */

    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;    /* $7F50 bset */
        stage_anim_reset(m, a0, d0);             /* $7F7E bra $863E */
        return;
    }
    if (stage_anim_step(m, a0, d0)) {            /* $7F58 bsr $8608 */
        m->ram[(a0 + 0x48) & 0xFFFF] = 0x20;     /* $7F60 */
        ga_write16(m, a0 + 0x42, 0);             /* $7F66 */
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x01;  /* $7F6A */
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x08;  /* $7F70 */
        m->ram[(a3 + 0x49) & 0xFFFF] |= 0x10;    /* $7F76: bset #4 */
    }
}

/* $7F82 (state $60): mounted attack on mount $4F — animates index 3,
 * +$1 = 8; at the end swaps player and mount, clears the +$49 bit2 and returns to
 * state $00 with +$43 = $12. */
static void stage_player_mounted_hit_4f(GaMachine *m, u32 a0) {
    u32 a3 = ga_read32(m, a0 + 0x3C);
    u16 d0 = stage_anim_index(m, a0, 3);         /* $7F86/$7F88 */

    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;    /* $7F8C bset */
        stage_anim_set_frame(m, a0, d0);         /* $7F92 beq.w $8642 */
        return;
    }
    ga_write8(m, a0 + 1, 8);                     /* $7F96 */
    if (stage_anim_step(m, a0, d0)) {            /* $7F9C bsr $8608 */
        m->ram[(a0 + 0x44) & 0xFFFF] ^= 0x01;    /* $7FA4 */
        m->ram[(a3 + 0x44) & 0xFFFF] ^= 0x01;    /* $7FAA */
        m->ram[(a0 + 0x48) & 0xFFFF] = 1;        /* $7FB0 */
        m->ram[(a3 + 0x49) & 0xFFFF] &= (u8)~0x04;  /* $7FB6: bclr #2 */
        m->ram[(a3 + 0x16) & 0xFFFF] = 1;        /* $7FBC */
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;  /* $7FC2 */
        ga_write16(m, a0 + 0x42, 0x0012);        /* $7FC8 */
        ga_write16(m, a3 + 0x12, 0);             /* $7FCE */
        m->ram[(a3 + 0x14) & 0xFFFF] = 0;        /* $7FD2 */
    }
}

/* $7FD8 (state $64): mounted attack on mounts $4D/$4E — +$1 = 4, timer
 * +$64 = $2D; at the end clears the +$49 bit2 and returns to state $00 with +$43 = $12. */
static void stage_player_mounted_hit_4de(GaMachine *m, u32 a0) {
    u32 a3 = ga_read32(m, a0 + 0x3C);

    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;    /* $7FDC bset */
        ga_write8(m, a0 + 1, 4);                 /* $7FE4 */
        ga_write8(m, a0 + 0x64, 0x2D);           /* $7FEA */
        {
            u16 d0 = stage_anim_index(m, a0, 3); /* $7FF0/$7FF2 */
            stage_anim_reset(m, a0, d0);         /* $7FF6 bra $863E */
        }
        return;
    }
    m->ram[(a0 + 0x64) & 0xFFFF]--;              /* $7FFA */
    if (m->ram[(a0 + 0x64) & 0xFFFF] == 0) {
        u16 d0;
        m->ram[(a3 + 0x49) & 0xFFFF] &= (u8)~0x04;  /* $8000: bclr #2 */
        m->ram[(a0 + 0x48) & 0xFFFF] = 1;        /* $8006 */
        ga_write16(m, a0 + 0x42, 0x0012);        /* $800C */
        d0 = stage_anim_index(m, a0, 0);         /* $8012/$8014 */
        stage_anim_reset(m, a0, d0);             /* $8018 bra $863E */
    }
}

/* $6BB6 — player handler (type 8). States: $00 (input), $04 (flying),
 * $08 (run), $0C (action end), $10..$24 (attacks), $28 (backward attack),
 * $2C (aerial jump attack), $30, $34 (run jump), $38 (mount),
 * $40 (death), $4C (damage), $60/$64 (mounted attack), $68 (arrival) and $70
 * (stage exit). */
/* ga_ba4c ($BA4C) vem declarada em ga_boot.h. */

/* $7C92 (damage retreat, per frame): animates $30 until the end, applies gravity
 * (+$4000, ceiling $80000), moves horizontally with the probe +/--$10 and lands. Returns
 * 1 (carry) on landing: state $58 (stand up) with +$48 = $20 and the sound $97 — or
 * DEATH ($7BD8) if energy reached zero (`tst.w $2(a2)`). */
static int stage_player_recoil_frame(GaMachine *m, u32 a0, u32 a2) {
    u32 d0;
    s16 d2;
    u16 d7 = 0, d4 = 0;
    int carry = 0;

    d2 = (s16)m->d2_sobra;                          /* d2 that reached the player */
    if (!(m->ram[(a0 + 2) & 0xFFFF] & 0x40)) {      /* $7C92 btst #6,$2 / bne */
        d2 = stage_anim_step(m, a0, 0x30) ? -1 : 0; /* $7C9A bsr $8608: d2 */
        if (d2)
            m->ram[(a0 + 2) & 0xFFFF] |= 0x40;      /* $7CA2 */
    }
    d0 = ga_read32(m, a0 + 0x34);                   /* $7CA8 */
    if (!(d0 & 0x80000000u)) {                      /* $7CAC btst #7 / bne $7CE8 */
        d2 = 0;                                     /* $7CB4 */
        d7 = ga_stage_bfd6(m, a0, 0, -8, &d4, NULL, &carry);   /* $7CB6/$7CB8 */
        if (carry)
            goto l_7d1c;                            /* $7CBC bcs */
        if (ga_read16(m, a0 + 0x24) >= 0x8100) {    /* $7CBE bcc $7BD8 */
            stage_player_knockout(m, a0);
            return 0;
        }
        if ((s16)(d7 - ga_read16(m, a0 + 0x24)) < 0) /* $7CC8 cmp.w / bmi */
            goto l_7d1c;
        stage_obj_83d6(m, a0, d7);                  /* $7CD0 */
        stage_obj_8348(m, a0, d7, &d4);             /* $7CD4 */
        if (d0 >= 0x00080000u)                      /* $7CD8 cmpi.l / bcs */
            d0 = 0x00080000u;                       /* $7CE0 */
        else
            d0 += 0x4000;                           /* $7CE8 */
    } else {
        d0 += 0x4000;                               /* $7CE8: subindo */
    }
    ga_write32(m, a0 + 0x34, d0);                   /* $7CEE */
    if (ga_read16(m, a0 + 0x24) == 0x8100) {        /* $7CF2 beq $7BD8 */
        stage_player_knockout(m, a0);
        return 0;
    }
    {
        u32 d1 = ga_read32(m, a0 + 0x2C);           /* $7CFC */
        if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)    /* $7D00 btst #0,$44 */
            stage_player_hbody_right(m, a0, d1, d2, 0x10);    /* $7D08/$7D0A */
        else
            stage_player_hbody_left(m, a0, d1, d2, -0x10);    /* $7D12/$7D14 */
    }
    return 0;                                       /* $7D0E moveq #0,d0: C = 0 */

l_7d1c:                                             /* pousou */
    stage_obj_83d6(m, a0, d7);                      /* $7D1C */
    stage_obj_8348(m, a0, d7, &d4);                 /* $7D20 */
    ga_write16(m, a0 + 0x18, (u16)(ga_read16(m, a0 + 0x18) + d4));   /* $7D24 -> $7528 */
    ga_write16(m, a0 + 0x24, d7);
    ga_write32(m, a0 + 0x34, 0);                    /* $7D28 */
    ga_write32(m, a0 + 0x2C, 0);                    /* $7D2C */
    m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x40;         /* $7D30 */
    m->ram[(a0 + 0x48) & 0xFFFF] = 0x20;            /* $7D36 */
    ga_write16(m, a0 + 0x42, 0x5800);               /* $7D3C: levantar */
    if (ga_read16(m, a2 + 2) == 0)                  /* $7D42 tst.w $2(a2) */
        stage_player_knockout(m, a0);               /* $7D48 bsr $7BD8: no power */
    else
        ga_sound_cmd6(m, 0x97);                     /* $7D52/$7D54 bsr $34C8 */
    return 1;                                       /* ori #1,ccr */
}

/* $8460: character sprite for d0 (table $8484, 12 bytes per character):
 * +$E (animations), +$78 (stream), +$74 (sprite) and +$7C = $7C. */
static void stage_player_art_ga(GaMachine *m, u32 a0, u8 d0) {
    u32 a6 = 0x8484u + (u32)d0 * 12u;                   /* $8464 mulu / $8468 */
    ga_write32(m, a0 + 0x0E, ga_read32(m, a6));         /* $846C */
    ga_write32(m, a0 + 0x78, ga_read32(m, a6 + 4));     /* $8470 */
    ga_write32(m, a0 + 0x74, ga_read32(m, a6 + 8));     /* $8474 */
    ga_write16(m, a0 + 0x7C, 0x007C);                   /* $8478 */
}

/* $767A: animate d0 until the end (bset #7,$42 -> $863E on the 1st time; then $8608);
 * at the end of the cycle, +$48 = $20 and returns to state $00. */
static void stage_player_anim_end(GaMachine *m, u32 a0, u16 d0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {      /* $767A bset / beq $863E */
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        stage_anim_reset(m, a0, d0);
        return;
    }
    if (stage_anim_step(m, a0, d0)) {                  /* $7684 bsr $8608 / tst.w d2 */
        m->ram[(a0 + 0x48) & 0xFFFF] = 0x20;           /* $768C */
        ga_write16(m, a0 + 0x42, 0);                   /* $7692 */
    }
}

/* $7B92: death start — blink time ($30, or 5 if fell in the pit),
 * releases the mount, zeroes velocities and plays the character's scream
 * ($3402/$340A: digital voice bank by 7(a2) = character). */
static void stage_player_death_init(GaMachine *m, u32 a0, u32 a2) {
    u8 d0 = (ga_read16(m, a0 + 0x24) >= 0x8100) ? 5 : 0x30;   /* $7B92..$7B9C */
    u8 d7;
    m->ram[(a0 + 0x4C) & 0xFFFF] = d0;                  /* $7B9E */
    m->ram[(a0 + 0x48) & 0xFFFF] = 1;                   /* $7BA2 */
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x04) {             /* $7BA8 bclr #2,$3 / beq */
        u32 a3 = ga_read32(m, a0 + 0x3C);               /* $7BB0: montaria */
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x04;
        m->ram[(a3 + 0x49) & 0xFFFF] |= 0x80;           /* $7BB4 */
    }
    stage_obj_zero_vel(m, a0);                          /* $7BBA bsr $8834 */
    d7 = 0x19;                                          /* $7BBE */
    if (m->ram[(a2 + 7) & 0xFFFF] != 0)                 /* $7BC0 tst.b $7(a2) */
        d7 = 0x25;
    if (m->ram[(a2 + 7) & 0xFFFF] == 1)                 /* $7BC8 cmpi.b #1 */
        ga_sound_load_driver(m, 0x1EAB8u, 0x20);        /* $7BD2/$7BD4 bra $3402 */
    else
        ga_sound_load_driver(m, 0x1E0E8u, d7);          /* $7BCE bne $340A */
}

/* $83F2 (state $5C): rebirth — redraws the sprite and power ($8460/$4116),
 * invulnerable for $60 frames (+$3 bit0 / +$46), returns to the ground on screen entry
 * ($110, or $130 for P2) and animates index $54 ($85B4). */
static void stage_player_respawn(GaMachine *m, u32 a0, u32 a2) {
    u16 d7;
    stage_player_art_ga(m, a0, m->ram[(a2 + 7) & 0xFFFF]);   /* $83F2..$83F8 bsr $8460 */
    ga_select_art_base(m, a2 + 2);                      /* $83FC/$8400 bsr $4116 */
    ga_write16(m, a0 + 0x42, 0);                        /* $8404 */
    m->ram[(a0 + 0x44) & 0xFFFF] = 0;                   /* $8408 */
    m->ram[(a0 + 3) & 0xFFFF] |= 0x01;                  /* $840C */
    m->ram[(a0 + 0x46) & 0xFFFF] = 0x60;                /* $8412 */
    m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x04;             /* $8418 */
    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;             /* $841E */
    ga_write32(m, a0 + 0x20, 0);                        /* $8424 */
    ga_stage_ground_snap(m, a0, (u16)(a0 == 0xFFD000u ? 0x0110 : 0x0130),
                         0, 0x0168);                    /* $8428..$843E bsr $84A8 */
    d7 = ga_read16(m, a0 + 0x24);                       /* $8440: d7-$8000+$8000 */
    ga_write16(m, a0 + 0x50, d7);                       /* $8444 */
    ga_write16(m, a0 + 0x52, d7);                       /* $8448 */
    ga_write16(m, a0 + 0x5A, (u16)(ga_read16(m, a0 + 0x18) - 0x80));   /* $844C/$8452 */
    m->ram[(a0 + 0x14) & 0xFFFF] = 0;                   /* $845A jmp $85B4: */
    m->ram[(a0 + 0x16) & 0xFFFF] = 1;
    stage_anim_advance(m, a0, 0x54);
}

static void obj_type8(GaMachine *m, u32 a0, u32 a2, u32 a6) {
    u8 st;
    u8 was = m->ram[a0 & 0xFFFF];

    m->stage_player_frames++;
    if (!(was & 0x80)) {                         /* $6BB6: primeira vez */
        u16 d7 = ga_stage_bfd6(m, a0, 0, -8, NULL, NULL, NULL);
        m->ram[a0 & 0xFFFF] = (u8)(was | 0x80);
        ga_write16(m, a0 + 0x54, d7);
        ga_write16(m, a0 + 0x50, d7);
        ga_write16(m, a0 + 0x52, d7);
    }
    st = (u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F);
    m->stage_player_state = st;
    if (st == 0x70)                              /* $6BD2 */
        goto dispatch;
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x02) {      /* $6BDC bclr #1 / bne $6CDE */
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x02;
        m->stage_player_states_vistos |= (1u << 1);
        m->ram[(a0 + 3) & 0xFFFF] |= 0x40;       /* $6CDE bset #6,$3 */
        m->ram[(a0 + 2) & 0xFFFF] |= 0x04;       /* $6CE4 bset #2,$2 */
        stage_player_damage(m, a0, a2, 0x4C1A,   /* $6CEA/$6CF0: d7 = 7(a0) */
                            m->ram[(a0 + 7) & 0xFFFF]);
        goto d26;
    }
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x40) {      /* $6BE6 btst #6: DO NOT clear */
        u8 had2 = (u8)(m->ram[(a0 + 2) & 0xFFFF] & 0x04);
        m->ram[(a0 + 2) & 0xFFFF] |= 0x04;       /* $6BF0 bset #2,$2 */
        if (had2)
            goto l_6cf6;                         /* $6BF6 bne $6CF6 */
        {
            u32 a5 = ga_read32(m, a0 + 0x38);    /* $6BFC */
            u8 d0 = ga_read8(m, a5 + 0x43);      /* $6C00 */
            u16 d1 = 0x5019;                     /* $6C04 */
            u8 d7;
            if (d0 == 7) {                       /* $6C08 */
                u8 had3 = (u8)(m->ram[(a0 + 3) & 0xFFFF] & 0x08);
                m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x08;   /* $6C0E bclr #3,$3 */
                if (had3) {
                    /* $6C14 bne $6CBE: damage from +$1 of the attacker, without sound and
                     * without the $8834 */
                    stage_player_damage(m, a0, a2, d1, ga_read8(m, a5 + 1));
                    goto d26;
                }
                m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x04;   /* $6C18 bclr #2,$2 */
                goto l_6cf6;                     /* $6C1E bra $6CF6 */
            }
            d1 = 0x4C1A;                         /* $6C22 */
            if (d0 == 0x11)                      /* $6C26/$6C28 */
                d7 = 0x99;
            else if (d0 == 9 || d0 == 0x0A || d0 == 0x0B || d0 == 0x0C ||
                     d0 == 6)                    /* $6C2E..$6C4C */
                d7 = 0x95;
            else if (d0 == 5 || d0 == 0x13)      /* $6C4E..$6C5A */
                d7 = 0x93;
            else if (d0 == 3 || d0 == 4) {       /* $6C5C..$6C6A */
                d7 = (d0 == 3) ? 0x91 : 0x92;    /* tipo 4 = $92 (o port usava $91) */
                d1 = (m->ram[(a0 + 0x43) & 0xFFFF] >= 0x0D) ? 0x480E : 0x480D;
            } else {                             /* $6C7E..$6C8C */
                d7 = 0x94;
                d1 = (m->ram[(a0 + 0x43) & 0xFFFF] == 0x0F) ? 0x4810 : 0x480F;
            }
            stage_player_damage_full(m, a0, a2, d1, d7);
            goto d26;
        }
    }
l_6cf6:
    /* ($6D0E compares the d1 remaining from the previous code with 8; in the object loop
     * it is worth 0 — measured in the oracle — so only state $00 proceeds
     * to the magic test.) */
    if (ga_read32(m, a0 + 0x34) != 0)            /* $6CF6 */
        goto d26;
    if (st == 0x00)
        goto d14;
    goto d26;
d14:
    if (m->ram[0xC173] == 0x1C)
        goto d26;
    if (m->ram[(a6 + 1) & 0xFFFF] & 0x40) {      /* $6D1C btst #6 / bne.w $710C: A = magia */
        /* $6D22 is a JUMP: the rts of $710C/$712E exits the player frame
         * without dispatching the state — the $3C only runs in the next frame. */
        stage_obj_zero_vel(m, a0);               /* $710C bsr $8834 */
        if (!(m->ram[0xC104] & 0x08) &&          /* $7110 */
            (m->ram[(a2 + 4) & 0xFFFF] & 0x0F) != 0) {   /* $7118..$7124 */
            ga_write16(m, a0 + 0x42, 0x3C00);    /* $7126 */
            m->ram[0xC1C1] |= 0x01;              /* $7130 */
            m->ram[0xC104] |= 0x08;              /* $7136 */
            ga_write32(m, 0xFFC204, 0);          /* $713C..$7148 */
            ga_write32(m, 0xFFC208, 0);
            ga_write32(m, 0xFFC23E, 0);
            ga_write32(m, 0xFFC242, 0);
        }
        return;                                  /* $712E rts */
    }
d26:
    /* $6D26/$6D44: the original RE-READS the +$42 after damage and dispatches the state
     * NEW in the same frame. The port used the old state: with the player
     * moving, the old handler ($00) re-read the joypad and re-applied the +$30 over
     * the zero of $8834 — the player slid to the bottom of the screen
     * during the entire fall ($48/$54). */
    st = (u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F);
    m->stage_player_state = st;
    if (m->ram[0xC104] & 0x08) {                 /* $6D26 */
        if (st != 0x3C)
            return;
    }
dispatch:
    {
        /* $6D3E: caixas de golpe ($BE7E) */
        stage_boxes_180(m, a0);
        switch (st) {
        case 0x00:                               /* $6DE0: input */
            stage_player_timer(m, a0);
            if (m->ram[a6 & 0xFFFF] != 0)
                m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x08;
            {
                u8 d0 = m->ram[(a6 + 1) & 0xFFFF];
                u8 d1 = d0;
                if (stage_player_double_tap(m, a0, &d0)) {
                    /* carry: cai no $6E28 */
                } else if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x20)) {
                    /* $6DFC/$6E02: btst #$5,$3(a0); bne.b $6E28 — the BNE jumps
                     * with bit 5 ON (in the air): attacks are only processed
     * on the GROUND (bit 5 OFF). In the air state $04 handles the B.
     * (The previous inversion trapped the player in $00 without attacking.) */
                    if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x04) &&
                        (d1 & 0x30) == 0x30) {       /* B+C: $6EEE */
                        m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x02;   /* $6EEE bclr #1,$44 */
                        ga_write16(m, a0 + 0x42, 0x280A);
                        ga_write8(m, a0 + 1, 0x0C);
                        m->ram[(a0 + 0x14) & 0xFFFF] = 0;
                        stage_obj_zero_vel(m, a0);
                        break;
                    }
                    if (d0 & 0x20) {                 /* C: $70F0 */
                        stage_player_attack_c(m, a0);
                        break;
                    }
                    if (d0 & 0x10) {                 /* B: $6F6E */
                        stage_player_attack_b(m, a0, a2);
                        break;
                    }
                }
                stage_player_ground(m, a0);      /* $6E28: bsr $72C4 */
                if ((m->ram[a6 & 0xFFFF] & 0x0F) == 0) {
                    ga_write32(m, a0 + 0x28, 0);   /* $6EE0 (only +$28/+$30!) */
                    ga_write32(m, a0 + 0x30, 0);   /* $6EE4 — the v2c (+$2C) is
                                                     * handled by $6E92 below */
                    stage_player_gravity(m, a0);
                    stage_player_walk_anim(m, a0, a6);
                    stage_player_try_mount(m, a0);   /* $7902 (pea before $72C4) */
                    break;
                }
                m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x80;   /* $6E3C */
                m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x40;
                m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x08;
                if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x20)) {
                    /* $6E4E/$6E54: btst #$5,$3(a0); bne.b $6E7C — the BNE jumps
                     * with bit 5 ON (in the air): move up/down only on GROUND.
     * The stacking bug was the `break`s that skipped the left/right pair
     * after $714E/$7178: in the original the execution RETURNS to $6E7C (rts pops the pea'd)
     * and still processes left/right — so there are no more `break`s here. */
                    if (m->ram[a6 & 0xFFFF] & 0x01) {     /* $714E: sobe (profundidade) */
                        int carry = 0;
                        u16 h = ga_read16(m, a0 + 0x24);
                        /* $714E: d2 = -4, d3 = -8 (moveq sinalizado) */
                        u16 d7 = ga_stage_bfd6(m, a0, -4, -8, NULL, NULL,
                                               &carry);
                        if (!carry && (s16)(d7 - h) < 0) {    /* $7156: bmi */
                            /* blocked: d0 = direction bits of the input */
                            u32 d0 = (u32)(m->ram[a6 & 0xFFFF] & 0x0F);
                            ga_write32(m, a0 + 0x30, d0);
                            ga_write32(m, a0 + 0x28, d0);
                        } else {
                            m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x40;
                            m->ram[(a0 + 0x44) & 0xFFFF] |= 0x02;
                            ga_write32(m, a0 + 0x30, 0xFFFF0000u);
                            ga_write32(m, a0 + 0x28, 0xFFFF0000u);
                        }
                        stage_player_ground(m, a0);   /* $7174 bra $72C4 -> rts -> $6E7C */
                    } else {
                        m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x02;   /* $6E64 */
                        if (m->ram[a6 & 0xFFFF] & 0x02) {     /* $7178: desce */
                        int carry = 0;
                        u16 h = ga_read16(m, a0 + 0x24);
                        /* $7178: d2 = +4, d3 = -8 (moveq sinalizado) */
                        u16 d7 = ga_stage_bfd6(m, a0, 4, -8, NULL, NULL,
                                               &carry);
                        if (!carry && (s16)(d7 - h) < 0) {    /* $7180: bmi */
                            ga_write32(m, a0 + 0x30, 0);
                            ga_write32(m, a0 + 0x28, 0);
                            m->ram[(a0 + 0x44) & 0xFFFF] |= 0x40;
                        } else if ((s16)ga_read16(m, a0 + 0x18) <= 0x15C) {
                            m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x80;
                            m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x02;
                            ga_write32(m, a0 + 0x30, 0x00010000u);
                            ga_write32(m, a0 + 0x28, 0x00010000u);
                        } else {
                            ga_write32(m, a0 + 0x30, 0);
                            ga_write32(m, a0 + 0x28, 0);
                            m->ram[(a0 + 0x44) & 0xFFFF] |= 0x40;
                        }
                        stage_player_ground(m, a0);   /* $71B0 bra $72C4 -> rts -> $6E7C */
                        } else {
                            ga_write32(m, a0 + 0x28, 0);  /* $6E74 (no move up/down) */
                            ga_write32(m, a0 + 0x30, 0);  /* $6E78 */
                        }
                    }
                }
                if (m->ram[a6 & 0xFFFF] & 0x04) {         /* $71B4: esquerda */
                    stage_player_left(m, a0);
                } else if (m->ram[a6 & 0xFFFF] & 0x08) {  /* $7238: direita */
                    stage_player_right(m, a0);
                } else {
                    stage_player_gravity(m, a0);           /* $6E92: without
                                                           * horizontal direction, the v2c
                                                           * decays by friction */
                }
                stage_player_walk_anim(m, a0, a6);
                stage_player_try_mount(m, a0);   /* $7902 (pea before $72C4) */
            }
            break;

        case 0x10: case 0x14: case 0x18: case 0x1C:
        case 0x20: case 0x24:                    /* $767A: golpes */
            {
                static const struct { u8 st, d0; } anims[] = {
                    { 0x10, 0x0C }, { 0x14, 0x10 }, { 0x18, 0x14 },
                    { 0x1C, 0x1C }, { 0x20, 0x50 }, { 0x24, 0x20 },
                };
                u16 d0 = 0;
                int i;
                for (i = 0; i < (int)(sizeof anims / sizeof anims[0]); i++)
                    if (anims[i].st == st) d0 = anims[i].d0;
                if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
                    m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
                    stage_anim_reset(m, a0, d0);     /* $767A -> $863E */
                    break;
                }
                if (stage_anim_step(m, a0, d0)) {        /* $7684/$76B8 bsr $8608 */
                    m->ram[(a0 + 0x48) & 0xFFFF] = 0x20; /* $768C/$76C0 */
                    ga_write16(m, a0 + 0x42, 0);         /* $7692/$76C6 */
                    if (st == 0x24)                      /* $76AC: custom routine */
                        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x01;   /* $76CA bclr #0,$3 */
                }
            }
            break;

        case 0x0C:                               /* $7668: end of action */
            if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
                ga_sound_cmd6(m, 0x90);                 /* $7674/$7676 bsr $34C8 */
                m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;   /* $767A bset */
                stage_anim_reset(m, a0, 0x08);          /* $863E */
                break;
            }
            if (stage_anim_step(m, a0, 0x08)) {             /* $7684 bsr $8608 */
                m->ram[(a0 + 0x48) & 0xFFFF] = 0x20;
                ga_write16(m, a0 + 0x42, 0);
            }
            break;

        case 0x08:                               /* $7598: corrida */
            stage_player_run(m, a0, a6);
            break;

        case 0x04:                               /* $73CC: pulo/voadora (C) */
            if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
                /* $74F2: primeira passada */
                ga_write16(m, a0 + 0x54, ga_read16(m, a0 + 0x24));
                m->ram[(a0 + 2) & 0xFFFF] |= 0x40;
                m->ram[(a0 + 0x48) & 0xFFFF] = 1;
                if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x04)) {
                    m->ram[(a0 + 0x14) & 0xFFFF] = 0;
                    stage_anim_set_frame(m, a0, 0x48);   /* $7512 bsr $8642 */
                }
                m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
                break;
            }
            if (m->ram[(a0 + 2) & 0xFFFF] & 0x40) {      /* $73E6 -> $7430 */
                if (stage_player_jump_phys(m, a0, a6)) {
                    ga_write16(m, a0 + 0x42, 0);
                    ga_write32(m, a0 + 0x2C, 0);
                }
                break;
            }
            if (m->ram[(a0 + 3) & 0xFFFF] & 0x04) {      /* $73EE -> $743E */
                u16 d0 = stage_anim_index(m, a0, 0);     /* $8846 */
                stage_anim_reset(m, a0, d0);             /* $863E */
                /* bra $7430: cai na gravidade abaixo */
            } else {
                int air = 0;
                if (m->ram[(a0 + 0x34) & 0xFFFF] & 0x80) {
                    air = 1;                             /* $73F8: subindo */
                } else {
                    /* $7400-$7412: well above the floor (d7 - +$24 >= $18) */
                    u16 d7 = ga_stage_bfd6(m, a0, 0, -8, NULL, NULL, NULL);
                    u16 h = ga_read16(m, a0 + 0x24);
                    if (d7 >= h && (u16)(d7 - h) >= 0x18)   /* $7408 sub.w / bcs; $740E cmpi / bcs */
                        air = 1;
                }
                if (air && (m->ram[(a6 + 1) & 0xFFFF] & 0x10)) {
                    /* $7414/$744A: B in air = air attack (state $2C) */
                    ga_write16(m, a0 + 0x42, 0x2C0B);
                    ga_write8(m, a0 + 1, 6);
                    break;
                }
                /* $741C: frame 0 (going up) or 1 (going down) of the $48 animation */
                m->ram[(a0 + 0x14) & 0xFFFF] =
                    (m->ram[(a0 + 0x34) & 0xFFFF] & 0x80) ? 0 : 1;
                stage_anim_set_frame(m, a0, 0x48);       /* $742C bsr $8642 */
            }
            if (stage_player_jump_phys(m, a0, a6)) {         /* $7430 bsr $7458 */
                ga_write16(m, a0 + 0x42, 0);
                ga_write32(m, a0 + 0x2C, 0);
            }
            break;

        case 0x2C:                               /* $76F6: air strike */
            if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
                m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
                ga_sound_cmd6(m, 0x90);              /* $76FE bsr $34C8 */
                stage_anim_reset(m, a0, 0x4C);       /* $7704 bsr $863E */
                m->ram[(a0 + 0x48) & 0xFFFF] = 4;    /* $770A */
                m->ram[(a0 + 0x45) & 0xFFFF] = 0;    /* $7710 */
            }
            if (m->ram[(a0 + 0x14) & 0xFFFF] != 1) { /* $7716 */
                (void)stage_anim_step(m, a0, 0x4C);  /* $771E bsr $8608 */
                if (m->ram[(a0 + 0x14) & 0xFFFF] == 1)
                    m->ram[(a0 + 2) & 0xFFFF] |= 0x02;   /* $772A: janela */
            } else {
                m->ram[(a0 + 0x48) & 0xFFFF]--;      /* $7732 */
                if (m->ram[(a0 + 0x48) & 0xFFFF] == 0) {
                    int segura = (m->ram[a6 & 0xFFFF] & 0x10) != 0;
                    int fecha = !segura;
                    if (segura) {                    /* $7738: B segurado */
                        m->ram[(a0 + 0x45) & 0xFFFF]++;
                        if (m->ram[(a0 + 0x45) & 0xFFFF] >= 4) {
                            fecha = 1;
                        } else {
                            /* $774E: floor ahead; near (< $48) turn $30 */
                            u16 d7 = 0;
                            (void)ga_stage_bfbc_d7(m, a0, 0, 0, &d7);
                            {   /* $7752 sub.w $24,d7 / bcc / neg.w */
                                u16 h = ga_read16(m, a0 + 0x24);
                                int borrow = d7 < h;
                                d7 = (u16)(d7 - h);
                                if (borrow)
                                    d7 = (u16)-d7;
                            }
                            if (d7 >= 0x48) {
                                ga_write16(m, a0 + 0x42, 0x300C);  /* $7760 */
                                ga_write8(m, a0 + 1, 0x10);        /* $7766 */
                            } else {
                                fecha = 1;
                            }
                        }
                    }
                    if (fecha) {
                        ga_write16(m, a0 + 0x42, 0x8402);      /* $776E */
                        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02; /* $7774 bclr #1: fecha a janela */
                    }
                }
            }
            if (stage_player_jump_phys(m, a0, a6)) {     /* $777A bsr $7458 */
                stage_anim_reset(m, a0, 0x48);       /* $7786 bsr $863E */
                ga_write16(m, a0 + 0x42, 0);         /* $778A */
                m->ram[(a0 + 0x48) & 0xFFFF] = 8;    /* $778E */
                break;
            }
            if (m->ram[(a0 + 2) & 0xFFFF] & 0x40)    /* $7796 */
                ga_write16(m, a0 + 0x42, 0x8402);    /* $779E */
            break;

        case 0x28:                               /* $76D2: hit backward */
            if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
                m->ram[(a0 + 0x44) & 0xFFFF] ^= 0x01;   /* $76DA */
                m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            }
            if (stage_anim_step(m, a0, 0x2C)) {          /* $76E4 -> $767A */
                m->ram[(a0 + 0x48) & 0xFFFF] = 0x14;
                ga_write16(m, a0 + 0x42, 0);
            }
            break;

        case 0x30:                               /* $77A6: aerial injection */
            if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
                /* $77AE: `bset.b #1,$2(a0)` — a PUNCH WINDOW (+$2 bit1),
                 * not bit0 (the port was setting the wrong bit and the attack
                 * did not remove life). */
                m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
                m->ram[(a0 + 2) & 0xFFFF] |= 0x02;
            }
            m->ram[(a0 + 0x14) & 0xFFFF] = 3;            /* $77B6 */
            stage_anim_set_frame(m, a0, 0x48);           /* $77BC bsr $8642 */
            if (stage_player_jump_phys(m, a0, a6)) {         /* $777A bsr $7458 */
                stage_anim_reset(m, a0, 0x48);           /* $7786 bsr $863E */
                ga_write16(m, a0 + 0x42, 0);             /* $778A */
                m->ram[(a0 + 0x48) & 0xFFFF] = 8;        /* $778E */
                break;
            }
            if (m->ram[(a0 + 2) & 0xFFFF] & 0x40)        /* $7796 */
                ga_write16(m, a0 + 0x42, 0x8402);        /* $779E */
            break;

        case 0x34:                               /* $77C2: salto da corrida */
            stage_player_run_jump(m, a0);
            break;

        case 0x38:                               /* $7F46: subir na montaria */
            stage_player_mount_state(m, a0);
            break;

        case 0x60:                               /* $7F82: golpe montado ($4F) */
            stage_player_mounted_hit_4f(m, a0);
            break;

        case 0x64:                               /* $7FD8: golpe montado ($4D/$4E) */
            stage_player_mounted_hit_4de(m, a0);
            break;

        case 0x3C:                               /* $799A: magia */
            if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
                m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
                magic_spawn(m, a0, a2);          /* $79E6: objetos tipo $0A */
                stage_anim_reset(m, a0, 0x34);   /* $7AA8 bra $863E */
                break;
            }
            if (!(m->ram[(a0 + 2) & 0xFFFF] & 0x40)) {
                if (stage_anim_step(m, a0, 0x34))        /* $79AC */
                    m->ram[(a0 + 2) & 0xFFFF] |= 0x40;
            }
            if (!(m->ram[0xC104] & 0x08)) {      /* $79BA */
                ga_write16(m, a0 + 0x42, 0);
                m->ram[(a0 + 0x48) & 0xFFFF] = 1;
                m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x40;
            }
            break;

        case 0x40:                               /* $7AFE: morte (pisca) */
            if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {   /* bset #7 / beq $7B92 */
                m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
                stage_player_death_init(m, a0, a2);
                break;
            }
            if (m->ram[(a0 + 0x48) & 0xFFFF]-- != 0)       /* $7B08 subq.b / bcc */
                break;
            m->ram[(a0 + 0x48) & 0xFFFF] = 3;              /* $7B10 */
            m->ram[(a0 + 2) & 0xFFFF] ^= 0x80;             /* $7B16 eori: pisca */
            if (--m->ram[(a0 + 0x4C) & 0xFFFF] != 0)       /* $7B1C subq.b / bne */
                break;
            m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x80;        /* $7B22 */
            if (a0 == 0xFFD000u)                           /* $7B28..$7B30 */
                ga_write16(m, 0xFFFE76, (u16)(ga_read16(m, 0xFFFE76) + 1));
            if (a0 == 0xFFD080u)                           /* $7B34..$7B3C */
                ga_write16(m, 0xFFFE7A, (u16)(ga_read16(m, 0xFFFE7A) + 1));
            if (--m->ram[a2 & 0xFFFF] != 0) {              /* $7B40 subq.b #1,(a2): vidas */
                ga_write16(m, a0 + 0x42, 0x5C00);          /* $7B8A: renasce ($5C) */
                break;
            }
            m->ram[a2 & 0xFFFF] = 0;                       /* $7B46 */
            if (a0 == 0xFFD000u) {                         /* $7B4A..$7B5E */
                m->ram[0xC105] &= (u8)~0x02;
                m->ram[0xC105] |= 0x04;
                ga_write16(m, 0xFFC106, 0x0A00);           /* contagem do continue */
            } else {                                       /* $7B66..$7B72 */
                m->ram[0xC105] &= (u8)~0x10;
                m->ram[0xC105] |= 0x20;
                ga_write16(m, 0xFFC10A, 0x0A00);
            }
            ga_write16(m, a0, 0);                          /* $7B78 clr.w (a0) */
            if (m->ram[0xC104] & 0x02)                     /* $7B7A..$7B82 */
                m->ram[0xC104] |= 0x01;
            break;

        case 0x44:                               /* $7BF0: fallen, wait $B4 frames */
            if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {   /* bset #7 / bne $7C0A */
                m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
                ga_write16(m, a0 + 0x5E, 0x00B4);          /* $7BF8 */
                stage_obj_zero_vel(m, a0);                 /* $7BFE bsr $8834 */
                m->ram[(a0 + 2) & 0xFFFF] = 0;             /* $7C02 */
                m->ram[(a0 + 3) & 0xFFFF] = 0;             /* $7C06 */
            }
            if (ga_read16(m, a0 + 0x5E) != 0) {            /* $7C0A tst.w / beq */
                ga_write16(m, a0 + 0x5E,
                           (u16)(ga_read16(m, a0 + 0x5E) - 1));   /* $7C10 */
                break;
            }
            stage_player_anim_end(m, a0, 0x44);            /* $7C16 bsr $767A */
            break;

        case 0x5C:                               /* $83F2: resurrects after losing a life */
            stage_player_respawn(m, a0, a2);
            break;

        case 0x6C:                               /* $80B0: rts */
            break;

        case 0x74:                               /* $81E2: caminhada do final (ga_mode_fim.c) */
            ga_player_state74(m, a0, a2, a6);
            break;

        case 0x4C:                               /* $7C78: recuo de dano */
            if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {   /* $7C7A bset / beq $7D5E */
                u32 d1 = 0x00020000u;            /* $7D6E */
                s16 d3 = 0x0C;                   /* $7D74 */
                m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
                m->ram[(a0 + 2) & 0xFFFF] |= 0x08;          /* $7D5E bset #3,$2 */
                ga_write16(m, a0 + 0x54, ga_read16(m, a0 + 0x24));   /* $7D64 */
                stage_anim_reset(m, a0, 0x30);              /* $7D6A bsr $863E (d0 = $30) */
                if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)) {   /* $7D76 btst / bne */
                    d1 = (u32)-(s32)d1;                     /* $7D7E */
                    d3 = (s16)-d3;                          /* $7D80 */
                }
                if (ga_stage_bfbc(m, a0, 0, d3))            /* $7D82/$7D84 bsr $BFBC / bcc */
                    d1 = 0;                                 /* $7D8A: wall behind */
                ga_write32(m, a0 + 0x2C, d1);               /* $7D8C */
                m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x40;     /* $7D90 bclr #6,$2 */
                ga_write32(m, a0 + 0x34, 0xFFFBC000u);      /* $7D96 */
                ga_write32(m, a0 + 0x28, 0);                /* $7D9E */
                break;                                      /* $7DA2 rts */
            }
            if (stage_player_recoil_frame(m, a0, a2))      /* $7C84 bsr $7C92 / bcc */
                stage_anim_reset(m, a0, 0x58);             /* $7C8A/$7C8C bra $863E */
            break;

        case 0x48:                               /* $7C1E: queda do dano */
            {
                u8 sub = m->ram[(a0 + 0x43) & 0xFFFF];
                u16 anim = (sub == 0x0D) ? 0x38
                         : (sub == 0x0E) ? 0x3C : 0x40;
                if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
                    m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
                    stage_anim_reset(m, a0, anim);   /* $7C70 bsr $863E */
                    stage_player_ground(m, a0);      /* $7C74 -> $72C4 */
                    break;
                }
                if (m->ram[(a0 + 3) & 0xFFFF] & 0x20) {
                    /* $7C3E -> $72EE: took the hit in the air — gravity and
                     * landing (the +$3 bit5 only drops when touching the ground). */
                    stage_player_fall(m, a0);
                    break;
                }
                if (stage_anim_step(m, a0, anim)) {  /* $7C48 bsr $8608 */
                    m->ram[(a0 + 0x48) & 0xFFFF] = 0x40;          /* $7C50 */
                    m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x04;       /* $7C56 bclr #2 (o port limpava o bit 1) */
                    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;
                    ga_write8(m, a0 + 0x42, 0x54);
                    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x01;
                }
            }
            break;

        case 0x50:                               /* $7DA4: grab */
            /* Without the attacker ($38) or the partner ($3C) the original has nothing to
             * animate; the port returns control after the timer so the player doesn't
             * get stuck (see docs). */
            m->ram[(a0 + 0x48) & 0xFFFF]--;
            if ((s8)m->ram[(a0 + 0x48) & 0xFFFF] < 0) {
                ga_write16(m, a0 + 0x42, 0);
                m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;
                m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;
            }
            m->stage_player_states_vistos |= (1u << 12);
            break;

        case 0x54:                               /* $7ED6: wait after drop */
            m->ram[(a0 + 0x48) & 0xFFFF]--;
            if ((s8)m->ram[(a0 + 0x48) & 0xFFFF] < 0) {
                m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x40;
                m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x04;   /* clears "already scammed" */
                m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x80;
                m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x02;
                ga_write16(m, a0 + 0x42, 0);
                stage_anim_reset(m, a0, 0x54);
            }
            break;

        case 0x58:                               /* $7EFA: levanta */
            if (m->ram[(a0 + 0x42) & 0xFFFF] & 0x80) {     /* $7EFC btst #7 / beq $7F36 */
                u32 a1 = stage_anim_entry(m, a0, 0x58);
                if (stage_anim_tick(m, a0, a1)) {          /* $7F04 bsr $85BE / tst.w d2 */
                    ga_write16(m, a0 + 0x42, 0);           /* $7F0C */
                    m->ram[(a0 + 0x46) & 0xFFFF] = 0x60;   /* $7F10: invulnerable */
                    m->ram[(a0 + 3) & 0xFFFF] |= 0x01;     /* $7F16 */
                    m->ram[(a0 + 0x48) & 0xFFFF] = 1;      /* $7F1C */
                    m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x04;    /* $7F22 bclr #2 */
                    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;    /* $7F28 bclr #6 */
                    stage_anim_reset(m, a0, 0x54);         /* $7F2E/$7F30 */
                }
                break;
            }
            if (--m->ram[(a0 + 0x48) & 0xFFFF] != 0)       /* $7F36 subq.b / bne */
                break;
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;          /* $7F3C */
            stage_anim_reset(m, a0, 0x58);                 /* $7F42 bra $863E */
            break;

        case 0x68:                               /* $801C: chegada */
            {
                u8 sb = m->ram[(a0 + 0x42) & 0xFFFF];
                m->ram[(a0 + 0x42) & 0xFFFF] = (u8)(sb | 0x80);
                if (!(sb & 0x80)) {
                    u32 d0 = 0x00010000u;
                    ga_write8(m, a0 + 0x40, 0x52);   /* $8024 */
                    if (m->ram[(a0 + 0x1C) & 0xFFFF] != 0) {
                        d0 = (u32)-(s32)d0;
                        m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
                    }
                    ga_write32(m, a0 + 0x2C, d0);
                }
            }
            stage_anim_advance(m, a0, 0);        /* $8042: bsr $85BE */
            m->ram[(a0 + 0x40) & 0xFFFF]--;
            if (m->ram[(a0 + 0x40) & 0xFFFF] == 0) {
                /* $8050: stage intro (only P1, ARCADE, scene 0) */
                if (a0 == 0xFFD000 && !(m->ram[0xC104] & 0x86) &&   /* $8058..$8068: bits 7, 2 e 1 */
                    m->ram[0xFE2D] == 0) {
                    m->stage_banner_calls++;
                    ga_stage_banner(m, 0);       /* $8078 bsr $53F2 */
                    ga_stage_banner_close(m);    /* $807E-$8098 */
                }
                ga_write16(m, 0xFFFE70, 0);
                ga_write16(m, a0 + 0x42, 0);
                stage_anim_reset(m, a0, 0x54);   /* $80AC bra $863E */
            }
            break;

        case 0x70:                               /* $80B2: stage exit */
            m->ram[(a0 + 3) & 0xFFFF] |= 0x01;
            if (!(m->ram[(a0 + 0x41) & 0xFFFF] & 0x40)) {
                /* $80C2-$80E0: moves until the target ($5E in X, $D4 in depth)
                 * with 16.16 velocity normalized by $BA4C. */
                u32 d0 = ga_read16(m, a0 + 0x20);
                u32 d1 = ga_read16(m, a0 + 0x1C);
                u16 d3;
                ga_ba4c(&d0, &d1, 0x00D4, ga_read16(m, a0 + 0x5E), 0);
                ga_write32(m, a0 + 0x30, d0);
                ga_write32(m, a0 + 0x28, d0);
                ga_write32(m, a0 + 0x2C, d1);
                if (d1 & 0x80000000u)                /* $80E4: bit7 do +$2C */
                    m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
                else
                    m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;
                d3 = (u16)(ga_read16(m, a0 + 0x5E) -
                           ga_read16(m, a0 + 0x1C)); /* $80FA */
                if (d3 & 0x8000) d3 = (u16)-d3;
                if (d3 >= 4) {                       /* $8106 */
                    stage_anim_advance(m, a0, 4);
                    break;
                }
                d3 = (u16)(0x00D4 - ga_read16(m, a0 + 0x20));  /* $810C */
                if (d3 & 0x8000) d3 = (u16)-d3;
                if (d3 >= 4) {                       /* $8118 */
                    stage_anim_advance(m, a0, 4);
                    break;
                }
                m->ram[(a0 + 0x41) & 0xFFFF] |= 0x40;    /* $811E */
                stage_obj_zero_vel(m, a0);               /* $8124 bsr $8834 */
                m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;   /* $8128 */
                /* $812E: `cmpa.l ($d000).w,a0` — compares with the LONG in $D000
                 * (the P1 object), not with the address $FFD000: in practice the
                 * `beq` is never taken and bit0 of +$44 turns on BOTH. */
                if (a0 != ga_read32(m, 0xFFD000))
                    m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
                stage_anim_advance(m, a0, 4);        /* $813A */
                break;
            }
            if (m->ram[(a0 + 0x41) & 0xFFFF] & 0x10) {        /* $8140 bit4 */
                if (!(m->ram[(a0 + 0x41) & 0xFFFF] & 0x08)) { /* $8148 */
                    /* $81AE: moves until the X of the exit ($118 coming from the left,
                     * $138 coming from the right) with +$8000 and sets bit3. */
                    u16 d0 = 0x0118;
                    u32 d1 = 0x00008000u;
                    if (ga_read16(m, a0 + 0x1C) >= 0x0120) {
                        d0 = 0x0138;
                        d1 = 0xFFFF8000u;
                    }
                    if (ga_read16(m, a0 + 0x1C) == d0) {
                        m->ram[(a0 + 0x41) & 0xFFFF] |= 0x08;
                        break;
                    }
                    ga_write32(m, a0 + 0x1C,
                               ga_read32(m, a0 + 0x1C) + d1);
                    stage_anim_advance(m, a0, 4);
                    break;
                }
                /* $8150: descends until Y = $108 and closes the stage */
                if (ga_read16(m, a0 + 0x18) != 0x0108) {
                    ga_write16(m, a0 + 0x18,
                               (u16)(ga_read16(m, a0 + 0x18) - 1));
                    stage_anim_advance(m, a0, 4);
                    break;
                }
                if (m->ram[0xC171] != 0x0C) {        /* $8162 */
                    int i;
                    for (i = 0; i < 8; i++)          /* $816A clr.l $C000.. */
                        ga_write32(m, 0xFFC000 + (u32)i * 4, 0);
                    ga_stage_palette_fade(m, 0x000F, 0x0000, 0x0004);
                    m->stage_clears++;
                    ga_stage_next_scene(m);          /* $8184 jsr $1196 */
                    ga_write32(m, 0xFFC2A2, 0);      /* $818A */
                }
                break;
            }
            /* $8194: still without bit4 — faces the exit and stays in place */
            m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;
            if (ga_read16(m, a0 + 0x1C) >= 0x0120)
                m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
            stage_anim_reset(m, a0, 0);              /* $81AA bra $863E */
            break;

        default:
            m->stage_player_states_vistos |= (1u << 9);
            break;
        }
    }
    (void)a2;
}

/* $B710: player dispatch (jmp via table $B76C, without B17E/B1D4). */
static void stage_obj_dispatch_player(GaMachine *m, u32 a0, u32 a2, u32 a6) {
    u8 type = m->ram[a0 & 0xFFFF];
    if (!type)
        return;
    m->stage_obj_dispatches++;
    m->last_object_type = type & 0x7F;
    if ((type & 0x7F) == 8)
        obj_type8(m, a0, a2, a6);
    else
        m->stage_player_states_vistos |= (1u << 10);
}

/* ------------------------------------------------------------------ */
/* Inimigos do Stage 1 (tabela $B76C): handlers $E2FA..$E422 e a AI    */
/* shared $E4E6-$F562 (family 1) for types $31..$3E.       */
/*                                                                     */
/* The init (fields +$64/$66/$67/$4C and the footer $E45C) is faithful to the ROM; the   */
/* frame AI is a PARTIAL transliteration: the $00/$04 states of the    */
/* dispatch $E4A6 use the faithful helpers ($D0CC/$C56C/$C974/$CA0A/$CA44) */
/* and the others fall back to state $04 (pending, registered in  */
/* `stage_enemy_pending`). See docs/DESCOMPILACAO.md §3.               */
/* ------------------------------------------------------------------ */

/* $D0CC: in BEGINNER ($C104 bit2) the field +$64 is divided by 2. */
static void enemy_d0cc(GaMachine *m, u32 a0) {
    if (m->ram[0xC104] & 0x04)
        m->ram[(a0 + 0x64) & 0xFFFF] >>= 1;
}

/* $D0E0: in BEGINNER, overwrites +$64 with d0. */
static void enemy_d0e0(GaMachine *m, u32 a0, u8 d0) {
    if (m->ram[0xC104] & 0x02)
        m->ram[(a0 + 0x64) & 0xFFFF] = d0;
}

/* $D06C: +$8 = word of the sprite bank table PER SLOT. The `lea
 * $8(pc,d0.w)` of the original (PC = extension word = $D078, +8) points to the
 * table in the OWN ROM at $D080: { $04C0, $04E0, $0500, $0520 } — the base of
 * tiles in the VRAM of each of the 4 enemy slots ($9800/$9C00/$A000/$A400).
 * The port read $FFD080 (P2 RAM, zeroed), left +$8 = 0 and the enemy sprite
 * pointed to empty tiles: the enemy existed and moved, but did not
 * appear. */
static void enemy_d06c(GaMachine *m, u32 a0) {
    u32 d0 = (a0 - 0xFFD100u) & 0xFFFF;
    u32 a1 = 0x0000D080u + ((d0 >> 6) & 0xFFFF);
    ga_write16(m, a0 + 0x08, ga_read16(m, a1));
}

/* $375E: soma pontos. THE DUEL ($C104 bit1): $FE6C += d7.b ($37BA).
 * Arcade: value = d7.b × $37B2[$FE2C] ($379E, mulu.w; table 10 15 20 25
 * 30 30 35 35); d7 bit15 → P1 ($FE74, if $C105 bit1), bit14 → P2 ($FE78, if
 * $C105 bit4). */
static void ga_score_add(GaMachine *m, u16 d7) {
    u16 d6;
    if (m->ram[0xC104] & 0x02) {                               /* $375E/$3764 bne */
        ga_write16(m, 0xFFFE6C, (u16)(ga_read16(m, 0xFFFE6C) + (d7 & 0xFF)));
        return;
    }
    d6 = (u16)((d7 & 0xFF) *                                   /* $379E..$37AE */
               ga_read8(m, 0x37B2u + (u32)(s32)(s16)ga_read16(m, 0xFFFE2C)));
    if ((d7 & 0x8000) && (m->ram[0xC105] & 0x02))             /* $376C/$3772 */
        ga_write16(m, 0xFFFE74, (u16)(ga_read16(m, 0xFFFE74) + d6));   /* $377E */
    if ((d7 & 0x4000) && (m->ram[0xC105] & 0x10))             /* $3782/$3788 */
        ga_write16(m, 0xFFFE78, (u16)(ga_read16(m, 0xFFFE78) + d6));   /* $3794 */
}

/* $D088: points for who killed (a1): +$8000 = P1, +$4000 = P2. The cmpa.l is
 * against $FFFFD000 (lea .w); the port saves $00FFD000 — 24 bits count. */
static u16 enemy_d088(GaMachine *m, u32 a1, u16 d7) {
    u16 d0 = ((a1 & 0xFFFFFFu) == 0xFFD000u) ? 0x8000 : 0x4000;   /* $D088..$D094 */
    (void)m;
    return (u16)(d7 + d0);                                     /* $D098 add.w */
}

/* $D104 (killed by player a1 = +$58 → $D088) and $D112 (fell into the hole or
 * exited → $D0A0: d7*2 + $C000, points to both): decrement $C26C, add
 * points ($375E) and kill the object ($B41C). The ROM only writes the low byte
 * of d7 (move.b #imm,d7); the high byte of the word is what remains — measured
 * as 0 in tests (d7 = $0001 on the attract mode). */
static void enemy_kill_slot(GaMachine *m, u32 a0, int por_jogador, u8 d7b) {
    u16 d7 = d7b;
    ga_write16(m, 0xFFC26C, (u16)(ga_read16(m, 0xFFC26C) - 1));   /* subq.w #1,$C26C */
    if (por_jogador)
        d7 = enemy_d088(m, ga_read32(m, a0 + 0x58), d7);          /* $D108 bsr $D088 */
    else
        d7 = (u16)(d7 + d7 + 0xC000);                              /* $D116 → $D0A0..$D0A6 */
    ga_score_add(m, d7);                                           /* jmp $375E */
    ga_object_kill(m, a0);                                         /* jmp $B41C */
}

/* $D0EE: no BEGINNER, baixa a barra de vida do P2. */
static void enemy_d0ee(GaMachine *m, u8 d3) {
    if (m->ram[0xC104] & 0x02) {
        u8 v = (u8)(m->ram[0xFE8E] - d3);
        if ((s8)v < 0) v = 0;
        m->ram[0xFE8E] = v;
    }
}

static int enemy_ccce_out(GaMachine *m, u32 a0);

/* $C8C6: sets depth velocity to zero when the object is "stuck" to
 * the scene (+$48 bit5/bit1) — except for mounted types $CD/$CE/$CF. */
static void enemy_c8c6(GaMachine *m, u32 a0) {
    u8 t = m->ram[a0 & 0xFFFF];
    if (t == 0xCD || t == 0xCE || t == 0xCF)
        return;
    if ((m->ram[(a0 + 0x48) & 0xFFFF] & 0x20) ||
        (m->ram[(a0 + 0x48) & 0xFFFF] & 0x02))
        ga_write32(m, a0 + 0x30, 0);
}

/* Edge of $C56C ($C6CC..$C6E6 and equivalents): with the floor ahead higher
 * (d7 < +$24) the enemy either "climbs" the small edge (writes +$5E and sets
 * +$46 bit7) or gives up the step. `hard` = branch of $C6EA/$C852/$C896 (zeros
 * +$2C, forces +$30 = $8000 and calls $C8C6); returns 1 when bit7 is set. */
static int enemy_c56c_ledge(GaMachine *m, u32 a0, u16 d7, u16 h, int hard) {
    u8 *f46 = &m->ram[(a0 + 0x46) & 0xFFFF];

    if (!(*f46 & 0x40)) {
        ga_write16(m, a0 + 0x5E, d7);
        if ((u16)(h - d7) < 0x40) {
            *f46 |= 0x80;
            return 1;
        }
    }
    ga_write32(m, a0 + 0x2C, 0);
    if (hard) {
        ga_write32(m, a0 + 0x30, 0x8000);
        enemy_c8c6(m, a0);
    }
    return 0;
}

/* $C5BC..$C8C4: tail of $C56C per direction (0 = top, 1 = top-right,
 * 2 = right, 3 = bottom-right, 4 = bottom, 5 = bottom-left, 6 = left,
 * 7 = top-left). It pins the depth step on the floor IN FRONT:
 * zeros +$30 when the block ahead is higher (d7 < +$24) — this is what keeps the
 * enemy within the walkable strip. Without this tail the enemy walks outside the strip,
 * the $C974 finds the floor below and gravity drops it ("enemy falls"). */
static void enemy_c56c_dir(GaMachine *m, u32 a0) {
    u8 dir = (u8)(m->ram[(a0 + 0x46) & 0xFFFF] & 0x07);
    u16 h = ga_read16(m, a0 + 0x24);
    u16 d7 = 0;

    switch (dir) {
    case 0x00:                                     /* $C69E: cima */
        d7 = ga_stage_bfd6(m, a0, -4, -8, NULL, NULL, NULL);
        if (d7 < h)
            ga_write32(m, a0 + 0x30, 0);
        return;
    case 0x01:                                     /* $C6B8: cima-direita */
        (void)ga_stage_bfbc_d7(m, a0, 0, 8, &d7);
        if (d7 < h)
            (void)enemy_c56c_ledge(m, a0, d7, h, 1);
        d7 = ga_stage_bfd6(m, a0, -4, -8, NULL, NULL, NULL);
        if (d7 < h && ga_read32(m, a0 + 0x2C) != 0)
            ga_write32(m, a0 + 0x30, 0);
        return;
    case 0x02:                                     /* $C71A: direita */
        (void)ga_stage_bfbc_d7(m, a0, 0, 8, &d7);
        if (d7 < h)
            (void)enemy_c56c_ledge(m, a0, d7, h, 1);
        return;
    case 0x03:                                     /* $C75C: baixo-direita */
        (void)ga_stage_bfbc_d7(m, a0, 0, 8, &d7);
        if (d7 < h)
            (void)enemy_c56c_ledge(m, a0, d7, h, 0);
        d7 = ga_stage_bfd6(m, a0, 4, -8, NULL, NULL, NULL);
        if (d7 < h && ga_read32(m, a0 + 0x2C) != 0)
            ga_write32(m, a0 + 0x30, 0);
        return;
    case 0x04:                                     /* $C7B2: baixo */
        d7 = ga_stage_bfd6(m, a0, 4, -8, NULL, NULL, NULL);
        if (d7 < h)
            ga_write32(m, a0 + 0x30, 0);
        return;
    case 0x05:                                     /* $C7CC: baixo-esquerda */
        (void)ga_stage_bfbc_d7(m, a0, 0, -8, &d7);
        if (d7 < h)
            (void)enemy_c56c_ledge(m, a0, d7, h, 0);
        d7 = ga_stage_bfd6(m, a0, 4, -8, NULL, NULL, NULL);
        if (d7 < h && ga_read32(m, a0 + 0x2C) != 0)
            ga_write32(m, a0 + 0x30, 0);
        return;
    case 0x06:                                     /* $C822: esquerda */
        (void)ga_stage_bfbc_d7(m, a0, 0, -8, &d7);
        if (d7 < h)
            (void)enemy_c56c_ledge(m, a0, d7, h, 1);
        return;
    default:                                       /* $C864: cima-esquerda */
        (void)ga_stage_bfbc_d7(m, a0, 0, -8, &d7);
        if (d7 < h)
            (void)enemy_c56c_ledge(m, a0, d7, h, 1);   /* $C896..$C8A2: caminho duro */
        d7 = ga_stage_bfd6(m, a0, -4, -8, NULL, NULL, NULL);
        if (d7 < h && ga_read32(m, a0 + 0x2C) != 0)
            ga_write32(m, a0 + 0x30, 0);
        return;
    }
}

/* $C56C: walking speeds from the $C5DE table (8 directions x $66),
 * with the X clamp of $CCCE (out of $70..$1D0 the speed is multiplied
 * by 8 to return to the map) and the tail per direction ($C5BC). */
static void enemy_c56c(GaMachine *m, u32 a0) {
    u8 f = m->ram[(a0 + 0x46) & 0xFFFF];
    if (!(f & 0x08)) {
        ga_write32(m, a0 + 0x2C, 0);
        ga_write32(m, a0 + 0x30, 0);
        return;
    }
    {
        u32 d0 = (u32)(f & 7) << 3;
        u32 d1 = (u32)m->ram[(a0 + 0x66) & 0xFFFF] << 6;
        u32 a1 = 0xC5DEu + d0 + d1;
        u32 v;
        ga_write32(m, a0 + 0x30, ga_read32(m, a1));
        v = ga_read32(m, a1 + 4);
        if (enemy_ccce_out(m, a0))
            v <<= 3;
        ga_write32(m, a0 + 0x2C, v);
    }
    enemy_c56c_dir(m, a0);
}

/* $C974: gravidade/aterrissagem do inimigo (d2=0, d3=$FE = -2). */
static void enemy_c974(GaMachine *m, u32 a0) {
    u16 d7 = ga_stage_bfd6(m, a0, 0, -2, NULL, NULL, NULL);
    u16 d0 = ga_read16(m, a0 + 0x24);
    if (d7 > 0x200 && d7 <= d0) {
        /* $C990: `cmpi.w #$0,$34(a0)` — the original compares the HIGH WORD of
         * the 16.16 (not the whole long): with the long, speeds < 1.0 (e.g.,
         * the $2EE0 from the first gravity step) would stick the object to
         * the ground a frame earlier. */
        if ((u16)(ga_read32(m, a0 + 0x34) >> 16) != 0) {
            ga_write16(m, a0 + 0x24, d7);
            ga_write16(m, a0 + 0x18,
                       (u16)(ga_read16(m, a0 + 0x18) + (u16)(d7 - d0)));
        }
        ga_write32(m, a0 + 0x34, 0);
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x40;
        return;
    }
    if (ga_read32(m, a0 + 0x34) == 0) {          /* $C9B6: move.l $34(a0) */
        ga_write32(m, a0 + 0x34, 0x00002EE0u);
        m->ram[(a0 + 0x46) & 0xFFFF] |= 0x40;
    } else {
        ga_write32(m, a0 + 0x34,
                   ga_read32(m, a0 + 0x34) + 0x4000);
    }
}

/* $CA0A: integrates the enemy (+$34/+$30/+$2C) and applies the wall. With +$49
 * bit0 set, the X step passes through the $CC5E strip (and exits). */
static int enemy_cc5e_out(GaMachine *m, s16 d0);
static void enemy_ca0a(GaMachine *m, u32 a0) {
    u32 d0 = ga_read32(m, a0 + 0x34);
    ga_write32(m, a0 + 0x24, ga_read32(m, a0 + 0x24) + d0);
    ga_write32(m, a0 + 0x18, ga_read32(m, a0 + 0x18) + d0);
    d0 = ga_read32(m, a0 + 0x30);
    ga_write32(m, a0 + 0x20, ga_read32(m, a0 + 0x20) + d0);
    ga_write32(m, a0 + 0x18, ga_read32(m, a0 + 0x18) + d0);
    if (m->ram[(a0 + 0x49) & 0xFFFF] & 0x01) {
        s16 d1 = (s16)(ga_read16(m, a0 + 0x1C) +
                       (s16)ga_read16(m, a0 + 0x2C));
        if (enemy_cc5e_out(m, d1))
            return;
    }
    ga_write32(m, a0 + 0x1C, ga_read32(m, a0 + 0x1C) +
               ga_read32(m, a0 + 0x2C));
}

/* $CA44/$CA96: turns the enemy towards the target and swaps the action state. The
 * comparison with the original is against the MASKED value (`andi #$7F`),
 * otherwise the action bit7 (initialized) would be cleared every frame and
 * $F5E4/$F620 would restart the animation instead of integrating/walking. */
static void enemy_ca44(GaMachine *m, u32 a0, u32 a1, u8 idle, u8 walk) {
    if ((s16)ga_read16(m, a0 + 0x1C) > (s16)ga_read16(m, a1 + 0x1C))
        m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
    else
        m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x10)
        return;
    if ((s16)ga_read16(m, a0 + 0x20) < (s16)ga_read16(m, a1 + 0x20)) {
        if ((u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F) != idle)
            ga_write8(m, a0 + 0x42, idle);
    } else if ((u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F) != walk) {
        ga_write8(m, a0 + 0x42, walk);
    }
}

/* $E2FA..$E422: common footer ($E45C) + $D06C. */
static void enemy_init_common(GaMachine *m, u32 a0) {
    ga_write32(m, a0 + 0x74, 0x00069340u);
    ga_write32(m, a0 + 0x6C, 0x00040252u);
    ga_write32(m, a0 + 0x0E, 0x00043646u);
    ga_write32(m, a0 + 0x78, 0x00069166u);
    ga_write16(m, a0 + 0x7C, 0x0070);
    ga_write8(m, a0 + 0x17, 0x20);
    ga_write8(m, a0 + 0x5C, 0x01);
    m->ram[(a0 + 0x48) & 0xFFFF] |= 0x02;
    enemy_d06c(m, a0);
}

/* $F526: footer for types $38..$3E — the art is DIFFERENT ($6D772 -> VRAM,
 * stream table $6D5E0, animation table $71F72, +$5C = 2). The port
 * used the footer $E45C for all types: enemies $38..$3E appeared
 * with frames/art from family $31..$37 and the animation read the wrong table
 * (frames from a bank that wasn't loaded -> wrong tiles). */
static void enemy_init_common_f5(GaMachine *m, u32 a0) {
    ga_write32(m, a0 + 0x74, 0x0006D772u);
    ga_write32(m, a0 + 0x6C, 0x00040252u);
    ga_write32(m, a0 + 0x0E, 0x00071F72u);
    ga_write32(m, a0 + 0x78, 0x0006D5E0u);
    ga_write16(m, a0 + 0x7C, 0x0070);
    ga_write8(m, a0 + 0x17, 0x20);
    ga_write8(m, a0 + 0x5C, 0x02);
    m->ram[(a0 + 0x48) & 0xFFFF] |= 0x02;
    enemy_d06c(m, a0);
}

/* $10CFE: init of type $46 — enters shared AI $E4A6 already in state
 * $34 (or $3C in BEGINNER), with art $790D2/$7A08E whose source is RAM
 * $FF8000 (the boss loaded by $123E of the scene) and +$5C = 4. */
static void enemy_init_46(GaMachine *m, u32 a0, u8 type) {
    if (type == 0x45) {                              /* $10CD6 (tipo $45) */
        ga_write8(m, a0 + 0x64, 0x20);               /* $10CE0 */
        enemy_d0cc(m, a0);                           /* $10CE6 */
        ga_write8(m, a0 + 0x67, 3);                  /* $10CEA */
        ga_write8(m, a0 + 0x66, 1);                  /* $10CF0 */
        ga_write8(m, a0 + 0x4C, 4);                  /* $10CF6, bra $10D3A */
    } else {
        u8 st = 0x34;
        ga_write8(m, a0 + 0x64, 0x18);               /* $10D08 */
        enemy_d0cc(m, a0);                           /* $10D0E */
        enemy_d0e0(m, a0, 0x24);                     /* $10D12/$10D16 */
        ga_write8(m, a0 + 0x67, 3);                  /* $10D1A */
        ga_write8(m, a0 + 0x66, 2);                  /* $10D20 */
        if (m->ram[0xC104] & 0x02)                   /* $10D2C */
            st = 0x3C;                               /* $10D34 */
        ga_write8(m, a0 + 0x4C, st);                 /* $10D26 */
    }
    ga_write32(m, a0 + 0x74, 0x00FF8000u);           /* $10D3A */
    ga_write32(m, a0 + 0x6C, 0x00040252u);           /* $10D42 */
    ga_write32(m, a0 + 0x0E, 0x000790D2u);           /* $10D4A */
    ga_write32(m, a0 + 0x78, 0x0007A08Eu);           /* $10D52 */
    ga_write16(m, a0 + 0x7C, 0x0070);                /* $10D5A */
    ga_write8(m, a0 + 0x17, 0x20);                   /* $10D60 */
    ga_write8(m, a0 + 0x5C, 4);                      /* $10D66 */
    m->ram[(a0 + 0x48) & 0xFFFF] |= 0x02;           /* $10D6C */
    enemy_d06c(m, a0);                               /* $10D72 bra $D06C */
}

/* Enemy init handler: type is the index of the $B76C table ($31..$3E). */
static void enemy_init(GaMachine *m, u32 a0, u8 type) {
    u8 d0e = 0;
    u8 st = 4;

    (void)enemy_d0ee;                        /* usados pelos estados pendentes */
    (void)enemy_d088;

    switch (type) {
    case 0x31: ga_write8(m, a0 + 0x64, 0x10); break;              /* $E2FA */
    case 0x32: ga_write8(m, a0 + 0x64, 0x10);                     /* $E324 */
               ga_write8(m, a0 + 0x67, 1); break;
    case 0x33: ga_write8(m, a0 + 0x64, 0x18); d0e = 0x14;         /* $E34E */
               ga_write8(m, a0 + 0x67, 2);
               ga_write8(m, a0 + 0x66, 1);
               if (m->ram[0xC104] & 0x02) st = 0x38;
               break;
    case 0x34: ga_write8(m, a0 + 0x64, 0x18);                     /* $E38E */
               ga_write8(m, a0 + 0x67, 1);
               ga_write8(m, a0 + 0x66, 1); break;
    case 0x35: ga_write8(m, a0 + 0x64, 0x18); d0e = 0x1A;         /* $E3B8 */
               ga_write8(m, a0 + 0x67, 2);
               ga_write8(m, a0 + 0x66, 1);
               st = (m->ram[0xC104] & 0x02) ? 0x38 : 0x2C;
               break;
    case 0x36: ga_write8(m, a0 + 0x64, 0x20);                     /* $E3F8 */
               ga_write8(m, a0 + 0x67, 2);
               st = 0x30; break;
    case 0x37: ga_write8(m, a0 + 0x64, 0x18); d0e = 0x30;         /* $E422 */
               ga_write8(m, a0 + 0x67, 3);
               ga_write8(m, a0 + 0x66, 1);
               st = (m->ram[0xC104] & 0x02) ? 0x3C : 0x34;
               break;
    case 0x38: ga_write8(m, a0 + 0x64, 0x10); break;              /* $F3C2 */
    case 0x39: ga_write8(m, a0 + 0x64, 0x10);                     /* $F3EC */
               ga_write8(m, a0 + 0x67, 1); break;
    case 0x3A: ga_write8(m, a0 + 0x64, 0x18); d0e = 0x20;         /* $F416 */
               ga_write8(m, a0 + 0x67, 2);
               ga_write8(m, a0 + 0x66, 1);
               if (m->ram[0xC104] & 0x02) st = 0x38;
               break;
    case 0x3B: ga_write8(m, a0 + 0x64, 0x18);                     /* $F456 */
               ga_write8(m, a0 + 0x67, 1);
               ga_write8(m, a0 + 0x66, 1); break;
    case 0x3C: ga_write8(m, a0 + 0x64, 0x18); d0e = 0x1C;         /* $F480 */
               ga_write8(m, a0 + 0x67, 2);
               ga_write8(m, a0 + 0x66, 1);
               st = (m->ram[0xC104] & 0x02) ? 0x38 : 0x2C;
               break;
    case 0x3D: ga_write8(m, a0 + 0x64, 0x20);                     /* $F4C0 */
               ga_write8(m, a0 + 0x67, 2);
               st = 0x30; break;
    case 0x3E: ga_write8(m, a0 + 0x64, 0x18); d0e = 0x20;         /* $F4EA */
               ga_write8(m, a0 + 0x67, 0);
               st = (m->ram[0xC104] & 0x02) ? 0x3C : 0x34;
               break;
    default: break;
    }
    enemy_d0cc(m, a0);                       /* $E30A bsr $D0CC */
    if (d0e) enemy_d0e0(m, a0, d0e);
    ga_write8(m, a0 + 0x4C, st);
    if (type >= 0x38)
        enemy_init_common_f5(m, a0);         /* $F526: own artwork */
    else
        enemy_init_common(m, a0);            /* $E45C */
}

/* ------------------------------------------------------------------ */
/* Helpers da AI: caixa de golpe ($BBF8/$BC42), alvo ($C416/$C4DE),    */
/* animation ($D0AE/$D0BA with the $C17B seat) and talons ($D14C/$D1A0). */
/* ------------------------------------------------------------------ */

/* $BBF8: attacker's box a0 (index d0) against the defender's box buffer in `box` (a3-$180 in normal hit, a3-$178 in $BD42 crash).
 * Returns 1 (carry) on hit. */
static int enemy_attack_box(GaMachine *m, u32 a0, u32 a3, u32 box, u16 d0) {
    s16 dx = (s16)(ga_read16(m, a3 + 0x20) - ga_read16(m, a0 + 0x20));
    u32 a2 = box, a1;
    u16 v;

    m->d0_bbf8 = d0;                                  /* sai em $BC08: d0 intacto */
    if (dx < 0) dx = (s16)-dx;
    if ((u16)dx >= 8) return 0;                       /* $BC04 */
    a1 = ga_read32(m, a0 + 0x6C) + (u16)(d0 << 3);    /* $BC10 lsl.w #3 / adda.l */
    v = (u16)(ga_read16(m, a0 + 0x1C) + ga_read16(m, a1)); a1 += 2;   /* $BC18/$BC1C */
    m->d0_bbf8 = v;
    if (v > ga_read16(m, a2)) return 0;               /* $BC20 bhi */
    v = (u16)(v + ga_read16(m, a1)); a1 += 2;         /* $BC22 */
    m->d0_bbf8 = v;
    if (v < ga_read16(m, a2 + 2)) return 0;           /* $BC26 bcs */
    v = (u16)(ga_read16(m, a0 + 0x18) + ga_read16(m, a1)); a1 += 2;   /* $BC28/$BC2C */
    m->d0_bbf8 = v;
    if (v > ga_read16(m, a2 + 4)) return 0;           /* $BC30 bhi */
    v = (u16)(v + ga_read16(m, a1));                  /* $BC32 */
    m->d0_bbf8 = v;
    if (v < ga_read16(m, a2 + 6)) return 0;           /* $BC36 bcs */
    return 1;                                         /* $BC38: carry */
}


/* $BC5C: enemy hit a0 on player a3. Applies damage to a3 (+$3 bit6
 * = "took hit", +$38 = attacker) and returns 1 on success.
 *
 * ATTENTION: $BC5C is also the path for the PLAYER'S hit on the enemy — the
 * defender's hit window (+$2 bit1) with his attack box
 * (a3-$178, built by $BE78 during the animation) over the attacker's body
 * box (a0[+4] in table a0[+$6C]) marks the ATTACKER as hit
 * ($BD42: +$3 bit6) and closes the window. Without this half, the player's
 * hit would find the box ($BB3E finds target) but not deal damage. */
static int enemy_hit_one_tol(GaMachine *m, u32 a0, u32 a3, u16 tol) {
    u16 d1;

    if (m->ram[a3 & 0xFFFF] == 0) return 0;           /* $BC6E */
    d1 = (u16)((s16)ga_read16(m, a3 + 0x20) - (s16)ga_read16(m, a0 + 0x20));
    if (d1 & 0x8000) d1 = (u16)-(s16)d1;
    if (d1 >= tol) return 0;
    if (m->ram[(a3 + 2) & 0xFFFF] & 0x08) return 0;   /* invulnerable */
    if (m->ram[(a3 + 2) & 0xFFFF] & 0x02) {           /* defensor bloqueando */
        if (m->ram[(a0 + 3) & 0xFFFF] & 0x01) return 0;
        if (enemy_attack_box(m, a0, a3, a3 - 0x178,
                             m->ram[(a0 + 4) & 0xFFFF])) {
            /* $BD42: choque — os dois se empurram */
            ga_write32(m, a3 + 0x38, a0);
            ga_write32(m, a0 + 0x38, a3);
            m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;
            m->ram[(a3 + 3) & 0xFFFF] |= 0x80;
            m->ram[(a0 + 3) & 0xFFFF] |= 0x40;
            if (m->ram[(a3 + 0x44) & 0xFFFF] & 0x01)
                m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;
            else
                m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
            return 1;
        }
    }
    if (m->ram[(a3 + 3) & 0xFFFF] & 0x01) return 0;   /* $BCC6 */
    if (!(m->ram[(a0 + 2) & 0xFFFF] & 0x02)) return 0;/* janela de golpe */
    if (!enemy_attack_box(m, a0, a3, a3 - 0x180,
                          m->ram[(a0 + 5) & 0xFFFF])) return 0;
    ga_write32(m, a3 + 0x38, a0);                     /* $BD0C */
    ga_write32(m, a0 + 0x38, a3);                     /* $BD10 */
    m->ram[(a3 + 2) & 0xFFFF] &= (u8)~0x02;           /* $BD14 */
    /* $BD1A/$BD20 of the ORIGINAL cartridge: the attacker marks "hit" (+$3 bit7,
     * which $D14C uses to close the hit window) and the target "took a hit".
     * The old project dump (trainer, CRC 9A995D1A) replaced this with a
     * `bra.b` that skips both marks (invincibility). */
    m->ram[(a0 + 3) & 0xFFFF] |= 0x80;                /* $BD1A bset #7,$3(a0) */
    m->ram[(a3 + 3) & 0xFFFF] |= 0x40;                /* $BD20 bset #6,$3(a3) */
    if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)
        m->ram[(a3 + 0x44) & 0xFFFF] &= (u8)~0x01;
    else
        m->ram[(a3 + 0x44) & 0xFFFF] |= 0x01;
    return 1;
}

/* $BC5C with d2 tolerance of 8 for $BC42. */
static int enemy_hit_one(GaMachine *m, u32 a0, u32 a3) {
    return enemy_hit_one_tol(m, a0, a3, 8);
}

/* $BC42: tests P1 ($D000) and P2 ($D080) with depth range d2=8. */
static void enemy_hit_players(GaMachine *m, u32 a0) {
    enemy_hit_one(m, a0, 0xFFD000u);
    enemy_hit_one(m, a0, 0xFFD080u);
}

/* $BC44: like $BC42 but with d2 = $10 (used by type $1E). */
static void enemy_hit_players_tol16(GaMachine *m, u32 a0) {
    enemy_hit_one_tol(m, a0, 0xFFD000u, 0x10);
    enemy_hit_one_tol(m, a0, 0xFFD080u, 0x10);
}

/* $CDD4: 8-way direction with depth dead zones ($10/$20).
 * Returns code $8..$F (and $C when the target is already wounded) for bits
 * 0-3 of +$46; uses +$48 bit2 (the "alternative route" flag) and +$43 of the target.
 * `d0` = target depth, `d1` = target X, `d2` = object depth, `d3` = object X, `d6` = target X without the $CD40 offset. */
static u8 enemy_dir8_core(GaMachine *m, u32 a0, u32 a1, u16 d0, u16 d1,
                          u16 d2, u16 d3, u16 d6) {
    u16 d4;
    int bit2 = (m->ram[(a0 + 0x48) & 0xFFFF] & 0x04) != 0;

    d4 = (u16)(d0 - 0x10);
    if ((s16)(d4 - d2) >= 0) goto l_ced8;      /* target much deeper */
    d4 = (u16)(d4 + 0x20);
    if ((s16)(d4 - d2) <= 0) goto l_cf20;      /* alvo bem mais raso */
    d4 = (u16)(d1 - 9);
    if ((s16)(d4 - d3) <= 0) goto l_ce3e;
    if (bit2) {                                /* $CDF4: rota alternativa */
        d0 = (u16)(d0 + 2);
        if ((s16)(d0 - d2) < 0) return 0x09;
        d0 = (u16)(d0 - 4);
        if ((s16)(d0 - d2) > 0) return 0x0B;
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x80;
        return (m->ram[(a1 + 0x43) & 0xFFFF] == 0x0C) ? 0x0C : 0x0A;
    }
    return ((s16)(d2 - d0) > 0) ? 0x0B : 0x09;
l_ce3e:
    d4 = (u16)(d4 + 0x10);                     /* d1 + 7 */
    if ((s16)(d4 - d3) <= 0) goto l_ce8e;
    d0 = (u16)(d0 + 2);
    if ((s16)(d0 - d2) < 0) {
        u8 d5 = 0x08;
        if (m->ram[(a1 + 0x43) & 0xFFFF] == 0x0C) d5 = 0x0C;
        return d5;
    }
    d0 = (u16)(d0 - 4);
    if ((s16)(d0 - d2) > 0) return 0x0C;
    {
        u8 d5 = (u8)((m->ram[0xC17B] & 0x07) | 0x08);
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x80;
        if (m->ram[(a1 + 0x43) & 0xFFFF] == 0x0C) d5 = 0x0C;
        return d5;
    }
l_ce8e:
    if (bit2) {                                /* $CEC8: d2 vs d0 original */
        return ((s16)(d2 - d0) > 0) ? 0x0D : 0x0F;
    }
    d0 = (u16)(d0 + 2);
    if ((s16)(d0 - d2) < 0) return 0x0F;
    d0 = (u16)(d0 - 4);
    if ((s16)(d0 - d2) > 0) return 0x0D;
    m->ram[(a0 + 0x48) & 0xFFFF] |= 0x80;
    return (m->ram[(a1 + 0x43) & 0xFFFF] == 0x0C) ? 0x0C : 0x0D;
l_ced8:
    d4 = (u16)(d1 - 7);
    if ((s16)(d4 - d3) < 0) {
        if (!bit2) return 0x0D;
        if ((s16)(d6 - d3) > 0) return 0x0D;
        return 0x0E;
    }
    d4 = (u16)(d4 + 0x10);                     /* d1 + 9 */
    if ((s16)(d4 - d3) > 0) {
        if (bit2) return 0x0B;
        if ((s16)(d6 - d3) > 0) return 0x0A;
        return 0x0B;
    }
    return 0x0C;
l_cf20:
    d4 = (u16)(d1 - 7);
    if ((s16)(d4 - d3) < 0) {
        if (!bit2) return 0x0F;
        if ((s16)(d6 - d3) > 0) return 0x0F;
        return 0x0E;
    }
    d4 = (u16)(d4 + 0x10);
    if ((s16)(d4 - d3) > 0) {
        if (bit2) return 0x09;
        if ((s16)(d6 - d3) > 0) return 0x0A;
        return 0x09;
    }
    return 0x08;
}

static u8 enemy_dir8(GaMachine *m, u32 a0, u32 a1) {
    return enemy_dir8_core(m, a0, a1, ga_read16(m, a1 + 0x20),
                           ga_read16(m, a1 + 0x1C), ga_read16(m, a0 + 0x20),
                           ga_read16(m, a0 + 0x1C), ga_read16(m, a1 + 0x1C));
}

/* $CDB2: writes the direction of $CDD4 in bits 0-3 of +$46. */
static void enemy_cdb2(GaMachine *m, u32 a0, u32 a1) {
    u8 d5 = enemy_dir8(m, a0, a1);
    m->ram[(a0 + 0x46) & 0xFFFF] =
        (u8)((m->ram[(a0 + 0x46) & 0xFFFF] & 0xF0) | d5);
}

/* $CD40: rotates to a1 by adding the X displacement from table $CD92 (index
 * +$5C*4 + (bit2 ? 2 : 0)). */
static void enemy_cd40(GaMachine *m, u32 a0, u32 a1) {
    u32 d0 = (m->ram[(a0 + 0x48) & 0xFFFF] & 0x04) ? 2u : 0u;
    u32 d1 = 7u;
    u32 a2;
    if (m->ram[(a0 + 0x4C) & 0xFFFF] != 0x90)
        d1 = m->ram[(a0 + 0x5C) & 0xFFFF];
    a2 = 0xCD92u + d1 * 4u + d0;
    {
        u16 d1v = (u16)(ga_read16(m, a2) + ga_read16(m, a1 + 0x1C));
        u8 d5 = enemy_dir8_core(m, a0, a1, ga_read16(m, a1 + 0x20), d1v,
                                ga_read16(m, a0 + 0x20),
                                ga_read16(m, a0 + 0x1C),
                                ga_read16(m, a1 + 0x1C));
        m->ram[(a0 + 0x46) & 0xFFFF] =
            (u8)((m->ram[(a0 + 0x46) & 0xFFFF] & 0xF0) | d5);
    }
}

/* $C4BA: distance² (depth, X) between a0 and a1. */
static u32 enemy_dist2(GaMachine *m, u32 a0, u32 a1) {
    s16 dx = (s16)(ga_read16(m, a0 + 0x20) - ga_read16(m, a1 + 0x20));
    s16 dy = (s16)(ga_read16(m, a0 + 0x1C) - ga_read16(m, a1 + 0x1C));
    if (dx < 0) dx = (s16)-dx;
    if (dy < 0) dy = (s16)-dy;
    return (u32)(dx * dx) + (u32)(dy * dy);
}

/* $C4DE: diagonal direction to target a1 (only $9/$B/$D/$F), alternated by
 * bit 0 of +$50 (which $C478 increments on each swap). It is not $CDD4 (8
 * paths with dead zones) — the old port used that one here. */
static u8 enemy_c4de(GaMachine *m, u32 a0, u32 a1) {
    s16 d1 = (s16)ga_read16(m, a1 + 0x1C), d0 = (s16)ga_read16(m, a1 + 0x20);
    s16 d3 = (s16)ga_read16(m, a0 + 0x1C), d2 = (s16)ga_read16(m, a0 + 0x20);
    int alt = m->ram[(a0 + 0x50) & 0xFFFF] & 0x01;
    if (d1 > d3) {                                 /* $C4EE cmp.w / ble $C51A */
        if (d0 > d2)                               /* $C4F2 cmp.w / ble $C508 */
            return alt ? 0x0F : 0x0B;              /* $C4F6..$C502 */
        return alt ? 0x09 : 0x0D;                  /* $C508..$C514 */
    }
    if (d0 > d2)                                   /* $C51A cmp.w / ble $C530 */
        return alt ? 0x0D : 0x09;                  /* $C51E..$C52A */
    return alt ? 0x0B : 0x0F;                      /* $C530..$C53C */
}

/* $C416: chooses the target and stores it in +$58; also arms the cooldown ($56/$51)
 * and the direction ($C4DE). The original compares distances with `blt` and keeps
 * the FARTHEST player when both are alive (console behavior:
 * prevents all enemies from clustering on the same player). */
static int enemy_find_target(GaMachine *m, u32 a0) {
    u32 a1;

    if (m->ram[0xD000] != 0) {                     /* $C41A tst.b $0(a1) */
        a1 = 0xFFD000u;
        if (m->ram[0xD080] != 0) {                 /* $C438 */
            s32 d4 = (s32)enemy_dist2(m, a0, 0xFFD000u);       /* $C43E/$C442 */
            a1 = 0xFFD080u;                        /* $C444 */
            if (!(d4 < (s32)enemy_dist2(m, a0, 0xFFD080u)))   /* $C44C cmp.l / blt */
                a1 = 0xFFD000u;                    /* $C450 */
        }
    } else if (m->ram[0xD080] != 0) {              /* $C420..$C428 */
        a1 = 0xFFD080u;
    } else {
        ga_write32(m, a0 + 0x58, 0);               /* $C42A */
        return 0;
    }
    /* $C456/$C45A: cmpa.l. The ROM stores the pointer as $FFFFDxxx (lea .w) and
     * the port as $00FFDxxx; on the 68000 the high byte of the address does not count. */
    if ((ga_read32(m, a0 + 0x58) & 0xFFFFFFu) != (a1 & 0xFFFFFFu)) {
        ga_write32(m, a0 + 0x58, a1);              /* $C45E: trocou de alvo */
    } else {
        u8 v56 = m->ram[(a0 + 0x56) & 0xFFFF];
        m->ram[(a0 + 0x56) & 0xFFFF] = (u8)(v56 - 1);   /* $C464 subq.b */
        if (v56 != 0) {                            /* $C468 bcs: only explodes from 0 */
            /* $C46A subq.b #1,$51 / bcs $C472 (d5 = 0) / $C470 rts: in both
             * cases we exit WITHOUT choosing again (d5 is not used by anyone). */
            m->ram[(a0 + 0x51) & 0xFFFF]--;
            return 1;
        }
    }
    m->ram[(a0 + 0x50) & 0xFFFF]++;                /* $C478 addq.b */
    m->ram[(a0 + 0x46) & 0xFFFF] =                 /* $C47E andi.b #$F0 / $C484 or.b d5 */
        (u8)((m->ram[(a0 + 0x46) & 0xFFFF] & 0xF0) | enemy_c4de(m, a0, a1));
    {
        /* $C488..$C4A4: d0 = high nibble of $C17B; +$51 = table $C4AA[d0];
         * +$56 = d0*2 + (type AND ROM[$7F])*2. The `and.b $7f.w,d1` reads the ROM at
         * address $7F (= $2C, last byte of level 7 vector) — not the immediate #$7F.
         * Byte arithmetic. */
        u8 d0 = (u8)(m->ram[0xC17B] >> 4);
        u8 d1 = (u8)(m->ram[a0 & 0xFFFF] & ga_read8(m, 0x00007F));
        m->ram[(a0 + 0x51) & 0xFFFF] = ga_read8(m, 0xC4AAu + d0);   /* $C490/$C494 */
        d1 = (u8)(d1 << 1);                        /* $C49E lsl.b */
        d0 = (u8)(d0 << 1);                        /* $C4A0 lsl.b */
        m->ram[(a0 + 0x56) & 0xFFFF] = (u8)(d0 + d1);   /* $C4A2/$C4A4 */
    }
    return 1;
}

/* $86A4/$86B2: only the active bank ($C17B bit0 x bit9 of the address) updates +$A. */
static int enemy_anim_bank_ok(GaMachine *m, u32 a0) {
    int bit9 = (a0 & 0x200u) != 0;
    return bit9 == (int)(m->ram[0xC17B] & 1u);
}

/* $D0AE -> $86CE: restarts the d0 animation (with the $C17B bank). */
static void enemy_anim_set(GaMachine *m, u32 a0, u16 d0) {
    u32 a1;
    m->ram[(a0 + 0x14) & 0xFFFF] = 0;
    ga_write16(m, a0 + 0x72, 0xFFFF);
    a1 = stage_anim_entry(m, a0, d0);
    m->ram[(a0 + 0x15) & 0xFFFF] = ga_read8(m, a1 + 3);
    m->ram[(a0 + 0x16) & 0xFFFF] = m->ram[(a0 + 0x15) & 0xFFFF];
    if (!enemy_anim_bank_ok(m, a0))
        return;
    a1 = ga_read32(m, a1 + 4);
    m->ram[(a0 + 5) & 0xFFFF] = ga_read8(m, a1);
    a1++;
    m->ram[(a0 + 0x71) & 0xFFFF] = ga_read8(m, a1);
    a1++;
    ga_write32(m, a0 + 0x0A, a1);
}

/* $D0BA -> $8678: advances the animation d0 of the enemy. Unlike the $85BE of
 * the player: reloads +$16 of +$15 ($8684) and the bank test ($86A6, $C17B
 * bit0 x bit9 of the address) comes AFTER the advance — the counter (+$16) and the frame
 * (+$14) advance EVERY frame; the bank only decides if +$71/+$A are updated.
 * (The old port exited before everything: the animation moved at half the
 * speed.) */
static void enemy_anim_adv(GaMachine *m, u32 a0, u16 d0) {
    u32 a1 = stage_anim_entry(m, a0, d0);              /* $8678 bsr $8716 */
    u8 *f14 = &m->ram[(a0 + 0x14) & 0xFFFF];
    u8 *f16 = &m->ram[(a0 + 0x16) & 0xFFFF];

    if (--*f16 == 0) {                                 /* $867E subq / bne */
        *f16 = m->ram[(a0 + 0x15) & 0xFFFF];           /* $8684 */
        ++*f14;                                        /* $868A */
    }
    if (*f14 >= ga_read8(m, a1 + 2))                   /* $8694 cmp.b / bcs */
        *f14 = 0;                                      /* $869A */
    if (!enemy_anim_bank_ok(m, a0))                    /* $86A6..$86B4 */
        return;
    a1 = ga_read32(m, a1 + 4 + (u32)*f14 * 4u);        /* $86BC/$86BE */
    a1++;                                              /* $86C2: pula o +$5 */
    m->ram[(a0 + 0x71) & 0xFFFF] = ga_read8(m, a1);    /* $86C4 */
    a1++;
    ga_write32(m, a0 + 0x0A, a1);                      /* $86C8 */
}

/* $D0B4 -> $86D2: repositions the animation d0 in the current frame (+$14). */
static void enemy_anim_set_frame(GaMachine *m, u32 a0, u16 d0) {
    u32 a1;
    ga_write16(m, a0 + 0x72, 0xFFFF);
    a1 = stage_anim_entry(m, a0, d0);
    m->ram[(a0 + 0x15) & 0xFFFF] = ga_read8(m, a1 + 3);
    m->ram[(a0 + 0x16) & 0xFFFF] = m->ram[(a0 + 0x15) & 0xFFFF];
    if (!enemy_anim_bank_ok(m, a0))
        return;
    a1 = ga_read32(m, a1 + 4 +
                   (u32)m->ram[(a0 + 0x14) & 0xFFFF] * 4u);
    m->ram[(a0 + 5) & 0xFFFF] = ga_read8(m, a1);
    a1++;
    m->ram[(a0 + 0x71) & 0xFFFF] = ga_read8(m, a1);
    a1++;
    ga_write32(m, a0 + 0x0A, a1);
}

/* $D1A0: returns 1 if the target (+$58) is alive. */
static int enemy_target_alive(GaMachine *m, u32 a0) {
    u32 a1 = ga_read32(m, a0 + 0x58);
    u32 a2 = (a1 == 0xFFD000u) ? 0xFFFE7Eu : 0xFFFE8Eu;
    return m->ram[a2 & 0xFFFF] != 0;
}

/* $D14C: triggers the window abruptly (+$2 bit1) when the animation reaches frame
 * 2; with the target already wounded ($3 bit7), closes the window and marks +$4E bit5. */
static void enemy_d14c(GaMachine *m, u32 a0) {
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x20) return;
    if (m->ram[(a0 + 0x14) & 0xFFFF] != 2) return;
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x80) {
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x20;
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;
    } else {
        m->ram[(a0 + 2) & 0xFFFF] |= 0x02;
    }
}

/* $D17A: like $D14C but without requiring frame 2 (used by aerial attacks
 * of type $3F). */
static void enemy_d17a(GaMachine *m, u32 a0) {
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x20) return;
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x80) {
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x20;
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;
    } else {
        m->ram[(a0 + 2) & 0xFFFF] |= 0x02;
    }
}

/* $D11E: pop-up window in frame 1 (the $D14C is for frame 2; used by
 * type $3F). */
static void enemy_d11e(GaMachine *m, u32 a0) {
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x20) return;
    if (m->ram[(a0 + 0x14) & 0xFFFF] != 1) return;
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x80) {
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x20;
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;
    } else {
        m->ram[(a0 + 2) & 0xFFFF] |= 0x02;
    }
}

/* $CAE8: scales the animation duration (+$15) by the difficulty (+$67). */
static void enemy_cae8(GaMachine *m, u32 a0) {
    u16 d0 = m->ram[(a0 + 0x15) & 0xFFFF];
    u8 d = m->ram[(a0 + 0x67) & 0xFFFF];
    if (d == 3) d0 = (u16)(d0 / 3);
    else if (d == 2) d0 = (u16)(d0 >> 1);
    else if (d == 1) d0 = (u16)((d0 / 3) * 2);
    m->ram[(a0 + 0x15) & 0xFFFF] = (u8)d0;
}

/* ------------------------------------------------------------------ */
/* Helpers do estado $00..$0C: $D052/$CC08/$CB4A/$CF68/$CF86/$CC96/    */
/* $CCB2/$CCCE/$CC5E/$CB08/$BBC6/$C542/$C912/$C9D4/$CA96/$CD1E         */
/* ------------------------------------------------------------------ */

/* $D052: d5 = x(a1) - x(a0), inverted when +$48 bit2 (selected side). */
static s16 enemy_d052(GaMachine *m, u32 a0, u32 a1) {
    s16 d5 = (s16)ga_read16(m, a1 + 0x1C);
    s16 d6 = (s16)ga_read16(m, a0 + 0x1C);
    if (m->ram[(a0 + 0x48) & 0xFFFF] & 0x04)
        return (s16)(d6 - d5);
    return (s16)(d5 - d6);
}

/* $CC08: target lock — if this object is aimed at by $D400/$D480 (via
 * $C800/$C83C) and the unit has +$49 bit7, set +$48 bit0 and +$49 bit6/5. */
static void enemy_cc08(GaMachine *m, u32 a0) {
    if (ga_read32(m, 0xFFC800) == a0 &&
        (m->ram[0xD449] & 0x80)) {
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x01;
        m->ram[(a0 + 0x49) & 0xFFFF] |= 0x40;
        m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x20;
        return;
    }
    if (ga_read32(m, 0xFFC83C) == a0 &&
        (m->ram[0xD4C9] & 0x80)) {
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x01;
        m->ram[(a0 + 0x49) & 0xFFFF] |= 0x20;
        m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x40;
        return;
    }
    m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x01;
}

/* $CB4A: target owner mark (P1/P2) and alternative route ($C704..). */
static void enemy_cb4a(GaMachine *m, u32 a0) {
    u8 *f = &m->ram[(a0 + 0x48) & 0xFFFF];

    if (ga_read32(m, 0xFFC700) == a0) {
        *f |= 0x10; *f &= (u8)~0x08;
        if (m->ram[0xC704]) *f |= 0x04; else *f &= (u8)~0x04;
        return;
    }
    if (ga_read32(m, 0xFFC708) == a0) {
        *f |= 0x10; *f &= (u8)~0x08;
        if (m->ram[0xC70C]) *f |= 0x04; else *f &= (u8)~0x04;
        return;
    }
    if (ga_read32(m, 0xFFC73C) == a0) {
        *f |= 0x08; *f &= (u8)~0x10;
        if (m->ram[0xC740]) *f |= 0x04; else *f &= (u8)~0x04;
        return;
    }
    if (ga_read32(m, 0xFFC744) == a0) {
        *f |= 0x08; *f &= (u8)~0x10;
        if (m->ram[0xC748]) *f |= 0x04; else *f &= (u8)~0x04;
        return;
    }
    *f &= (u8)~0x18;
}

/* $CF68: sets +$48 bit6 when the target depth is less than $10. */
static void enemy_cf68(GaMachine *m, u32 a0, u32 a1) {
    s16 d0 = (s16)(ga_read16(m, a1 + 0x24) - ga_read16(m, a0 + 0x24));
    if (d0 < 0) d0 = (s16)-d0;
    if (d0 < 0x10)
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x40;
}

/* $CF86: distance range (0..5) in table $D002 (10 bytes per +$5C). */
static u16 enemy_cf86(GaMachine *m, u32 a0, u32 a1) {
    s16 d0 = (s16)(ga_read16(m, a1 + 0x1C) - ga_read16(m, a0 + 0x1C));
    u32 d1 = 7u;
    u32 a2;
    if (d0 < 0) d0 = (s16)-d0;
    if (m->ram[(a0 + 0x4C) & 0xFFFF] != 0x90)
        d1 = m->ram[(a0 + 0x5C) & 0xFFFF];
    a2 = 0xD002u + d1 * 10u;
    if (d0 <= (s16)ga_read16(m, a2)) return 0;
    if (d0 <= (s16)ga_read16(m, a2 + 2)) return 5;
    if (d0 <= (s16)ga_read16(m, a2 + 4)) return 1;
    if (d0 <= (s16)ga_read16(m, a2 + 6)) return 2;
    if (d0 <= (s16)ga_read16(m, a2 + 8)) return 3;
    return 4;
}

/* $CC96/$CCB2/$CCCE: action X bands (1 = out of band). In widescreen
 * the SCREEN bands open with xoff: the enemy can still use the extra area
 * instead of stopping at an "invisible wall" 48 px inside the view. */
static int enemy_cc96_out(GaMachine *m, u32 a0) {
    u16 x = ga_read16(m, a0 + 0x1C);
    u16 o = (u16)ga_wide_xoff(m);
    return (x < (u16)(0x0090u - o) || x >= (u16)(0x01B0u + o));
}
static int enemy_ccb2_out(GaMachine *m, u32 a0) {
    u16 x = ga_read16(m, a0 + 0x1C);
    u16 o = (u16)ga_wide_xoff(m);
    return (x < (u16)(0x0098u - o) || x >= (u16)(0x01A8u + o));
}
static int enemy_ccce_out(GaMachine *m, u32 a0) {
    u16 x = ga_read16(m, a0 + 0x1C);
    u16 o = (u16)ga_wide_xoff(m);
    return (x < (u16)(0x0070u - o) || x >= (u16)(0x01D0u + o));
}

/* $CC5E: faixa de X do $CA0A (o BEGINNER estreita a faixa). */
static int enemy_cc5e_out(GaMachine *m, s16 d0) {
    s16 o = (s16)ga_wide_xoff(m);
    if (m->ram[0xC104] & 0x02)
        return (d0 < (s16)(0x0088 - o) || d0 > (s16)(0x01B8 + o));
    return (d0 < (s16)(0x00A0 - o) || d0 > (s16)(0x0190 + o));
}

/* $CB1E: scale d0 by difficulty (+$67). */
static u16 enemy_scale67(GaMachine *m, u32 a0, u16 d0) {
    u8 d = m->ram[(a0 + 0x67) & 0xFFFF];
    if (d == 3) return (u16)(d0 / 3);
    if (d == 2) return (u16)(d0 >> 1);
    if (d == 1) return (u16)((d0 / 3) * 2);
    return d0;
}

/* $CB08: scale +$4F (>= 3) by difficulty. */
static void enemy_cb08(GaMachine *m, u32 a0) {
    u16 d0 = m->ram[(a0 + 0x4F) & 0xFFFF];
    if (d0 < 3) return;
    m->ram[(a0 + 0x4F) & 0xFFFF] = (u8)enemy_scale67(m, a0, d0);
}

/* $BBC6: testa a caixa de golpe (d0) contra P1 e P2; devolve 1 no acerto e
 * guarda o atingido em +$38. */
/* $BBC6: counter for P1 and P2. The d0 of P1 is restored ($BBCA/$BBD0 move);
 * the remaining d0 is the input (hit on P1) or the one from $BBF8 of P2. */
static int enemy_bbc6(GaMachine *m, u32 a0, u16 d0) {
    if (enemy_attack_box(m, a0, 0xFFD000u, 0xFFD000u - 0x180u, d0)) {
        m->d0_bbf8 = d0;                          /* $BBD0 movem restaura d0 */
        ga_write32(m, a0 + 0x38, 0xFFD000u);
        return 1;
    }
    if (enemy_attack_box(m, a0, 0xFFD080u, 0xFFD080u - 0x180u, d0)) {
        ga_write32(m, a0 + 0x38, 0xFFD080u);
        return 1;
    }
    return 0;
}

/* $C542: chooses the target ($C416), checks the X range ($CCCE) and applies the
 * direction $0A/$0E. */
static void enemy_c542(GaMachine *m, u32 a0) {
    enemy_find_target(m, a0);
    if (!enemy_ccce_out(m, a0))
        return;
    {
        u8 d5 = ((u16)ga_read16(m, a0 + 0x1C) >= 0x0100u) ? 0x0E : 0x0A;
        m->ram[(a0 + 0x46) & 0xFFFF] =
            (u8)((m->ram[(a0 + 0x46) & 0xFFFF] & 0xF0) | d5);
    }
}

/* $C912: aterrissagem (usa a amostra d7 do $BFBC e o sinal de +$2C). */
static void enemy_c912(GaMachine *m, u32 a0) {
    u16 d7 = 0;
    (void)ga_stage_bfbc_d7(m, a0, 0,
                           ((s32)ga_read32(m, a0 + 0x2C) < 0) ? -9 : 9, &d7);
    if (d7 <= ga_read16(m, a0 + 0x24))
        ga_write32(m, a0 + 0x2C, 0);
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40) {
        if (d7 < 0x200)
            m->ram[(a0 + 0x46) & 0xFFFF] |= 0x20;
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x20) {
            if ((s32)ga_read32(m, a0 + 0x34) > 0) {
                (void)ga_stage_bfbc_d7(m, a0, 4,
                                       ((s32)ga_read32(m, a0 + 0x2C) < 0) ? -9 : 9,
                                       &d7);
                if (d7 <= ga_read16(m, a0 + 0x24))
                    ga_write32(m, a0 + 0x2C, 0);
            }
        }
    }
    m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x20;
}

/* $C9D4: "pousa" no bloco (+$5E) e zera +$34/bit7. */
static void enemy_c9d4(GaMachine *m, u32 a0) {
    if (m->ram[(a0 + 0x34) & 0xFFFF] & 0x80) {
        ga_write32(m, a0 + 0x34, ga_read32(m, a0 + 0x34) + 0x4000);
        return;
    }
    {
        u16 d7 = ga_read16(m, a0 + 0x5E);
        u16 d0 = ga_read16(m, a0 + 0x24);
        if (d7 > d0) {
            ga_write32(m, a0 + 0x34, ga_read32(m, a0 + 0x34) + 0x4000);
            return;
        }
        ga_write16(m, a0 + 0x24, d7);
        ga_write16(m, a0 + 0x18,
                   (u16)(ga_read16(m, a0 + 0x18) + (u16)(d7 - d0)));
        ga_write32(m, a0 + 0x34, 0);
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x80;
    }
}

/* $CA96: like $CA44 but with actions $40/$44 (used in states $10/$14). */
static void enemy_ca96(GaMachine *m, u32 a0, u32 a1) {
    if ((s16)ga_read16(m, a0 + 0x1C) > (s16)ga_read16(m, a1 + 0x1C))
        m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
    else
        m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x10)
        return;
    if ((s16)ga_read16(m, a0 + 0x20) < (s16)ga_read16(m, a1 + 0x20)) {
        if ((u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F) != 0x40)
            ga_write8(m, a0 + 0x42, 0x40);
    } else if ((u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F) != 0x44) {
        ga_write8(m, a0 + 0x42, 0x44);
    }
}

/* $CD1E: on the right edge (x >= $180) turn left and adjust the
 * direction to $E. */
static int enemy_cd1e(GaMachine *m, u32 a0) {
    if ((u16)ga_read16(m, a0 + 0x1C) < 0x0180u)   /* $CD1E cmpi / bcs $CD3E */
        return 1;                                 /* C = 1 (cmpi loan) */
    m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;         /* $CD26 */
    m->ram[(a0 + 0x46) & 0xFFFF] =
        (u8)((m->ram[(a0 + 0x46) & 0xFFFF] & 0xF0) | 0x0E);   /* $CD2C..$CD36 */
    return 0;                                     /* $CD3A and.w d0,d0: C = 0 */
}

/* ------------------------------------------------------------------ */
/* Action dispatch ($F562) — subset used for move/attack.      */
/* ------------------------------------------------------------------ */

/* $F5E4 (action $00) and $F620 (action $04): animate and integrate; $F5E4 zeroes the vertical speed (d0 = 0), $F620 does not. */
static void enemy_action_walk(GaMachine *m, u32 a0, u8 idx, int walk_flag) {
    u8 a = m->ram[(a0 + 0x42) & 0xFFFF];

    if (!(a & 0x80)) {                         /* $F5E4/$F620 primeira vez */
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x43, 0);
        if (walk_flag)
            m->ram[(a0 + 0x44) & 0xFFFF] |= 0x02;
        else
            m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x02;
        enemy_anim_set(m, a0, idx);
        return;
    }
    enemy_c56c(m, a0);
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) {
        ga_write8(m, a0 + 0x42, 0x0C);         /* $F60A */
    } else {
        enemy_c974(m, a0);
    }
    enemy_ca0a(m, a0);
    enemy_anim_adv(m, a0, idx);
}

/* $FB3A (action $6C): animation $68 stopped (used by arrival of state $04). */
static void enemy_action_idle68(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x43, 0);
        ga_write8(m, a0 + 0x46, 0);
        enemy_anim_set(m, a0, 0x68);
        return;
    }
    enemy_anim_adv(m, a0, 0x68);
}

/* $F734/$F776/$F7B8: the three hits of the sequence ($14/$18/$1C). */
static void enemy_action_swing(GaMachine *m, u32 a0, u8 idx, u8 sub) {
    u16 anim = (idx == 0x18) ? 0x0C : 0x08;

    if (idx != 0x1C && !enemy_target_alive(m, a0)) {
        /* $F738/$F77A: target died -> falls on last hit ($F7B8) */
        idx = 0x1C;
        sub = 5;
        anim = 8;
    }
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        /* $F744/$F786: force 2; $F7C0 (final blow $1C): force 4 */
        ga_write8(m, a0 + 1, (u8)(idx == 0x1C ? 4 : 2));
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;
        ga_write8(m, a0 + 0x43, sub);          /* $F750: 3/4/5 */
        enemy_anim_set(m, a0, anim);           /* $F756/$F798/$F7D4 */
        enemy_cae8(m, a0);
        return;
    }
    enemy_d14c(m, a0);                         /* $F760 */
    if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {   /* $F764: timer do golpe */
        m->ram[(a0 + 0x4F) & 0xFFFF]--;
        if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
            enemy_anim_set(m, a0, anim);       /* $F756: holds the frame */
            enemy_cae8(m, a0);
            return;
        }
    }
    enemy_anim_adv(m, a0, anim);               /* $F770/$F7B2 */
}

/* $F65C (action $08): impulse/sprint — animates $10 and multiplies +$2C by 4
 * (by 8 with +$4E bit1); with +$46 bit7 it becomes action $0C. */
static void enemy_action_run(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x43, 1);
        enemy_anim_set(m, a0, 0x10);
    }
    enemy_c56c(m, a0);
    if (ga_read32(m, a0 + 0x2C) != 0) {
        u32 d0;
        ga_write32(m, a0 + 0x30, 0);
        d0 = ga_read32(m, a0 + 0x2C);
        d0 <<= 2;
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x02)
            d0 <<= 1;
        ga_write32(m, a0 + 0x2C, d0);
    }
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80)
        ga_write8(m, a0 + 0x42, 0x0C);
    else
        enemy_c974(m, a0);
    enemy_ca0a(m, a0);
    enemy_anim_adv(m, a0, ((s16)ga_read16(m, a0 + 0x2C) != 0) ? 0x10 : 0x00);
}

/* $F6BE (action $0C): jump with impulse — animates $64; lands at the end of the timer. */
static void enemy_action_leap(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x43, 2);
        ga_write16(m, a0 + 0x56, 0x10);
        ga_write32(m, a0 + 0x34, 0xFFF80000u);
        ga_write32(m, a0 + 0x30, 0);
        ga_write32(m, a0 + 0x2C, 0x00008000u);
        if ((m->ram[(a0 + 0x46) & 0xFFFF] & 0x07) >= 4)
            ga_write32(m, a0 + 0x2C, 0xFFFF8000u);
        enemy_anim_set(m, a0, 0x64);
    }
    {
        u16 d0 = (u16)(ga_read16(m, a0 + 0x56) - 1);
        if (d0 == 0) {
            enemy_c9d4(m, a0);
            if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x80))
                ga_write8(m, a0 + 0x42, 0);
            enemy_ca0a(m, a0);
        } else {
            ga_write16(m, a0 + 0x56, d0);
        }
    }
    enemy_anim_adv(m, a0, 0x64);
}

/* $F85E (action $24): knockback damage — animates $18; copies the attacker's position mid-fall and at the end passes it to action $28. */
static void enemy_action_hit24(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x56, 0x46);
        ga_write32(m, a0 + 0x34, 0xFFFC0000u);
        ga_write32(m, a0 + 0x30, 0);
        m->ram[(a0 + 0x46) & 0xFFFF] |= 0x40;
        ga_write32(m, a0 + 0x2C, 0x00036000u);
        if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))
            ga_write32(m, a0 + 0x2C, 0xFFFCA000u);
        if (m->ram[(a0 + 0x5C) & 0xFFFF] != 0x01)
            m->ram[(a0 + 0x44) & 0xFFFF] ^= 0x01;   /* $F8A2: bchg */
        enemy_anim_set(m, a0, 0x18);
    }
    {
        u16 d1 = (u16)(ga_read16(m, a0 + 0x56) - 1);
        if (d1 == 0)
            goto l_f910;
        ga_write16(m, a0 + 0x56, d1);
        if (d1 >= 0x39) {
            enemy_anim_adv(m, a0, 0x18);
            return;
        }
        if (d1 >= 0x1D) {
            u32 a1 = ga_read32(m, a0 + 0x38);
            ga_write16(m, a0 + 0x24,
                       (u16)(ga_read16(m, a1 + 0x24) - 0x10));
            ga_write16(m, a0 + 0x18,
                       (u16)(ga_read16(m, a1 + 0x18) - 0x10));
            ga_write16(m, a0 + 0x1C, ga_read16(m, a1 + 0x1C));
            ga_write16(m, a0 + 0x20, ga_read16(m, a1 + 0x20));
            enemy_anim_adv(m, a0, 0x18);
            return;
        }
        if (d1 == 0x1C) {                          /* $F904 cmpi #$1C / bne $F910 */
            enemy_anim_adv(m, a0, 0x18);           /* $F90A/$F90C bra $D0BA */
            return;
        }
    }
l_f910:
    enemy_c912(m, a0);
    enemy_c974(m, a0);
    if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x40))
        ga_write8(m, a0 + 0x42, 0x28);
    else
        enemy_ca0a(m, a0);
    if (m->ram[(a0 + 0x14) & 0xFFFF] != 5)
        enemy_anim_adv(m, a0, 0x18);
    else
        enemy_anim_set_frame(m, a0, 0x18);
}

/* $F940 (action $28): wait on the ground and decide between getting up ($20) and dying
 * ($24) by the sign of life (+$64). */
static void enemy_action_28(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x20;
        ga_write16(m, a0 + 0x56, 0x10);
        enemy_anim_set(m, a0, 0x1C);
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));
    if (ga_read16(m, a0 + 0x56) == 0) {
        if ((s8)m->ram[(a0 + 0x64) & 0xFFFF] > 0) {
            ga_write8(m, a0 + 0x4C, 0x20);
        } else {
            ga_write8(m, a0 + 0x4C, 0x24);
            if (m->ram[(a0 + 0x5C) & 0xFFFF] != 4)          /* $F974 cmpi.b #4,$5C */
                ga_sound_load_driver(m, 0x1E0E8u, 0x1F);    /* $F97C/$F97E jsr $340A */
            else
                ga_sound_load_driver(m, 0x1EAB8u, 0x20);    /* $F986/$F988 jsr $3402 */
        }
    }
    m->ram[(a0 + 0x14) & 0xFFFF] = 1;
    enemy_anim_set_frame(m, a0, 0x1C);
}

/* $F99A (action $2C): final fall — animate $1C, apply gravity and at the end
 * pass to action $28. */
static void enemy_action_2c(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x56, 0x0F);
        ga_write32(m, a0 + 0x34, 0xFFFC0000u);
        ga_write32(m, a0 + 0x30, 0);
        m->ram[(a0 + 0x46) & 0xFFFF] |= 0x40;
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x80;
        ga_write32(m, a0 + 0x2C, 0);
        enemy_ca0a(m, a0);
        ga_write32(m, a0 + 0x2C, 0x00036000u);
        if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))
            ga_write32(m, a0 + 0x2C, 0xFFFCA000u);
        enemy_anim_set(m, a0, 0x1C);
    }
    enemy_c912(m, a0);
    enemy_c974(m, a0);
    if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x40)) {
        ga_write8(m, a0 + 0x42, 0x28);
    } else {
        enemy_ca0a(m, a0);
    }
    {
        u16 d1 = (u16)(ga_read16(m, a0 + 0x56) - 1);
        if (d1 != 0) {
            ga_write16(m, a0 + 0x56, d1);
            enemy_anim_adv(m, a0, 0x1C);
        } else {
            enemy_anim_set_frame(m, a0, 0x1C);
        }
    }
}

/* $FA1E/$FA6E/$FABE (actions $30/$34/$38): wait with timer (+$56) and blink
 * (+$4F); the end sets +$4E bit7. */
static void enemy_action_wait3(GaMachine *m, u32 a0, u8 idx) {
    u16 anim = (idx == 0x30) ? 0x58 : (idx == 0x34) ? 0x5C : 0x60;

    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x56, (idx == 0x34) ? 0x19 : 0x0F);
        ga_write8(m, a0 + 0x4F, (idx == 0x34) ? 0x23 : 0x14);
        enemy_anim_set(m, a0, anim);
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80) {
        enemy_anim_set_frame(m, a0, anim);
        return;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x40) {
        m->ram[(a0 + 0x4F) & 0xFFFF]--;
        if (m->ram[(a0 + 0x4F) & 0xFFFF] == 0)
            m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x80;
        enemy_anim_set_frame(m, a0, anim);
        return;
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));
    if (ga_read16(m, a0 + 0x56) == 0)
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;
    enemy_anim_adv(m, a0, anim);
}

/* $FB5A (action $3C): stick to partner (+$60) — copy position and animate
 * $38/$54; at the end of the timer turn on +$4E bit7. */
static void enemy_action_3c(GaMachine *m, u32 a0) {
    u32 a1 = ga_read32(m, a0 + 0x60);
    u16 anim = (m->ram[(a1 + 0x5C) & 0xFFFF] == 7) ? 0x38 : 0x54;

    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x24, ga_read16(m, a1 + 0x24));
        ga_write16(m, a0 + 0x18, ga_read16(m, a1 + 0x18));
        ga_write16(m, a0 + 0x1C, ga_read16(m, a1 + 0x1C));
        ga_write16(m, a0 + 0x20, ga_read16(m, a1 + 0x20));
        ga_write8(m, a0 + 0x43, 0x12);
        ga_write8(m, a0 + 0x46, 0);
        ga_write16(m, a0 + 0x56, 0x14);
        enemy_anim_set(m, a0, anim);
        return;
    }
    {   /* $FBB8..$FBC0: d1 = +$56 - 1; only WRITE when no zero occurred */
        u16 d1 = (u16)(ga_read16(m, a0 + 0x56) - 1);
        if (d1 == 0) {
            m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x80;          /* $FBC6 */
            enemy_anim_set_frame(m, a0, anim);
        } else {
            ga_write16(m, a0 + 0x56, d1);                  /* $FBC0 */
            enemy_anim_adv(m, a0, anim);
        }
    }
}

/* $FBD4 (actions $40/$44): investment in partner — animates $20/$3C. */
static void enemy_action_40(GaMachine *m, u32 a0) {
    u32 a1 = ga_read32(m, a0 + 0x60);
    u16 anim = (m->ram[(a1 + 0x5C) & 0xFFFF] == 7) ? 0x20 : 0x3C;

    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x43, 0x12);
        m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x02;
        enemy_anim_set(m, a0, anim);
        return;                 /* $FBF8 bra.w $D0AE: the start ends here (actions with bsr.w $D0AE follow to the page) */
    }
    enemy_c56c(m, a0);
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80)
        ga_write8(m, a0 + 0x42, 0x4C);
    else
        enemy_c974(m, a0);
    enemy_ca0a(m, a0);
    enemy_anim_adv(m, a0, anim);
}

/* $FC2C (action $48): as $40 with +$2C cleared and multiplied. */
static void enemy_action_48(GaMachine *m, u32 a0) {
    u32 a1 = ga_read32(m, a0 + 0x60);
    u16 anim = (m->ram[(a1 + 0x5C) & 0xFFFF] == 7) ? 0x20 : 0x3C;

    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x43, 1);
        ga_write32(m, a0 + 0x2C, 0);
        enemy_anim_set(m, a0, anim);
    }
    enemy_c56c(m, a0);
    if (ga_read32(m, a0 + 0x2C) != 0) {
        u32 d0;
        ga_write32(m, a0 + 0x30, 0);
        d0 = ga_read32(m, a0 + 0x2C);
        d0 <<= 2;
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x02)
            d0 <<= 1;
        ga_write32(m, a0 + 0x2C, d0);
    }
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80)
        ga_write8(m, a0 + 0x42, 0x4C);
    else
        enemy_c974(m, a0);
    enemy_ca0a(m, a0);
    enemy_anim_adv(m, a0, anim);
}

/* $FCA2 (action $4C): drop of the invested amount — animates $2C/$48; at the end it becomes $40. */
static void enemy_action_4c(GaMachine *m, u32 a0) {
    u32 a1 = ga_read32(m, a0 + 0x60);
    u16 anim = (m->ram[(a1 + 0x5C) & 0xFFFF] == 7) ? 0x2C : 0x48;

    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x43, 2);
        ga_write16(m, a0 + 0x56, 0x10);
        ga_write32(m, a0 + 0x34, 0xFFF80000u);
        ga_write32(m, a0 + 0x30, 0);
        ga_write32(m, a0 + 0x2C, 0x00008000u);
        if ((m->ram[(a0 + 0x46) & 0xFFFF] & 0x07) >= 4)
            ga_write32(m, a0 + 0x2C, 0xFFFF0000u);
        enemy_anim_set(m, a0, anim);
    }
    {
        u16 d0 = (u16)(ga_read16(m, a0 + 0x56) - 1);
        if (d0 == 0) {
            enemy_c9d4(m, a0);
            if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x80))
                ga_write8(m, a0 + 0x42, 0x40);
            enemy_ca0a(m, a0);
        } else {
            ga_write16(m, a0 + 0x56, d0);
        }
    }
    enemy_anim_adv(m, a0, anim);
}

/* $FD2E (actions $50/$54): staged attack — animate $34, set bit2 of +$49 of
 * partner and open the attack window (+$2 bit1) in frame 3. */
static void enemy_action_50(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        u32 a1;
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 1, 2);                         /* $FD36 */
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;       /* $FD3C */
        ga_write8(m, a0 + 0x43, 0x13);                   /* $FD42 */
        a1 = ga_read32(m, a0 + 0x60);
        m->ram[(a1 + 0x49) & 0xFFFF] |= 0x04;            /* $FD4C bset #2 (o port usava o bit 1) */
        enemy_anim_set(m, a0, 0x34);                     /* $FD52 -> $D0AE */
        return;
    }
    if (!(m->ram[(a0 + 0x4E) & 0xFFFF] & 0x20) &&
        m->ram[(a0 + 0x14) & 0xFFFF] == 3) {             /* $FD60 */
        if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x80))
            m->ram[(a0 + 2) & 0xFFFF] |= 0x02;           /* $FD70 */
        else {
            m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x20;        /* $FD78 */
            m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;      /* $FD7E */
        }
    }
    if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {             /* $FD84 */
        m->ram[(a0 + 0x4F) & 0xFFFF]--;
        if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
            enemy_anim_set(m, a0, 0x34);                 /* $FD52 */
            return;
        }
    }
    enemy_anim_adv(m, a0, 0x34);                         /* $FD90 -> $D0BA */
}

/* $FD96/$FDC6 (actions $58/$5C): variations of the mounted attack — animate $50 and
 * wait for the timer +$4F; +$43 = $14/$15 and partner +$49 bit2. */
static void enemy_action_58(GaMachine *m, u32 a0, u8 sub) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        u32 a1;
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x43, sub);                    /* $FD9E/$FDCE */
        a1 = ga_read32(m, a0 + 0x60);
        m->ram[(a1 + 0x49) & 0xFFFF] |= 0x04;            /* $FDA8/$FDD8 bset #2 (o port usava o bit 1) */
        enemy_anim_set(m, a0, 0x50);                     /* $FDAE/$FDDE */
        return;
    }
    if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {             /* $FDB4/$FDE4 */
        m->ram[(a0 + 0x4F) & 0xFFFF]--;
        if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
            enemy_anim_set(m, a0, 0x50);
            return;
        }
    }
    enemy_anim_adv(m, a0, 0x50);
}

/* $FDF6 (action $60): the knight JUMPS from the mounted partner (the "air
 * thrust" of the pair $46+$4F): +$49 bit3 notifies the mount, rises with $FFFC0000
 * and gravity, and upon landing (the $C974 clears the +$46 bit6) frees the +$4E bit4. */
static void enemy_action_60(GaMachine *m, u32 a0) {
    u32 a1;
    u16 anim;

    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 1, 2);                         /* $FDFE */
        a1 = ga_read32(m, a0 + 0x60);
        m->ram[(a1 + 0x49) & 0xFFFF] |= 0x08;            /* $FE08 */
        ga_write16(m, a0 + 0x56, 0x28);                  /* $FE0E */
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x10;       /* $FE14 bclr #4 (o port usava o bit 2) */
        ga_write32(m, a0 + 0x34, 0xFFFC0000u);           /* $FE1A */
        ga_write32(m, a0 + 0x30, 0);                     /* $FE22 */
        m->ram[(a0 + 0x46) & 0xFFFF] |= 0x40;            /* $FE26 */
        {
            u32 d1 = ga_read32(m, a0 + 0x2C);            /* $FE2C */
            ga_write32(m, a0 + 0x2C, 0);
            enemy_ca0a(m, a0);                           /* $FE34 */
            ga_write32(m, a0 + 0x2C, d1);                /* $FE38 */
        }
        ga_write8(m, a0 + 0x43, 9);                      /* $FE3C */
        a1 = ga_read32(m, a0 + 0x60);
        anim = (m->ram[(a1 + 0x5C) & 0xFFFF] == 7) ? 0x30 : 0x4C;
        enemy_anim_set(m, a0, anim);                     /* $FE52 -> $D0AE */
        return;
    }
    m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;              /* $FE56 */
    if (m->ram[(a0 + 0x14) & 0xFFFF] == 0 &&
        !(m->ram[(a0 + 3) & 0xFFFF] & 0x80))
        m->ram[(a0 + 2) & 0xFFFF] |= 0x02;               /* $FE6C */
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x80)
        ga_write32(m, a0 + 0x2C, 0);                     /* $FE7A */
    enemy_c912(m, a0);                                   /* $FE7E */
    enemy_c974(m, a0);                                   /* $FE82 */
    if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x40))
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x10;            /* $FE90 bset #4 (o port usava o bit 2) */
    else
        enemy_ca0a(m, a0);                               /* $FE98 */
    a1 = ga_read32(m, a0 + 0x60);
    anim = (m->ram[(a1 + 0x5C) & 0xFFFF] == 7) ? 0x30 : 0x4C;
    enemy_anim_set(m, a0, anim);                         /* $FEAC bra $D0AE: restarts (does not advance) */
}

/* $FEB0 (action $70): animation $20/$3C stopped (used by the mounted partner). */
static void enemy_action_70(GaMachine *m, u32 a0) {
    u32 a1 = ga_read32(m, a0 + 0x60);
    u16 anim = (m->ram[(a1 + 0x5C) & 0xFFFF] == 7) ? 0x20 : 0x3C;

    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x43, 0);
        ga_write8(m, a0 + 0x46, 0);
        enemy_anim_set(m, a0, anim);
        return;
    }
    enemy_anim_adv(m, a0, anim);
}

/* $F72E (action $10): publishes animation $64 (used by the groves $4F/$4E). */
static void enemy_action_10(GaMachine *m, u32 a0) {
    enemy_anim_set(m, a0, 0x64);
}

/* $F7DC (action $20): knockdown fall — zero X, apply gravity, animate $14
 * and leave the object on the ground (the integration uses the +$2C saved). */
static void enemy_action_20(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 1, 4);                         /* $F7E4 */
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;       /* $F7EA */
        ga_write16(m, a0 + 0x56, 0x28);                  /* $F7F0 */
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x10;       /* $F7F6 */
        ga_write32(m, a0 + 0x34, 0xFFFC0000u);           /* $F7FC */
        ga_write32(m, a0 + 0x30, 0);                     /* $F804 */
        m->ram[(a0 + 0x46) & 0xFFFF] |= 0x40;            /* $F808 */
        {
            u32 d1 = ga_read32(m, a0 + 0x2C);            /* $F80E */
            ga_write32(m, a0 + 0x2C, 0);
            enemy_ca0a(m, a0);                           /* $F816 */
            ga_write32(m, a0 + 0x2C, d1);                /* $F81A */
        }
        ga_write8(m, a0 + 0x43, 9);                      /* $F81E */
        enemy_anim_set(m, a0, 0x14);                     /* $F824/$F826 bra $D0AE */
        return;                       /* the start frame ends here */
    }
    enemy_d17a(m, a0);                                   /* $F82A */
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x80)                /* $F82E */
        ga_write32(m, a0 + 0x2C, 0);
    enemy_c912(m, a0);                                   /* $F83A */
    enemy_c974(m, a0);                                   /* $F83E */
    if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x40))
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x10;            /* $F84C */
    else
        enemy_ca0a(m, a0);                               /* $F854 */
    enemy_anim_set(m, a0, 0x14);                         /* $F858 */
}

/* $FB0E (action $64): rise from the ground — animates $6C for $28 frames; at the end of
 * the timer, bit7 of +$4E is set (this is what restores state $20 to $04). */
static void enemy_action_64(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x56, 0x28);                  /* $FB16 */
        enemy_anim_set(m, a0, 0x6C);                     /* $FB1C */
    }
    ga_write16(m, a0 + 0x56,
               (u16)(ga_read16(m, a0 + 0x56) - 1));      /* $FB22 */
    if (ga_read16(m, a0 + 0x56) == 0)
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x80;            /* $FB28 */
    enemy_anim_adv(m, a0, 0x6C);                         /* $FB2E */
}

/* $FB34 (action $68): repositions the animation $1C in the current frame (the dead pose, used by state $24). */
static void enemy_action_68(GaMachine *m, u32 a0) {
    enemy_anim_set_frame(m, a0, 0x1C);
}

/* $F562: dispatches the action (+$42 & $7F). Anything not transliterated falls
 * into the walk action and is recorded in `stage_enemy_pending`. */
static void enemy_action(GaMachine *m, u32 a0) {
    u8 a = (u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F);

    switch (a) {
    case 0x00: enemy_action_walk(m, a0, 0, 0); break;      /* $F5E4 */
    case 0x04: enemy_action_walk(m, a0, 4, 1); break;      /* $F620 */
    case 0x08: enemy_action_run(m, a0); break;             /* $F65C */
    case 0x0C: enemy_action_leap(m, a0); break;            /* $F6BE */
    case 0x10: enemy_action_10(m, a0); break;              /* $F72E */
    case 0x14: enemy_action_swing(m, a0, 0x14, 3); break;  /* $F734 */
    case 0x18: enemy_action_swing(m, a0, 0x18, 4); break;  /* $F776 */
    case 0x1C: enemy_action_swing(m, a0, 0x1C, 5); break;  /* $F7B8 */
    case 0x20: enemy_action_20(m, a0); break;              /* $F7DC */
    case 0x24: enemy_action_hit24(m, a0); break;           /* $F85E */
    case 0x28: enemy_action_28(m, a0); break;              /* $F940 */
    case 0x2C: enemy_action_2c(m, a0); break;              /* $F99A */
    case 0x30: enemy_action_wait3(m, a0, 0x30); break;     /* $FA1E */
    case 0x34: enemy_action_wait3(m, a0, 0x34); break;     /* $FA6E */
    case 0x38: enemy_action_wait3(m, a0, 0x38); break;     /* $FABE */
    case 0x3C: enemy_action_3c(m, a0); break;              /* $FB5A */
    case 0x40: case 0x44: enemy_action_40(m, a0); break;   /* $FBD4 */
    case 0x48: enemy_action_48(m, a0); break;              /* $FC2C */
    case 0x4C: enemy_action_4c(m, a0); break;              /* $FCA2 */
    case 0x50: case 0x54: enemy_action_50(m, a0); break;   /* $FD2E */
    case 0x58: enemy_action_58(m, a0, 0x14); break;        /* $FD96 */
    case 0x5C: enemy_action_58(m, a0, 0x15); break;        /* $FDC6 */
    case 0x60: enemy_action_60(m, a0); break;              /* $FDF6 */
    case 0x64: enemy_action_64(m, a0); break;              /* $FB0E */
    case 0x68: enemy_action_68(m, a0); break;              /* $FB34 */
    case 0x6C: enemy_action_idle68(m, a0); break;          /* $FB3A */
    case 0x70: enemy_action_70(m, a0); break;              /* $FEB0 */
    default:
        m->stage_enemy_pending |= 1u << (a >> 2);
        enemy_action_walk(m, a0, 0, 0);
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Estados do despacho $E4A6 ($E4E6/$E83A/$E96C/$EA60 e companhia).    */
/* ------------------------------------------------------------------ */

static void enemy_state00(GaMachine *m, u32 a0);
static void enemy_state04(GaMachine *m, u32 a0);
static void enemy_state08(GaMachine *m, u32 a0);
static void enemy_state0c(GaMachine *m, u32 a0);
static void enemy_state10(GaMachine *m, u32 a0);
static void enemy_state14(GaMachine *m, u32 a0);
static void enemy_state18(GaMachine *m, u32 a0);
static void enemy_state1c(GaMachine *m, u32 a0);
static void enemy_state20(GaMachine *m, u32 a0);
static void enemy_state24(GaMachine *m, u32 a0);
static void enemy_state28(GaMachine *m, u32 a0);
static void enemy_state2c(GaMachine *m, u32 a0);
static void enemy_state30(GaMachine *m, u32 a0);
static void enemy_state34(GaMachine *m, u32 a0);
static void enemy_state38(GaMachine *m, u32 a0);
static void enemy_state3c(GaMachine *m, u32 a0);

/* $E4E6 (state $00): decide/move/attacks. The "blocked" path (bit0 of
 * +$48) checks unit $D400/$D480 and can merge into it (state $28); the
 * normal path chooses P1/P2 ($CB4A), measures distance ($CF68/$CF86) and
 * decides between attack, retreat or pursuit. */
static void enemy_state00(GaMachine *m, u32 a0) {
    u32 a1_unidade = 0;
    GA_TV(m, a0, "state00 $4C", m->ram[(a0 + 0x4C) & 0xFFFF]);
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x6C);
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0xC0;
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x20;
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;
        ga_write16(m, a0 + 0x4A, 0);
        ga_write8(m, a0 + 0x4F, 4);
        return;
    }
    if (ga_read16(m, a0 + 0x24) >= 0x8100) {         /* $E51A */
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    enemy_hit_players(m, a0);                        /* $E52A bsr $BC42 */
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x0C);
        enemy_state0c(m, a0);
        return;
    }
    enemy_cc08(m, a0);                               /* $E548 */
    if (!(m->ram[(a0 + 0x48) & 0xFFFF] & 0x01))
        goto l_e608;
    if (!(m->ram[(a0 + 0x49) & 0xFFFF] & 0x40) &&
        !(m->ram[(a0 + 0x49) & 0xFFFF] & 0x20))
        goto l_e608;
    {   /* $E56A: unit $D400/$D480 — merges into it when it gets close */
        u32 a1 = (m->ram[(a0 + 0x49) & 0xFFFF] & 0x40) ? 0xFFD400u
                                                       : 0xFFD480u;
        a1_unidade = a1;                         /* the a1 of $CC08 follows until $E5FC */
        enemy_cf68(m, a0, a1);                   /* $E56A */
        if (!(m->ram[(a0 + 0x48) & 0xFFFF] & 0x40))
            goto l_e5c8;                         /* $E574 beq $E5C8 (o port ia a $E608) */
        if (!(m->ram[(a0 + 0x48) & 0xFFFF] & 0x80))
            goto l_e5c8;                         /* $E57E beq $E5C8 */
        if (enemy_cf86(m, a0, a1) >= 1)
            goto l_e5c8;                         /* $E58A bcc $E5C8 */
        /* $E58E: troca os ponteiros +$60 e vira o estado $28 */
        ga_write32(m, a0 + 0x60, a1);
        ga_write32(m, a1 + 0x60, a0);
        m->ram[(a1 + 0x49) & 0xFFFF] &= (u8)~0x80;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x02;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x01;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x40;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x80;
        ga_write8(m, a0 + 0x4C, 0x28);
        ga_write8(m, a0 + 0x42, 0x00);
        enemy_action(m, a0);
        return;
    }
l_e5c8:
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x10) {       /* $E5C8 */
        ga_write8(m, a0 + 0x42, 0x00);
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;
    }
    m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x40;
    m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x80;
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) {
        enemy_action(m, a0);
        return;
    }
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40) {
        enemy_action(m, a0);
        return;
    }
    /* $E5FC/$E600: a1 = a UNIT (the $CC08 left it in a1), not the target +$58:
     * the enemy walks to the partner to assemble/fuse. */
    enemy_cdb2(m, a0, a1_unidade);                   /* $E5FC */
    enemy_ca44(m, a0, a1_unidade, 0x00, 0x04);       /* $E600 */
    enemy_action(m, a0);
    return;

l_e608:
    enemy_cb4a(m, a0);                               /* $E608 */
    {
        u32 a1;
        if (m->ram[(a0 + 0x48) & 0xFFFF] & 0x10)
            a1 = 0xFFD000u;
        else if (m->ram[(a0 + 0x48) & 0xFFFF] & 0x08)
            a1 = 0xFFD080u;
        else if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80 ||
                 (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40)) {
            enemy_action(m, a0);
            return;
        } else {
            ga_write8(m, a0 + 0x4C, 0x04);
            enemy_action(m, a0);
            return;
        }
        /* $E644: alvo P1/P2 escolhido */
        GA_TV(m, a0, "e644 a1", a1);
        if (m->ram[(a1 + 3) & 0xFFFF] & 0x01)
            goto l_e720;
        enemy_cf68(m, a0, a1);
        GA_TV(m, a0, "cf68 -> $48", m->ram[(a0 + 0x48) & 0xFFFF]);
        if (!(m->ram[(a0 + 0x48) & 0xFFFF] & 0x40))
            goto l_e720;
        if (!(m->ram[(a0 + 0x48) & 0xFFFF] & 0x80))
            goto l_e720;
        {
            u16 d0 = enemy_cf86(m, a0, a1);
            if (d0 == 3) goto l_e6e0;
            if (d0 == 4) goto l_e7c0;
        }
        /* $E678: ataque corpo a corpo */
        ga_write32(m, a0 + 0x58, a1);
        {
            u16 d0;
            if (m->ram[(a0 + 0x5C) & 0xFFFF] == 2)
                d0 = (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0x5C : 0x60;
            else
                d0 = (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0x48 : 0x4B;
            if (!enemy_attack_box(m, a0, a1, a1 - 0x180u, d0))
                goto l_e7c0;
        }
        /* $E6B8: hit -> sequence of hits */
        ga_write8(m, a0 + 0x4D, 0);
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x40;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x80;
        ga_write8(m, a0 + 0x4C, 0x08);
        ga_write8(m, a0 + 0x42, 0x00);
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;
        enemy_action(m, a0);
        return;

l_e6e0:                                          /* $E6E0: d0 == 3 */
        if (enemy_d052(m, a0, a1) > 0)
            goto l_e720;
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x02;
        goto l_e6ee;
l_e6ee:
        GA_T(m, a0, "e6ee");
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10))   /* $E6EE btst #4,$46 / beq $E75A */
            goto l_e75a;                               /* (also applies to those coming from $E74E) */
        if (enemy_ccb2_out(m, a0)) {
            GA_T(m, a0, "ccb2 carry -> e7c0");
            goto l_e7c0;
        }
        {
            s16 d2 = (s16)(ga_read16(m, a1 + 0x1C) -
                           ga_read16(m, a0 + 0x1C));
            if (d2 < 0) d2 = (s16)-d2;
            GA_TV(m, a0, "e70c d2", d2);
            if (d2 >= 0x62)
                goto l_e75a;
        }
        ga_write8(m, a0 + 0x4D, 1);
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x02;
        goto l_e6be;                                  /* ataca */
l_e720:
        GA_TV(m, a0, "e720 $46", m->ram[(a0 + 0x46) & 0xFFFF]);
        GA_TV(m, a0, "e720 $4E", m->ram[(a0 + 0x4E) & 0xFFFF]);
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) {
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x02;
            m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;
            goto l_e7c0;
        }
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10)) {
            if (enemy_d052(m, a0, a1) < 0)
                goto l_e7c0;
        }
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x02)
            goto l_e6ee;
        if (enemy_cf86(m, a0, a1) != 3)
            goto l_e79e;
l_e75a:
        if (enemy_d052(m, a0, a1) > 0)
            goto l_e768;
        if (enemy_cc96_out(m, a0))
            goto l_e7c0;
l_e768:
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x10)
            goto l_e7c0;
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x02) {
            s16 d2 = (s16)(ga_read16(m, a1 + 0x1C) -
                           ga_read16(m, a0 + 0x1C));
            if (d2 < 0) d2 = (s16)-d2;
            if (d2 < 0x78)
                goto l_e7c0;
        }
        m->ram[(a0 + 0x46) & 0xFFFF] |= 0x10;
        ga_write8(m, a0 + 0x42, 0x08);
        enemy_ca44(m, a0, a1, 0x00, 0x04);
        goto l_e7c0;
l_e79e:
        if (enemy_d052(m, a0, a1) > 0)
            goto l_e7c0;
        if (enemy_cf86(m, a0, a1) != 5)
            goto l_e7c0;
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10))
            goto l_e7c0;
        ga_write8(m, a0 + 0x42, 0x00);
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;
l_e7c0:
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x40;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x80;
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) {
            enemy_action(m, a0);
            return;
        }
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40) {
            enemy_action(m, a0);
            return;
        }
        /* $E7E0: no active player? return to state $04 */
        {
            u32 a6 = 0xFFD000u;
            int tem = 0;
            if (m->ram[a6 & 0xFFFF] != 0 &&
                !(m->ram[(a6 + 2) & 0xFFFF] & 0x08)) {
                tem = 1;
            } else {
                a6 = 0xFFD080u;
                if (m->ram[a6 & 0xFFFF] != 0 &&
                    !(m->ram[(a6 + 2) & 0xFFFF] & 0x08))
                    tem = 1;
            }
            if (!tem) {
                ga_write8(m, a0 + 0x4C, 0x04);
                enemy_action(m, a0);
                return;
            }
        }
        {   /* subq.w #1,$4a / bcc: only explodes when the WORD was 0 */
            u16 v4a = ga_read16(m, a0 + 0x4A);
            ga_write16(m, a0 + 0x4A, (u16)(v4a - 1));
            if (v4a == 0) {
                ga_write16(m, a0 + 0x4A, 2);
                enemy_cd40(m, a0, a1);
            }
        }
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10))
            enemy_ca44(m, a0, a1, 0x00, 0x04);
        enemy_action(m, a0);
        return;

l_e6be:                                          /* $E6BE: enter sequence */
        /* (the `clr.b $4d` is from $E6BA, BEFORE this label: whoever arrives via $E712
         * enters with +$4D = 1, the hitbox sequence running) */
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x40;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x80;
        ga_write8(m, a0 + 0x4C, 0x08);
        ga_write8(m, a0 + 0x42, 0x00);
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;
        enemy_action(m, a0);
    }
}

/* $E83A (state $04): pursues target and attacks; if the hitbox box hits,
 * enter sequence ($08). */
static void enemy_state04(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {      /* $E83A bset / bne */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x6C);                 /* $E842 */
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x20;          /* $E848 */
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;        /* $E84E */
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0xC0;     /* $E854/$E85A */
        /* (without `+$4A = 0`: this is from state $00 init, $E50C) */
    }
    if (ga_read16(m, a0 + 0x24) >= 0x8100) {   /* $E860: caiu do mapa */
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    enemy_hit_players(m, a0);                  /* $E870 bsr $BC42 */
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x40 ||
        m->ram[(a0 + 3) & 0xFFFF] & 0x02) {    /* $E874: levou golpe */
        ga_write8(m, a0 + 0x4C, 0x0C);
        enemy_state0c(m, a0);
        return;
    }
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) { /* $E88E: travado */
        enemy_action(m, a0);
        return;
    }
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40) {
        enemy_action(m, a0);
        return;
    }
    /* $E8A2: choose a living player (P1, else P2) */
    {
        if (!((m->ram[0xD000] != 0 && !(m->ram[0xD002] & 0x08)) ||
              (m->ram[0xD080] != 0 && !(m->ram[0xD082] & 0x08)))) {
            /* $E8D2: no player -> idle $6C */
            if (m->ram[(a0 + 0x42) & 0xFFFF] != 0xEC)
                ga_write8(m, a0 + 0x42, 0x6C);
            enemy_action(m, a0);
            return;
        }
        {
            u16 d0 = (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0x48 : 0x4B;
            if (enemy_bbc6(m, a0, d0)) {       /* $E8F6: caixa contra P1/P2 */
                ga_write8(m, a0 + 0x4D, 0);
                ga_write8(m, a0 + 0x4C, 0x08);
                enemy_action(m, a0);
                return;
            }
        }
    }
    enemy_cc08(m, a0);                         /* $E912 */
    if (!(m->ram[(a0 + 0x48) & 0xFFFF] & 0x01)) {
        enemy_cb4a(m, a0);
        if (!(m->ram[(a0 + 0x48) & 0xFFFF] & 0x10) &&
            !(m->ram[(a0 + 0x48) & 0xFFFF] & 0x08)) {
            /* $E93C */
            enemy_c542(m, a0);
            if (ga_read32(m, a0 + 0x58) == 0)
                ga_write8(m, a0 + 0x42, 0x6C);
            else {
                u32 a1 = ga_read32(m, a0 + 0x58);
                if (m->ram[(a0 + 0x42) & 0xFFFF] != 0x80 &&
                    m->ram[(a0 + 0x42) & 0xFFFF] != 0x84)
                    ga_write8(m, a0 + 0x42, 0x00);
                enemy_ca44(m, a0, a1, 0x00, 0x04);
            }
            enemy_action(m, a0);
            return;
        }
    }
    ga_write8(m, a0 + 0x4C, 0x00);             /* $E932 */
    enemy_action(m, a0);
}

/* $E96C (state $08): attack sequence ($FEEC[+$4D]) with the hitbox
 * enabled on the correct frames. */
static void enemy_state08(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {  /* $E976 */
        u32 a2;
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;
        a2 = 0xFEECu + (u32)m->ram[(a0 + 0x4D) & 0xFFFF] * 4u;
        a2 = ga_read32(m, a2);
        m->ram[(a0 + 0x4E) & 0xFFFF] = ga_read8(m, a2);
        m->ram[(a0 + 0x50) & 0xFFFF] = ga_read8(m, a2 + 1);
        ga_write8(m, a0 + 0x42, ga_read8(m, a2 + 2));
        m->ram[(a0 + 0x4F) & 0xFFFF] = ga_read8(m, a2 + 3);
        ga_write16(m, a0 + 0x56, ga_read16(m, a2 + 4));
        ga_write32(m, a0 + 0x52, a2 + 6);
        enemy_cb08(m, a0);                     /* $E9B2 bsr $CB08 */
        enemy_action(m, a0);
        return;
    }
    if (ga_read16(m, a0 + 0x24) >= 0x8100) {   /* $E9BA */
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x80;    /* $E9CA */
    enemy_hit_players(m, a0);                  /* $E9D0 bsr $BC42 */
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x40 ||
        m->ram[(a0 + 3) & 0xFFFF] & 0x02) {
        ga_write8(m, a0 + 0x4C, 0x0C);         /* $E9E4 */
        enemy_state0c(m, a0);                  /* $E9EA bra $EA60: run the $0C already */
        return;
    }
    {
        int advance = 0;
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x01) {      /* $E9EE */
            if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x10)
                advance = 1;
        } else {                                          /* $EA00 */
            if (m->ram[(a0 + 0x56) & 0xFFFF] ==
                m->ram[(a0 + 0x14) & 0xFFFF] &&
                m->ram[(a0 + 0x16) & 0xFFFF] == 1)
                advance = 1;
        }
        if (advance) {                                    /* $EA24 */
            m->ram[(a0 + 0x50) & 0xFFFF]--;
            if (m->ram[(a0 + 0x50) & 0xFFFF] == 0) {
                ga_write8(m, a0 + 0x4C, 4);               /* $EA2A */
                enemy_action(m, a0);
                return;
            }
            {
                u32 a1 = ga_read32(m, a0 + 0x58);
                if (a1 == 0 || m->ram[(a1 + 0x43) & 0xFFFF] < 0x0D) {
                    ga_write8(m, a0 + 0x4C, 4);           /* $EA2A */
                    enemy_action(m, a0);
                    return;
                }
            }
            {   /* $EA42: next step of script */
                u32 a2 = ga_read32(m, a0 + 0x52);
                ga_write8(m, a0 + 0x42, ga_read8(m, a2));
                ga_write16(m, a0 + 0x56, ga_read16(m, a2 + 2));
                ga_write32(m, a0 + 0x52, a2 + 4);
                enemy_cb08(m, a0);
            }
        }
    }
    enemy_action(m, a0);                       /* $EA5C bra $F562 */
}

/* $EA60 (state $0C): damage reaction — apply attacker's damage (+$1/+$7)
 * to life (+$64), trigger effect, choose animation based on attacker's
 * action and return to $00 at end. */
static void enemy_state0c(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x80;
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;
        goto l_eacc;
    }
    if (ga_read16(m, a0 + 0x24) >= 0x8100) {   /* $EA7C */
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x02) {    /* $EA90: continua levando golpe */
        ga_write8(m, a0 + 0x4C, 0x0C);
        enemy_state0c(m, a0);
        return;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80) { /* $EAA0: walk again */
        ga_write8(m, a0 + 0x4C, 0x00);
        enemy_action(m, a0);
        return;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x40) { /* $EAB4: reavalia o golpe */
        enemy_hit_players(m, a0);
        if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x40)) {
            enemy_action(m, a0);
            return;
        }
    } else {
        /* $EAB8: without bit6 of +$4E the original jumps directly to $F562
         * (action) — the port fell at $EACC and REAPPLIED the damage + restarted the
         * damage action every frame (the enemy "flew away": +$34/+$56
         * zeroed every frame and +$24/+$18 integrating non-stop). */
        enemy_action(m, a0);
        return;
    }
l_eacc:
    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;
    m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x40;
    {
        u32 a1 = ga_read32(m, a0 + 0x38);          /* $EAD8: atacante */
        u8 d0 = m->ram[(a1 + 0x43) & 0xFFFF];
        u16 d1 = 0x2419;
        u8 d7 = 0;

        if (m->ram[(a0 + 3) & 0xFFFF] & 0x02)      /* $EAE4 btst #1,$3 (magia) */
            goto l_ebbe;
        if (d0 == 0x07) {                          /* $EAF2 */
            if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x08)) {
                m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;
                enemy_action(m, a0);
                return;
            }
            m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x08;
            goto l_eb92;
        }
        d1 = 0x2C1A; d7 = 0x95;
        if (d0 == 9 || d0 == 0x0A || d0 == 0x0B || d0 == 0x0C || d0 == 6)
            goto l_eb8c;
        d7 = 0x93;
        if (d0 == 5)
            goto l_eb8c;
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80)
            goto l_eb8c;
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40)
            goto l_eb8c;
        d7 = 0x91;
        if (d0 == 3 || d0 == 4) {
            d1 = 0x300D;
            if (m->ram[(a0 + 0x43) & 0xFFFF] >= 0x0D)
                d1 = 0x340E;
            goto l_eb8c;
        }
        if (d0 == 8) {
            d7 = 0x94;
            d1 = 0x380F;
            if (m->ram[(a0 + 0x43) & 0xFFFF] == 0x0F)
                d1 = 0x3810;
        }
l_eb8c:
        ga_sound_cmd6(m, d7);                      /* $EB8C jsr $34C8 */
l_eb92:
        {
            u8 d3 = m->ram[(a1 + 1) & 0xFFFF];     /* $EB92: dano do atacante */
            enemy_d0ee(m, d3);
            {
                u8 v = (u8)(m->ram[(a0 + 0x64) & 0xFFFF] - d3);
                m->ram[(a0 + 0x64) & 0xFFFF] = v;
                if ((s8)v <= 0 && d1 != 0x2419) {
                    d1 = 0x2C1A; d7 = 0x95;
                    ga_sound_cmd6(m, d7);
                }
            }
        }
        ga_write16(m, a0 + 0x42, d1);              /* $EBB2: action = $2419 etc. */
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;
        enemy_action(m, a0);
        return;
l_ebbe:
        m->ram[(a0 + 0x64) & 0xFFFF] -= m->ram[(a0 + 7) & 0xFFFF];   /* $EBBE/$EBC2 */
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x02;                     /* $EBC6 bclr #1 */
        /* $EBCC bra $EBA0: skip the `bgt` of life and compare the d1 that REMAINED
         * (the move.w #$2419 of $EAEE comes after the jump). Measured in the oracle:
         * d1 = $B3/$B9 (coordinate), never $2419 — the magic always knocks down. */
        d1 = 0x2C1A; d7 = 0x95;                                     /* $EBA6/$EBAA */
        ga_sound_cmd6(m, d7);                                       /* $EBAC */
        ga_write16(m, a0 + 0x42, d1);                               /* $EBB2 */
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;                           /* $EBB6 */
        enemy_action(m, a0);                                        /* $EBBA */
    }
}

/* $EBCE (state $10): like the $00 but with the partner (+$60) and actions
 * $40/$44/$48 (CA96). Used by mounted types. */
static void enemy_state10(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x70);
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0xC0;
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x20;
        ga_write16(m, a0 + 0x4A, 0);
        ga_write8(m, a0 + 0x42, 0x40);
        return;
    }
    if (ga_read16(m, a0 + 0x24) >= 0x8100) {
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    enemy_hit_players(m, a0);
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x1C);
        enemy_state1c(m, a0);
        return;
    }
    enemy_cb4a(m, a0);
    if (!(m->ram[(a0 + 0x48) & 0xFFFF] & 0x10) &&
        !(m->ram[(a0 + 0x48) & 0xFFFF] & 0x08)) {
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80 ||
            (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40)) {
            enemy_action(m, a0);
            return;
        }
        ga_write8(m, a0 + 0x4C, 0x14);
        enemy_action(m, a0);
        return;
    }
    {
        u32 a1 = (m->ram[(a0 + 0x48) & 0xFFFF] & 0x10) ? 0xFFD000u
                                                       : 0xFFD080u;
        u32 a5 = ga_read32(m, a0 + 0x60);
        if (m->ram[(a1 + 3) & 0xFFFF] & 0x01)
            goto l_ed82;
        enemy_cf68(m, a0, a1);
        if (!(m->ram[(a0 + 0x48) & 0xFFFF] & 0x40))
            goto l_ed82;
        if (!(m->ram[(a0 + 0x48) & 0xFFFF] & 0x80))
            goto l_ed82;
        {
            u16 d0 = enemy_cf86(m, a0, a1);
            if (d0 == 3) goto l_ed2a;
            if (d0 == 2) goto l_ed14;
        }
        ga_write32(m, a0 + 0x58, a1);                  /* $ECA2/$ECA4 (a3 = a1) */
        if (m->ram[(a5 + 0x5C) & 0xFFFF] == 7) {       /* $ECAC beq $ECCC */
            /* $ECCC..$ECD8 move.b: d0 vem do $CF86 (move.w #N) → byte alto 0 */
            u16 d0 = (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0x2E : 0x25;
            if (!enemy_attack_box(m, a0, a1, a1 - 0x180, d0))   /* $ECDE jsr $BBF8 */
                goto l_edf2;                           /* $ECE8/$ECEA: a1 = a4 */
            ga_write8(m, a0 + 0x4D, 0);                /* $ECEE clr.b */
        } else if (m->ram[(a5 + 0x5C) & 0xFFFF] == 8)
            ga_write8(m, a0 + 0x4D, 2);
        else
            ga_write8(m, a0 + 0x4D, 3);
        goto l_ecf2;
l_ed14:
        if (m->ram[(a5 + 0x5C) & 0xFFFF] != 9)
            goto l_edf2;
        ga_write8(m, a0 + 0x4D, 3);
        goto l_ecf2;
l_ed2a:
        if (enemy_d052(m, a0, a1) > 0)
            goto l_ed82;
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x02;
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x10)
            goto l_ed38;
        goto l_edb6;
l_ed38:
        if (m->ram[(a5 + 0x5C) & 0xFFFF] == 9) {
            ga_write8(m, a0 + 0x4D, 3);
            goto l_ecf2;
        }
        if (enemy_ccb2_out(m, a0))
            goto l_edf2;
        {
            s16 d2 = (s16)(ga_read16(m, a1 + 0x1C) -
                           ga_read16(m, a0 + 0x1C));
            if (d2 < 0) d2 = (s16)-d2;
            if (d2 >= 0x80)
                goto l_edb6;
        }
        ga_write8(m, a0 + 0x4D, 1);
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x02;
        goto l_ecf2;
l_ed82:
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) {
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x02;
            m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;
            goto l_edf2;
        }
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10)) {
            if (enemy_d052(m, a0, a1) < 0)
                goto l_edf2;
        }
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x02)
            goto l_ed38;
        if (enemy_cf86(m, a0, a1) != 3)
            goto l_edd0;
l_edb6:
        if (enemy_cc96_out(m, a0))
            goto l_edf2;
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10)) {
            m->ram[(a0 + 0x46) & 0xFFFF] |= 0x10;
            ga_write8(m, a0 + 0x42, 0x48);
            enemy_ca96(m, a0, a1);
        }
        goto l_edf2;
l_edd0:
        if (enemy_d052(m, a0, a1) > 0)
            goto l_edf2;
        if (enemy_cf86(m, a0, a1) != 5)
            goto l_edf2;
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10))
            goto l_edf2;
        ga_write8(m, a0 + 0x42, 0x40);
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;
        goto l_edf2;
l_ecf2:
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x40;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x80;
        ga_write8(m, a0 + 0x4C, 0x18);
        ga_write8(m, a0 + 0x42, 0x40);
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;
        enemy_action(m, a0);
        return;
l_edf2:
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x40;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x80;
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) {
            enemy_action(m, a0);
            return;
        }
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40) {
            enemy_action(m, a0);
            return;
        }
        {
            u32 a6;
            int tem = 0;
            if (m->ram[0xD000] != 0 && !(m->ram[0xD002] & 0x08)) {
                a6 = 0xFFD000u; tem = 1;
            } else if (m->ram[0xD080] != 0 && !(m->ram[0xD082] & 0x08)) {
                a6 = 0xFFD080u; tem = 1;
            } else {
                a6 = 0;
            }
            (void)a6;
            if (!tem) {
                ga_write8(m, a0 + 0x4C, 0x14);
                enemy_action(m, a0);
                return;
            }
        }
        {   /* subq.w #1,$4a / bcc: only explodes when the WORD was 0 */
            u16 v4a = ga_read16(m, a0 + 0x4A);
            ga_write16(m, a0 + 0x4A, (u16)(v4a - 1));
            if (v4a == 0) {
                ga_write16(m, a0 + 0x4A, 2);
                enemy_cd40(m, a0, a1);
            }
        }
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10))
            enemy_ca96(m, a0, a1);
        enemy_action(m, a0);
    }
}

/* $EE6C (state $14): like the $04 with the partner (+$60). */
static void enemy_state14(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;
        ga_write8(m, a0 + 0x42, 0x70);
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x20;
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0xC0;
    }
    if (ga_read16(m, a0 + 0x24) >= 0x8100) {
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    enemy_hit_players(m, a0);
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x1C);
        enemy_state1c(m, a0);
        return;
    }
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) {
        enemy_action(m, a0);
        return;
    }
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40) {
        enemy_action(m, a0);
        return;
    }
    {
        int tem = 0;
        if (m->ram[0xD000] != 0 && !(m->ram[0xD002] & 0x08))
            tem = 1;
        else if (m->ram[0xD080] != 0 && !(m->ram[0xD082] & 0x08))
            tem = 1;
        if (!tem) {
            if (m->ram[(a0 + 0x42) & 0xFFFF] != 0xF0)
                ga_write8(m, a0 + 0x42, 0x70);
            enemy_action(m, a0);
            return;
        }
    }
    enemy_cb4a(m, a0);
    if ((m->ram[(a0 + 0x48) & 0xFFFF] & 0x10) ||
        (m->ram[(a0 + 0x48) & 0xFFFF] & 0x08)) {
        ga_write8(m, a0 + 0x4C, 0x10);
        enemy_action(m, a0);
        return;
    }
    enemy_c542(m, a0);
    if (ga_read32(m, a0 + 0x58) == 0)
        ga_write8(m, a0 + 0x42, 0x70);
    else {
        u32 a1 = ga_read32(m, a0 + 0x58);
        if (m->ram[(a0 + 0x42) & 0xFFFF] != 0xC0 &&
            m->ram[(a0 + 0x42) & 0xFFFF] != 0xC4)
            ga_write8(m, a0 + 0x42, 0x40);
        enemy_ca96(m, a0, a1);
    }
    enemy_action(m, a0);
}

/* $EF66 (state $18): partner-specific attack sequence (table $FF08). */
static void enemy_state18(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        u32 a2;
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;
        a2 = 0xFF08u + (u32)m->ram[(a0 + 0x4D) & 0xFFFF] * 4u;
        a2 = ga_read32(m, a2);
        m->ram[(a0 + 0x4E) & 0xFFFF] = ga_read8(m, a2);
        m->ram[(a0 + 0x50) & 0xFFFF] = ga_read8(m, a2 + 1);
        ga_write8(m, a0 + 0x42, ga_read8(m, a2 + 2));
        m->ram[(a0 + 0x4F) & 0xFFFF] = ga_read8(m, a2 + 3);
        ga_write16(m, a0 + 0x56, ga_read16(m, a2 + 4));
        ga_write32(m, a0 + 0x52, a2 + 6);
        enemy_action(m, a0);
        return;
    }
    if (ga_read16(m, a0 + 0x24) >= 0x8100) {
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x80;
    enemy_hit_players(m, a0);
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x1C);
        enemy_state1c(m, a0);
        return;
    }
    {
        int advance = 0;
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x01) {
            if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x10)
                advance = 1;
        } else if (ga_read16(m, a0 + 0x56) == 0) {
            advance = 1;
        } else {
            ga_write16(m, a0 + 0x56,
                       (u16)(ga_read16(m, a0 + 0x56) - 1));
        }
        if (advance) {
            m->ram[(a0 + 0x50) & 0xFFFF]--;
            if (m->ram[(a0 + 0x50) & 0xFFFF] == 0) {
                u32 a1 = ga_read32(m, a0 + 0x60);
                m->ram[(a1 + 0x49) & 0xFFFF] &= (u8)~0x08;
                m->ram[(a1 + 0x49) & 0xFFFF] &= (u8)~0x04;
                ga_write8(m, a0 + 0x4C, 0x10);
                enemy_action(m, a0);
                return;
            }
            {
                u32 a1 = ga_read32(m, a0 + 0x58);
                if (m->ram[(a1 + 0x43) & 0xFFFF] < 0x0D) {
                    u32 a2 = ga_read32(m, a0 + 0x60);
                    m->ram[(a2 + 0x49) & 0xFFFF] &= (u8)~0x08;
                    m->ram[(a2 + 0x49) & 0xFFFF] &= (u8)~0x04;
                    ga_write8(m, a0 + 0x4C, 0x10);
                    enemy_action(m, a0);
                    return;
                }
            }
            {
                u32 a2 = ga_read32(m, a0 + 0x52);
                ga_write8(m, a0 + 0x42, ga_read8(m, a2));
                ga_write16(m, a0 + 0x56, ga_read16(m, a2 + 2));
                ga_write32(m, a0 + 0x52, a2 + 4);
            }
        }
    }
    enemy_action(m, a0);
}

/* $F064 (estado $1C): dano do parceiro montado — tira vida e cai. */
static void enemy_state1c(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        u32 a1;
        u32 a5 = ga_read32(m, a0 + 0x60);
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x02;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x01;
        m->ram[(a5 + 0x49) & 0xFFFF] |= 0x80;
        a1 = ga_read32(m, a0 + 0x38);
        {
            u8 d3 = m->ram[(a1 + 1) & 0xFFFF];
            enemy_d0ee(m, d3);
            if (m->ram[(a0 + 3) & 0xFFFF] & 0x02) {
                m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x02;
                d3 = m->ram[(a0 + 7) & 0xFFFF];
            }
            m->ram[(a0 + 0x64) & 0xFFFF] -= d3;
        }
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x80;
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;
        ga_write16(m, a0 + 0x42, 0x2C1A);
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;
        ga_sound_cmd6(m, 0x95);
        return;
    }
    if (ga_read16(m, a0 + 0x24) >= 0x8100) {
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x02) {
        ga_write8(m, a0 + 0x4C, 0x1C);
        enemy_state1c(m, a0);
        return;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80) {
        ga_write8(m, a0 + 0x4C, 0x00);
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x02;
        enemy_action(m, a0);
        return;
    }
    enemy_action(m, a0);
}

/* $F110 (state $20): stands up from the ground (action $64) and returns to $04. */
static void enemy_state20(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x80;
        ga_write8(m, a0 + 0x42, 0x64);
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;
        enemy_action(m, a0);
        return;
    }
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x02) {
        ga_write8(m, a0 + 0x4C, 0x0C);
        enemy_state0c(m, a0);
        return;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80) {
        ga_write8(m, a0 + 0x4C, 0x04);
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x02;
    }
    enemy_action(m, a0);
}

/* $F15E (estado $24): morte — pisca e mata o objeto ($D104). */
static void enemy_state24(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x68);
        ga_write16(m, a0 + 0x56, 0x28);
        return;
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));
    if (ga_read16(m, a0 + 0x56) == 0) {
        enemy_kill_slot(m, a0, 1, 1);                  /* $F186..$F18E: a1 = +$58, d7 = 1, $D104 */
        return;
    }
    m->ram[(a0 + 2) & 0xFFFF] ^= 0x80;
    enemy_action(m, a0);
}

/* $F192 (state $28): stuck to the partner — action $3C and contact damage. */
static void enemy_state28(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        u32 a1 = ga_read32(m, a0 + 0x60);
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x80;
        ga_write8(m, a0 + 0x42, 0x3C);
        m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;
        if (m->ram[(a1 + 0x44) & 0xFFFF] & 0x01)
            m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
        enemy_action(m, a0);
        return;
    }
    if (ga_read16(m, a0 + 0x24) >= 0x8100) {
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    enemy_hit_players(m, a0);
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x1C);
        enemy_state1c(m, a0);
        return;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80) {
        u32 a1 = ga_read32(m, a0 + 0x60);
        ga_write8(m, a0 + 0x4C, 0x14);
        m->ram[(a1 + 0x49) & 0xFFFF] |= 0x10;
    }
    enemy_action(m, a0);
}

/* $F212 (estado $2C): desmonta — anima $6C e troca a paleta do parceiro. */
static void enemy_state2c(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x6C);
        ga_write8(m, a0 + 0x4F, 1);
        ga_write8(m, a0 + 0x51, 0xFF);
    }
    m->ram[(a0 + 0x4F) & 0xFFFF]--;
    if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
        enemy_action(m, a0);
        return;
    }
    m->ram[(a0 + 0x4F) & 0xFFFF] = 5;
    m->ram[(a0 + 0x51) & 0xFFFF]++;
    if (m->ram[(a0 + 0x51) & 0xFFFF] == 6) {
        if (m->ram[(a0 + 3) & 0xFFFF] & 0x02) {
            ga_write8(m, a0 + 0x4C, 0x0C);
            enemy_state0c(m, a0);
            return;
        }
        ga_write8(m, a0 + 0x4C, 0x04);
        enemy_action(m, a0);
        return;
    }
    {
        u32 a6 = 0x448B2u + (u32)m->ram[(a0 + 0x51) & 0xFFFF] * 0x12u;
        ga_queue_cram(m, &a6);
    }
    enemy_action(m, a0);
}

/* $F27A (state $30): waits $260 frames and goes to $04. */
static void enemy_state30(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x6C);
        m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
        ga_write16(m, a0 + 0x56, 0x260);
        return;
    }
    enemy_hit_players(m, a0);
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x0C);
        enemy_state0c(m, a0);
        return;
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));
    if (ga_read16(m, a0 + 0x56) == 0)
        ga_write8(m, a0 + 0x4C, 0x04);
    enemy_action(m, a0);
}

/* $F2C4 (state $34): mounts the partner $D400/$D480 and switches to $14. */
static void enemy_state34(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        u32 a1 = 0xFFD400u;
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        if (!((u16)ga_read16(m, a0 + 0x1C) == (u16)ga_read16(m, a1 + 0x1C) &&
              (u16)ga_read16(m, a0 + 0x18) == (u16)ga_read16(m, a1 + 0x18)))
            a1 = 0xFFD480u;
        ga_write32(m, a0 + 0x60, a1);
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x02;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x01;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x40;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x80;
        ga_write8(m, a0 + 0x42, 0x3C);
        enemy_action(m, a0);
        return;
    }
    {
        u32 a1 = ga_read32(m, a0 + 0x60);
        ga_write32(m, a1 + 0x60, a0);
        ga_write8(m, a1 + 0x4C, 0);
        m->ram[(a1 + 0x49) & 0xFFFF] &= (u8)~0x80;
        m->ram[(a1 + 0x49) & 0xFFFF] |= 0x10;
        ga_write16(m, a0 + 0x56, 1);
        m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;
        if (m->ram[(a1 + 0x44) & 0xFFFF] & 0x01)
            m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
        enemy_action(m, a0);
        m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
        ga_write8(m, a0 + 0x4C, 0x14);
    }
}

/* $F35E (state $38): retreats along the right edge and returns to $04. */
static void enemy_state38(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x00);
    }
    if (enemy_cd1e(m, a0)) {
        ga_write8(m, a0 + 0x4C, 0x04);
        m->ram[(a0 + 0x49) & 0xFFFF] |= 0x01;
    }
    enemy_action(m, a0);
}

/* $F382 (state $3C): mounts (via $F2CC) and switches to $14/$40. */
static void enemy_state3c(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        u32 a1 = 0xFFD400u;
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        if (!((u16)ga_read16(m, a0 + 0x1C) == (u16)ga_read16(m, a1 + 0x1C) &&
              (u16)ga_read16(m, a0 + 0x18) == (u16)ga_read16(m, a1 + 0x18)))
            a1 = 0xFFD480u;
        ga_write32(m, a0 + 0x60, a1);
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x02;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x01;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x40;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x80;
        ga_write8(m, a0 + 0x42, 0x3C);
        enemy_action(m, a0);
        ga_write8(m, a0 + 0x4F, 1);
        return;
    }
    m->ram[(a0 + 0x4F) & 0xFFFF]--;
    if (m->ram[(a0 + 0x4F) & 0xFFFF] == 0) {
        u32 a1 = ga_read32(m, a0 + 0x60);
        ga_write32(m, a1 + 0x60, a0);
        ga_write8(m, a1 + 0x4C, 0);
        m->ram[(a1 + 0x49) & 0xFFFF] &= (u8)~0x80;
        m->ram[(a1 + 0x49) & 0xFFFF] |= 0x10;
        ga_write16(m, a0 + 0x56, 1);
        m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;
        if (m->ram[(a1 + 0x44) & 0xFFFF] & 0x01)
            m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
        enemy_action(m, a0);
        m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
        ga_write8(m, a0 + 0x4C, 0xBC);
        ga_write8(m, a0 + 0x42, 0x40);
    }
    if (enemy_cd1e(m, a0)) {
        ga_write8(m, a0 + 0x4C, 0x14);
        m->ram[(a0 + 0x49) & 0xFFFF] |= 0x01;
    }
    enemy_action(m, a0);
}

/* AI per frame (family 1): dispatch $E4A6. */
static void enemy_ai1(GaMachine *m, u32 a0) {
    u8 st = (u8)(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x7F);

    switch (st) {
    case 0x00: enemy_state00(m, a0); return;
    case 0x04: enemy_state04(m, a0); return;
    case 0x08: enemy_state08(m, a0); return;
    case 0x0C: enemy_state0c(m, a0); return;
    case 0x10: enemy_state10(m, a0); return;
    case 0x14: enemy_state14(m, a0); return;
    case 0x18: enemy_state18(m, a0); return;
    case 0x1C: enemy_state1c(m, a0); return;
    case 0x20: enemy_state20(m, a0); return;
    case 0x24: enemy_state24(m, a0); return;
    case 0x28: enemy_state28(m, a0); return;
    case 0x2C: enemy_state2c(m, a0); return;
    case 0x30: enemy_state30(m, a0); return;
    case 0x34: enemy_state34(m, a0); return;
    case 0x38: enemy_state38(m, a0); return;
    case 0x3C: enemy_state3c(m, a0); return;
    default:
        m->stage_enemy_pending |= 1u << (st >> 2);
        ga_write8(m, a0 + 0x4C, 4);
        enemy_state04(m, a0);
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Tipo $4F ($1286A) — a MONTARIA do par $46+$4F (onda 4 do Stage 1).  */
/*                                                                     */
/* O init ($12872) arma a arte ($4085A), a caixa ($40252), o $7C = $14 */
/* and enters state $4C = 4. The $46 mounts via state $34 of $E4A6:    */
/* grava em +$60 do $4F o ponteiro do cavaleiro, zera o estado do $4F  */
/* and sets +$49 bit4; from there the $4F follows the knight (copies the     */
/* position in $12A78) and chooses the animation via +$43 of $46.           */
/* ------------------------------------------------------------------ */

/* $12A78: copies the partner's position (+$60) — longs, as in the original. */
static void mount_sync_pos(GaMachine *m, u32 a0) {
    u32 a1 = ga_read32(m, a0 + 0x60);
    ga_write32(m, a0 + 0x24, ga_read32(m, a1 + 0x24));
    ga_write32(m, a0 + 0x18, ga_read32(m, a1 + 0x18));
    ga_write32(m, a0 + 0x1C, ga_read32(m, a1 + 0x1C));
    ga_write32(m, a0 + 0x20, ga_read32(m, a1 + 0x20));
    if (m->ram[(a1 + 0x44) & 0xFFFF] & 0x01)
        m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
    else
        m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;
}

/* $12AB4: sub-dispatch of the mount action (+$42 & $7F). */
static void mount_action(GaMachine *m, u32 a0) {
    switch ((u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F)) {
    case 0x00: {                                   /* $12ADE: parado/andando */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x15, 0x14);
            ga_write8(m, a0 + 0x16, 0x14);
            m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x02;
            ga_write16(m, a0 + 0x12, 0);
            anim_tbl_reset(m, a0, 1);              /* $12B00 bra $D0C0 */
            return;
        }
        {
            u32 a1 = ga_read32(m, a0 + 0x60);
            if (m->ram[(a1 + 0x43) & 0xFFFF] != 0x01) {   /* $12B08 */
                if (m->ram[(a0 + 0x15) & 0xFFFF] == 0x05) {   /* $12B10 */
                    ga_write8(m, a0 + 0x15, 0x14);
                    ga_write8(m, a0 + 0x16, 0x14);
                    anim_tbl_reset(m, a0, 1);      /* $12B24 bra $D0C0 */
                    return;
                }
            } else if (m->ram[(a0 + 0x15) & 0xFFFF] == 0x14) { /* $12B28 */
                ga_write8(m, a0 + 0x15, 0x05);
                ga_write8(m, a0 + 0x16, 0x05);
                anim_tbl_reset(m, a0, 1);          /* $12B3C bra $D0C0 */
                return;
            }
            if (ga_read32(m, a1 + 0x2C) == 0 &&
                ga_read32(m, a1 + 0x30) == 0) {    /* $12B40 */
                anim_tbl_reset(m, a0, 1);          /* $12B3C bra $D0C0 */
                return;
            }
            (void)anim_tbl_advance(m, a0, 1);      /* $12B4C bra $D0C6 */
        }
        return;
    }
    case 0x04:                                     /* $12B50: galope */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x15, 0x05);
            ga_write8(m, a0 + 0x16, 0x05);
            ga_write16(m, a0 + 0x12, 0);
            anim_tbl_reset(m, a0, 1);              /* $12B6C bra $D0C0 */
            return;
        }
        enemy_c56c(m, a0);                         /* $12B70 */
        if (ga_read32(m, a0 + 0x2C) != 0) {        /* $12B74 */
            u32 d0 = ga_read32(m, a0 + 0x2C);
            d0 <<= 3;                              /* x8 ($12B7E-$12B82) */
            ga_write32(m, a0 + 0x2C, d0);
        }
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80)
            ga_write8(m, a0 + 0x42, 0x08);         /* $12B90 */
        else
            enemy_c974(m, a0);                     /* $12B98 */
        enemy_ca0a(m, a0);                         /* $12B9C */
        (void)anim_tbl_advance(m, a0, 1);          /* $12BA0 bra $D0C6 */
        return;
    case 0x08: {                                   /* $12BA4: salto */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write32(m, a0 + 0x34, 0xFFF80000u);
            ga_write32(m, a0 + 0x2C, 0x00012000u);
            if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)
                ga_write32(m, a0 + 0x2C, 0xFFFEE000u);   /* $12BC6 */
            ga_write16(m, a0 + 0x12, 0x000C);
            anim_tbl_reset(m, a0, 1);              /* $12BD4 bra $D0C0 */
            return;
        }
        enemy_c9d4(m, a0);                         /* $12BD8 */
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x80))
            ga_write8(m, a0 + 0x42, 0x04);         /* $12BE6 */
        enemy_ca0a(m, a0);                         /* $12BEC */
        anim_tbl_reset(m, a0, 1);                  /* $12BF0 bra $D0C0 */
        return;
    }
    case 0x0C:                                     /* $12BF4: bra $D0C0 */
        anim_tbl_reset(m, a0, 1);
        return;
    case 0x10:                                     /* $12BF8 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x15, 0x05);
            ga_write8(m, a0 + 0x16, 0x05);
            ga_sound_sfx(m, 0x9A);                 /* $12C0E jsr $3492 */
            ga_write16(m, a0 + 0x12, 0x0008);
            anim_tbl_reset(m, a0, 1);              /* $12C1C bra $D0C0 */
            return;
        }
        (void)anim_tbl_advance(m, a0, 1);          /* $12C20 bra $D0C6 */
        return;
    case 0x14:                                     /* $12C24 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write16(m, a0 + 0x12, 0x000C);
        }
        anim_tbl_reset(m, a0, 1);                  /* $12C38 bra $D0C0 */
        return;
    case 0x18:                                     /* $12C3C */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write16(m, a0 + 0x12, 0x0010);
            anim_tbl_reset(m, a0, 1);              /* $12C4C bra $D0C0 */
            return;
        }
        enemy_c56c(m, a0);                         /* $12C50 */
        enemy_c974(m, a0);                         /* $12C54 */
        enemy_ca0a(m, a0);                         /* $12C58 */
        anim_tbl_reset(m, a0, 1);                  /* $12C5C bra $D0C0 */
        return;
    default:
        m->stage_enemy_pending |= 1u << 3;         /* mount action */
        anim_tbl_reset(m, a0, 1);
        return;
    }
}

/* $1286A: handler do tipo $4F (init + os 5 estados do $4C). */
static void enemy_type4F(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {           /* $1286A bset/beq */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->stage_enemy_inits++;
        ga_write8(m, a0 + 0x17, 0x40);             /* $12872 */
        ga_write32(m, a0 + 0x0E, 0x0004085Au);     /* $12878 */
        ga_write32(m, a0 + 0x6C, 0x00040252u);     /* $12880 */
        ga_write16(m, a0 + 0x7C, 0x0014);          /* $12888 */
        ga_write8(m, a0 + 0x4C, 0x04);             /* $1288E */
        ga_write8(m, a0 + 0x5C, 0x07);             /* $12894 */
        ga_write16(m, 0xFFC26C,
                   (u16)(ga_read16(m, 0xFFC26C) - 1));   /* $1289A */
        return;
    }
    switch ((u8)(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x7F)) {
    case 0x00: {                                   /* $128C2 */
        if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x42, 0);            /* $128CA */
        }
        if (ga_read16(m, a0 + 0x24) >= 0x8100u) {  /* $128D0 */
            ga_object_kill(m, a0);                 /* $128D8 jmp $B41C */
            return;
        }
        if ((m->ram[(a0 + 0x49) & 0xFFFF] & 0x08) ||
            (m->ram[(a0 + 0x49) & 0xFFFF] & 0x04)) {   /* $128DE */
            ga_write8(m, a0 + 0x4C, 0x08);         /* $128EE */
        } else if (!(m->ram[(a0 + 0x49) & 0xFFFF] & 0x80)) {
            u32 a1 = ga_read32(m, a0 + 0x60);      /* $128FE */
            if (ga_read32(m, a1) == 0) {           /* $12902 tst.l (a1) */
                ga_write8(m, a0 + 0x4C, 0x04);     /* $12906 */
                m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x10;
                goto l_state4;
            }
        } else {
            ga_write8(m, a0 + 0x4C, 0x04);         /* $12906 */
            m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x10;
            goto l_state4;
        }
        mount_sync_pos(m, a0);                     /* $12916 */
        mount_action(m, a0);                       /* $1291A bra $12AB4 */
        return;
    }
    case 0x04:                                     /* $1291E */
    l_state4:
        if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
            m->ram[(a0 + 0x49) & 0xFFFF] |= 0x80;  /* $12926 */
            ga_write8(m, a0 + 0x42, 0x18);         /* $1292C */
            ga_write16(m, a0 + 0x56, 0x0180);      /* $12932 */
            return;                                /* $12938 rts */
        }
        if (!(m->ram[(a0 + 0x49) & 0xFFFF] & 0x80)) {   /* $1293A */
            if (m->ram[(a0 + 0x49) & 0xFFFF] & 0x10) {  /* $12942 */
                u32 p = ga_read32(m, a0 + 0x60);
                ga_write8(m, a0 + 0x4C, 0);        /* $1294A */
                if (p == 0xFFD000u || p == 0xFFD080u)
                    m->ram[(a0 + 0x51) & 0xFFFF]++;    /* $12964 */
                mount_action(m, a0);               /* $12968 bra $12AB4 */
                return;
            }
            goto l_state4_tail;
        }
        if ((m->ram[0xC104] & 0x04) ||
            m->ram[(a0 + 0x51) & 0xFFFF] == 0x03) {    /* $1296C */
            m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x80; /* $12982 */
            ga_write8(m, a0 + 0x4C, 0x10);         /* $12988 */
        } else {
            ga_write16(m, a0 + 0x56,
                       (u16)(ga_read16(m, a0 + 0x56) - 1));   /* $1297C */
            if ((s16)ga_read16(m, a0 + 0x56) < 0) {
                m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x80;
                ga_write8(m, a0 + 0x4C, 0x10);     /* $12982 */
            }
        }
    l_state4_tail:
        if (ga_read16(m, a0 + 0x24) >= 0x8100u) {  /* $1298E */
            ga_object_kill(m, a0);
            return;
        }
        mount_action(m, a0);                       /* $1299C bra $12AB4 */
        return;
    case 0x08: {                                   /* $129A0 */
        if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
            if (m->ram[(a0 + 0x49) & 0xFFFF] & 0x08) {
                ga_write8(m, a0 + 0x42, 0x14);     /* $129B2 */
            } else {
                ga_sound_sfx(m, 0x9A);             /* $129BA bsr $3492 */
                ga_write8(m, a0 + 0x42, 0x10);     /* $129C2 */
            }
        }
        if (ga_read16(m, a0 + 0x24) >= 0x8100u) {  /* $129C8 */
            ga_object_kill(m, a0);
            return;
        }
        if (!(m->ram[(a0 + 0x49) & 0xFFFF] & 0x80)) {
            u32 a1 = ga_read32(m, a0 + 0x60);
            if (ga_read32(m, a1) != 0)
                goto l_state8_alive;
        }
        ga_write8(m, a0 + 0x4C, 0x04);             /* $129E6 */
        m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x08;
        m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x04;
        m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x10;
        goto l_state8_tail;
    l_state8_alive:
        if ((m->ram[(a0 + 0x49) & 0xFFFF] & 0x08) ||
            (m->ram[(a0 + 0x49) & 0xFFFF] & 0x04))
            goto l_state8_tail;
        ga_write8(m, a0 + 0x4C, 0);                /* $12A10 */
    l_state8_tail:
        mount_sync_pos(m, a0);                     /* $12A16 */
        mount_action(m, a0);                       /* $12A1A bra $12AB4 */
        return;
    }
    case 0x0C:                                     /* $12A1E */
        if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
            return;                                /* $12A28 rts */
        }
        if (ga_read16(m, a0 + 0x24) >= 0x8100u) {  /* $12A2A */
            ga_object_kill(m, a0);
            return;
        }
        mount_action(m, a0);                       /* $12A38 bra $12AB4 */
        return;
    case 0x10:                                     /* $12A3C */
        if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x42, 0x04);         /* $12A46 */
            ga_write8(m, a0 + 0x46,
                      (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0x0E : 0x0A);
            /* $12A4C-$12A5C: d5 = $E (virado) / $A (normal) */
        }
        if (ga_read16(m, a0 + 0x24) >= 0x8100u ||
            enemy_ccce_out(m, a0)) {               /* $12A60/$12A68 */
            ga_object_kill(m, a0);                 /* $12A72 jmp $B41C */
            return;
        }
        mount_action(m, a0);                       /* $12A6E bra $12AB4 */
        return;
    default:
        m->stage_enemy_pending |= 1u << 4;         /* estado da montaria */
        ga_write8(m, a0 + 0x4C, 4);
        mount_action(m, a0);
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Type $1E ($A6D4) — the "cannon" mounted from wave 3/5 of Stage 1.       */
/*                                                                     */
/* O init ($A740) sorteia o +$3C ($12C..$132), arma a arte $731F2, a   */
/* box $3A194 and the $7C = $10; the frame ($A6DC) attacks the player with the  */
/* $BC44 (tolerance $10), calls $AB6A (direction via X) and $AD3A.   */
/* O sub-dispatch $A794 cobre os estados $00/$04/$08/$0C/$10/$14 e o   */
/* $AB22 releases the projectile type $1D at $D580.                           */
/* ------------------------------------------------------------------ */

/* $374C: long "random" of $C2AE+$400 and advances the frame counter. */
static u32 enemy_rand374c(GaMachine *m) {
    u32 a0 = ga_read32(m, 0xFFC2AE);
    u32 d0 = ga_read32(m, (a0 + 0x400) & 0xFFFF);
    ga_write32(m, 0xFFC2AE, a0 + 4);
    return d0;
}

/* $BF50: box of object a0 against object a3 (depth tolerance
 * d4) using tables +$6C and index +$4; returns carry on intersection. */
static int enemy_bf50(GaMachine *m, u32 a0, u32 a3, u16 d4) {
    u16 z3 = ga_read16(m, a3 + 0x20), z0 = ga_read16(m, a0 + 0x20);
    u16 d0 = (u16)(z3 - z0);                       /* $BF50/$BF54 sub.w */
    u32 a2, a1;
    s16 d2, d3;

    if (z3 < z0) d0 = (u16)-d0;                    /* $BF58 bcc / neg.w (loan) */
    if (d0 >= d4) return 0;                        /* $BF5C cmp.w / bcc $BFB8 */
    a2 = ga_read32(m, a3 + 0x6C) + (u32)m->ram[(a3 + 4) & 0xFFFF] * 8u;
    a1 = ga_read32(m, a0 + 0x6C) + (u32)m->ram[(a0 + 4) & 0xFFFF] * 8u;
    d2 = (s16)(ga_read16(m, a3 + 0x1C) + (s16)ga_read16(m, a2)); a2 += 2;   /* $BF82 (a2)+ */
    d3 = d2;
    d2 = (s16)(d2 + (s16)ga_read16(m, a2)); a2 += 2;                        /* $BF86 (a2)+ */
    {
        s16 e = (s16)(ga_read16(m, a0 + 0x1C) + (s16)ga_read16(m, a1)); a1 += 2;
        if ((u16)e > (u16)d2) return 0;
        e = (s16)(e + (s16)ga_read16(m, a1)); a1 += 2;
        if ((u16)e < (u16)d3) return 0;
    }
    d2 = (s16)(ga_read16(m, a3 + 0x18) + (s16)ga_read16(m, a2)); a2 += 2;
    d3 = d2;
    d2 = (s16)(d2 + (s16)ga_read16(m, a2));
    {
        s16 e = (s16)(ga_read16(m, a0 + 0x18) + (s16)ga_read16(m, a1)); a1 += 2;
        if ((u16)e > (u16)d2) return 0;
        e = (s16)(e + (s16)ga_read16(m, a1));
        if ((u16)e < (u16)d3) return 0;
    }
    return 1;
}

/* $BF40: searches in `a3` (d7+1 slots, stride $80) for the first object that
 * crosses the box of a0 (tolerance d4). Returns 1 with a3 set if found. */
static int enemy_bf40(GaMachine *m, u32 *pa3, u32 a0, u16 d4, int d7) {
    u32 a3 = *pa3;
    for (;;) {
        if (enemy_bf50(m, a0, a3, d4)) {
            *pa3 = a3;
            return 1;
        }
        a3 += 0x80;
        if (d7-- == 0)
            return 0;
    }
}

/* $BAAC..$BAC4: epilogue of the vector -- undo the folds of the octant (exg/not.l). */
static void ba4c_epilogue(u32 *pd0, u32 *pd1, u32 d4) {
    u32 d0 = *pd0, d1 = *pd1;

    if (d4 & 4) { u32 t = d0; d0 = d1; d1 = t; }   /* $BAAC btst #2,d4 / exg.l d0,d1 */
    if (!(d4 & 2)) d1 = ~d1;                       /* $BAB4 btst #1,d4 / not.l d1     */
    if (!(d4 & 1)) d0 = ~d0;                       /* $BABC btst #0,d4 / not.l d0     */
    *pd0 = d0;
    *pd1 = d1;
}

/* $BA4C: 16.16 vector from point (d2,d3) to point (d0,d1), normalized by
 * the major axis and multiplied by the requested scale. Fold bits remain in d4:
 * bit0 = dx<0, bit1 = dy<0, bit2 = axes were swapped (octant).
 * The $BA8E table is indexed by BYTE OFFSET, so d5 is 0 (x1),
 * 4 (x2), 8 (x4), or 12 (/2 with the epilogue applied in the middle, x2 final).
 * Exported for the test to compare it with the ROM via tools/oracle68k.py. */
void ga_ba4c(u32 *pd0, u32 *pd1, u16 d2, u16 d3, u8 d5) {
    u32 d0 = (u16)*pd0, d1 = (u16)*pd1, d4 = 0;

    {
        u32 r = (u16)(d0 - d2);
        if (d0 < d2) { d4 |= 1; r = (u16)~r; }
        d0 = r;
    }
    {
        u32 r = (u16)(d1 - d3);
        if (d1 < d3) { d4 |= 2; r = (u16)~r; }
        d1 = r;
    }
    if (d0 < d1) {
        u32 t = d0; d0 = d1; d1 = t;
        d4 |= 4;
    }
    d0 &= 0xFFFF; d1 &= 0xFFFF;
    if (d0 != 0) {
        d1 = (u32)(((d1 & 0xFFFF) << 16) / d0);   /* divu.w d0,d1 */
        d0 = 0x00010000u;
        d1 &= 0xFFFF;
    }
    /* $BA8A: jmp $ba8e(pc,d5.w) -- the table has 4 entries of 4 bytes
     * ($BA8E/$BA92/$BA96/$BA9A), so d5 is an OFFSET IN BYTES (0,4,8,12).
     * Correction for this round: previously the switch treated d5=4 as the entry
     * $BA9A (which is d5=12), causing errors in callers $A390 and $13268. */
    switch (d5) {
    case 0:                                        /* $BA8E bra $BAAC : x1 */
        break;
    case 4:                                        /* $BA92 bra $BAA8 : x2 */
        d0 <<= 1; d1 <<= 1;
        break;
    case 8:                                        /* $BA96 bra $BAA4 : x4 */
        d0 <<= 2; d1 <<= 2;
        break;
    default:                                       /* $BA9A -> $BA9E : /2, epilogue, x4 */
        d0 >>= 1; d1 >>= 1;
        ba4c_epilogue(&d0, &d1, d4);               /* $BAA2 bsr.b $BAAC */
        d0 <<= 2; d1 <<= 2;
        break;
    }
    ba4c_epilogue(&d0, &d1, d4);                   /* $BAAC..$BAC4 */
    *pd0 = d0;
    *pd1 = d1;
}

/* $AB6A: X direction (left = +5, right = -5). The value
 * is also returned in d0: the $A944 of state $04 uses the d0 of $AB6A (and not the
 * +$2C) to build the +$28 — reading the lower half of +$2C gave 0 and the type $1E
 * never flew, leaving the $C26C stuck and the wave latch unreleased. */
static u16 enemy_ab6a(GaMachine *m, u32 a0) {
    u16 d0 = 5;
    m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;
    if (ga_read16(m, a0 + 0x1C) >= 0x120u) {
        d0 = (u16)-5;
        m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
    }
    ga_write16(m, a0 + 0x2C, d0);
    return d0;
}

/* $AD3A: turns towards the +$2C sign. */
static void enemy_ad3a(GaMachine *m, u32 a0) {
    u32 v = ga_read32(m, a0 + 0x2C);
    if (v == 0)
        return;
    if ((s32)v < 0)
        m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
    else
        m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;
}

/* $AB88: flight/landing (d0 = speed 16.16). Returns carry on landing. */
static int enemy_ab88(GaMachine *m, u32 a0, u32 d0) {
    u16 d7 = 0;

    if (ga_read32(m, a0 + 0x30) != 0)
        ga_write32(m, a0 + 0x30, 0);               /* $AB8E */
    {
        s16 d3 = (s16)((d0 & 0x80000000u) ? -0x10 : 0x10);
        (void)ga_stage_bfbc_d7(m, a0, 0, d3, &d7); /* $AB9E */
        if (d7 < ga_read16(m, a0 + 0x24))
            ga_write32(m, a0 + 0x2C, 0);           /* $ABB0 */
        else
            ga_write32(m, a0 + 0x2C, d0);          /* $ABAA */
    }
    if (m->ram[(a0 + 0x34) & 0xFFFF] & 0x80) {
        ga_write32(m, a0 + 0x34, ga_read32(m, a0 + 0x34) + 0x4000);
    } else {
        int carry = 0;
        d7 = ga_stage_bfd6(m, a0, 0, -8, NULL, NULL, &carry);   /* $ABC2 */
        if (carry)
            goto l_abf4;
        if (ga_read32(m, a0 + 0x34) >= 0x00080000u)
            ga_write32(m, a0 + 0x34, 0x00080000u); /* $ABE0 */
        else
            ga_write32(m, a0 + 0x34,
                       ga_read32(m, a0 + 0x34) + 0x4000);   /* $ABD6 */
    }
    if (ga_read16(m, a0 + 0x24) < 0x8100u)
        return 0;                                  /* $ABF0 */
l_abf4:                                            /* $ABF4: pousa */
    {
        s16 d0w = (s16)(ga_read16(m, a0 + 0x24) - d7);
        if (d0w < 0) d0w = (s16)-d0w;
        ga_write16(m, a0 + 0x18,
                   (u16)(ga_read16(m, a0 + 0x18) + (u16)d0w));
    }
    ga_write16(m, a0 + 0x24, d7);
    ga_write32(m, a0 + 0x34, 0);
    ga_write32(m, a0 + 0x2C, 0);
    m->ram[(a0 + 0x41) & 0xFFFF] &= (u8)~0x02;
    return 1;
}

/* $AC22: bounces off walls/ceiling and lands (+$2C = d0). The original uses `pea
 * $ACA6` as a "return": ALL rts after it fall through to $ACA6. */
static void enemy_ac22(GaMachine *m, u32 a0, u32 d0) {
    u16 d7 = 0;

    if (ga_read16(m, a0 + 0x24) >= 0x8100u) {      /* $AC22 -> $AC1A */
        ga_write16(m, 0xFFC26C, (u16)(ga_read16(m, 0xFFC26C) - 1));
        ga_object_kill(m, a0);
        return;
    }
    ga_write32(m, a0 + 0x2C, d0);
    if (m->ram[(a0 + 0x41) & 0xFFFF] & 0x02) {     /* $AC2E -> $AB88 */
        (void)enemy_ab88(m, a0, d0);
        goto l_aca6;
    }
    if (ga_read32(m, a0 + 0x2C) != 0) {            /* $AC40 */
        /* $AC3E moveq #$F0,d3 = -16; $AC48 bmi / $AC4A neg.l: +16 se +$2C > 0 */
        s16 d3 = (s16)(((s32)ga_read32(m, a0 + 0x2C) < 0) ? -16 : 16);
        (void)ga_stage_bfbc_d7(m, a0, 0, d3, &d7); /* $AC4E */
        /* $BFCC cmp.w $24(a0),d7: Z = d7 equal to the current floor (not d7 = 0) */
        if (d7 == ga_read16(m, a0 + 0x24))         /* $AC52 beq $AC76 */
            goto l_ac76;
        if (d7 < ga_read16(m, a0 + 0x24))
            goto l_ac62;
        if (d7 >= 0x80F0u)
            goto l_ac72;
        goto l_aca6;
    l_ac62:
        if (d7 < 0x7F10u)
            goto l_ac72;
        m->ram[(a0 + 0x41) & 0xFFFF] |= 0x02;
        goto l_acc2;
    l_ac72:
        ga_write32(m, a0 + 0x2C, (u32)-(s32)ga_read32(m, a0 + 0x2C));
    }
l_ac76:
    if (ga_read32(m, a0 + 0x30) != 0) {            /* $AC76 */
        s16 d2 = (s16)((m->ram[(a0 + 0x30) & 0xFFFF] & 0x80) ? -8 : 8);
        (void)ga_stage_bfbc_d7(m, a0, d2, 0, &d7); /* $AC8A */
        if (d7 == ga_read16(m, a0 + 0x24))         /* $AC8E beq $AC98 */
            goto l_aca6;
        if (d7 < ga_read16(m, a0 + 0x24))
            goto l_ac9a;
        if (d7 >= 0x80F0u)
            goto l_aca0;
        goto l_aca6;
    l_ac9a:
        if (d7 >= 0x80F0u)
            goto l_aca6;
    l_aca0:
        ga_write32(m, a0 + 0x30, (u32)-(s32)ga_read32(m, a0 + 0x30));
    }
    goto l_aca6;
l_acc2:                                            /* $ACC2 */
    {
        u32 v = (u32)(u16)(d7 - ga_read16(m, a0 + 0x24));
        s32 d1 = 0, d2 = 0;
        v = (u32)-(s32)(v << 16);
        for (;;) {
            d1 += 0x4000;
            d2 += d1;
            if ((u32)d2 < v)
                continue;
            if ((u32)(d2 - (s32)v) < 0x00080000u)
                continue;
            break;
        }
        ga_write32(m, a0 + 0x34, (u32)-d1);
    }
    return;
l_aca6:                                            /* $ACA6 */
    d7 = ga_stage_bfd6(m, a0, 0, 8, NULL, NULL, NULL);
    if (d7 == ga_read16(m, a0 + 0x24))
        return;
    if (d7 < ga_read16(m, a0 + 0x24))
        return;
    m->ram[(a0 + 0x41) & 0xFFFF] |= 0x02;
    ga_write32(m, a0 + 0x30, 0);
}

/* $A8F6: directional test "reached the point" (d2,d3) with the position of a0. */
static int enemy_a8f6(GaMachine *m, u32 a0, u16 d2, u16 d3) {
    u16 d0 = ga_read16(m, a0 + 0x20);
    u16 d1 = ga_read16(m, a0 + 0x1C);
    u16 d4 = (u16)(d2 - 2), d5 = (u16)(d2 + 2);

    /* C = 1 only inside the box: the carries to $A91E pass through
     * `moveq #0,d7`, which clears the carry. */
    if (d0 < d4) return 0;                         /* $A908 bcs $A91E */
    if (d0 >= d5) return 0;                        /* $A90C bcc $A91E */
    d4 = (u16)(d3 - 2);
    d5 = (u16)(d3 + 2);
    if (d1 < d4) return 0;                         /* $A918 bcs $A91E */
    if (d1 < d5) return 1;                         /* $A91C bcs $A920: C do cmp */
    return 0;                                      /* $A91E moveq #0,d7 */
}

/* $A8D6: finds an object of $D580 that crosses the a0 box and marks it. */
static void enemy_a8d6(GaMachine *m, u32 a0) {
    u32 a3 = 0xFFD580u;
    if (enemy_bf40(m, &a3, a0, 8, 5)) {
        m->ram[(a3 + 0x41) & 0xFFFF] |= 0x01;
        m->ram[(a0 + 0x61) & 0xFFFF]++;
        ga_sound_sfx(m, 0x9C);
    }
}

/* $A822: P1 active -> attacks the position of P2 ($BA4C + $AC22). */
static void enemy_a822(GaMachine *m, u32 a0) {
    if (!(m->ram[0xC105] & 0x02))
        goto l_a864;
    enemy_a8d6(m, a0);
    {
        u16 d2 = (u16)(ga_read16(m, 0xFFD020) + 0x0C);
        u16 d3 = (u16)(ga_read16(m, 0xFFD01C) + 0x12);
        u32 d0, d1;
        if (enemy_a8f6(m, a0, d2, d3))
            goto l_a864;
        d0 = ga_read16(m, a0 + 0x20);
        d1 = ga_read16(m, a0 + 0x1C);
        ga_ba4c(&d0, &d1, d2, d3, 8);
        ga_write32(m, a0 + 0x30, d0);
        ga_write32(m, a0 + 0x2C, d1);
        enemy_ac22(m, a0, d1);
    }
    ga_write16(m, a0 + 0x12, 0);
    enemy_ad3a(m, a0);
    (void)anim_tbl_advance(m, a0, 1);
    return;
l_a864:
    m->ram[(a0 + 0x41) & 0xFFFF] |= 0x01;
    /* $A86A: espera */
    ga_write32(m, a0 + 0x30, 0);
    ga_write32(m, a0 + 0x2C, 0);
    ga_write32(m, a0 + 0x34, 0);
    ga_write8(m, a0 + 0x42, 0x08);
    ga_write16(m, a0 + 0x12, 0x000C);
    ga_write8(m, a0 + 0x15, 9);
    anim_tbl_reset(m, a0, 1);
}

/* $A88C: P2 active -> attacks the position of P1 (without $AD3A). */
static void enemy_a88c(GaMachine *m, u32 a0) {
    if (!(m->ram[0xC105] & 0x10))
        goto l_a8ce;
    enemy_a8d6(m, a0);
    {
        u16 d2 = (u16)(ga_read16(m, 0xFFD0A0) + 0x0C);
        u16 d3 = (u16)(ga_read16(m, 0xFFD09C) - 0x12);
        u32 d0 = ga_read16(m, a0 + 0x20);
        u32 d1 = ga_read16(m, a0 + 0x1C);
        if (enemy_a8f6(m, a0, d2, d3))
            goto l_a8ce;
        ga_ba4c(&d0, &d1, d2, d3, 8);
        ga_write32(m, a0 + 0x30, d0);
        ga_write32(m, a0 + 0x2C, d1);
        enemy_ac22(m, a0, d1);
    }
    (void)anim_tbl_advance(m, a0, 1);
    return;
l_a8ce:
    m->ram[(a0 + 0x41) & 0xFFFF] |= 0x04;
    /* $A86A */
    ga_write32(m, a0 + 0x30, 0);
    ga_write32(m, a0 + 0x2C, 0);
    ga_write32(m, a0 + 0x34, 0);
    ga_write8(m, a0 + 0x42, 0x08);
    ga_write16(m, a0 + 0x12, 0x000C);
    ga_write8(m, a0 + 0x15, 9);
    anim_tbl_reset(m, a0, 1);
}

/* $AB22: releases the projectile type $1D ($1DFF) into a free slot of $D580. */
static void enemy_ab22(GaMachine *m, u32 a0) {
    u32 a5 = magic_free_580(m);
    u16 d0 = 0x1D00;
    if (m->ram[(a0 + 0x41) & 0xFFFF] & 0x80)
        d0 = (u16)(0x1D00 | (u8)~0x00);            /* $AB32 not.b -> $1DFF */
    ga_write16(m, a5, d0);
    ga_write16(m, a5 + 0x18, ga_read16(m, a0 + 0x18));
    ga_write16(m, a5 + 0x24, ga_read16(m, a0 + 0x24));
    ga_write16(m, a5 + 0x20, ga_read16(m, a0 + 0x20));
    ga_write16(m, a5 + 0x1C, ga_read16(m, a0 + 0x1C));
    ga_write32(m, a5 + 0x50,
               (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0xFFFF0000u
                                                     : 0x00010000u);
    ga_write16(m, a5 + 0x34, 0xFFF8);
}

/* $A86A: waits — zeroes velocities and switches to action $08. */
static void enemy_1E_wait(GaMachine *m, u32 a0) {
    ga_write32(m, a0 + 0x30, 0);
    ga_write32(m, a0 + 0x2C, 0);
    ga_write32(m, a0 + 0x34, 0);
    ga_write8(m, a0 + 0x42, 0x08);
    ga_write16(m, a0 + 0x12, 0x000C);
    ga_write8(m, a0 + 0x15, 9);
    anim_tbl_reset(m, a0, 1);
}

/* $A7AC (estado $00): montado/parado, ataca pelas laterais. */
static void enemy_1E_state0(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x15, 4);
        ga_write8(m, a0 + 0x16, 1);
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;
    }
    if (!(m->ram[(a0 + 0x60) & 0xFFFF] & 0x80)) {
        /* $A7CC: without the "partner" (+$60 bit7 clear) it only runs if already
         * stuck to the right edge ($1C >= $190); before that it goes to
         * wait $A86A (state $08). Skipping this test -- as it was --
         * would trap the thief oscillating in $AB6A ($120<->$124) forever: he
         * never entered state $08, never fled, and the wave counter
         * ($C26C) would stay at 1, locking the camera cut ($25F4) and thus
         * all progress of Stage 1. */
        if (ga_read16(m, a0 + 0x1C) < 0x0190u)
            goto l_a86a;                           /* $A7D2 bcs -> $A86A */
        goto l_a7e2;                               /* $A7D6 */
    }
    if (m->ram[(a0 + 0x41) & 0xFFFF] & 0x80)
        goto l_a7d8;
    if (!(m->ram[(a0 + 0x41) & 0xFFFF] & 0x01))
        enemy_a822(m, a0);
    if (!(m->ram[(a0 + 0x41) & 0xFFFF] & 0x04))
        enemy_a88c(m, a0);
    if ((m->ram[(a0 + 0x41) & 0xFFFF] & 0x05) == 0x05)
        m->ram[(a0 + 0x60) & 0xFFFF] &= (u8)~0x80;
    return;                                        /* $A820 rts */
l_a7d8:
    if (ga_read16(m, a0 + 0x1C) >= 0x120u)
        goto l_a86a;
    goto l_a7e2;
l_a7e2:
    enemy_ab6a(m, a0);
    enemy_ad3a(m, a0);
    (void)anim_tbl_advance(m, a0, 1);
    return;
l_a86a:
    enemy_1E_wait(m, a0);
}

/* $A922 (state $04): flies diagonally with the +$28 and timer +$40. */
static void enemy_1E_state4(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x40, (u8)(0x12 + (enemy_rand374c(m) & 0xF)));
        ga_write16(m, a0 + 0x12, 0);
        {
            /* $A940/$A944: d0 = $AB6A; +$28 = (d0 & $FFFF) << 16 */
            u16 d0 = enemy_ab6a(m, a0);
            ga_write32(m, a0 + 0x28, ((u32)d0 & 0xFFFFu) << 16);
        }
        ga_write8(m, a0 + 0x15, 4);
        ga_write8(m, a0 + 0x16, 1);
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;
    }
    {
        u16 v = (u16)(ga_read16(m, a0 + 0x3C) - 1);
        ga_write16(m, a0 + 0x3C, v);
        if (v == 0) {
            ga_write8(m, a0 + 0x42, 0x14);
            return;
        }
    }
    enemy_ac22(m, a0, ga_read32(m, a0 + 0x28));
    if (ga_read32(m, a0 + 0x28) + ga_read32(m, a0 + 0x2C) == 0)
        ga_write32(m, a0 + 0x28, (u32)-(s32)ga_read32(m, a0 + 0x28));
    if (!(m->ram[(a0 + 0x41) & 0xFFFF] & 0x02)) {
        m->ram[(a0 + 0x40) & 0xFFFF]--;
        if (m->ram[(a0 + 0x40) & 0xFFFF] == 0) {
            enemy_1E_wait(m, a0);
            return;
        }
    }
    enemy_ad3a(m, a0);
    (void)anim_tbl_advance(m, a0, 1);
}

/* $A99C (estado $08): espera $3C quadros e sorteia o +$30. */
static void enemy_1E_state8(GaMachine *m, u32 a0) {
    static const u16 tbl[4] = { 0x0001, 0x0000, 0xFFFF, 0x0000 };

    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write32(m, a0 + 0x30, 0);
        ga_write32(m, a0 + 0x2C, 0);
        ga_write32(m, a0 + 0x34, 0);
        ga_write8(m, a0 + 0x40, 0x3C);
    }
    m->ram[(a0 + 0x40) & 0xFFFF]--;
    if (m->ram[(a0 + 0x40) & 0xFFFF] != 0) {
        (void)anim_tbl_advance(m, a0, 1);
        return;
    }
    ga_write16(m, a0 + 0x42,
               (m->ram[(a0 + 0x60) & 0xFFFF] & 0x80) ? 0x0017 : 0x0417);
    ga_write16(m, a0 + 0x30,
               tbl[(u16)(enemy_rand374c(m) & 6) >> 1]);
}

/* $A9EC (state $0C): shoot — releases the $1D and flies with the +$50. */
static void enemy_1E_stateC(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write32(m, a0 + 0x30, 0);
        ga_write32(m, a0 + 0x2C, 0);
        ga_write32(m, a0 + 0x34, 0);
        ga_write32(m, a0 + 0x50,
                   (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0xFFFE4000u
                                                         : 0x0001C000u);
        ga_write16(m, a0 + 0x34, 0xFFFC);
        ga_write16(m, a0 + 0x12, 8);
        anim_tbl_reset(m, a0, 1);
        enemy_ab22(m, a0);          /* $AA2A: the item falls ONLY on the 1st pass */
    }
    if (enemy_ab88(m, a0, ga_read32(m, a0 + 0x50))) {
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x01;
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x02;
        ga_sound_sfx(m, 0xB1);
        m->ram[(a0 + 0x61) & 0xFFFF]--;
        if ((s8)m->ram[(a0 + 0x61) & 0xFFFF] <= 0) {
            ga_write8(m, a0 + 0x42, 0x14);
            return;
        }
        ga_write16(m, a0 + 0x42, 0x0817);
        ga_write8(m, a0 + 0x15, 8);
        ga_write8(m, a0 + 0x16, 1);
        ga_write16(m, a0 + 0x12, 0x000C);
        anim_tbl_reset(m, a0, 1);
        return;
    }
    if (ga_read16(m, a0 + 0x24) >= 0x8100u) {
        ga_write16(m, 0xFFC26C, (u16)(ga_read16(m, 0xFFC26C) - 1));
        ga_object_kill(m, a0);
    }
}

/* $AA8C (states $10/$14): ricochets off edges and dies outside $60..$1D0.
 * Returns 0 when the object died (the original discards the return $CA0A). */
static int enemy_1E_state1014(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 3) & 0xFFFF] |= 0x01;         /* $AA94 (the +$41 bit1 NOT: only the $AC68 enables) */
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;          /* $AA9A */
        ga_write8(m, a0 + 0x15, 3);
        ga_write8(m, a0 + 0x16, 1);
        {
            u16 d1 = (m->ram[(a0 + 0x61) & 0xFFFF] == 0) ? 4 : 0;
            ga_write16(m, a0 + 0x12, d1);
            if (d1 != 0 || (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))
                ga_write32(m, a0 + 0x50, 0xFFFA0000u);
            else
                ga_write32(m, a0 + 0x50, 0x00060000u);
        }
        ga_write32(m, a0 + 0x30, 0);
        ga_write16(m, a0 + 0x30, 1);
        if (ga_read16(m, a0 + 0x18) >= 0x120u)
            ga_write32(m, a0 + 0x30,
                       (u32)-(s32)ga_read32(m, a0 + 0x30));
    }
    enemy_ac22(m, a0, ga_read32(m, a0 + 0x50));
    if (ga_read32(m, a0 + 0x50) + ga_read32(m, a0 + 0x2C) == 0)
        ga_write32(m, a0 + 0x50, (u32)-(s32)ga_read32(m, a0 + 0x50));
    if (ga_read16(m, a0 + 0x1C) < 0x0060u ||
        ga_read16(m, a0 + 0x1C) >= 0x01D0u) {
        ga_write16(m, 0xFFC26C, (u16)(ga_read16(m, 0xFFC26C) - 1));
        ga_object_kill(m, a0);
        return 0;
    }
    enemy_ad3a(m, a0);
    (void)anim_tbl_advance(m, a0, 1);
    return 1;
}

/* $A6D4: handler do tipo $1E (init + os 6 estados do $A794). */
static void enemy_type1E(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {           /* $A6D4 bset/beq -> init */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->stage_enemy_inits++;
        if (m->ram[(a0 + 7) & 0xFFFF] & 0x80) {    /* $A740 bclr.b #7,$7 */
            m->ram[(a0 + 7) & 0xFFFF] &= (u8)~0x80;
            ga_write8(m, a0 + 0x17, 0x20);
            m->ram[(a0 + 0x41) & 0xFFFF] |= 0x80;
        }
        ga_write16(m, a0 + 0x60, ga_read16(m, a0 + 0x06));   /* $A754 */
        ga_write16(m, a0 + 0x3C,
                   (u16)(0x12C + ((enemy_rand374c(m) & 0xC) >> 1)));
        ga_write32(m, a0 + 0x0E, 0x000731F2u);
        ga_write16(m, a0 + 0x7C, 0x0010);
        ga_write32(m, a0 + 0x6C, 0x0003A194u);
        ga_write8(m, a0 + 0x15, 4);
        ga_write8(m, a0 + 0x16, 1);
        anim_tbl_reset(m, a0, 1);                  /* $A790 bra $B4E8 */
        return;
    }
    if (ga_read16(m, a0 + 0x24) >= 0x8100u) {      /* $A6DC */
        ga_write16(m, 0xFFC26C, (u16)(ga_read16(m, 0xFFC26C) - 1));
        ga_object_kill(m, a0);
        return;
    }
    enemy_hit_players_tol16(m, a0);                /* $A6EC bsr $BC44 */
    /* $A6F2: the bit0 of +$3 marks "already handled the hit" — without it the
     * $0C17 was rewritten every frame, the bit7 of +$42 was cleared and the
     * $AB22 (drop) ran again: one item per frame in $D580. */
    if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x01) &&
        ((m->ram[(a0 + 3) & 0xFFFF] & 0x02) ||
         (m->ram[(a0 + 3) & 0xFFFF] & 0x40))) {
        u8 d0 = (u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F);
        if (d0 != 0x14) {                          /* $A70A */
            ga_write16(m, a0 + 0x42, 0x0C17);
            ga_sound_sfx(m, 0x9B);
            m->ram[(a0 + 3) & 0xFFFF] |= 0x01;
        }
    }
    {
        int alive = 1;
        switch ((u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F)) {
        case 0x00: enemy_1E_state0(m, a0); break;      /* $A7AC */
        case 0x04: enemy_1E_state4(m, a0); break;      /* $A922 */
        case 0x08: enemy_1E_state8(m, a0); break;      /* $A99C */
        case 0x0C: enemy_1E_stateC(m, a0); break;      /* $A9EC */
        case 0x10:
        case 0x14: alive = enemy_1E_state1014(m, a0); break;  /* $AA8C */
        default:
            m->stage_enemy_pending |= 1u << 5;
            break;
        }
        if (alive)
            enemy_ca0a(m, a0);                     /* $A72C pea $CA0A */
    }
}

/* $BEF2: box of a0 (table +$6C, index +$4) against the buffer a2 of
 * the defender (a3 - $180), with the depth tolerance d4. */
static int enemy_box_vs_box(GaMachine *m, u32 a0, u32 a3, u32 a2, u16 d4) {
    s16 d0 = (s16)(ga_read16(m, a3 + 0x20) - ga_read16(m, a0 + 0x20));
    u32 a1;
    s16 v;

    if (d0 < 0) d0 = (s16)-d0;
    if ((u16)d0 >= d4) return 0;
    a1 = ga_read32(m, a0 + 0x6C) + (u32)m->ram[(a0 + 4) & 0xFFFF] * 8u;
    v = (s16)(ga_read16(m, a0 + 0x1C) + (s16)ga_read16(m, a1)); a1 += 2;
    if ((u16)v > ga_read16(m, a2)) return 0;
    v = (s16)(v + (s16)ga_read16(m, a1)); a1 += 2;
    if ((u16)v < ga_read16(m, a2 + 2)) return 0;
    v = (s16)(ga_read16(m, a0 + 0x18) + (s16)ga_read16(m, a1)); a1 += 2;
    if ((u16)v > ga_read16(m, a2 + 4)) return 0;
    v = (s16)(v + (s16)ga_read16(m, a1));
    if ((u16)v < ga_read16(m, a2 + 6)) return 0;
    return 1;
}

/* $A5F8 (type $1D): projectile of the $1E — flies with the +$50 and deals
 * damage to the player on hit (the bar drops via $A68C and the +$4/+$2
 * of the list $FE7C/$FE8C). */
static int enemy_bece(GaMachine *m, u32 a0, u16 d4, u32 *pa3) {
    if (m->ram[0xC105] & 0x02) {
        u32 a3 = 0xFFD000u;
        u32 a2 = a3 - 0x180u;
        if (enemy_box_vs_box(m, a0, a3, a2, d4)) {
            *pa3 = a3;
            return 1;
        }
    }
    if (m->ram[0xC105] & 0x10) {
        u32 a3 = 0xFFD080u;
        u32 a2 = a3 - 0x180u;
        if (enemy_box_vs_box(m, a0, a3, a2, d4)) {
            *pa3 = a3;
            return 1;
        }
    }
    return 0;
}

static void enemy_type1D(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {           /* init ($A6AE) */
        m->ram[a0 & 0xFFFF] |= 0x80;
        ga_write32(m, a0 + 0x6C, 0x0003A194u);
        if (m->ram[(a0 + 1) & 0xFFFF] != 0) {
            ga_write32(m, a0 + 0x0A, 0x0007FCF2u);
            ga_write16(m, a0 + 0x08, 0x0190);
        } else {
            ga_write32(m, a0 + 0x0A, 0x000173CAu);
        }
        return;
    }
    if (m->ram[(a0 + 0x41) & 0xFFFF] & 0x01) {     /* $A600 */
        ga_object_kill(m, a0);
        return;
    }
    {
        u32 a3 = 0;
        if (!(m->ram[(a0 + 0x34) & 0xFFFF] & 0x80) &&
            enemy_bece(m, a0, 0x0C, &a3)) {
            /* $A63A: acertou o jogador */
            u32 a1 = (a3 == 0xFFD000u) ? 0xFFFE7Cu : 0xFFFE8Cu;
            u8 d0 = m->ram[(a3 + 0x43) & 0xFFFF];
            if ((d0 >= 0x0D && d0 <= 0x10) || d0 >= 0x18) {
                /* $A61A: no damage */
            } else {
                ga_sound_sfx(m, 0x9C);
                if (m->ram[(a0 + 1) & 0xFFFF] == 0) {
                    /* $A67A: `move.b $a68c(pc,d0.w),d0` — the PC of the 68000 is the
                     * extension word ($A67A), so the table of maximum
                     * magic per character is at $A68C = {$06,$09,$04}
                     * (Ax/Tyris/Gilius). The port reads $A68E, 2 bytes later
                     * ($04,$00,$70): Tyris never rose above 0 and Gilius exploded
                     * at $70. The oracle confirms: with Tyris the bar rises to
                     * 7 (ga_play2 f3704, FE80 = 7). */
                    u8 v = ga_read8(m, 0xA68Cu + m->ram[(a1 + 7) & 0xFFFF]);
                    u8 c = (u8)(m->ram[(a1 + 4) & 0xFFFF] + 1);
                    m->ram[(a1 + 4) & 0xFFFF] = c;
                    if (v < c)                         /* $A684 bcc */
                        m->ram[(a1 + 4) & 0xFFFF] = v;
                } else {
                    u8 v = (u8)((m->ram[0xFE35] << 4) + 0x30);
                    u8 c = (u8)(m->ram[(a1 + 2) & 0xFFFF] + 0x10);
                    m->ram[(a1 + 2) & 0xFFFF] = c;
                    if (v < c)                         /* $A6A6 bcc */
                        m->ram[(a1 + 2) & 0xFFFF] = v;
                }
                ga_object_kill(m, a0);             /* pea $B41C */
                return;
            }
        }
    }
    if (m->ram[(a0 + 0x41) & 0xFFFF] & 0x80)       /* $A61A */
        return;
    if (!enemy_ab88(m, a0, ga_read32(m, a0 + 0x50))) {
        enemy_ca0a(m, a0);                         /* $A634 jmp $CA0A */
        return;
    }
    m->ram[(a0 + 0x41) & 0xFFFF] |= 0x80;          /* $A62C */
}

/* ------------------------------------------------------------------ */
/* Type $28 ($ADF2) — background effect created by the init of type $40.    */
/* Copies a line from the table $25E2E to the VRAM every 20 frames and    */
/* dies after the two (it is the "flash"/wave that accompanies the entry    */
/* of the wave 8 knights in the ARCADE).                                */
/* ------------------------------------------------------------------ */
static void obj_type28(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {           /* $ADF2 bset/beq init */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->ram[(a0 + 2) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;
        ga_sound_sfx(m, 0xAB);                     /* $AE04 jsr $3492 */
    }
    {
        u8 old = m->ram[(a0 + 0x16) & 0xFFFF];
        m->ram[(a0 + 0x16) & 0xFFFF] = (u8)(old - 1);
        if (old != 0)                              /* $AE0C bcc -> rts */
            return;
    }
    m->ram[(a0 + 0x16) & 0xFFFF] = 0x14;
    {
        u32 d7 = (m->ram[(a0 + 1) & 0xFFFF] != 0) ? 0x61100003u
                                                  : 0x653C0003u;
        u32 a6 = ga_read32(m, 0x25E2Eu +
                           (u32)m->ram[(a0 + 0x14) & 0xFFFF]);
        ga_row_copy_words(m, d7, m->rom + a6, 8, 12);  /* $2BE6 */
        m->ram[(a0 + 0x14) & 0xFFFF] =
            (u8)(m->ram[(a0 + 0x14) & 0xFFFF] + 4);
        if (m->ram[(a0 + 0x14) & 0xFFFF] == 8)
            ga_object_kill(m, a0);                 /* $AE4A -> $B41C */
    }
}

/* ------------------------------------------------------------------ */
/* Tipo $3F/$40/$41 ($FF30/$FF4A/$FF84) — os inimigos montados da      */
/* wave 8. The three share the footer $FFA6 (box $40252, animation  */
/* $737AE, bank 3) and the 8 states of $4C and the action $1067A (15 entries).*/
/* $3F (HP $20) nasce no estado 4 (espera); $40 (HP $30) e $41 (HP $40) */
/* born in state 1 (charge) — in DUEL they go to 7 (arrival). The   */
/* $40 still creates the effect type $28 in $D580 in ARCADE/BEGINNER.        */
/* ------------------------------------------------------------------ */

static void enemy_3F_state0(GaMachine *m, u32 a0);
static void enemy_3F_state1(GaMachine *m, u32 a0);
static void enemy_3F_state2(GaMachine *m, u32 a0);
static void enemy_3F_state3(GaMachine *m, u32 a0);
static void enemy_3F_state4(GaMachine *m, u32 a0);
static void enemy_3F_state5(GaMachine *m, u32 a0);
static void enemy_3F_state6(GaMachine *m, u32 a0);
static void enemy_3F_state7(GaMachine *m, u32 a0);
static void enemy_3F_action(GaMachine *m, u32 a0);

/* $1067A: dispatch of the action (+$42 & $7F). The table $10688 has 15 entries
 * (the actions $00 and $04 fall into the same). */
static void enemy_3F_action(GaMachine *m, u32 a0) {
    switch (m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F) {
    case 0x00:                                     /* $106C8: andar/parado */
    case 0x04:
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x43, 0);
            m->ram[(a0 + 0x15) & 0xFFFF] = 0x14;
            m->ram[(a0 + 0x16) & 0xFFFF] = 0x14;
            m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x02;
            ga_write16(m, a0 + 0x12, 0);
            anim_tbl_reset(m, a0, 1);              /* $106EE bra $D0C0 */
            return;
        }
        enemy_c56c(m, a0);                         /* $106F2 */
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80)
            ga_write8(m, a0 + 0x42, 0x0C);
        else
            enemy_c974(m, a0);
        enemy_ca0a(m, a0);
        (void)anim_tbl_advance(m, a0, 1);
        return;

    case 0x08:                                     /* $10712: corrida */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x43, 1);
            m->ram[(a0 + 0x15) & 0xFFFF] = 5;
            m->ram[(a0 + 0x16) & 0xFFFF] = 5;
            ga_write16(m, a0 + 0x12, 8);
            anim_tbl_reset(m, a0, 1);              /* $10732 bsr $D0C0 */
        }
        enemy_c56c(m, a0);                         /* $10736 */
        if (ga_read32(m, a0 + 0x2C) != 0) {        /* $1073A */
            u32 d0;
            ga_write32(m, a0 + 0x30, 0);
            d0 = ga_read32(m, a0 + 0x2C);
            d0 <<= 2;
            if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x02)
                d0 <<= 1;
            ga_write32(m, a0 + 0x2C, d0);
        }
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80)
            ga_write8(m, a0 + 0x42, 0x0C);
        else
            enemy_c974(m, a0);
        enemy_ca0a(m, a0);
        (void)anim_tbl_advance(m, a0, 1);
        return;

    case 0x0C:                                     /* $10776: salto */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x43, 2);
            ga_write16(m, a0 + 0x56, 0x10);
            ga_write32(m, a0 + 0x34, 0xFFFC0000u);
            ga_write32(m, a0 + 0x30, 0);
            ga_write32(m, a0 + 0x2C, 0x00008000u);
            if ((u8)(m->ram[(a0 + 0x46) & 0xFFFF] & 7) >= 4)
                ga_write32(m, a0 + 0x2C, 0xFFFF8000u);
            (void)anim_tbl_advance(m, a0, 1);      /* $107B4 bra $D0C6 */
            return;
        }
        {
            u16 d0 = (u16)(ga_read16(m, a0 + 0x56) - 1);
            if (d0 != 0) {
                ga_write16(m, a0 + 0x56, d0);
            } else {
                enemy_c9d4(m, a0);                 /* $107C6 */
                if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x80))
                    ga_write8(m, a0 + 0x42, 0);
                enemy_ca0a(m, a0);
            }
        }
        (void)anim_tbl_advance(m, a0, 1);
        return;

    case 0x10:                                     /* $107E2: golpe 1 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 1, 0x10);
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;
            ga_write8(m, a0 + 0x43, 0x11);
            m->ram[(a0 + 0x15) & 0xFFFF] = 5;
            m->ram[(a0 + 0x16) & 0xFFFF] = 5;
            ga_write16(m, a0 + 0x12, 4);
            anim_tbl_reset(m, a0, 1);              /* $1080E bra $D0C0 */
            return;
        }
        enemy_d11e(m, a0);                         /* $10812 */
        if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
            m->ram[(a0 + 0x4F) & 0xFFFF]--;
            if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
                anim_tbl_reset(m, a0, 1);          /* $1080E */
                return;
            }
        }
        (void)anim_tbl_advance(m, a0, 1);          /* $10822 bra $D0C6 */
        return;

    case 0x14:                                     /* $10826: golpe 2 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 1, 0x10);
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;
            ga_write8(m, a0 + 0x43, 6);
            m->ram[(a0 + 0x15) & 0xFFFF] = 0x0A;
            m->ram[(a0 + 0x16) & 0xFFFF] = 0x0A;
            ga_write16(m, a0 + 0x12, 0x0C);
            anim_tbl_reset(m, a0, 1);              /* $10852 bra $D0C0 */
            return;
        }
        enemy_d11e(m, a0);                         /* $10856 */
        if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
            m->ram[(a0 + 0x4F) & 0xFFFF]--;
            if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
                anim_tbl_reset(m, a0, 1);          /* $10852 */
                return;
            }
        }
        (void)anim_tbl_advance(m, a0, 1);          /* $10866 bra $D0C6 */
        return;

    case 0x18:                                     /* $1086A: jump/aerial attack */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 1, 8);
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;
            ga_write16(m, a0 + 0x56, 0x28);
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x10;
            ga_write32(m, a0 + 0x34, 0xFFFC0000u);
            ga_write32(m, a0 + 0x30, 0);
            m->ram[(a0 + 0x46) & 0xFFFF] |= 0x40;
            enemy_ca0a(m, a0);
            ga_write8(m, a0 + 0x43, 9);
            m->ram[(a0 + 0x15) & 0xFFFF] = 0x14;
            m->ram[(a0 + 0x16) & 0xFFFF] = 0x14;
            ga_write16(m, a0 + 0x12, 0x10);
            anim_tbl_reset(m, a0, 1);              /* $108B8 bra $D0C0 */
            return;
        }
        enemy_d17a(m, a0);                         /* $108BC */
        if (m->ram[(a0 + 3) & 0xFFFF] & 0x80)
            ga_write32(m, a0 + 0x2C, 0);
        enemy_c912(m, a0);                         /* $108CC */
        enemy_c974(m, a0);
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x40)) {
            m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x10;
            anim_tbl_reset(m, a0, 1);              /* $108EA bra $D0C0 */
        } else {
            enemy_ca0a(m, a0);                     /* $108E6 */
            anim_tbl_reset(m, a0, 1);              /* cai no $108EA bra $D0C0 */
        }
        return;

    case 0x1C:                                     /* $108EE: ataque especial 1 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write16(m, a0 + 0x56, 0x46);
            ga_write32(m, a0 + 0x34, 0xFFFC0000u);
            ga_write32(m, a0 + 0x30, 0);
            m->ram[(a0 + 0x46) & 0xFFFF] |= 0x40;
            ga_write32(m, a0 + 0x2C, 0x00036000u);
            if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))
                ga_write32(m, a0 + 0x2C, 0xFFFCA000u);
            m->ram[(a0 + 0x44) & 0xFFFF] ^= 0x01;
            m->ram[(a0 + 0x15) & 0xFFFF] = 0x64;
            m->ram[(a0 + 0x16) & 0xFFFF] = 0x38;
            ga_write16(m, a0 + 0x12, 0x14);
            anim_tbl_reset(m, a0, 1);              /* $10942 bra $D0C0 */
            return;
        }
        {
            u32 a1 = ga_read32(m, a0 + 0x38);      /* $10946 */
            u16 d1 = (u16)(ga_read16(m, a0 + 0x56) - 1);
            if (d1 == 0)
                goto l_109a2;
            ga_write16(m, a0 + 0x56, d1);
            if (d1 >= 0x39)
                goto l_d0c6;
            if (d1 >= 0x1D) {                      /* $10966: segue o alvo */
                ga_write16(m, a0 + 0x24,
                           (u16)(ga_read16(m, a1 + 0x24) - 0x10));
                ga_write16(m, a0 + 0x18,
                           (u16)(ga_read16(m, a1 + 0x18) - 0x10));
                ga_write16(m, a0 + 0x1C, ga_read16(m, a1 + 0x1C));
                ga_write16(m, a0 + 0x20, ga_read16(m, a1 + 0x20));
                goto l_d0c6;
            }
            if (d1 == 0x1C)
                goto l_d0c6;
        l_109a2:
            enemy_c912(m, a0);
            enemy_c974(m, a0);
            if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x40))
                ga_write8(m, a0 + 0x42, 0x20);
            else
                enemy_ca0a(m, a0);
            if (m->ram[(a0 + 0x14) & 0xFFFF] == 5)
                anim_tbl_reset(m, a0, 1);          /* $109CC bra $D0C0 */
            else
                (void)anim_tbl_advance(m, a0, 1);  /* $109C8 bra $D0C6 */
            return;
        }

    case 0x20:                                     /* $109D0: morrer */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x20;
            ga_write16(m, a0 + 0x56, 0x10);
            m->ram[(a0 + 0x15) & 0xFFFF] = 0x14;
            m->ram[(a0 + 0x16) & 0xFFFF] = 0x14;
            ga_sound_sfx(m, 0x98);                 /* $109F2 jsr $3492 */
            ga_write16(m, a0 + 0x12, 0x1C);
            anim_tbl_reset(m, a0, 1);              /* $109FE bra $D0C0 */
            return;
        }
        ga_write16(m, a0 + 0x56,
                   (u16)(ga_read16(m, a0 + 0x56) - 1));   /* $10A02 subq.w (grava sempre) */
        if (ga_read16(m, a0 + 0x56) == 0) {               /* $10A06 bne $10A24 */
            if ((s8)m->ram[(a0 + 0x64) & 0xFFFF] > 0) {    /* $10A08 tst.b / ble */
                ga_write8(m, a0 + 0x4C, 0x14);     /* $10A0E: estado 5 */
            } else {
                ga_write8(m, a0 + 0x4C, 0x18);     /* $10A16: estado 6 */
                ga_sound_load_driver(m, 0x1E0E8u, 0x1F);   /* $10A1C/$10A1E jsr $340A */
            }
        }
        (void)anim_tbl_advance(m, a0, 1);          /* $10A24 bra $D0C6 */
        return;

    case 0x24:                                     /* $10A28: ataque especial 2 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write16(m, a0 + 0x56, 8);
            ga_write32(m, a0 + 0x34, 0xFFFC0000u);
            ga_write32(m, a0 + 0x30, 0);
            m->ram[(a0 + 0x46) & 0xFFFF] |= 0x40;
            m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x80;
            enemy_ca0a(m, a0);
            ga_write32(m, a0 + 0x2C, 0x00036000u);
            if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))
                ga_write32(m, a0 + 0x2C, 0xFFFCA000u);
            m->ram[(a0 + 0x15) & 0xFFFF] = 0x14;
            m->ram[(a0 + 0x16) & 0xFFFF] = 0x14;
            ga_write16(m, a0 + 0x12, 0x18);
            anim_tbl_reset(m, a0, 1);              /* $10A80 bra $D0C0 */
            return;
        }
        enemy_c912(m, a0);                         /* $10A84 */
        enemy_c974(m, a0);
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x40))
            ga_write8(m, a0 + 0x42, 0x20);
        else
            enemy_ca0a(m, a0);
        {
            u16 d1 = (u16)(ga_read16(m, a0 + 0x56) - 1);
            if (d1 != 0) {
                ga_write16(m, a0 + 0x56, d1);
                (void)anim_tbl_advance(m, a0, 1);  /* $10AAE bra $D0C6 */
            } else {
                anim_tbl_reset(m, a0, 1);          /* $10AB2 bra $D0C0 */
            }
        }
        return;

    case 0x28:                                     /* $10AB6: espera 1 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write16(m, a0 + 0x56, 0x0F);
            ga_write8(m, a0 + 0x4F, 0x14);
            m->ram[(a0 + 0x15) & 0xFFFF] = 0x0A;
            m->ram[(a0 + 0x16) & 0xFFFF] = 0x0A;
            ga_write16(m, a0 + 0x12, 0x20);
            anim_tbl_reset(m, a0, 1);
            return;
        }
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80) {
            anim_tbl_reset(m, a0, 1);              /* $10B0E bra $D0C0 */
            return;
        }
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x40) {
            m->ram[(a0 + 0x4F) & 0xFFFF]--;
            if (m->ram[(a0 + 0x4F) & 0xFFFF] == 0)
                m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x80;
            anim_tbl_reset(m, a0, 1);              /* $10B0E bra $D0C0 */
            return;
        }
        ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));   /* subq.w #1,$56 (grava sempre) */
        if (ga_read16(m, a0 + 0x56) == 0)
            m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;
        (void)anim_tbl_advance(m, a0, 1);          /* $10B0A bra $D0C6 */
        return;

    case 0x2C:                                     /* $10B12: espera 2 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write16(m, a0 + 0x56, 0x19);
            ga_write8(m, a0 + 0x4F, 0x23);
            m->ram[(a0 + 0x15) & 0xFFFF] = 0x0A;
            m->ram[(a0 + 0x16) & 0xFFFF] = 0x0A;
            ga_write16(m, a0 + 0x12, 0x24);
            anim_tbl_reset(m, a0, 1);
            return;
        }
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80) {
            anim_tbl_reset(m, a0, 1);              /* $10B6A/$10BC6 bra $D0C0 */
            return;
        }
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x40) {
            m->ram[(a0 + 0x4F) & 0xFFFF]--;
            if (m->ram[(a0 + 0x4F) & 0xFFFF] == 0)
                m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x80;
            anim_tbl_reset(m, a0, 1);              /* bra $D0C0 */
            return;
        }
        ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));   /* subq.w #1,$56 (grava sempre) */
        if (ga_read16(m, a0 + 0x56) == 0)
            m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;
        (void)anim_tbl_advance(m, a0, 1);
        return;

    case 0x30:                                     /* $10B6E: espera 3 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write16(m, a0 + 0x56, 0x0F);
            ga_write8(m, a0 + 0x4F, 0x14);
            m->ram[(a0 + 0x15) & 0xFFFF] = 0x0A;
            m->ram[(a0 + 0x16) & 0xFFFF] = 0x0A;
            ga_write16(m, a0 + 0x12, 0x28);
            anim_tbl_reset(m, a0, 1);
            return;
        }
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80) {
            anim_tbl_reset(m, a0, 1);              /* $10B6A/$10BC6 bra $D0C0 */
            return;
        }
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x40) {
            m->ram[(a0 + 0x4F) & 0xFFFF]--;
            if (m->ram[(a0 + 0x4F) & 0xFFFF] == 0)
                m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x80;
            anim_tbl_reset(m, a0, 1);              /* bra $D0C0 */
            return;
        }
        ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));   /* subq.w #1,$56 (grava sempre) */
        if (ga_read16(m, a0 + 0x56) == 0)
            m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;
        (void)anim_tbl_advance(m, a0, 1);
        return;

    case 0x34:                                     /* $10BCA: parado longo */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write16(m, a0 + 0x56, 0x28);
            m->ram[(a0 + 0x15) & 0xFFFF] = 0x14;
            m->ram[(a0 + 0x16) & 0xFFFF] = 0x14;
            ga_write16(m, a0 + 0x12, 0x2C);
            anim_tbl_reset(m, a0, 1);
            return;
        }
        ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));   /* subq.w #1,$56 (grava sempre) */
        if (ga_read16(m, a0 + 0x56) == 0)
            m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x80;
        (void)anim_tbl_advance(m, a0, 1);          /* $10BFA bra $D0C6 */
        return;

    case 0x38:                                     /* $10BFE: only swaps the sprite */
        ga_write8(m, a0 + 0x43, 0x1B);
        ga_write16(m, a0 + 0x12, 0x1C);
        anim_tbl_reset(m, a0, 1);                  /* $10C0A bra $D0C0 */
        return;

    case 0x3C:                                     /* $10C0E: reset */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x43, 0);
            ga_write8(m, a0 + 0x46, 0);
            m->ram[(a0 + 0x15) & 0xFFFF] = 0x14;
            m->ram[(a0 + 0x16) & 0xFFFF] = 0x14;
            ga_write16(m, a0 + 0x12, 0x30);
            anim_tbl_reset(m, a0, 1);
            return;
        }
        (void)anim_tbl_advance(m, a0, 1);          /* $10C38 bra $D0C6 */
        return;

    default:
        m->stage_enemy_pending |= 1u << 6;
        return;
    }

l_d0c6:
    (void)anim_tbl_advance(m, a0, 1);
    return;
}

/* $10018 (state $00): approach/attack from the sides. */
static void enemy_3F_state0(GaMachine *m, u32 a0) {
    u32 a1 = 0;
    u16 d0 = 0;

    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {          /* init */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0);
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0xC0;
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x20;
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;
        ga_write16(m, a0 + 0x4A, 0);
        return;
    }
    enemy_hit_players(m, a0);                              /* $10046 */
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x0C);
        enemy_3F_state3(m, a0);
        return;
    }
    enemy_cb4a(m, a0);                                     /* $10066 */
    if (m->ram[(a0 + 0x48) & 0xFFFF] & 0x10) {
        a1 = 0xFFD000u;                                    /* $10098 */
    } else if (m->ram[(a0 + 0x48) & 0xFFFF] & 0x08) {
        a1 = 0xFFD080u;                                    /* $1009E */
    } else {
        if ((m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) ||
            (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40)) {
            enemy_3F_action(m, a0);                        /* $1007A */
            return;
        }
        ga_write8(m, a0 + 0x4C, 0x04);                     /* $1008E */
        enemy_3F_action(m, a0);
        return;
    }

    /* $100A2: */
    if (m->ram[(a1 + 3) & 0xFFFF] & 0x01)
        goto l_10188;
    enemy_cf68(m, a0, a1);                                 /* $100AC */
    if (!(m->ram[(a0 + 0x48) & 0xFFFF] & 0x80))
        goto l_10188;
    d0 = enemy_cf86(m, a0, a1);                            /* $100BA */
    if (d0 == 3)
        goto l_10148;
    if (d0 == 4)
        goto l_10206;
    ga_write32(m, a0 + 0x58, a1);                          /* $100CE */
    {
        d0 = (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0x00BF : 0x00C0;
        if (enemy_attack_box(m, a0, a1, a1 - 0x180, d0)) { /* $100E6 carry */
            ga_write8(m, a0 + 0x4D, 1);
            goto l_10126;
        }
        /* $100FC/$10108 move.b: only the low byte — the high one remains from the $BBF8
         * previous one (measured in the oracle: d0 = $191) */
        d0 = (u16)((m->d0_bbf8 & 0xFF00) |
                   ((m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0x91 : 0x94));
        if (enemy_attack_box(m, a0, a1, a1 - 0x180, d0)) { /* $10114 */
            ga_write8(m, a0 + 0x4D, 0);
            goto l_10126;
        }
    }
    goto l_10206;

l_10126:
    m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0xC0;
    ga_write8(m, a0 + 0x4C, 0x08);                         /* estado 2 */
    ga_write8(m, a0 + 0x42, 0);
    m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;
    enemy_3F_action(m, a0);
    return;

l_10148:
    if (enemy_d052(m, a0, a1) > 0)                         /* $10148 */
        goto l_10188;
    m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x02;
    /* cai no $10156 */

l_10156:
    if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10))
        goto l_101c2;
    if (enemy_ccb2_out(m, a0))                             /* $1015E */
        goto l_10206;
    {
        s16 d2 = (s16)(ga_read16(m, a1 + 0x1C) - ga_read16(m, a0 + 0x1C));
        if (d2 < 0) d2 = (s16)-d2;
        if ((u16)d2 >= 0x68)
            goto l_101c2;
    }
    ga_write8(m, a0 + 0x4D, 2);                            /* $1017A */
    m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x02;
    goto l_10126;

l_10188:
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) {             /* $10188 */
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x02;
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;
        goto l_10206;
    }
    if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10)) {
        if (enemy_d052(m, a0, a1) < 0)                     /* $101A8 */
            goto l_10206;
    }
    /* $101B0 */
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x02)
        goto l_10156;
    d0 = enemy_cf86(m, a0, a1);                            /* $101B8 */
    if (d0 != 3)
        goto l_101e4;

l_101c2:
    if (enemy_d052(m, a0, a1) > 0)                         /* $101C2 */
        goto l_101d0;
    if (enemy_cc96_out(m, a0))                             /* $101CA */
        goto l_10206;
l_101d0:
    {
        u8 old = m->ram[(a0 + 0x46) & 0xFFFF];
        m->ram[(a0 + 0x46) & 0xFFFF] = (u8)(old | 0x10);
        if (old & 0x10)                                    /* $101D0 bne */
            goto l_10206;
    }
    ga_write8(m, a0 + 0x42, 8);                            /* $101D8 */
    enemy_ca44(m, a0, a1, 0, 4);
    goto l_10206;

l_101e4:
    if (enemy_d052(m, a0, a1) > 0)                         /* $101E4 */
        goto l_10206;
    if (d0 != 5)                                           /* (d0 do $101BC) */
        goto l_10206;
    if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10))
        goto l_10206;
    ga_write8(m, a0 + 0x42, 0);                            /* $101FA */
    m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;
    /* cai no $10206 */

l_10206:
    m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0xC0;
    if ((m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) ||
        (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40)) {
        enemy_3F_action(m, a0);                            /* $10212 */
        return;
    }
    /* $10226: someone alive? */
    if (m->ram[0xD000] != 0) {
        if (!(m->ram[0xD002] & 0x08))
            goto l_10260;
    }
    if (m->ram[0xD080] == 0)
        goto l_10256;
    if (m->ram[0xD082] & 0x08)
        goto l_10260;
l_10256:
    ga_write8(m, a0 + 0x4C, 0x04);                         /* $10256 */
    enemy_3F_action(m, a0);
    return;
l_10260:
    {
        u16 v = (u16)(ga_read16(m, a0 + 0x4A) - 1);
        ga_write16(m, a0 + 0x4A, v);
        if (v == 0xFFFF) {                                  /* borrow -> $10266 */
            ga_write16(m, a0 + 0x4A, 2);
            enemy_cd40(m, a0, a1);                         /* $1026C */
        }
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10))
            enemy_ca44(m, a0, a1, 0, 4);                   /* $10278 */
    }
    enemy_3F_action(m, a0);                                /* $1027C */
}

/* $10280 (estado $04): investida/ataque. */
static void enemy_3F_state1(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {          /* init */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x3C);
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x20;
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0xC0;
        return;
    }
    enemy_hit_players(m, a0);                              /* $102A8 */
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x0C);
        enemy_3F_state3(m, a0);
        return;
    }
    if ((m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) ||
        (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40)) {
        enemy_3F_action(m, a0);                            /* $102C8 */
        return;
    }
    /* $102DC: jogador vivo? */
    {
        int vivo = 0;
        if (m->ram[0xD000] != 0 && !(m->ram[0xD002] & 0x08))
            vivo = 1;
        else if (m->ram[0xD080] != 0 && !(m->ram[0xD082] & 0x08))
            vivo = 1;
        if (!vivo) {                                       /* $1030C */
            if ((u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F) != 0x3C)
                ga_write8(m, a0 + 0x42, 0x3C);
            enemy_3F_action(m, a0);
            return;
        }
    }
    {
        u16 d0 = (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0x002E : 0x0025;
        if (enemy_bbc6(m, a0, d0)) {                       /* $10330 carry */
            m->ram[(a0 + 0x4D) & 0xFFFF] = 0;
            ga_write8(m, a0 + 0x4C, 0x08);                 /* estado 2 */
            enemy_3F_action(m, a0);                        /* $10346 */
            return;
        }
    }
    enemy_cb4a(m, a0);                                     /* $1034A */
    if (m->ram[(a0 + 0x48) & 0xFFFF] & 0x10) {
        ga_write8(m, a0 + 0x4C, 0);                        /* $1035E */
        enemy_3F_action(m, a0);
        return;
    }
    if (m->ram[(a0 + 0x48) & 0xFFFF] & 0x08) {
        ga_write8(m, a0 + 0x4C, 0);
        enemy_3F_action(m, a0);
        return;
    }
    enemy_c542(m, a0);                                     /* $10368 */
    if (ga_read32(m, a0 + 0x58) == 0) {
        ga_write8(m, a0 + 0x42, 0x3C);                     /* $10372 */
    } else {
        u8 act = m->ram[(a0 + 0x42) & 0xFFFF];            /* $1037A cmpi.b #$80 / #$84: byte INTEIRO */
        if (act != 0x80 && act != 0x84)
            ga_write8(m, a0 + 0x42, 0);                    /* $1038A */
    }
    enemy_ca44(m, a0, ga_read32(m, a0 + 0x58), 0, 4);      /* $10390 */
    enemy_3F_action(m, a0);                                /* $10394 */
}

/* $10398 (state $08): chooses the attack from the table $10C3C[+$4D]. */
static void enemy_3F_state2(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {          /* init */
        u32 a2;
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        a2 = ga_read32(m, 0x10C3Cu +
                       (u32)m->ram[(a0 + 0x4D) & 0xFFFF] * 4u);
        ga_write8(m, a0 + 0x4E, ga_read8(m, a2));
        ga_write8(m, a0 + 0x50, ga_read8(m, a2 + 1));
        ga_write8(m, a0 + 0x42, ga_read8(m, a2 + 2));
        ga_write8(m, a0 + 0x4F, ga_read8(m, a2 + 3));
        ga_write16(m, a0 + 0x56, ga_read16(m, a2 + 4));
        ga_write32(m, a0 + 0x52, a2 + 6);
        enemy_3F_action(m, a0);
        return;
    }
    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x80;                /* $103DC */
    enemy_hit_players(m, a0);
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x0C);
        enemy_3F_state3(m, a0);
        return;
    }
    if (!(m->ram[(a0 + 0x4E) & 0xFFFF] & 0x01)) {          /* $10402 */
        if (m->ram[(a0 + 0x56) & 0xFFFF] !=
                m->ram[(a0 + 0x14) & 0xFFFF] ||
            m->ram[(a0 + 0x16) & 0xFFFF] != 1) {
            enemy_3F_action(m, a0);                        /* $10426 */
            return;
        }
    } else if (!(m->ram[(a0 + 0x4E) & 0xFFFF] & 0x10)) {
        enemy_3F_action(m, a0);
        return;
    }
    ga_write8(m, a0 + 0x4C, 0x04);                         /* $10428 */
    enemy_3F_action(m, a0);
}

/* $10436 (state $0C): damage — chooses the animation from the attacker's action,
 * plays the effect, subtracts the life (+$64) and moves to the reaction. */
static void enemy_3F_state3(GaMachine *m, u32 a0) {
    u16 d1 = 0;
    u8 d0 = 0;
    u32 a1;

    for (;;) {
        if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {      /* init */
            m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
            m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;
            m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x80;
            m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;
            goto l_10496;
        }
        if (m->ram[(a0 + 3) & 0xFFFF] & 0x02) {            /* $10458 */
            ga_write8(m, a0 + 0x4C, 0x0C);
            continue;                                      /* re-init */
        }
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80) {         /* $10468 */
            ga_write8(m, a0 + 0x4C, 0);
            enemy_3F_action(m, a0);
            return;
        }
        if (!(m->ram[(a0 + 0x4E) & 0xFFFF] & 0x40))
            goto l_action_only;                            /* $1047C -> $1067A */
        enemy_hit_players(m, a0);                          /* $10486 */
        if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x40))
            goto l_action_only;
        break;
    }

l_10496:
    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;
    m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x40;
    a1 = ga_read32(m, a0 + 0x38);
    d0 = m->ram[(a1 + 0x43) & 0xFFFF];
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x02)
        goto l_10588;
    d1 = 0x1C19;
    if (d0 != 7)
        goto l_104e0;
    if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x08)) {         /* $104C4 */
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;
        goto l_action_only;
    }
    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x08;            /* $104D6 */
    goto l_1055c;
l_104e0:
    d1 = 0x241A;
    {
        u8 d7 = 0x95;
        if (d0 == 9 || d0 == 0x0A || d0 == 0x0B || d0 == 0x0C || d0 == 6)
            goto l_10556;
        d7 = 0x93;
        if (d0 == 5)
            goto l_10556;
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80)
            goto l_10556;
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40)
            goto l_10556;
        d7 = 0x91;
        if (d0 == 3)
            goto l_1052c;                          /* $1051E/$10522 beq */
        d7 = 0x92;
        if (d0 != 4)                               /* $10526/$1052A bne $1053E */
            goto l_1053e;
        /* d0 == 4 cai no $1052C */
    l_1052c:
        d1 = 0x280D;
        if ((s8)m->ram[(a0 + 0x43) & 0xFFFF] >= 0x0D) {
            d1 = 0x2C0E;
            goto l_10556;
        }
        goto l_10556;
    l_1053e:
        if (d0 != 8)
            goto l_10556;
        d7 = 0x94;
        d1 = 0x300F;
        if (m->ram[(a0 + 0x43) & 0xFFFF] == 0x0F)
            d1 = 0x3010;
        goto l_10556;
    l_10556:
        ga_sound_cmd6(m, d7);                              /* $10556 jsr $34C8 */
        /* cai no $1055C */
    }
l_1055c:
    {
        u8 d3 = m->ram[(a1 + 1) & 0xFFFF];
        enemy_d0ee(m, d3);                                 /* $10560 */
        m->ram[(a0 + 0x64) & 0xFFFF] =
            (u8)(m->ram[(a0 + 0x64) & 0xFFFF] - d3);
        if ((s8)m->ram[(a0 + 0x64) & 0xFFFF] <= 0 && d1 != 0x1C19) {
            d1 = 0x241A;
            ga_sound_cmd6(m, 0x95);                        /* $10576 */
        }
        ga_write16(m, a0 + 0x42, d1);                      /* $1057C */
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;
        enemy_3F_action(m, a0);
        return;
    }

l_10588:
    {
        u8 d3 = m->ram[(a0 + 7) & 0xFFFF];                 /* $10588 */
        m->ram[(a0 + 0x64) & 0xFFFF] =
            (u8)(m->ram[(a0 + 0x64) & 0xFFFF] - d3);
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x02;
        if (d1 != 0x1C19) {                                /* $1056A */
            d1 = 0x241A;
            ga_sound_cmd6(m, 0x95);
        }
        ga_write16(m, a0 + 0x42, d1);
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;
        enemy_3F_action(m, a0);
        return;
    }

l_action_only:
    enemy_3F_action(m, a0);                                /* $1067A */
}

/* $10598 (state $10): initial wait — attacks when <= 2 enemies remain. */
static void enemy_3F_state4(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {          /* init */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x3C);
        m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
        return;
    }
    enemy_hit_players(m, a0);                              /* $105AE */
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x0C);
        enemy_3F_state3(m, a0);
        return;
    }
    if ((s16)ga_read16(m, 0xFFC26C) <= 2)
        ga_write8(m, a0 + 0x4C, 0x04);                     /* $105D6 */
    enemy_3F_action(m, a0);
}

/* $105E0 (state $14): exit (stands up and walks back). */
static void enemy_3F_state5(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {          /* init */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x80;
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;
        ga_write8(m, a0 + 0x42, 0x34);
        enemy_3F_action(m, a0);
        return;
    }
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x02) {                /* $105FE */
        ga_write8(m, a0 + 0x4C, 0x0C);
        enemy_3F_state3(m, a0);
        return;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80)
        ga_write8(m, a0 + 0x4C, 0x04);                     /* $1061A */
    enemy_3F_action(m, a0);
}

/* $10624 (estado $18): pisca $28 quadros e morre (tira a vida do contador). */
static void enemy_3F_state6(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {          /* init */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x38);
        ga_write16(m, a0 + 0x56, 0x28);
        return;
    }
    if ((u16)(ga_read16(m, a0 + 0x56) - 1) == 0) {         /* $1063A */
        enemy_kill_slot(m, a0, 1, 2);                      /* $10652 $D104 */
        return;
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));
    m->ram[(a0 + 2) & 0xFFFF] ^= 0x80;                     /* $10640 bchg */
    enemy_3F_action(m, a0);
}

/* $10656 (state $1C): arrival — turns at the edge and starts the charge. */
static void enemy_3F_state7(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {          /* init */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0);
    }
    if (enemy_cd1e(m, a0)) {                               /* $10664 */
        ga_write8(m, a0 + 0x4C, 0x04);
        m->ram[(a0 + 0x49) & 0xFFFF] |= 0x01;
    }
    enemy_3F_action(m, a0);
}

/* $FF30/$FF4A/$FF84: handler for types $3F/$40/$41 (init + 8 states). */
static void enemy_type3F(GaMachine *m, u32 a0, u8 type) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {                   /* bset #7,(a0) */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->stage_enemy_inits++;
        switch (type) {
        case 0x3F:                                         /* $FF3A */
            ga_write8(m, a0 + 0x64, 0x20);
            ga_write8(m, a0 + 0x4C, 0x10);
            break;
        case 0x40:                                         /* $FF4A */
            if (!(m->ram[0xC104] & 0x02)) {
                u32 a5 = magic_free_580(m);                /* $FF5C jsr $8820 */
                ga_write16(m, a5, 0x2800);                 /* $FF62: efeito $28 */
            }
            ga_write8(m, a0 + 0x4C, 0x04);                 /* $FF66 */
            if (m->ram[0xC104] & 0x02)
                ga_write8(m, a0 + 0x4C, 0x1C);
            ga_write8(m, a0 + 0x64, 0x30);                 /* $FF7A */
            break;
        case 0x41:                                         /* $FF84 */
            ga_write8(m, a0 + 0x4C, 0x04);
            if (m->ram[0xC104] & 0x02)
                ga_write8(m, a0 + 0x4C, 0x1C);
            ga_write8(m, a0 + 0x64, 0x40);                 /* $FFA0 */
            break;
        default:
            break;
        }
        /* $FFA6: common footer (the $3F does not call the $D06C: the +$8 comes from the wave) */
        enemy_d0cc(m, a0);
        if (m->ram[0xC104] & 0x02) {                       /* $FFAA */
            ga_write8(m, a0 + 0x64, 0x30);
            if (m->ram[0xFE2B] != 8)                       /* $FFB8 */
                ga_write8(m, a0 + 0x64, 0x38);
        }
        ga_write32(m, a0 + 0x6C, 0x00040252u);
        ga_write16(m, a0 + 0x7C, 0x0034);
        ga_write8(m, a0 + 0x17, 0x20);
        ga_write32(m, a0 + 0x0E, 0x000737AEu);
        ga_write8(m, a0 + 0x5C, 0x03);
        return;
    }
    switch (m->ram[(a0 + 0x4C) & 0xFFFF] & 0x7F) {         /* $FFEA */
    case 0x00: enemy_3F_state0(m, a0); break;              /* $10018 */
    case 0x04: enemy_3F_state1(m, a0); break;              /* $10280 */
    case 0x08: enemy_3F_state2(m, a0); break;              /* $10398 */
    case 0x0C: enemy_3F_state3(m, a0); break;              /* $10436 */
    case 0x10: enemy_3F_state4(m, a0); break;              /* $10598 */
    case 0x14: enemy_3F_state5(m, a0); break;              /* $105E0 */
    case 0x18: enemy_3F_state6(m, a0); break;              /* $10624 */
    case 0x1C: enemy_3F_state7(m, a0); break;              /* $10656 */
    default:
        m->stage_enemy_pending |= 1u << 7;
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Types $47/$48/$49 ($10D76/$10D94) — the "champions" enemies of scene 2 */
/* (Stage 3). The $47 creates the effect $28 in ARCADE (like the $40) and the init    */
/* common ($10D9C) gives HP $40, setup wave art, animation $7C718 and   */
/* a AI itself of 7 states/13 actions ($10E20..$1167C).                  */
/* ------------------------------------------------------------------ */

static void enemy_47_action(GaMachine *m, u32 a0);
static void enemy_47_state3(GaMachine *m, u32 a0);

/* $11334 (actions $00/$04): walk — $B4E8 restarts animation $0, the
 * $C56C locks on the strip and the $CA0A integrates. */
static void enemy_47_act0(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {      /* bset #7,$42 */
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x43, 0);
        m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x02;
        ga_write8(m, a0 + 0x15, 0x14);
        ga_write8(m, a0 + 0x16, 0x14);
        ga_write16(m, a0 + 0x12, 0);
        anim_tbl_reset(m, a0, 1);              /* $1135A jsr $B4E8 */
    }
    enemy_c56c(m, a0);                         /* $11360 */
    enemy_ca0a(m, a0);                         /* $11364 */
    (void)anim_tbl_advance(m, a0, 1);          /* $11368 bra $D0C6 */
}

/* $1136C (action $08): hit 1 — +$1 = $10, animation 4, sound $AD. */
static void enemy_47_act2(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 1, 0x10);            /* $11374 */
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;
        ga_sound_sfx(m, 0xAD);                 /* $11382 jsr $3492 */
        ga_write8(m, a0 + 0x43, 5);
        ga_write16(m, a0 + 0x12, 4);
        ga_write8(m, a0 + 0x15, 8);
        ga_write8(m, a0 + 0x16, 8);
        anim_tbl_reset(m, a0, 1);              /* $113A0 bra $D0C0 */
        return;
    }
    enemy_d11e(m, a0);                         /* $113A4 */
    if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0)    /* $113A8 */
        m->ram[(a0 + 0x4F) & 0xFFFF]--;
    (void)anim_tbl_advance(m, a0, 1);          /* $113B4 bra $D0C6 */
}

/* $113B8 (action $0C): hit 2 — animation 6. */
static void enemy_47_act3(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 1, 0x10);
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;
        ga_write8(m, a0 + 0x43, 5);
        ga_write16(m, a0 + 0x12, 8);
        ga_write8(m, a0 + 0x15, 6);
        ga_write8(m, a0 + 0x16, 6);
        anim_tbl_reset(m, a0, 1);              /* $113E4 bra $D0C0 */
        return;
    }
    enemy_d11e(m, a0);                         /* $113E8 */
    (void)anim_tbl_advance(m, a0, 1);          /* $113EC bra $D0C6 */
}

/* $113F0 (actions $10/$14): stunned — $10 frames; with life at zero swap
 * the sound bank ($340A) and go to state $14 (death). */
static void enemy_47_act45(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x20;   /* $113F8 */
        ga_write16(m, a0 + 0x56, 0x0010);
        ga_write16(m, a0 + 0x12, 0x0014);
        ga_write8(m, a0 + 0x15, 0x14);
        ga_write8(m, a0 + 0x16, 0x14);
        anim_tbl_reset(m, a0, 1);              /* $11416 jsr $B4E8 */
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));
    if (ga_read16(m, a0 + 0x56) == 0) {        /* $11420 */
        if ((s8)m->ram[(a0 + 0x64) & 0xFFFF] > 0) {
            ga_write8(m, a0 + 0x4C, 0x10);     /* $11428 fights again */
        } else {
            ga_sound_load_driver(m, 0x1E0E8u, 0x1F);   /* $11430/$11432 jsr $340A */
            ga_write8(m, a0 + 0x4C, 0x14);     /* $11438 morte */
        }
    }
    (void)anim_tbl_advance(m, a0, 1);          /* $1143E bra $D0C6 */
}

/* $11442 (action $18): jump/air attack (+$34 = -4.0, +$2C doubled). */
static void enemy_47_act6(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x56, 0x0008);
        ga_write32(m, a0 + 0x34, 0xFFFC0000u);      /* $11450 */
        ga_write32(m, a0 + 0x30, 0);                /* $11458 */
        m->ram[(a0 + 0x46) & 0xFFFF] |= 0x40;      /* $11460 */
        enemy_ca0a(m, a0);                          /* $11466 */
        ga_write32(m, a0 + 0x2C, 0x00012000u);      /* $1146A */
        if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))
            ga_write32(m, a0 + 0x2C, 0xFFFEE000u);  /* $1147A */
        ga_write32(m, a0 + 0x2C,
                   ga_read32(m, a0 + 0x2C) * 2u);   /* $11482 lsl.l #1 */
        ga_write16(m, a0 + 0x12, 0x0010);
        ga_write8(m, a0 + 0x15, 0x14);
        ga_write8(m, a0 + 0x16, 0x14);
        anim_tbl_reset(m, a0, 1);              /* $1149E jsr $B4E8 */
    }
    enemy_c912(m, a0);                         /* $114A4 */
    enemy_c974(m, a0);                         /* $114A8 */
    if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x40))
        ga_write8(m, a0 + 0x42, 0x14);         /* $114B6 */
    else
        enemy_ca0a(m, a0);                     /* $114BE */
    {
        u16 d1 = (u16)(ga_read16(m, a0 + 0x56) - 1);
        if (d1 != 0) {
            ga_write16(m, a0 + 0x56, d1);      /* $114CA */
            (void)anim_tbl_advance(m, a0, 1);  /* $114CE bra $D0C6 */
        } else {
            anim_tbl_reset(m, a0, 1);          /* $114D2 bra $D0C0 */
        }
    }
}

/* $114D6/$11534/$11592 (actions $1C/$20/$24): waits in two phases — the
 * first counter (+$56) sets +$4E bit6, the second (+$4F) sets bit7. */
static void enemy_47_wait2(GaMachine *m, u32 a0, u16 d56, u8 d4f, u16 d12) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x56, d56);
        ga_write8(m, a0 + 0x4F, d4f);
        ga_write16(m, a0 + 0x12, d12);
        ga_write8(m, a0 + 0x15, 0x0A);
        ga_write8(m, a0 + 0x16, 0x0A);
        anim_tbl_reset(m, a0, 1);              /* $1155A jsr $B4E8 */
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80) {         /* $11502 */
        anim_tbl_reset(m, a0, 1);
        return;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x40) {         /* $1150A */
        m->ram[(a0 + 0x4F) & 0xFFFF]--;                /* $11512 */
        if (m->ram[(a0 + 0x4F) & 0xFFFF] == 0)
            m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x80;      /* $11518 */
        anim_tbl_reset(m, a0, 1);                      /* $11530 bra $D0C0 */
        return;
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));
    if (ga_read16(m, a0 + 0x56) == 0)
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;          /* $11526 */
    (void)anim_tbl_advance(m, a0, 1);                  /* $1152C bra $D0C6 */
}

/* $115F0 (action $28): long wait ($28 frames) and sets +$4E bit7. */
static void enemy_47_actA(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x56, 0x0028);
        ga_write16(m, a0 + 0x12, 0x0024);
        ga_write8(m, a0 + 0x15, 0x14);
        ga_write8(m, a0 + 0x16, 0x14);
        anim_tbl_reset(m, a0, 1);              /* $11610 jsr $B4E8 */
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));
    if (ga_read16(m, a0 + 0x56) == 0)
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x80;  /* $1161C */
    (void)anim_tbl_advance(m, a0, 1);          /* $11622 bra $D0C6 */
}

/* $11626 (action $2C): publishes sub-action $1B and restarts animation $14. */
static void enemy_47_actB(GaMachine *m, u32 a0) {
    ga_write8(m, a0 + 0x43, 0x1B);             /* $11626 */
    ga_write16(m, a0 + 0x12, 0x0014);
    anim_tbl_reset(m, a0, 1);                  /* $11632 bra $D0C0 */
}

/* $11636 (action $30): restores the sub-action and restarts animation 0. */
static void enemy_47_actC(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x43, 0);            /* $1163E */
        ga_write8(m, a0 + 0x46, 0);            /* $11644 */
        ga_write16(m, a0 + 0x12, 0);           /* $1164A */
    }
    anim_tbl_reset(m, a0, 1);                  /* $11650/$11654 bra $D0C0 */
}

/* $112F2: dispatch of actions for $42 (the code is the byte offset ×4). */
static void enemy_47_action(GaMachine *m, u32 a0) {
    u8 act = (u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F);
    switch (act) {
    case 0x00: case 0x04: enemy_47_act0(m, a0); break;
    case 0x08: enemy_47_act2(m, a0); break;
    case 0x0C: enemy_47_act3(m, a0); break;
    case 0x10: case 0x14: enemy_47_act45(m, a0); break;
    case 0x18: enemy_47_act6(m, a0); break;
    case 0x1C: enemy_47_wait2(m, a0, 0x000F, 0x14, 0x0018); break;
    case 0x20: enemy_47_wait2(m, a0, 0x0019, 0x23, 0x001C); break;
    case 0x24: enemy_47_wait2(m, a0, 0x000F, 0x14, 0x0020); break;
    case 0x28: enemy_47_actA(m, a0); break;
    case 0x2C: enemy_47_actB(m, a0); break;
    case 0x30: enemy_47_actC(m, a0); break;
    default:
        m->stage_enemy_pending |= 1u << 8;
        break;
    }
}

/* $10E20 (estado $00): persegue, escolhe o alvo e decide o ataque. */
static void enemy_47_state0(GaMachine *m, u32 a0) {
    u32 a1 = 0;
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {     /* $10E20 */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x30);
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x20;
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;
        ga_write8(m, a0 + 0x4F, 1);
        ga_write16(m, a0 + 0x4A, 0);
        return;
    }
    {   /* $10E48: +$4F-- without going below 0 */
        u8 v = m->ram[(a0 + 0x4F) & 0xFFFF];
        if (v != 0)                                  /* $10E4C subq.b / $10E4E bcs */
            m->ram[(a0 + 0x4F) & 0xFFFF] = (u8)(v - 1);
    }
    enemy_hit_players(m, a0);                          /* $10E54 jsr $BC42 */
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x0C);
        enemy_47_state3(m, a0);
        return;
    }
    enemy_cb4a(m, a0);                                 /* $10E74 */
    if (m->ram[(a0 + 0x48) & 0xFFFF] & 0x10)
        a1 = 0xFFD000u;                                /* $10E92 */
    else if (m->ram[(a0 + 0x48) & 0xFFFF] & 0x08)
        a1 = 0xFFD080u;                                /* $10E98 */
    else {
        ga_write8(m, a0 + 0x4C, 0x04);                 /* $10E88 */
        enemy_47_action(m, a0);
        return;
    }
    if (m->ram[(a1 + 3) & 0xFFFF] & 0x01)
        goto l_10F12;                                  /* $10EA2 bne */
    {
        /* $10EA6-$10EC6: box $7F/$7D. The original `bhi` never deviates
         * ($BBF8 returns Z=1 on error and C=1 on success): both paths
         * fall through to $10ED0, which requires +$48 bit7. Preserved as is. */
        u16 d0 = (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0x7D : 0x7F;
        (void)stage_hit_vs_box(m, a0, a1, d0);
    }
    if (!(m->ram[(a0 + 0x48) & 0xFFFF] & 0x80))
        goto l_10F12;                                  /* $10ED0 */
    {
        u16 d0 = enemy_cf86(m, a0, a1);                /* $10EDA */
        if (d0 == 3 || d0 == 4)
            goto l_10F12;
        m->ram[(a0 + 0x4D) & 0xFFFF] = (u8)d0;         /* $10EEC */
        ga_write32(m, a0 + 0x58, a1);
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0xC0;     /* $10EF6/$10EFC */
        ga_write8(m, a0 + 0x4C, 0x08);
        ga_write8(m, a0 + 0x42, 0x00);
        enemy_47_action(m, a0);
        return;
    }
l_10F12:
    ga_write8(m, a0 + 0x4D, 0);                        /* $10F12 */
    m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0xC0;
    if (m->ram[0xD000] != 0) {                         /* $10F22 */
        if (!(m->ram[0xD002] & 0x08))
            goto l_10F5C;
        if (m->ram[0xD080] == 0)
            goto l_10F52;
        if (!(m->ram[0xD082] & 0x08))
            goto l_10F5C;
    } else {
        if (m->ram[0xD080] == 0)
            goto l_10F52;
        if (!(m->ram[0xD082] & 0x08))
            goto l_10F5C;
    }
l_10F52:
    ga_write8(m, a0 + 0x4C, 0x04);                     /* $10F52 */
    enemy_47_action(m, a0);
    return;
l_10F5C:
    {
        u16 v = (u16)(ga_read16(m, a0 + 0x4A) - 1);    /* $10F5C */
        ga_write16(m, a0 + 0x4A, v);
        if (v == 0xFFFF) {   /* borrow: a palavra era 0 */
            ga_write16(m, a0 + 0x4A, 2);
            enemy_cd40(m, a0, a1);                     /* $10F68 */
        }
    }
    enemy_ca44(m, a0, a1, 0, 4);                       /* $10F6C */
    enemy_47_action(m, a0);
}

/* $10F74 (estado $04): investida — testa o golpe ($BBC6) e recua ao estado 0. */
static void enemy_47_state1(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {      /* $10F74 */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x30);
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x20;
        return;
    }
    enemy_hit_players(m, a0);                          /* $10F8A */
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x0C);
        enemy_47_state3(m, a0);
        return;
    }
    if ((m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) ||       /* $10FAA/$10FB4 */
        (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40)) {
        enemy_47_action(m, a0);
        return;
    }
    if (m->ram[0xD000] != 0) {                         /* $10FBE */
        if (!(m->ram[0xD002] & 0x08))
            goto l_11002;
        if (m->ram[0xD080] == 0)
            goto l_10FEE;
        if (!(m->ram[0xD082] & 0x08))
            goto l_11002;
    } else {
        if (m->ram[0xD080] == 0)
            goto l_10FEE;
        if (!(m->ram[0xD082] & 0x08))
            goto l_11002;
    }
l_10FEE:
    if (ga_read8(m, a0 + 0x42) != 0xB0)                /* $10FEE */
        ga_write8(m, a0 + 0x42, 0x30);
    enemy_47_action(m, a0);
    return;
l_11002:
    {
        u16 d0 = (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0x2E : 0x25;   /* $11002..$1100E: bit0 -> $2E */
        if (enemy_bbc6(m, a0, d0)) {                   /* $11012 carry */
            ga_write8(m, a0 + 0x4D, 0);
            ga_write8(m, a0 + 0x4C, 0x08);
            enemy_47_action(m, a0);                    /* $11028 */
            return;
        }
    }
    enemy_cb4a(m, a0);                                 /* $1102C */
    if ((m->ram[(a0 + 0x48) & 0xFFFF] & 0x10) ||
        (m->ram[(a0 + 0x48) & 0xFFFF] & 0x08)) {
        ga_write8(m, a0 + 0x4C, 0x00);
        enemy_47_action(m, a0);
        return;
    }
    (void)enemy_find_target(m, a0);                    /* $1104A jsr $C416 */
    if (ga_read32(m, a0 + 0x58) == 0) {
        ga_write8(m, a0 + 0x42, 0x30);                 /* $11054 */
    } else if (ga_read8(m, a0 + 0x42) != 0x80 &&
               ga_read8(m, a0 + 0x42) != 0x84) {
        ga_write8(m, a0 + 0x42, 0);                    /* $1106C */
    }
    {
        u32 a1 = ga_read32(m, a0 + 0x58);
        if (a1 == 0)
            a1 = 0xFFD080u;                            /* $C42A do $C416 */
        enemy_ca44(m, a0, a1, 0, 4);                   /* $11072 */
    }
    enemy_47_action(m, a0);
}

/* $1107A (state $08): executes the sequence from table $11658[+$4D]. */
static void enemy_47_state2(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {      /* $1107A */
        u32 a2 = ga_read32(m, 0x11658u +
                           (u32)m->ram[(a0 + 0x4D) & 0xFFFF] * 4u);
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 0x4E) & 0xFFFF] = ga_read8(m, a2);        /* $11096 */
        m->ram[(a0 + 0x50) & 0xFFFF] = ga_read8(m, a2 + 1);    /* $1109C */
        m->ram[(a0 + 0x42) & 0xFFFF] = ga_read8(m, a2 + 2);    /* $110A2 */
        m->ram[(a0 + 0x4F) & 0xFFFF] = ga_read8(m, a2 + 3);    /* $110A8 */
        ga_write16(m, a0 + 0x56, ga_read16(m, a2 + 4));        /* $110AE */
        ga_write32(m, a0 + 0x52, a2 + 6);                      /* $110B6 */
        enemy_47_action(m, a0);
        return;
    }
    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x80;            /* $110BE */
    enemy_hit_players(m, a0);                          /* $110C4 */
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x0C);
        enemy_47_state3(m, a0);
        return;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x01) {         /* $110E4 */
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x10)
            goto l_1110A;
        goto l_11108;
    }
    if (ga_read8(m, a0 + 0x56) == m->ram[(a0 + 0x14) & 0xFFFF] &&
        m->ram[(a0 + 0x16) & 0xFFFF] == 1)
        goto l_1110A;
l_11108:
    enemy_47_action(m, a0);                            /* $11108/$11114 */
    return;
l_1110A:
    ga_write8(m, a0 + 0x4C, 0x00);                     /* $1110A */
    enemy_47_action(m, a0);
}

/* $11118 (state $0C): took a hit — chooses the sound/sub-action by the attacker,
 * deducts life and returns to state 0 (or dies). */
static void enemy_47_state3(GaMachine *m, u32 a0) {
    u32 a1;
    u8 d0, d2, d7 = 0;
    u16 d1 = 0;

    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {      /* $11118 */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x80;
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;
        goto l_11172;
    }
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x02) {            /* $11134 */
        ga_write8(m, a0 + 0x4C, 0x0C);
        enemy_47_state3(m, a0);                        /* bra $11118 */
        return;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80) {         /* $11144 */
        ga_write8(m, a0 + 0x4C, 0x00);
        enemy_47_action(m, a0);
        return;
    }
    if (!(m->ram[(a0 + 0x4E) & 0xFFFF] & 0x40)) {      /* $11158 */
        enemy_47_action(m, a0);
        return;
    }
    enemy_hit_players(m, a0);                          /* $11162 */
    if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x40)) {
        enemy_47_action(m, a0);                        /* $1116E bra $112F2 */
        return;
    }
l_11172:
    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;            /* $11172 */
    m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x40;
    a1 = ga_read32(m, a0 + 0x38);                      /* atacante */
    d0 = m->ram[(a1 + 0x43) & 0xFFFF];                 /* his action */
    d2 = m->ram[(a0 + 0x43) & 0xFFFF];                 /* own action */
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x02)              /* $1118A bit1 */
        goto l_11248;
    if (d0 == 7) {                                     /* $11194: sub-action 7 of
                                                        * attacker does not cause damage */
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;          /* $1119C */
        enemy_47_action(m, a0);                        /* $111A2 bra $112F2 */
        return;
    }
    d1 = 0x181A;                                       /* $111A6 */
    d7 = 0x95;
    if (d0 == 9 || d0 == 0x0A || d0 == 0x0B || d0 == 0x0C || d0 == 6)
        goto l_1121C;
    d7 = 0x93;                                         /* $111CA */
    if (d0 == 5)
        goto l_1121C;
    if ((m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) ||
        (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40))
        goto l_1121C;
    d7 = 0x91;                                         /* $111E2 */
    if (d0 == 3)
        goto l_111F2;
    d7 = 0x92;                                         /* $111EA */
    if (d0 == 4)
        goto l_111F2;
    if (d0 != 8)
        goto l_1121C;                                  /* $11204 */
    d7 = 0x94;
    d1 = 0x1C0F;
    if (d2 == 0x0F)
        d1 = 0x2010;
    goto l_1121C;
l_111F2:
    d1 = 0x1C0D;
    if (d2 >= 0x0D)
        d1 = 0x200E;
l_1121C:
    ga_sound_cmd6(m, d7);                              /* $1121C jsr $34C8 */
    {
        u8 d3 = m->ram[(a1 + 1) & 0xFFFF];             /* $11222 dano */
        enemy_d0ee(m, d3);
        m->ram[(a0 + 0x64) & 0xFFFF] =
            (u8)(m->ram[(a0 + 0x64) & 0xFFFF] - d3);
        if ((s8)m->ram[(a0 + 0x64) & 0xFFFF] <= 0) {
            d1 = 0x181A;
            ga_sound_cmd6(m, 0x95);                    /* $11230 */
        }
    }
l_1123C:
    ga_write16(m, a0 + 0x42, d1);                      /* $1123C */
    m->ram[(a0 + 0x14) & 0xFFFF] = 0;
    enemy_47_action(m, a0);
    return;
l_11248:
    {
        u8 d3 = m->ram[(a0 + 7) & 0xFFFF];             /* $11248 */
        m->ram[(a0 + 0x64) & 0xFFFF] =
            (u8)(m->ram[(a0 + 0x64) & 0xFFFF] - d3);
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x02;
    }
    d1 = 0x181A;
    d7 = 0x95;
    ga_sound_cmd6(m, d7);                              /* $11230 */
    goto l_1123C;
}

/* $11258 (state $10): wait with animation $28; +$4E bit7 returns to $04. */
static void enemy_47_state4(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {      /* $11258 */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x80;
        ga_write8(m, a0 + 0x42, 0x28);
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;
        enemy_47_action(m, a0);
        return;
    }
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x02) {            /* $11276 */
        ga_write8(m, a0 + 0x4C, 0x0C);
        enemy_47_state3(m, a0);
        return;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80)           /* $11288 */
        ga_write8(m, a0 + 0x4C, 0x04);
    enemy_47_action(m, a0);
}

/* $1129C (estado $14): pisca 40 quadros e morre (o kill do $D104). */
static void enemy_47_state5(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {      /* $1129C */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x2C);
        ga_write16(m, a0 + 0x56, 0x0028);
        return;
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));
    if (ga_read16(m, a0 + 0x56) != 0) {                /* $112B2 */
        m->ram[(a0 + 2) & 0xFFFF] ^= 0x80;             /* bchg #7,$2 */
        enemy_47_action(m, a0);
        return;
    }
    enemy_kill_slot(m, a0, 1, 2);                      /* $112C2 bra $D104 */
}

/* $112CE (state $18): resumes walking when the target re-enters the lane ($CD1E). */
static void enemy_47_state6(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {      /* $112CE */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0);
    }
    if (enemy_cd1e(m, a0)) {                           /* $112DC carry */
        ga_write8(m, a0 + 0x4C, 0x04);
        m->ram[(a0 + 0x49) & 0xFFFF] |= 0x01;
    }
    enemy_47_action(m, a0);
}

/* $10D76/$10D94: init e AI of types $47/$48/$49 (Stage 3). */
static void enemy_type47(GaMachine *m, u32 a0, u8 type) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {               /* bset #7,(a0) */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->stage_enemy_inits++;
        if (type == 0x47) {                            /* $10D7E */
            if (!(m->ram[0xC104] & 0x02)) {
                u32 a5 = magic_free_580(m);            /* $10D86 jsr $8820 */
                ga_write16(m, a5, 0x2801);             /* $10D8C efeito $28 */
            }
        }
        ga_write8(m, a0 + 0x64, 0x40);                 /* $10D9C HP */
        if (m->ram[0xC104] & 0x02) {                   /* $10DA2 */
            ga_write8(m, a0 + 0x64, 0x68);             /* $10DAA */
            if (m->ram[0xFE2B] != 9)                   /* $10DB0 */
                ga_write8(m, a0 + 0x64, 0x40);         /* $10DB8 */
        }
        ga_write32(m, a0 + 0x6C, 0x00040252u);         /* $10DBE */
        ga_write32(m, a0 + 0x0E, 0x0007C718u);         /* $10DC6 */
        ga_write16(m, a0 + 0x7C, 0x0028);              /* $10DCE */
        ga_write8(m, a0 + 0x17, 0x20);                 /* $10DD4 */
        ga_write8(m, a0 + 0x5C, 0x05);                 /* $10DDA */
        ga_write8(m, a0 + 0x4C, 0x04);                 /* $10DE0 */
        if (m->ram[0xC104] & 0x02)                     /* $10DE6 */
            ga_write8(m, a0 + 0x4C, 0x18);             /* $10DEE */
        return;
    }
    switch (m->ram[(a0 + 0x4C) & 0xFFFF] & 0x7F) {     /* $10DF6 */
    case 0x00: enemy_47_state0(m, a0); break;          /* $10E20 */
    case 0x04: enemy_47_state1(m, a0); break;          /* $10F74 */
    case 0x08: enemy_47_state2(m, a0); break;          /* $1107A */
    case 0x0C: enemy_47_state3(m, a0); break;          /* $11118 */
    case 0x10: enemy_47_state4(m, a0); break;          /* $11258 */
    case 0x14: enemy_47_state5(m, a0); break;          /* $1129C */
    case 0x18: enemy_47_state6(m, a0); break;          /* $112CE */
    default:
        m->stage_enemy_pending |= 1u << 9;
        break;
    }
}

/* $B4EC: publishes the animation frame table at +$E/++$12 without resetting the
 * frame counter (+$14) — this is the body of $B4E8, which performs `clr.b $14` before. */
static void anim_tbl_publish(GaMachine *m, u32 a0, int mirror) {
    u16 d0 = ga_read16(m, a0 + 0x12);
    u32 tbl = ga_read32(m, a0 + 0x0E);

    if (mirror && (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))
        d0 = (u16)(d0 + ga_read16(m, a0 + 0x7C));
    (void)anim_script_body(m, a0, ga_read32(m, tbl + d0));
}

/* ================================================================== */
/* AI do chefe da cena final ($4A/$4B/$4C): 8 estados em $11726 e 15   */
/* actions in $11DD4. Transliterated instruction by instruction against the ROM;  */
/* where the original relies on "dead" flags (a `move` followed by      */
/* `beq`, for example) the flag is explicitly reproduced and annotated.  */
/* ================================================================== */

static void enemy_4a_action(GaMachine *m, u32 a0);   /* $11DD4 */
static void enemy_4a_state3(GaMachine *m, u32 a0);   /* $11B40 */

/* $11E1E (actions $00/$04): walk — $C56C holds in the range, $C974 only
 * rotates outside the "hard floor" (+$46 bit7) and $CA0A integrates. */
static void enemy_4a_act0(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {       /* $11E1E */
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x43, 0);                    /* $11E26 */
        ga_write8(m, a0 + 0x15, 0x14);                 /* $11E2C */
        ga_write8(m, a0 + 0x16, 0x14);                 /* $11E32 */
        m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x02;     /* $11E38 */
        ga_write16(m, a0 + 0x12, 0);                   /* $11E3E */
        anim_tbl_reset(m, a0, 1);                      /* $11E44 bra $D0C0 */
        return;
    }
    enemy_c56c(m, a0);                                 /* $11E48 */
    if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x80))        /* $11E4C: else two nops */
        enemy_c974(m, a0);                             /* $11E5A */
    enemy_ca0a(m, a0);                                 /* $11E5E */
    (void)anim_tbl_advance(m, a0, 1);                  /* $11E62 bra $D0C6 */
}

/* $11E66 (action $08): approach step — zero +$30 and quadruple +$2C. */
static void enemy_4a_act2(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {       /* $11E66 */
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x43, 1);                    /* $11E6E */
        ga_write8(m, a0 + 0x15, 5);                    /* $11E74 */
        ga_write8(m, a0 + 0x16, 5);                    /* $11E7A */
        ga_write16(m, a0 + 0x12, 8);                   /* $11E80 */
        anim_tbl_reset(m, a0, 1);                      /* $11E86 bra $D0C0 */
        return;
    }
    enemy_c56c(m, a0);                                 /* $11E8A */
    ga_write32(m, a0 + 0x30, 0);                       /* $11E8E */
    ga_write32(m, a0 + 0x2C, ga_read32(m, a0 + 0x2C) * 4u);   /* $11E92..$11E9A */
    if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x80))        /* $11E9E */
        enemy_c974(m, a0);                             /* $11EAC */
    enemy_ca0a(m, a0);                                 /* $11EB0 */
    (void)anim_tbl_advance(m, a0, 1);                  /* $11EB4 bra $D0C6 */
}

/* $11EB8 (action $0C): hit with window of $D17A; on hit (+$4E bit5) the
 * counterattack goes to +$51 = 3/4 according to the side, otherwise clears +$4D. */
static void enemy_4a_act3(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {       /* $11EB8 */
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 1, 0x10);                    /* $11EC0 dano do golpe */
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;     /* $11EC6 reabre a janela */
        ga_write8(m, a0 + 0x43, 5);                    /* $11ECC */
        ga_write8(m, a0 + 0x15, 5);                    /* $11ED2 */
        ga_write8(m, a0 + 0x16, 5);                    /* $11ED8 */
        ga_write16(m, a0 + 0x12, 4);                   /* $11EDE */
        anim_tbl_reset(m, a0, 1);                      /* $11EE4 bra $D0C0 */
        return;
    }
    enemy_d17a(m, a0);                                 /* $11EE8 */
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x20) {         /* $11EEC btst #5,$4e */
        ga_write8(m, a0 + 0x51, 3);                    /* $11EF4 */
        if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))    /* $11EFA bne $11F0E */
            ga_write8(m, a0 + 0x51, 4);                /* $11F02 */
    } else {
        m->ram[(a0 + 0x4D) & 0xFFFF] = 0;              /* $11F0A clr.b,$4d */
    }
    if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {           /* $11F0E move.b $4f,d0; beq $11F1A */
        u8 v = (u8)(m->ram[(a0 + 0x4F) & 0xFFFF] - 1); /* $11F14 subq.b #1,$4f */

        m->ram[(a0 + 0x4F) & 0xFFFF] = v;
        if (v != 0) {                                  /* $11F18 bne → $11EE4 → $D0C0 */
            anim_tbl_reset(m, a0, 1);
            return;
        }
    }
    (void)anim_tbl_advance(m, a0, 1);                  /* $11F1A bra $D0C6 */
}

/* $11F1E (action $10): spits out projectiles $52/$54 (or $61 in type $CC) through
 * the free slot of $8820, one per frame while +$4F descends. */
static void enemy_4a_act4(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {       /* $11F1E */
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 1, 8);                       /* $11F26 */
        ga_write8(m, a0 + 0x43, 6);                    /* $11F2C */
        ga_write8(m, a0 + 0x15, 0x14);                 /* $11F32 */
        ga_write8(m, a0 + 0x16, 0x14);                 /* $11F38 */
        ga_write16(m, a0 + 0x12, 0x10);                /* $11F3E */
        if (m->ram[a0 & 0xFFFF] == 0xCC) {             /* $11F44 */
            ga_write16(m, a0 + 0x12, 0x0C);            /* $11F4C */
            anim_tbl_reset(m, a0, 1);                  /* $11F52 bra $D0C0 */
        } else {
            anim_tbl_publish(m, a0, 1);                /* $11F56 jmp $B4EC */
        }
        return;
    }
    if (m->ram[(a0 + 0x4F) & 0xFFFF] == 0) {           /* $11F5C subq.b → bcs */
        anim_tbl_publish(m, a0, 1);                    /* $11F56 jmp $B4EC */
        return;
    }
    m->ram[(a0 + 0x4F) & 0xFFFF]--;                    /* $11F64 */
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x04) {         /* $11F68 has already fired */
        (void)anim_tbl_advance(m, a0, 1);              /* $12024 bra $D0C6 */
        return;
    }
    if (m->ram[a0 & 0xFFFF] == 0xCC) {                 /* $11F72 beq $11FA6 */
        u8 d0; u16 d1, d2, d3, d4; u32 d5;

        if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {       /* $11FA6 tst.b,$4f */
            (void)anim_tbl_advance(m, a0, 1);          /* $12024 bra $D0C6 */
            return;
        }
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x04;          /* $11FAE */
        d0 = 0x61;                                     /* $11FB4 */
        d2 = 0xFFE0;
        d5 = 0xFFFB8000u;                              /* $11FB8/$11FBC */
        if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)) {  /* $11FC2 espelho */
            d2 = 0x0020;
            d5 = 0x00048000u;                          /* $11FCA/$11FCE */
        }
        d1 = (u16)(ga_read16(m, a0 + 0x1C) + d2);      /* $11FD4/$11FD8 */
        d2 = 0xFFD4;                                   /* $11FDA */
        d4 = (u16)(ga_read16(m, a0 + 0x18) + d2);      /* $11FDE/$11FE2 */
        d2 = ga_read16(m, a0 + 0x20);                  /* $11FE4 */
        d3 = ga_read16(m, a0 + 0x24);                  /* $11FE8 */
        {
            u32 a5 = magic_free_580(m);                /* $11FEC jsr $8820 */
            ga_write8(m, a5, d0);                      /* $11FF2 only the type byte */
            ga_write16(m, a5 + 0x1C, d1);              /* $11FF4 */
            ga_write16(m, a5 + 0x20, d2);              /* $11FF8 */
            ga_write16(m, a5 + 0x24, d3);              /* $11FFC */
            ga_write16(m, a5 + 0x18, d4);              /* $12000 */
            ga_write32(m, a5 + 0x2C, d5);              /* $12004 */
            ga_write16(m, a5 + 0x08, ga_read16(m, a0 + 0x08));   /* $12008/$1200C */
            ga_write32(m, a5 + 0x60, a0);              /* $12010/$12012 dono */
            if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)
                m->ram[(a5 + 0x44) & 0xFFFF] |= 0x01;  /* $1201E */
        }
    } else {
        u8 d0 = (m->ram[a0 & 0xFFFF] == 0xCB) ? 0x54 : 0x52;   /* $11F92..$11FA0 */
        u32 a5 = magic_free_580(m);                    /* $11FEC jsr $8820 */

        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x04;          /* $11F7A */
        ga_write8(m, a5, d0);                          /* $11FF2 */
        ga_write16(m, a5 + 0x1C, ga_read16(m, a0 + 0x1C));     /* $11F80/$11FF4 */
        ga_write16(m, a5 + 0x20, ga_read16(m, a0 + 0x20));     /* $11F84/$11FF8 */
        ga_write16(m, a5 + 0x24, ga_read16(m, a0 + 0x24));     /* $11F88/$11FFC */
        ga_write16(m, a5 + 0x18, ga_read16(m, a0 + 0x18));     /* $11F8C/$12000 */
        ga_write32(m, a5 + 0x2C, 0);                   /* $11F90 clr.l d5 → $12004 */
        ga_write16(m, a5 + 0x08, ga_read16(m, a0 + 0x08));     /* $12008/$1200C */
        ga_write32(m, a5 + 0x60, a0);                  /* $12010/$12012 */
        if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)
            m->ram[(a5 + 0x44) & 0xFFFF] |= 0x01;      /* $1201E */
    }
    (void)anim_tbl_advance(m, a0, 1);                  /* $12024 bra $D0C6 */
}

/* $12028 (action $14): boss spell — disables magic locks ($7130) and
 * selects the object in slot $D500 via the selected channel in +$4D: type
 * $09/$28, $0F/$08 or $14/$10. If the spell is still locked (+$C104 bit3),
 * it only undoes the setup. */
static void enemy_4a_act5(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {       /* $12028 */
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x43, 6);                    /* $12030 */
        ga_write8(m, a0 + 0x15, 0x14);                 /* $12036 */
        ga_write8(m, a0 + 0x16, 0x14);                 /* $1203C */
        ga_write16(m, a0 + 0x12, 0x0C);                /* $12042 */
        anim_tbl_reset(m, a0, 1);                      /* $12048 jmp $B4E8 */
        return;
    }
    if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {           /* $1204E move.b $4f,d0; subq.b #1,d0; bcs */
        m->ram[(a0 + 0x4F) & 0xFFFF]--;                /* $12056 */
        if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {       /* $1205A bne $D0C6 */
            (void)anim_tbl_advance(m, a0, 1);
            return;
        }
    } else {
        if (!(m->ram[0xC104] & 0x08)) {                /* $1208E btst #3,$c104 */
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x04; /* $12098 */
            m->ram[(a0 + 0x4D) & 0xFFFF] = 0;          /* $1209E */
        }
        anim_tbl_publish(m, a0, 1);                    /* $120A2 jmp $B4EC */
        return;
    }
    m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x04;              /* $1205E */
    /* $7130: as mesmas travas da magia do jogador. */
    m->ram[0xC1C1] |= 0x01;                            /* $7130 */
    m->ram[0xC104] |= 0x08;                            /* $7136 */
    ga_write32(m, 0xFFC204, 0);                        /* $713C */
    ga_write32(m, 0xFFC208, 0);                        /* $7140 */
    ga_write32(m, 0xFFC23E, 0);                        /* $7144 */
    ga_write32(m, 0xFFC242, 0);                        /* $7148 */
    ga_write16(m, 0xFFD500, 0x0928);                   /* $1206A tipo $09 sub $28 */
    if (m->ram[(a0 + 0x4D) & 0xFFFF] != 2) {           /* $12070 */
        ga_write16(m, 0xFFD500, 0x0F08);               /* $12078 tipo $0F sub $08 */
        if (m->ram[(a0 + 0x4D) & 0xFFFF] != 3)         /* $1207E */
            ga_write16(m, 0xFFD500, 0x1410);           /* $12086 tipo $14 sub $10 */
    }
    anim_tbl_publish(m, a0, 1);                        /* $120A2 jmp $B4EC */
}

/* $120A8 (action $18): wait for 16 frames; at the end decide between fighting again
 * (+$4C=$10) or dying (+$4C=$18, with sound bank $40). */
static void enemy_4a_act6(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {       /* $120A8 */
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x20;     /* $120B0 */
        ga_write16(m, a0 + 0x56, 0x10);                /* $120B6 */
        ga_write8(m, a0 + 0x15, 0x14);                 /* $120BC */
        ga_write8(m, a0 + 0x16, 0x14);                 /* $120C2 */
        ga_write16(m, a0 + 0x12, 0x18);                /* $120C8 */
        anim_tbl_reset(m, a0, 1);                      /* $120CE bra $D0C0 */
        return;
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));   /* $120D2 */
    if (ga_read16(m, a0 + 0x56) == 0) {                /* $120D6 bne → $120F4 */
        if ((s8)m->ram[(a0 + 0x64) & 0xFFFF] > 0) {
            ga_write8(m, a0 + 0x4C, 0x14);             /* $120DE returns to state $14 */
        } else {
            ga_write8(m, a0 + 0x4C, 0x18);             /* $120E6 morte */
            ga_sound_load_driver(m, 0x1E0E8u, 0x40);   /* $120EC/$120EE jsr $340A (d7 = $40) */
        }
    }
    (void)anim_tbl_advance(m, a0, 1);                  /* $120F4 bra $D0C6 */
}

/* $120F8 (action $1C): the death jump — with type $CB and life at zero, it releases
 * type $55 (the "soul") and falls with +$34 = -4.0 and +$2C doubled. */
static void enemy_4a_act7(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {       /* $120F8 */
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        if ((s8)m->ram[(a0 + 0x64) & 0xFFFF] <= 0 &&    /* $12102 bgt → pula */
            m->ram[a0 & 0xFFFF] == 0xCB) {              /* $12108 bne → pula */
            u32 a5 = magic_free_580(m);                /* $12120 jsr $8820 */

            ga_write8(m, a5, 0x55);                    /* $1211C/$12126 */
            ga_write16(m, a5 + 0x1C, ga_read16(m, a0 + 0x1C));    /* $12110/$12128 */
            ga_write16(m, a5 + 0x20, (u16)(ga_read16(m, a0 + 0x20) + 2));   /* $1212C/$1212E */
            ga_write16(m, a5 + 0x18, (u16)(ga_read16(m, a0 + 0x18) - 0x40));/* $12132/$12136 */
            ga_write16(m, a5 + 0x08, ga_read16(m, a0 + 0x08));    /* $1213A/$1213E */
            ga_write32(m, a5 + 0x60, a0);              /* $12142/$12144 dono */
            if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)
                m->ram[(a5 + 0x44) & 0xFFFF] |= 0x01;  /* $12150 */
        }
        ga_write16(m, a0 + 0x56, 8);                   /* $12156 */
        ga_write32(m, a0 + 0x34, 0xFFFC0000u);         /* $1215C */
        ga_write32(m, a0 + 0x30, 0);                   /* $12164 */
        (void)ga_read16(m, a0 + 0x24);                 /* $12168 d0 morto */
        m->ram[(a0 + 0x46) & 0xFFFF] |= 0x40;          /* $1216C no ar */
        enemy_ca0a(m, a0);                             /* $12172 */
        ga_write32(m, a0 + 0x2C, 0x00012000u);         /* $12176 */
        if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))    /* $1217E */
            ga_write32(m, a0 + 0x2C, 0xFFFEE000u);     /* $12186 */
        ga_write32(m, a0 + 0x2C, ga_read32(m, a0 + 0x2C) * 2u);   /* $1218E/$12194 */
        ga_write8(m, a0 + 0x15, 0x14);                 /* $12198 */
        ga_write8(m, a0 + 0x16, 0x14);                 /* $1219E */
        ga_write16(m, a0 + 0x12, 0x14);                /* $121A4 */
        anim_tbl_reset(m, a0, 1);                      /* $121AA bra $D0C0 */
        return;
    }
    enemy_c912(m, a0);                                 /* $121AE aterrissagem */
    enemy_c974(m, a0);                                 /* $121B2 */
    if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x40))        /* $121B6 */
        ga_write8(m, a0 + 0x42, 0x18);                 /* $121C0 atordoado */
    else
        enemy_ca0a(m, a0);                             /* $121C8 */
    {
        u16 d1 = (u16)(ga_read16(m, a0 + 0x56) - 1);   /* $121CC/$121D0 */

        if (d1 != 0) {
            ga_write16(m, a0 + 0x56, d1);              /* $121D4 */
            (void)anim_tbl_advance(m, a0, 1);          /* $121D8 bra $D0C6 */
        } else {
            anim_tbl_reset(m, a0, 1);                  /* $121DC bra $D0C0 */
        }
    }
}

/* $121E0/$1223C/$12298 (actions $20/$24/$28): waits in two phases — the first
 * counter (+$56) sets bit6, the second (+$4F) sets bit7. */
static void enemy_4a_wait2(GaMachine *m, u32 a0, u16 d56, u8 d4f, u16 d12) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {       /* $121E0/$1223C/$12298 */
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x56, d56);
        ga_write8(m, a0 + 0x4F, d4f);
        ga_write8(m, a0 + 0x15, 0x0A);
        ga_write8(m, a0 + 0x16, 0x0A);
        ga_write16(m, a0 + 0x12, d12);
        anim_tbl_reset(m, a0, 1);                      /* bra $D0C0 */
        return;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80) {         /* $1220A/$12266/$122C2 */
        anim_tbl_reset(m, a0, 1);                      /* bra $D0C0 */
        return;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x40) {         /* $12212/$1226E/$122CA */
        u8 v = (u8)(m->ram[(a0 + 0x4F) & 0xFFFF] - 1); /* subq.b #1,$4f */

        m->ram[(a0 + 0x4F) & 0xFFFF] = v;
        if (v != 0) {
            anim_tbl_reset(m, a0, 1);
            return;
        }
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x80;          /* bset #7,$4e */
        anim_tbl_reset(m, a0, 1);                      /* bra $D0C0 */
        return;
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));   /* subq.w #1,$56 */
    if (ga_read16(m, a0 + 0x56) == 0)
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;          /* bset #6,$4e */
    (void)anim_tbl_advance(m, a0, 1);                  /* bra $D0C6 */
}

/* $122F4 (action $2C): long wait ($28 frames) and sets +$4E bit7. */
static void enemy_4a_actA(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {       /* $122F4 */
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x56, 0x28);                /* $122FC */
        ga_write8(m, a0 + 0x15, 0x14);                 /* $12302 */
        ga_write8(m, a0 + 0x16, 0x14);                 /* $12308 */
        ga_write16(m, a0 + 0x12, 0x28);                /* $1230E */
        anim_tbl_reset(m, a0, 1);                      /* $12314 bra $D0C0 */
        return;
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));   /* $12318 */
    if (ga_read16(m, a0 + 0x56) == 0)
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x80;          /* $1231E */
    (void)anim_tbl_advance(m, a0, 1);                  /* $12324 bra $D0C6 */
}

/* $12328 (action $30): publishes sub-action $1B and restarts animation $18. */
static void enemy_4a_actB(GaMachine *m, u32 a0) {
    ga_write8(m, a0 + 0x43, 0x1B);                     /* $12328 */
    ga_write16(m, a0 + 0x12, 0x18);                    /* $1232E */
    anim_tbl_reset(m, a0, 1);                          /* $12334 bra $D0C0 */
}

/* $12338 (action $34): restores sub-action/direction and restarts animation 0. At the end
 * of init the original falls into $D0C0 (restart), not $D0C6 — preserved. */
static void enemy_4a_actC(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {       /* $12338 */
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x43, 0);                    /* $12340 */
        ga_write8(m, a0 + 0x46, 0);                    /* $12346 */
        ga_write8(m, a0 + 0x15, 0x14);                 /* $1234C */
        ga_write8(m, a0 + 0x16, 0x14);                 /* $12352 */
        ga_write16(m, a0 + 0x12, 0);                   /* $12358 */
    }
    anim_tbl_reset(m, a0, 1);                          /* $12362 bra $D0C0 */
}

/* $12366 (action $38): only swaps the index of the animation table ($2C). */
static void enemy_4a_actD(GaMachine *m, u32 a0) {
    ga_write16(m, a0 + 0x12, 0x2C);                    /* $12366 */
    anim_tbl_reset(m, a0, 1);                          /* $1236C bra $D0C0 */
}

/* $11DD4: dispatch of the 15 shares of +$42 (masked with $7F). */
static void enemy_4a_action(GaMachine *m, u32 a0) {
    u8 act = (u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F); /* $11DD4..$11DE0 */

    switch (act) {
    case 0x00: case 0x04: enemy_4a_act0(m, a0); break; /* $11E1E */
    case 0x08: enemy_4a_act2(m, a0); break;            /* $11E66 */
    case 0x0C: enemy_4a_act3(m, a0); break;            /* $11EB8 */
    case 0x10: enemy_4a_act4(m, a0); break;            /* $11F1E */
    case 0x14: enemy_4a_act5(m, a0); break;            /* $12028 */
    case 0x18: enemy_4a_act6(m, a0); break;            /* $120A8 */
    case 0x1C: enemy_4a_act7(m, a0); break;            /* $120F8 */
    case 0x20: enemy_4a_wait2(m, a0, 0x000F, 0x14, 0x001C); break;   /* $121E0 */
    case 0x24: enemy_4a_wait2(m, a0, 0x0019, 0x23, 0x0020); break;   /* $1223C */
    case 0x28: enemy_4a_wait2(m, a0, 0x000F, 0x14, 0x0024); break;   /* $12298 */
    case 0x2C: enemy_4a_actA(m, a0); break;            /* $122F4 */
    case 0x30: enemy_4a_actB(m, a0); break;            /* $12328 */
    case 0x34: enemy_4a_actC(m, a0); break;            /* $12338 */
    case 0x38: enemy_4a_actD(m, a0); break;            /* $12366 */
    default:
        m->stage_enemy_pending |= 1u << 11;
        break;
    }
}

/* $11754 (state $00): pursues, selects the target, and decides the attack. It is the
 * richest machine of the boss: tests the attack box ($BBF8), the X range
 * ($CC96), and the distance ($CF86), can enable "teleport" (+$4C=$08 with
 * sub-action $00) or revert to state $04 when no target is standing. */
static void enemy_4a_state0(GaMachine *m, u32 a0) {
    u32 a1 = 0;

    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {       /* $11754 */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x34);                 /* $1175C */
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x20;          /* $11762 */
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;        /* $11768 */
        ga_write8(m, a0 + 0x4F, 0x80);                 /* $1176E */
        ga_write16(m, a0 + 0x4A, 0);                   /* $11774 */
        return;
    }
    enemy_hit_players(m, a0);                          /* $1177C jsr $BC42 */
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||          /* $11782/$1178A */
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x0C);                 /* $11792 */
        enemy_4a_state3(m, a0);                        /* bra $11B40 */
        return;
    }
    enemy_cb4a(m, a0);                                 /* $1179C bsr $CB4A */
    if (m->ram[(a0 + 0x48) & 0xFFFF] & 0x10) {         /* $117A0 btst #4 → $117BA */
        a1 = 0xFFD000u;
    } else if (m->ram[(a0 + 0x48) & 0xFFFF] & 0x08) {  /* $117A8 btst #3 → $117C0 */
        a1 = 0xFFD080u;
    } else {
        ga_write8(m, a0 + 0x4C, 0x04);                 /* $117B0 */
        enemy_4a_action(m, a0);                        /* bra $11DD4 */
        return;
    }
    if (m->ram[(a1 + 3) & 0xFFFF] & 0x01)              /* $117C4 bne $1187A */
        goto l_1187A;
    enemy_cf68(m, a0, a1);                             /* $117CE bsr $CF68 */
    if (!(m->ram[(a0 + 0x48) & 0xFFFF] & 0x80))        /* $117D2 beq $1187A */
        goto l_1187A;
    {
        u16 d0 = enemy_cf86(m, a0, a1);                /* $117DC bsr $CF86 */

        if (d0 == 3)                                   /* $117E4 */
            goto l_1183C;
        if (d0 == 4)                                   /* $117EA */
            goto l_118D8;
    }
    ga_write32(m, a0 + 0x58, a1);                      /* $117EE/$117F0 */
    if (!stage_hit_vs_box(m, a0, a1,                   /* $117F4..$11806 jsr $BBF8 */
                          (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0xA5 : 0xA6))
        goto l_118D8;                                  /* $1180C bcc (without carry) */
    m->ram[(a0 + 0x4D) & 0xFFFF] = 0;                  /* $11816 */
l_1181A:
    m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0xC0;         /* $1181A/$11820 bits 6,7 */
    ga_write8(m, a0 + 0x4C, 0x08);                     /* $11826 */
    ga_write8(m, a0 + 0x42, 0);                        /* $1182C */
    m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;         /* $11832 */
    enemy_4a_action(m, a0);                            /* bra $11DD4 */
    return;
l_1183C:
    if (enemy_d052(m, a0, a1) > 0)                     /* $1183C bgt $1187A */
        goto l_1187A;
    m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x02;              /* $11844 */
l_1184A:
    if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10))        /* $1184A beq $1189C */
        goto l_1189C;
    {
        s16 d2 = (s16)(ga_read16(m, a1 + 0x1C) -       /* $11852..$1185E |Δx| */
                       ga_read16(m, a0 + 0x1C));

        if (d2 < 0)
            d2 = (s16)-d2;
        if (d2 >= 0xC0)                                /* $11860 bcc $1189C */
            goto l_1189C;
    }
    ga_write8(m, a0 + 0x4D, 1);                        /* $11866 */
    m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x02;         /* $1186C */
    ga_write32(m, a0 + 0x58, a1);                      /* $11872/$11874 */
    goto l_1181A;                                      /* $11878 (does not clear +$4D) */
l_1187A:
    if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10)) {      /* $1187A btst #4,$46 */
        if (enemy_d052(m, a0, a1) < 0)                 /* $11882 blt $118D8 */
            goto l_118D8;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x02)           /* $1188A bne $1184A */
        goto l_1184A;
    {
        u16 d0 = enemy_cf86(m, a0, a1);                /* $11892 bsr $CF86 */

        if (d0 != 3)                                   /* $11896 bne $118B6 */
            goto l_118B6;
    }
l_1189C:
    if (enemy_cc96_out(m, a0))                         /* $1189C/$118A0 bcs $118D8 */
        goto l_118D8;
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x10)           /* $118A2 bset #4 / bne */
        goto l_118D8;
    m->ram[(a0 + 0x46) & 0xFFFF] |= 0x10;              /* $118A2 */
    ga_write8(m, a0 + 0x42, 8);                        /* $118AA */
    enemy_ca44(m, a0, a1, 0, 4);                       /* $118B0 bsr $CA44 */
    goto l_118D8;
l_118B6:
    if (enemy_d052(m, a0, a1) > 0)                     /* $118B6 bgt $118D8 */
        goto l_118D8;
    {
        u16 d0 = enemy_cf86(m, a0, a1);                /* flag de $CF86 (d0 vivo) */

        if (d0 != 5)                                   /* $118BE bne $118D8 */
            goto l_118D8;
    }
    if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10))        /* $118C4 beq $118D8 */
        goto l_118D8;
    ga_write8(m, a0 + 0x42, 0);                        /* $118CC */
    m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;         /* $118D2 */
l_118D8:
    m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0xC0;         /* $118D8/$118DE bits 6,7 */
    {
        u32 a6 = 0xFFD000u;                            /* $118E4 lea $d000.w,a6 */
        int z;                                         /* Z na chegada ao $11914 */

        if (m->ram[a6 & 0xFFFF] == 0) {                /* $118E8 tst/beq $11902 */
            a6 = 0xFFD080u;                            /* $11902 lea $d080.w,a6 */
            if (m->ram[a6 & 0xFFFF] == 0) {            /* $11906 tst/beq $11914 */
                z = 1;
                goto l_11914;
            }
        } else {
            if (!(m->ram[0xD002] & 0x08))              /* $118F0 btst/beq $1191E */
                goto l_1191E;
            a6 = 0xFFD080u;                            /* $118F8 lea $d080.w,a6 */
            if (m->ram[a6 & 0xFFFF] == 0) {            /* $11900 tst/beq $11914 */
                z = 1;
                goto l_11914;
            }
        }
        z = (m->ram[(a6 & 0xFFFF) + 2] & 0x08) != 0;   /* $1190C btst #3,$2(a6) */
        if (!z)                                        /* $11912 beq $1191E */
            goto l_1191E;

l_11914:
        (void)z;
        ga_write8(m, a0 + 0x4C, 0x04);                 /* $11914 move.b #$4,$4c */
        /* $1191A bne.w $11DD4: the move.b just set Z = 0 (value 4), so
         * the branch is ALWAYS taken. */
        enemy_4a_action(m, a0);
        return;
    }
l_1191E:
    {
        u16 old4a = ga_read16(m, a0 + 0x4A);
        ga_write16(m, a0 + 0x4A, (u16)(old4a - 1));    /* $1191E subq.w #1,$4a (grava sempre) */
        if (old4a == 0) {                              /* $11922 bcc not taken → borrow */
            ga_write16(m, a0 + 0x4A, 2);               /* $11924 */
            enemy_cd40(m, a0, a1);                     /* $1192A bsr $CD40 */
        }
    }
    if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10))        /* $1192E btst #4,$46 */
        enemy_ca44(m, a0, a1, 0, 4);                   /* $11936 bsr $CA44 */
    enemy_4a_action(m, a0);                            /* $1193A bra $11DD4 */
}

/* $1193E (state $04): attack — tests the hitbox ($BBC6) and returns to
 * the pursuer when the target flees outside the strip. */
static void enemy_4a_state1(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {       /* $1193E */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x34);                 /* $11946 */
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x20;          /* $1194C */
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;        /* $11952 */
        return;
    }
    enemy_hit_players(m, a0);                          /* $1195A jsr $BC42 */
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||          /* $11960/$11968 */
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x0C);                 /* $11970 */
        enemy_4a_state3(m, a0);                        /* bra $11B40 */
        return;
    }
    if ((m->ram[0xD000] != 0 && !(m->ram[0xD002] & 0x08)) ||
        (m->ram[0xD080] != 0 && !(m->ram[0xD082] & 0x08))) {
        goto l_119BE;                                 /* $1198C/$119B6: P dropped */
    }
    if (ga_read8(m, a0 + 0x42) != 0xB4)                /* $119AA cmpi #$b4 */
        ga_write8(m, a0 + 0x42, 0x34);                 /* $119B4 */
    enemy_4a_action(m, a0);                            /* $119BA → $11A32 bra $11DD4 */
    return;
l_119BE:
    if (enemy_bbc6(m, a0,                             /* $119BE..$119CE jsr $BBC6 */
                   (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0x2E : 0x25)) {   /* bit0 -> $2E (medido: d0.w = $002E) */
        m->ram[(a0 + 0x4D) & 0xFFFF] = 0;              /* $119D6 */
        ga_write8(m, a0 + 0x4C, 0x08);                 /* $119DA */
        enemy_4a_action(m, a0);                        /* $119E4 bra $11DD4 */
        return;
    }
    enemy_cb4a(m, a0);                                 /* $119E8 bsr $CB4A */
    if ((m->ram[(a0 + 0x48) & 0xFFFF] & 0x10) ||       /* $119EC/$119F4 */
        (m->ram[(a0 + 0x48) & 0xFFFF] & 0x08)) {
        ga_write8(m, a0 + 0x4C, 0x00);                 /* $119FC */
        enemy_4a_action(m, a0);
        return;
    }
    (void)enemy_find_target(m, a0);                    /* $11A06 jsr $C416 */
    if (ga_read32(m, a0 + 0x58) == 0) {                /* $11A0A tst.l */
        ga_write8(m, a0 + 0x42, 0x34);                 /* $11A10 */
    } else if (ga_read8(m, a0 + 0x42) != 0x80 &&
               ga_read8(m, a0 + 0x42) != 0x84) {       /* $11A18/$11A20 */
        ga_write8(m, a0 + 0x42, 0);                    /* $11A28 */
    }
    {
        u32 t = ga_read32(m, a0 + 0x58);

        if (t == 0)
            t = 0xFFD080u;                             /* $C42A do $C416 */
        enemy_ca44(m, a0, t, 0, 4);                    /* $11A2E bsr $CA44 */
    }
    enemy_4a_action(m, a0);                            /* $11A32 bra $11DD4 */
}

/* $11A36 (state $08): executes the sequence stored in +$4D; in the middle the
 * boss can "disappear" (bclr #7,$2) and reselect, and the type $CB copies the
 * palette from $C040 to $C0C0 with the upload request ($C17C bit0). */
static void enemy_4a_state2(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {       /* $11A36 */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
    } else {
        goto l_11A86;
    }
l_11A40:
    m->ram[(a0 + 0x51) & 0xFFFF] = 0;                  /* $11A40 */
    if (m->ram[(a0 + 0x4D) & 0xFFFF] == 0)             /* $11A44 */
        goto l_11A62;
    if (m->ram[(a0 + 0x4D) & 0xFFFF] == 1)             /* $11A4C */
        goto l_11A76;
    ga_write8(m, a0 + 0x42, 0x14);                     /* $11A54 */
    ga_write8(m, a0 + 0x4F, 0x16);                     /* $11A5A */
    enemy_4a_action(m, a0);                            /* $11A82 bra $11DD4 */
    return;
l_11A62:
    ga_write8(m, a0 + 0x42, 0x0C);                     /* $11A62 */
    ga_write8(m, a0 + 0x4F, 1);                        /* $11A68 */
    ga_write16(m, a0 + 0x56, 0x0505);                  /* $11A6E */
    enemy_4a_action(m, a0);
    return;
l_11A76:
    ga_write8(m, a0 + 0x42, 0x10);                     /* $11A76 */
    ga_write8(m, a0 + 0x4F, 0x16);                     /* $11A7C */
    enemy_4a_action(m, a0);
    return;
l_11A86:
    if (!(m->ram[0xC105] & 0x80)) {                    /* $11A86 btst #7,$c105 */
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x80;        /* $11A8E */
        enemy_hit_players(m, a0);                      /* $11A94 jsr $BC42 */
        if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||      /* $11A9A bne $11AAA */
            (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {      /* $11AA2 beq $11AC2 */
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x04; /* $11AAA */
            m->ram[(a0 + 0x4D) & 0xFFFF] = 0;          /* $11AB0 */
            m->ram[(a0 + 0x51) & 0xFFFF] = 0;          /* $11AB4 */
            ga_write8(m, a0 + 0x4C, 0x0C);             /* $11AB8 */
            enemy_4a_state3(m, a0);                    /* bra $11B40 */
            return;
        }
    }
l_11AC2:
    if (ga_read8(m, a0 + 0x42) == 0x8C) {              /* $11AC2 cmpi #$8c → $11AFC */
        u8 lo56 = (u8)(ga_read16(m, a0 + 0x56) & 0xFF); /* $11AFC move.b $56,d0 */

        if (lo56 != m->ram[(a0 + 0x14) & 0xFFFF]) {    /* $11B00 cmp.b $14 / bne */
            enemy_4a_action(m, a0);
            return;
        }
        if (m->ram[(a0 + 0x16) & 0xFFFF] != 1) {       /* $11B08 beq $11B14 */
            enemy_4a_action(m, a0);                    /* $11B10 bra $11DD4 */
            return;
        }
    } else {
        if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0)         /* $11ACA tst.b / bhi $11AF8 */
            goto l_11AF8;
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x04)       /* $11AD0 bne $11AF8 */
            goto l_11AF8;
        if (m->ram[a0 & 0xFFFF] == 0xCB) {             /* $11AD8 bne $11B14 */
            int i;

            for (i = 0; i < 8; i++) {                  /* $11AE0..$11AEC move.l ×8 */
                ga_write32(m, 0xFFC0C0u + (u32)i * 4u,
                           ga_read32(m, 0xFFC040u + (u32)i * 4u));
            }
            m->ram[0xC17C] |= 0x01;                    /* $11AF0 bset #0,$c17c */
        }
    }
l_11B14:
    if (m->ram[(a0 + 0x51) & 0xFFFF] != 0) {           /* $11B14 tst.b / beq $11B30 */
        if ((m->ram[a0 & 0xFFFF] & 0xFF) == 0xCB) {    /* $11B1A cmpi.b #$cb,(a0) */
            m->ram[(a0 + 0x4D) & 0xFFFF] =             /* $11B20/$11B24 */
                m->ram[(a0 + 0x51) & 0xFFFF];
            goto l_11A40;                              /* $11B28 bra $11A40 */
        }
        m->ram[(a0 + 0x51) & 0xFFFF] = 0;              /* $11B2C */
    }
l_11B30:
    ga_write8(m, a0 + 0x42, 0);                        /* $11B30 */
    ga_write8(m, a0 + 0x4C, 0);                        /* $11B36 */
    enemy_4a_action(m, a0);                            /* $11B3C bra $11DD4 */
    return;
l_11AF8:
    enemy_4a_action(m, a0);                            /* $11AF8 bra $11DD4 */
}

/* $11B40 (state $0C): took a hit — chooses sound/sub-action by attacker,
 * deducts life and returns to action; with +$3 bit1 uses +$7 damage. */
static void enemy_4a_state3(GaMachine *m, u32 a0) {
    u32 a1;
    u8 d0, d2, d7 = 0;
    u16 d1 = 0;

state_top:
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {       /* $11B40 */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;          /* $11B48 */
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x80;     /* $11B4E */
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;        /* $11B54 */
        goto l_11B9A;
    }
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x02) {            /* $11B5C */
        ga_write8(m, a0 + 0x4C, 0x0C);                 /* $11B64 */
        goto state_top;                                /* $11B6A bra $11B40 */
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80)           /* $11B6C: the `beq` of
                                                        * $11B7C is killed (move does
                                                        * not alter flags) — preserved */
        ga_write8(m, a0 + 0x4C, 0x00);                 /* $11B76 */
    if (!(m->ram[(a0 + 0x4E) & 0xFFFF] & 0x40)) {      /* $11B80 beq $11DD4 */
        enemy_4a_action(m, a0);
        return;
    }
    enemy_hit_players(m, a0);                          /* $11B8A jsr $BC42 */
    if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x40)) {         /* $11B90 beq $11DD4 */
        enemy_4a_action(m, a0);
        return;
    }
l_11B9A:
    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;            /* $11B9A */
    m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x40;         /* $11BA0 */
    a1 = ga_read32(m, a0 + 0x38);                      /* $11BA6 atacante */
    d0 = m->ram[(a1 + 0x43) & 0xFFFF];                 /* $11BAA his action */
    d2 = m->ram[(a0 + 0x43) & 0xFFFF];                 /* $11BAE own action */
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x02)              /* $11BB2 bne $11C6C */
        goto l_11C6C;
    if (d0 == 7) {                                     /* $11BBC: sub-action 7 of
                                                        * attacker does not cause damage */
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;          /* $11BC4 */
        enemy_4a_action(m, a0);                        /* $11BCA bra $11DD4 */
        return;
    }
    d1 = 0x1C1A;                                       /* $11BCE */
    d7 = 0x95;
    if (d0 == 9 || d0 == 0x0A || d0 == 0x0B || d0 == 0x0C || d0 == 6)  /* $11BD4..$11BF0 */
        goto l_11C44;
    d7 = 0x93;                                         /* $11BF2 */
    if (d0 == 5)                                       /* $11BF4 */
        goto l_11C44;
    if ((m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) ||       /* $11BFA */
        (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40))         /* $11C02 */
        goto l_11C44;
    d7 = 0x91;                                         /* $11C0A */
    if (d0 == 3)                                       /* $11C0C */
        goto l_11C1A;
    d7 = 0x92;                                         /* $11C12 */
    if (d0 != 4)                                       /* $11C14 bne $11C2C */
        goto l_11C2C;
l_11C1A:
    d1 = 0x200D;                                       /* $11C1A */
    if (d2 < 0x0D)                                     /* $11C1E blt $11C44 */
        goto l_11C44;
    d1 = 0x240E;                                       /* $11C26 */
    goto l_11C44;
l_11C2C:
    if (d0 != 8)                                       /* $11C2C bne $11C44 */
        goto l_11C44;
    d7 = 0x94;                                         /* $11C32 */
    d1 = 0x280F;                                       /* $11C34 */
    if (d2 != 0x0F)                                    /* $11C38 bne $11C44 */
        goto l_11C44;
    d1 = 0x2810;                                       /* $11C40 */
l_11C44:
    ga_sound_cmd6(m, d7);                              /* $11C44 jsr $34C8 */
    {
        u8 d3 = m->ram[(a1 + 1) & 0xFFFF];             /* $11C4A dano do atacante */

        m->ram[(a0 + 0x64) & 0xFFFF] =                 /* $11C4E sub.b d3,$64 */
            (u8)(m->ram[(a0 + 0x64) & 0xFFFF] - d3);
        if ((s8)m->ram[(a0 + 0x64) & 0xFFFF] > 0)      /* $11C52 bgt $11C60 */
            goto l_11C60;
    }
    d1 = 0x1C1A;                                       /* $11C54 */
    d7 = 0x95;
    ga_sound_cmd6(m, d7);                              /* $11C5A jsr $34C8 */
l_11C60:
    ga_write16(m, a0 + 0x42, d1);                      /* $11C60 move.w d1,$42 */
    m->ram[(a0 + 0x14) & 0xFFFF] = 0;                  /* $11C64 */
    enemy_4a_action(m, a0);                            /* $11C68 bra $11DD4 */
    return;
l_11C6C:
    {
        u8 d3 = m->ram[(a0 + 7) & 0xFFFF];             /* $11C6C */

        m->ram[(a0 + 0x64) & 0xFFFF] =                 /* $11C70 sub.b d3,$64 */
            (u8)(m->ram[(a0 + 0x64) & 0xFFFF] - d3);
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x02;        /* $11C74 */
    }
    d1 = 0x1C1A;                                       /* $11C54 (bra $11C54) */
    d7 = 0x95;
    ga_sound_cmd6(m, d7);                              /* $11C5A jsr $34C8 */
    goto l_11C60;
}

/* $11C7C (state $10): 64 frames × 2 counter; at the end clears the boss palette
 * ($2FA2 with d0=$F, d1=$20, d2=5), creates the $27/$02 effect and goes to
 * state $04. The bit7 of +$2 (hidden) is turned off along the way. */
static void enemy_4a_state4(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {       /* $11C7C */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x56, 0x40);                /* $11C84 */
        ga_write8(m, a0 + 0x4F, 2);                    /* $11C8A */
        ga_write8(m, a0 + 0x42, 0x34);                 /* $11C90 */
        return;
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));   /* $11C98 */
    if ((s16)ga_read16(m, a0 + 0x56) >= 0) {           /* $11C9C bge → $11CD2 */
        enemy_4a_action(m, a0);
        return;
    }
    m->ram[(a0 + 0x4F) & 0xFFFF]--;                    /* $11C9E subq.b #1,$4f */
    if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {           /* $11CA2 bne $11CCC */
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x80;        /* $11CCC */
        enemy_4a_action(m, a0);                        /* $11CD2 bra $11DD4 */
        return;
    }
    ga_stage_palette_fade(m, 0x000F, 0x0020, 0x0005);   /* $11CB0 jsr $2FA2 */
    {
        u32 a5 = magic_free_580(m);                    /* $11CBC jsr $8820 */

        ga_write16(m, a5, 0x2702);                     /* $11CC2 move.w #$2702,(a5) */
    }
    ga_write8(m, a0 + 0x4C, 0x04);                     /* $11CC6 */
    m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x80;            /* $11CCC */
    enemy_4a_action(m, a0);                            /* $11CD2 bra $11DD4 */
}

/* $11D36 (state $14): waits for the final hit (+$4E bit7) or falls into state $0C/
 * $04 when hit. */
static void enemy_4a_state5(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {       /* $11D36 */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x80;     /* $11D3E */
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;        /* $11D44 */
        ga_write8(m, a0 + 0x42, 0x2C);                 /* $11D4A */
        enemy_4a_action(m, a0);                        /* $11D50 bra $11DD4 */
        return;
    }
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x02) {            /* $11D54 */
        ga_write8(m, a0 + 0x4C, 0x0C);                 /* $11D5C */
        enemy_4a_state3(m, a0);                        /* bra $11B40 */
        return;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80)           /* $11D66 beq $11D76 */
        ga_write8(m, a0 + 0x4C, 0x04);                 /* $11D70 */
    enemy_4a_action(m, a0);                            /* $11D76 bra $11DD4 */
}

/* $11D7A (state $18): death — blink (+$2 bit7) for 100 frames ($300 in type
 * $CB), notifies the enemy counter ($C26C) and kills; type $CB remains alive until
 * the end of the count. */
static void enemy_4a_state6(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {       /* $11D7A */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x30);                 /* $11D82 */
        ga_write16(m, a0 + 0x56, 0x64);                /* $11D88 */
        if ((m->ram[a0 & 0xFFFF] & 0xFF) == 0xCB)      /* $11D8E cmpi #$cb */
            ga_write16(m, a0 + 0x56, 0x12C);           /* $11D96 */
        return;
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));   /* $11D9E */
    if (ga_read16(m, a0 + 0x56) != 0) {                /* $11DA2 beq $11DB6 */
        if ((m->ram[a0 & 0xFFFF] & 0xFF) != 0xCB)      /* $11DA4/$11DAC */
            m->ram[(a0 + 2) & 0xFFFF] ^= 0x80;         /* bchg #7,$2 (pisca) */
        enemy_4a_action(m, a0);                        /* $11DB2 bra $11DD4 */
        return;
    }
    ga_write16(m, 0xFFC26C, (u16)(ga_read16(m, 0xFFC26C) - 1));     /* $11DB6 subq.w #1,$c26c */
    ga_score_add(m, enemy_d088(m, ga_read32(m, a0 + 0x58), 8));   /* $11DBA..$11DC2 bsr $D088 → $375E */
    if ((m->ram[a0 & 0xFFFF] & 0xFF) == 0xCB) {        /* $11DC6 beq $11DB2 */
        enemy_4a_action(m, a0);
        return;
    }
    ga_object_kill(m, a0);                             /* $11DCE jmp $B41C */
}

/* $11CD6 (state $1C): the "jump" of 80 frames × 2; on the second pass it restores the art (+$8=$190, animation 0) and at the end loads the Nemesis $5FC1A into VRAM with
 * the command $59000000 — the original exits without going through the dispatch. */
static void enemy_4a_state7(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {       /* $11CD6 */
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x56, 0x50);                /* $11CDE */
        ga_write8(m, a0 + 0x4F, 1);                    /* $11CE4 */
        ga_write8(m, a0 + 0x42, 0x38);                 /* $11CEA */
        return;
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));   /* $11CF2 */
    if ((s16)ga_read16(m, a0 + 0x56) >= 0) {           /* $11CF6 bge → $11D32 */
        enemy_4a_action(m, a0);
        return;
    }
    m->ram[(a0 + 0x4F) & 0xFFFF]--;                    /* $11CF8 subq.b #1,$4f */
    if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {           /* $11CFC beq $11D06 */
        ga_write8(m, a0 + 0x4C, 0x04);                 /* $11CFE */
    } else {
        ga_write16(m, a0 + 0x08, 0x190);               /* $11D06 */
        ga_write16(m, a0 + 0x12, 0);                   /* $11D0C */
        anim_tbl_reset(m, a0, 1);                      /* $11D12 bra $D0C0 */
        return;
    }
    ga_vdp_ctrl(m, 0x5900);                            /* $11D22 move.l #$59000000,$c00004 */
    ga_vdp_ctrl(m, 0x0000);
    magic_nemesis_to_vdp(m, 0x5FC1Au);                 /* $11D28 jsr $2E60 */
    /* $11D30 rts — this frame does NOT dispatch the actions. */
}

/* ================================================================== */
/* Final boss projectiles: $52/$54 ($12E90/$12EA4), $53 ($13450),    */
/* $55 ($134AE) and $61 ($13366). Supports: $CCCE/$CCEA (screen edge),   */
/* $BEF2/$BECE (anti-P1/P2 box), $BFBC (block under feet) and        */
/* $13226/$13230/$1324E (speed via owner's sight, via $BA4C).     */
/* ================================================================== */

/* $CCCE: carry = fora da faixa de X ($70..$1CF). */
static int obj_52_out_x(GaMachine *m, u32 a0) {
    u16 x = ga_read16(m, a0 + 0x1C);

    if (x < 0x0070u || x >= 0x01D0u)                 /* $CCCE..$CCDE */
        return 1;
    return 0;                                        /* $CCE6: and.w d0,d0 → C=0 */
}

/* $CCEA: carry = fora da faixa de X ($70..$1CF) ou de Y ($80..$15F). */
static int obj_52_out_xy(GaMachine *m, u32 a0) {
    u16 x = ga_read16(m, a0 + 0x1C), y = ga_read16(m, a0 + 0x18);

    if (x < 0x0070u || x >= 0x01D0u)                 /* $CCEA..$CCF2 */
        return 1;
    if (y < 0x0080u || y >= 0x0160u)                 /* $CD02..$CD0E */
        return 1;
    return 0;                                        /* $CD1A */
}

/* $BEF2: object box a0 against the 4-word table residing 0x180
 * bytes BEFORE object a3 (`lea -$180(a3),a2`). d4 = depth tolerance
 * (+$20). All comparisons are unsigned, as the original `bhi/bcs`.
 * Returns carry (1) when there is overlap. */
static int enemy_bef2_box(GaMachine *m, u32 a0, u32 a3, u16 d4) {
    s16 dd = (s16)(ga_read16(m, a3 + 0x20) - ga_read16(m, a0 + 0x20));
    u16 ad = (u16)((dd < 0) ? -dd : dd);
    u32 a1, a2;
    u16 d0;

    if (ad >= d4)                                    /* $BEFE/$BF00 bcc $BF3C */
        return 0;
    a1 = ga_read32(m, a0 + 0x6C) + (u32)m->ram[(a0 + 4) & 0xFFFF] * 8u;   /* $BF0A..$BF14 */
    a2 = (a3 - 0x180u);                              /* $BF04 lea -$180(a3),a2 */
    d0 = (u16)(ga_read16(m, a0 + 0x1C) + ga_read16(m, a1));       /* $BF16/$BF1A */
    if (d0 > ga_read16(m, a2))                                   /* $BF1E bhi */
        return 0;
    a1 += 2; a2 += 2;
    d0 = (u16)(d0 + ga_read16(m, a1));                           /* $BF20 */
    if (d0 < ga_read16(m, a2))                                   /* $BF24 bcs */
        return 0;
    a1 += 2; a2 += 2;
    d0 = (u16)(ga_read16(m, a0 + 0x18) + ga_read16(m, a1));       /* $BF2A add.w (a1)+,d0 */
    if (d0 > ga_read16(m, a2))                                   /* $BF2E bhi */
        return 0;
    /* $BF30 `add.w (a1),d0` uses the upper half of the table: the three `(a1)+`
     * from above already left a1 at base+6. Correction for this round -- previously C
     * relied on base+4 and the Y-axis box never closed. */
    d0 = (u16)(d0 + ga_read16(m, a1 + 2));                        /* $BF30 add.w (a1),d0 */
    if (d0 < ga_read16(m, a2 + 2))                               /* $BF34 bcs */
        return 0;
    return 1;                                                    /* $BF36 move.w #$1,ccr */
}

/* $BECE: box against active players ($C105 bit1 = P1, bit4 = P2).
 * Returns the chosen player in *pa3 (it's the one the caller writes to) and 1
 * when an overlap occurred (carry). */
static int enemy_bece_any(GaMachine *m, u32 a0, u16 d4, u32 *pa3) {
    if (m->ram[0xC105] & 0x02) {                     /* $BECE btst #1,$c105 */
        *pa3 = 0xFFD000u;                            /* $BED6 lea $d000.w,a3 */
        if (enemy_bef2_box(m, a0, *pa3, d4))         /* $BEDA bsr $BEF2 */
            return 1;                                /* $BEDE bcs → rts with C=1 */
    }
    if (!(m->ram[0xC105] & 0x10))                    /* $BEE0/$BEE6 beq $BEF0 */
        return 0;
    *pa3 = 0xFFD080u;                                /* $BEE8 lea $d080.w,a3 */
    return enemy_bef2_box(m, a0, *pa3, d4);          /* $BEEC bsr $BEF2 */
}

/* $BFBC: block attribute at (+$20,+1C) with offset (d2,d3) and the
 * `cmp.w $24(a0),d7` that closes the routine. Returns carry = d7 < +$24. */
static int obj_bfbc_block(GaMachine *m, u32 a0, s16 d2, s16 d3) {
    u16 d7 = ga_stage_block_word(m, ga_read16(m, a0 + 0x20),      /* $BFBC..$BFC8 */
                                 ga_read16(m, a0 + 0x1C), d2, d3);

    return d7 < ga_read16(m, a0 + 0x24) ? 1 : 0;                  /* $BFD0 cmp */
}

/* $13226/$13230/$13234: 16.16 speed of the boss projectile pointing
 * at the owner's target (d5 = scale of $BA4C). Returns d0 (+$30) and d1 (+$2C). */
static void obj_52_vel_from_owner(GaMachine *m, u32 a0, int grand, u8 d5,
                                  u32 *pd0, u32 *pd1) {
    u32 a5 = ga_read32(m, a0 + 0x60);                /* $1322A/$13230 */
    u32 a1;
    u32 d0, d1;

    if (grand)                                       /* $13226: a1=+$60(a0); a5=+$60(a1) */
        a5 = ga_read32(m, a5 + 0x60);
    a1 = ga_read32(m, a5 + 0x58);                    /* $13234 movea.l $58(a5),a1 */
    d0 = ga_read16(m, a0 + 0x20);                    /* $13238 */
    d1 = ga_read16(m, a0 + 0x1C);                    /* $1323C */
    ga_ba4c(&d0, &d1, (u16)ga_read16(m, a1 + 0x20),              /* $13240..$13248 jmp $BA4C */
               (u16)ga_read16(m, a1 + 0x1C), d5);
    *pd0 = d0;
    *pd1 = d1;
}

/* $1324E: second stage of the boss's fire (+$5C = $C): chases the target of
 * the owner, releases the $53 when +$4F is depleted, and upon touching the
 * ground or leaving the screen, notifies the owner (bclr #2,$4e) and dies. */
static void obj_52_phase2(GaMachine *m, u32 a0) {
    u32 a3 = ga_read32(m, a0 + 0x60);                         /* $1324E */

    if (m->ram[a3 & 0xFFFF] == 0)                             /* $13252 tst.b (a3)/beq $13360 */
        goto l_13360;
    {
        u32 d0 = ga_read16(m, a0 + 0x56);                       /* $13258 move.w $56,d0 */

        if ((u8)d0 != 0) {                                      /* $1325C subq.b #1/bcs $13286 */
            u32 dv = d0, d1v;

            ga_write16(m, a0 + 0x56, (u16)(d0 - 1));            /* $13260 move.w d0,$56 */
            /* The `bne` of $13264 comes from `subq.b`, that is, it tests only the
             * low BYTE. Comparing the whole word would make +$56 = $0101 skip
             * the second-stage dispatch. */
            if ((u8)d0 != 1)                                    /* $13264 bne $1328E */
                goto l_1328E;
            obj_52_vel_from_owner(m, a0, 1, 4, &dv, &d1v);      /* $13266/$13268 d5=4 */
            ga_write32(m, a0 + 0x30, dv);                       /* $1326A move.l d0,$30 */
            d1v = (d1v & 0x80000000u) ? 0xFFFE0000u : 0x00020000u;   /* $1326E..$1327E */
            ga_write32(m, a0 + 0x2C, d1v);                      /* $13280 move.l d1,$2c */
            goto l_1328E;
        }
        {                                                       /* $13286/$13288 d5=8 */
            u32 dv = 0, d1v = 0;

            obj_52_vel_from_owner(m, a0, 1, 8, &dv, &d1v);
            ga_write32(m, a0 + 0x30, dv);                        /* $1328A move.l d0,$30 */
            (void)d1v;                                          /* the 68k discards d1 here */
        }
    }
l_1328E:
    m->ram[(a0 + 0x4F) & 0xFFFF]--;                             /* $1328E subq.b #1,$4f */
    if ((s8)m->ram[(a0 + 0x4F) & 0xFFFF] > 0)                   /* $13292 bgt.w $132BE */
        goto l_132BE;
    ga_write8(m, a0 + 0x4F, 0x08);                              /* $13296 */
    {
        u32 a5 = magic_free_580(m);                             /* $1329C jsr $8820 */

        ga_write8(m, a5, 0x53);                                 /* $132A2 move.b #$53,(a5) */
        ga_write16(m, a5 + 0x1C, ga_read16(m, a0 + 0x1C));       /* $132B2 */
        ga_write16(m, a5 + 0x20, ga_read16(m, a0 + 0x20));       /* $132B6 */
        ga_write16(m, a5 + 0x18, ga_read16(m, a0 + 0x18));       /* $132BA */
    }
l_132BE:
    if (obj_52_out_xy(m, a0))                                   /* $132BE bsr $CCEA/bcs $13358 */
        goto l_13358;
    if (!(m->ram[0xC105] & 0x80)) {                             /* $132C6 bne $132E8 */
        u32 alvo = 0;

        if (enemy_bece_any(m, a0, 6, &alvo)) {                  /* $132CE/$132D2 d4=6/bcc */
            m->ram[(alvo + 0x03) & 0xFFFF] |= 0x02;             /* $132DA bset #1,$3(a3) */
            ga_write8(m, alvo + 0x07, 0x08);                    /* $132E0 move.b #$8,$7(a3) */
            goto l_1330E;
        }
    }
    {                                                           /* $132E8: block underfoot */
        s16 d2 = (s16)0xFFFC, d3 = (s16)0xFFF8;                 /* $132E8 moveq #$fc,d2 (= -4) */

        if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))             /* $132EC bne $132F8 */
            d3 = 0x0008;
        if (!obj_bfbc_block(m, a0, d2, d3)) {                   /* $132F8/$13304 bcs $13358 */
            enemy_ca0a(m, a0);                                  /* $13306 bsr $CA0A */
            (void)anim_tbl_advance(m, a0, 1);                    /* $1330A bra $D0C6 */
            return;
        }
    }
l_13358:
    {
        u32 a1 = ga_read32(m, a0 + 0x60);                        /* $13358 movea.l $60(a0),a1 */

        m->ram[(a1 + 0x4C) & 0xFFFF]--;                          /* $1335C subq.b #1,$4c(a1) */
    }
l_13360:
    ga_object_kill(m, a0);                                       /* $13360 jmp $B41C */
    return;
l_1330E:                                                         /* $1330E */
    ga_vdp_fill(m, 0x40000003u, 0x2000u, 0);                      /* $1330E jsr $2B42 (limpa o plano A) */
    {
        u32 a5 = magic_free_580(m);                               /* $13314 jsr $8820 */

        ga_write16(m, a5, 0x1601);                                /* $13322 move.w #$1601,(a5) */
        ga_write16(m, a5 + 0x1C,                                  /* $13326/$1332E subi.w #$a4 */
                   (u16)(ga_read16(m, a0 + 0x1C) - 0xA4));
        ga_write16(m, a5 + 0x18,                                  /* $1332A/$13332 subi.w #$d8 */
                   (u16)(ga_read16(m, a0 + 0x18) - 0xD8));
        {
            u32 a1 = ga_read32(m, a0 + 0x60);                      /* $13338 movea.l $60(a0),a1 */
            u32 a4;

            ga_write32(m, a1 + 0x52, a5);                          /* $1333C move.l a3,$52(a1) */
            a4 = ga_read32(m, a1 + 0x60);                          /* $13346 movea.l $60(a1),a4 */
            ga_write8(m, a4 + 0x51, 0x02);                         /* $1334A move.b #$2,$51(a4) */
        }
    }
    m->ram[0xC105] |= 0x80;                                        /* $13340 bset #7,$c105 */
    ga_sound_sfx(m, 0xA6);                                         /* $13350/$13352 d7=$A6 */
}

/* $12EB4: common init for $52/$54 (the +$5C has already been set by the caller). */
static void obj_52_init(GaMachine *m, u32 a0) {
    ga_write8(m, a0 + 0x17, 0x40);                                /* $12EB4 */
    ga_write32(m, a0 + 0x0E, 0x0005FB1Cu);                         /* $12EBA art of the flames */
    ga_write32(m, a0 + 0x6C, 0x00040252u);                          /* $12EC2 caixa */
    ga_write16(m, a0 + 0x7C, 0x000C);                               /* $12ECA animation mirror */
    ga_write16(m, a0 + 0x08, 0x00C8);                               /* $12ED0 animation frame */
    if (m->ram[(a0 + 0x4C) & 0xFFFF] == 0) {                        /* $12ED6 bne $12F04 */
        u32 p = 0x5FBF8u;                                           /* $12EDC lea $5fbf8,a6 */

        ga_queue_cram(m, &p);                                       /* $12EE2 jsr $2D6E */
        ga_write8(m, a0 + 0x4F, 0x28);                              /* $12EE8 */
        ga_write8(m, a0 + 0x15, 0x02);                              /* $12EEE */
        ga_write8(m, a0 + 0x16, 0x02);                              /* $12EF4 */
        ga_write16(m, a0 + 0x12, 0);                                /* $12EFA */
        anim_tbl_reset(m, a0, 1);                                   /* $12F00 bra $D0C0 */
        return;
    }
    {                                                               /* $12F04: speed via +$4C */
        u32 d0 = 0xFFFE0000u, d1 = 0x00020000u;

        if (m->ram[(a0 + 0x4C) & 0xFFFF] != 1) {                    /* $12F10 beq $12F6C */
            d0 = 0x00020000u;                                       /* $12F18 */
            if (m->ram[(a0 + 0x4C) & 0xFFFF] != 2) {                /* $12F24 beq $12F6C */
                d0 = 0x00020000u;                                   /* $12F2C */
                d1 = 0xFFFE0000u;                                   /* $12F32 */
                if (m->ram[(a0 + 0x4C) & 0xFFFF] != 3) {            /* $12F38 beq $12F6C */
                    d0 = 0xFFFE0000u;                               /* $12F40 */
                    if (m->ram[(a0 + 0x4C) & 0xFFFF] != 4) {        /* $12F4C beq $12F6C */
                        d0 = 0;                                     /* $12F54 */
                        d1 = 0x00024800u;                           /* $12F56 */
                        if (m->ram[(a0 + 0x4C) & 0xFFFF] != 5) {    /* $12F5C beq $12F6C */
                            d0 = 0;                                 /* $12F64 */
                            d1 = 0xFFFDB800u;                       /* $12F66 */
                        }
                    } else {
                        d1 = 0xFFFE0000u;                           /* $12F46 */
                    }
                }
            }
        }
        ga_write32(m, a0 + 0x30, d0);                               /* $12F6C */
        ga_write32(m, a0 + 0x2C, d1);                               /* $12F70 */
    }
    ga_write8(m, a0 + 0x5C, 0x0C);                                  /* $12F74 enters stage 2 */
    ga_write8(m, a0 + 0x4F, 0x08);                                  /* $12F7A */
    ga_write16(m, a0 + 0x56, 0x28);                                 /* $12F80 */
    {
        int i;                                                      /* $12F86..$12F92 $C0C0→$C040 */

        for (i = 0; i < 8; i++)
            ga_write32(m, 0xFFC040u + (u32)i * 4u,
                       ga_read32(m, 0xFFC0C0u + (u32)i * 4u));
    }
    {
        u32 p = 0x5FBF8u;                                           /* $12F96 lea $5fbf8,a6 */

        ga_queue_cram(m, &p);                                       /* $12F9C jsr $2D6E */
    }
    ga_write8(m, a0 + 0x15, 0x02);                                  /* $12FA2 */
    ga_write8(m, a0 + 0x16, 0x02);                                  /* $12FA8 */
    ga_write16(m, a0 + 0x12, 0x04);                                 /* $12FAE */
    anim_tbl_reset(m, a0, 1);                                       /* $12FB4 bra $D0C0 */
}

/* $12FB8: live frame of the boss's fire ($52/$54). */
static void obj_52_run(GaMachine *m, u32 a0) {
    if (m->ram[(a0 + 0x5C) & 0xFFFF] == 0x0C) {                     /* $12FB8 beq $1324E */
        obj_52_phase2(m, a0);
        return;
    }
    {
        int morre = 0;

        if (m->ram[0xC104] & 0x08) {                                 /* $12FC2 btst #3,$c104 */
            morre = 1;
        } else {
            u32 dono = ga_read32(m, a0 + 0x60);                      /* $12FCA movea.l $60(a0),a3 */

            if (m->ram[(dono + 0x4C) & 0xFFFF] != 0x88) {            /* $12FCE cmpi #$88,$4c(a3) */
                morre = 1;
            } else if (m->ram[(a0 + 0x5C) & 0xFFFF] == 0x0B) {       /* $12FD6 beq $13002 */
                morre = 0;
            } else if (m->ram[0xC105] & 0x80) {                      /* $12FDE bne.w $131AC */
                goto l_131AC;
            } else if (obj_52_out_x(m, a0)) {                        /* $12FE8 bsr $CCCE/bcc */
                morre = 1;
            }
        }
        if (morre) {
            u32 dono = ga_read32(m, a0 + 0x60);                      /* $12FEE movea.l $60(a0),a3 */

l_12FF2:
            m->ram[(dono + 0x4E) & 0xFFFF] &= (u8)~0x04;             /* $12FF2 bclr #2,$4e(a3) */
            m->ram[(dono + 0x4D) & 0xFFFF] = 0;                      /* $12FF8 clr.b $4d(a3) */
            ga_object_kill(m, a0);                                   /* $12FFC jmp $B41C */
            return;
        }
    }
    m->ram[(a0 + 0x4F) & 0xFFFF]--;                                  /* $13002 subq.b #1,$4f */
    if (m->ram[(a0 + 0x4F) & 0xFFFF] >= 0x14) {                      /* $13006 cmpi #$14/bcs $13066 */
        u32 a1 = ga_read32(m, a0 + 0x60);                             /* $1300E movea.l $60(a0),a1 */
        s16 d1 = (s16)ga_read16(m, a1 + 0x1C);                        /* $13012 */
        s16 d2 = (s16)ga_read16(m, a1 + 0x18);                        /* $13016 */
        u16 d5 = ga_read16(m, a1 + 0x20);                             /* $1301A */
        s16 d3, d4;

        if (m->ram[(a1 + 0x14) & 0xFFFF] != 1) {                     /* $1301E cmpi #$1,$14(a1) */
            d3 = (s16)0xFFF2;                                        /* $13026 */
            d4 = (s16)0xFFB0;                                        /* $1302A */
            if (m->ram[(a1 + 0x44) & 0xFFFF] & 0x01)                  /* $1302E btst #0,$44(a1) */
                d3 = 0x000E;                                         /* $13036 */
        } else {                                                     /* $1303C */
            d3 = 0x000F;                                             /* $1303C */
            d4 = (s16)0xFFFE;                                        /* $13040 */
            if (m->ram[(a1 + 0x44) & 0xFFFF] & 0x01)                  /* $13044 btst #0,$44(a1) */
                d3 = (s16)0xFFF1;                                    /* $1304C */
        }
        ga_write16(m, a0 + 0x1C, (u16)(d1 + d3));                     /* $13050/$13054 */
        ga_write16(m, a0 + 0x18, (u16)(d2 + d4));                     /* $13052/$13058 */
        ga_write16(m, a0 + 0x20, (u16)(d5 + 2));                      /* $1305C/$1305E */
        goto l_131D4;                                                /* $13062 bra $131D4 */
    }
    if ((s8)m->ram[(a0 + 0x4F) & 0xFFFF] < 0x0C)                     /* $13066 cmpi #$c/blt $130E2 */
        goto l_130E2;
    if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0x0C)                        /* $1306E bne.w $131D4 */
        goto l_131D4;
    if (m->ram[(a0 + 0x5C) & 0xFFFF] != 0x0B)                        /* $13072 cmpi #$b/bne $130CA */
        goto l_130CA;
    m->ram[(a0 + 0x02) & 0xFFFF] |= 0x80;                             /* $1307A bset #7,$2 */
    ga_write8(m, a0 + 0x4C, 0x06);                                    /* $13080 estado $06 */
    {
        u8 d0 = 1;                                                    /* $13086 moveq #1,d0 */

        for (;;) {                                                    /* $1308A..$130C4: 6 chamas */
            u32 a5 = magic_free_580(m);

            ga_write8(m, a5, 0x54);                                   /* move.b #$54,(a5) */
            m->ram[(a5 + 0x4C) & 0xFFFF] = d0;                        /* move.b d0,$4c(a5) */
            ga_write16(m, a5 + 0x1C, ga_read16(m, a0 + 0x1C));         /* $13098/$130AE */
            ga_write16(m, a5 + 0x20, ga_read16(m, a0 + 0x20));         /* $1309C/$130B2 */
            ga_write16(m, a5 + 0x24, ga_read16(m, a0 + 0x24));         /* $130A0/$130B6 */
            ga_write16(m, a5 + 0x18, ga_read16(m, a0 + 0x18));         /* $130A4/$130BA */
            ga_write32(m, a5 + 0x60, a0);                              /* $130AA move.l a3,$60(a5) */
            d0 = (u8)(d0 + 1);
            if (d0 != 7)                                              /* $130C0 cmpi #$7/bne */
                continue;
            break;
        }
    }
    goto l_131E8;                                                     /* $130C6 bra $131E8 */
l_130CA:
    {
        u32 d0 = 0, d1 = 0;

        obj_52_vel_from_owner(m, a0, 0, 8, &d0, &d1);                  /* $130CC bsr $13230 (d5=8) */
        ga_write32(m, a0 + 0x30, d0);                                  /* $130D0 */
        ga_write32(m, a0 + 0x2C, d1);                                  /* $130D4 */
    }
    ga_write16(m, a0 + 0x12, 0x04);                                    /* $130D8 */
    anim_tbl_reset(m, a0, 1);                                          /* $130DE bra $D0C0 */
    return;
l_130E2:
    if (m->ram[(a0 + 0x5C) & 0xFFFF] == 0x0B)                          /* $130E2 beq.w $131E8 */
        goto l_131E8;
    if ((s8)m->ram[(a0 + 0x4F) & 0xFFFF] > 0x0A)                       /* $130EC cmpi #$a/bgt $131D0 */
        goto l_131D0;
    if ((s8)m->ram[(a0 + 0x4F) & 0xFFFF] > 0)                          /* $130F6 tst/bgt $13126 */
        goto l_13126;
    ga_write8(m, a0 + 0x4F, 0x08);                                     /* $130FE */
    {
        u32 a5 = magic_free_580(m);                                    /* $13104 jsr $8820 */

        ga_write8(m, a5, 0x53);                                        /* $1310A move.b #$53,(a5) */
        ga_write16(m, a5 + 0x1C, ga_read16(m, a0 + 0x1C));              /* $1311A */
        ga_write16(m, a5 + 0x20, ga_read16(m, a0 + 0x20));              /* $1311E */
        ga_write16(m, a5 + 0x18, ga_read16(m, a0 + 0x18));              /* $13122 */
    }
l_13126:
    {
        u32 d0 = 0, d1 = 0;

        obj_52_vel_from_owner(m, a0, 0, 8, &d0, &d1);                   /* $13128 bsr $13230 (d5=8) */
        ga_write32(m, a0 + 0x30, d0);                                   /* $1312C move.l d0,$30 */
    }
    {
        u32 alvo = 0;

        if (enemy_bece_any(m, a0, 6, &alvo)) {                          /* $13130/$13134 d4=6/bcc */
            m->ram[(alvo + 0x03) & 0xFFFF] |= 0x02;                     /* $1313C bset #1,$3(a3) */
            ga_write8(m, alvo + 0x07, 0x08);                            /* $13142 move.b #$8,$7(a3) */
            goto l_1316A;
        }
    }
    {                                                                   /* $1314A: block underfoot */
        s16 d2 = 0, d3 = (s16)0xFFF8;

        if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))                     /* $1314E bne $1315A */
            d3 = 0x0008;
        /* $BFBC returns carry when d7 < +$24(a0); the `bcc.w $131D0` from
         * $13166 jumps to $131D0 precisely WHEN there is NO carry. Fix for
         * this round: the test was inverted and the impact occurred in the
         * air, while the free flight happened above the block. */
        if (obj_bfbc_block(m, a0, d2, d3))                              /* $13166 bcs → $1316A */
            goto l_1316A;
    }
    goto l_131D0;
l_1316A:
    ga_vdp_fill(m, 0x40000003u, 0x2000u, 0);                             /* $1316A jsr $2B42 (plano A) */
    {
        u32 a5 = magic_free_580(m);                                      /* $13170 jsr $8820 */

        ga_write16(m, a5, 0x1601);                                       /* $1317E move.w #$1601,(a5) */
        ga_write16(m, a5 + 0x1C,                                         /* $13182/$1318A subi #$a4 */
                   (u16)(ga_read16(m, a0 + 0x1C) - 0xA4));
        ga_write16(m, a5 + 0x18,                                         /* $13186/$1318E subi #$d8 */
                   (u16)(ga_read16(m, a0 + 0x18) - 0xD8));
        ga_write32(m, a0 + 0x52, a5);                                     /* $13194 move.l a3,$52(a0) */
    }
    m->ram[0xC105] |= 0x80;                                              /* $13198 bset #7,$c105 */
    ga_sound_sfx(m, 0xA6);                                               /* $1319E/$131A0 d7=$A6 */
    m->ram[(a0 + 0x02) & 0xFFFF] |= 0x80;                                 /* $131A6 bset #7,$2 */
l_131AC:
    {
        u32 a5 = ga_read32(m, a0 + 0x52);                                  /* $131AC movea.l $52(a0),a5 */

        if (ga_read32(m, a5) != 0)                               /* $131B0 tst.l (a5)/bne */
            goto l_131D4;
        ga_hud_setup(m);                                                   /* $131B4 jsr $1ECE */
        m->ram[0xC105] &= (u8)~0x80;                                        /* $131BA bclr #7,$c105 */
        {
            u32 dono = ga_read32(m, a0 + 0x60);                             /* $131C0 movea.l $60(a0),a3 */

            m->ram[(dono + 0x4E) & 0xFFFF] &= (u8)~0x04;                    /* $131C4 bclr #2,$4e(a3) */
        }
        ga_object_kill(m, a0);                                              /* $131CA jmp $B41C */
        return;
    }
l_131D0:
    enemy_ca0a(m, a0);                                                      /* $131D0 bsr $CA0A */
l_131D4:
    if (m->ram[(a0 + 0x4F) & 0xFFFF] == 0x08)                               /* $131D4 cmpi #$8/bne */
        ga_sound_sfx(m, 0xAD);                                              /* $131DC/$131DE d7=$AD */
    (void)anim_tbl_advance(m, a0, 1);                                        /* $131E4 bra $D0C6 */
    return;
l_131E8:
    ga_write8(m, a0 + 0x4F, 0x08);                                          /* $131E8 */
    if (m->ram[0xC105] & 0x80) {                                            /* $131EE beq.w $1320E */
        u32 a5 = ga_read32(m, a0 + 0x52);                                    /* $131F8 movea.l $52(a0),a5 */

        if (ga_read32(m, a5) != 0)                                 /* $131FC tst/beq $13202 */
            return;                                                          /* $13200 rts */
        m->ram[0xC105] &= (u8)~0x80;                                          /* $13202 bclr #7,$c105 */
        ga_hud_setup(m);                                                     /* $13208 jsr $1ECE */
    }
    if (m->ram[(a0 + 0x4C) & 0xFFFF] != 0)                                   /* $1320E tst/beq $13216 */
        return;                                                              /* $13214 rts */
    {
        u32 dono = ga_read32(m, a0 + 0x60);                                   /* $13216 movea.l $60(a0),a3 */

        m->ram[(dono + 0x4E) & 0xFFFF] &= (u8)~0x04;                          /* $1321A bclr #2,$4e(a3) */
    }
    ga_object_kill(m, a0);                                                   /* $13220 jmp $B41C */
}

/* $12E90/$12EA4 (types $52/$54): the flames that the boss spits. The +$5C is worth
 * $A in $52 and $B in $54 — it is he who chooses the paths of the $12FB8. */
static void enemy_type52(GaMachine *m, u32 a0, u8 type) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {                        /* bset #7,(a0) */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->stage_enemy_inits++;
        m->ram[(a0 + 0x5C) & 0xFFFF] = (type == 0x52) ? 0x0A : 0x0B;   /* $12E9A/$12EAE */
        obj_52_init(m, a0);                                      /* $12EB4 */
        return;
    }
    obj_52_run(m, a0);                                           /* $12FB8 */
}

/* $13450 (type $53): the spark the fire releases — 24 frames and dies. */
static void enemy_type53(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {                         /* $13450 bset #7,(a0) */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->stage_enemy_inits++;
        ga_write8(m, a0 + 0x17, 0x40);                            /* $13458 */
        ga_write32(m, a0 + 0x0E, 0x0005FB1Cu);                     /* $1345E */
        ga_write32(m, a0 + 0x6C, 0x00040252u);                     /* $13466 */
        ga_write16(m, a0 + 0x7C, 0x000C);                          /* $1346E */
        ga_write16(m, a0 + 0x08, 0x00C8);                          /* $13474 */
        ga_write16(m, a0 + 0x56, 0x0018);                          /* $1347A */
        ga_write8(m, a0 + 0x15, 0x06);                             /* $13480 */
        ga_write8(m, a0 + 0x16, 0x06);                             /* $13486 */
        ga_write16(m, a0 + 0x12, 0x08);                            /* $1348C */
        anim_tbl_reset(m, a0, 1);                                  /* $13492 bra $D0C0 */
        return;
    }
    if (!(m->ram[0xC104] & 0x08)) {                                /* $13496 btst #3,$c104/bne */
        ga_write16(m, a0 + 0x56,                                   /* $1349E subq.w #1,$56 */
                   (u16)(ga_read16(m, a0 + 0x56) - 1));
        if (ga_read16(m, a0 + 0x56) != 0) {                         /* $134A2 bne $134AA */
            (void)anim_tbl_advance(m, a0, 1);                        /* $134AA bra $D0C6 */
            return;
        }
    }
    ga_object_kill(m, a0);                                          /* $134A4 jmp $B41C */
}

/* $134AE (type $55): the "soul" that the boss $CB releases upon death — falls with
 * gravity (+$34 16.16, +$400 per frame), sticks to the owner's X and at the end
 * decodes the Nemesis $75150 in VRAM $5900 (the explosion art). */
static void enemy_type55(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {                            /* $134AE bset #7,(a0) */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->stage_enemy_inits++;
        ga_write8(m, a0 + 0x17, 0x20);                               /* $134B6 prioridade */
        ga_write32(m, a0 + 0x0E, 0x00074FC8u);                        /* $134BC animation */
        ga_write16(m, a0 + 0x7C, 0x0008);                             /* $134C4 */
        ga_write16(m, a0 + 0x08, 0x00C8);                             /* $134CA */
        ga_write16(m, a0 + 0x56, 0x00D4);                             /* $134D0 contador */
        ga_write32(m, a0 + 0x34, 0xFFFE7960u);                        /* $134D6 vy inicial */
        ga_write8(m, a0 + 0x15, 0x06);                                /* $134DE */
        ga_write8(m, a0 + 0x16, 0x06);                                /* $134E4 */
        ga_write16(m, a0 + 0x12, 0);                                  /* $134EA */
        anim_tbl_reset(m, a0, 1);                                     /* $134F0 bsr $D0C0 */
        ga_vdp_ctrl(m, 0x5900);                                       /* $134FC ctrl VRAM $5900 */
        ga_vdp_ctrl(m, 0x0000);
        magic_nemesis_to_vdp(m, 0x75150u);                            /* $13506 jsr $2E60 */
        return;                                                       /* $1350E rts */
    }
    {
        u16 d0 = (u16)(ga_read16(m, a0 + 0x56) - 1);                   /* $13510/$13514 */

        if (d0 != 0) {                                                 /* $13516 bne $13534 */
            u32 vy = ga_read32(m, a0 + 0x34);                           /* $13538 move.l $34(a0),d0 */
            u32 a1;

            ga_write16(m, a0 + 0x56, d0);                               /* $13534 move.w d0,$56 */
            ga_write32(m, a0 + 0x18,                                    /* $1353C add.l d0,$18(a0) */
                       (u32)(ga_read32(m, a0 + 0x18) + vy));
            ga_write32(m, a0 + 0x34, vy + 0x400u);                      /* $13540 addi.l #$400,$34 */
            a1 = ga_read32(m, a0 + 0x60);                                /* $13548 movea.l $60(a0),a1 */
            ga_write16(m, a0 + 0x1C, ga_read16(m, a1 + 0x1C));           /* $1354C/$13550 */
            (void)anim_tbl_advance(m, a0, 1);                            /* $13554 bra $D0C6 */
            return;
        }
        if (ga_read16(m, a0 + 0x12) != 0x04)                             /* $13518 cmpi #$4/beq */
            ga_sound_sfx(m, 0x93);                                       /* $13520/$13522 d7=$93 */
        ga_write16(m, a0 + 0x12, 0x04);                                  /* $13528 */
        anim_tbl_publish(m, a0, 1);                                      /* $1352E jmp $B4E8 */
    }
}

/* $13366 (type $61): the boss's final spell hit — $8 damage, box
 * against the players ($BECE) and, without ground or with +$4F exhausted, warns the
 * owner (bclr #2,$4e) and dies. */
static void enemy_type61(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {                                /* $13366 bset #7,(a0) */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->stage_enemy_inits++;
        m->ram[(a0 + 0x5C) & 0xFFFF] = 0x0B;                             /* $1336E */
        ga_write8(m, a0 + 0x17, 0x40);                                   /* $13374 */
        ga_write32(m, a0 + 0x0E, 0x0005FB1Cu);                            /* $1337A */
        ga_write32(m, a0 + 0x6C, 0x00040252u);                            /* $13382 */
        ga_write16(m, a0 + 0x7C, 0x000C);                                 /* $1338A */
        ga_write16(m, a0 + 0x08, 0x0140);                                 /* $13390 frame $140 */
        {
            u32 p = 0x5FBF8u;                                            /* $13396 lea $5fbf8,a6 */

            ga_queue_cram(m, &p);                                        /* $1339C jsr $2D6E */
        }
        ga_write16(m, a0 + 0x56, 0x005A);                                 /* $133A2 */
        ga_write8(m, a0 + 0x4F, 0x02);                                    /* $133A8 */
        ga_write8(m, a0 + 0x43, 0x0A);                                    /* $133AE sub-action $A */
        ga_write8(m, a0 + 0x01, 0x08);                                    /* $133B4 dano do golpe */
        ga_write8(m, a0 + 0x15, 0x02);                                    /* $133BA */
        ga_write8(m, a0 + 0x16, 0x02);                                    /* $133C0 */
        ga_write16(m, a0 + 0x12, 0);                                      /* $133C6 */
        anim_tbl_reset(m, a0, 1);                                         /* $133CC bra $D0C0 */
        return;
    }
    ga_write16(m, a0 + 0x56,                                             /* $133D0 subq.w #1,$56 */
               (u16)(ga_read16(m, a0 + 0x56) - 1));
    if (ga_read16(m, a0 + 0x56) == 0)                                     /* $133D4 bne/bra $133DE */
        goto l_133DE;
l_133F2:
    if (ga_read32(m, a0 + 0x2C) == 0)                                     /* $133F2 tst.l $2c/beq */
        goto l_1344C;
    {
        u32 alvo = 0;

        if (enemy_bece_any(m, a0, 8, &alvo)) {                             /* $133FA/$133FE d4=8 */
            ga_write32(m, alvo + 0x38, a0);                                /* $13406 move.l a0,$38(a3) */
            m->ram[(alvo + 0x03) & 0xFFFF] |= 0x40;                        /* $1340A bset #6,$3(a3) */
            m->ram[(alvo + 0x44) & 0xFFFF] |= 0x01;                        /* $13410 bset #0,$44(a3) */
            if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)                       /* $13416 btst #0,$44(a0) */
                m->ram[(alvo + 0x44) & 0xFFFF] &= (u8)~0x01;               /* $1341E bclr #0,$44(a3) */
            goto l_13446;                                                 /* $13424/$13446 → $133D8 */
        }
    }
    {
        s16 d2 = 0, d3 = (s16)0xFFF8;

        if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))                        /* $1342A bne $13436 */
            d3 = 0x0008;
        if (!obj_bfbc_block(m, a0, d2, d3)) {                              /* $13436/$13442 bcc $13448 */
            enemy_ca0a(m, a0);                                             /* $13448 bsr $CA0A */
            goto l_1344C;
        }
    }
l_13446:
    m->ram[(a0 + 0x4F) & 0xFFFF]--;                                        /* $133D8 subq.b #1,$4f */
    if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0)                                 /* $133DC bne $1344C */
        goto l_1344C;
l_133DE:
    {
        u32 dono = ga_read32(m, a0 + 0x60);          /* $133E2 (the movea $52 is overwritten) */

        m->ram[(dono + 0x4E) & 0xFFFF] &= (u8)~0x04;                       /* $133E6 bclr #2,$4e(a3) */
    }
    ga_object_kill(m, a0);                                                 /* $133EC jmp $B41C */
    return;
l_1344C:
    (void)anim_tbl_advance(m, a0, 1);                                      /* $1344C bra $D0C6 */
}

/* ------------------------------------------------------------------ */
/* Tipos $4A/$4B/$4C ($1167C/$116B8/$116DA) — o chefe da cena final.   */
/* The INIT is transliterated (HP $80, art $74192, the effect $27, the     */
/* paletas $38BDC e o estado inicial $10/$1C/$04) e a AI completa de 8  */
/* states ($11726..$11DD4) + 15 actions ($11DD4..$1236E) are above.     */
/* ------------------------------------------------------------------ */
static void enemy_type4A(GaMachine *m, u32 a0, u8 type) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {               /* bset #7,(a0) */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->stage_enemy_inits++;
        if (type == 0x4A) {                            /* $1167C */
            u32 a5 = magic_free_580(m);                /* $11686 jsr $8820 */
            ga_write16(m, a5, 0x2700);                 /* $1168C efeito $27 */
            m->ram[(a0 + 2) & 0xFFFF] |= 0x80;         /* $11690 escondido */
            {
                int i;
                for (i = 0; i < 8; i++)                /* $11696 clr.l $C0A0 */
                    ga_write32(m, 0xFFC0A0 + (u32)i * 4, 0);
            }
            {
                u32 p = 0x38BDC;                       /* $116A2 paletas */
                ga_queue_ram(m, &p);
            }
            ga_write8(m, a0 + 0x4C, 0x10);             /* $116AE */
        } else if (type == 0x4B) {                     /* $116B8 */
            ga_write8(m, a0 + 0x4C, 0x1C);             /* $116C2 */
            ga_write32(m, a0 + 0x0A, 0x00074B2Cu);     /* $116C8 */
            ga_write16(m, a0 + 0x08, 0x00C8);          /* $116D0 */
        } else {                                       /* $116DA ($4C) */
            u32 a5 = magic_free_580(m);                /* $116E2 */
            ga_write16(m, a5, 0x2801);                 /* $116E8 efeito $28 */
            ga_write8(m, a0 + 0x4C, 0x04);             /* $116EC */
        }
        m->ram[(a0 + 0x49) & 0xFFFF] |= 0x01;          /* $116F2 */
        ga_write8(m, a0 + 0x64, 0x80);                 /* $116F8 HP */
        enemy_d0cc(m, a0);                             /* $116FE */
        ga_write32(m, a0 + 0x6C, 0x00040252u);         /* $11702 */
        ga_write16(m, a0 + 0x7C, 0x0030);              /* $1170A */
        ga_write8(m, a0 + 0x17, 0x20);                 /* $11710 */
        ga_write32(m, a0 + 0x0E, 0x00074192u);         /* $11716 */
        ga_write8(m, a0 + 0x5C, 0x06);                 /* $1171E */
        return;
    }
    switch (m->ram[(a0 + 0x4C) & 0xFFFF] & 0x7F) {     /* $11726..$11732 */
    case 0x00: enemy_4a_state0(m, a0); break;          /* $11754 */
    case 0x04: enemy_4a_state1(m, a0); break;          /* $1193E */
    case 0x08: enemy_4a_state2(m, a0); break;          /* $11A36 */
    case 0x0C: enemy_4a_state3(m, a0); break;          /* $11B40 */
    case 0x10: enemy_4a_state4(m, a0); break;          /* $11C7C */
    case 0x14: enemy_4a_state5(m, a0); break;          /* $11D36 */
    case 0x18: enemy_4a_state6(m, a0); break;          /* $11D7A */
    case 0x1C: enemy_4a_state7(m, a0); break;          /* $11CD6 */
    default:
        m->stage_enemy_pending |= 1u << 12;
        break;
    }
}

/* $A57C (type $1C): screen color effect for "STAGE CLEAR" — every 6
 * frames, queue a palette block from table $A5BC (index +$12 of $A in
 * $A, resetting to 0 at $3C) for CRAM staging. */
static void obj_type1C(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {         /* $A57C bset #7,(a0) */
        m->ram[a0 & 0xFFFF] |= 0x80;
        ga_write16(m, a0 + 0x08, 0x0190);        /* $A582 */
        ga_write32(m, a0 + 0x0A, 0x0007FCEAu);   /* $A588 */
    }
    {
        u8 t = (u8)(m->ram[(a0 + 0x16) & 0xFFFF] - 1);
        m->ram[(a0 + 0x16) & 0xFFFF] = t;
        if (t != 0xFF)                           /* $A594 bcc -> rts */
            return;
    }
    m->ram[(a0 + 0x16) & 0xFFFF] = 5;            /* $A596 */
    {
        u32 pos = 0xA5BCu + (u32)ga_read16(m, a0 + 0x12);
        ga_queue_cram(m, &pos);                  /* $A5A4 bsr $2D6E */
    }
    ga_write16(m, a0 + 0x12,
               (u16)(ga_read16(m, a0 + 0x12) + 0x0A));   /* $A5A8 */
    if (ga_read16(m, a0 + 0x12) == 0x3C)         /* $A5AE */
        ga_write16(m, a0 + 0x12, 0);             /* $A5B6 */
}

/* $AD52 (type $27): text box/logo at the end of the level. Every 8 frames,
 * decode the block ($2B46C + +$14) to $C320 ($3120 with base $6000) and
 * copy 10x13 words to VRAM $64B8; with +$1 = 0 the index increases by 4
 * (0..$14) and the object dies at $18; with +$1 != 0 it decreases from $14
 * and dies when the index passes 0. SFX $AB in both cases. */
static int obj_27_draw(GaMachine *m, u32 a0) {
    u8 t = m->ram[(a0 + 0x16) & 0xFFFF];
    m->ram[(a0 + 0x16) & 0xFFFF] = (u8)(t - 1);
    if (t != 0)
        return 0;                                /* $ADB0 bcc -> rts */
    m->ram[(a0 + 0x16) & 0xFFFF] = 8;            /* $ADB2 */
    {
        u32 pos = ga_read32(m, 0x2B46Cu +
                            m->ram[(a0 + 0x14) & 0xFFFF]);  /* $ADB8-$ADC4 */
        ga_plane_words_decode(m, &pos, 0x6000, &m->ram[0xC320], 0x200);
        ga_row_copy_words(m, 0x64B80003u, &m->ram[0xC320], 10, 13);
    }
    return 1;                                    /* $ADEC: carry = 1 */
}

static void obj_type27(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {         /* $AD52: bset #7,(a0) */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->ram[(a0 + 2) & 0xFFFF] |= 0x80;       /* $AD58 */
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;        /* $AD5E */
        if (m->ram[(a0 + 1) & 0xFFFF] != 0)      /* $AD64 */
            m->ram[(a0 + 0x14) & 0xFFFF] = 0x14;
    }
    if (m->ram[(a0 + 1) & 0xFFFF] != 0) {        /* $AD70 */
        if (obj_27_draw(m, a0)) {                /* $AD76 */
            u8 v = (u8)(m->ram[(a0 + 0x14) & 0xFFFF] - 4);
            m->ram[(a0 + 0x14) & 0xFFFF] = v;
            if (v & 0x80) {                      /* $AD80: bcc -> rts */
                ga_sound_sfx(m, 0xAB);           /* $AD82 */
                ga_object_kill(m, a0);           /* $AD88 bra $B41C */
            }
        }
        return;
    }
    if (obj_27_draw(m, a0)) {                    /* $AD8E */
        u8 v = (u8)(m->ram[(a0 + 0x14) & 0xFFFF] + 4);
        m->ram[(a0 + 0x14) & 0xFFFF] = v;        /* $AD94 */
        if (v == 0x18) {                         /* $AD98 */
            ga_sound_sfx(m, 0xAB);               /* $ADA0 */
            ga_object_kill(m, a0);               /* $ADA6 bra $B41C */
        }
    }
}

/* ------------------------------------------------------------------ */
/* End of phase: objects $2B/$2C/$2D created by $2558 and the sign */
/* ------------------------------------------------------------------ */

/* $B100: closes the phase — locks the scroll ($C218/$C21A = $C21C/$C21E), displays
 * the banner d0 = $A (table $55C0), raises plan B ($FF0000 -> VRAM $6000),
 * clears plan A, sets +$41 bit3 (and bit4 of active players), creates the
 * text object type $27 at $D580 and plays music $85. The first step
 * ($C320 != 1) only arms the handshake and returns. */
static void boss_2d_banner(GaMachine *m, u32 a0) {
    if (m->ram[0xC320] != 0x01) {                /* $B100 */
        m->ram[0xC320] = 0x01;
        return;
    }
    ga_write16(m, 0xFFC218, ga_read16(m, 0xFFC21C));   /* $B112 */
    ga_write16(m, 0xFFC21A, ga_read16(m, 0xFFC21E));   /* $B118 */
    ga_stage_banner(m, 0x000A);                        /* $B120 bsr $53F2 */
    ga_stage_plan_b_upload(m);                         /* $B124 jsr $F410 */
    ga_stage_plan_a_fill(m);                           /* $B138 jsr $2B42 */
    ga_write16(m, 0xFFC218, 0);                        /* $B140 */
    ga_write16(m, 0xFFC21A, 0);                        /* $B144 */
    m->ram[(a0 + 0x41) & 0xFFFF] &= (u8)~0x04;         /* $B148 */
    m->ram[(a0 + 0x41) & 0xFFFF] |= 0x08;              /* $B14E */
    if (m->ram[0xC105] & 0x02)                         /* $B154 */
        m->ram[0xD041] |= 0x10;
    if (m->ram[0xC105] & 0x10)                         /* $B162 */
        m->ram[0xD0C1] |= 0x10;
    {
        u32 a5 = magic_free_580(m);                    /* $B170 */
        ga_write16(m, a5, 0x2700);                     /* $B174: tipo $27 */
    }
    ga_stage_sound_cmd(m, 0x85);                       /* $B178/$B17A */
}

/* $AF38 (type $2B): descends art $7EB98 (vy = +$8000) by $180 frames and
 * stops. Two objects of these are born in $D100/$D180 (X $F0/$15C of $2558). */
static void boss_type2B(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {         /* $AF38: bset #7,(a0) */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->boss_inits++;
        ga_write32(m, a0 + 0x0A, 0x0007EB98u);   /* $AF3E */
        ga_write8(m, a0 + 0x17, 0x20);           /* $AF46 */
        ga_write16(m, a0 + 0x08, 0x00C8);        /* $AF4C: VRAM $1900 */
        ga_write16(m, a0 + 0x18, 0x0030);        /* $AF52 */
        ga_write16(m, a0 + 0x20, 0x0180);        /* $AF58 */
        ga_write16(m, a0 + 0x28, 0x0180);        /* $AF5E */
    }
    if (ga_read16(m, a0 + 0x28) == 0)            /* $AF64 */
        return;
    ga_write16(m, a0 + 0x28, (u16)(ga_read16(m, a0 + 0x28) - 1));
    ga_write32(m, a0 + 0x34, 0x00008000u);       /* $AF6E */
    enemy_ca0a(m, a0);                           /* $AF76 jmp $CA0A */
}

/* $AF7E (type $2C): descends the art $7EC1C by $180 frames, switches to
 * $7EC3D and descends faster ($34 += $2000 per $10 frames) and closes with
 * $7EC5E (+$41 bit1). Born at $D200 (X $F0 of init). */
static void boss_type2C(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {         /* $AF7E: bset #7,(a0) */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->boss_inits++;
        ga_write32(m, a0 + 0x0A, 0x0007EC1Cu);   /* $AF84 */
        ga_write8(m, a0 + 0x17, 0x20);           /* $AF8C */
        ga_write16(m, a0 + 0x08, 0x00C8);        /* $AF92 */
        ga_write16(m, a0 + 0x18, 0x0080);        /* $AF98 */
        ga_write16(m, a0 + 0x1C, 0x00F0);        /* $AF9E */
        ga_write16(m, a0 + 0x20, 0x0180);        /* $AFA4 */
        ga_write16(m, a0 + 0x28, 0x0180);        /* $AFAA */
    }
    if (m->ram[(a0 + 0x41) & 0xFFFF] & 0x02)     /* $AFB0 */
        return;
    if (!(m->ram[(a0 + 0x41) & 0xFFFF] & 0x01)) {
        if (ga_read16(m, a0 + 0x28) != 0) {      /* $AFC2 */
            ga_write16(m, a0 + 0x28, (u16)(ga_read16(m, a0 + 0x28) - 1));
            ga_write32(m, a0 + 0x34, 0x00008000u);
            enemy_ca0a(m, a0);                   /* $AFD4 jmp $CA0A */
            return;
        }
        m->ram[(a0 + 0x41) & 0xFFFF] |= 0x01;    /* $AFDA */
        ga_write32(m, a0 + 0x34, 0);             /* $AFE0 */
        ga_write16(m, a0 + 0x28, 0x0010);        /* $AFE4 */
        ga_write32(m, a0 + 0x0A, 0x0007EC3Du);   /* $AFEA */
        return;
    }
    /* $AFF4: segunda queda */
    ga_write16(m, a0 + 0x28, (u16)(ga_read16(m, a0 + 0x28) - 1));
    if (ga_read16(m, a0 + 0x28) != 0) {          /* $AFF8 */
        ga_write32(m, a0 + 0x34,
                   ga_read32(m, a0 + 0x34) + 0x2000u);   /* $AFFA */
        enemy_ca0a(m, a0);                       /* $B002 jmp $CA0A */
        return;
    }
    ga_write32(m, a0 + 0x34, 0);                 /* $B008 */
    ga_write32(m, a0 + 0x0A, 0x0007EC5Eu);       /* $B00C */
    m->ram[(a0 + 0x41) & 0xFFFF] &= (u8)~0x01;   /* $B014 */
    m->ram[(a0 + 0x41) & 0xFFFF] |= 0x02;        /* $B01A */
}

/* $B024 (type $2D): descends art $7EBC8, moves left (+$2C =
 * -$8000) until X < $FC, switches to $7EC00 and triggers the $B100 (end-of-phase
 * billboard). Spawns at $D280 (X $160, Y $70, depth $170). */
static void boss_type2D(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {         /* $B024: bset #7,(a0) */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->boss_inits++;
        ga_write32(m, a0 + 0x0A, 0x0007EBC8u);   /* $B030 */
        ga_write8(m, a0 + 0x17, 0x20);           /* $B038 */
        ga_write16(m, a0 + 0x08, 0x00C8);        /* $B03E */
        ga_write16(m, a0 + 0x18, 0x0070);        /* $B044 */
        ga_write16(m, a0 + 0x1C, 0x0160);        /* $B04A */
        ga_write16(m, a0 + 0x20, 0x0170);        /* $B050 */
        ga_write16(m, a0 + 0x28, 0x0180);        /* $B056 */
    }
    if (m->ram[(a0 + 0x41) & 0xFFFF] & 0x08)     /* $B05C */
        return;
    if (m->ram[(a0 + 0x41) & 0xFFFF] & 0x04) {   /* $B064 */
        boss_2d_banner(m, a0);
        return;
    }
    if (m->ram[(a0 + 0x41) & 0xFFFF] & 0x02)     /* $B06E -> $B0E0 */
        goto l_b0e0;
    if (m->ram[(a0 + 0x41) & 0xFFFF] & 0x01)     /* $B078 -> $B0AA */
        goto l_b0aa;
    if (ga_read16(m, a0 + 0x28) != 0) {          /* $B080 */
        ga_write16(m, a0 + 0x28, (u16)(ga_read16(m, a0 + 0x28) - 1));
        ga_write32(m, a0 + 0x34, 0x00008000u);
        enemy_ca0a(m, a0);                       /* $B092 jmp $CA0A */
        return;
    }
    m->ram[(a0 + 0x41) & 0xFFFF] |= 0x01;        /* $B098 */
    ga_write32(m, a0 + 0x34, 0);                 /* $B09E */
    ga_write16(m, a0 + 0x28, 0x0012);            /* $B0A2 */
    return;

l_b0aa:                                          /* $B0AA: segunda queda */
    ga_write16(m, a0 + 0x28, (u16)(ga_read16(m, a0 + 0x28) - 1));
    if (ga_read16(m, a0 + 0x28) != 0) {          /* $B0AE */
        ga_write32(m, a0 + 0x34,
                   ga_read32(m, a0 + 0x34) + 0x2000u);   /* $B0B0 */
        enemy_ca0a(m, a0);                       /* $B0B8 jmp $CA0A */
        return;
    }
    ga_write32(m, a0 + 0x34, 0);                 /* $B0BE */
    ga_write32(m, a0 + 0x0A, 0x0007EBE9u);       /* $B0C2 */
    m->ram[(a0 + 0x41) & 0xFFFF] &= (u8)~0x01;   /* $B0CA */
    m->ram[(a0 + 0x41) & 0xFFFF] |= 0x02;        /* $B0D0 */
    ga_write32(m, a0 + 0x2C, 0xFFFF8000u);       /* $B0D6 */
    return;

l_b0e0:                                          /* $B0E0: caminha p/ esquerda */
    if (ga_read16(m, a0 + 0x1C) >= 0x00FCu) {    /* $B0E0 bcc -> $CA0A */
        enemy_ca0a(m, a0);
        return;
    }
    ga_write32(m, a0 + 0x0A, 0x0007EC00u);       /* $B0EA */
    m->ram[(a0 + 0x41) & 0xFFFF] &= (u8)~0x02;   /* $B0F2 */
    m->ram[(a0 + 0x41) & 0xFFFF] |= 0x04;        /* $B0F8 */
}

/* ------------------------------------------------------------------ */
/* Tipo $2E ($D1E8) — o esqueleto do Stage 2 (init + AI $D346).       */
/*                                                                    */
/* Init: HP $10 (d0cc/d0e0), $67/$66 = 1, and the footer $D302 (art     */
/* $59BDC, animation $3ECF6, box $40252, $7C = $54, $5C = 0, $4C = 4  */
/* or $20 in THE DUEL). The AI has 9 states (table $D354) and 25 actions   */
/* (table $DB10); the helpers are the same as the Stage 1 enemies.   */
/* ------------------------------------------------------------------ */

/* $E2DE: carry if the object itself is type $E0 and slot 0 of $D100 is
 * in state $98 (used for "boss left" of the scene). */
static int enemy_e2de(GaMachine *m, u32 a0) {
    if (m->ram[a0 & 0xFFFF] != 0xE0)
        return 0;
    return m->ram[0xD14C] == 0x98;
}

/* $D346: AI do tipo $2E. */
/* $2C2C: line copy to the VDP with command adjustment when the column passes
 * 64 cells (the high byte $7E becomes 0 and $FE becomes $80,
 * zeroing the low word of the command). The `ga_row_copy_words` does not make
 * this adjustment; the init of $2F draws the "shadow" with this routine. */
static void row_copy_wrap(GaMachine *m, u32 d7, const u8 *src,
                          u32 d6, u32 d5) {
    u32 row, c;
    for (row = 0; row <= d5; row++) {
        u32 d1 = d7;
        ga_vdp_ctrl(m, (u16)(d7 >> 16));
        ga_vdp_ctrl(m, (u16)d7);
        for (c = 0; c <= d6; c++) {
            u8 hi;
            ga_vdp_data(m, (u16)((src[0] << 8) | src[1]));
            src += 2;
            hi = (u8)(d1 >> 16);
            if (hi == 0x7E) {
                d1 = 0;
                ga_vdp_ctrl(m, (u16)(d1 >> 16));
                ga_vdp_ctrl(m, (u16)d1);
            } else if (hi == 0xFE) {
                d1 = 0x00800000u;
                ga_vdp_ctrl(m, (u16)(d1 >> 16));
                ga_vdp_ctrl(m, (u16)d1);
            } else {
                d1 += 0x00020000u;
            }
        }
        d7 += 0x00800000u;
    }
}

/* $D302: common footer for skeletons $2E/$2F/$30. */
static void enemy_2E_footer(GaMachine *m, u32 a0) {
    ga_write32(m, a0 + 0x74, 0x00059BDCu);     /* $D302 */
    ga_write32(m, a0 + 0x6C, 0x00040252u);     /* $D30A */
    ga_write32(m, a0 + 0x0E, 0x0003ECF6u);     /* $D312 */
    ga_write32(m, a0 + 0x78, 0x00059A32u);     /* $D31A */
    ga_write16(m, a0 + 0x7C, 0x0054);          /* $D322 */
    ga_write8(m, a0 + 0x5C, 0);                /* $D328 */
    ga_write8(m, a0 + 0x4C, 4);                /* $D32E */
    if (m->ram[0xC104] & 0x02)                 /* $D334 */
        ga_write8(m, a0 + 0x4C, 0x20);         /* $D33C */
    enemy_d06c(m, a0);                         /* $D342 bra $D06C */
}

/* $D25C: a "sombra" do $2F no plano (comando $9954 + o bloco $D1B8). */
static void enemy_2F_shadow(GaMachine *m, u32 a0) {
    u32 d0 = (u16)(ga_read16(m, a0 + 0x18) - 0x10 +
                   ga_read16(m, 0xFFC21C) - 0x80);
    u32 d7;
    u16 v;
    u32 cmd;

    d0 &= 0x01F8u;                             /* $D26C */
    d0 <<= 4;                                  /* $D270 */
    d7 = (u16)(ga_read16(m, a0 + 0x1C) - 0x80 - 0x1C);      /* $D272-$D27A */
    d7 = (u16)(d7 + (u16)(-ga_read16(m, 0xFFC21E)));        /* $D27E-$D284 */
    d7 &= 0x01F8u;                             /* $D286 */
    d7 >>= 2;                                  /* $D28A */
    d7 = (u16)(d7 + d0);                       /* $D28C */
    v = (u16)(d7 + 0xE000u);                   /* $D28E */
    /* $9954: comando antigo -> comando do VDP */
    cmd = ((u32)(v & 0x3FFF) | 0x4000u) << 16;
    cmd |= (u32)(u16)((((u32)(v & 0xC000) << 2) | ((u32)(v & 0xC000) >> 14)));
    row_copy_wrap(m, cmd, m->rom + 0xD1B8, 5, 3);          /* $D29A-$D2A8 */
}

static void enemy_type2E(GaMachine *m, u32 a0, u8 type) {
    u8 st;

    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {           /* $D1E8 bset/beq */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->stage_enemy_inits++;
        if (type == 0x2F) {                        /* $D214 */
            /* $D220: only the active bank ($C17B bit0) initializes the slots
             * $D200/$D280 (bit9 of the address); otherwise it clears bit7 and waits
             * for the bank switch to initialize. */
            int bit9 = (a0 & 0x200u) != 0;
            int bank1 = (m->ram[0xC17B] & 0x01) != 0;
            if (bit9 != bank1) {
                m->ram[a0 & 0xFFFF] &= (u8)~0x80;
                return;
            }
            ga_write8(m, a0 + 0x64, 0x18);         /* $D23C */
            enemy_d0cc(m, a0);                     /* $D242 */
            ga_write8(m, a0 + 0x66, 2);            /* $D246 */
            ga_write8(m, a0 + 0x67, 1);            /* $D24C */
            enemy_2E_footer(m, a0);                /* $D252 bsr $D302 */
            ga_write8(m, a0 + 0x4C, 0x10);         /* $D256 */
            enemy_2F_shadow(m, a0);                /* $D25C..$D2A8 */
            return;
        }
        if (type == 0x60) {                        /* $D2E8 (cena 7) */
            ga_write8(m, a0 + 0x64, 0xFF);         /* $D2F0 */
            ga_write8(m, a0 + 0x67, 3);            /* $D2F6 */
            ga_write8(m, a0 + 0x66, 2);            /* $D2FC */
            enemy_2E_footer(m, a0);                /* $D302 (no bra: falls directly) */
            return;
        }
        if (type == 0x30) {                        /* $D2AE */
            ga_write8(m, a0 + 0x64, 0x28);         /* $D2B8 */
            enemy_d0cc(m, a0);                     /* $D2BE */
            enemy_d0e0(m, a0, 0x2C);               /* $D2C2/$D2C6 */
            ga_write8(m, a0 + 0x67, 2);            /* $D2CA */
            ga_write8(m, a0 + 0x66, 2);            /* $D2D0 */
            if (m->ram[0xC104] & 0x02)             /* $D2D6 */
                ga_write8(m, a0 + 0x17, 0x20);     /* $D2DE */
            enemy_2E_footer(m, a0);                /* $D2E4 bra $D302 */
            return;
        }
        ga_write8(m, a0 + 0x64, 0x10);             /* $D1F2 */
        enemy_d0cc(m, a0);                         /* $D1F8 */
        enemy_d0e0(m, a0, 0x1C);                   /* $D1FC/$D200 */
        ga_write8(m, a0 + 0x67, 1);                /* $D204 */
        ga_write8(m, a0 + 0x66, 1);                /* $D20A */
        enemy_2E_footer(m, a0);                    /* $D302 */
        return;
    }

    st = (u8)(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x7F);
    switch (st) {
    case 0x00: goto l_state0;
    case 0x04: goto l_state1;
    case 0x08: goto l_state2;
    case 0x0C: goto l_state3;
    case 0x10: goto l_state4;
    case 0x14: goto l_state5;
    case 0x18: goto l_state6;
    case 0x1C: goto l_state7;
    case 0x20: goto l_state8;
    default:
        m->stage_enemy_pending |= 1u << 5;
        ga_write8(m, a0 + 0x4C, 4);
        goto l_action;
    }

/* ---- $D378 (estado $00: espera/aproxima) ---- */
l_state0:
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x60);             /* $D380 */
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x80; /* $D386 */
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x40; /* $D38C */
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x20;      /* $D392 */
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;    /* $D398 */
        ga_write16(m, a0 + 0x4A, 0);               /* $D39E */
        return;
    }
    if (enemy_e2de(m, a0)) {                       /* $D3A6 */
        enemy_kill_slot(m, a0, 0, 1);              /* $D3B0 jmp $D112 */
        return;
    }
    if (ga_read16(m, a0 + 0x24) >= 0x8100u) {      /* $D3B4 */
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    enemy_hit_players(m, a0);                      /* $D3C4 bsr $BC42 */
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {      /* $D3C8/$D3D0 */
        ga_write8(m, a0 + 0x4C, 0x0C);             /* $D3D8 */
        goto l_state3;
    }
    enemy_cb4a(m, a0);                             /* $D3E2 */
    if (m->ram[(a0 + 0x48) & 0xFFFF] & 0x10)       /* $D3E6 bit4 */
        goto l_s0_p1;
    if (m->ram[(a0 + 0x48) & 0xFFFF] & 0x08)       /* $D3EE bit3 */
        goto l_s0_p2;
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80)       /* $D3F6 */
        goto l_action;
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40)       /* $D400 */
        goto l_action;
    ga_write8(m, a0 + 0x4C, 4);                    /* $D40A */
    goto l_action;
l_s0_p1:
    {
        u32 a1 = 0xFFD000u;
        goto l_s0_target;
l_s0_p2:
        a1 = 0xFFD080u;
l_s0_target:
        if (m->ram[(a1 + 3) & 0xFFFF] & 0x01)     /* $D41E */
            goto l_s0_d4e0;
        enemy_cf68(m, a0, a1);                     /* $D428 */
        if (!(m->ram[(a0 + 0x48) & 0xFFFF] & 0x40) ||
            !(m->ram[(a0 + 0x48) & 0xFFFF] & 0x80))
            goto l_s0_d4e0;                        /* $D42C/$D436 */
        {
            u16 d0 = enemy_cf86(m, a0, a1);        /* $D440 */
            if (d0 == 3) goto l_s0_d4a0;           /* $D444 */
            if (d0 == 4) goto l_s0_d580;           /* $D44A */
        }
        ga_write32(m, a0 + 0x58, a1);              /* $D452/$D454 */
        {
            u16 d0 = (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0x2E : 0x25;
            u32 a4 = a1;
            if (stage_hit_vs_box(m, a0, a1, d0)) { /* $D46A bsr $BBF8 */
                (void)a4;
                ga_write8(m, a0 + 0x4D, 0);        /* $D47A */
                m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x40;
                m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x80;
                ga_write8(m, a0 + 0x4C, 8);        /* $D48A */
                ga_write8(m, a0 + 0x42, 0);        /* $D490 */
                m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;
                goto l_action;
            }
        }
        goto l_s0_d580;
l_s0_d4a0:
        if (enemy_d052(m, a0, a1) > 0)             /* $D4A0/$D4A4 */
            goto l_s0_d4e0;
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x02;      /* $D4A8 */
l_s0_d4ae:
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x10) { /* $D4AE */
            s16 d2;
            if (enemy_ccb2_out(m, a0))             /* $D4B6 */
                goto l_s0_d580;
            d2 = (s16)(ga_read16(m, a1 + 0x1C) -
                       ga_read16(m, a0 + 0x1C));
            if (d2 < 0) d2 = (s16)-d2;
            if (d2 >= 0x62) goto l_s0_d51a;        /* $D4CC */
            ga_write8(m, a0 + 0x4D, 1);            /* $D4D2 */
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x02;
            goto l_s0_d47e;
        }
        goto l_s0_d51a;
l_s0_d4e0:
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) { /* $D4E0 */
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x02;
            m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;
            goto l_s0_d580;
        }
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10)) {
            if (enemy_d052(m, a0, a1) < 0)         /* $D500 */
                goto l_s0_d580;
        }
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x02)   /* $D508 */
            goto l_s0_d4ae;
        if (enemy_cf86(m, a0, a1) != 3)            /* $D510 */
            goto l_s0_d55e;
l_s0_d51a:
        if (enemy_d052(m, a0, a1) > 0)             /* $D51A/$D51E */
            goto l_s0_d528;
        if (enemy_cc96_out(m, a0))                 /* $D522 */
            goto l_s0_d580;
l_s0_d528:
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x10)   /* $D528 */
            goto l_s0_d580;
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x02) { /* $D530 */
            s16 d2 = (s16)(ga_read16(m, a1 + 0x1C) -
                           ga_read16(m, a0 + 0x1C));
            if (d2 < 0) d2 = (s16)-d2;
            if (d2 < 0x78) goto l_s0_d580;         /* $D546 */
        }
        m->ram[(a0 + 0x46) & 0xFFFF] |= 0x10;      /* $D54C */
        ga_write8(m, a0 + 0x42, 8);                /* $D552 */
        enemy_ca44(m, a0, a1, 0, 4);               /* $D558 (d0/a1 unused) */
        goto l_s0_d580;
l_s0_d55e:
        if (enemy_d052(m, a0, a1) > 0)             /* $D55E/$D562 */
            goto l_s0_d580;
        if (enemy_cf86(m, a0, a1) != 5)            /* $D566 (d0 == 5) */
            goto l_s0_d580;
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10))
            goto l_s0_d580;
        ga_write8(m, a0 + 0x42, 0);                /* $D574 */
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;
l_s0_d47e:
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x40;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x80;
        ga_write8(m, a0 + 0x4C, 8);
        ga_write8(m, a0 + 0x42, 0);
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x10;
        goto l_action;
l_s0_d580:
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x40;
        m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x80;
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) goto l_action;
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40) goto l_action;
        {
            u32 a6 = 0xFFD000u;
            if (m->ram[a6 & 0xFFFF] == 0) goto l_s0_d5be;
            if (!(m->ram[(a6 + 2) & 0xFFFF] & 0x08)) goto l_s0_d5da;
            a6 = 0xFFD080u;
            if (m->ram[a6 & 0xFFFF] == 0) goto l_s0_d5d0;
            if (m->ram[(a6 + 2) & 0xFFFF] & 0x08) goto l_s0_d5da;
            goto l_s0_d5d0;
l_s0_d5be:
            a6 = 0xFFD080u;
            if (m->ram[a6 & 0xFFFF] == 0) goto l_s0_d5d0;
            if (!(m->ram[(a6 + 2) & 0xFFFF] & 0x08)) goto l_s0_d5da;
l_s0_d5d0:
            ga_write8(m, a0 + 0x4C, 4);
            goto l_action;
l_s0_d5da:
            {   /* $D5DA subq.w #1,$4a / bcc: only explodes when the word was 0 */
                u16 v4a = ga_read16(m, a0 + 0x4A);
                ga_write16(m, a0 + 0x4A, (u16)(v4a - 1));
                if (v4a == 0) {
                    ga_write16(m, a0 + 0x4A, 2);       /* $D5E0 */
                    enemy_cd40(m, a0, a6);             /* $D5E6 */
                }
            }
            if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x10))
                enemy_ca44(m, a0, a6, 0, 4);
            goto l_action;
        }
    }

/* ---- $D5FA (estado $04: principal — persegue/ataca) ---- */
l_state1:
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x60);             /* $D602 */
        m->ram[(a0 + 0x48) & 0xFFFF] |= 0x20;      /* $D608 */
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;    /* $D60E */
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x80;
        m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x40;
        return;
    }
    if (enemy_e2de(m, a0)) {                       /* $D622 */
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    if (ga_read16(m, a0 + 0x24) >= 0x8100u) {      /* $D630 */
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    enemy_hit_players(m, a0);                      /* $D640 */
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x0C);
        goto l_state3;
    }
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) goto l_action;
    if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40) goto l_action;
    {
        u32 a6 = 0xFFD000u;
        if (m->ram[a6 & 0xFFFF] == 0) goto l_s1_d690;
        if (!(m->ram[(a6 + 2) & 0xFFFF] & 0x08)) goto l_s1_d6b6;
        a6 = 0xFFD080u;
        if (m->ram[a6 & 0xFFFF] == 0) goto l_s1_d6a2;
        if (m->ram[(a6 + 2) & 0xFFFF] & 0x08) goto l_s1_d6b6;
        goto l_s1_d6a2;
l_s1_d690:
        a6 = 0xFFD080u;
        if (m->ram[a6 & 0xFFFF] == 0) goto l_s1_d6a2;
        if (!(m->ram[(a6 + 2) & 0xFFFF] & 0x08)) goto l_s1_d6b6;
l_s1_d6a2:
        if (m->ram[(a0 + 0x42) & 0xFFFF] != 0xE0)
            ga_write8(m, a0 + 0x42, 0x60);         /* $D6AC */
        goto l_action;
l_s1_d6b6:
        {
            u16 d0 = (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0x2E : 0x25;
            if (enemy_bbc6(m, a0, d0)) {           /* $D6C6 bsr $BBC6 */
                ga_write8(m, a0 + 0x4D, 0);        /* $D6CE */
                ga_write8(m, a0 + 0x4C, 8);        /* $D6D2 */
                /* $D6D8 move.l a3,$38: a3 is the hit player, which $BBE2 already saved at +$38 — it rewrites the same value. */
                goto l_action;
            }
        }
        enemy_cb4a(m, a0);                         /* $D6E0 */
        if ((m->ram[(a0 + 0x48) & 0xFFFF] & 0x10) ||
            (m->ram[(a0 + 0x48) & 0xFFFF] & 0x08)) {
            ga_write8(m, a0 + 0x4C, 0);            /* $D6F4 */
            goto l_action;
        }
        enemy_c542(m, a0);                         /* $D6FE */
        if (ga_read32(m, a0 + 0x58) == 0) {
            ga_write8(m, a0 + 0x42, 0x60);         /* $D708 */
        } else if (m->ram[(a0 + 0x42) & 0xFFFF] != 0x80 &&
                   m->ram[(a0 + 0x42) & 0xFFFF] != 0x84) {
            ga_write8(m, a0 + 0x42, 0);            /* $D720 */
        }
        enemy_ca44(m, a0, ga_read32(m, a0 + 0x58), 0, 4);   /* $D726 */
        goto l_action;
    }

/* ---- $D72E (estado $08: escolhe o ataque) ---- */
l_state2:
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        u16 d0;
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;    /* $D738 */
        if (m->ram[(a0 + 0x4D) & 0xFFFF] == 0) {   /* $D73E */
            d0 = (u16)((m->ram[0xC17B] >> 4) & 3);
            if (d0 == 3) d0 = 0;                   /* $D758 */
        } else if (m->ram[(a0 + 0x4D) & 0xFFFF] == 1) {
            d0 = 3;
            if (m->ram[0xC17B] & 1) d0 = 4;
        } else {
            d0 = 0;
        }
        {
            u32 a2 = ga_read32(m, 0xE294u + (u32)d0 * 4u);   /* $D774/$D778 */
            m->ram[(a0 + 0x4E) & 0xFFFF] = ga_read8(m, a2);      /* $D782 */
            m->ram[(a0 + 0x50) & 0xFFFF] = ga_read8(m, a2 + 1);  /* $D788 */
            m->ram[(a0 + 0x42) & 0xFFFF] = ga_read8(m, a2 + 2);  /* $D78E */
            m->ram[(a0 + 0x4F) & 0xFFFF] = ga_read8(m, a2 + 3);  /* $D794 */
            ga_write16(m, a0 + 0x56, ga_read16(m, a2 + 4));      /* $D79A */
            ga_write32(m, a0 + 0x52, a2 + 6);                    /* $D7A0/$D7A2 */
        }
        enemy_cb08(m, a0);                         /* $D7A6 */
        goto l_action;
    }
    if (enemy_e2de(m, a0)) {                       /* $D7AE */
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    if (ga_read16(m, a0 + 0x24) >= 0x8100u) {      /* $D7BC */
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x80;        /* $D7CC */
    enemy_hit_players(m, a0);                      /* $D7D2 */
    if ((m->ram[(a0 + 3) & 0xFFFF] & 0x40) ||
        (m->ram[(a0 + 3) & 0xFFFF] & 0x02)) {
        ga_write8(m, a0 + 0x4C, 0x0C);
        goto l_state3;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x01) {     /* $D7F0 */
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x10)   /* $D7F8 */
            goto l_s2_d826;
        goto l_s2_d814;
    }
    if ((u8)ga_read16(m, a0 + 0x56) == m->ram[(a0 + 0x14) & 0xFFFF] &&
        m->ram[(a0 + 0x16) & 0xFFFF] == 1)
        goto l_s2_d826;                            /* $D802-$D812 */
l_s2_d814:
    goto l_action;                                 /* $D814/$D85E */
l_s2_d826:
    {
        u8 c = (u8)(m->ram[(a0 + 0x50) & 0xFFFF] - 1);
        m->ram[(a0 + 0x50) & 0xFFFF] = c;
        if (c == 0) {
            ga_write8(m, a0 + 0x4C, 4);            /* $D82C */
            goto l_action;
        }
        {
            u32 a1 = ga_read32(m, a0 + 0x58);
            if (m->ram[(a1 + 0x43) & 0xFFFF] < 0x0D) {
                ga_write8(m, a0 + 0x4C, 4);        /* $D82C */
                goto l_action;
            }
            {
                u32 a2 = ga_read32(m, a0 + 0x52);
                m->ram[(a0 + 0x42) & 0xFFFF] = ga_read8(m, a2);
                ga_write16(m, a0 + 0x56, ga_read16(m, a2 + 2));
                ga_write32(m, a0 + 0x52, a2 + 4);
            }
            enemy_cb08(m, a0);                     /* $D85A */
        }
    }
    goto l_action;

/* ---- $D862 (estado $0C: dano) ---- */
l_state3:
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;      /* $D86A */
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x80; /* $D870 */
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;    /* $D876 */
        m->ram[(a0 + 2) & 0xFFFF] &= (u8)~0x02;    /* $D87C */
        goto l_s3_d8de;
    }
    if (enemy_e2de(m, a0)) {                       /* $D884 */
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    if (ga_read16(m, a0 + 0x24) >= 0x8100u) {      /* $D892 */
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x02) {        /* $D8A2 */
        ga_write8(m, a0 + 0x4C, 0x0C);
        goto l_state3;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80) {     /* $D8B2 */
        ga_write8(m, a0 + 0x4C, 4);                /* $D8BC */
        goto l_action;
    }
    if (!(m->ram[(a0 + 0x4E) & 0xFFFF] & 0x40))   /* $D8C6 */
        goto l_action;
    enemy_hit_players(m, a0);                      /* $D8D0 */
    if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x40))       /* $D8D4 */
        goto l_action;
l_s3_d8de:
    m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;        /* $D8DE */
    m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x40;     /* $D8E4 */
    {
        u32 a1 = ga_read32(m, a0 + 0x38);
        u8 d0 = m->ram[(a1 + 0x43) & 0xFFFF];
        u16 d1 = 0;                            /* $D9E8: d1 is not reloaded */
        u8 d7 = 0;
        if (m->ram[(a0 + 3) & 0xFFFF] & 0x02)
            goto l_s3_d9e8;
        d1 = 0x3819;
        if (d0 == 7) {                             /* $D904 */
            if (!(m->ram[(a0 + 3) & 0xFFFF] & 0x08)) {
                m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;   /* $D914 */
                goto l_action;
            }
            m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x08;     /* $D91E */
            goto l_s3_d9aa;
        }
        d1 = 0x401A;
        d7 = 0x95;
        if (d0 == 9 || d0 == 0x0A || d0 == 0x0B || d0 == 0x0C || d0 == 6)
            goto l_s3_d9a4;
        d7 = 0x93;
        if (d0 == 5) goto l_s3_d9a4;
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) goto l_s3_d9a4;
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x40) goto l_s3_d9a4;
        d7 = 0x91;
        if (d0 == 3) goto l_s3_d978;
        d7 = 0x92;
        if (d0 == 4) goto l_s3_d978;
        goto l_s3_d98a;
l_s3_d978:
        d1 = 0x440D;
        if (m->ram[(a0 + 0x43) & 0xFFFF] < 0x0D) goto l_s3_d9a4;
        d1 = 0x480E;
        goto l_s3_d9a4;
l_s3_d98a:
        d7 = 0xA8;
        if (d0 != 8) goto l_s3_d9a4;
        d7 = 0x94;
        d1 = 0x4C0F;
        if (m->ram[(a0 + 0x43) & 0xFFFF] == 0x0F)
            d1 = 0x4C10;
l_s3_d9a4:
        ga_sound_sfx(m, d7);                       /* $D9A4 jsr $3492 */
l_s3_d9aa:
        {
            u8 d3 = m->ram[(a1 + 1) & 0xFFFF];     /* $D9AA */
            u8 d4;
            enemy_d0ee(m, d3);                     /* $D9AE */
            d4 = m->ram[(a0 + 0x64) & 0xFFFF];
            if (d4 < d3)
                m->ram[(a0 + 0x64) & 0xFFFF] = 0;
            else
                m->ram[(a0 + 0x64) & 0xFFFF] = (u8)(d4 - d3);
            if (m->ram[(a0 + 0x64) & 0xFFFF] == 0 && d1 != 0x3819) {
                d1 = 0x401A;
                ga_sound_sfx(m, 0x95);             /* $D9D0-$D9D6 */
            }
            ga_write16(m, a0 + 0x42, d1);          /* $D9DC (word!) */
            m->ram[(a0 + 0x14) & 0xFFFF] = 0;      /* $D9E0 */
        }
        goto l_action;
l_s3_d9e8:
        {
            u8 d3 = m->ram[(a0 + 7) & 0xFFFF];
            u8 d4 = m->ram[(a0 + 0x64) & 0xFFFF];
            if (d4 < d3)
                m->ram[(a0 + 0x64) & 0xFFFF] = 0;
            else
                m->ram[(a0 + 0x64) & 0xFFFF] = (u8)(d4 - d3);
            m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x02;
        }
        goto l_s3_d9ca;
l_s3_d9ca:
        if (d1 != 0x3819) {
            d1 = 0x401A;
            ga_sound_sfx(m, 0x95);
        }
        ga_write16(m, a0 + 0x42, d1);
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;
        goto l_action;
    }

/* ---- $DA06 (estado $10) ---- */
l_state4:
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x50);             /* $DA0E */
        ga_write16(m, a0 + 0x56, 0x32);            /* $DA14 */
        ga_sound_sfx(m, 0xA9);                     /* $DA1A */
        return;
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));
    if (ga_read16(m, a0 + 0x56) == 0) {            /* $DA22 */
        if (m->ram[(a0 + 3) & 0xFFFF] & 0x02) {
            ga_write8(m, a0 + 0x4C, 0x0C);         /* $DA30 */
            goto l_state3;
        }
        ga_write8(m, a0 + 0x4C, 4);                /* $DA3A */
    }
    goto l_action;

/* ---- $DA44 (estado $14) ---- */
l_state5:
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        return;
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));
    goto l_action;

/* ---- $DA56 (estado $18) ---- */
l_state6:
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x80; /* $DA5E */
        m->ram[(a0 + 3) & 0xFFFF] &= (u8)~0x40;    /* $DA64 */
        ga_write8(m, a0 + 0x42, 0x54);             /* $DA6A */
        goto l_action;
    }
    if (enemy_e2de(m, a0)) {                       /* $DA74 */
        enemy_kill_slot(m, a0, 0, 1);
        return;
    }
    if (m->ram[(a0 + 3) & 0xFFFF] & 0x02) {        /* $DA82 */
        ga_write8(m, a0 + 0x4C, 0x0C);
        goto l_state3;
    }
    if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80) {     /* $DA94 */
        ga_write8(m, a0 + 0x4C, 4);                /* $DA9E */
    }
    goto l_action;

/* ---- $DAAC (estado $1C: morte) ---- */
l_state7:
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0x58);             /* $DAB4 */
        ga_write16(m, a0 + 0x56, 0x28);            /* $DABA */
        return;
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));
    if (ga_read16(m, a0 + 0x56) != 0) {            /* $DAC2 */
        m->ram[(a0 + 2) & 0xFFFF] ^= 0x80;         /* $DAC8 bchg */
        goto l_action;
    }
    enemy_kill_slot(m, a0, 1, 2);                  /* $DAD6 jmp $D104 */
    return;

/* ---- $DADE (estado $20) ---- */
l_state8:
    if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x42, 0);                /* $DAE6 */
    }
    if (enemy_cd1e(m, a0)) {                       /* $DAEC */
        ga_write8(m, a0 + 0x4C, 4);                /* $DAF2 */
        m->ram[(a0 + 0x49) & 0xFFFF] |= 0x01;      /* $DAF8 */
    }
    goto l_action;

/* ---- $DB02: dispatch of the 25 shares ---- */
l_action:
    switch ((u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F)) {
    case 0x00:                                     /* $DB74 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x43, 0);
            m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x02;
            enemy_anim_set(m, a0, 0);
            return;                                /* init termina em bra $D0AE (sai) */
        }
        enemy_c56c(m, a0);
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) {
            ga_write8(m, a0 + 0x42, 0x0C);
        } else {
            enemy_c974(m, a0);
        }
        enemy_ca0a(m, a0);
        enemy_anim_adv(m, a0, 0);
        return;
    case 0x04:                                     /* $DBB0 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x43, 0);
            m->ram[(a0 + 0x44) & 0xFFFF] |= 0x02;
            enemy_anim_set(m, a0, 4);
            return;                                /* init termina em bra $D0AE (sai) */
        }
        enemy_c56c(m, a0);
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) {
            ga_write8(m, a0 + 0x42, 0x0C);
        } else {
            enemy_c974(m, a0);
        }
        enemy_ca0a(m, a0);
        enemy_anim_adv(m, a0, 4);
        return;
    case 0x08:                                     /* $DBEC */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x43, 1);
            enemy_anim_set(m, a0, 0x14);
        }
        enemy_c56c(m, a0);
        if (ga_read32(m, a0 + 0x2C) != 0) {        /* $DC04 */
            u32 d0;
            ga_write32(m, a0 + 0x30, 0);
            d0 = ga_read32(m, a0 + 0x2C);
            d0 <<= 2;
            if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x02)
                d0 <<= 1;
            ga_write32(m, a0 + 0x2C, d0);
        }
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80) {
            ga_write8(m, a0 + 0x42, 0x0C);
        } else {
            enemy_c974(m, a0);
        }
        enemy_ca0a(m, a0);
        if (ga_read16(m, a0 + 0x2C) != 0)          /* $DC3C tst.w $2C = palavra ALTA */
            enemy_anim_adv(m, a0, 0x14);
        else
            enemy_anim_adv(m, a0, 0);
        return;
    case 0x0C:                                     /* $DC4E */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x43, 2);
            ga_write16(m, a0 + 0x56, 0x10);
            ga_write32(m, a0 + 0x34, 0xFFF80000u);
            ga_write32(m, a0 + 0x30, 0);
            ga_write32(m, a0 + 0x2C, 0x00008000u);
            if ((m->ram[(a0 + 0x46) & 0xFFFF] & 0x07) >= 4)
                ga_write32(m, a0 + 0x2C, 0xFFFF8000u);   /* $DC84 */
            enemy_anim_set(m, a0, 0x3C);
        }
        {
            u16 c = (u16)(ga_read16(m, a0 + 0x56) - 1);
            if (c != 0) {
                ga_write16(m, a0 + 0x56, c);
            } else {
                enemy_c9d4(m, a0);                 /* $DCA0 */
                if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x80))
                    ga_write8(m, a0 + 0x42, 0);
                enemy_ca0a(m, a0);
            }
        }
        enemy_anim_adv(m, a0, 0x3C);
        return;
    case 0x10: case 0x14: {                        /* $DCBE */
        if (!enemy_target_alive(m, a0)) {          /* $DCBE */
            goto l_act_dd42;
        }
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 1, 4);               /* $DCCE */
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;
            ga_write8(m, a0 + 0x43, 3);
            enemy_anim_set(m, a0, 8);
            enemy_cae8(m, a0);                     /* $DCE6 */
            return;
        }
        enemy_d11e(m, a0);                         /* $DCEA */
        if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
            m->ram[(a0 + 0x4F) & 0xFFFF]--;
            if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
                enemy_anim_adv(m, a0, 8);
                return;
            }
        }
        enemy_anim_adv(m, a0, 8);
        return;
    }
    case 0x18: {                                   /* $DD00 */
        if (!enemy_target_alive(m, a0))
            goto l_act_dd42;
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 1, 4);
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;
            ga_write8(m, a0 + 0x43, 4);
            enemy_anim_set(m, a0, 0x0C);
            enemy_cae8(m, a0);
            return;
        }
        enemy_d11e(m, a0);
        if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
            m->ram[(a0 + 0x4F) & 0xFFFF]--;
            if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
                enemy_anim_adv(m, a0, 0x0C);
                return;
            }
        }
        enemy_anim_adv(m, a0, 0x0C);
        return;
    }
    case 0x1C: {                                   /* $DD42 */
l_act_dd42:
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 1, 8);
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;
            ga_write8(m, a0 + 0x43, 5);
            enemy_anim_set(m, a0, 0x10);
            enemy_cae8(m, a0);
            return;
        }
        enemy_d11e(m, a0);
        if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
            m->ram[(a0 + 0x4F) & 0xFFFF]--;
            if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
                enemy_anim_adv(m, a0, 0x10);
                return;
            }
        }
        enemy_anim_adv(m, a0, 0x10);
        return;
    }
    case 0x20: {                                   /* $DD7C */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 1, 4);
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;
            ga_write8(m, a0 + 0x43, 8);
            enemy_anim_set(m, a0, 0x48);
            enemy_cae8(m, a0);
            return;
        }
        enemy_d11e(m, a0);
        if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
            m->ram[(a0 + 0x4F) & 0xFFFF]--;
            if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
                enemy_anim_adv(m, a0, 0x48);
                return;
            }
        }
        enemy_anim_adv(m, a0, 0x48);
        return;
    }
    case 0x24: {                                   /* $DDB6 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 1, 8);
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;
            ga_write8(m, a0 + 0x43, 6);
            enemy_anim_set(m, a0, 0x18);
            enemy_cae8(m, a0);
            return;
        }
        enemy_d11e(m, a0);
        if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
            m->ram[(a0 + 0x4F) & 0xFFFF]--;
            if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {
                enemy_anim_adv(m, a0, 0x18);
                return;
            }
        }
        enemy_anim_adv(m, a0, 0x18);
        return;
    }
    case 0x28: case 0x2C: {                        /* $DDF0 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 1, 0x0C);
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;
            ga_write16(m, a0 + 0x56, 0x15);
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x10;
            ga_write32(m, a0 + 0x34, 0xFFFC0000u);
            ga_write32(m, a0 + 0x30, 0);
            ga_write32(m, a0 + 0x2C, 0);
            m->ram[(a0 + 0x46) & 0xFFFF] |= 0x40;
            enemy_ca0a(m, a0);
            ga_write8(m, a0 + 0x43, 0x0B);
            enemy_anim_set(m, a0, 0x40);
            return;
        }
        enemy_d11e(m, a0);                         /* $DE36 */
        enemy_c974(m, a0);
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x40))
            m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x10;
        else
            enemy_ca0a(m, a0);
        {
            u16 c = (u16)(ga_read16(m, a0 + 0x56) - 1);
            if (c == 0) {
                enemy_anim_set_frame(m, a0, 0x40); /* $DE66 bra $D0B4 */
                return;
            }
            ga_write16(m, a0 + 0x56, c);
            enemy_anim_adv(m, a0, 0x40);
            return;
        }
    }
    case 0x30: {                                   /* $DE6A */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 1, 0x10);
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;
            ga_write16(m, a0 + 0x56, 0x28);
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x10;
            ga_write32(m, a0 + 0x34, 0xFFF80000u);
            ga_write32(m, a0 + 0x30, 0);
            m->ram[(a0 + 0x46) & 0xFFFF] |= 0x40;
            ga_write32(m, a0 + 0x2C, 0xFFFE8000u);
            if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))
                ga_write32(m, a0 + 0x2C, 0x00018000u);   /* $DEAC */
            enemy_ca0a(m, a0);
            ga_write8(m, a0 + 0x43, 0x0C);
            enemy_anim_set(m, a0, 0x44);
            return;
        }
        enemy_d17a(m, a0);                         /* $DEC4 */
        enemy_c912(m, a0);
        enemy_c974(m, a0);
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x40))
            m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x10;
        else
            enemy_ca0a(m, a0);
        {
            u16 c = (u16)(ga_read16(m, a0 + 0x56) - 1);
            if (c == 0) {
                enemy_anim_set_frame(m, a0, 0x44); /* $DEF8 bra $D0B4 */
                return;
            }
            ga_write16(m, a0 + 0x56, c);
            enemy_anim_adv(m, a0, 0x44);
            return;
        }
    }
    case 0x34: {                                   /* $DEFC */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 1, 8);
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x20;
            ga_write16(m, a0 + 0x56, 0x28);
            m->ram[(a0 + 0x4E) & 0xFFFF] &= (u8)~0x10;
            ga_write32(m, a0 + 0x34, 0xFFFC0000u);
            ga_write32(m, a0 + 0x30, 0);
            m->ram[(a0 + 0x46) & 0xFFFF] |= 0x40;
            enemy_ca0a(m, a0);
            ga_write8(m, a0 + 0x43, 9);
            enemy_anim_set(m, a0, 0x1C);
            return;
        }
        enemy_d17a(m, a0);                         /* $DF3E */
        if (m->ram[(a0 + 3) & 0xFFFF] & 0x80)
            ga_write32(m, a0 + 0x2C, 0);           /* $DF4A */
        enemy_c912(m, a0);
        enemy_c974(m, a0);
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x40))
            m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x10;
        else
            enemy_ca0a(m, a0);
        enemy_anim_set(m, a0, 0x1C);               /* $DF6C/$DF6E bra $D0AE (restarts, does not advance) */
        return;
    }
    case 0x38: {                                   /* $DF72 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write16(m, a0 + 0x56, 0x46);
            ga_write32(m, a0 + 0x34, 0xFFFC0000u);
            ga_write32(m, a0 + 0x30, 0);
            m->ram[(a0 + 0x46) & 0xFFFF] |= 0x40;
            ga_write8(m, a0 + 0x43, 0x19);
            ga_write32(m, a0 + 0x2C, 0x00036000u);
            if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))
                ga_write32(m, a0 + 0x2C, 0xFFFCA000u);
            m->ram[(a0 + 0x44) & 0xFFFF] ^= 0x01;  /* $DFB4 bchg */
            enemy_anim_set(m, a0, 0x20);
        }
        {
            u32 a1 = ga_read32(m, a0 + 0x38);
            u16 d1 = (u16)(ga_read16(m, a0 + 0x56) - 1);
            if (d1 == 0)
                goto l_act38_end;
            ga_write16(m, a0 + 0x56, d1);
            if (d1 >= 0x39) {
                enemy_anim_adv(m, a0, 0x20);
                return;
            }
            if (d1 >= 0x1D) {                      /* $DFE2 */
                ga_write16(m, a0 + 0x24,
                           (u16)(ga_read16(m, a1 + 0x24) - 0x10));
                ga_write16(m, a0 + 0x18,
                           (u16)(ga_read16(m, a1 + 0x18) - 0x10));
                ga_write16(m, a0 + 0x1C, ga_read16(m, a1 + 0x1C));
                ga_write16(m, a0 + 0x20, ga_read16(m, a1 + 0x20));
                enemy_anim_adv(m, a0, 0x20);
                return;
            }
            if (d1 == 0x1C) {
                enemy_anim_adv(m, a0, 0x20);
                return;
            }
l_act38_end:
            enemy_c912(m, a0);                     /* $E022 */
            enemy_c974(m, a0);
            if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x40))
                ga_write8(m, a0 + 0x42, 0x3C);     /* $E034 */
            else
                enemy_ca0a(m, a0);
            if (m->ram[(a0 + 0x14) & 0xFFFF] != 5) {
                enemy_anim_adv(m, a0, 0x20);
                return;
            }
            enemy_anim_set_frame(m, a0, 0x20);     /* $E04E bra $D0B4 */
            return;
        }
    }
    case 0x3C: {                                   /* $E052 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            m->ram[(a0 + 0x48) & 0xFFFF] &= (u8)~0x20;
            ga_write8(m, a0 + 0x43, 0x18);
            ga_write16(m, a0 + 0x56, 0x20);
            enemy_anim_set(m, a0, 0x2C);
        }
        {
            u16 c = (u16)(ga_read16(m, a0 + 0x56) - 1);
            ga_write16(m, a0 + 0x56, c);           /* $E072 subq.w (grava sempre) */
            if (c == 0) {
                if (m->ram[(a0 + 0x64) & 0xFFFF] != 0)
                    ga_write8(m, a0 + 0x4C, 0x18); /* $E07E */
                else {
                    ga_write8(m, a0 + 0x4C, 0x1C); /* $E086 */
                    ga_sound_load_driver(m, 0x1E0E8u, 0x1F);   /* $E08C $340A */
                }
            }
        }
        enemy_anim_adv(m, a0, 0x2C);
        return;
    }
    case 0x40: {                                   /* $E09A */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x43, 0x1A);
            ga_write16(m, a0 + 0x56, 8);
            ga_write32(m, a0 + 0x34, 0xFFFC0000u);
            ga_write32(m, a0 + 0x30, 0);
            m->ram[(a0 + 0x46) & 0xFFFF] |= 0x40;
            m->ram[(a0 + 0x46) & 0xFFFF] &= (u8)~0x80;
            ga_write32(m, a0 + 0x2C, 0);
            enemy_ca0a(m, a0);
            ga_write32(m, a0 + 0x2C, 0x00036000u);
            if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01))
                ga_write32(m, a0 + 0x2C, 0xFFFCA000u);
            enemy_anim_set(m, a0, 0x28);
        }
        enemy_c912(m, a0);                         /* $E0F0 */
        enemy_c974(m, a0);
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x40))
            ga_write8(m, a0 + 0x42, 0x3C);
        else
            enemy_ca0a(m, a0);
        {
            u16 c = (u16)(ga_read16(m, a0 + 0x56) - 1);
            if (c == 0) {
                enemy_anim_set_frame(m, a0, 0x28); /* $E120 bra $D0B4 */
                return;
            }
            ga_write16(m, a0 + 0x56, c);
            enemy_anim_adv(m, a0, 0x28);
            return;
        }
    }
    case 0x44: case 0x48: case 0x4C: {             /* $E124/$E174/$E1C4 */
        u16 anim = (u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F) == 0x44 ? 0x30 :
                   (u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F) == 0x48 ? 0x34 : 0x38;
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write16(m, a0 + 0x56, (anim == 0x30) ? 0x0F :
                       (anim == 0x34) ? 0x19 : 0x0F);
            m->ram[(a0 + 0x4F) & 0xFFFF] = (anim == 0x34) ? 0x23 : 0x14;
            enemy_anim_set(m, a0, anim);
        }
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x80) { /* $E13E bne $E16E */
            enemy_anim_set_frame(m, a0, anim);     /* $E16E bra $D0B4 */
            return;
        }
        if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x40) { /* $E146 */
            m->ram[(a0 + 0x4F) & 0xFFFF]--;        /* $E14E subq.b */
            if (m->ram[(a0 + 0x4F) & 0xFFFF] == 0)
                m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x80;   /* $E154 */
            enemy_anim_set_frame(m, a0, anim);     /* $E15A → $E16E bra $D0B4 */
            return;
        }
        {
            u16 c = (u16)(ga_read16(m, a0 + 0x56) - 1);
            ga_write16(m, a0 + 0x56, c);           /* $E15C subq.w (grava sempre) */
            if (c == 0)
                m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x40;   /* $E162 */
        }
        enemy_anim_adv(m, a0, anim);
        return;
    }
    case 0x50: {                                   /* $E214 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            m->ram[(a0 + 0x4F) & 0xFFFF] = 0x1F;
            enemy_anim_set(m, a0, 0x50);
            return;
        }
        if (m->ram[(a0 + 0x4F) & 0xFFFF] == 0) {
            enemy_anim_set_frame(m, a0, 0x50);     /* $E230 bra $D0B4 */
            return;
        }
        m->ram[(a0 + 0x4F) & 0xFFFF]--;
        enemy_anim_adv(m, a0, 0x50);
        return;
    }
    case 0x54: {                                   /* $E23C */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x43, 0);
            ga_write16(m, a0 + 0x56, 0x37);
            enemy_anim_set(m, a0, 0x4C);
        }
        {
            u16 c = (u16)(ga_read16(m, a0 + 0x56) - 1);
            ga_write16(m, a0 + 0x56, c);           /* $E256 subq.w (grava sempre) */
            if (c == 0)
                m->ram[(a0 + 0x4E) & 0xFFFF] |= 0x80;   /* $E25C */
        }
        enemy_anim_adv(m, a0, 0x4C);
        return;
    }
    case 0x58:                                     /* $E268 */
        ga_write8(m, a0 + 0x43, 0x1B);
        enemy_anim_adv(m, a0, 0x2C);
        return;
    case 0x5C: case 0x60: {                        /* $E274 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x43, 0);
            m->ram[(a0 + 0x46) & 0xFFFF] = 0;
            enemy_anim_set(m, a0, 0);
            return;
        }
        enemy_anim_set_frame(m, a0, 0);            /* $E28E bra $D0B4 */
        return;
    }
    default:
        m->stage_enemy_pending |= 1u << 6;
        enemy_anim_set_frame(m, a0, 0);
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Types $42/$43/$44 ($10C5A/$10C84/$10CAE) — on-foot skeletons of the Stage */
/* 2. Use the shared AI $E4A6 ($E498); only init changes.           */
/* ------------------------------------------------------------------ */

/* $10D3A: cauda comum (arte $790D2 na RAM $FF8000, caixa $40252). */
static void enemy_init_42_tail(GaMachine *m, u32 a0) {
    ga_write32(m, a0 + 0x74, 0x00FF8000u);
    ga_write32(m, a0 + 0x6C, 0x00040252u);
    ga_write32(m, a0 + 0x0E, 0x000790D2u);
    ga_write32(m, a0 + 0x78, 0x0007A08Eu);
    ga_write16(m, a0 + 0x7C, 0x0070);
    ga_write8(m, a0 + 0x17, 0x20);
    ga_write8(m, a0 + 0x5C, 4);
    m->ram[(a0 + 0x48) & 0xFFFF] |= 0x02;
    enemy_d06c(m, a0);
}

static void enemy_init_42(GaMachine *m, u32 a0, u8 type) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->stage_enemy_inits++;
        if (type == 0x42) {                        /* $10C5A */
            ga_write8(m, a0 + 0x64, 0x10);
            enemy_d0cc(m, a0);
            ga_write8(m, a0 + 0x67, 1);
            ga_write8(m, a0 + 0x66, 0);
            ga_write8(m, a0 + 0x4C, 4);
        } else if (type == 0x43) {                 /* $10C84 */
            ga_write8(m, a0 + 0x64, 0x18);
            enemy_d0cc(m, a0);
            ga_write8(m, a0 + 0x67, 2);
            ga_write8(m, a0 + 0x66, 1);
            ga_write8(m, a0 + 0x4C, 0x30);
        } else {                                   /* $10CAE (tipo $44) */
            ga_write8(m, a0 + 0x64, 0x18);
            enemy_d0cc(m, a0);
            ga_write8(m, a0 + 0x67, 2);
            ga_write8(m, a0 + 0x66, 2);
            ga_write8(m, a0 + 0x4C, 4);
        }
        enemy_init_42_tail(m, a0);
        return;
    }
    enemy_ai1(m, a0);                              /* $E498 */
}

/* ------------------------------------------------------------------ */
/* Types $4D/$4E ($12370/$123A6) — the mounts for Stage 2 (same pair  */
/* with $46). Init: $5C = 8/9, $17 = $40/$20, art $41B06, $7C = $14. */
/* AI itself ($123DC): 6 states and 7 actions — action $C throws the   */
/* objetos $50/$51.                                                    */
/* ------------------------------------------------------------------ */

/* $1272A: action $C of the mount — throws type $50 (straight) or $51 (bow). */
static void mount4d_throw(GaMachine *m, u32 a0) {
    if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
        m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
        ga_write8(m, a0 + 0x15, 6);
        ga_write8(m, a0 + 0x16, 6);
        ga_write16(m, a0 + 0x56, 6);
        ga_sound_sfx(m, 0xAA);                     /* $12746/$12748 */
        ga_write16(m, a0 + 0x12, 4);
        anim_tbl_reset(m, a0, 1);                  /* $12754 bra $D0C0 */
        return;
    }
    {
        u16 v56 = ga_read16(m, a0 + 0x56);
        u16 d0 = (u16)(v56 - 1);                   /* $12758/$1275C subq.w */
        if (d0 != 0) {                             /* $1275E beq $1276C */
            if (v56 != 0)                          /* $12760 bcs: era 0 → did not write */
                ga_write16(m, a0 + 0x56, d0);      /* $12764 */
            (void)anim_tbl_advance(m, a0, 1);      /* $12806 bra $D0C6 → $B4A2 */
            return;
        }
        ga_write16(m, a0 + 0x56, d0);              /* $1276C */
        {
            u32 a5;
            u8 type;
            u16 d1, d2, d3, d4;
            u32 d5;
            if (m->ram[(a0 + 0x5C) & 0xFFFF] == 8) {   /* $12770 */
                type = 0x50;
                d1 = ga_read16(m, a0 + 0x1C);
                d2 = ga_read16(m, a0 + 0x20);
                d3 = ga_read16(m, a0 + 0x24);
                d4 = ga_read16(m, a0 + 0x18);
                d5 = 0;
            } else {                               /* $12790 */
                type = 0x51;
                d2 = 0xFFE0;
                d5 = 0xFFFB8000u;
                if (!(m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)) {
                    d2 = 0x20;
                    d5 = 0x00048000u;
                }
                d1 = (u16)(ga_read16(m, a0 + 0x1C) + d2);
                d2 = 0xFFD4;
                d4 = (u16)(ga_read16(m, a0 + 0x18) + d2);
                d3 = (u16)(ga_read16(m, a0 + 0x24) + d2);
                d2 = ga_read16(m, a0 + 0x20);
            }
            a5 = ga_object_alloc_580(m);           /* $127CA jsr $8820 */
            ga_write8(m, a5, type);                /* $127D0 */
            ga_write32(m, a5 + 0x52, a0);          /* $127D2 */
            ga_write16(m, a5 + 0x1C, d1);          /* $127D6 */
            ga_write16(m, a5 + 0x20, d2);          /* $127DA */
            ga_write16(m, a5 + 0x24, d3);          /* $127DE */
            ga_write16(m, a5 + 0x18, d4);          /* $127E2 */
            ga_write32(m, a5 + 0x2C, d5);          /* $127E6 */
            ga_write16(m, a5 + 0x08, ga_read16(m, a0 + 0x08));  /* $127EA */
            ga_write32(m, a5 + 0x60, a0);          /* $127F4 */
            if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)
                m->ram[(a5 + 0x44) & 0xFFFF] |= 0x01;   /* $12800 */
        }
        (void)anim_tbl_advance(m, a0, 1);                  /* $12806 bra $D0C6 → $B4A2 */
    }
}

/* $12AB4 (variant of $4D/$4E): dispatch of the 7 shares of +$42. */
static void mount4d_action(GaMachine *m, u32 a0) {
    switch ((u8)(m->ram[(a0 + 0x42) & 0xFFFF] & 0x7F)) {
    case 0x00: {                                   /* $12614 (equal to $4F) */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x15, 0x14);
            ga_write8(m, a0 + 0x16, 0x14);
            m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x02;
            ga_write16(m, a0 + 0x12, 0);
            anim_tbl_reset(m, a0, 1);
            return;
        }
        {
            u32 a1 = ga_read32(m, a0 + 0x60);
            if (m->ram[(a1 + 0x43) & 0xFFFF] != 0x01) {
                if (m->ram[(a0 + 0x15) & 0xFFFF] == 0x05) {
                    ga_write8(m, a0 + 0x15, 0x14);
                    ga_write8(m, a0 + 0x16, 0x14);
                    anim_tbl_reset(m, a0, 1);
                    return;
                }
            } else if (m->ram[(a0 + 0x15) & 0xFFFF] == 0x14) {
                ga_write8(m, a0 + 0x15, 0x05);
                ga_write8(m, a0 + 0x16, 0x05);
                anim_tbl_reset(m, a0, 1);
                return;
            }
            if (ga_read32(m, a1 + 0x2C) == 0 &&
                ga_read32(m, a1 + 0x30) == 0) {
                anim_tbl_reset(m, a0, 1);
                return;
            }
            (void)anim_tbl_advance(m, a0, 1);
        }
        return;
    }
    case 0x04:                                     /* $12686 (equal to $4F) */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x15, 0x05);
            ga_write8(m, a0 + 0x16, 0x05);
            ga_write16(m, a0 + 0x12, 0);
            anim_tbl_reset(m, a0, 1);
            return;
        }
        enemy_c56c(m, a0);
        if (ga_read32(m, a0 + 0x2C) != 0) {
            u32 d0 = ga_read32(m, a0 + 0x2C);
            d0 <<= 2;
            if (m->ram[(a0 + 0x4E) & 0xFFFF] & 0x02)
                d0 <<= 1;
            ga_write32(m, a0 + 0x2C, d0);
        }
        if (m->ram[(a0 + 0x46) & 0xFFFF] & 0x80)
            ga_write8(m, a0 + 0x42, 0x08);
        else
            enemy_c974(m, a0);
        enemy_ca0a(m, a0);
        (void)anim_tbl_advance(m, a0, 1);
        return;
    case 0x08: {                                   /* $126DA (equal to $4F) */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write32(m, a0 + 0x34, 0xFFF80000u);
            ga_write32(m, a0 + 0x2C, 0x00012000u);
            if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)
                ga_write32(m, a0 + 0x2C, 0xFFFEE000u);
            ga_write16(m, a0 + 0x12, 4);
            anim_tbl_reset(m, a0, 1);
            return;
        }
        enemy_c9d4(m, a0);
        if (!(m->ram[(a0 + 0x46) & 0xFFFF] & 0x80))
            ga_write8(m, a0 + 0x42, 0x04);
        enemy_ca0a(m, a0);
        anim_tbl_reset(m, a0, 1);
        return;
    }
    case 0x0C:                                     /* $1272A: arremesso */
        mount4d_throw(m, a0);
        return;
    case 0x10:                                     /* $1280A */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write16(m, a0 + 0x12, 0x0C);
            anim_tbl_reset(m, a0, 1);              /* $1281A bra $D0C0 → $B4E8 */
            return;
        }
        anim_tbl_reset(m, a0, 1);                  /* $1281E bra $D0C0 → $B4E8 (not $D0BA) */
        return;
    case 0x14:                                     /* $12822 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x15, 0x0A);
            ga_write8(m, a0 + 0x16, 0x0A);
            ga_write16(m, a0 + 0x12, 8);
            anim_tbl_reset(m, a0, 1);
            return;
        }
        (void)anim_tbl_advance(m, a0, 1);
        return;
    case 0x18:                                     /* $12846 */
        if (!(m->ram[(a0 + 0x42) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x42) & 0xFFFF] |= 0x80;
            ga_write16(m, a0 + 0x12, 0x10);
            anim_tbl_reset(m, a0, 1);
            return;
        }
        enemy_c56c(m, a0);
        enemy_c974(m, a0);
        enemy_ca0a(m, a0);
        anim_tbl_reset(m, a0, 1);
        return;
    default:
        m->stage_enemy_pending |= 1u << 7;
        anim_tbl_reset(m, a0, 1);
        return;
    }
}

static void enemy_type4D(GaMachine *m, u32 a0, u8 type) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {           /* $12370/$123A6 */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->stage_enemy_inits++;
        if (type == 0x4D) {
            ga_write8(m, a0 + 0x5C, 8);            /* $12378 */
            ga_write8(m, a0 + 0x17, 0x40);         /* $1237E */
        } else {
            ga_write8(m, a0 + 0x5C, 9);            /* $123AE */
            ga_write8(m, a0 + 0x17, 0x20);         /* $123B4 */
        }
        ga_write32(m, a0 + 0x0E, 0x00041B06u);     /* $12384/$123BA */
        ga_write16(m, a0 + 0x7C, 0x0014);          /* $1238C/$123C2 */
        ga_write8(m, a0 + 0x4C, 4);                /* $12392/$123C8 */
        ga_write16(m, 0xFFC26C,
                   (u16)(ga_read16(m, 0xFFC26C) - 1));   /* $12398/$123D6 */
        ga_write32(m, a0 + 0x6C, 0x00040252u);     /* $1239C/$123CE */
        return;
    }
    switch ((u8)(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x7F)) {
    case 0x00: {                                   /* $12402 */
        if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x42, 0);
        }
        if (ga_read16(m, a0 + 0x24) >= 0x8100u) {  /* $12410 */
            ga_object_kill(m, a0);
            return;
        }
        if ((m->ram[(a0 + 0x49) & 0xFFFF] & 0x08) ||
            (m->ram[(a0 + 0x49) & 0xFFFF] & 0x04)) {   /* $1241E */
            ga_write8(m, a0 + 0x4C, 0x08);
            goto l_m4d_sync;
        }
        if (!(m->ram[(a0 + 0x49) & 0xFFFF] & 0x80)) {
            u32 a1 = ga_read32(m, a0 + 0x60);
            if (ga_read32(m, a1) == 0) {           /* $1243E */
                ga_write8(m, a0 + 0x4C, 4);
                m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x10;
                goto l_m4d_state4;
            }
        } else {
            ga_write8(m, a0 + 0x4C, 4);
            m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x10;
            goto l_m4d_state4;
        }
    l_m4d_sync:
        mount_sync_pos(m, a0);                     /* $12456 */
        mount4d_action(m, a0);                     /* $1245A */
        return;
    }
    case 0x04: {                                   /* $1245E */
    l_m4d_state4:
        if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
            m->ram[(a0 + 0x49) & 0xFFFF] |= 0x80;  /* $12466 */
            ga_write8(m, a0 + 0x42, 0x18);         /* $1246C */
            ga_write16(m, a0 + 0x56, 0x0180);      /* $12472 */
            return;
        }
        if (!(m->ram[(a0 + 0x49) & 0xFFFF] & 0x80)) {   /* $1247A */
            if (m->ram[(a0 + 0x49) & 0xFFFF] & 0x10) {  /* $12482 */
                u32 p = ga_read32(m, a0 + 0x60);
                ga_write8(m, a0 + 0x4C, 0x14);     /* $1248A */
                if (p == 0xFFD000u || p == 0xFFD080u)
                    m->ram[(a0 + 0x51) & 0xFFFF]++;    /* $124A4 */
                mount4d_action(m, a0);             /* $124A8 */
                return;
            }
            goto l_m4d_tail;
        }
        if ((m->ram[0xC104] & 0x04) ||
            m->ram[(a0 + 0x51) & 0xFFFF] == 0x03) {    /* $124AC */
            m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x80;
            ga_write8(m, a0 + 0x4C, 0x10);         /* $124C8 */
        } else {
            ga_write16(m, a0 + 0x56,
                       (u16)(ga_read16(m, a0 + 0x56) - 1));   /* $124BC */
            if ((s16)ga_read16(m, a0 + 0x56) < 0) {
                m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x80;
                ga_write8(m, a0 + 0x4C, 0x10);
            }
        }
    l_m4d_tail:
        if (ga_read16(m, a0 + 0x24) >= 0x8100u) {  /* $124CE */
            ga_object_kill(m, a0);
            return;
        }
        mount4d_action(m, a0);                     /* $124DC */
        return;
    }
    case 0x08: {                                   /* $124E0 */
        if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
            if (m->ram[(a0 + 0x49) & 0xFFFF] & 0x08)
                ga_write8(m, a0 + 0x42, 0x10);     /* $124F2 */
            else
                ga_write8(m, a0 + 0x42, 0x0C);     /* $124FA */
        }
        if (ga_read16(m, a0 + 0x24) >= 0x8100u) {  /* $12500 */
            ga_object_kill(m, a0);
            return;
        }
        if (!(m->ram[(a0 + 0x49) & 0xFFFF] & 0x80)) {
            u32 a1 = ga_read32(m, a0 + 0x60);
            if (ga_read32(m, a1) != 0)
                goto l_m4d_alive;
        }
        ga_write8(m, a0 + 0x4C, 4);                /* $1251E */
        m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x08;
        m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x04;
        m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x10;
        goto l_m4d_sync2;
    l_m4d_alive:
        if ((m->ram[(a0 + 0x49) & 0xFFFF] & 0x08) ||
            (m->ram[(a0 + 0x49) & 0xFFFF] & 0x04))
            goto l_m4d_sync2;
        ga_write8(m, a0 + 0x4C, 0);                /* $12548 */
    l_m4d_sync2:
        mount_sync_pos(m, a0);                     /* $1254E */
        mount4d_action(m, a0);                     /* $12552 */
        return;
    }
    case 0x0C:                                     /* $12556 */
        if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
            return;
        }
        mount4d_action(m, a0);                     /* $12562 */
        return;
    case 0x10: {                                   /* $12566 */
        if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x42, 4);            /* $12570 */
            ga_write8(m, a0 + 0x46,
                      (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? 0x0E : 0x0A);
        }
        if (ga_read16(m, a0 + 0x24) >= 0x8100u ||
            enemy_ccce_out(m, a0)) {               /* $1258A/$12592 */
            ga_object_kill(m, a0);
            return;
        }
        mount4d_action(m, a0);                     /* $12598 */
        return;
    }
    case 0x14: {                                   /* $125A2 */
        if (!(m->ram[(a0 + 0x4C) & 0xFFFF] & 0x80)) {
            m->ram[(a0 + 0x4C) & 0xFFFF] |= 0x80;
            ga_write8(m, a0 + 0x42, 0x14);         /* $125AA */
            return;
        }
        if (ga_read16(m, a0 + 0x24) >= 0x8100u) {  /* $125B2 */
            ga_object_kill(m, a0);
            return;
        }
        if (m->ram[(a0 + 0x49) & 0xFFFF] & 0x80) { /* $125C0 */
            ga_write8(m, a0 + 0x4C, 4);
            m->ram[(a0 + 0x49) & 0xFFFF] &= (u8)~0x10;
            goto l_m4d_state4;
        }
        if (m->ram[(a0 + 0x49) & 0xFFFF] & 0x10)   /* $125D8 */
            ga_write8(m, a0 + 0x4C, 0);            /* $125E0 */
        mount4d_action(m, a0);                     /* $125E6 */
        return;
    }
    default:
        m->stage_enemy_pending |= 1u << 8;
        ga_write8(m, a0 + 0x4C, 4);
        mount4d_action(m, a0);
        return;
    }
}

/* ------------------------------------------------------------------ */
/* Tipos $50/$51 ($12C60/$12D76) — os arremessos da montaria $4D/$4E. */
/* $50: reto (d5 = 0), $51: em arco. Batem em jogador/inimigos e somem. */
/* ------------------------------------------------------------------ */

static void enemy_type50(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {           /* $12C60 */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->stage_enemy_inits++;
        ga_write8(m, a0 + 0x5C, 8);                /* $12C68 */
        ga_write8(m, a0 + 0x17, 0x40);             /* $12C6E */
        ga_write32(m, a0 + 0x0E, 0x00041B2Eu);     /* $12C74 */
        ga_write32(m, a0 + 0x6C, 0x00040252u);     /* $12C7C */
        ga_write16(m, a0 + 0x7C, 4);               /* $12C84 */
        ga_write8(m, a0 + 0x43, 0x0A);             /* $12C8A */
        ga_write8(m, a0 + 1, 8);                   /* $12C90 */
        ga_write16(m, a0 + 0x56, 0x1B);            /* $12C96 */
        m->ram[(a0 + 0x4F) & 0xFFFF] = 1;          /* $12C9C */
        m->ram[(a0 + 0x51) & 0xFFFF] = 0;          /* $12CA2 */
        ga_write8(m, a0 + 0x15, 3);                /* $12CA8 */
        ga_write8(m, a0 + 0x16, 3);                /* $12CAE */
        ga_write16(m, a0 + 0x12, 0);               /* $12CB4 */
        anim_tbl_reset(m, a0, 1);                  /* $12CBA bra $D0C0 */
        return;
    }
    {
        u32 a1 = ga_read32(m, a0 + 0x60);          /* $12CBE */
        if (!(m->ram[(a1 + 0x49) & 0xFFFF] & 0x80)) {
            ga_write16(m, a0 + 0x56,
                       (u16)(ga_read16(m, a0 + 0x56) - 1));   /* $12CCA */
            if (ga_read16(m, a0 + 0x56) != 0) {
                /* continua */
            } else {
                ga_object_kill(m, a0);             /* $12CD0 */
                return;
            }
        } else {
            ga_object_kill(m, a0);                 /* $12CD0 */
            return;
        }
        {
            u32 a2 = ga_read32(m, a1 + 0x60) & 0xFFFFFFu;   /* $12CD6 (24 bits contam) */
            u32 a3 = 0xFFD100u;
            if (a2 == 0xFFD000u || a2 == 0xFFD080u) {   /* $12CDA/$12CE2: set by the player */
                u16 d7 = 5;
                u16 d4 = 8;
                if (m->ram[(a0 + 4) & 0xFFFF] != 0) {   /* $12CF4 beq $12D3C */
                    if (enemy_bf40(m, &a3, a0, d4, d7)) {   /* $12CFA: acerta inimigos */
                        ga_write32(m, a3 + 0x38, a0);       /* $12D02 */
                        m->ram[(a3 + 3) & 0xFFFF] |= 0x40;  /* $12D06 */
                    }
                }
            }
            /* $12D0C: the test against PLAYERS always runs ($12CE8 bne only
             * skips the enemies) */
            if (m->ram[(a0 + 4) & 0xFFFF] != 0) {       /* $12D10 beq $12D3C */
                if (enemy_bece(m, a0, 8, &a3)) {        /* $12D16 jsr $BECE */
                    ga_write32(m, a3 + 0x38, a0);       /* $12D1E */
                    m->ram[(a3 + 3) & 0xFFFF] |= 0x40;  /* $12D22 */
                    m->ram[(a3 + 0x44) & 0xFFFF] |= 0x01;   /* $12D28 */
                    if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)
                        m->ram[(a3 + 0x44) & 0xFFFF] &= (u8)~0x01;   /* $12D36 */
                }
            }
        }
        if (m->ram[(a0 + 0x4F) & 0xFFFF] != 0) {  /* $12D3C */
            m->ram[(a0 + 0x4F) & 0xFFFF]--;
            if (m->ram[(a0 + 0x4F) & 0xFFFF] == 0) {
                u32 a6;
                u8 d0;
                m->ram[(a0 + 0x4F) & 0xFFFF] = 2;      /* $12D42 */
                m->ram[(a0 + 0x51) & 0xFFFF]++;        /* $12D48 */
                if (m->ram[(a0 + 0x51) & 0xFFFF] == 3)
                    m->ram[(a0 + 0x51) & 0xFFFF] = 0;  /* $12D54 */
                d0 = m->ram[(a0 + 0x51) & 0xFFFF];
                a6 = 0x43622u + (u32)d0 * 12u;
                {
                    u32 p = a6;
                    ga_queue_cram(m, &p);          /* $12D6C jsr $2D6E */
                }
            }
        }
        (void)anim_tbl_advance(m, a0, 1);                  /* $12D72 bra $D0C6 → $B4A2 */
    }
}

static void enemy_type51(GaMachine *m, u32 a0) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {           /* $12D76 */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->stage_enemy_inits++;
        ga_write8(m, a0 + 0x5C, 8);                /* $12D7E */
        ga_write8(m, a0 + 0x17, 0x40);             /* $12D84 */
        ga_write32(m, a0 + 0x0E, 0x00041B36u);     /* $12D8A */
        ga_write32(m, a0 + 0x6C, 0x00040252u);     /* $12D92 */
        ga_write16(m, a0 + 0x7C, 8);               /* $12D9A */
        ga_write16(m, a0 + 0x56, 0x64);            /* $12DA0 */
        ga_write8(m, a0 + 0x43, 0x0A);             /* $12DA6 */
        ga_write8(m, a0 + 1, 8);                   /* $12DAC */
        ga_write8(m, a0 + 0x15, 5);                /* $12DB2 */
        ga_write8(m, a0 + 0x16, 5);                /* $12DB8 */
        ga_write16(m, a0 + 0x12, 0);               /* $12DBE */
        anim_tbl_reset(m, a0, 1);                  /* $12DC4 bra $D0C0 */
        return;
    }
    ga_write16(m, a0 + 0x56, (u16)(ga_read16(m, a0 + 0x56) - 1));
    if (ga_read16(m, a0 + 0x56) == 0) {            /* $12DC8 */
        u32 a3 = ga_read32(m, a0 + 0x52);
        m->ram[(a3 + 0x4E) & 0xFFFF] &= (u8)~0x04; /* $12DD2 */
        ga_object_kill(m, a0);                     /* $12DD8 */
        return;
    }
    if (ga_read32(m, a0 + 0x2C) == 0) {            /* $12DDE tst.l / beq $12E8C */
        (void)anim_tbl_advance(m, a0, 1);          /* $12E8C bra $D0C6 → $B4A2 */
        return;
    }
    {
        u32 a1 = ga_read32(m, a0 + 0x60);
        u32 a2 = ga_read32(m, a1 + 0x60) & 0xFFFFFFu;   /* $12DEA (24 bits contam) */
        u32 a3 = 0xFFD100u;
        if (a2 == 0xFFD000u || a2 == 0xFFD080u) {  /* $12DEE/$12DF6 */
            if (enemy_bf40(m, &a3, a0, 8, 5)) {    /* $12E08 */
                ga_write32(m, a3 + 0x38, a0);      /* $12E10 */
                m->ram[(a3 + 3) & 0xFFFF] |= 0x40; /* $12E14 */
                goto l_t51_end;                    /* $12E1A bra $12E68 */
            }
        }
        if (enemy_bece(m, a0, 8, &a3)) {           /* $12E1C/$12E20 */
            ga_write32(m, a3 + 0x38, a0);          /* $12E28 */
            m->ram[(a3 + 3) & 0xFFFF] |= 0x40;     /* $12E2C */
            m->ram[(a3 + 0x44) & 0xFFFF] |= 0x01;  /* $12E32 */
            if (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01)
                m->ram[(a3 + 0x44) & 0xFFFF] &= (u8)~0x01;   /* $12E40 */
            goto l_t51_end;
        }
        {
            s16 d3 = (m->ram[(a0 + 0x44) & 0xFFFF] & 0x01) ? -8 : 8;   /* $12E4A..$12E54 */
            u16 d7 = 0;
            (void)ga_stage_bfbc_d7(m, a0, 0, d3, &d7);   /* $12E58 jsr $BFBC */
            if (d7 >= ga_read16(m, a0 + 0x24)) {   /* $12E5E..$12E64 bcc $12E88 */
                enemy_ca0a(m, a0);                 /* $12E88 bsr $CA0A */
                (void)anim_tbl_advance(m, a0, 1);  /* $12E8C bra $D0C6 */
                return;
            }
        }
    }
l_t51_end:
    ga_write32(m, a0 + 0x2C, 0);                   /* $12E68 */
    ga_write16(m, a0 + 0x56, 0x0F);
    ga_write8(m, a0 + 0x15, 5);
    ga_write8(m, a0 + 0x16, 5);
    ga_write16(m, a0 + 0x12, 4);
    anim_tbl_reset(m, a0, 1);                      /* $12E8C bra $D0C0 */
}

/* ------------------------------------------------------------------ */
/* Types $56/$57 ($13558/$13572) — Stage 2 flying projectiles.      */
/* Move left ($2C negative), dies at X < $78 and drops down */
/* contador da onda.                                                   */
/* ------------------------------------------------------------------ */

static void enemy_type56(GaMachine *m, u32 a0, u8 type) {
    if (!(m->ram[a0 & 0xFFFF] & 0x80)) {           /* $13558/$13572 */
        m->ram[a0 & 0xFFFF] |= 0x80;
        m->stage_enemy_inits++;
        if (type == 0x56) {
            ga_write16(m, a0 + 0x12, 0);           /* $13560 */
            ga_write32(m, a0 + 0x2C, 0xFFFE8000u); /* $13566 */
        } else {
            ga_write16(m, a0 + 0x12, 4);           /* $1357A */
            ga_write32(m, a0 + 0x2C, 0xFFFE4000u); /* $13580 */
        }
        ga_write8(m, a0 + 0x17, 0);                /* $13588 */
        ga_write32(m, a0 + 0x0E, 0x0005FFC0u);     /* $1358E */
        ga_write16(m, a0 + 0x7C, 0);               /* $13596 */
        ga_write8(m, a0 + 0x15, 5);                /* $1359C */
        ga_write8(m, a0 + 0x16, 5);                /* $135A2 */
        anim_tbl_reset(m, a0, 1);                  /* $135A8 bra $D0C0 */
        return;
    }
    if (ga_read16(m, a0 + 0x1C) < 0x0078u &&    /* $135AC */
        !enemy_ccce_out(m, a0)) {               /* $135B4 bcs -> segue */
        ga_write16(m, 0xFFC26C,
                   (u16)(ga_read16(m, 0xFFC26C) - 1));   /* $135BA */
        ga_object_kill(m, a0);                     /* $135BE */
        return;
    }
    enemy_ca0a(m, a0);                             /* $135C4 */
    (void)anim_tbl_advance(m, a0, 1);              /* $135C8 bra $D0C6 */
    m->ram[(a0 + 0x4F) & 0xFFFF]--;               /* $135CC */
    if (m->ram[(a0 + 0x4F) & 0xFFFF] & 0x80) {    /* $135D0 bcc */
        m->ram[(a0 + 0x4F) & 0xFFFF] = 0x80;
        ga_sound_load_driver(m, 0x1EAB8u, 0x10);   /* $135D8/$135DA $3402 */
    }
}

/* $B720/$B74A: dispatch of $D100/$D500 objects (with $B17E/$B1D4). */
static void stage_obj_dispatch_other(GaMachine *m, u32 a0, int frozen_check) {
    u8 type = m->ram[a0 & 0xFFFF];
    if (!type)
        return;
    if (!frozen_check || !(m->ram[0xC1C1] & 0x01)) {
        m->stage_obj_dispatches++;
        m->last_object_type = type & 0x7F;
        if ((type & 0x7F) == 1)
            obj_type1(m, a0);
        else if ((type & 0x7F) == 2)
            obj_type2(m, a0);
        else if ((type & 0x7F) == 3)
            obj_type3(m, a0);
        else if ((type & 0x7F) == 4)
            obj_type4(m, a0);
        else if ((type & 0x7F) == 5)
            obj_type5(m, a0);
        else if ((type & 0x7F) == 7)
            obj_type7(m, a0);
        else if ((type & 0x7F) == 0x0A)
            obj_type0A(m, a0);                         /* $8EB6: magic (projectile) */
        else if ((type & 0x7F) == 0x0F)
            magic_gilius_sweep(m, a0);                 /* $938A: magia Gilius 2-3 */
        else if ((type & 0x7F) == 0x12)
            magic_ax_finale(m, a0, 0x9822u, 0x0F);     /* $96D0: magia Ax 1-2    */
        else if ((type & 0x7F) == 0x13)
            magic_ax_finale(m, a0, 0x9882u, 0x07);     /* $9776: magia Ax 3-4    */
        /* The last levels point to terminators that still do not have
         * their own carried effect. Without this path, the object remains in $D500
         * forever and keeps $C1C1/$C104 locked. We reuse the fullscreen terminator compatible: it preserves the sequence,
         * restores HUD/scroll and, mainly, always ends the magic. */
        else if ((type & 0x7F) == 0x0B)
            magic_ax0b(m, a0);                         /* $8F8C: Ax 6 potes (terremoto) */
        else if ((type & 0x7F) == 0x0C)
            magic_rock0c(m, a0);                       /* $9196: pedras do $0B */
        else if ((type & 0x7F) == 0x17)
            magic_gilius_finale(m, a0, 1);             /* $99B2: magia Gilius 1  */
        else if ((type & 0x7F) == 0x18)
            magic_gilius_finale(m, a0, 4);             /* $9BE6: magia Gilius 4  */
        else if ((type & 0x7F) == 0x20)
            magic_tyris_finale(m, a0);                 /* $9E10: magia Tyris     */
        else if ((type & 0x7F) == 0x23)
            magic_tyris23(m, a0);                      /* $A184: High Tyris levels */
        else if ((type & 0x7F) == 0x24)
            magic_fireball24(m, a0);                   /* $A256: bola de fogo do $23 */
        else if ((type & 0x7F) == 0x25)
            magic_dragon25(m, a0);                     /* $A338: Tyris dragon */
        else if ((type & 0x7F) == 0x26)
            magic_dragon26(m, a0);                     /* $A4FC: 2nd head */
        else if ((type & 0x7F) == 0x0D)
            magic_tyris0d(m, a0);                      /* $9244: Tyris 8 potes */
        else if ((type & 0x7F) == 0x0E)
            magic_particle0e(m, a0);                   /* $933C: particle of $0D */
        else if ((type & 0x7F) == 0x09)
            magic_tyris09(m, a0);                      /* $89B6: Tyris 9 pots (phoenix) */
        else if ((type & 0x7F) == 0x10)
            magic_effect10(m, a0);                     /* $9530: efeito Ax      */
        else if ((type & 0x7F) == 0x11)
            magic_effect11(m, a0);                     /* $9578: cortina Ax     */
        else if ((type & 0x7F) == 0x14)
            magic_effect14(m, a0);                     /* $97B0: efeito Ax 4    */
        else if ((type & 0x7F) == 0x15)
            magic_effect15(m, a0);                     /* $98E2: arte Ax 1-2    */
        else if ((type & 0x7F) == 0x16)
            magic_effect16(m, a0);                     /* $996C: arte Ax 3-4    */
        else if ((type & 0x7F) == 0x19)
            magic_effect19(m, a0);                     /* $9CB6: tiro Gilius    */
        else if ((type & 0x7F) == 0x1A)
            magic_effect1A(m, a0);                     /* $9D76: cortina Gilius1*/
        else if ((type & 0x7F) == 0x1B)
            magic_effect1B(m, a0);                     /* $9DA6: cortina Gilius4*/
        else if ((type & 0x7F) == 0x21)
            magic_effect21(m, a0);                     /* $9FCC: onda Tyris     */
        else if ((type & 0x7F) == 0x22)
            magic_effect22(m, a0);                     /* $A150: efeito Tyris   */
        else if ((type & 0x7F) == 0x28)
            obj_type28(m, a0);                         /* $ADF2: efeito do $40  */
        else if ((type & 0x7F) == 0x29)
            obj_type29(m, a0);                         /* $AE50: scenario */
        else if ((type & 0x7F) == 0x2A)
            obj_type2A(m, a0);                         /* $AE88: scenario in parallel */
        else if ((type & 0x7F) == 0x27)
            obj_type27(m, a0);                         /* $AD52: texto do fim   */
        else if ((type & 0x7F) == 0x1C)
            obj_type1C(m, a0);                         /* $A57C: cor do STAGE CLEAR */
        else if ((type & 0x7F) == 0x2B)
            boss_type2B(m, a0);                        /* $AF38: end of phase 1 */
        else if ((type & 0x7F) == 0x2C)
            boss_type2C(m, a0);                        /* $AF7E: end of phase 2 */
        else if ((type & 0x7F) == 0x2D)
            boss_type2D(m, a0);                        /* $B024: end of phase 3 */
        else if ((type & 0x7F) == 0x1D)
            enemy_type1D(m, a0);                       /* $A5F8: projectile   */
        else if ((type & 0x7F) == 0x1E)
            enemy_type1E(m, a0);                       /* $A6D4: cannon     */
        else if ((type & 0x7F) == 0x4F)
            enemy_type4F(m, a0);                       /* $1286A: montaria  */
        else if ((type & 0x7F) == 0x2E || (type & 0x7F) == 0x2F ||
                 (type & 0x7F) == 0x30 || (type & 0x7F) == 0x60)
            enemy_type2E(m, a0, (u8)(type & 0x7F));    /* $D1E8/$D214/$D2AE/$D2E8 */
        else if ((type & 0x7F) == 0x42 || (type & 0x7F) == 0x43 ||
                 (type & 0x7F) == 0x44)
            enemy_init_42(m, a0, (u8)(type & 0x7F));   /* $10C5A/$10C84/$10CAE */
        else if ((type & 0x7F) == 0x4D || (type & 0x7F) == 0x4E)
            enemy_type4D(m, a0, (u8)(type & 0x7F));    /* $12370/$123A6 */
        else if ((type & 0x7F) == 0x50)
            enemy_type50(m, a0);                       /* $12C60: arremesso */
        else if ((type & 0x7F) == 0x51)
            enemy_type51(m, a0);                       /* $12D76: arremesso */
        else if ((type & 0x7F) == 0x52 || (type & 0x7F) == 0x54)
            enemy_type52(m, a0, (u8)(type & 0x7F));    /* $12E90/$12EA4: chamas do chefe */
        else if ((type & 0x7F) == 0x53)
            enemy_type53(m, a0);                       /* $13450: spark from $52 */
        else if ((type & 0x7F) == 0x55)
            enemy_type55(m, a0);                       /* $134AE: "alma" do chefe $CB */
        else if ((type & 0x7F) == 0x61)
            enemy_type61(m, a0);                       /* $13366: final blow of the spell */
        else if ((type & 0x7F) == 0x56 || (type & 0x7F) == 0x57)
            enemy_type56(m, a0, (u8)(type & 0x7F));    /* $13558/$13572 */
        else if ((type & 0x7F) >= 0x3F && (type & 0x7F) <= 0x41)
            enemy_type3F(m, a0, (u8)(type & 0x7F));    /* $FF30/$FF4A/$FF84 */
        else if ((type & 0x7F) == 0x47 || (type & 0x7F) == 0x48 ||
                 (type & 0x7F) == 0x49)
            enemy_type47(m, a0, (u8)(type & 0x7F));    /* $10D76/$10D94 */
        else if ((type & 0x7F) == 0x4A || (type & 0x7F) == 0x4B ||
                 (type & 0x7F) == 0x4C)
            enemy_type4A(m, a0, (u8)(type & 0x7F));    /* $1167C/$116B8/$116DA */
        else if (((type & 0x7F) >= 0x31 && (type & 0x7F) <= 0x3E) ||
                 (type & 0x7F) == 0x45 || (type & 0x7F) == 0x46) {
            u8 t = (u8)(type & 0x7F);
            if (!(m->ram[a0 & 0xFFFF] & 0x80)) {           /* $E2FA bset #7 */
                m->ram[a0 & 0xFFFF] |= 0x80;
                m->stage_enemy_inits++;
                if (t == 0x45 || t == 0x46)
                    enemy_init_46(m, a0, t);               /* $10CD6/$10CFE */
                else
                    enemy_init(m, a0, t);
            } else {
                enemy_ai1(m, a0);                          /* $E498 */
            }
        }
        else
            m->stage_player_states_vistos |= (1u << 11);   /* pendente */
    }
    stage_obj_kill_y(m, a0);                     /* $B17E */
    stage_obj_kill_x(m, a0);                     /* $B1D4 */
}

/* $B662: the stage object engine frame. */
void ga_stage_objects_run(GaMachine *m) {
    int i;
    m->stage_obj_runs++;
    ga_write16(m, 0xFFC184, 0xCB00);             /* $B668 */
    m->sat_link = 1;
    if (ga_read8(m, 0xD0C2) != 0xA6)             /* $B66E */
        stage_obj_dispatch_player(m, 0xFFD000, 0xFFFE7C, 0xFFC176);
    if (ga_read8(m, 0xD042) != 0xA6)             /* $B686 */
        stage_obj_dispatch_player(m, 0xFFD080, 0xFFFE8C, 0xFFC178);
    stage_obj_camera_lead(m);                    /* $B69E bsr $B1F8 */
    stage_duel_collide(m);                       /* $B6A2 bsr $BD7C */
    for (i = 0; i < 8; i++)                      /* $B6A6: 8 objetos $D100 */
        stage_obj_dispatch_other(m, 0xFFD100 + (u32)i * 0x80, 1);
    for (i = 0; i < 0x36; i++)                   /* $B6C6: 54 objetos $D500 */
        stage_obj_dispatch_other(m, 0xFFD500 + (u32)i * 0x80, 0);
    obj_build_list(m);                           /* $B6E0 rts -> $B506 */
}

/* ------------------------------------------------------------------ */
/* Mode 1 — title/menu: init ($3DAA) and lure animation ($3ED4)   */
/* ------------------------------------------------------------------ */

/* VDP register command shadows in RAM $C114 (the first 5
 * words of the $D64 table, copied by system init): $C114 = R0, $C116 =
 * R1, $C118 = R16, $C11A = R10, $C11C = R12. */
static void ga_vdp_shadow_write(GaMachine *m, u32 reg)
{
    u32 a = 0xC114u + reg * 2u;
    ga_vdp_ctrl(m, (u16)(((u16)m->ram[a] << 8) | m->ram[a + 1]));
}

/* $2C84: desliga o VBlank no R1 da sombra (bit 6 de $C117). */
static void ga_vblank_shadow_off(GaMachine *m)
{
    m->ram[0xC117] &= (u8)~0x40;
    ga_vdp_shadow_write(m, 1);
}

/* $2C7C: liga o VBlank no R1 da sombra. */
static void ga_vblank_shadow_on(GaMachine *m)
{
    m->ram[0xC117] |= 0x40;
    ga_vdp_shadow_write(m, 1);
}

/* $2CA2: full-screen hscroll (clearing bits 7 and 0 of the value in R12:
 * $81 -> $00). */
static void ga_hscroll_shadow_full(GaMachine *m)
{
    m->ram[0xC11D] &= (u8)~0x81;
    ga_vdp_shadow_write(m, 4);
}

/* Public versions (for the modes in ga_mode*.c). */
void ga_vdp_vblank_off(GaMachine *m)   { ga_vblank_shadow_off(m); }    /* $2C84 */
void ga_vdp_vblank_on(GaMachine *m)    { ga_vblank_shadow_on(m); }     /* $2C7C */
void ga_vdp_hscroll_full(GaMachine *m) { ga_hscroll_shadow_full(m); }  /* $2CA2 */

/* $2C94: hscroll per cell of 2 (bits 7 and 0 of R12: $00 -> $81).
 * Used by game modes (still not transliterated). */
void ga_vdp_hscroll_cell(GaMachine *m)
{
    m->ram[0xC11D] |= 0x81;
    ga_vdp_shadow_write(m, 4);
}

/* $3FEE: escreve $C218/$C21C na VSRAM[0..1] e $C21A no hscroll[0] ($AC00). */
void ga_vblank_mode1_scrolls(GaMachine *m)
{
    ga_vdp_ctrl(m, 0x4000);
    ga_vdp_ctrl(m, 0x0010);
    ga_vdp_data(m, ga_read16(m, 0xFFC218));
    ga_vdp_data(m, ga_read16(m, 0xFFC21C));
    ga_vdp_ctrl(m, 0x6C00);
    ga_vdp_ctrl(m, 0x0002);
    ga_vdp_data(m, ga_read16(m, 0xFFC21A));
}

/* Estado do fluxo de bits do $3120 (d5 = acumulador de 16 bits, d6 = bits
 * validos no topo; a fonte anda por `pos`). */
typedef struct PlaneBits {
    GaMachine *m;
    u32 pos;
    u16 d5;
    int d6;
} PlaneBits;

/* $2F92: consumes `n` bits; refills 1 byte when d6 < 9. */
static void plane_bits_consume(PlaneBits *b, int n)
{
    b->d6 -= n;
    if (b->d6 < 9) {
        b->d6 += 8;
        b->d5 = (u16)((b->d5 << 8) | b->m->rom[b->pos++]);
    }
}

/* $31E6: read `bits` bits and add the base + $1000 (priority) and/or $800 (flip)
 * according to the flags in d4 (bit15 = b1 bit1 -> priority, bit31 = b1 bit0 ->
 * flip). The borrow path ($320C) reads the bits of the next byte via rol.b
 * + mask and refills d5 with the next word; when the bits end exactly
 * ($3234 -> $3248) it reloads the word without consuming. */
static inline u8 pb_rom8(PlaneBits *b, u32 off) {
    if (!b || !b->m || !b->m->rom) return 0;
    u32 p = b->pos + off;
    return (p < b->m->rom_size) ? b->m->rom[p] : 0;
}

static u16 plane_bits_literal(PlaneBits *b, s16 bits, u16 base, u32 d4)
{
    static const u16 k_mask[16] = { 0x0000, 0x0001, 0x0003, 0x0007, 0x000F,
                                    0x001F, 0x003F, 0x007F, 0x00FF, 0x01FF,
                                    0x03FF, 0x07FF, 0x0FFF, 0x1FFF, 0x3FFF,
                                    0x7FFF };
    u16 d3 = base;
    u32 d1;
    int d7;

    if (d4 & 0x8000u) {                  /* $31E8-$31F2: b1 bit1 -> $1000 */
        b->d6--;
        if ((b->d5 >> b->d6) & 1)
            d3 = (u16)(d3 | 0x1000);
    }
    if (d4 & 0x80000000u) {              /* $31F6-$3200: b1 bit0 -> $800 */
        b->d6--;
        if ((b->d5 >> b->d6) & 1)
            d3 = (u16)(d3 | 0x0800);
    }
    d1 = b->d5;
    d7 = b->d6 - bits;
    if (d7 < 0) {                        /* $320C: bits cruzam o limite da palavra */
        u8 byte = pb_rom8(b, 0);
        u8 rot;
        b->d6 = d7 + 16;
        d7 = -d7;
        d1 = (d1 << d7) & 0xFFFFu;
        rot = (u8)((byte << (d7 & 7)) | (byte >> ((8 - d7) & 7)));  /* $3218 */
        d1 |= rot & k_mask[d7 & 15];
        d1 &= k_mask[bits & 15];
        d1 = (d1 + d3) & 0xFFFFu;
        b->d5 = (u16)((pb_rom8(b, 0) << 8) | pb_rom8(b, 1));
        b->pos += 2;
        return (u16)d1;
    }
    if (d7 == 0) {                       /* $3234: beq $3248 -> d6 = 16 e
                                          * reloads the word without consuming */
        b->d6 = 16;
        d1 &= k_mask[bits & 15];
        d1 = (d1 + d3) & 0xFFFFu;
        b->d5 = (u16)((pb_rom8(b, 0) << 8) | pb_rom8(b, 1));
        b->pos += 2;
        return (u16)d1;
    }
    d1 = d1 >> d7;
    d1 &= k_mask[bits & 15];
    d1 = (d1 + d3) & 0xFFFFu;
    plane_bits_consume(b, bits);         /* $3244: bra $2F92 */
    return (u16)d1;
}

/* $3120 — RLE word decoder (names/attributes) to a buffer.
 * Header: byte = bits per literal; byte = flags (b1 bit0 -> bit31, bit1 ->
 * bit15 of d4); 2 words = deltas of a2/a4 (added to `base`). Then a bit
 * stream: 7 bits = [mode(3):count(4)]; modes 0/1 = sequence a2++,
 * 2/3 = constant a4, 4 = unique literal, 5 = incrementing literal,
 * 6 = decrementing literal, 7 = literal by repetition (count $F = end).
 * Returns the number of words produced (may exceed `dst_words`; excesses
 * are not written — on hardware they would go to RAM beyond the buffer). */
u32 ga_plane_words_decode(GaMachine *m, u32 *pos, u16 base, u8 *dst,
                          u32 dst_words)
{
    PlaneBits b;
    s16 bits;
    u16 a2, a4;
    u32 d4;
    u32 written = 0;
    u8 b1;

    b.m = m;
    b.pos = *pos;
    bits = (s16)(s8)ga_read8(m, b.pos++);     /* $3126: a5 = signed byte */
    b1 = ga_read8(m, b.pos++);
    /* $312C-$3136: ror.l #1 + ror.w #1 do byte b1 -> d4 */
    d4 = ((u32)(b1 & 1) << 31) | ((u32)((b1 >> 1) & 1) << 15) | (b1 >> 2);
    a2 = (u16)(base + ga_read16(m, b.pos)); /* $3138 */
    b.pos += 2;
    a4 = (u16)(base + ga_read16(m, b.pos)); /* $313C */
    b.pos += 2;
    b.d5 = ga_read16(m, b.pos);             /* $3140 */
    b.pos += 2;
    b.d6 = 16;

    for (;;) {
        u32 d1 = (u32)((b.d5 >> (b.d6 - 7)) & 0x7F);     /* $3148-$3152 */
        u32 mode = (d1 >> 4) & 7;
        u32 cnt, k;

        /* $3156-$3162: modo < 4 consome 6 bits (contagem = bits 4..1);
         * modo >= 4 consome 7 bits (contagem = bits 3..0). */
        if (mode < 4) {
            cnt = (d1 >> 1) & 0xF;
            plane_bits_consume(&b, 6);
        } else {
            cnt = d1 & 0xF;
            plane_bits_consume(&b, 7);
        }

        if (mode <= 1) {                 /* $3172: sequencia a2++ */
            for (k = 0; k <= cnt; k++) {
                if (written < dst_words) {
                    dst[written * 2] = (u8)(a2 >> 8);
                    dst[written * 2 + 1] = (u8)a2;
                }
                written++;
                a2 = (u16)(a2 + 1);
            }
        } else if (mode <= 3) {          /* $317C: constante a4 */
            for (k = 0; k <= cnt; k++) {
                if (written < dst_words) {
                    dst[written * 2] = (u8)(a4 >> 8);
                    dst[written * 2 + 1] = (u8)a4;
                }
                written++;
            }
        } else if (mode == 4) {          /* $3184: literal unico */
            u16 v = plane_bits_literal(&b, bits, base, d4);
            for (k = 0; k <= cnt; k++) {
                if (written < dst_words) {
                    dst[written * 2] = (u8)(v >> 8);
                    dst[written * 2 + 1] = (u8)v;
                }
                written++;
            }
        } else if (mode == 5) {          /* $3190: literal incrementando */
            u16 v = plane_bits_literal(&b, bits, base, d4);
            for (k = 0; k <= cnt; k++) {
                if (written < dst_words) {
                    dst[written * 2] = (u8)(v >> 8);
                    dst[written * 2 + 1] = (u8)v;
                }
                written++;
                v = (u16)(v + 1);
            }
        } else if (mode == 6) {          /* $319E: literal decrementando */
            u16 v = plane_bits_literal(&b, bits, base, d4);
            for (k = 0; k <= cnt; k++) {
                if (written < dst_words) {
                    dst[written * 2] = (u8)(v >> 8);
                    dst[written * 2 + 1] = (u8)v;
                }
                written++;
                v = (u16)(v - 1);
            }
        } else {                         /* $31AC: literal por repeticao */
            if (cnt == 0xF)              /* $31B0: beq $31CE (fim do fluxo) */
                break;
            for (k = 0; k <= cnt; k++) {
                u16 v = plane_bits_literal(&b, bits, base, d4);
                if (written < dst_words) {
                    dst[written * 2] = (u8)(v >> 8);
                    dst[written * 2 + 1] = (u8)v;
                }
                written++;
            }
        }
    }

    *pos = b.pos;
    return written;
}

/* $2BE6: copies `width` x `height` words from RAM (big-endian) to VRAM,
 * line by line (+$80 per line, like the $800000 command of the 68000). */
void ga_row_copy_words(GaMachine *m, u32 cmd, const u8 *ram_src, u32 width,
                       u32 height)
{
    u32 r, c;
    for (r = 0; r < height; r++) {
        ga_vdp_ctrl(m, (u16)(cmd >> 16));
        ga_vdp_ctrl(m, (u16)cmd);
        for (c = 0; c < width; c++) {
            const u8 *p = ram_src + (r * width + c) * 2;
            ga_vdp_data(m, (u16)((p[0] << 8) | p[1]));
        }
        cmd += 0x800000u;
    }
}

/* $2FF6: a color step — brings d0+1 colors closer to a1 (current, $C080..) from
 * a0 (target, $C000..) by 1 unit per channel ($2/$20/$200). */
static void ga_fade_color_step(GaMachine *m, u16 d0, u32 a0, u32 a1)
{
    u32 i;
    for (i = 0; i <= d0; i++, a0 += 2, a1 += 2) {      /* $3054..$3058 dbra d0 */
        u16 cur = ga_read16(m, a1);
        u16 tgt = ga_read16(m, a0);
        u16 cr, cg, cb;
        if (cur == tgt)                                 /* $2FF8 beq $3054 */
            continue;
        cr = cur & 0x000E;
        cg = cur & 0x00E0;
        cb = cur & 0x0E00;
        if (cr != (tgt & 0x000E))                       /* $3022..$302C */
            cr = (u16)((cr < (tgt & 0x000E)) ? cr + 2 : cr - 2);
        if (cg != (tgt & 0x00E0))                       /* $302E..$303A */
            cg = (u16)((cg < (tgt & 0x00E0)) ? cg + 0x20 : cg - 0x20);
        if (cb != (tgt & 0x0E00))                       /* $303E..$304A */
            cb = (u16)((cb < (tgt & 0x0E00)) ? cb + 0x200 : cb - 0x200);
        ga_write16(m, a1, (u16)(cr | cg | cb));         /* $3052 */
    }
}

/* $2FCA..$2FF4: fade core — 8 passes (d1 = 7..0); in each, ONE color step
 * ($2FD6 bsr $2FF6) followed by d2 VBlanks counted in $C11E ($2FE6 subq /
 * bne $2FDA returns to WAIT, not to the color step). The old port gave one
 * color step per VBlank: the fade moved twice the speed of the console. */
void ga_fade_core(GaMachine *m, u16 d0, u32 a0, u32 a1, u8 d2)
{
    int pass;
    for (pass = 7; pass >= 0; pass--) {                 /* $2FCC moveq #7,d1 */
        m->ram[0xC11E] = d2;                            /* $2FCE */
        ga_fade_color_step(m, d0, a0, a1);              /* $2FD6 bsr $2FF6 */
        do {
            m->ram[0xC17C] |= 0x01;                     /* $2FDA bset #0,$C17C */
            ga_wait_vblank_n(m, 1);                     /* $2FE0/$2FE2 bsr $CBE */
            m->ram[0xC11E]--;                           /* $2FE6 subq.b #1 */
        } while (m->ram[0xC11E] != 0);                  /* $2FEA bne $2FDA */
    }
}

/* $2FBE: fade of the 64 colors ($C080 -> $C000), d2 = 2. */
void ga_cram_lerp(GaMachine *m)
{
    ga_fade_core(m, 0x3F, 0xFFC000u, 0xFFC080u, 2);    /* $2FBE..$2FCA */
}

/* $3F08: attractor — releases a piece of the logo (type 1 object) every 4 frames,
 * until the 13th ($C25C == $D). Table $17028: art (+$A) and orbits (+$6A/+$6C). */
static void ga_title_attract_spawn(GaMachine *m)
{
    u32 a0, a1;
    u8 idx;

    if (m->ram[0xC25C] == 0x0D)          /* $3F08/$3F0E: beq -> rts */
        return;
    m->ram[0xC25E] = (u8)(m->ram[0xC25E] - 1);   /* $3F10: subq.b */
    if (!(m->ram[0xC25E] & 0x80))        /* $3F14: bcc -> rts */
        return;
    m->ram[0xC25E] = 4;                  /* $3F20 */

    idx = m->ram[0xC25C];                /* $3F28 */
    a0 = 0xFFD000u + (u32)idx * 0x80u;   /* $3F30: d0 ja estava x8 */
    a1 = 0x17028u + (u32)idx * 8u;       /* $3F2C/$3F2E */
    m->ram[a0 & 0xFFFF] = 1;             /* $3F34: tipo 1 */
    ga_write32(m, a0 + 0x0A, ga_read32(m, a1));      /* $3F38: (a1)+ */
    ga_write16(m, a0 + 0x6A, ga_read16(m, a1 + 4));  /* $3F3C: (a1)+ */
    ga_write16(m, a0 + 0x6C, ga_read16(m, a1 + 6));  /* $3F40: (a1)+ */
    ga_write16(m, a0 + 0x62, 0x0060);    /* $3F44 */
    ga_write16(m, a0 + 0x64, 0x0100);    /* $3F4A */
    ga_write16(m, a0 + 0x66, 0x00F0);    /* $3F50 */
    ga_write16(m, a0 + 0x68, 0x0180);    /* $3F56 */
    ga_write16(m, a0 + 0x08, 0x0162);    /* $3F5C */
    m->ram[0xC25C] = (u8)(idx + 1);      /* $3F62 */
    ga_object_orbit(m, a0, 0);           /* $3F68: jsr $B8F4 (d5 = 0) */
    ga_write16(m, a0 + 0x20,
               (u16)(ga_read16(m, a0 + 0x18) - 0x80));  /* $3F6E/$3F74 */
}

/* $3FD2: when the 13 pieces have landed ($C25D == $D), accelerates the scroll
 * ($C204 += $2000) until $8000. */
static void ga_title_scroll_accel(GaMachine *m)
{
    if (m->ram[0xC25D] != 0x0D)          /* $3FD2/$3FD8: bne -> rts */
        return;
    if (ga_read32(m, 0xFFC204) == 0x00008000)   /* $3FDA/$3FE2 */
        return;
    ga_write32(m, 0xFFC204, ga_read32(m, 0xFFC204) + 0x2000u);  /* $3FE4 */
}

/* $3F7C: menu animation — every 6 frames advances $C25F by 4 and remaps to
 * CRAM with the block pointed by table $15962 (+$C25F); when completing the
 * loop ($C25F == $14) releases the menu objects ($D680/$D700/$D780). */
static void ga_title_palette_step(GaMachine *m)
{
    u8 d0;
    u32 pos;

    if (m->ram[0xC25F] == 0x14)          /* $3F7C/$3F82: beq -> rts */
        return;
    m->ram[0xC260] = (u8)(m->ram[0xC260] - 1);   /* $3F84 */
    if (!(m->ram[0xC260] & 0x80))        /* $3F88: bcc -> rts */
        return;
    m->ram[0xC260] = 6;                  /* $3F8A */

    d0 = m->ram[0xC25F];                 /* $3F92 */
    m->ram[0xC25F] = (u8)(m->ram[0xC25F] + 4);   /* $3F96 */
    if (m->ram[0xC25F] == 0x14) {        /* $3F9A/$3FA0: bne -> pula */
        m->ram[0xD680] = 2;              /* $3FA2/$3FA6: objeto do menu */
        ga_write16(m, 0xFFD698, 0x00A8); /* $3FAA: +$18 = $A8 */
        ga_write16(m, 0xFFD69C, 0x0100); /* $3FB0: +$1C = $100 */
        m->ram[0xD700] = 3;              /* $3FB6 */
        m->ram[0xD780] = 4;              /* $3FBC */
    }
    pos = 0x15962u + d0;                 /* $3FC2/$3FC8 */
    pos = ga_read32(m, pos);             /* $3FCA: (a0) = ponteiro do bloco */
    ga_queue_cram(m, &pos);              /* $3FCC: jmp $2D6E */
}

/* $3EF0: horizontal scroll — $C210 += $C204 and $C21C = integer part & $1FF.
 * Used by the intro ($3ED4), by the menu ($3A20) and by the options ($3B4A). */
void ga_title_scroll(GaMachine *m)
{
    u32 d0 = ga_read32(m, 0xFFC210);     /* $3EF0 */
    d0 += ga_read32(m, 0xFFC204);        /* $3EF4 */
    ga_write32(m, 0xFFC210, d0);         /* $3EF8 */
    ga_write16(m, 0xFFC21C, (u16)((d0 >> 16) & 0x1FF));  /* $3EFC..$3F02 */
}

/* $3ED4: intro animation (sub-state 0): $3F08 + $3FD2 + $3F7C, the
 * vertical entry ($3EDE..$3EEE: $C20C-- and $C218 = -$C20C, only here — the menu
 * does NOT scroll down the screen) and falls into $3EF0. */
void ga_title_animate(GaMachine *m)
{
    ga_title_attract_spawn(m);           /* $3ED4: bsr $3F08 */
    ga_title_scroll_accel(m);            /* $3ED6: bsr $3FD2 */
    ga_title_palette_step(m);            /* $3EDA: bsr $3F7C */
    {
        u16 d0 = ga_read16(m, 0xFFC20C); /* $3EDE / $3EE2 beq $3EF0 */
        if (d0 != 0) {
            d0 = (u16)(d0 - 1);          /* $3EE4 */
            ga_write16(m, 0xFFC20C, d0); /* $3EE6 */
            ga_write16(m, 0xFFC218, (u16)(0u - d0));  /* $3EEA neg / $3EEC */
        }
    }
    ga_title_scroll(m);                  /* cai em $3EF0 */
}

/* $3DAA: first entry into mode 1 — builds the title screen: clears, scrolls up the
 * compressed art ($159A8/$16CFC/$7F852 via $2E60), decompresses the name blocks of
 * ($155C2/$15638 via $3120 -> plane A/B), configures the scroll and the
 * backdrop, loads the palette from $158E0 into $C000 ($2D8A) and performs the fade ($2FBE).
 */
void ga_title_init(GaMachine *m)
{
    static u8 nbuf[0x4000];              /* staging $FF2000 */
    u32 pos, used, i;

    ga_vblank_shadow_off(m);             /* $3DAA/$3DAE: bsr $2C84 */
    ga_vdp_clear_screen(m);              /* $3DB2: bsr $D40 */
    ga_write32(m, 0xFFC218, 0);          /* $3DB6: clr.l $C218 */
    ga_write32(m, 0xFFC21C, 0);          /* $3DBA: clr.l $C21C */
    for (i = 0; i < 16; i++)             /* $3DBE: $C1A0..$C1AF */
        m->ram[0xC1A0 + i] = 0;
    ga_write16(m, 0xFFC104, 0);          /* $3DCA */
    ga_write16(m, 0xFFC180, 0x0384);     /* $3DCE */
    ga_hscroll_shadow_full(m);           /* $3DD4: bsr $2CA2 (R12 = $00) */
    /* $3DD8/$3DDE/$3DE8: $159A8 (XOR) -> VRAM $0000 (art: 354 tiles).
     * The $2E60 writes the decoded longs; the output size is the number
     * of "tiles" of the header x 32 bytes (not the bytes consumed from the font). */
    pos = 0x159A8;
    ga_nemesis_ram_table(m, pos);   /* $2F1C: tabela em $C900 */
    if (ga_nemesis_decode(m->rom + pos, m->rom_size - pos, nbuf, sizeof nbuf,
                          &used) == 0) {
        u32 out = (u32)(((m->rom[pos] << 8) | m->rom[pos + 1]) & 0x7FFF) * 32u;
        ga_vdp_ctrl(m, 0x4000);
        ga_vdp_ctrl(m, 0x0000);
        for (i = 0; i < out; i += 2)
            ga_vdp_data(m, (u16)((nbuf[i] << 8) | nbuf[i + 1]));
    }
    /* $3DEE/$3DF4: $16CFC continua na VRAM (auto-incremento) */
    pos = 0x16CFC;
    ga_nemesis_ram_table(m, pos);   /* $2F1C: tabela em $C900 */
    if (ga_nemesis_decode(m->rom + pos, m->rom_size - pos, nbuf, sizeof nbuf,
                          &used) == 0) {
        u32 out = (u32)(((m->rom[pos] << 8) | m->rom[pos + 1]) & 0x7FFF) * 32u;
        for (i = 0; i < out; i += 2)
            ga_vdp_data(m, (u16)((nbuf[i] << 8) | nbuf[i + 1]));
    }
    /* $3DFA/$3E00/$3E0A: $7F852 -> VRAM $6000 */
    pos = 0x7F852;
    ga_nemesis_ram_table(m, pos);   /* $2F1C: tabela em $C900 */
    if (ga_nemesis_decode(m->rom + pos, m->rom_size - pos, nbuf, sizeof nbuf,
                          &used) == 0) {
        u32 out = (u32)(((m->rom[pos] << 8) | m->rom[pos + 1]) & 0x7FFF) * 32u;
        ga_vdp_ctrl(m, 0x6000);
        ga_vdp_ctrl(m, 0x0001);
        for (i = 0; i < out; i += 2)
            ga_vdp_data(m, (u16)((nbuf[i] << 8) | nbuf[i + 1]));
    }

    /* $3E10/$3E20: $155C2 (RLE de nomes, base $A000) -> staging */
    pos = 0x155C2;
    ga_plane_words_decode(m, &pos, 0xA000, &m->ram[0x2000], 0x1000);   /* a1 = $FF2000 as in ROM */
    /* $3E24/$3E34: $2BE6 — 26 x 20 palavras em VRAM $C086 (plano A) */
    ga_row_copy_words(m, 0x40860003u, &m->ram[0x2000], 26, 20);

    /* $3E3A/$3E4A: $15638 (RLE de nomes, base $4000) -> staging */
    pos = 0x15638;
    ga_plane_words_decode(m, &pos, 0x4000, &m->ram[0x2000], 0x1000);   /* a1 = $FF2000 as in ROM */
    /* $3E54/$3E5E: 32 x 32 em VRAM $E000 (plano B) */
    ga_row_copy_words(m, 0x60000003u, &m->ram[0x2000], 32, 32);
    /* $3E68/$3E72: 32 x 32 em VRAM $F000 */
    ga_row_copy_words(m, 0x70000003u, &m->ram[0x2000], 32, 32);

    ga_write16(m, 0xFFC25C, 0);          /* $3E76 */
    ga_write16(m, 0xFFC25E, 0);          /* $3E7C */
    ga_write16(m, 0xFFC20C, 0x0070);     /* $3E82/$3E86 */
    ga_write16(m, 0xFFC218, (u16)-0x70); /* $3E8A/$3E8C */
    ga_write16(m, 0xFFC204, 0xFFFA);     /* $3E90 */
    ga_write8(m, 0xFFC25F, 0x14);        /* $3E96 */
    ga_joypad_read(m);                   /* $3E9E: jsr $3282 */
    ga_vdp_ctrl(m, 0x8720);              /* $3EA4: R7 = $20 (backdrop) */
    ga_vblank_shadow_on(m);              /* $3EB0: bsr $2C7C */
    pos = 0x158E0;                       /* $3EB4/$3EBA: $2D8A ($158E0) */
    ga_queue_ram(m, &pos);
    m->ram[0xC12C] = 0x89;               /* $3EBE/$3EC0: d7 = $89 -> $C12C */
    ga_stage_sound_cmd(m, 0x89);         /* $3EC4: jsr $345E (music) */
    ga_vblank_mode1_scrolls(m);          /* $3ECA: bsr $3FEE */
    ga_cram_lerp(m);                     /* $3ECE: jmp $2FBE */
}

/* ------------------------------------------------------------------ */
/* Mode 1 — title/menu ($3824). Submachine at $C1A0 (& $3C):
 *   0 = $3854 waits (button -> $38A4; timeout -> $3894 = demo);
 *   1 = $38A4 builds the title (art/objects) and moves to 2 ($C1A0 = 8);
 *   2 = $39E6 menu: up/down modify $C1A1 (0..3), button confirms —
 *       ARCADE/BEGINNER/THE DUEL request mode 2 ($C170 = 8) with fade;
 *       OPTIONS -> sub-state 3 ($3A98);
 *   3 = $3A98 options (LIFE METER / CONTROL / SOUND TEST / EXIT);
 *   4 = $3BF0 sound test. */
void ga_mode_title(GaMachine *m)
{
    u16 sub;
    u8 buttons;

    u8 was = m->ram[0xC172];
    m->ram[0xC172] = (u8)(was | 0x80);      /* $3824: bset #7,$C172 */
    if (!(was & 0x80)) {                    /* $382A: beq.w $3DAA — EVERY entry into
                                             * the mode (bit 7 cleared by $B90) builds the
                                             * screen; the old flag only worked the 1st time */
        m->title_first = 1;                 /* (just for logging tests) */
        ga_title_init(m);                   /* $3DAA (termina em rts via $2FBE) */
        return;
    }
    sub = (u16)(m->ram[0xC1A0] & 0x3C);
    buttons = m->ram[0xC177];

    switch (sub) {
    case 0x00:                              /* $3854: espera */
        ga_write16(m, 0xFFC180,
                   (u16)(ga_read16(m, 0xFFC180) - 1));  /* $3854: subq.w */
        if (ga_read16(m, 0xFFC180) == 0) {  /* $3858: beq $3894 (timeout) */
            ga_stage_sound_cmd(m, 0xE0);          /* $3894: music $E0 */
            ga_write16(m, 0xFFC170, 0x0010);/* $389A: modo 4 (demo) */
            ga_fade_to_black(m);            /* $38A0 jmp $3068 */
            break;
        }
        if (m->ram[0xC177] & 0xF0) {        /* $385A-$3862: P1 button */
            m->ram[0xC1A0] = 4;             /* $3878 */
            ga_write16(m, 0xFFC104, 0x0002);/* $387E: $C104=0, $C105=2 */
            break;
        }
        if (m->ram[0xC179] & 0xF0) {        /* $3864-$386C: P2 button */
            m->ram[0xC1A0] = 0x44;          /* $3886 */
            ga_write16(m, 0xFFC104, 0x0013);/* $388C: $C104=0, $C105=$13 */
            break;
        }
        ga_title_animate(m);                /* $386E: bsr $3ED4 */
        ga_objects_run(m);                  /* $3872: jmp $B638 */
        break;

    case 0x04:                              /* $38A4: builds the title */
        ga_objects_clear(m);                /* $38A4: jsr $B43C */
        ga_vdp_fill(m, 0x40000003, 0x2000, 0);   /* $38AA: bsr $2B42 */
        ga_write16(m, 0xFFC218, 0);
        ga_write16(m, 0xFFC21A, 0);
        /* $38B6: 10 objects in $D000 from tables $17048/$17090 */
        {
            u32 a1 = 0x17048, a2 = 0x17090, a0 = 0xFFD000;
            int k;
            for (k = 0; k < 10; k++) {
                ga_write16(m, a0 + 0x00, 0x0108);
                ga_write32(m, a0 + 0x0A, ga_read32(m, a1));
                ga_write16(m, a0 + 0x1C, ga_read16(m, a2));
                ga_write16(m, a0 + 0x18, 0x00C0);
                ga_write16(m, a0 + 0x20, 0x0040);        /* $C0 - $80 */
                ga_write16(m, a0 + 0x08, 0x0162);
                a1 += 8;
                a2 += 2;
                a0 += 0x80;
            }
        }
        ga_objects_run(m);                  /* $38F6: jsr $B638 */
        ga_title_patch(m);                  /* $38FC: bsr $2080 */
        {
            u8 hi = 0x03, lo = 0x84;        /* $C180 = $384 (word big-endian) */
            m->ram[0xC180] = hi;
            m->ram[0xC181] = lo;
        }
        /* $3906: Nemesis $174D4 -> VRAM $AC20 (comando $6C200002) */
        {
            static u8 nbuf[0x4000];
            u32 used = 0;
            ga_nemesis_ram_table(m, 0x174D4);   /* $2F1C: tabela em $C900 */
            if (ga_nemesis_decode(m->rom + 0x174D4, m->rom_size - 0x174D4,
                                  nbuf, sizeof nbuf, &used) == 0) {
                u32 tiles = (u32)(((m->rom[0x174D4] << 8) | m->rom[0x174D5]) & 0x7FFF);
                ga_vdp_load_words(m, 0x6C200002u, nbuf, tiles * 16u);
            }
        }
        ga_write32(m, 0xFFC204, 0x00008000);     /* $391C */
        {
            u32 pos = 0x1599E;                   /* $3924: fila de CRAM ($2D6E) */
            ga_queue_cram(m, &pos);
        }
        m->ram[0xC1A0] = 8;                 /* $392E: passes to sub-state 2 */
        ga_write16(m, 0xFFC110, 0x0300);    /* $3934 */
        ga_write32(m, 0xFFD53C, 0x00039238);    /* $393A */
        ga_write32(m, 0xFFD538, 0xFFFFC1A1);    /* $3942 */
        m->ram[0xD500] = 5;                     /* $394A */
        ga_write16(m, 0xFFD51C, 0x00D0);        /* $3950 */
        {
            u32 p;
            u8 d0;
            p = 0x3932C; ga_emit_commands(m, &p);   /* $3956 */
            p = 0x392D0; ga_emit_commands(m, &p);   /* $3960 */
            p = 0x392A8; ga_emit_commands(m, &p);   /* $396A */
            if (!(m->ram[0xC105] & 0x01)) {         /* $3974 */
                p = 0x3927C; ga_emit_commands(m, &p);       /* $397C */
                d0 = 3;                                     /* $3986 */
                if (m->ram[0xFE00] & 0x80) d0 = 4;          /* $3988/$3990 */
            } else {
                p = 0x3928A; ga_emit_commands(m, &p);       /* $3994 */
                d0 = 4;                                     /* $399E */
                if (m->ram[0xFE00] & 0x80) d0 = 6;          /* $39A0/$39A8 */
            }
            m->ram[0xFE34] = d0;                            /* $39AA */
            /* $39AE: "CREDITS" ($392A0, base $C110) in VRAM $CCA8 and the
             * number of credits = $C110 + $FE34 + 1 (the 0 before clears the
             * digit cell). */
            ga_vdp_ctrl(m, 0x4CA8);
            ga_vdp_ctrl(m, 0x0003);
            {
                u32 q = 0x392A0;
                u16 base = ga_read16(m, 0xFFC110);
                for (;;) {
                    u8 b = m->rom[q++];
                    if (b == 0xFF)
                        break;
                    ga_vdp_data(m, (u16)(base + b));
                }
            }
            ga_vdp_data(m, 0);                              /* $39CE/$39D0 */
            ga_vdp_data(m, (u16)(ga_read16(m, 0xFFC110) + d0 + 1));  /* $39D6-$39DE */
        }
        break;

    case 0x08:                              /* $39E6: menu */
        if (buttons & 0xF0) {               /* $39EE/$3A2A: button -> confirms */
            u8 sel = (u8)(m->ram[0xC1A1] & 3);
            switch (sel) {
            case 0:                         /* ARCADE -> $3A60 */
                m->ram[0xFE34] = (u8)(m->ram[0xFE34] -
                                      ((m->ram[0xC105] & 0x01) ? 2 : 1));
                goto menu_start;            /* $3A70 */
            case 1:                         /* BEGINNER -> $3A5A */
                m->ram[0xC104] |= 0x04;     /* $3A5A bset #2,$C104 */
                m->ram[0xFE34] = (u8)(m->ram[0xFE34] -
                                      ((m->ram[0xC105] & 0x01) ? 2 : 1));
                goto menu_start;
            case 2:                         /* THE DUEL -> $3A4E */
                ga_write16(m, 0xFFFE2A, 0); /* $3A4E */
                m->ram[0xC104] |= 0x02;     /* $3A52 bset #1,$C104 */
            menu_start:                     /* $3A70 */
                ga_stage_sound_cmd(m, 0xE0);      /* $3A70: music $E0 */
                m->ram[0xC1BA] = 0;         /* $3A76 */
                ga_write32(m, 0xFFFE74, 0); /* $3A7A */
                ga_write32(m, 0xFFFE78, 0); /* $3A7E */
                ga_write32(m, 0xFFFE6C, 0); /* $3A82 */
                ga_write16(m, 0xFFC19C, 0); /* $3A86 */
                ga_write16(m, 0xFFFE2C, 0); /* $3A8A */
                ga_write16(m, 0xFFC170, 0x0008);   /* $3A8E: modo 2 */
                ga_fade_to_black(m);        /* $3A94 jmp $3068 */
                break;
            default:                        /* OPTIONS -> $3A46 */
                m->ram[0xC1A0] = 0x0C;      /* $3A46 */
                break;
            }
            break;
        }
        {
            s8 d1 = -1;                     /* $39F8: bit0 = cima */
            u8 sel = m->ram[0xC1A1];
            if (!(buttons & 0x01)) {
                d1 = 1;
                if (!(buttons & 0x02)) d1 = 0;   /* $3A02: bit1 = baixo */
            }
            sel = (u8)((sel + d1) & 3);
            m->ram[0xC1A1] = sel;
        }
        ga_write16(m, 0xFFC180, (u16)(ga_read16(m, 0xFFC180) - 1));  /* $3A14 */
        if (ga_read16(m, 0xFFC180) == 0) {  /* $3A18: beq $3894 */
            ga_stage_sound_cmd(m, 0xE0);
            ga_write16(m, 0xFFC170, 0x0010);
            ga_fade_to_black(m);
            break;
        }
        ga_title_blink(m);                  /* $3A1C: bsr $3D54 */
        ga_title_scroll(m);                 /* $3A20: bsr $3EF0 */
        ga_objects_run(m);                  /* $3A24: jmp $B638 */
        break;

    case 0x0C:                              /* $3A98: options screen */
        {
            u8 was = m->ram[0xC1A0];
            m->ram[0xC1A0] = (u8)(was | 0x80);   /* $3A98 bset #7 */
            if (!(was & 0x80)) {                 /* init */
                ga_objects_clear(m);             /* $3AA0 */
                ga_write16(m, 0xFFC21A, 0x0100); /* $3AA6 */
                ga_write16(m, 0xFFC218, 0);      /* $3AAC */
                ga_write32(m, 0xFFD53C, 0x00039242);   /* $3AB0 */
                ga_write32(m, 0xFFD538, 0xFFFFC1A2);   /* $3AB8 */
                m->ram[0xD500] = 5;              /* $3AC0 */
                ga_write16(m, 0xFFD51C, 0x00B0); /* $3AC6 */
                ga_options_control(m);           /* $3ACC bsr $3BA4 */
            }
            buttons = m->ram[0xC177];
            if (buttons & 0xF0) {                /* $3AD8 bne $3B54 */
                u8 sel = m->ram[0xC1A2];
                if (sel == 2) {                  /* SOUND TEST */
                    m->ram[0xC1A0] = 0x10;       /* $3B68 */
                    break;
                }
                if (sel == 3) {                  /* EXIT */
                    m->ram[0xC1A0] = 4;          /* $3B60: returns to title */
                    break;
                }
                /* options 0/1: falls into direction handling ($3ADA) */
            }
            {
                s8 d0 = -1;                      /* $3ADA: bit0 = cima */
                if (!(buttons & 0x01)) {
                    d0 = 1;
                    if (!(buttons & 0x02)) d0 = 0;   /* bit1 = baixo */
                }
                if (d0) {
                    m->ram[0xC1A2] =
                        (u8)((m->ram[0xC1A2] + d0) & 3);   /* $3AEE/$3AF2 */
                }
            }
            /* $3AF8: pea $3B4A; despacho por $C1A2 */
            switch (m->ram[0xC1A2]) {
            case 0:                              /* $3B10: LIFE METER */
                if (!(buttons & 0x03)) {
                    u8 d0 = m->ram[0xFE35];
                    if (buttons & 0x04) {                    /* $3B20: esquerda */
                        d0--;
                        if (d0 & 0x80) d0 = 2;               /* $3B28/$3B2C */
                    } else if (buttons & 0x08) {             /* $3B2E: direita */
                        d0++;
                        if (d0 == 3) d0 = 0;                 /* $3B38-$3B3E */
                    }
                    m->ram[0xFE35] = d0;                     /* $3B40 */
                    ga_title_patch(m);                       /* $3B44 bsr $2080 */
                }
                break;
            case 1:                              /* $3B70: CONTROL */
                if (!(buttons & 0x03)) {
                    u8 d1 = m->ram[0xFE36];
                    if (buttons & 0x04) {                    /* $3B80: esquerda */
                        d1--;
                        if (d1 & 0x80) d1 = 5;               /* $3B88/$3B8C */
                    } else if (buttons & 0x08) {             /* $3B8E: direita */
                        d1++;
                        if (d1 >= 6) d1 = 0;                 /* $3B96-$3B9E */
                    }
                    m->ram[0xFE36] = d1;                     /* $3BA0 */
                    ga_options_control(m);                   /* $3BA4 */
                }
                break;
            default:
                break;
            }
            ga_title_scroll(m);                  /* $3B4A: bsr $3EF0 */
            ga_objects_run(m);                   /* $3B4E: jmp $B638 */
        }
        break;

    case 0x10:                              /* $3BF0: sound test */
        {
            u8 was = m->ram[0xC1A0];
            m->ram[0xC1A0] = (u8)(was | 0x80);   /* $3BF0 bset #7 */
            if (!(was & 0x80)) {                 /* init */
                ga_objects_clear(m);             /* $3BF8 */
                ga_write16(m, 0xFFC218, 0x0100); /* $3BFE */
                m->ram[0xC12C] = 0;              /* $3C04 */
                ga_sound_reset(m);               /* $3C08 bsr $3332 */
                m->ram[0xC1A3] = 0;              /* $3C0C */
                m->ram[0xC1A4] = 0;              /* $3C10 */
                ga_write32(m, 0xFFD53C, 0x0003924A);   /* $3C14 */
                ga_write32(m, 0xFFD538, 0xFFFFC1A3);   /* $3C1C */
                m->ram[0xD500] = 5;              /* $3C24 */
                ga_write16(m, 0xFFD51C, 0x00B0); /* $3C2A */
                ga_soundtest_display(m);         /* $3C30 bsr $3D1E */
            }
            buttons = m->ram[0xC177];
            if (m->ram[0xC1A3] == 0x0E) {        /* $3C3A: item "SFX" */
                if (buttons & 0xF0) {            /* $3CEA: bne $3CDA */
                    ga_sound_cmd6(m, (u8)(0x90 + m->ram[0xC1A4]));  /* $3CDA */
                } else {
                    u8 d0 = m->ram[0xC1A4];      /* $3CF4-$3D1A */
                    if (buttons & 0x04) {        /* esquerda */
                        d0--;
                        if (d0 & 0x80) d0 = 0x22;     /* $3D06 */
                    } else if (buttons & 0x08) { /* direita */
                        d0++;
                        if (d0 >= 0x23) d0 = 0;       /* $3D12-$3D18 */
                    }
                    m->ram[0xC1A4] = d0;
                    ga_soundtest_display(m);     /* $3D1E */
                }
                /* $3C4E: cima/baixo mexem em $C1A3 (0..$11) */
                {
                    u8 d0 = m->ram[0xC1A3];
                    if (buttons & 0x01) {
                        if (d0 == 0) d0 = 0x11;
                        else d0--;
                    } else if (buttons & 0x02) {
                        d0++;
                        if (d0 >= 0x12) d0 = 0;
                    }
                    m->ram[0xC1A3] = d0;
                }
            } else if (buttons & 0xF0) {         /* $3C4C bne $3C7A */
                u8 d0 = m->ram[0xC1A3];
                if (d0 == 0x0D) {                /* $3C80/$3CA6: music $E0 */
                    ga_stage_sound_cmd(m, 0xE0);
                } else if (d0 < 0x0E) {          /* $3C86/$3CCA: faixa d0 */
                    ga_stage_sound_cmd(m, m->rom[0x3926E + d0]);
                } else if (d0 == 0x0F) {         /* $3CAC: driver $1E0E8 */
                    ga_sound_load_driver(m, 0x1E0E8u, 0x1F);   /* $3CAC/$3CAE */
                } else if (d0 == 0x10) {         /* $3CB4: driver $1EAB8 */
                    ga_sound_load_driver(m, 0x1EAB8u, 0x20);   /* $3CB4/$3CB6 */
                } else {                         /* $3C9C: EXIT -> options */
                    ga_stage_sound_cmd(m, 0x89);
                    m->ram[0xC1A0] = 0x0C;       /* $3A46 */
                    break;
                }
            } else {
                u8 d0 = m->ram[0xC1A3];          /* $3C4E-$3C74 */
                if (buttons & 0x01) {
                    if (d0 == 0) d0 = 0x11;      /* $3C5C/$3C60 */
                    else d0--;
                } else if (buttons & 0x02) {
                    d0++;
                    if (d0 >= 0x12) d0 = 0;      /* $3C6C-$3C72 */
                }
                m->ram[0xC1A3] = d0;
            }
            ga_title_scroll(m);                  /* $3B4A: bsr $3EF0 */
            ga_objects_run(m);                   /* $3B4E: jmp $B638 */
        }
        break;

    default:
        ga_objects_run(m);
        break;
    }
    ga_wait_vblank(m);                      /* $383C: bra $CBC */
}
