/* ga_boot.c — transliteração 68000→C do boot do Golden Axe (Fase 3).
 *
 * Endereços da ROM (`rom/Golden_Axe.bin`, CRC32 E8182B90 — o original):
 *
 *   $0004  vetor RESET -> $ABE
 *   $0078  vetor VBlank -> $C0C   ($0070 HBlank -> $BFC)
 *   $ABE   reset: TMSS, checksum, limpeza da RAM, semente em $FFFE38
 *   $B08   tela vermelha de erro de checksum
 *   $B2C   limpa $FF0000..$FFFFFB (0x3FFF longs)
 *   $B44   init do sistema: HBlank, RAM, versão, $2A98, $3332, $D0C, $326C
 *   $B7E   32 bytes de fill na VRAM $0000 (bsr $2B64)
 *   $B8C   laço principal: tranca $C170 -> $C172 e despacha o modo
 *   $BB8   16 desvios `bra.w` (tabela de modos)
 *   $CBC   espera VBlank (pede em $C183 e gira até o ISR limpar)
 *   $CCE   modo 0: letreiro SEGA; ao fim pede o modo 4
 *
 * ROM de referência: cartucho original, CRC32 E8182B90 (checksum $ED02 bate).
 * O teste do TMSS ($AC6) pula a limpeza da RAM quando o bit 6 de $A1000D está
 * ligado (reset quente).
 */
#include "ga_boot.h"
#include "ga_nemesis.h"

/* Tabela de modos ($BB8): `jsr $BB8(pc, d0.w)` com d0 = modo*4 (& $7C). */
const u32 ga_mode_addrs[17] = {
    0x000CCE, 0x003824, 0x004016, 0x001116, 0x001808, 0x005276, 0x0055DE,
    0x002712, 0x005A94, 0x004528, 0x00462C, 0x0046C2, 0x0063EC, 0x0049B2,
    0x004B64, 0x004E46,
    0x0051C6,   /* $BF8: a 17ª entrada (modo $40, GAME OVER, pedido em $219A) */
};

/* ------------------------------------------------------------------ */
/* Stubs dos subsistemas ainda não transliterados                      */
/* ------------------------------------------------------------------ */

/* $2A98: copia 108 longs de $2AAA para a RAM $F400. A rotina copiada é um
 * emissor de comandos de VDP (chamado pelo VBlank via `jsr $F400.w`). O port
 * executa o efeito dele em C (`ga_vdp_dma_burst`), mas a cópia é feita do
 * mesmo jeito: a RAM fica idêntica à do console (o oráculo de tela compara a
 * RAM inteira e executa o `jsr $F400` original). */
static void ga_install_ram_vdp_routine(GaMachine *m) {
    u32 i;
    for (i = 0; i < 0x6C * 4; i++)                 /* $2AA0 moveq #$6B / dbra */
        m->ram[(0xF400 + i) & 0xFFFF] = ga_read8(m, 0x2AAA + i);
    m->ram_vdp_routine_installed = 1;
}

/* $331E: limpa os 8 KiB do espaço do Z80 (d0 = $1FFF -> 0x2000 bytes). */
static void ga_z80_clear(GaMachine *m) {
    u32 i;
    for (i = 0; i < 0x2000; i++)
        m->z80_space[i] = 0;
}

/* $3332: reseta o barramento Z80, sobe o driver de som (0xDF8 bytes de
 * $1D2F0 para $A00000), zera $C120/$C126/$C128 e configura as portas
 * $A01C00..$A01C07 (inclui o código de região lido de $FE00).
 *
 * O port modela $A00000-$A01FFF como um espaço plano de 8 KiB (`z80_space`):
 * a cópia do driver é real e os comandos de som chegam aos endereços que o
 * driver lê. O que falta para o som sair é executar o Z80 (ver docs). */
