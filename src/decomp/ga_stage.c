/* ga_stage.c — Stage 1: carregador de cenas ($13DA), RLE de mapa ($104E),
 * upload do plano B ($FC8) e o modo 3 ($1116).
 *
 * Endereços da ROM (`rom/Golden_Axe.bin`, CRC32 9A995D1A):
 *
 *   $104E  RLE de mapa (1 byte por célula) para $FF4000/$FF5000
 *   $FC8   converte o mapa ($FF4000) em tabela de nomes ($FF0000) com a
 *          tabela de blocos $C214 e sobe 0x1000 words para o plano B ($E000)
 *   $F24/$F04  calculam os cursores de origem/destino a partir da câmera
 *   $F3A   copia um bloco 2x2 de células (8 bytes) de $C214+code*8
 *   $2ABA  rotina em RAM ($F410): DMA de `words` palavras da RAM para o VDP
 *   $129A  init do modo 3 (limpa tela/objetos/buffers)
 *   $13DA  carregador de cena: paletas ($2D8A), Nemesis ($2E60), RLE e campos
 *   $12E0  spawn dos jogadores (chamado pelo init com d1 = $68)
 *   $345E  comando de música para o driver Z80 (byte em $C126/$A01C05)
 *   $F56   VBlank do stage: hscroll/VSRAM + upload de meia linha do plano B
 *   $13CC  VBlank do modo 3: $F56 + $1DFE (HUD)
 *   $1116  modo 3: init na 1ª entrada; depois pausa + quadro de jogo
 *
 * O RLE de mapa foi validado byte a byte contra `tools/gamap.py` e contra a
 * captura do gadump (`ga_st1full`): mapa $FF4000 (4K) crc32 37F7DFF4,
 * colisão $FF5000 (4K) crc32 A0512045, plano $FF0000 (8K) crc32 F1C53AA4
 * (cena 10; a cena 0 usa outros cursores de câmera, ver o teste).
 */
#include "ga_boot.h"
#include "ga_nemesis.h"

/* ------------------------------------------------------------------ */
/* $104E — RLE de mapa                                                 */
/* ------------------------------------------------------------------ */

/* Estado do decodificador (equivale a a2/a1/d3/d5/d6 da ROM). */
typedef struct RleMap {
    GaMachine *m;
    u32 a2;          /* fonte (ROM)                                        */
    u32 a1;          /* destino (RAM $FF4000/$FF5000)                      */
    s32 d3;          /* células restantes na linha (persiste)              */
    u32 d5;          /* largura-1                                          */
    u32 d6;          /* 128 - largura (padding de fim de linha)            */
    u16 width;
    int depth;
} RleMap;

/* Escreve uma célula e, ao fechar a linha, escreve o padding de zeros (a ROM
 * apenas avança a1 em 128-largura; como $129A zera o buffer, o resultado é o
 * mesmo — escrever aqui deixa a função autossuficiente). */
static void rle_put(RleMap *r, u8 v) {
    ga_write8(r->m, r->a1++, v);
    if (r->d3 == 0) {
        u32 k;
        r->d3 = (s32)r->d5;
        for (k = 0; k < r->d6; k++)
            ga_write8(r->m, r->a1++, 0);
    } else {
        r->d3--;
    }
}

/* $106A — um código de controle (d4 = byte - 1). */
static void rle_op(RleMap *r, s32 d4) {
    if (r->depth > 8) {                  /* proteção contra dado corrompido */
        r->a2 = 0xFFFFFFFFu;
        return;
    }
    if (!(d4 & 0x80)) {                  /* MODO A: cópia do byte atual */
        for (;;) {
            rle_put(r, ga_read8(r->m, r->a2));
            if (--d4 < 0)
                break;
        }
        r->a2++;
        return;
    }
    d4 &= ~0x80;
    if (!(d4 & 0x40)) {                  /* MODO B: run aninhada */
        s32 d2 = d4;
        for (;;) {
            u8 k = ga_read8(r->m, r->a2++);
            r->depth++;
            rle_op(r, (s32)k - 1);
            r->depth--;
            r->a2 -= 2;
            if (--d2 < 0)
                break;
        }
        r->a2 += 2;
        return;
    }
    d4 &= ~0x40;
    if (!(d4 & 0x20)) {                  /* MODO C: literais */
        for (;;) {
            rle_put(r, ga_read8(r->m, r->a2++));
            if (--d4 < 0)
                break;
        }
        return;
    }
    d4 &= ~0x20;                         /* MODO D: run incremental */
    {
        u8 val = ga_read8(r->m, r->a2++);
        for (;;) {
            rle_put(r, val);
            val++;
            if (--d4 < 0)
                break;
        }
    }
}

/* $104E — decodifica o mapa em `src` (ROM) para `dst` (RAM, 128 colunas por
 * linha, `width` células úteis + padding). Devolve o offset final da fonte. */
u32 ga_rle_map(GaMachine *m, u32 src, u32 dst, u16 width) {
    RleMap r;
    r.m = m;
    r.a2 = src;
    r.a1 = dst;
    r.width = width;
    r.d5 = (u32)(width - 1);
    r.d6 = 0x80u - width;
    r.d3 = (s32)(width - 1);
    r.depth = 0;

    for (;;) {
        s32 ctrl = (s32)ga_read8(m, r.a2++);
        if (ctrl == 0)
            break;
        rle_op(&r, ctrl - 1);
        if (r.a2 == 0xFFFFFFFFu)
            break;
    }
    return r.a2;
}

/* ------------------------------------------------------------------ */
/* $F410 ($2ABA) — DMA de palavras da RAM para o VDP                   */
/* ------------------------------------------------------------------ */

/* $2ABA (cópia em $F400): programa R13/R14 (comprimento), R16/R17/R23
 * (fonte) e dispara a transferência com o comando `cmd`. Aqui a cópia é
 * síncrona (o estado final da VRAM é o mesmo) via ga_vdp_dma_burst. O
 * endereço da fonte é o do 68k (RAM $FF0000 = word $7F8000). */
static void ga_stage_dma_ram(GaMachine *m, u32 cmd, u32 src, u16 words) {
    ga_dma_f410(m, cmd, src, words);
}

/* ------------------------------------------------------------------ */
/* $FC8 — mapa ($FF4000) -> tabela de nomes ($FF0000) -> VRAM $E000    */
/* ------------------------------------------------------------------ */

/* $F3A — copia o bloco 2x2 do código (8 bytes em $C214+code*8) para
 * a4 (linha de cima) e a4+$80 (linha de baixo). */
static void stage_block_copy(GaMachine *m, u32 a4, u8 code) {
    u32 a5 = ga_read32(m, 0xFFC214) + (u32)code * 8u;
    ga_write32(m, a4, ga_read32(m, a5));
    ga_write32(m, a4 + 0x80, ga_read32(m, a5 + 4));
}

/* $FC8 — monta o plano B a partir do mapa e faz a DMA para $E000.
 * d0/d1 = posição inicial da câmera (células) vindas do script da cena. */
void ga_stage_map_upload(GaMachine *m, u16 d0, u16 d1) {
    u16 c210, c21e, d6;
    u32 a6, a4;
    int row, col;

    ga_write16(m, 0xFFC20C, (u16)(d0 << 4));       /* $FCA/$FCE */
    ga_write16(m, 0xFFC21C, (u16)(d0 << 4));
    c210 = (u16)(d1 << 4);
    c21e = (u16)(-(s16)c210);
    ga_write16(m, 0xFFC210, c210);                 /* $FD4 */
    ga_write16(m, 0xFFC21E, c21e);                 /* $FDA */

    /* $F24: a6 = $FF4000 + (($C210>>4) + $FA) & $7F */
    a6 = 0xFF4000u + (u32)(((c210 >> 4) + 0x00FAu) & 0x7Fu);
    /* $F04: a4 = $FF0000 + ((neg($C21E) + $1A0) & $1F0) >> 2 */
    d6 = (u16)(((u16)(-(s16)c21e) + 0x01A0u) & 0x01F0u);
    a4 = 0xFF0000u + (u32)(d6 >> 2);

    for (row = 0; row < 32; row++) {
        u32 d1end = (a6 & 0xFFFFFF80u) + 0x80;     /* fim da linha física  */
        u32 d2end = (a4 & 0xFFFFFF80u) + 0x80;
        u32 a6row = a6;
        for (col = 0; col < 32; col++) {
            u8 code = ga_read8(m, a6++);
            stage_block_copy(m, a4, code);
            if (a6 == d1end)                        /* $1012: wrap da linha */
                a6 -= 0x80;
            a4 += 4;
            if (a4 == d2end)                        /* $101C: wrap do bloco */
                a4 -= 0x80;
        }
        a6 = a6row + 0x80;                          /* $102C (a6 restaurado) */
        a4 += 0x100;                                /* $1030 */
    }

    /* $1038-$1048: DMA de $1000 words de $FF0000 para o plano B ($E000) */
    ga_stage_dma_ram(m, 0x60000003u, 0xFF0000, 0x1000);
}

/* ------------------------------------------------------------------ */
/* $2D8A / Nemesis em RAM                                              */
/* ------------------------------------------------------------------ */

/* $2E60 com o comando de destino já emitido: decodifica `pos` e escreve as
 * palavras no endereço corrente do VDP. */
static void ga_stage_nemesis_to_vdp(GaMachine *m, u32 pos) {
    static u8 buf[0x8000];
    u32 used = 0, out, i;

    ga_nemesis_ram_table(m, pos);   /* $2F1C: tabela em $C900 */
    if (ga_nemesis_decode(m->rom + pos, m->rom_size - pos, buf, sizeof buf,
                          &used) != 0)
        return;
    out = (u32)(((m->rom[pos] << 8) | m->rom[pos + 1]) & 0x7FFF) * 32u;
    for (i = 0; i < out; i += 2)
        ga_vdp_data(m, (u16)((buf[i] << 8) | buf[i + 1]));
}

/* $2E72: Nemesis com auto-incremento para um destino de RAM (a4). */
static void ga_stage_nemesis_to_ram(GaMachine *m, u32 pos, u32 dst) {
    static u8 buf[0x8000];
    u32 used = 0, out, i;

    ga_nemesis_ram_table(m, pos);   /* $2F1C: tabela em $C900 */
    if (ga_nemesis_decode(m->rom + pos, m->rom_size - pos, buf, sizeof buf,
                          &used) != 0)
        return;
    out = (u32)(((m->rom[pos] << 8) | m->rom[pos + 1]) & 0x7FFF) * 32u;
    for (i = 0; i < out; i++)
        ga_write8(m, dst + i, buf[i]);
}

/* ------------------------------------------------------------------ */
/* $345E — comando de música do driver Z80                            */
/* ------------------------------------------------------------------ */

/* $345E: se o byte é diferente do atual, escreve em $A01C05 e guarda em
 * $C126 (o port não executa o Z80; o efeito observável é $C126). */
void ga_stage_sound_cmd(GaMachine *m, u8 d7) {
    if (m->ram[0xC126] == d7)
        return;
    ga_write8(m, 0xA01C05, d7);
    m->ram[0xC126] = d7;
}

/* ------------------------------------------------------------------ */
/* $13DA — carregador de cenas                                         */
/* ------------------------------------------------------------------ */

/* $13E0: corpo do carregador com o índice da cena JÁ convertido em byte
 * offset (d0 = cena*4). O $13DA lê o índice de $FE2C e cai aqui; o demo do
 * modo 4 ($194E) chama direto com o d0 do seu próprio roteiro (a tabela
 * $195C traz cena 10/2/4 para os demos 0/1/2). */
void ga_scene_load_d0(GaMachine *m, u32 off) {
    u32 a5 = ga_read32(m, 0x148E + off);
    u32 d0;

    /* bloco A: paletas ($2D8A -> $C000+off) */
    for (;;) {
        d0 = ga_read32(m, a5);
        a5 += 4;
        if (!d0)
            break;
        ga_queue_ram(m, &d0);
    }

    /* bloco B: Nemesis -> VDP (comando + fonte) */
    for (;;) {
        u32 cmd = ga_read32(m, a5);
        u32 src;
        a5 += 4;
        if (!cmd)
            break;
        src = ga_read32(m, a5);
        a5 += 4;
        ga_vdp_ctrl(m, (u16)(cmd >> 16));
        ga_vdp_ctrl(m, (u16)cmd);
        ga_stage_nemesis_to_vdp(m, src);
    }

    /* $1412: tabela de blocos e mapa principal */
    ga_write32(m, 0xFFC214, ga_read32(m, a5));
    a5 += 4;
    {
        u32 a2 = ga_read32(m, a5);
        u16 w0, width;
        a5 += 4;
        w0 = ga_read16(m, a5);
        a5 += 2;
        width = ga_read16(m, a5);
        a5 += 2;
        ga_write16(m, 0xFFC202, width);            /* $141C */
        ga_write16(m, 0xFFC226, (u16)((w0 << 4) - 0x00E0));   /* $1426 */
        ga_write16(m, 0xFFC228, (u16)((width << 4) - 0x0140));/* $1430 */
        ga_rle_map(m, a2, 0xFF4000, width);        /* $143A -> $FF4000 */
    }

    /* $1440: câmera inicial + $FC8 */
    {
        u16 e0 = ga_read16(m, a5);
        u16 e1 = ga_read16(m, a5 + 2);
        a5 += 4;
        ga_write32(m, 0xFFC22A, ga_read32(m, a5));
        a5 += 4;
        ga_stage_map_upload(m, e0, e1);            /* $144C */
    }

    /* $1456: segundo mapa (colisão) -> $FF5000 */
    d0 = ga_read32(m, a5);
    a5 += 4;
    if (d0) {
        u32 a2 = d0;
        ga_write32(m, 0xFFC194, ga_read32(m, a5));
        a5 += 4;
        ga_rle_map(m, a2, 0xFF5000, ga_read16(m, 0xFFC202));   /* $1466 */
    }

    /* $146C: objetos e parâmetros do stage */
    ga_write32(m, 0xFFC26E, ga_read32(m, a5));     /* +$0 */
    a5 += 4;
    ga_write16(m, 0xFFD018, ga_read16(m, a5));     /* +$4 */
    a5 += 2;
    ga_write16(m, 0xFFD01C, ga_read16(m, a5));     /* +$6 */
    a5 += 2;
    ga_write16(m, 0xFFD098, ga_read16(m, a5));     /* +$8 */
    a5 += 2;
    ga_write16(m, 0xFFD09C, ga_read16(m, a5));     /* +$A */
    a5 += 2;
    {
        u8 d7 = (u8)ga_read16(m, a5);              /* +$C (byte baixo) */
        a5 += 2;
        m->ram[0xC12C] = d7;                       /* $1482 */
        if (d7)
            ga_stage_sound_cmd(m, d7);             /* $1488 bsr $345E */
    }
}

void ga_scene_load(GaMachine *m) {
    ga_scene_load_d0(m, (u32)ga_read16(m, 0xFFFE2C) * 4u);
}

/* ------------------------------------------------------------------ */
/* $129A — init do modo 3 (limpeza)                                    */
/* ------------------------------------------------------------------ */

/* $2DA6 (ver ga_clear_c000). */
static void stage_clear_c000(GaMachine *m) {
    ga_clear_c000(m);
}

/* $2C84 / $2C7C: VBlank desligado/ligado na sombra dos registradores ($C114). */
static void stage_vblank_shadow(GaMachine *m, int on) {
    if (on)
        m->ram[0xC117] |= 0x40;
    else
        m->ram[0xC117] &= (u8)~0x40;
    ga_vdp_ctrl(m, (u16)(((u16)m->ram[0xC116] << 8) | m->ram[0xC117]));
}

