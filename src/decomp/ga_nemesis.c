/* ga_nemesis.c — decodificador Nemesis em C.
 *
 * Transliteração direta de tools/mdnemesis.py (que por sua vez translitera
 * $2E60/$2E72/$2E7C/$2F1C/$2F7E/$2F92). O teste em test_boot.c confere o
 * resultado e o tamanho da fonte consumida contra valores obtidos da versão
 * Python para três streams da ROM.
 */
#include "ga_nemesis.h"

int ga_nemesis_decode(const u8 *src, u32 src_len, u8 *dst, u32 dst_len,
                      u32 *consumed) {
    u8  code_bits[256], code_val[256], code_run[256];
    u32 pos = 0, out_len, prev = 0, acc = 0;
    u32 tiles, i, nibbles_done = 0, out_bytes = 0;
    u16 header, buf;
    int xor_mode, avail;
    u8 value_nibble = 0;

    if (src_len < 4 || dst == 0)
        return -1;

    header = (u16)((src[0] << 8) | src[1]);
    pos = 2;
    xor_mode = (header & 0x8000) != 0;
    tiles = (u32)(header & 0x7FFF);
    if (tiles == 0)
        return -3;
    out_len = tiles * 32;
    if (out_len > dst_len)
        return -4;

    /* $2F1C: tabela de códigos (descritores até $FF, expandidos por prefixo) */
    for (i = 0; i < 256; i++) {
        code_bits[i] = 0;
        code_val[i] = 0;
        code_run[i] = 0;
    }
    for (;;) {
        u8 b, prefix;
        u32 cb, run, idx, span, k;

        if (pos >= src_len) return -2;
        b = src[pos++];
        if (b == 0xFF) break;
        if (b & 0x80) {
            value_nibble = (u8)(b & 0x0F);
            continue;
        }
        cb = b & 0x0F;
        run = ((b >> 4) & 7) + 1;
        if (pos >= src_len) return -2;
        prefix = src[pos++];
        /* $2F4C/$2F56: cb = 0..8 (8 = entrada unica). O 68000 escreve tambem
         * fora da tabela de 256 entradas (prefixo deslocado); essas escritas
         * caem em RAM de rascunho e nunca sao lidas — aqui sao ignoradas. */
        if (cb > 8)
            return -3;
        idx = (u32)prefix << (8 - cb);
        span = 1u << (8 - cb);
        for (k = 0; k < span; k++) {
            u32 i = idx + k;
            if (i >= 256)
                continue;
            code_bits[i] = (u8)cb;
            code_val[i] = value_nibble;
            code_run[i] = (u8)run;
        }
    }

    /* $2F7E/$2F92: buffer de bits MSB-first (d5 = palavra, d6 = bits livres) */
    if (pos + 2 > src_len) return -2;
    buf = (u16)((src[pos] << 8) | src[pos + 1]);
    pos += 2;
    avail = 16;

    while (nibbles_done < tiles * 64) {
        u32 p8 = (u32)((buf >> (avail - 8)) & 0xFF);
        u32 run, k;
        u8 nib;

        if ((p8 >> 2) == 0x3F) {                      /* literal: 6 + 3 + 4 bits */
            u32 v7;
            avail -= 6;
            if (avail < 9) {
                if (pos >= src_len) return -2;
                avail += 8;
                buf = (u16)((buf << 8) | src[pos++]);
            }
            v7 = (u32)((buf >> (avail - 7)) & 0x7F);
            run = ((v7 >> 4) & 7) + 1;
            nib = (u8)(v7 & 0x0F);
            avail -= 7;
            if (avail < 9) {
                if (pos >= src_len) return -2;
                avail += 8;
                buf = (u16)((buf << 8) | src[pos++]);
            }
        } else {
            u32 cb = code_bits[p8];
            if (cb == 0)
                return -3;
            run = code_run[p8];
            nib = code_val[p8];
            avail -= (int)cb;
            if (avail < 9) {
                if (pos >= src_len) return -2;
                avail += 8;
                buf = (u16)((buf << 8) | src[pos++]);
            }
        }

        if (run > tiles * 64 - nibbles_done)
            run = tiles * 64 - nibbles_done;   /* $2EEC: para de escrever em a5 = 0 */
        for (k = 0; k < run; k++) {
            acc = ((acc << 4) | nib) & 0xFFFFFFFFu;
            nibbles_done++;
            if ((nibbles_done & 7) == 0) {             /* 8 nibbles = 1 long */
                u32 val = xor_mode ? (acc ^ prev) : acc;
                prev = val;
                dst[out_bytes++] = (u8)(val >> 24);
                dst[out_bytes++] = (u8)(val >> 16);
                dst[out_bytes++] = (u8)(val >> 8);
                dst[out_bytes++] = (u8)val;
            }
        }
    }

    if (consumed)
        *consumed = pos;
    return 0;
}

/* $2E7C/$2F1C: a tabela de códigos que a ROM monta na RAM ($C900, a1) antes de
 * decodificar. O decodificador em C acima usa vetores locais; esta função só
 * reproduz as ESCRITAS da ROM, para a RAM ficar idêntica à do console (o
 * oráculo de tela compara a RAM inteira). Aritmética de 16 bits e índice com
 * sinal como no 68000 (`move.w d7,(a1,d0.w)`). */
void ga_nemesis_ram_table(GaMachine *m, u32 pos) {
    u32 a0 = pos + 2;                              /* $2E80: pula o cabeçalho */
    u16 d0 = 0, d1, d5, d7 = 0;

    d0 = (u16)((d0 & 0xFF00) | ga_read8(m, a0++));  /* $2F1C move.b (a0)+,d0 */
    for (;;) {
        if ((d0 & 0xFF) == 0xFF)                   /* $2F1E: fim da tabela */
            return;
        d7 = d0;                                   /* $2F26 */
        for (;;) {
            d0 = (u16)((d0 & 0xFF00) | ga_read8(m, a0++));   /* $2F28 */
            if ((d0 & 0xFF) >= 0x80)               /* $2F2A bcc $2F1E */
                break;
            d1 = (u16)(d0 & 0x70);                 /* $2F30/$2F36 */
            d7 = (u16)((d7 & 0x0F) | d1);          /* $2F32/$2F3A */
            d0 &= 0x0F;                            /* $2F3C */
            d7 |= (u16)(d0 << 8);                  /* $2F40..$2F44 */
            d1 = (u16)(8 - d0);                    /* $2F46/$2F48 */
            if (d1 == 0) {                         /* $2F4C: código de 8 bits */
                d0 = (u16)((d0 & 0xFF00) | ga_read8(m, a0++));
                d0 = (u16)(d0 + d0);
                ga_write16(m, 0xFFC900u + (u32)(s32)(s16)d0, d7);
                continue;
            }
            d0 = (u16)((d0 & 0xFF00) | ga_read8(m, a0++));   /* $2F56 */
            d0 = (u16)(d0 << (d1 & 63));
            d0 = (u16)(d0 + d0);
            d5 = (u16)((1u << (d1 & 63)) - 1);     /* $2F5C..$2F60 */
            for (;;) {                             /* $2F62: dbra d5 */
                ga_write16(m, 0xFFC900u + (u32)(s32)(s16)d0, d7);
                d0 = (u16)(d0 + 2);
                if (d5-- == 0) break;
            }
        }
    }
}