static void ga_sound_io_init(GaMachine *m) {
    u32 i;
    u8 region;

    ga_write16(m, 0xFFC120, 0);
    ga_write32(m, 0xFFC128, 0);
    ga_write8(m, 0xFFC126, 0);

    ga_write16(m, 0xA11100, 0x0100);      /* $333E: pede o barramento Z80 */
    m->z80_bus_requests++;
    ga_write16(m, 0xA11200, 0x0000);      /* $33CA: segura o reset         */
    ga_write16(m, 0xA11200, 0x0100);      /* $33DA: solta o reset          */
    ga_z80_clear(m);                      /* $334E bsr $331E               */

    for (i = 0; i < 0xDF8; i++)           /* $3350: driver -> $A00000      */
        m->z80_space[i] = ga_read8(m, 0x1D2F0 + i);

    ga_write8(m, 0xA01C00, 0x01);         /* $3366 */
    ga_write8(m, 0xA01C01, 0x80);         /* $336E */
    ga_write8(m, 0xA01C02, 0x00);         /* $3376 */
    ga_write8(m, 0xA01C03, 0x80);         /* $337E */
    region = (u8)((m->ram[0xFE00] & 0x40) ? 0xCB : 0x00);   /* $3386-$3392 */
    ga_write8(m, 0xA01FFE, region);       /* $3392 */
    ga_write8(m, 0xA01C04, 0x80);         /* $3398 */
    ga_write8(m, 0xA01C05, 0x00);         /* $33A0 */
    ga_write8(m, 0xA01C06, 0x00);         /* $33A6 */
    ga_write8(m, 0xA01C07, 0x00);         /* $33AC */
    ga_write8(m, 0xA01C0B, 0x80);         /* $33B2 */
    ga_write8(m, 0xA11200, 0x00);         /* $33BA */
    ga_write8(m, 0xA11100, 0x00);         /* $33C2: solta o barramento     */

    m->z80_driver_loaded = 1;
    m->z80_driver_src = 0x1D2F0;
    m->z80_driver_len = 0x0DF8;
    m->z80_driver_loads++;
}

/* $3402/$340A: recarrega um banco do driver (sound test): $1EAB8 ou $1E0E8
 * para $A00F00 (0x9D0 bytes) e dispara o comando $E3. */
void ga_sound_load_driver(GaMachine *m, u32 src, u8 d7) {
    if (ga_read8(m, 0xA01C04) == 0xE3)
        return;                                   /* $341A/$3424: driver ocupado */
    if (ga_read32(m, 0xFFC128) != src) {          /* $3426 */
        u32 i;
        ga_write32(m, 0xFFC128, src);             /* $342C */
        for (i = 0; i < 0x9D0; i++)               /* $3432-$343E */
            m->z80_space[0x0F00 + i] = ga_read8(m, src + i);
    }
    ga_write8(m, 0xA00F06, d7);                   /* $3442 */
    ga_write8(m, 0xA01C06, 0xE3);                 /* $3448 moveq #$E3,d7 + $34C8 */
}

/* Sound test ($3CAC/$3CB4): opção $0F -> $340A (banco $1E0E8, d7 = $1F);
 * opção $10 -> $3402 (banco $1EAB8, d7 = $20). */
void ga_sound_bank(GaMachine *m, u8 sel) {
    if (sel == 0x0F)
        ga_sound_load_driver(m, 0x1E0E8u, 0x1F);   /* $3CAC/$3CAE */
    else
        ga_sound_load_driver(m, 0x1EAB8u, 0x20);   /* $3CB4/$3CB6 */
}

/* $3332 exposto para quem chama a rotina de novo (modo 0 e sound test). */
void ga_sound_reset(GaMachine *m) {
    ga_sound_io_init(m);
}

/* $3492: efeito sonoro (porta $A01C07) com o barramento pedido. */
void ga_sound_sfx(GaMachine *m, u8 d7) {
    ga_write16(m, 0xA11100, 0x0100);
    m->z80_bus_requests++;
    if (ga_read8(m, 0xA01C04) != 0xE3)      /* $34A8/$34B2 */
        ga_write8(m, 0xA01C07, d7);
    ga_write8(m, 0xA11100, 0x00);
}

/* $34C8: comando pela porta $A01C06 (o "outro" canal de música/efeito). */
void ga_sound_cmd6(GaMachine *m, u8 d7) {
    ga_write16(m, 0xA11100, 0x0100);
    m->z80_bus_requests++;
    if (ga_read8(m, 0xA01C04) != 0xE3)      /* $34E2/$34EC */
        ga_write8(m, 0xA01C06, d7);
    ga_write8(m, 0xA11100, 0x00);
}

/* $326C: `move.b #$40` em $A10009/$A1000B/$A1000D (direção das portas). */
static void ga_io_ports_init(GaMachine *m) {
    ga_write8(m, 0xA10009, 0x40);
    ga_write8(m, 0xA1000B, 0x40);
    ga_write8(m, 0xA1000D, 0x40);
    m->io_ports_set = 1;
}