/* $2C94: hscroll por célula de 2 (R12 = $81 na sombra). */
static void stage_hscroll_shadow_cell(GaMachine *m) {
    m->ram[0xC11D] |= 0x81;
    ga_vdp_ctrl(m, (u16)(((u16)m->ram[0xC11C] << 8) | m->ram[0xC11D]));
}

static void ga_stage_init(GaMachine *m) {
    u32 i;

    stage_clear_c000(m);                       /* $129E bsr $2DA6 */
    stage_vblank_shadow(m, 0);                 /* $12A2 bsr $2C84 */
    ga_vdp_clear_screen(m);                    /* $12A6 bsr $D40 */
    stage_hscroll_shadow_cell(m);              /* $12AA bsr $2C94 */
    ga_write32(m, 0xFFC272, 0);                /* $12AE clr.l $C272 */
    ga_write16(m, 0xFFC26C, 0);                /* $12B2 clr.w $C26C */
    for (i = 0; i < 0xC0; i++)                 /* $12B6: $C1A0..$C31F */
        ga_write16(m, 0xFFC1A0 + i * 2, 0);
    for (i = 0; i < 0x800; i++)                /* $12C4: $FF4000..$FF5FFF */
        ga_write32(m, 0xFF4000 + i * 4, 0);
    ga_write32(m, 0xFFC218, 0);                /* $12D6 clr.l $C218 */
    ga_write32(m, 0xFFC21C, 0);                /* $12DA clr.l $C21C */
}

/* ------------------------------------------------------------------ */
/* $F56 — VBlank do stage (scroll + upload de meia linha do plano B)   */
/* ------------------------------------------------------------------ */

void ga_vblank_stage_scrolls(GaMachine *m) {
    /* $F5C: VRAM $AC00 (hscroll) com $C21A e $C21E */
    ga_vdp_ctrl(m, 0x6C00);
    ga_vdp_ctrl(m, 0x0002);
    ga_vdp_data(m, ga_read16(m, 0xFFC21A));
    ga_vdp_data(m, ga_read16(m, 0xFFC21E));
    /* $F6E: VSRAM com $C218 e $C21C */
    ga_vdp_ctrl(m, 0x4000);
    ga_vdp_ctrl(m, 0x0010);
    ga_vdp_data(m, ga_read16(m, 0xFFC218));
    ga_vdp_data(m, ga_read16(m, 0xFFC21C));
    ga_vdp_ctrl(m, 0x8F80);                    /* R15 = $80 (passo de linha) */

    /* $F88: se $C200 bit6, sobe 0x40 words de $FFF000 para $E000+$C222 */
    if (m->ram[0xC200] & 0x40) {
        u16 off = ga_read16(m, 0xFFC222);
        u32 cmd = 0x60000003u + ((u32)off << 16);
        m->ram[0xC200] &= (u8)~0x40;
        ga_stage_dma_ram(m, cmd, 0xFFF000, 0x40);
    }
    ga_vdp_ctrl(m, 0x8F02);                    /* R15 = 2 */
}

/* $13CC — VBlank do modo 3: scrolls do stage ($F56) + HUD ($1DFE). */
void ga_vblank_mode3(GaMachine *m) {
    if (m->ram[0xC175])
        return;                                /* pausado: $13CA rts */
    ga_vblank_stage_scrolls(m);                /* $13D2 bsr $F56 */
    ga_hud_vblank(m);                          /* $13D6 bra $1DFE */
}

/* ------------------------------------------------------------------ */
/* $12E0 — spawn dos jogadores                                         */
/* ------------------------------------------------------------------ */

/* $8460: copia os 3 longs do registro de arte do personagem (12 bytes em
 * $8484 + d0*12) para +$E, +$78 e +$74 do objeto. */
static void stage_player_art(GaMachine *m, u32 a0, u8 d0) {
    u32 a6 = 0x8484u + (u32)d0 * 12u;
    ga_write32(m, a0 + 0x0E, ga_read32(m, a6));
    ga_write32(m, a0 + 0x78, ga_read32(m, a6 + 4));
    ga_write32(m, a0 + 0x74, ga_read32(m, a6 + 8));
    ga_write16(m, a0 + 0x7C, 0x007C);
}

/* $84FA: consulta a altura do chão na tabela por cena ($8528 + $FE2C*4).
 * Tabela de pares (limite, valor); devolve o valor do 1º par com d0 < limite. */
static u16 stage_ground_lookup(GaMachine *m, u16 d0) {
    u16 scene = ga_read16(m, 0xFFFE2C);
    u32 a6 = ga_read32(m, 0x8528u + (u32)scene * 4u);
    u16 d7 = ga_read16(m, a6);
    a6 += 2;
    for (;;) {
        if (d0 < ga_read16(m, a6)) {
            a6 += 2;
            return ga_read16(m, a6);
        }
        a6 += 4;
        if (d7 == 0)
            break;
        d7--;
    }
    return d0;
}

/* $C07C/$C08C/$C0D0: tipo do bloco na posição (d0 + d2, d1 + d3 - $80 + $C210),
 * limitado pela janela ($C228), indexando o mapa de colisão $FF5000 e a
 * tabela de atributos $C194. Devolve o word do bloco. */
static u16 stage_c07c(GaMachine *m, u16 d0, u16 d1, s16 d2, s16 d3) {
    u16 x, y, save_x, save_y, idx;
    u32 a4;

    x = (u16)(d0 + (u16)d2);
    y = (u16)(d1 + (u16)d3);
    y = (u16)(y - 0x80);
    y = (u16)(y + ga_read16(m, 0xFFC210));
    if ((s16)y < 0) {
        y = 0;
    } else {
        u16 lim = (u16)(ga_read16(m, 0xFFC228) + 0x140);
        if (y >= lim)
            y = (u16)(lim - 8);
    }
    save_x = x;
    save_y = y;
    idx = (u16)(((x & 0x1F0) << 3) + ((y & 0x7F0) >> 4));
    idx = ga_read8(m, 0xFF5000u + idx);
    a4 = ga_read32(m, 0xFFC194) + (u32)idx * 8u +
         (u32)((save_x & 8) >> 1) + (u32)((save_y & 8) >> 2);
    return ga_read16(m, a4);
}

/* $C07C público: atributo do bloco na posição (d0,d1) + deslocamento (d2,d3).
 * É o `jsr $c07c` que os projéteis do chefe chamam para saber se há chão. */
u16 ga_stage_block_word(GaMachine *m, u16 d0, u16 d1, s16 d2, s16 d3) {
    return stage_c07c(m, d0, d1, d2, d3);
}

/* $BFD6: amostra o bloco em (d0,d1) com deslocamento d3 e -d3 e devolve o
 * MENOR dos dois words em d7 (o `bcc` do original pula o exg quando
 * d6 >= d7, então d7 fica com o menor). O `moveq #$FC` do original é
 * SINALIZADO: d4 = h - 4 (não h + $FC!) e a janela de penetração é
 * [h, h+4) — é ela que faz o `bcs` do $72C4 pular a zeragem das
 * velocidades de profundidade no chão plano. `carry` = penetração. */
u16 ga_stage_bfd6(GaMachine *m, u32 a0, s16 d2, s16 d3, u16 *pd4, u16 *pd5,
                  int *carry) {
    u16 d0 = ga_read16(m, a0 + 0x20);
    u16 d1 = ga_read16(m, a0 + 0x1C);
    u16 d6 = stage_c07c(m, d0, d1, d2, d3);
    u16 d7 = stage_c07c(m, d0, d1, d2, (s16)(-d3));
    u16 d4, d5;

    if (d6 < d7) {
        u16 t = d6;
        d6 = d7;
        d7 = t;
    }
    d4 = (u16)(ga_read16(m, a0 + 0x24) - 4);       /* moveq #$FC = -4 */
    d5 = (u16)(d4 + 8);
    if ((s16)(d7 - d4) < 0) {                      /* $C000: bmi */
        d5 = (u16)(d7 - ga_read16(m, a0 + 0x24));
        if (carry) *carry = 0;
    } else {
        d4 = (u16)(d4 + 4);                        /* $C002 */
        if ((s16)(d7 - d5) >= 0) {                 /* $C006: bpl */
            d5 = (u16)(d7 - ga_read16(m, a0 + 0x24));
            if (carry) *carry = 0;
        } else {                                   /* $C008: penetração */
            d5 = 0;
            d4 = (u16)(d7 - d4);
            if (carry) *carry = 1;
        }
    }
    if (pd4) *pd4 = d4;
    if (pd5) *pd5 = d5;
    return d7;
}

/* $BFBC: amostra o bloco em (d0,d1,+d3) e devolve o carry de "abaixo do
 * bloco" (d7 < $24(a0)). O original também deixa d7 vivo (o $C912 usa a
 * amostra para a aterrissagem), daí a variante com `pd7`. */
int ga_stage_bfbc_d7(GaMachine *m, u32 a0, s16 d2, s16 d3, u16 *pd7) {
    u16 d0 = ga_read16(m, a0 + 0x20);
    u16 d1 = ga_read16(m, a0 + 0x1C);
    u16 d7 = stage_c07c(m, d0, d1, d2, d3);
    if (pd7) *pd7 = d7;
    return d7 < ga_read16(m, a0 + 0x24);
}

int ga_stage_bfbc(GaMachine *m, u32 a0, s16 d2, s16 d3) {
    return ga_stage_bfbc_d7(m, a0, d2, d3, NULL);
}

/* $C028: amostra o chão em (d0,d1 ± d3) e devolve o MENOR d7; carry = o
 * objeto chegou ao chão (d7 <= +$24). É o teste de pouso da voadora
 * ($74E4) e do $72EE — diferente do $BFD6, que mede penetração. */
int ga_stage_c028(GaMachine *m, u32 a0, s16 d2, s16 d3, u16 *pd7) {
    u16 d0 = ga_read16(m, a0 + 0x20);
    u16 d1 = ga_read16(m, a0 + 0x1C);
    u16 d6 = stage_c07c(m, d0, d1, d2, d3);
    u16 d7 = stage_c07c(m, d0, d1, d2, (s16)-d3);
    if (d6 < d7) {
        u16 t = d6;
        d6 = d7;
        d7 = t;
    }
    (void)d6;
    if (pd7) *pd7 = d7;
    return (d7 <= ga_read16(m, a0 + 0x24));
}

/* $84A8: coloca o objeto no chão (d0 = X, d2 = Y base, d3 = limite). */
/* $84FA: chão da cena sob o X do objeto (+$1C − $80, piso 0, + $C210). */
u16 ga_stage_84fa(GaMachine *m, u32 a0) {
    u16 x = ga_read16(m, a0 + 0x1C);
    u16 g = (u16)(((x < 0x80) ? 0 : (u16)(x - 0x80)) + ga_read16(m, 0xFFC210));
    return stage_ground_lookup(m, g);
}

void ga_stage_ground_snap(GaMachine *m, u32 a0, u16 d0, u16 d2, u16 d3) {
    ga_write16(m, a0 + 0x1C, d0);
    for (;;) {
        u16 g = ga_read16(m, a0 + 0x1C);
        u16 d7;
        g = (u16)(((g < 0x80) ? 0 : (u16)(g - 0x80)) +
                  ga_read16(m, 0xFFC210));
        g = stage_ground_lookup(m, g);
        ga_write16(m, a0 + 0x20, (u16)(g + d2));               /* $84B4/$84B6 */
        d2 = 0;                       /* $84BA moveq #0,d2: só a 1ª passada soma d2 */
        d7 = ga_stage_bfd6(m, a0, 0, -8, NULL, NULL, NULL);   /* $84BC: -8 */
        if (d7 == 0x8200 || d7 == 0x7E00) {
            ga_write16(m, a0 + 0x1C,
                       (u16)(ga_read16(m, a0 + 0x1C) - 0x10));
            continue;
        }
        ga_write16(m, a0 + 0x24, d7);
        {
            u16 v = (u16)(ga_read16(m, a0 + 0x20) -
                          ga_read16(m, 0xFFC20C));
            v = (u16)(v + (u16)(d7 - 0x8000) + 0x80);
            ga_write16(m, a0 + 0x18, v);
            if (v >= d3) {
                ga_write16(m, a0 + 0x1C,
                           (u16)(ga_read16(m, a0 + 0x1C) - 0x10));
                continue;
            }
        }
        break;
    }
}

/* $85B4: prepara a animação do objeto a partir do script em +$E. */
static void stage_object_anim_init(GaMachine *m, u32 a0) {
    u32 a1;
    m->ram[(a0 + 0x14) & 0xFFFF] = 0;
    m->ram[(a0 + 0x16) & 0xFFFF] = 1;
    a1 = ga_read32(m, a0 + 0x0E);              /* tabela de animações */
    a1 = ga_read32(m, a1);                     /* 1º script (d0 = 0)  */
    m->ram[(a0 + 0x16) & 0xFFFF] =
        (u8)(m->ram[(a0 + 0x16) & 0xFFFF] - 1);
    if (m->ram[(a0 + 0x16) & 0xFFFF] == 0) {
        m->ram[(a0 + 0x16) & 0xFFFF] = ga_read8(m, a1 + 3);
        m->ram[(a0 + 0x14) & 0xFFFF]++;
    }
    if (m->ram[(a0 + 0x14) & 0xFFFF] >= ga_read8(m, a1 + 2))
        m->ram[(a0 + 0x14) & 0xFFFF] = 0;
    {
        u8 d0 = m->ram[(a0 + 0x14) & 0xFFFF];
        a1 = ga_read32(m, a1 + 4 + (u32)d0 * 4u);
    }
    a1++;
    m->ram[(a0 + 0x71) & 0xFFFF] = ga_read8(m, a1);
    a1++;
    ga_write32(m, a0 + 0x0A, a1);
}

/* $12E0 — cria os objetos dos jogadores em $D000/$D080 (e em modo de 2
 * jogadores os do P2 em $D080). d1 = $68 (do init do modo 3). */
void ga_stage_spawn_players(GaMachine *m, u16 d1) {
    int p;
    for (p = 0; p < 2; p++) {
        u32 a0, a2;
        u8 ch;
        if (p == 0 && !(m->ram[0xC105] & 0x02))
            continue;
        if (p == 1 && !(m->ram[0xC105] & 0x10))
            continue;
        a0 = p ? 0xFFD080u : 0xFFD000u;
        ch = p ? m->ram[0xFE93] : m->ram[0xFE83];
        stage_player_art(m, a0, ch);               /* $8460 */
        m->ram[(a0 + 0x42) & 0xFFFF] = (u8)d1;     /* $12FE: +$42 = $68 (byte) */
        ga_write32(m, a0 + 0x6C, 0x000399ACu);     /* $1304 */
        m->ram[a0 & 0xFFFF] = 8;                   /* $130C: tipo 8 */
        ga_write16(m, a0 + 0x08, p ? 0x05D0 : 0x05A0);   /* $1310 */
        ga_stage_ground_snap(m, a0, ga_read16(m, a0 + 0x1C),
                             ga_read16(m, a0 + 0x18), 0x0168);   /* $1322 */
        ga_write16(m, a0 + 0x5A,
                   (u16)(ga_read16(m, a0 + 0x18) - 0x80));    /* $1328 */
        a2 = p ? 0xFFFE8Cu : 0xFFFE7Cu;
        (void)a2;
        stage_object_anim_init(m, a0);             /* $133A/$1398 bsr $85B4 */
    }
    /* $139E jsr $872C (rts) + $13A4 jmp $B662: o spawn JÁ roda um quadro do
     * motor de objetos (o +$40 do estado $68 vira $51 e o X $71, como o
     * oráculo; sem isso o objeto fica um quadro atrás). */
    ga_stage_objects_run(m);
}

/* ------------------------------------------------------------------ */
/* $11CA — init completo do modo 3                                     */
/* ------------------------------------------------------------------ */

/* $5970: renderiza o blit do wipe (chamado 4x por passada pelo $3506). O
 * original só age no modo $18 (a condição é a palavra $C172 == $8018); fora
 * dele o efeito visível vem do $359E (transferência pendente do ISR). */
static void ga_stage_wipe_render(GaMachine *m, u16 d7in) {
    u16 c334;
    if (ga_read16(m, 0xFFC172) != 0x8018)
        return;
    if (d7in != 3)
        return;
    c334 = (u16)(ga_read16(m, 0xFFC334) + 1);
    ga_write16(m, 0xFFC334, c334);
    if (c334 == 1 || c334 >= 0x0C)
        return;
    {
        u32 d7 = ga_read32(m, 0xFFC336);
        u16 d6 = ga_read16(m, 0xFFC340);
        u16 d5 = ga_read16(m, 0xFFC33E);
        u32 a6 = ga_read32(m, 0xFFC33A);
        u16 i;
        for (i = 0; i <= d5; i++) {                /* $59BA dbra d5 */
            u16 d2;
            u32 a4 = a6;
            ga_vdp_ctrl(m, (u16)(d7 >> 16));       /* $59BA */
            ga_vdp_ctrl(m, (u16)d7);
            for (d2 = d6;; d2--) {                 /* $59C4 dbra d2 */
                ga_vdp_data(m, ga_read16(m, a4));
                a4 += 2;
                if (d2 == 0)
                    break;
            }
            d7 += 0x00800000u;                     /* $59CA */
            a6 += 0x14;                            /* $59CC */
        }
        ga_write16(m, 0xFFC336, (u16)(ga_read16(m, 0xFFC336) - 0x82));
        ga_write16(m, 0xFFC33C, (u16)(ga_read16(m, 0xFFC33C) - 0x16));
        ga_write16(m, 0xFFC33E, (u16)(ga_read16(m, 0xFFC33E) + 2));
        ga_write16(m, 0xFFC340, (u16)(ga_read16(m, 0xFFC340) + 1));
    }
}

/* $3506: wipe de tela cheia da entrada do stage — 14 passadas (d1 = $D), cada
 * uma com 4 VBlanks e um blit; a tabela de comandos anda para trás de $10 em
 * $10 a partir de $36E0 e os retângulos crescem de 2 em 2. */
static void ga_stage_wipe_full(GaMachine *m) {
    int d1;
    u16 d3 = 0x0001, d4 = 0x000D;
    u32 a5 = 0x36E0;

    for (d1 = 0x0D; d1 >= 0; d1--) {
        int d7;
        ga_write16(m, 0xFFC1B4, 0x0000);           /* $3512 */
        ga_write32(m, 0xFFC1B6, a5);               /* $3518 */
        m->ram[0xC1B2] = (u8)d3;                   /* $351C */
        m->ram[0xC1B3] = (u8)d4;                   /* $3520 */
        if (!(m->ram[0xC11D] & 0x01))
            m->ram[0xC1B3] = (u8)(d4 - 8);         /* $352E */
        for (d7 = 3; d7 >= 0; d7--) {              /* $3524 dbra d7 */
            ga_wait_vblank_n(m, 1);                /* $3532: d0=1, bsr $CBE */
            ga_stage_wipe_render(m, (u16)d7);            /* $3538 bsr $5970 */
        }
        a5 -= 0x10;                                /* $3540 */
        d3 = (u16)(d3 + 2);                        /* $3544 */
        d4 = (u16)(d4 + 2);                        /* $3546 */
        m->wipe_passes++;
    }
}

/* ------------------------------------------------------------------ */
/* $53F2 — letreiro da fase (bloqueia o jogo)                          */
/* ------------------------------------------------------------------ */

/* $2C0A: d6+1 words de `value` por linha, d5+1 linhas a partir de d7. */
static void ga_banner_fill_rows(GaMachine *m, u32 d7, u16 value, int d6, int d5) {
    int r, c;
    for (r = 0; r <= d5; r++) {
        ga_vdp_ctrl(m, (u16)(d7 >> 16));
        ga_vdp_ctrl(m, (u16)d7);
        for (c = 0; c <= d6; c++)
            ga_vdp_data(m, value);
        d7 += 0x800000u;
    }
}

/* $53F2 — letreiro "STAGE n": sobe a fonte ($7F852 -> VRAM $35C0, $2F170 ->
 * $3DC0) e a paleta ($2EF76), desenha a caixa de cima no plano B (RLE $2F1AA
 * -> RAM $FF2000 -> linhas), datilografa o texto (3 linhas x 5 colunas de 20
 * caracteres de $2EA06, com esperas de VBlank e pulo por botão) e fecha com a
 * caixa de baixo no plano A. d0 = entrada da tabela $55C0 (0 = Stage 1). */
void ga_stage_banner(GaMachine *m, u16 d0) {
    static u8 nbuf[0x8000];
    u32 a0 = 0x55C0u + d0;
    u16 d1 = ga_read16(m, a0);
    u16 d2 = ga_read16(m, a0 + 2);
    u16 d3 = ga_read16(m, a0 + 4);
    u32 a5 = ga_read32(m, a0 + 6);
    u16 d4, d5, d6;

    /* $5406: fonte do letreiro + C110 = $500 */
    ga_vdp_ctrl(m, 0x75C0);
    ga_vdp_ctrl(m, 0x0000);
    ga_write16(m, 0xFFC110, 0x0500);
    ga_stage_nemesis_to_vdp(m, 0x7F852);
    ga_vdp_ctrl(m, 0x7DC0);
    ga_vdp_ctrl(m, 0x0000);
    ga_stage_nemesis_to_vdp(m, 0x2F170);
    {   /* $5448: paleta -> staging $C000+off */
        u32 p = 0x2EF76;
        ga_queue_ram(m, &p);
    }

    /* $5456: caixa de cima no plano B ($2BD4: RLE -> $FF2000 -> 22x9 words).
     * O `addi.l #$20000/#$800000` do $55A6 mexe na 1ª palavra do comando
     * (A13-A0), então o deslocamento vai no word alto do comando. */
    {
        u32 d7 = 0x5FFE0003u +
                 (((u32)(d1 + 1) * 2u + (u32)(d2 + 1) * 0x80u) << 16);
        u32 pos = 0x2F1AAu;
        ga_plane_words_decode(m, &pos, 0x81EE, &m->ram[0x2000], 0x1000);   /* a1 = $FF2000 como na ROM */
        ga_row_copy_words(m, d7, &m->ram[0x2000], 0x16, 9);
    }

    /* $547E: texto datilografado (d4 = linha, d5 = coluna, d6 = caractere) */
    d4 = 0;
    d5 = 0;
    d6 = 0;
    for (;;) {
        u32 a6 = a5 + (u32)d5 * 0x14u + (u32)d4 * 0x64u;
        u32 d7 = 0x40000003u +
                 (((u32)(d1 + 1) * 2u + (u32)(d2 + 1) * 0x80u +
                   (u32)(2 * d5 + 1) * 0x80u) << 16);
        int i;
        ga_vdp_ctrl(m, (u16)(d7 >> 16));
        ga_vdp_ctrl(m, (u16)d7);
        for (i = 0; i <= (int)d6; i++) {           /* $54D0 */
            u8 c = ga_read8(m, a6++);
            if (c == 0xFE)
                ga_vdp_data(m, 0x81F3);            /* $54F0 */
            else if (c == 0xFF)
                ga_vdp_data(m, 0x81F4);            /* $54F6 */
            else
                ga_vdp_data(m, (u16)(0x81AE + c));
        }
        if (!(m->ram[0xC176] & 0x70) && !(m->ram[0xC178] & 0x70)) {
            int k;
            for (k = 0; k < 4; k++) {              /* $551C: d0 = 3 */
                ga_wait_vblank(m);
            }
        }
        d6++;
        if (d6 != 0x14)
            continue;                              /* $552C */
        d6 = 0;
        d5++;
        if (d5 != 5)
            continue;                              /* $5538 */
        d5 = 0;
        {   /* $5548..$556C: até $51 VBlanks; o botão (borda $C177/$C179) é
             * testado ANTES DE CADA espera e encerra a página na hora. */
            int k;
            for (k = 0; k < 0x51; k++) {           /* d0 = $50, dbra */
                if ((m->ram[0xC177] & 0x70) || (m->ram[0xC179] & 0x70))
                    break;                         /* $5554/$555E bne $5570 */
                ga_wait_vblank(m);                 /* $5564 bsr $CBC */
            }
        }
        {   /* $5574: caixa de baixo no plano A (20x7 words de $81EE) */
            u32 d7 = 0x40800003u +
                     (((u32)(d1 + 1) * 2u + (u32)(d2 + 1) * 0x80u) << 16);
            ga_banner_fill_rows(m, d7, 0x81EE, 0x13, 6);
        }
        d4++;
        if (d4 != d3)
            continue;                              /* $559E */
        return;
    }
}

/* $807E-$8098: depois do letreiro, re-sobe o buffer do plano B ($FF0000 ->
 * $E000), limpa o plano A ($2B42) e remonta o HUD ($1ECE). */
void ga_stage_banner_close(GaMachine *m) {
    ga_stage_dma_ram(m, 0x60000003u, 0xFF0000, 0x1000);
    ga_vdp_fill(m, 0x40000003, 0x2000, 0);
    ga_hud_setup(m);
}

/* $36F0 — fonte do HUD: preenche o plano A com ($855E | d1&$6000) e escreve
 * 16 words da fonte em VRAM $ABC0 via $2DDC (bitmap 4 bits por word).
 * O $371C escreve d5 como LONG (0x800 iterações = 0x1000 words = os 8 KiB do
 * plano 64x64 inteiro), não 0x800 words. */
static void ga_stage_font_setup(GaMachine *m, u16 d1) {
    u16 d2 = (u16)(d1 & 0x6000);
    u16 fill = (u16)(0x855E | d2);
    u32 i;
    int k, w, b;

    ga_vdp_ctrl(m, 0x4000);                    /* $3708: VRAM $C000 */
    ga_vdp_ctrl(m, 0x0003);
    for (i = 0; i < 0x1000; i++)               /* $371C: d6 = $7FF -> 0x1000 words */
        ga_vdp_data(m, fill);
    ga_vdp_ctrl(m, 0x6BC0);                    /* $3728: VRAM $ABC0 */
    ga_vdp_ctrl(m, 0x0002);
    {
        u32 a5 = 0x3744u;
        for (k = 0; k < 2; k++) {              /* d7 = 1 -> 2 longs */
            u32 d3 = ga_read32(m, a5);
            a5 += 4;
            for (w = 0; w < 8; w++) {          /* d0 = 7 -> 8 words */
                u16 v = 0;
                for (b = 0; b < 4; b++) {
                    u32 carry;
                    v = (u16)((v << 4) | (v >> 12));
                    carry = d3 >> 31;
                    d3 = (d3 << 1) | carry;
                    v = (u16)(v | (carry ? (d1 & 0xFF) : d2));
                }
                ga_vdp_data(m, v);
            }
        }
    }
}

/* $1ECE: monta o HUD/objetos do stage (ga_objects.c: $1ECE/$20C2/$2260). */
static void ga_stage_hud_setup(GaMachine *m) {
    m->stage_hud_setup = 1;
    ga_hud_setup(m);
}

/* ================================================================== */
/* Quadro vivo: câmera ($1B8C/$D86), spawner ($135E2) e o $114C        */
/* ================================================================== */

/* $1D1C: limites da câmera -> $C201 bit2 (chegou no fim) e bit3 (no início). */
static void stage_cam_limits(GaMachine *m) {
    u16 d0 = ga_read16(m, 0xFFC20C);
    if (d0 >= ga_read16(m, 0xFFC226))
        m->ram[0xC201] |= 0x04;
    else
        m->ram[0xC201] &= (u8)~0x04;
    if ((s16)d0 <= (s16)ga_read16(m, 0xFFC224))
        m->ram[0xC201] |= 0x08;
    else
        m->ram[0xC201] &= (u8)~0x08;
}

/* $8820: primeiro objeto livre de $D580 (52 slots); devolve o endereço. */
static u32 stage_free_object_580(GaMachine *m) {
    u32 a5 = 0xFFD580;
    int d7;
    for (d7 = 0x33; d7 >= 0; d7--) {
        if (m->ram[a5 & 0xFFFF] == 0)
            break;
        a5 += 0x80;
    }
    return a5;
}

/* $374C: long "aleatório" de $C2AE+$400 e avança o contador de quadro. */
static u32 stage_rand(GaMachine *m) {
    u32 a0 = ga_read32(m, 0xFFC2AE);
    u32 d0 = ga_read32(m, (a0 + 0x400) & 0xFFFF);
    ga_write32(m, 0xFFC2AE, a0 + 4);
    return d0;
}