/* ------------------------------------------------------------------ */
/* Letreiro SEGA ($234) e o pintor de linhas ($4B2/$588)               */
/* ------------------------------------------------------------------ */

/* $588: lê o cursor (x, y, base) da entrada e avança um pixel na direção.
 * A tabela de desvios de $598 cobre as 8 direções (d5 = dir, passo dir/2):
 * 0=L 1=SE 2=S 3=SO 4=O 5=NO 6=N 7=NE. Os wraps da 8x8 ajustam a base:
 * x +/- $20 (próxima linha da célula) e y +/- $180 (próxima célula). */
static void logo_dir_step(u16 dir, u16 *x, u16 *y, u16 *base) {
    static const s8 dx[8] = {  1,  1,  0, -1, -1, -1,  0,  1 };
    static const s8 dy[8] = {  0,  1,  1,  1,  0, -1, -1, -1 };
    u16 i = (u16)((dir >> 1) & 7);

    if (dx[i] > 0) {                                   /* $5C6 */
        *x = (u16)((*x + 1) & 7);
        if (*x == 0) *base = (u16)(*base + 0x20);
    } else if (dx[i] < 0) {                            /* $5E6 */
        if (*x == 0) { *x = 7; *base = (u16)(*base - 0x20); }
        else (*x)--;
    }
    if (dy[i] > 0) {                                   /* $5D6 */
        *y = (u16)((*y + 1) & 7);
        if (*y == 0) *base = (u16)(*base + 0x180);
    } else if (dy[i] < 0) {                            /* $5BA */
        if (*y == 0) { *y = 7; *base = (u16)(*base - 0x180); }
        else (*y)--;
    }
}

/* $4B2: pinta até 5 pixels em estrela a partir do cursor da entrada `e`.
 * Copia os pixels de valor 1 da arte em $FF1000 para o staging em $FF2000 e,
 * conforme o resultado, devolve a entrada à fila ($FF3100 -> entrada) ou
 * acrescenta uma nova entrada e conta em $FF3108. */
static void logo_paint(GaMachine *m, u32 e) {
    u16 dir = (u16)((ga_read16(m, e + 6) + 4) & 0x0E);
    int pass;

    m->ram[0x3112] = 0;                        /* clr.b $FF3112 */

    for (pass = 0; pass < 5; pass++) {         /* d6 = 4 -> 5 pixels */
        u16 x = ga_read16(m, e);               /* $588 */
        u16 y = ga_read16(m, e + 2);
        u16 base = ga_read16(m, e + 4);
        u32 araw, art_addr, stg_addr;
        u16 mask, imask;
        u8 art, stg;

        logo_dir_step(dir, &x, &y, &base);

        /* $512-$518: d6 = x/2 + y*4 + base (16 bits, com sinal no endereco) */
        araw = (u32)(s32)(s16)((x >> 1) + y * 4 + base);
        mask = (x & 1) ? 0x0001 : 0x0010;
        imask = (x & 1) ? 0x000F : 0x00F0;

        art_addr = (0xFF1000u + araw) & 0xFFFFFFu;   /* $51A ($FF1000 + d6) */
        stg_addr = (0xFF2000u + araw) & 0xFFFFFFu;   /* $52A ($FF2000 + d6) */

        art = ga_read8(m, art_addr);                 /* $520 */
        if ((art & imask) == mask) {                 /* $526 */
            stg = ga_read8(m, stg_addr);             /* $532 */
            if ((stg & imask) != mask) {             /* $538 */
                ga_write8(m, stg_addr, (u8)(stg | mask));             /* $53A */
                if (!(m->ram[0x3112] & 0x80)) {                       /* $53C */
                    m->ram[0x3112] |= 0x80;
                    ga_write16(m, e + 6, dir);                        /* $548 */
                    ga_write16(m, 0xFF3100, x);                       /* $552 */
                    ga_write16(m, 0xFF3102, y);
                    ga_write16(m, 0xFF3104, base);
                } else {
                    u32 a1;                                           /* $55A */
                    m->ram[0x3112] |= 0x80;
                    ga_write16(m, 0xFF3108,
                               (u16)(ga_read16(m, 0xFF3108) + 1));    /* $560 */
                    a1 = 0xFF2FF8;
                    do { a1 += 8; } while (!(ga_read16(m, a1) & 0x8000));
                    ga_write16(m, a1, x);                             /* $56E */
                    ga_write16(m, a1 + 2, (u16)(y | 0xFF00));         /* $570 */
                    ga_write16(m, a1 + 4, base);
                    ga_write16(m, a1 + 6, dir);
                }
            }
        }
        dir = (u16)(dir >= 2 ? dir - 2 : 0x000E);  /* $4EE */
    }

    if (m->ram[0x3112] & 0x80) {               /* $4CA */
        u32 i;
        m->ram[0x3112] &= (u8)~0x80;
        for (i = 0; i < 6; i++)                /* $4D4: $FF3100 -> entrada */
            m->ram[(e + i) & 0xFFFF] = m->ram[0x3100 + i];
    } else {                                   /* $4E2: entrada concluída */
        ga_write16(m, 0xFF3108, (u16)(ga_read16(m, 0xFF3108) - 1));
        ga_write16(m, e, 0xFFFF);
    }
}