/* $1BE6: um comando do slot `a0` de $C22E (byte alto = comando, baixo = param). */
static void stage_cam_cmd(GaMachine *m, u32 a0, u8 cmd) {
    u8 param = m->ram[(a0 + 1) & 0xFFFF];

    switch (cmd) {
    case 0:                                     /* $1BA6: rts */
        break;

    case 3:                                     /* $1C44: limites da câmera */
        ga_write32(m, 0xFFC224,                 /* $1C56 move.l: $C224 E $C226 */
                   ga_read32(m, 0x398D4u + (u32)param * 4u));
        stage_cam_limits(m);
        ga_write16(m, a0, 0);
        break;

    case 1: {                                   /* $1C62: sequência de paletas */
        if (ga_read16(m, 0xFFC29A) == 0) {
            u32 a6 = ga_read32(m, 0x39958u + (u32)param * 4u);
            ga_write16(m, 0xFFC29A, ga_read16(m, a6));
            ga_write32(m, 0xFFC29C, a6 + 2);
            ga_write16(m, 0xFFC2A0, 0);
        } else {
            u8 c0 = m->ram[0xC2A0];
            m->ram[0xC2A0] = (u8)(c0 - 1);      /* $1C88 subq.b */
            if (c0 == 0) {                      /* $1C8C bcc -> rts: só no empréstimo */
                u32 a5, a6;
                m->ram[0xC2A0] = 0x0A;
                a5 = ga_read32(m, 0xFFC29C);
                a6 = ga_read32(m, a5);
                ga_write32(m, 0xFFC29C, a5 + 4);
                {
                    u32 p = a6;
                    ga_queue_cram(m, &p);
                }
                {
                    u32 p = a6;
                    ga_queue_ram(m, &p);
                }
                if ((u16)(ga_read16(m, 0xFFC29A) - 1) != 0) {
                    ga_write16(m, 0xFFC29A,
                               (u16)(ga_read16(m, 0xFFC29A) - 1));
                } else {
                    ga_write16(m, 0xFFC29A, 0);
                    ga_write16(m, a0, 0);
                }
            }
        }
        break;
    }

    case 4:                                     /* $1C2E: congela o scroll B */
        if (m->ram[0xC2A2] == 0) {
            m->ram[0xC2A2] |= 0x81;
            m->ram[0xC200] |= 0x01;
            ga_write16(m, a0, 0);
        }
        break;

    case 6: case 7: case 8: {                   /* $1C16/$1C1A/$1C1E */
        u8 d0 = (cmd == 6) ? 0x41 : (cmd == 7) ? 0x21 : 0x11;
        if (m->ram[0xC2A2] == 0) {
            m->ram[0xC2A2] |= d0;
            ga_write16(m, a0, 0);
        }
        break;
    }

    case 2: {                                   /* $1D46: override de scroll */
        u32 a1;
        ga_write32(m, 0xFFC23E, 0);
        if (ga_read32(m, 0xFFC208) == 0)
            break;
        a1 = 0x39938u + (u32)param * 8u;
        ga_write16(m, 0xFFC224, ga_read16(m, a1));
        if ((s16)ga_read16(m, 0xFFC20C) <= (s16)ga_read16(m, a1 + 2)) {
            ga_write16(m, a0, 0);
            break;
        }
        ga_write32(m, 0xFFC23E, ga_read32(m, a1 + 4));
        stage_cam_limits(m);
        break;
    }

    case 5: {                                   /* $1CBC: limites + overrides */
        u32 a1 = 0x398F0u + (u32)param * 12u;
        ga_write16(m, 0xFFC224, ga_read16(m, a1));
        ga_write16(m, 0xFFC226, ga_read16(m, a1 + 2));
        ga_write32(m, 0xFFC23E, 0);
        stage_cam_limits(m);
        if (ga_read8(m, a1 + 4) & 0x80) {
            if (!(m->ram[0xC201] & 0x04))
                ga_write32(m, 0xFFC23E, ga_read32(m, a1 + 4));
        } else {
            if (!(m->ram[0xC201] & 0x08))
                ga_write32(m, 0xFFC23E, ga_read32(m, a1 + 4));
        }
        ga_write32(m, 0xFFC242, 0);
        if (!(m->ram[0xC201] & 0x01))
            ga_write32(m, 0xFFC242, ga_read32(m, a1 + 8));
        if (ga_read32(m, 0xFFC23E) == 0 && ga_read32(m, 0xFFC242) == 0)
            ga_write16(m, a0, 0);
        break;
    }

    case 9: {                                   /* $1D7A: objeto $2A */
        u32 a5 = stage_free_object_580(m);
        ga_write8(m, a5, 0x2A);
        ga_write16(m, a0, 0);
        break;
    }

    case 10: {                                  /* $1D88: objeto $29 */
        u16 c = (u16)(ga_read16(m, 0xFFC246) - 1);
        ga_write16(m, 0xFFC246, c);
        if (c & 0x8000) {
            u32 a5, d0;
            ga_write16(m, 0xFFC246, 0x0008);
            a5 = stage_free_object_580(m);
            ga_write8(m, a5, 0x29);
            ga_write16(m, a5 + 0x1C, 0x01D0);
            d0 = (stage_rand(m) & 0xFF) + 0x60;
            ga_write16(m, a5 + 0x18, (u16)d0);
            ga_write16(m, a5 + 0x20, 0x01C0);
            if (d0 & 0x80)
                ga_write16(m, a5 + 0x20, 0x01BE);
        }
        break;
    }

    case 11: {                                  /* $1DC8: fade da música */
        if (m->ram[0xC24B] == 0) {
            m->ram[0xC24B] = 0xE0;
            m->ram[0xC12C] = 0xE0;
            m->ram[0xC24A] = 0xB4;
            ga_stage_sound_cmd(m, 0xE0);
        } else {
            u8 c = (u8)(m->ram[0xC24A] - 1);
            m->ram[0xC24A] = c;
            if (c == 0) {
                ga_write16(m, a0, 0);
                m->ram[0xC24B] = 0;
                m->ram[0xC12C] = 0x86;
                ga_stage_sound_cmd(m, 0x86);
            }
        }
        break;
    }

    default:
        break;
    }
}

/* $1B8C: dispara os comandos do script de câmera ($C22A: pares
 * palavra-gatilho/palavra-comando) quando a câmera B ($C210) casa, e executa
 * os 4 slots ativos de $C22E. */
void ga_stage_camera_script(GaMachine *m) {
    m->camera_script_runs++;
    if (!(m->ram[0xC104] & 0x08)) {              /* $1B8C: modo demo? */
        u32 a6 = ga_read32(m, 0xFFC22A);
        if (ga_read16(m, a6) == ga_read16(m, 0xFFC210)) {   /* $1B9E/$1BA4 */
            u32 a0 = 0xFFC22E;
            int d7;
            for (d7 = 3; d7 >= 0; d7--, a0 += 2) {          /* $1BAE */
                if (ga_read16(m, a0) == 0) {
                    ga_write16(m, a0, ga_read16(m, a6 + 2)); /* $1BBC */
                    ga_write32(m, 0xFFC22A, a6 + 4);         /* $1BC2 */
                    break;
                }
            }
        }
    }
    {                                            /* $1BC8: executa os slots */
        u32 a0 = 0xFFC22E;
        int d7;
        for (d7 = 3; d7 >= 0; d7--, a0 += 2) {
            u8 c = (u8)ga_read8(m, a0);
            /* $1BD6: `jsr $1BE6(pc,d0.w)` — a tabela tem entradas de 4 bytes,
             * então o byte do comando é o ÍNDICE * 4 (ex.: $10 = comando 4,
             * $18 = comando 6). Passar o byte cru fazia TODOS os comandos
             * caírem no default: os "gates" (4/6/7/8) nunca ligavam e a
             * câmera não travava por onda. */
            if (c)
                stage_cam_cmd(m, a0, (u8)(c >> 2));
        }
    }
}

/* $D86: posição da câmera (limites + velocidade) e o streaming do plano B
 * ($FF0000 -> $FFF000 a cada 8 px e a reconstrução de 32 blocos a cada 16). */
void ga_stage_camera(GaMachine *m) {
    u16 d7 = 0;
    m->camera_runs++;
    if (m->ram[0xC1C1] & 0x01)                   /* $D86: jogo congelado */
        return;

    {   /* $D92-$DF0: eixo A ($C20C/$C21C) */
        u32 d0 = ga_read32(m, 0xFFC20C);
        s32 d2 = (s32)ga_read32(m, 0xFFC204);
        if (d2 != 0) {
            u32 sum = d0 + (u32)d2;
            u16 hi = (u16)(sum >> 16);
            if (d2 > 0) {
                u16 d4 = ga_read16(m, 0xFFC226);
                if (hi < d4) {                   /* $DB8 */
                    m->ram[0xC201] &= (u8)~0x08;
                    ga_write32(m, 0xFFC20C, sum);
                    ga_write16(m, 0xFFC21C, hi);
                } else {                         /* $DAA: bateu no fim */
                    m->ram[0xC201] |= 0x04;
                    ga_write32(m, 0xFFC204, 0);
                }
            } else {
                u16 d4 = ga_read16(m, 0xFFC224);
                if (hi == d4 || (s16)hi < 0) {   /* $DD0: bateu no início */
                    m->ram[0xC201] |= 0x08;
                    ga_write32(m, 0xFFC204, 0);
                    ga_write32(m, 0xFFC20C, ((u32)d4 << 16) | (sum & 0xFFFF));
                    ga_write16(m, 0xFFC21C, d4);
                } else {                         /* $DE0 */
                    m->ram[0xC201] &= (u8)~0x04;
                    ga_write32(m, 0xFFC20C, sum);
                    ga_write16(m, 0xFFC21C, hi);
                }
            }
        }
    }

    if (!(m->ram[0xC200] & 0x01)) {              /* $DF2 */
        u32 d1 = ga_read32(m, 0xFFC210);
        u32 d0 = d1;
        s32 d2 = (s32)ga_read32(m, 0xFFC208);
        if (d2 != 0) {
            if (d2 > 0) {                        /* $E0C */
                u32 sum = d0 + (u32)d2;
                u16 hi = (u16)(sum >> 16);
                u16 d4 = ga_read16(m, 0xFFC228);
                /* Widescreen: $C228 = largura do mundo - 320 (limite do
                 * console). No quadro largo a borda direita visível é
                 * câmera + 320 + xoff; recuar o limite do xoff mantém a
                 * vista dentro do mundo (sem a tira "enrolada" no fim da
                 * fase). O valor gravado na RAM fica intacto — quem usa
                 * $C228 como largura do mundo (a janela do $C07C) não muda. */
                if (d4 > (u16)ga_wide_xoff(m))
                    d4 = (u16)(d4 - (u16)ga_wide_xoff(m));
                m->ram[0xC201] &= (u8)~0x02;
                if (hi < d4) {
                    d0 = sum;
                } else {                         /* $E1E: bateu no fim */
                    m->ram[0xC201] |= 0x01;
                    ga_write32(m, 0xFFC208, 0);
                    d0 = ((u32)d4 << 16) | (sum & 0xFFFF);
                }
            } else {                             /* $E2E */
                u32 sum = d0 + (u32)d2;
                m->ram[0xC201] &= (u8)~0x01;
                if ((s32)sum >= 0) {
                    d0 = sum;
                } else {
                    m->ram[0xC201] |= 0x02;
                    d0 = sum & 0xFFFF;
                    d1 &= 0xFFFF;
                    ga_write32(m, 0xFFC208, 0);
                }
            }
            ga_write32(m, 0xFFC210, d0);
            {
                u32 d2b = d0;
                u32 x = d2b ^ d1;
                u16 hi = (u16)(x >> 16);
                if (hi & 0x0008) {               /* $E5E: cruzou 8 px */
                    d7 |= 0x0004;
                    m->ram[0xC200] |= 0x40;
                    {
                        u32 y = d2b ^ d1;
                        if ((u16)(y >> 16) & 0x0010)
                            d7 |= 0x0008;        /* $E74: cruzou 16 px */
                    }
                }
                ga_write16(m, 0xFFC21E, (u16)(-(s16)(u16)(d2b >> 16)));
            }
        }
    }

    if (d7 == 0)                                 /* $E80 */
        return;

    if (d7 & 0x0004) {                           /* $E8C: coluna -> $FFF000 */
        u32 a6 = 0xFFF000;
        u32 a5 = 0xFF0000;
        u16 d1 = (m->ram[0xC208] & 0x80) ? 0x01A8 : 0x0178;
        u16 d0 = (u16)((u16)(-(s16)ga_read16(m, 0xFFC21E)) + d1) & 0x01F8;
        int i;
        d0 = (u16)(d0 >> 2);
        ga_write16(m, 0xFFC222, d0);
        a5 += d0;
        for (i = 0x3F; i >= 0; i--) {
            ga_write16(m, a6, ga_read16(m, a5));
            a6 += 2;
            a5 += 0x80;
        }
    }

    if (d7 & 0x0008) {                           /* $EC6: 32 blocos -> $FF0000 */
        u16 d1 = (m->ram[0xC208] & 0x80) ? 0x00FA : 0x0018;
        u16 d6 = (m->ram[0xC208] & 0x80) ? 0x01A0 : 0x0180;
        u32 a6, a4;
        int i;
        a6 = 0xFF4000u + (u32)(((ga_read16(m, 0xFFC210) >> 4) + d1) & 0x7F);
        a4 = 0xFF0000u +
             (u32)((((u16)(-(s16)ga_read16(m, 0xFFC21E)) + d6) & 0x1F0) >> 2);
        for (i = 0x1F; i >= 0; i--) {
            stage_block_copy(m, a4, ga_read8(m, a6));
            a6 += 0x80;
            a4 += 0x100;
        }
    }
}

/* ------------------------------------------------------------------ */
/* $135E2/$136D8 — spawner de objetos do stage ($C26E -> $C27A -> $D100) */
/* ------------------------------------------------------------------ */

/* $13620: primeiro slot livre de $C27A (8 longs). Se não houver, devolve
 * $C29A — o mesmo (mau) comportamento do original. */
static u32 stage_spawner_slot(GaMachine *m) {
    u32 a6 = 0xFFC27A;
    int d7;
    for (d7 = 7; d7 >= 0; d7--) {
        if (ga_read32(m, a6) == 0)
            break;
        a6 += 4;
    }
    return a6;
}

/* $1373E: a6 = $389E8[d0*4] (bloco de paletas do spawner). */
static u32 stage_spawn_pal(GaMachine *m, u8 d0) {
    return ga_read32(m, 0x389E8u + (u32)d0 * 4u);
}

/* $9954: converte um comando de VRAM "antigo" no formato do VDP. */
static u32 stage_cmd_fix(u16 v) {
    u16 d6 = (u16)(v & 0xC000);
    u32 d7;
    d6 = (u16)((d6 << 2) | (d6 >> 14));
    d7 = v & 0x3FFF;
    d7 |= 0x4000;
    d7 <<= 16;
    d7 |= d6;
    return d7;
}

/* $136D8: sobe as paletas ($2D74/$2D90) e a arte Nemesis ($2E60) do setup.
 * O original lê um WORD e usa o BYTE BAIXO como índice (`move.w (a3)+,d0;
 * andi.w #$ff,d0`): ler só o byte alto pegava lixo (ex.: o word $FF00 de
 * algumas ondas virava índice $FF e o ponteiro de paleta saía da ROM). */
static void stage_spawn_setup(GaMachine *m, u32 *pa3) {
    u32 a3 = *pa3;
    u8 d0 = (u8)(ga_read16(m, a3) & 0xFF);
    a3 += 2;
    *pa3 = a3;
    if (d0 == 0)
        return;
    {
        /* $136E6/$136EC: `lea $1377C,a4; movea.l (a4,d0.w),a4` — o índice do
         * setup TAMBÉM é byte offset na tabela $1377C (igual ao $13758 dos
         * streams Nemesis). O port multiplicava por 4: setup $0C (ondas 3/5,
         * o tipo $1E) caía em $1382C (paletas 10/5, sem arte) em vez de
         * $137EC (paletas 0/0 + Nemesis $733EA -> VRAM $6FC0, o banco
         * $037E que o script do $1E usa no +$8). Sem a arte o sprite do
         * "anão" saía com os tiles que estavam na VRAM (lixo vermelho/verde). */
        u32 a4 = ga_read32(m, 0x1377Cu + (u32)d0);
        int i;
        for (i = 0; i < 2; i++) {                /* d7 = 1 -> 2 bytes */
            u8 b = ga_read8(m, a4++);
            if (b) {
                u32 a6 = stage_spawn_pal(m, b);
                u32 p = a6;
                ga_queue_cram(m, &p);            /* $13700 jsr $2D74 */
                p = a6;
                ga_queue_ram(m, &p);             /* $1370A jsr $2D90 */
            }
        }
        m->ram[0xC17C] |= 0x01;                  /* $13714 */
        for (;;) {
            u16 cmd = ga_read16(m, a4); a4 += 2;
            u16 idx;
            u32 src, d7;
            if (cmd == 0)
                break;
            idx = ga_read16(m, a4); a4 += 2;
            d7 = stage_cmd_fix(cmd);
            ga_vdp_ctrl(m, (u16)(d7 >> 16));     /* $13724 */
            ga_vdp_ctrl(m, (u16)d7);
            /* $13742: `movea.l (a0,d0.w),a0` com a0 = $13758 — o índice do
             * setup JÁ é o byte offset na tabela de fontes Nemesis. O port
             * multiplicava por 2 e lia o ponteiro do meio da tabela (arte
             * errada no banco do setup: montaria/projéteis com tiles trocados). */
            src = ga_read32(m, 0x13758u + (u32)idx);
            ga_stage_nemesis_to_vdp(m, src);     /* $13730 jsr $2E60 */
        }
    }
}