/* $234: letreiro SEGA. */
void ga_sega_logo(GaMachine *m) {
    static const u16 k_logo_regs[19] = {       /* tabela $5F2 */
        0x8004, 0x8134, 0x8230, 0x832C, 0x8407, 0x8550, 0x8600, 0x8700,
        0x8800, 0x8900, 0x8A00, 0x8B00, 0x8C81, 0x8D2B, 0x8E00, 0x8F02,
        0x9011, 0x9100, 0x9200,
    };
    u32 i;

    m->sega_logo_called = 1;

    (void)ga_read16(m, 0xC00004);              /* $242: status (sem efeito) */

    /* $244-$250: limpa $FF0000..$FF3FFC (0x1000 longs) */
    for (i = 0; i < 0x1000; i++)
        ga_write32(m, 0xFF0000 + i * 4, 0);

    /* $254-$25C: 19 registradores do letreiro */
    for (i = 0; i < 19; i++)
        ga_vdp_ctrl(m, k_logo_regs[i]);

    /* $260-$26C: CRAM inteira preta (32 longs = 64 palavras) */
    ga_vdp_ctrl(m, 0xC000);
    ga_vdp_ctrl(m, 0x0000);
    for (i = 0; i < 64; i++)
        ga_vdp_data(m, 0x0000);

    /* $274-$27C: VSRAM (1 long) */
    ga_vdp_ctrl(m, 0x4000);
    ga_vdp_ctrl(m, 0x0010);
    ga_vdp_data(m, 0x0000);
    ga_vdp_data(m, 0x0000);

    /* $27E-$29E: fill da VRAM inteira ($FFFF -> 65535 bytes) */
    ga_vdp_ctrl(m, 0x8F01);
    ga_vdp_ctrl(m, 0x93FF);
    ga_vdp_ctrl(m, 0x94FF);
    ga_vdp_ctrl(m, 0x9780);
    ga_vdp_ctrl(m, 0x4000);
    ga_vdp_ctrl(m, 0x0080);
    ga_vdp_data(m, 0x0000);
    ga_vdp_ctrl(m, 0x8F02);

    /* $2A2-$2AC: Nemesis de $650 (49 células = 1568 B) -> $FF1000 */
    ga_nemesis_ram_table(m, 0x650);   /* $2F1C: tabela em $C900 */
    m->nemesis_error = ga_nemesis_decode(m->rom + 0x650, m->rom_size - 0x650,
                                         &m->ram[0x1000], 0x1000,
                                         &m->nemesis_consumed) != 0;

    /* $2B0-$2C4: limpa $FF2000 (0x188 longs = 1568 B) */
    for (i = 0; i < 0x188; i++)
        ga_write32(m, 0xFF2000 + i * 4, 0);

    /* $2CA-$2F2: nome do letreiro no plano A (4 linhas de 12 células em
     * VRAM $C61C/$C69C/$C71C/$C79C, tiles 1..24 e $2000|$0D..$30) */
    {
        u16 d4 = 1;
        u32 d1 = 0x461C0003;
        int outer, inner;
        for (outer = 0; outer < 2; outer++) {
            for (inner = 0; inner < 2; inner++) {
                ga_vdp_ctrl(m, (u16)(d1 >> 16));
                ga_vdp_ctrl(m, (u16)d1);
                for (i = 0; i < 12; i++)
                    ga_vdp_data(m, d4++);
                d1 += 0x800000;
            }
            d4 |= 0x2000;                      /* $2EE */
        }
    }

    /* $2F6-$30C: paleta do letreiro em $C080 ($EEE + 7 zeros, 2x) */
    {
        u32 a1 = 0xFFC080;
        for (i = 0; i < 2; i++) {
            u32 k;
            ga_write32(m, a1, 0x00000EEE);
            a1 += 4;
            for (k = 0; k < 7; k++) {
                ga_write32(m, a1, 0);
                a1 += 4;
            }
        }
    }

    /* $310-$330: fila de pintura ($618 -> $FF3000, $FFFF nas 31 restantes) */
    ga_write16(m, 0xFF3108, 0x0001);
    ga_write32(m, 0xFF3000, ga_read32(m, 0x618));
    ga_write32(m, 0xFF3004, ga_read32(m, 0x61C));
    {
        u32 a1 = 0xFF3008;
        for (i = 0; i < 31; i++) {
            ga_write16(m, a1, 0xFFFF);
            a1 += 8;
        }
    }

    /* $334-$33C: clr.l $C176 e R1 = $74 (VBlank e HBlank ligados) */
    ga_write32(m, 0xFFC176, 0);
    ga_vdp_ctrl(m, 0x8174);

    /* $340-$390: drena a fila, um VBlank por passada */
    for (;;) {
        for (i = 0; i < 32; i++) {
            u32 e = 0xFF3000 + i * 8;
            u16 w1;

            if (ga_read16(m, e) & 0x8000)           /* $348 */
                continue;
            w1 = ga_read16(m, e + 2);               /* $34C */
            if (w1 & 0x8000) {                      /* $352: ext.w do byte */
                ga_write16(m, e + 2, (u16)(s16)(s8)(w1 & 0xFF));
                continue;
            }
            logo_paint(m, e);                       /* $35A bsr $4B2 */
        }
        ga_vdp_load_words(m, 0x40000000, m->ram + 0x2000, 0x310);  /* $366 */

        m->ram[0xC17C] |= 0x01;
        ga_wait_vblank(m);                          /* $376 */
        if ((m->ram[0xC177] | m->ram[0xC179]) & 0xF0)
            return;                                 /* $386 aborta */
        if (ga_read16(m, 0xFF3108) == 0)            /* $38A */
            break;
    }

    /* $392: arte do letreiro ($FF1000) para a VRAM 0 */
    ga_vdp_load_words(m, 0x40000000, m->ram + 0x1000, 0x310);

    /* $39C-$3D0: duas cores da paleta em $111..$EEE, 14 passadas */
    {
        u16 d6 = 0x0111;
        u16 d5 = 0;
        for (i = 0; i < 14; i++) {                  /* d7 = 13 */
            u32 a1 = 0xFFC084;
            int k;
            d5 = (u16)(d5 + d6);                    /* $3A4 */
            for (k = 0; k < 14; k++) {              /* d2 = 13 */
                ga_write16(m, a1 + 0x20, d5);       /* $3AC */
                ga_write16(m, a1, d5);
                a1 += 2;
            }
            m->ram[0xC17C] |= 0x01;
            ga_wait_vblank(m);                      /* $3BC */
            if ((m->ram[0xC177] | m->ram[0xC179]) & 0xF0)
                return;
        }
    }

    /* $3D4-$3E2: contadores da animação */
    ga_write16(m, 0xFF310E, 0x0007);
    ga_write16(m, 0xFF3110, 0x000A);

    /* $3E6-$472: 14 passadas montando os registros de $C088/$C0A8 */
    {
        u16 d4 = 0x0111;
        int d7;
        for (d7 = 13; d7 >= 0; d7--) {              /* $3EA dbra d7 */
            if (d7 >= 6) {                          /* $3EC cmpi #6 */
                u16 w;
                w = ga_read16(m, 0xFFC084);
                ga_write16(m, 0xFFC084, (u16)(w - d4));
                w = ga_read16(m, 0xFFC0A4);
                ga_write16(m, 0xFFC0A4, (u16)(w - d4));
            }
            {
                u32 a3 = 0xFF310E;                  /* $3FC (por passada) */
                u32 a4 = 0xFFC088;
                int d6;
                for (d6 = 1; d6 >= 0; d6--) {       /* $406 dbra d6 */
                    u16 d5;
                    u32 a1;
                    int d2;

                    d5 = ga_read16(m, a3);          /* $408 */
                    d5 = (u16)(d5 - 1);
                    ga_write16(m, a3, d5);
                    a3 += 2;                        /* $40C (a3)+ */
                    a1 = a4;
                    for (d2 = 3; d2 >= 0; d2--) {   /* $410 dbra d2 */
                        d5 = (u16)(d5 + 1);         /* $412 */
                        if (!(d5 & 0x8000) && d5 < 8) {          /* $414/$416 */
                            /* $428: a2 = $620 (lea $620(pc)) + 6*d5 */
                            const u8 *rec = m->rom + 0x0620 + 6 * (u32)d5;
                            int k;
                            for (k = 0; k < 6; k++)              /* $42A */
                                ga_write8(m, a1 + k, rec[k]);
                        }
                        a1 += 6;                    /* $434 */
                    }
                    a4 += 0x20;                     /* $43A */
                }
            }
            m->ram[0xC17C] |= 0x01;                 /* $442 */
            ga_wait_vblank(m);
            if ((m->ram[0xC177] | m->ram[0xC179]) & 0xF0)
                return;
            m->ram[0xC17C] |= 0x01;                 /* $45C */
            ga_wait_vblank(m);
            if ((m->ram[0xC177] | m->ram[0xC179]) & 0xF0)
                return;
        }
    }

    /* $476-$492: ~1 s de exibição (60 VBlanks) */
    {
        int d7;
        for (d7 = 0x3B; d7 >= 0; d7--) {
            m->ram[0xC17C] |= 0x01;
            ga_wait_vblank(m);
            if ((m->ram[0xC177] | m->ram[0xC179]) & 0xF0)
                return;
        }
    }
    /* $496: rts */
}

/* ------------------------------------------------------------------ */
/* Boot                                                               */
/* ------------------------------------------------------------------ */

void ga_boot_red_screen(GaMachine *m);           /* $B08 (abaixo) */

void ga_boot_reset(GaMachine *m) {
    /* $ABE: btst.b #$6,$A1000D — TMSS já satisfeito? então salta para $B44 */
    if (!(ga_read8(m, 0xA1000D) & 0x40)) {
        /* $ACA: versão de hardware; nibble baixo != 0 -> escreve "SEGA" */
        if (ga_read8(m, 0xA10001) & 0x0F)
            ga_write32(m, 0xA14000, 0x53454741);   /* 'SEGA' */

        /* $AE0-$B02: soma das palavras de $200 até ($1A4)+1 */
        {
            u32 end = ga_read32(m, 0x1A4) + 1;
            u32 a, sum = 0;
            for (a = 0x200; a < end; a += 2)
                sum += ga_read16(m, a);
            m->checksum_calc = (u16)sum;
            m->checksum_stored = ga_read16(m, 0x18E);
            m->checksum_ok = (m->checksum_calc == m->checksum_stored);
            /* $B06 `beq.b $B2C`: checksum errado -> tela vermelha ($B08) e o
             * console fica parado no `bra.b $B2A`. (O dump antigo do projeto,
             * um trainer, trocava o `beq` por `bra` para rodar alterado.) */
            if (!m->checksum_ok) {
                ga_boot_red_screen(m);
                m->boot_halted = 1;
                return;
            }
        }

        /* $B2C: limpa $FF0000..$FFFFFB (0x3FFF longs) */
        {
            u32 i;
            for (i = 0; i < 0x3FFF; i++)
                ga_write32(m, 0xFF0000 + i * 4, 0);
        }
        /* $B3C */
        ga_write32(m, 0xFFFE38, 0x00017194);
    }
}