/* $13660: cria os objetos do script (a3) em $D100 e ajusta o chão. */
static void stage_spawn_wave(GaMachine *m, u32 a3) {
    u16 d7;
    stage_spawn_setup(m, &a3);
    d7 = ga_read16(m, a3); a3 += 2;
    ga_write16(m, 0xFFC26C, (u16)(ga_read16(m, 0xFFC26C) + d7));
    if (d7 == 0)
        d7 = 1;
    for (;;) {
        u32 a0;
        u8 b = ga_read8(m, a3++);
        u16 x;
        a0 = 0xFFD100u + (u32)b * 0x80u;         /* $1367C: lsl #7 */
        ga_write8(m, a0, ga_read8(m, a3++));                 /* tipo  */
        ga_write16(m, a0 + 0x20, ga_read16(m, a3)); a3 += 2; /* +$20  */
        x = (u16)(ga_read16(m, a3) & 0x1FF); a3 += 2;        /* +$1C  */
        if (x >= 0x0120)
            m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;   /* $1369C */
        /* Widescreen: o X do script é coordenada de TELA do console (as ondas
         * do Stage 1 nascem fora da borda direita, ex.: 464..508). No quadro
         * largo o mesmo valor cairia DENTRO da vista; somar o xoff mantém o
         * inimigo à mesma distância da borda visível (a câmera não muda) e ele
         * entra andando como no console. O valor pode passar de $1FF: o
         * $B538 continua escondendo o objeto (faixa $40..$1FF) até ele andar
         * para dentro. Com wide 0, o X é exatamente o do script (paridade). */
        ga_write16(m, a0 + 0x1C, (u16)(x + (u16)ga_wide_xoff(m)));
        ga_write16(m, a0 + 0x08, ga_read16(m, a3)); a3 += 2;
        ga_write16(m, a0 + 0x06, ga_read16(m, a3)); a3 += 2;
        {
            /* $136AC: d2 = 0, d3 = -8 (moveq sinalizado) */
            u16 g = ga_stage_bfd6(m, a0, 0, -8, NULL, NULL, NULL);
            u16 d0 = (u16)(ga_read16(m, a0 + 0x20) -
                           ga_read16(m, 0xFFC20C));
            ga_write16(m, a0 + 0x24, g);                     /* $136BC */
            d0 = (u16)(d0 + (u16)(g - 0x8000) + 0x80);       /* $136C0-$C6 */
            ga_write16(m, a0 + 0x18, d0);                    /* $136CA */
        }
        m->spawner_objects++;
        if (d7 <= 1)
            break;
        d7--;
    }
}

/* $135E2: gatilho ($C210 casa com o word do script $C26E) + $13634: processa
 * o primeiro slot ativo de $C27A. */