/* $B08: tela vermelha de erro de checksum: $D0C, CRAM inteira com $000E e
 * o spin em $B2A (m->boot_halted). */
void ga_boot_red_screen(GaMachine *m) {
    int i;
    ga_vdp_system_init(m);
    ga_vdp_ctrl(m, 0xC000);
    ga_vdp_ctrl(m, 0x0000);
    for (i = 0; i < 64; i++)
        ga_vdp_data(m, 0x000E);
    /* no hardware, segue para o spin em $B2A */
}

void ga_boot_init(GaMachine *m) {
    u32 i;

    /* $B44: $C100 = handler de HBlank ($C06: restaura e rte; HBlank vazio) */
    ga_write32(m, 0xFFC100, 0x00000C06);

    /* $B4C: limpa $C000..$FDFF (0xF80 longs) */
    for (i = 0; i < 0xF80; i++)
        ga_write32(m, 0xFFC000 + i * 4, 0);

    /* $B5A / $B5E */
    ga_write16(m, 0xFFFE2C, 0);
    ga_write8(m, 0xFFFE00, m->hw_version);

    ga_install_ram_vdp_routine(m);   /* $B66 jsr $2A98 */
    ga_sound_io_init(m);             /* $B6C jsr $3332 */
    ga_vdp_system_init(m);           /* $B72 bsr $D0C */
    ga_io_ports_init(m);             /* $B76 bsr $326C */

    /* $B7E: d7=$40000000, d6=$1F -> 32 bytes de fill na VRAM $0000 */
    ga_vdp_fill(m, 0x40000000, 0x20, 0);
}