void ga_stage_spawner(GaMachine *m) {
    m->spawner_runs++;

    {
        u32 a6 = ga_read32(m, 0xFFC26E);
        if (ga_read16(m, a6) == ga_read16(m, 0xFFC210)) {
            u32 a2;
            u16 count;
            u16 d1 = 0;
            a6 += 2;                                     /* $135F6 */
            count = ga_read16(m, a6); a6 += 2;           /* $135F8 */
            ga_write32(m, 0xFFC26E, a6);                 /* $135FA */
            a2 = ga_read32(m, 0x37AEEu + (u32)count * 4u);   /* $13606 */
            count = ga_read16(m, a2); a2 += 2;           /* $1360A */
            for (;;) {                                   /* $1360E */
                u32 slot = stage_spawner_slot(m);
                ga_write32(m, slot, ga_read32(m, a2));   /* $13612 */
                a2 += 4;
                d1++;
                if (count == 0)
                    break;
                count--;
            }
            ga_write16(m, 0xFFC272,
                       (u16)(ga_read16(m, 0xFFC272) + d1));  /* $1361A */
            m->spawner_waves++;
        }
    }

    {   /* $13634: slots ativos */
        u32 a2 = 0xFFC27A;
        int d2;
        m->d2_sobra = 0xFFFF;                /* $13640 dbra: nenhum slot -> $FFFF */
        for (d2 = 3; d2 >= 0; d2--, a2 += 4) {
            u32 a3 = ga_read32(m, a2);
            if (a3 == 0)
                continue;
            m->d2_sobra = (u16)d2;            /* saiu do dbra neste slot */
            if (m->ram[0xC2A3] != 0)                     /* $13646 */
                return;
            /* $1364E tst.b (a3): a3 é o script da onda NA ROM ($37xxx). O port
             * lia m->ram[a3 & $FFFF] (RAM $7xxx): uma onda com o 1º byte $FF
             * (entra mesmo com inimigos vivos) esperava a onda anterior morrer. */
            if (ga_read8(m, a3) == 0) {
                s16 c26c = (s16)ga_read16(m, 0xFFC26C);
                if (c26c > 0)
                    return;                              /* $13658 */
                if (c26c < 0)
                    ga_write16(m, 0xFFC26C, 0);          /* $1365A */
            }
            ga_write32(m, a2, 0);                        /* $13660 */
            ga_write16(m, 0xFFC272,
                       (u16)(ga_read16(m, 0xFFC272) - 1));   /* $13662 */
            stage_spawn_wave(m, a3);                     /* $13666 */
            m->d2_sobra = 0;                  /* $136AA moveq #0,d2 por objeto */
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* $23DA — máquina de estados do stage (fim de onda / chefe / vitória) */
/* ------------------------------------------------------------------ */

/* $2B42: fill da VRAM $C000 (plano A, 0x2000 bytes) com 0. */
void ga_stage_plan_a_fill(GaMachine *m) {
    ga_vdp_fill(m, 0x40000003u, 0x2000, 0);
}

/* $F410 com o comando do plano B: sobe $1000 words de $FF0000 para a VRAM
 * $6000 (o $B100 do fim de fase usa isto depois do letreiro). */
void ga_stage_plan_b_upload(GaMachine *m) {
    ga_stage_dma_ram(m, 0x60000003u, 0xFF0000, 0x1000);
}

/* $2FA2: fade da CRAM por passos — d0+1 cores a partir de $C000+d1 (alvo) e
 * $C080+d1 (corrente, que é quem anda), d2 passos por passada, 8 passadas,
 * 1 VBlank por passo ($CBE com d0=1). Cada passo aproxima a cor de $C080 da
 * de $C000 em 1 unidade por canal ($2/$20/$200). O $8162 (saída do stage)
 * usa d0=$F (16 cores), d1=0, d2=4: o palette do chefe apaga até o preto. */
void ga_stage_palette_fade(GaMachine *m, u16 d0, u16 d1, u16 d2) {
    /* $2FA2..$2FAE: a0 = $C000+d1, a1 = $C080+d1; $2FCC reusa d1 como contador */
    ga_fade_core(m, d0, 0xFFC000u + d1, 0xFFC080u + d1, (u8)d2);
}

/* $2324: escreve o comando d7 na porta de controle e 13 words de 0. */
static void stage_vdp_clear_block(GaMachine *m, u32 d7) {
    int i;
    ga_vdp_ctrl(m, (u16)(d7 >> 16));
    ga_vdp_ctrl(m, (u16)d7);
    for (i = 0; i < 13; i++)
        ga_vdp_data(m, 0);
}

/* $1170/$1196: continuam a fase (próxima cena). O `$354E` (wipe $855E) já
 * está em ga_objects.c; aqui vai a máquina de estados do $23DA. */
static void stage_scene_exit(GaMachine *m) {
    /* $1170: fim do stage (música $E0, modo $1C e wipe). */
    ga_stage_sound_cmd(m, 0xE0);
    ga_write16(m, 0xFFC170, 0x001C);
    ga_vdp_ctrl(m, 0xC03E);                    /* $117C: CRAM $0000 = 0 */
    ga_vdp_ctrl(m, 0x0000);
    ga_vdp_data(m, 0);
    ga_wipe_start_color(m, 0x200F);            /* $118E/$1192 bra $354E */
}

/* $1196: próxima cena (modo $0C de novo, $FE2C++ & 7, wipe). Chamada também
 * pelo estado $70 do jogador ($8162) quando o letreiro do chefe termina. */
void ga_stage_next_scene(GaMachine *m) {
    ga_stage_sound_cmd(m, 0xE0);
    ga_write16(m, 0xFFC170, 0x000C);
    ga_write16(m, 0xFFFE2C,
               (u16)((ga_read16(m, 0xFFFE2C) + 1) & 7));
    ga_vdp_ctrl(m, 0xC03E);                    /* $11AC: CRAM $0000 = 0 */
    ga_vdp_ctrl(m, 0x0000);
    ga_vdp_data(m, 0);
    ga_wipe_start_color(m, 0x200F);            /* $11BE/$11C2 bra $354E */
}

/* $2C08: preenche um bloco de VRAM com zeros (d6+1 words x d5+1 linhas). */
static void stage_vram_fill_rows(GaMachine *m, u32 cmd, u16 words, u16 rows) {
    u16 r, c;
    for (r = 0; r <= rows; r++) {
        ga_vdp_ctrl(m, (u16)(cmd >> 16));
        ga_vdp_ctrl(m, (u16)cmd);
        for (c = 0; c <= words; c++)
            ga_vdp_data(m, 0);
        cmd += 0x800000u;
    }
}

/* $25F4: "corte de câmera" do gate 4 — sobe a arte $2E6C0, faz o clarão
 * ($2E676 <-> zeros, sfx $AC, 6 passadas) e no fim LIMPA o $C2A2 (bit0
 * inclusive) e o $C200 bit0: é o que solta a câmera depois da onda. */
static void stage_23da_camera_cut(GaMachine *m) {
    u8 old;
    if (m->ram[0xC104] & 0x08) {               /* $25F4: demo */
        m->ram[0xC2B6] |= 0x01;
        return;                                /* $2602 bra $241E (rts) */
    }
    old = m->ram[0xC2A3];
    m->ram[0xC2A3] = (u8)(old | 0x80);
    if (!(old & 0x80)) {                       /* $2606 init */
        u32 p;
        m->ram[0xC2B6] &= (u8)~0x01;
        ga_vdp_ctrl(m, 0x6760);                /* $261A: VRAM $67600000 */
        ga_vdp_ctrl(m, 0x0000);
        ga_stage_nemesis_to_vdp(m, 0x2E6C0);   /* $2624 */
        m->ram[0xC2A5] = 6;                    /* $262A */
        p = 0x2E6B6;
        ga_queue_cram(m, &p);                  /* $2636 bra $2D6E (fila $C080) */
        return;
    }
    /* $263A */
    if (m->ram[0xC104] & 0x08) {
        m->ram[0xC2B6] |= 0x01;
        goto l_26be;
    }
    if (m->ram[0xC2A4]-- != 0)                 /* $264A subq.b / $264E bcc: só no empréstimo */
        return;
    if (m->ram[0xC2B6] & 0x01) {               /* $2652 */
        u32 p;
        m->ram[0xC2B6] &= (u8)~0x01;
        ga_vdp_ctrl(m, 0x6760);
        ga_vdp_ctrl(m, 0x0000);
        ga_stage_nemesis_to_vdp(m, 0x2E6C0);
        p = 0x2E6B6;
        ga_queue_cram(m, &p);                  /* $2680 bsr $2D6E (fila $C080) */
    }
    m->ram[0xC2A4] = 7;                        /* $2688 */
    m->ram[0xC2A3] ^= 0x01;                    /* $269E eori */
    if (m->ram[0xC2A3] & 0x01) {               /* $26AE */
        ga_row_copy_words(m, 0x433A0003u, m->rom + 0x2E676, 8, 4);
        ga_sound_sfx(m, 0xAC);                 /* $26BA bra $34C8 */
    } else {
        stage_vram_fill_rows(m, 0x433A0003u, 7, 3);   /* $2C08 */
    }
l_26be:
    m->ram[0xC2A5]--;
    if (m->ram[0xC2A5] != 0)
        return;
    m->ram[0xC2A2] = 0;                        /* $26CA clr.l $C2A2..$C2A5 */
    m->ram[0xC2A3] = 0;
    m->ram[0xC2A4] = 0;
    m->ram[0xC2A5] = 0;
    m->ram[0xC200] &= (u8)~0x01;               /* $26CE: solta a câmera */
}

/* $2442/$2468/$24DA: jogador vivo "sai" (estado $70) e a arte do chefe
 * ($7EC7A -> VRAM $1900 + paleta $38584) entra antes do confronto. A arte só
 * sobe quando os jogadores ATIVOS chegaram ao estado $70 (o $2496/$24A6
 * compara o byte cru, sem máscara). */
static void stage_23da_clear_players(GaMachine *m) {
    if (m->ram[0xC105] & 0x02) {
        u8 st = (u8)(m->ram[0xD042] & 0x7F);
        if (st != 0x70 && st == 0) {
            m->ram[0xD042] = 0x70;               /* $245C */
            ga_write16(m, 0xFFD05E, 0x00C0);
        }
    }
    if (!(m->ram[0xC105] & 0x10)) {
        /* $24DA: sem P2, basta o P1 no $70 */
        if (m->ram[0xD042] != 0x70)
            return;
    } else {
        u8 st = (u8)(m->ram[0xD0C2] & 0x7F);
        if (st != 0x70 && st == 0) {
            m->ram[0xD0C2] = 0x70;               /* $2482 */
            ga_write16(m, 0xFFD0DE, 0x0190);
        }
        if (m->ram[0xD0C2] != 0x70)              /* $24A6 */
            return;
        if ((m->ram[0xC105] & 0x02) && m->ram[0xD042] != 0x70)   /* $2496 */
            return;
    }
    ga_vdp_ctrl(m, 0x5900);                      /* $24B4: VRAM $1900 */
    ga_vdp_ctrl(m, 0x0000);
    ga_stage_nemesis_to_vdp(m, 0x7EC7A);         /* $24BE */
    {
        u32 p = 0x38584;                         /* $24C4: paleta */
        ga_queue_cram(m, &p);
    }
    m->ram[0xC2A2] |= 0x08;                      /* $24CE */
    ga_stage_plan_a_fill(m);                     /* $24D4 bra $2B42 */
}

/* $24E4/$2558: vitória — se os jogadores ativos terminaram ($41 bit6),
 * o chefe ($D100/$D180 tipo $2B, $D200/$D280 tipo $2C/$2D) entra. */
static void stage_23da_victory(GaMachine *m) {
    if (m->ram[0xC105] & 0x02) {                 /* $24E4: P1 */
        if (m->ram[0xD041] & 0x08) {
            if (!(m->ram[0xC105] & 0x10) || (m->ram[0xD0C1] & 0x08))
                m->ram[0xD041] |= 0x20;          /* $2504 */
        }
    }
    if (m->ram[0xC105] & 0x10) {                 /* $250A: P2 */
        if (m->ram[0xD0C1] & 0x08) {
            if (!(m->ram[0xC105] & 0x02) || (m->ram[0xD041] & 0x08))
                m->ram[0xD0C1] |= 0x20;          /* $252A */
        }
    }
    {
        u16 d0 = 0, d1 = 0;
        if (m->ram[0xC105] & 0x02) {
            d0 = (m->ram[0xD041] & 0x40) ? 1 : 0;
        } else {
            d0 = 1;
        }
        if (m->ram[0xC105] & 0x10) {
            d1 = (m->ram[0xD0C1] & 0x40) ? 2 : 0;
        } else {
            d1 = 2;
        }
        if ((d0 | d1) == 3) {                    /* $2558 */
            ga_write8(m, 0xFFD100, 0x2B);        /* $2560 */
            ga_write16(m, 0xFFD11C, 0x00F0);
            ga_write8(m, 0xFFD180, 0x2B);
            ga_write16(m, 0xFFD19C, 0x015C);
            ga_write8(m, 0xFFD200, 0x2C);
            ga_write8(m, 0xFFD280, 0x2D);
            ga_write32(m, 0xFFC2A2, 0);          /* $2584 */
            ga_stage_sound_cmd(m, 0x8D);         /* $2588 */
        }
    }
}

/* $2590: fim da fase (cena 7 -> modo $24; BEGINNER -> $2420; senão $28). */
static void stage_23da_scene_end(GaMachine *m) {
    if (m->ram[0xFE2D] == 7) {           /* $2590 */
        ga_write16(m, 0xFFC170, 0x0024);
        ga_write32(m, 0xFFC2A2, 0);
        ga_stage_sound_cmd(m, 0xE0);
        {
            u32 d1 = 0x0EEE0EEEu;
            int i;
            for (i = 0; i < 0x20; i++)
                ga_write32(m, 0xFFC000 + i * 4, d1);
        }
        ga_stage_palette_fade(m, 0x3F, 0, 0x0A); /* $25BA..$25C4 bsr $2FA2 (d2 = $A) */
        return;
    }
    if (m->ram[0xC104] & 0x04) {                 /* $25CE btst #2 / beq $2420 (BEGINNER → modo 10) */
        ga_write16(m, 0xFFC170, 0x0028);
        ga_write16(m, 0xFFFE2C, 0);
        ga_write32(m, 0xFFC2A2, 0);
        ga_stage_sound_cmd(m, 0xE0);
        ga_fade_to_black(m);                     /* $3068 */
        return;
    }
    ga_write32(m, 0xFFC2A2, 0);                  /* $2420 clr.l */
    stage_scene_exit(m);                         /* $2424 bra $1170 */
}

/* $23DA: chamada a cada quadro do stage (antes do quadro de jogo). A ordem
 * é a do original: bit7 (corte de câmera), demo, bit6 ($1170), bit5 ($2428,
 * que SÓ no $FE2D == 5 cai no $2438: bit3 -> $24E4, senão $2442) e bit4
 * ($2590). Sem nenhum desses bits o $23DA é um rts — o $2442 não roda por
 * conta própria (era o desvio que faltava para o chefe da cena 5). */
void ga_stage_states(GaMachine *m) {
    u16 remaining;
    if (!(m->ram[0xC2A2] & 0x01))
        return;
    if (ga_read16(m, 0xFFC272) != 0)
        return;
    remaining = ga_read16(m, 0xFFC26C);
    if (remaining != 0)                          /* $23E8 tst.w / bne $241E */
        return;
    if (m->ram[0xC2A2] & 0x80) {                 /* $25F4: corte de câmera */
        stage_23da_camera_cut(m);
        return;
    }
    if (m->ram[0xC104] & 0x08)                   /* $23F8: demo */
        return;
    if (m->ram[0xC2A2] & 0x40) {                 /* $2420 */
        ga_write32(m, 0xFFC2A2, 0);
        stage_scene_exit(m);                     /* $1170 */
        return;
    }
    if (m->ram[0xC2A2] & 0x20) {                 /* $2428 */
        if (m->ram[0xFE2D] != 5) {
            ga_write32(m, 0xFFC2A2, 0);
            ga_stage_next_scene(m);              /* $1196 */
            return;
        }
        if (m->ram[0xC2A2] & 0x08) {             /* $2438 -> $24E4 */
            stage_23da_victory(m);
            return;
        }
        stage_23da_clear_players(m);             /* $2442/$24DA */
        return;
    }
    if (m->ram[0xC2A2] & 0x10) {                 /* $2590 */
        stage_23da_scene_end(m);
        return;
    }
}

/* $20F0 — créditos/continue: com $C105 bit2 (P1) ou bit0+bit5 (P2) e
 * créditos em $FE34, o Start decrementa o crédito e ressuscita o jogador
 * ($21C4/$2214); o contador $C106/$C10A leva ao fim de jogo ($216E). */
void ga_stage_credits(GaMachine *m) {
    /* P1: bit2 ligado, bit3 desligado */
    if ((m->ram[0xC105] & 0x04) && !(m->ram[0xC105] & 0x08)) {
        if (m->ram[0xFE34] == 0) {
            m->ram[0xC105] |= 0x08;              /* $216E */
            m->ram[0xC105] &= (u8)~0x04;
            if ((m->ram[0xC105] & 0x01) && !(m->ram[0xC105] & 0x40)) {
                m->ram[0xC108] = 0x12;
                ga_vdp_clear_screen(m);          /* $2B42 (aprox.) */
                ga_hud_setup(m);
            } else {
                ga_write16(m, 0xFFC170, 0x0040);
            }
            return;
        }
        if (m->ram[0xC177] & 0x80) {             /* $21C4: continue */
            if (m->ram[0xC107] != 0) {
                m->ram[0xC105] |= 0x08;
                m->ram[0xC105] &= (u8)~0x04;
                ga_write16(m, 0xFFC170, 0x0040);
                return;
            }
            m->ram[0xFE34]--;                    /* $21CE */
            m->ram[0xC105] |= 0x02;
            m->ram[0xC105] &= (u8)~0x04;
            m->ram[0xD000] = 0x08;               /* $21DA: ressuscita o P1 */
            ga_write16(m, 0xFFD042, 0x5C00);
            ga_write16(m, 0xFFFE7C, 0x0300);
            ga_write16(m, 0xFFD008, 0x05A0);
            stage_vdp_clear_block(m, 0x4C1E0003u);   /* $21F2-$220C */
            stage_vdp_clear_block(m, 0x4D040003u);
            stage_vdp_clear_block(m, 0x4C840003u);
            return;
        }
        if ((m->ram[0xC17B] & 0x20) && !(m->ram[0xC17B] & 0x1F)) {
            m->ram[0xC106]--;                    /* $2122 */
            if (m->ram[0xC106] == 0) {
                m->ram[0xC105] |= 0x08;
                m->ram[0xC105] &= (u8)~0x04;
                ga_write16(m, 0xFFC170, 0x0040);
            }
        }
    }
    /* P2: bit0 + bit5, sem bit6 */
    if ((m->ram[0xC105] & 0x01) && (m->ram[0xC105] & 0x20) &&
        !(m->ram[0xC105] & 0x40)) {
        if (m->ram[0xFE34] == 0) {
            m->ram[0xC105] |= 0x40;              /* $21A2 */
            m->ram[0xC105] &= (u8)~0x20;
            if (!(m->ram[0xC105] & 0x08)) {
                m->ram[0xC10C] = 0x12;
                ga_vdp_clear_screen(m);
                ga_hud_setup(m);
            }
            return;
        }
        if (m->ram[0xC179] & 0x80) {             /* $2214: continue P2 */
            if (m->ram[0xC10B] != 0) {
                m->ram[0xC105] |= 0x40;
                m->ram[0xC105] &= (u8)~0x20;
                return;
            }
            m->ram[0xFE34]--;
            m->ram[0xC105] |= 0x10;
            m->ram[0xC105] &= (u8)~0x20;
            m->ram[0xD080] = 0x08;
            ga_write16(m, 0xFFD0C2, 0x5C00);
            ga_write16(m, 0xFFFE8C, 0x0300);
            ga_write16(m, 0xFFD088, 0x05D0);
            stage_vdp_clear_block(m, 0x4CB20003u);
            stage_vdp_clear_block(m, 0x4D320003u);
            stage_vdp_clear_block(m, 0x4C1E0003u);
            return;
        }
        if ((m->ram[0xC17B] & 0x20) && !(m->ram[0xC17B] & 0x1F)) {
            m->ram[0xC10A]--;                    /* $2164 */
            if (m->ram[0xC10A] == 0) {
                m->ram[0xC105] |= 0x40;
                m->ram[0xC105] &= (u8)~0x20;
            }
        }
    }
}

/* $114C: o quadro de jogo (câmera, objetos, alvos, câmera de novo). */
void ga_stage_frame(GaMachine *m) {
    m->stage_frame_runs++;
    ga_stage_camera_script(m);                 /* $1B8C */
    ga_stage_objects_run(m);                   /* $B662 */
    ga_stage_targets_enemies(m);               /* $C2C2 */
    ga_stage_targets_players(m);               /* $C0EC */
    ga_stage_camera(m);                        /* $D86 */
    /* $872C: rts */
}

/* $11D2: arte fixa + spawn dos jogadores + fade/wipe + HUD. É a cauda comum
 * do init do modo 3 ($1116 chama $13DA e cai aqui) e do init do modo 4
 * ($1952 jsr $11D2 depois do $13E0). */
void ga_stage_art_setup(GaMachine *m) {
    /* $11D6: BEGINNER na cena 2 -> tabela de objetos alternativa */
    if ((m->ram[0xC104] & 0x04) && m->ram[0xFE2D] == 2)
        ga_write32(m, 0xFFC26E, 0x00037ACCu);

    /* $11EA-$1220: arte fixa do stage */
    ga_vdp_ctrl(m, 0x6A80);                    /* $17426 -> VRAM $AA80 */
    ga_vdp_ctrl(m, 0x0002);
    ga_stage_nemesis_to_vdp(m, 0x17426);
    ga_vdp_ctrl(m, 0x6C20);                    /* $174D4 -> VRAM $AC20 */
    ga_vdp_ctrl(m, 0x0002);
    ga_stage_nemesis_to_vdp(m, 0x174D4);
    ga_vdp_ctrl(m, 0x7000);                    /* $7FAB6 -> VRAM $B000 */
    ga_vdp_ctrl(m, 0x0002);
    ga_write16(m, 0xFFC110, 0x0580);           /* $1220: base da fonte */
    ga_stage_nemesis_to_vdp(m, 0x7FAB6);
    ga_stage_nemesis_to_ram(m, 0x7A25A, 0xFF8000);   /* $123E bsr $2E72 */

    if (ga_read16(m, 0xFFFE2C) == 7) {         /* $1242 */
        ga_write32(m, 0xFFC27A, 0x00038308u);
        ga_write32(m, 0xFFC27E, 0x00038316u);
        ga_write16(m, 0xFFC272, 0x0002);       /* $125A */
        ga_stage_spawner(m);                   /* $1260 jsr $135E2: entra o chefe final */
    }

    ga_write32(m, 0xFFC246, 0);                /* $1266 clr.l $C246 */
    ga_stage_spawn_players(m, 0x0068);         /* $126C/$1270 bsr $12E0 */
    ga_vblank_mode3(m);                        /* $1270 bsr $13CC (1 passada) */
    ga_stage_font_setup(m, 0x2001);            /* $1274 d1 = $2001 -> $36F0 */
    ga_vdp_ctrl(m, 0x8730);                    /* $127C: R7 = $30 (backdrop) */
    stage_vblank_shadow(m, 1);                 /* $1288 bsr $2C7C */
    ga_cram_lerp(m);                           /* $128C bsr $2FBE */
    ga_stage_wipe_full(m);                     /* $1290 bsr $3506 */
    ga_stage_hud_setup(m);                     /* $1294 jmp $1ECE */
}

static void ga_stage_build(GaMachine *m) {
    ga_stage_init(m);                          /* $11CE bsr $129A */
    ga_scene_load(m);                          /* $11D2 bsr $13DA */
    ga_stage_art_setup(m);                     /* $11D6..$1294 */
}

/* ------------------------------------------------------------------ */
/* $1116 — modo 3                                                      */
/* ------------------------------------------------------------------ */

/* $26D6: pausa (Start). Devolve 1 se o jogo está pausado ($C175 != 0). */
static int ga_stage_pause_check(GaMachine *m) {
    int hit = 0;
    if ((m->ram[0xC105] & 0x02) && (m->ram[0xC177] & 0x80))
        hit = 1;
    else if ((m->ram[0xC105] & 0x10) && (m->ram[0xC179] & 0x80))
        hit = 1;
    if (hit) {
        m->ram[0xC175] = (u8)~m->ram[0xC175];                  /* $26F8 not.b */
        /* $26FC..$2708 → $32FC: Z80 $1C0B = 1 ao pausar, $80 ao sair */
        ga_write8(m, 0xA01C0B, m->ram[0xC175] ? 0x01 : 0x80);
        m->stage_pauses++;
    }
    return m->ram[0xC175] != 0;
}

void ga_mode_stage(GaMachine *m) {
    u8 was = m->ram[0xC172];
    m->ram[0xC172] = (u8)(was | 0x80);         /* $1116 bset.b #7,$C172 */
    if (!(was & 0x80)) {                       /* $111C beq -> init */
        ga_stage_build(m);
        return;
    }
    /* $1120: quadro de jogo */
    if (!ga_stage_pause_check(m)) {
        m->stage_frames++;
        ga_stage_spawner(m);                   /* $1126 jsr $135E2 */
        ga_stage_states(m);                    /* $112C bsr $23DA */
        m->stage_credits_runs++;
        ga_stage_credits(m);                   /* $1130 bsr $20F0 */
        ga_stage_frame(m);                     /* $1134 bsr $114C */
    }
    ga_wait_vblank(m);                         /* $1136 jmp $CBC */
}

/* ------------------------------------------------------------------ */
/* Modo 4 ($1808) — demo/atrativo do Stage 1 (cena 10)                 */
/*                                                                     */
/* O init ($18CC) monta os dois "gravadores" de input ($FFF0 e $FE0A), */
/* lê o roteiro do demo em $195C/$1968 pelo índice $FE08 e roda         */
/* $129A/$13E0/$11D2 (o MESMO carregador do modo 3). O quadro ($1822)   */
/* é o do stage SEM pausa e SEM créditos: $135E2/$23DA/$114C/$CBC. O    */
/* VBlank ($1980) reproduz o input gravado ($1992) e cai no $13CC.      */
/* ------------------------------------------------------------------ */

/* $18A4: inicializa o estado dos gravadores (a0 = $FFF0, a1 = $FE0A). O
 * `tst.w (a2)` do original lê $90000 (fora da ROM: aqui devolve 0) e só
 * alimenta o flag +$2, que ninguém lê — preservado por fidelidade. */
static void demo_input_init(GaMachine *m) {
    u32 a2;
    ga_write16(m, 0xFFFFFFFA, 0x00FF);           /* $18A4: +$A = $FF */
    ga_write16(m, 0xFFFFFFF8, 0x0100);           /* $18AA: +$8 = $100 */
    m->ram[0xFFF2] = 0;                          /* $18B0: +$2 = 0 */
    a2 = ga_read32(m, 0xFFFFFFF4);               /* $18B6: a2 = +$4 */
    if (ga_read16(m, a2) != 0)                   /* $18BA */
        m->ram[0xFFF2] = 1;                      /* $18BE */
    ga_write16(m, 0xFFFE0E, 0x0100);             /* $18C4: +$4(a1) = $100 */
}

/* $18CC: init do modo 4. */
static void ga_demo_init(GaMachine *m) {
    u32 off;
    u8 idx;

    m->ram[0xC1C1] &= (u8)~0x01;                 /* $18CC */
    ga_write32(m, 0xFFFFFFF4, 0x00090000u);      /* $18DA */
    ga_write32(m, 0xFFFE0A, 0x00090000u);        /* $18E2 */
    demo_input_init(m);                          /* $18EA bsr $18A4 */
    ga_write16(m, 0xFFFE8C, 0x0300);             /* $18EC */
    ga_write16(m, 0xFFFE8E, 0x3000);             /* $18F2 */
    ga_write16(m, 0xFFFE7C, 0x0300);             /* $18F8 */
    ga_write16(m, 0xFFFE7E, 0x3000);             /* $18FE */

    idx = m->ram[0xFE08];                        /* $1904/$1906 */
    {
        u32 p = 0x1968u + (u32)idx * 8u;
        ga_write32(m, 0xFFFE0A, ga_read32(m, p));       /* $1910 */
        ga_write32(m, 0xFFFE12, ga_read32(m, p + 4));   /* $1914 */
        p = 0x195Cu + (u32)idx * 4u;
        m->ram[0xFE2C] = 0;                      /* $1928 clr.w $FE2C */
        m->ram[0xFE2D] = 0;
        m->ram[0xFE2D] = ga_read8(m, p);         /* $192C */
        off = ga_read8(m, p + 1);                /* $1930/$1932 */
        m->ram[0xFE83] = ga_read8(m, p + 2);     /* $1934 */
        m->ram[0xFE80] = ga_read8(m, p + 3);     /* $1938 */
    }
    ga_write16(m, 0xFFC104, 0x8002);             /* $193C */
    ga_stage_init(m);                            /* $1946 bsr $129A */
    ga_scene_load_d0(m, off);                    /* $194E bsr $13E0 */
    ga_stage_art_setup(m);                       /* $1952 jsr $11D2 */
    ga_write16(m, 0xFFC17A, 0);                  /* $1956 clr.w $C17A */
}

/* $1834: fim do demo (roteiro esgotado) — música $E0, pede o modo 5 ($14),
 * fecha com o wipe $354E (d1 = $200F -> cor $855E) e limpa a paleta. */
static void ga_demo_end_scores(GaMachine *m) {
    int i;
    m->demo_ends++;
    ga_stage_sound_cmd(m, 0xE0);                 /* $1834/$1836 */
    ga_vdp_fill(m, 0x40000003u, 0x2000, 0);      /* $183A bsr $2B42 */
    ga_write16(m, 0xFFC170, 0x0014);             /* $183E: pede o modo 5 */
    ga_write32(m, 0xFFC218, 0);                  /* $1844 */
    ga_vblank_mode3(m);                          /* $1848 bsr $13CC */
    ga_vdp_ctrl(m, 0xC03E);                      /* $184C: CRAM @ $0000 */
    ga_vdp_ctrl(m, 0x0000);
    ga_vdp_data(m, 0x0000);                      /* $1856: CRAM[0] = preto */
    ga_wipe_start_color(m, 0x200F);              /* $185E bsr $354E */
    for (i = 0; i < 0x40; i++)                   /* $1866: $C000, 64 longs */
        ga_write32(m, 0xFFC000 + i * 4, 0);
    m->ram[0xC17C] |= 0x01;                      /* $1872 */
    ga_wait_vblank_n(m, 1);                      /* $1878: $CBE com d0 = 1 */
    ga_write16(m, 0xFFC104, 0);                  /* $187E */
    m->ram[0xC1C1] &= (u8)~0x01;                 /* $1882 */
}

/* $188A: o jogador apertou Start durante o demo — música $E0, pede o modo 1
 * ($4) e faz o fade $3068. */
static void ga_demo_end_title(GaMachine *m) {
    m->demo_ends++;
    ga_stage_sound_cmd(m, 0xE0);                 /* $188A/$188C */
    ga_write16(m, 0xFFC170, 0x0004);             /* $1890: pede o modo 1 */
    ga_write16(m, 0xFFC104, 0);                  /* $1896 */
    m->ram[0xC1C1] &= (u8)~0x01;                 /* $189A */
    ga_fade_to_black(m);                         /* $18A0 bra $3068 */
}

/* $1992: gravação (a0 word0 != 0) e reprodução do input do demo. O caminho
 * de gravação nunca é usado pelo jogo (o word0 de $FFF0 fica 0), mas está
 * transliterado. A reprodução lê palavras (duração<<8 | botões) do stream
 * apontado por $FE0A: enquanto a duração não zera, o input é mantido; ao
 * zerar, carrega a próxima palavra e calcula as bordas ($C177). Start do P1
 * ou do P2 pede a saída ($C104 bit5); o fim do stream ($1A00) pede o modo 5
 * ($C104 bit6). */
static void ga_demo_input_frame(GaMachine *m) {
    if (ga_read16(m, 0xFFFFF0) != 0) {           /* $1992 */
        u16 d0 = (u16)(0x0100 | m->ram[0xC176]);
        if ((u8)d0 == m->ram[0xFFFA]) {          /* $19A0 */
            u8 d1 = (u8)(m->ram[0xFFF8] + 1);
            if (d1 != 0) {                       /* $19AC */
                m->ram[0xFFF8] = d1;             /* $19B0 */
                return;                          /* $19B4 */
            }
        }
        m->ram[0xFFFA] = (u8)d0;                 /* $19B6 */
        {
            u32 a3 = ga_read32(m, 0xFFFFF4);     /* $19BA */
            ga_write16(m, a3, ga_read16(m, 0xFFFFF8));   /* $19BE */
            ga_write32(m, 0xFFFFF4, a3 + 2);     /* $19C2 */
        }
        ga_write16(m, 0xFFFFF8, d0);             /* $19C6 */
        return;
    }

    if (m->ram[0xC177] & 0x80)                   /* $19DA: Start do P1 */
        goto l_start;
    if (m->ram[0xC179] & 0x80)                   /* $19E2: Start do P2 */
        goto l_start;
    {
        u16 d2 = 0;
        u8 d0 = m->ram[0xFE0E];                  /* $19EC: byte alto de +$4 */
        u16 d1 = ga_read16(m, 0xFFFE0E);         /* $19F0 */
        d0 = (u8)(d0 - 1);                       /* $19F4 subq.b #1 */
        if (d0 != 0)                             /* $19F6 bne */
            goto l_store;
        {
            u32 a3 = ga_read32(m, 0xFFFE0A);     /* $19F8 */
            if (ga_read8(m, a3) == 0) {          /* $19FC: fim do stream */
                m->ram[0xC104] |= 0x40;          /* $1A00 */
                ga_stage_sound_cmd(m, 0xA0);     /* $1A06/$1A08 */
                return;
            }
            d0 = ga_read8(m, a3);                /* $1A0E: nova duração */
            d2 = d1;                             /* $1A10 */
            d1 = ga_read16(m, a3);               /* $1A12 */
            ga_write32(m, 0xFFFE0A, a3 + 2);     /* $1A14 */
            d2 ^= d1;                            /* $1A18 */
            d2 &= d1;                            /* $1A1A */
            m->demo_input_loads++;
        }
    l_store:
        m->ram[0xC177] = (u8)d2;                 /* $1A1C: bordas */
        ga_write16(m, 0xFFFE0E, d1);             /* $1A20 */
        m->ram[0xFE0E] = d0;                     /* $1A24: duração restante */
        m->ram[0xC176] = (u8)d1;                 /* $1A28: botões */
    }
    return;

l_start:
    m->ram[0xC104] |= 0x20;                      /* $19CC bset #5 */
    ga_stage_sound_cmd(m, 0xA0);                 /* $19D2/$19D4 jmp $345E */
}

/* $1980: VBlank do modo 4 — input do demo ($1992) + $13CC (scroll/HUD). */
void ga_vblank_mode4(GaMachine *m) {
    ga_demo_input_frame(m);                      /* $198C bsr $1992 */
    ga_vblank_mode3(m);                          /* $198E jmp $13CC */
}

/* $1808: modo 4 — demo/atrativo. */
void ga_mode_demo(GaMachine *m) {
    u8 was = m->ram[0xC172];
    m->ram[0xC172] = (u8)(was | 0x80);           /* $1808 bset.b #7,$C172 */
    if (!(was & 0x80)) {                         /* $180E beq -> init */
        m->demo_first++;
        ga_demo_init(m);
        return;
    }
    if (m->ram[0xC104] & 0x40) {                 /* $1812 -> $1834 */
        ga_demo_end_scores(m);
        return;
    }
    if (m->ram[0xC104] & 0x20) {                 /* $181A -> $188A */
        ga_demo_end_title(m);
        return;
    }
    m->demo_frames++;
    ga_stage_spawner(m);                         /* $1822 jsr $135E2 */
    ga_stage_states(m);                          /* $1828 bsr $23DA */
    ga_stage_frame(m);                           /* $182C bsr $114C */
    ga_wait_vblank(m);                           /* $1830 jmp $CBC */
}

/* ------------------------------------------------------------------ */
/* $55DE — modo $18: a tela de MAPA entre fases (ARCADE)              */
/*                                                                    */
/* O $2712 (STAGE CLEAR) incrementa $FE2C e pede o modo $18; ele       */
/* mostra o mapa com o personagem caminhando (objeto tipo 6, $5790),   */
/* o nome da fase (texto $5770[cena] pelo $2E06) e, ao fim do         */
/* contador $C180 ($2D0) ou de um botão, pede o modo $0C (a fase      */
/* seguinte). Com $FE2C == 0 (fim de jogo) pede o modo $2C.           */
/* ------------------------------------------------------------------ */

/* $5A76: copia d6+1 words de a6 para a3, avança os dois em $14 e repete
 * d5+1 vezes (o laço `dbra` aninhado do $59F0). */
static void map_copy_block(GaMachine *m, u32 a6, u32 a3, u16 d6, u16 d5) {
    int j;
    for (j = (int)d5; j >= 0; j--) {
        int i;
        u32 a4 = a3, a5 = a6;
        for (i = (int)d6; i >= 0; i--) {
            ga_write16(m, a4, ga_read16(m, a5));
            a4 += 2;
            a5 += 2;
        }
        a3 += 0x14;
        a6 += 0x14;
    }
}

/* $59F0: prepara o buffer do mapa ($FF2000). Cena 0: copia 0xAA words
 * para $C3B4 e limpa os campos de controle; cena 1: rts; cenas 2..5:
 * copia os blocos do buffer para $C3C2/$C40E/$C4A0 ($5A34). */
static void map_prepare(GaMachine *m) {
    u16 scene = ga_read16(m, 0xFFFE2C);
    if (scene == 0) {
        u32 a0 = 0xFF2000, a1 = 0xFFC3B4;
        int i;
        for (i = 0; i < 0xAA; i++, a0 += 2, a1 += 2)
            ga_write16(m, a1, ga_read16(m, a0));
        ga_write32(m, 0xFFC3DE, 0);              /* $5A10 */
        ga_write16(m, 0xFFC3E2, 0);              /* $5A12 */
        /* $5A14 lea $10(a0),a0 com a0 = $C3E2 -> $C3F2 (não $C3F4) */
        ga_write32(m, 0xFFC3F2, 0);              /* $5A18 */
        ga_write16(m, 0xFFC3F6, 0);              /* $5A1A */
        ga_write16(m, 0xFFC40C, 0);              /* $5A1C */
        ga_write16(m, 0xFFC420, 0);              /* $5A20 */
        ga_write32(m, 0xFFC430, 0);              /* $5A24 */
        return;
    }
    if (scene == 1)
        return;
    /* $5A34: as cenas 2..5 montam blocos do buffer $FF2000 em $C3C2/$C40E/
     * $C4A0 (o $5A76 copia d6+1 words e avança os dois em $14, d5+1 vezes). */
    map_copy_block(m, 0xFF200E, 0xFFC3C2, 1, 3);
    if (scene == 2)
        return;
    map_copy_block(m, 0xFF205A, 0xFFC40E, 4, 6);
    if (scene == 3)
        return;
    map_copy_block(m, 0xFF20EC, 0xFFC4A0, 1, 3);
}

/* $2E06: escreve um texto com a fonte em $C110 (bytes até $FF; $FE desce
 * uma linha). Usado com a tabela $5770[cena] (o nome da fase no mapa). */
static void map_text(GaMachine *m, u32 a6, u32 d7) {
    u16 base = ga_read16(m, 0xFFC110);
    for (;;) {
        u8 d5;
        ga_vdp_ctrl(m, (u16)(d7 >> 16));           /* $2E12 */
        ga_vdp_ctrl(m, (u16)d7);
        for (;;) {
            d5 = ga_read8(m, a6++);                /* $2E18 */
            if (d5 == 0xFF)
                return;                            /* $2E32 */
            if (d5 == 0xFE) {                      /* $2E34 */
                d7 += 0x800000u;
                break;
            }
            ga_vdp_data(m, (u16)(base + d5));      /* $2E2A */
        }
    }
}

/* $58DC: a animação da VRAM do mapa (limpa a posição antiga do boneco e
 * desloca a janela em $C328/$C330 a cada $F quadros). */
static void map_vram_step(GaMachine *m) {
    if ((s16)ga_read16(m, 0xFFC322) < 0)
        return;
    {
        u16 c = (u16)(ga_read16(m, 0xFFC322) - 1);
        ga_write16(m, 0xFFC322, c);
        if (c != 0)
            return;
        ga_write16(m, 0xFFC322, 2);
        ga_vdp_ctrl(m, (u16)(ga_read32(m, 0xFFC32C) >> 16));
        ga_vdp_ctrl(m, (u16)ga_read32(m, 0xFFC32C));
        ga_vdp_data(m, 0);
        ga_write16(m, 0xFFC32C, (u16)(ga_read16(m, 0xFFC32C) + 2));   /* $58FE addq.w #2 */
        {
            u16 d = (u16)(ga_read16(m, 0xFFC332) - 1);
            ga_write16(m, 0xFFC332, d);
            if (d != 0)
                return;
            ga_write16(m, 0xFFC332, 0x0F);
            ga_write32(m, 0xFFC328, ga_read32(m, 0xFFC328) + 0x01000000u);
            ga_write32(m, 0xFFC32C, ga_read32(m, 0xFFC328));
            d = (u16)(ga_read16(m, 0xFFC330) - 1);
            ga_write16(m, 0xFFC330, d);
            if (d == 0)
                ga_write16(m, 0xFFC322, 0xFFFF);
        }
    }
}

/* $55DE — modo $18. */
void ga_mode_map(GaMachine *m) {
    u8 was = m->ram[0xC172];
    m->ram[0xC172] = (u8)(was | 0x80);
    if (!(was & 0x80)) {
        u32 i;
        stage_vblank_shadow(m, 0);               /* $563A */
        ga_vdp_clear_screen(m);                  /* $563E */
        ga_objects_clear(m);                   /* $5642 */
        stage_clear_c000(m);                     /* $5646 */
        for (i = 0; i < 0x80; i++)               /* $564A-$5652 */
            ga_write32(m, 0xFFC320 + i * 4, 0);
        ga_vdp_ctrl(m, 0x6000);                  /* $5656: VRAM $0000 */
        ga_vdp_ctrl(m, 0x0000);
        ga_stage_nemesis_to_vdp(m, 0x14454);     /* $5666 */
        ga_vdp_ctrl(m, 0x7000);                  /* $566A: VRAM $B000 */
        ga_vdp_ctrl(m, 0x0002);
        ga_write16(m, 0xFFC110, 0x2580);         /* $5674 */
        ga_stage_nemesis_to_vdp(m, 0x7F852);     /* $5680 */
        {                                        /* $5686: RLE -> VRAM */
            static u8 nbuf[0x8000];
            u32 pos = 0x14338;
            ga_plane_words_decode(m, &pos, 0x0100, &m->ram[0x2000], 0x1000);   /* a1 = $FF2000 como na ROM */
            ga_row_copy_words(m, 0x61840003u, &m->ram[0x2000], 0x0C, 0x15);   /* dbra: $0B/$14 + 1 */
        }
        {                                        /* $569E: RLE -> $FF2000 */
            u32 pos = 0x143D6;
            ga_plane_words_decode(m, &pos, 0x0100, &m->ram[0x2000], 0x1000);
        }
        ga_write16(m, 0xFFC322, 2);              /* $56B2 */
        ga_write32(m, 0xFFC328, 0x419E0003u);    /* $56B8 */
        ga_write32(m, 0xFFC32C, 0x419E0003u);    /* $56C0 */
        ga_write16(m, 0xFFC330, 0x000B);         /* $56C6 */
        ga_write16(m, 0xFFC332, 0x000F);         /* $56CC */
        map_prepare(m);                          /* $56D2 */
        ga_write32(m, 0xFFC336, 0x46180003u);    /* $56D6 */
        ga_write32(m, 0xFFC33A, 0xFFFFC466u);    /* $56DE */
        ga_write16(m, 0xFFC33E, 3);              /* $56E6 */
        ga_write16(m, 0xFFC340, 0);              /* $56EC */
        ga_vdp_ctrl(m, 0x8700);                  /* $56F2: R7 = 0 */
        m->ram[0xC11D] &= (u8)~0x81;             /* $56FA: R12 hscroll */
        ga_vdp_ctrl(m, (u16)(((u16)m->ram[0xC11C] << 8) | m->ram[0xC11D]));
        ga_cram_lerp(m);                         /* $56FE */
        ga_stage_font_setup(m, 0x2001);          /* $5702 */
        {                                        /* $570E: fila $1441A */
            u32 p = 0x1441A;
            ga_queue_ram(m, &p);
        }
        ga_cram_lerp(m);                         /* $5718 */
        stage_vblank_shadow(m, 1);               /* $571C */
        ga_stage_wipe_full(m);                   /* $5720 */
        {                                        /* $5728: bloco $255E */
            u32 d7 = 0x419E0003u;
            int r, c;
            for (r = 0; r <= 0x14; r++) {
                ga_vdp_ctrl(m, (u16)(d7 >> 16));
                ga_vdp_ctrl(m, (u16)d7);
                for (c = 0; c <= 0x0E; c++)
                    ga_vdp_data(m, 0x255E);
                d7 += 0x800000u;
            }
        }
        {                                        /* $573A: nome da fase */
            u16 scene = ga_read16(m, 0xFFFE2C);
            u32 a6 = ga_read32(m, 0x5770u + (u32)scene * 4u);
            map_text(m, a6, 0x619E0003u);
        }
        ga_write16(m, 0xFFC180, 0x02D0);         /* $5754 */
        m->ram[0xD000] = 6;                      /* $575A: objeto tipo 6 */
        ga_stage_sound_cmd(m, (ga_read16(m, 0xFFFE2C) == 0) ? 0x8D : 0x8C);
        return;                                  /* $576A */
    }

    {   /* $55E6: contador; botão só sai quando a cena != 0 */
        u16 c = (u16)(ga_read16(m, 0xFFC180) - 1);
        ga_write16(m, 0xFFC180, c);
        if (c != 0) {
            if (ga_read16(m, 0xFFFE2C) == 0 ||
                !(m->ram[0xC177] & 0x70)) {
                map_vram_step(m);                /* $55FC */
                ga_objects_run(m);               /* $5600 jsr $B638 */
                ga_wait_vblank(m);               /* $5606 */
                return;
            }
        }
    }

    /* $560A: fim — música $E0, wipe, limpa e pede a próxima fase */
    ga_stage_sound_cmd(m, 0xE0);
    ga_wipe_start_color(m, 0xFFFF);              /* $5612: d1 = sobra de $58DC/$B638/$345E ($FFFF: medido pelo agente C, cadeia 9→mapa→11 com paridade) */
    ga_objects_clear(m);                       /* $5616 */
    stage_clear_c000(m);                         /* $561A */
    ga_write16(m, 0xFFC170,
               (ga_read16(m, 0xFFFE2C) == 0) ? 0x002C : 0x000C);   /* $561E */
    if (ga_read16(m, 0xFFFE2C) == 0) {
        ga_write16(m, 0xFFFE76, (u16)(ga_read16(m, 0xFFFE76) + 1));
        ga_write16(m, 0xFFFE7A, (u16)(ga_read16(m, 0xFFFE7A) + 1));
    }
}

/* ------------------------------------------------------------------ */
/* $2712 — modo $1C: a tela de "STAGE CLEAR" (fim de fase do ARCADE)  */
/* ------------------------------------------------------------------ */

/* $2928: câmera A ($C20C) pela tabela $2940[cenas] + $C21C (parte inteira).
 * A tabela tem 8 words (cena 0 = 0). */
static void clear_camera_a(GaMachine *m) {
    u16 d0 = ga_read16(m, 0xFFFE2C);
    ga_write16(m, 0xFFC20C, ga_read16(m, 0x2940u + (u32)d0 * 2u));
    ga_write16(m, 0xFFC21C, ga_read16(m, 0xFFC20C));
}

static void clear_place_object(GaMachine *m, u32 a0, u16 d0);

/* $2950: põe o jogador em X = d0 ($2950 bsr $2960), ação $44 e reinicia a
 * animação ($863E com d0 = $44). */
static void clear_player_action(GaMachine *m, u32 a0, u16 d0) {
    clear_place_object(m, a0, d0);               /* $2950 bsr.b $2960 */
    ga_write16(m, a0 + 0x42, 0x4400);            /* $2952: +$42 = $44, +$43 = 0 */
    ga_object_anim_reset(m, a0, 0x44);           /* $295A jmp $863E */
}

/* $2960: coloca o objeto em X = d0 (lookup do chão da cena + $BFD6). */
static void clear_place_object(GaMachine *m, u32 a0, u16 d0) {
    ga_write16(m, a0 + 0x1C, d0);
    {
        u16 g = (u16)(((d0 < 0x80) ? 0 : (u16)(d0 - 0x80)) +
                      ga_read16(m, 0xFFC210));
        g = stage_ground_lookup(m, g);           /* $2964 jsr $84FA */
        ga_write16(m, a0 + 0x20, g);
    }
    {
        u16 d7 = ga_stage_bfd6(m, a0, 0, -8, NULL, NULL, NULL);  /* $2972 */
        u16 v = (u16)(ga_read16(m, a0 + 0x20) -
                      ga_read16(m, 0xFFC20C));
        ga_write16(m, a0 + 0x50, d7);            /* $297C */
        ga_write16(m, a0 + 0x52, d7);            /* $2980 */
        ga_write16(m, a0 + 0x24, d7);            /* $2984 */
        v = (u16)(v + (u16)(d7 - 0x8000) + 0x80);   /* $2988-$2992 */
        ga_write16(m, a0 + 0x18, v);
        ga_write16(m, a0 + 0x5A, (u16)(v - 0x80));  /* $2996/$299C */
    }
}

/* $28A4/$28DE: sombras tipo $1D dos jogadores (2 por jogador, enquanto o
 * contador de itens +$4 da lista do jogador não zera). */
static void clear_spawn_shadows(GaMachine *m, u32 a0, u32 a1, u16 d3, s16 d4) {
    u16 d0 = (u16)(ga_read16(m, a0 + 0x18) + d3);
    u16 d1 = (u16)(ga_read16(m, a0 + 0x1C) + (u16)d4);
    u16 d2 = (u16)(ga_read16(m, a0 + 0x20) + d3);
    int d6;
    for (d6 = 1; d6 >= 0; d6--) {                /* $28DE moveq #1,d6 */
        u32 a5;
        if (m->ram[(a1 + 4) & 0xFFFF] == 0)      /* $28F2: beq -> rts */
            return;
        m->ram[(a1 + 4) & 0xFFFF]--;
        a5 = ga_object_alloc_580(m);             /* $28FC jsr $8820 */
        ga_write8(m, a5, 0x1D);                  /* $2902 */
        ga_write16(m, a5 + 0x18, d0);            /* $2906 */
        ga_write16(m, a5 + 0x1C, d1);            /* $290A */
        ga_write16(m, a5 + 0x20, d2);            /* $290E */
        ga_write16(m, a5 + 0x24, ga_read16(m, a0 + 0x24));   /* $2912 */
        m->ram[(a5 + 0x41) & 0xFFFF] |= 0x80;    /* $2918 */
        d1 += 0x0C;                              /* $291E */
    }
}

/* $29A4: o slot 0 de $C27A recebe o descritor da cena ($29D6[cena]) — o
 * spawner cria o objeto tipo $1E do "STAGE CLEAR" a partir dele. */
static void clear_spawner_table(GaMachine *m) {
    u16 d0 = ga_read16(m, 0xFFFE2C);
    ga_write32(m, 0xFFC27A, ga_read32(m, 0x29D6u + (u32)d0 * 4u));
}

/* $2712: modo $1C — a tela de "STAGE CLEAR". O init sobe as paletas
 * ($384B4 + $29B6[cena]), a arte $7FC20 -> VRAM $7200 e $733EA -> VRAM $7460,
 * coloca os jogadores na pose $44, cria o objeto $1C (cor) e as sombras $1D,
 * roda a fonte/HUD/música $8B e o wipe $3506. A cada quadro: pausa, spawner
 * (o $1E do texto), contador $C180 com a onda limpa ($C26C == 0) e, no fim,
 * wipe $354E + $FE2C++ + modo $18 (ARCADE) / $0C (BEGINNER). */
void ga_mode_clear(GaMachine *m) {
    u8 was = m->ram[0xC172];
    m->ram[0xC172] = (u8)(was | 0x80);           /* $2712 bset.b #7,$C172 */
    if (!(was & 0x80)) {                         /* $2718 beq -> $2776 */
        u32 a0, a2;
        stage_vblank_shadow(m, 0);               /* $277A bsr $2C84 */
        stage_clear_c000(m);                     /* $277E bsr $2DA6 */
        ga_objects_clear_2(m);                   /* $2782 jsr $B42E */
        {                                        /* $2788-$2790 */
            u32 p = 0x384B4;
            ga_queue_cram(m, &p);
        }
        ga_write16(m, 0xFFC180, 0x00B4);         /* $2792 */
        {                                        /* $2798-$27A8 */
            u32 p = ga_read32(m, 0x29B6u +
                              (u32)ga_read16(m, 0xFFFE2C) * 4u);
            ga_queue_cram(m, &p);
        }
        {                                        /* $27AC/$27B0 */
            u32 p = 0x384D6;
            ga_queue_cram(m, &p);
        }
        ga_vdp_ctrl(m, 0x7200);                  /* $27B6/$27BC */
        ga_vdp_ctrl(m, 0x0000);
        ga_stage_nemesis_to_vdp(m, 0x7FC20);     /* $27C6 */
        ga_vdp_ctrl(m, 0x7460);                  /* $27CA/$27D0 */
        ga_vdp_ctrl(m, 0x0001);
        ga_stage_nemesis_to_vdp(m, 0x733EA);     /* $27DA */
        clear_camera_a(m);                       /* $27DE bsr $2928 */
        if (m->ram[0xC105] & 0x02) {             /* $27E2: P1 */
            a0 = 0xFFD000u;
            a2 = 0xFFFE7Cu;
            ga_write32(m, a0 + 0x0E, ga_read32(m, a2 + 8));   /* $27F2 */
            ga_write32(m, a0 + 0x78, ga_read32(m, a2 + 0x0C));/* $27F8 */
            ga_write16(m, a0 + 0x7C, 0x007C);                 /* $27FE */
            m->ram[(a0 + 0x44) & 0xFFFF] &= (u8)~0x01;        /* $2808 */
            clear_player_action(m, a0, 0x00E0);               /* $2804/$280E */
        }
        if (m->ram[0xC105] & 0x10) {             /* $2812: P2 */
            a0 = 0xFFD080u;
            a2 = 0xFFFE8Cu;
            ga_write32(m, a0 + 0x0E, ga_read32(m, a2 + 8));
            ga_write32(m, a0 + 0x78, ga_read32(m, a2 + 0x0C));
            ga_write16(m, a0 + 0x7C, 0x007C);
            m->ram[(a0 + 0x44) & 0xFFFF] |= 0x01;
            clear_player_action(m, a0, 0x0160);  /* $2834/$283E */
        }
        {                                        /* $2848: objeto tipo $1C */
            u32 a5 = ga_object_alloc_580(m);
            ga_write8(m, a5, 0x1C);              /* $2850 */
            clear_place_object(m, a5, 0x0120);   /* $2854/$2858 */
        }
        if (m->ram[0xC105] & 0x02)               /* $285C bsr $28A4 */
            clear_spawn_shadows(m, 0xFFD000u, 0xFFFE7Cu, 0x000C, 0x000C);
        if (m->ram[0xC105] & 0x10)
            clear_spawn_shadows(m, 0xFFD080u, 0xFFFE8Cu, 0x000C, -0x000C);
        ga_stage_objects_run(m);                 /* $2860 jsr $B662 */
        ga_hud_vblank(m);                        /* $2866 bsr $289A ($1DFE) */
        ga_vblank_stage_scrolls(m);              /* $2866 ($F56) */
        clear_spawner_table(m);                  /* $286A bsr $29A4 */
        ga_stage_font_setup(m, 0x4001);          /* $286E/$2872 bsr $36F0 */
        ga_vdp_ctrl(m, 0x8730);                  /* $2876 */
        ga_stage_sound_cmd(m, 0x8B);             /* $2882-$2888 música $8B */
        m->ram[0xC12C] = 0x8B;
        stage_vblank_shadow(m, 1);               /* $288C bsr $2C7C */
        ga_stage_wipe_full(m);                   /* $2890 bsr $3506 */
        ga_hud_setup(m);                         /* $2894 jmp $1ECE */
        return;
    }
    if (ga_stage_pause_check(m)) {               /* $2718 bsr $26D6 */
        ga_wait_vblank(m);                       /* $2746 jmp $CBC */
        return;
    }
    ga_stage_spawner(m);                         /* $271E jsr $135E2 */
    if (ga_read16(m, 0xFFC26C) == 0) {           /* $2724 */
        u16 c = (u16)(ga_read16(m, 0xFFC180) - 1);
        ga_write16(m, 0xFFC180, c);              /* $272A */
        if (c == 0) {                            /* $272E beq $274A */
            ga_stage_sound_cmd(m, 0xE0);         /* $274A */
            ga_wipe_start_color(m, 0x4001);      /* $2750/$2754 ($354E d1=$4001) */
            ga_write16(m, 0xFFFE2C,
                       (u16)((ga_read16(m, 0xFFFE2C) + 1) & 7));  /* $2758 */
            ga_write16(m, 0xFFC170,
                       (m->ram[0xC104] & 0x04) ? 0x000C : 0x0018); /* $2762 */
            stage_clear_c000(m);                 /* $2772 bra $2DA6 */
            return;
        }
    }
    ga_stage_credits(m);                         /* $2730 bsr $20F0 */
    ga_stage_objects_run(m);                     /* $2734 jsr $B662 */
    ga_stage_camera(m);                          /* $273A jsr $D86 */
    /* $2740 jsr $872C (rts) */
    ga_wait_vblank(m);                           /* $2746 jmp $CBC (o caminho normal cai aqui) */
}