void ga_wait_vblank(GaMachine *m) {
    /* $CBC: moveq #3,d0 / move.b d0,$C183 / habilita IRQs / gira até zerar.
     * Aqui o ISR roda na hora e o host (se houver gancho) apresenta um quadro.
     * $C183 bit0 = DMA da sombra de sprites, bit1 = VBlank do modo ($C78). */
    m->ram[0xC183] = 3;
    m->vblank_flag = 3;
    ga_vblank_isr(m);
    if (m->vblank_hook)
        m->vblank_hook(m, m->vblank_user);
}

void ga_wait_vblank_n(GaMachine *m, u8 d0) {
    /* $CBE: o mesmo laço do $CBC com o pedido vindo de d0 (o wipe de tela
     * cheia $3506 pede 1: só a DMA da sombra de sprites). */
    m->ram[0xC183] = d0;
    m->vblank_flag = d0;
    ga_vblank_isr(m);
    if (m->vblank_hook)
        m->vblank_hook(m, m->vblank_user);
}

/* $3282: leitura dos controles (padrão de 3 botões) chamada pelo ISR ($C24).
 * Preenche $C176/$C177 (P1) e $C178/$C179 (P2): o byte de botões e o de bordas
 * (pressionados neste VBlank). Layout do byte (ativo ALTO após o NOT):
 * bit0 up, bit1 down, bit2 left, bit3 right, bit4 B, bit5 C, bit6 A, bit7 Start.
 * A/C/B passam pela tabela de remapeamento apontada por $FE38 (o menu de
 * opções troca o ponteiro: $17194 + 3 * configuração). */
void ga_joypad_read(GaMachine *m) {
    u32 a0 = 0xFFC176;

    for (int p = 0; p < 2; p++) {
        u32 port = p ? 0xA10005u : 0xA10003u;
        u16 d1, d2, d0;
        u8 val, x, prev;
        u32 off;

        ga_write8(m, port, 0x00);          /* $3296: TH=0 */
        d1 = ga_read8(m, port);            /* $32A0 */
        ga_write8(m, port, 0x40);          /* $32A8: TH=1 */
        d1 = (u16)(d1 << 2);               /* $32AC */
        d2 = d1;
        d0 = ga_read8(m, port);            /* $32B0 */
        if (d2 & 0x30)                     /* $32B2: pad estendido? */
            d1 = 0xFF;                     /* $32BA */
        d0 &= 0x3F;                        /* $32BE */
        d1 &= 0xC0;                        /* $32C2 */
        d0 |= d1;                          /* $32C6 */
        d0 = (u16)~d0;                     /* $32C8 */

        {
            u32 a1 = ga_read32(m, 0xFFFE38);   /* $32CA movea.l $FE38,a1 */
            val = (u8)(d0 & 0x8F);             /* $32D0 */
            if (d0 & 0x0040) val |= ga_read8(m, a1);       /* $32D4/$32DA: A -> (a1) */
            if (d0 & 0x0020) val |= ga_read8(m, a1 + 1);   /* $32DC/$32E2: C -> 1(a1) */
            if (d0 & 0x0010) val |= ga_read8(m, a1 + 2);   /* $32E6/$32EC: B -> 2(a1) */
        }

        off = (a0 - 0xFF0000) & 0xFFFF;
        prev = m->ram[off];
        x = (u8)(prev ^ val);              /* $32F0 */
        m->ram[off] = val;                 /* $32F4 */
        m->ram[(off + 1) & 0xFFFF] = (u8)(val & x);   /* $32F6/$32F8: bordas */
        a0 += 2;
    }
    m->joypad_reads++;
}

/* $CCE: modo 0 — letreiro SEGA e pedido do modo 4. */
static void ga_mode_00_sega(GaMachine *m) {
    u32 i;

    m->mode_entry = 0x000CCE;
    /* m->mode_calls é contado pelo despachante em ga_main_step ($B8C). */

    ga_sound_io_init(m);             /* $CD2 jsr $3332(pc) */
    ga_sega_logo(m);                 /* $CD4 jsr $234(pc)  */

    /* $CD6: limpa $FE74 (12 longs) */
    for (i = 0; i < 12; i++)
        ga_write32(m, 0xFFFE74 + i * 4, 0);
    /* $CE4: limpa $C200 (0x148 longs) */
    for (i = 0; i <= 0x147; i++)
        ga_write32(m, 0xFFC200 + i * 4, 0);
    /* $CF2: pede o modo 4 */
    ga_write16(m, 0xFFC170, 0x0004);
    /* $CF8: limpa $C000 (64 longs) */
    for (i = 0; i < 0x40; i++)
        ga_write32(m, 0xFFC000 + i * 4, 0);

    m->ram[0xC17C] |= 0x01;          /* $D04 bset #0,$C17C */
    ga_wait_vblank(m);               /* $D0A bsr $CBC */
    /* O `bsr $CBC` volta em $D0C e o código CAI no init do VDP do sistema
     * ($D0C: os 17 registradores de $D64 de novo — inclusive R5 = $54, que o
     * letreiro tinha trocado por $50 —, sombra, CRAM[$40] e o fill de 16
     * palavras em $0000 via $D60 -> $2BC0). */
    ga_vdp_system_init(m);
    ga_vdp_ctrl(m, 0x4000);
    ga_vdp_ctrl(m, 0x0000);
    for (i = 0; i < 16; i++)
        ga_vdp_data(m, 0);
}

void ga_main_step(GaMachine *m) {
    u16 d0, mode;

    if (m->boot_halted) {                     /* $B2A: bra.b $B2A (checksum) */
        ga_wait_vblank(m);
        return;
    }

    /* $B8C: andi.w #$F8FF,sr — habilita IRQs (sem ISR pendente no port) */
    d0 = ga_read16(m, 0xFFC170);               /* $B90 */
    if (d0 != 0xFFFF) {                      /* $B98/$B9C */
        ga_write16(m, 0xFFC170, 0xFFFF);       /* $B9E */
        ga_write16(m, 0xFFC172, d0);           /* $BA2 */
    }
    /* $BA4: ori.w #$700,sr — desabilita IRQs durante o handler */

    mode = (u16)(ga_read16(m, 0xFFC172) & 0x7C);   /* $BA8/$BAC */
    m->mode_entry = (mode >> 2) <= 16 ? ga_mode_addrs[mode >> 2] : 0;
    m->mode_calls++;
    switch (mode >> 2) {
    case 0: ga_mode_00_sega(m);   break;                /* $CCE  : letreiro SEGA  */
    case 1: ga_mode_title(m);     break;                /* $3824 : título         */
    case 2: ga_mode_select(m);    break;                /* $4016 : seleção        */
    case 3: ga_mode_stage(m);     break;                /* $1116 : stage          */
    case 4: ga_mode_demo(m);      break;                /* $1808 : demo/atrativo  */
    case 6: ga_mode_map(m);       break;                /* $55DE : mapa           */
    case 7: ga_mode_clear(m);     break;                /* $2712 : STAGE CLEAR    */
    case 5: ga_mode_attract_interlude(m); break;        /* $5276 : interlúdio     */
    case 8: ga_mode_score(m);     break;                /* $5A94 : placar         */
    case 9: ga_mode_09(m);        break;                /* $4528 : fim de jogo    */
    case 10: ga_mode_10(m);       break;                /* $462C                  */
    case 11: ga_mode_11(m);       break;                /* $46C2                  */
    case 12: ga_mode_12(m);       break;                /* $63EC                  */
    case 13: ga_mode_13(m);       break;                /* $49B2 : THE DUEL       */
    case 14: ga_mode_14(m);       break;                /* $4B64 : THE DUEL       */
    case 15: ga_mode_15(m);       break;                /* $4E46 : THE DUEL       */
    case 16: ga_mode_game_over(m); break;               /* $51C6 : GAME OVER      */
    default:
        /* Entrada da tabela pedida pelo próprio código do jogo e ainda sem
         * transliteração. Registrar aqui é o que permite medir o que falta:
         * a suíte exige mode_unhandled == 0 no fim do cenário coberto. */
        m->mode_unhandled |= 1u << (mode >> 2);
        break;
    }
    /* $BB6: bra $B90 (quem chama ga_main_step de novo) */
}
