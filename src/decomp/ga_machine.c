/* ga_machine.c — memória e portas do VDP mínimos para a descompilação.
 * A semântica dos comandos de VDP segue o jgenesis (ver ga_machine.h). */
#include "ga_machine.h"

#include <string.h>

void ga_machine_init(GaMachine *m, const u8 *rom, u32 rom_size) {
    memset(m, 0, sizeof *m);
    m->rom = rom;
    m->rom_size = rom_size;
    m->hw_version = 0xA0;          /* MD1 típico: TMSS presente, nibble 0 */
    m->port_a1000d = 0x00;
    m->pad_buttons[0] = 0xFF;      /* controles soltos (ativo-baixo) */
    m->pad_buttons[1] = 0xFF;
}

/* ------------------------------------------------------------------ */
/* Memória                                                            */
/* ------------------------------------------------------------------ */
static int is_vdp(u32 addr) { return (addr & 0xFFFFF0) == 0xC00000; }

u8 ga_read8(GaMachine *m, u32 addr) {
    if (!m) return 0;
    addr &= 0xFFFFFF;
    if (addr >= 0xFF0000)
        return m->ram[addr & 0xFFFF];
    if (addr >= 0xA00000 && addr < 0xA02000)
        return m->z80_space[addr & 0x1FFF];
    if (addr == 0xA10001)
        return m->hw_version;
    if (addr == 0xA1000D)
        return m->port_a1000d;
    if (addr == 0xA10003 || addr == 0xA10005) {   /* porta de dados do controle */
        int p = (addr == 0xA10003) ? 0 : 1;
        u8 v = m->pad_buttons[p];
        u8 out = (m->pad_th[p] & 0x40)
                     ? (u8)(v & 0x3F)                        /* TH=1: dirs + B/C  */
                     : (u8)((v & 0x03) | ((v >> 2) & 0x30)); /* TH=0: dirs + A/Start */
        return (u8)(out | 0xC0);
    }
    if (is_vdp(addr))
        return 0;                  /* status sem VBlank nem DMA pendente */
    if (addr < m->rom_size)
        return m->rom[addr];
    return 0;
}

u16 ga_read16(GaMachine *m, u32 addr) {
    return (u16)(((u16)ga_read8(m, addr) << 8) | ga_read8(m, addr + 1));
}

u32 ga_read32(GaMachine *m, u32 addr) {
    return ((u32)ga_read16(m, addr) << 16) | ga_read16(m, addr + 2);
}

void ga_write8(GaMachine *m, u32 addr, u8 v) {
    if (!m) return;
    addr &= 0xFFFFFF;
    if (addr >= 0xFF0000) {
        m->ram[addr & 0xFFFF] = v;
        return;
    }
    if (addr >= 0xA00000 && addr < 0xA02000) {
        m->z80_space[addr & 0x1FFF] = v;
        if (addr >= 0xA01C05 && addr <= 0xA01C07 && v != 0) {
            /* log circular: `snd_log_len` é monotônico (o host consome pelo
             * total); as 64 entradas guardam os últimos comandos. */
            u32 slot = m->snd_log_len & 63u;
            m->snd_log_addr[slot] = (u8)(addr & 0xFF);
            m->snd_log_val[slot] = v;
            m->snd_log_len++;
            m->snd_cmd_count[addr & 7u]++;
        }
        return;
    }
    if (addr == 0xA11100) {
        m->z80_bus_requests++;
        return;
    }
    if (is_vdp(addr)) {
        if (addr & 4)
            return;                /* controle byte a byte: não usado pelo jogo */
        ga_vdp_data8(m, v);
        return;
    }
    switch (addr) {
    case 0xA10009: case 0xA1000B: case 0xA1000D:
        if (v & 0x40) m->io_ports_set = 1;
        return;
    case 0xA10003:
    case 0xA10005:                 /* escrita no dado = nível do TH */
        m->pad_th[addr == 0xA10003 ? 0 : 1] = v;
        return;
    case 0xA14000:
        m->tmss_writes++;
        m->tmss_value = (m->tmss_value << 8) | v;
        return;
    default:
        return;                    /* Z80-BUS e outros: ignorados */
    }
}

void ga_write16(GaMachine *m, u32 addr, u16 v) {
    addr &= 0xFFFFFF;
    if (addr >= 0xFF0000) {
        m->ram[addr & 0xFFFF] = (u8)(v >> 8);
        m->ram[(addr + 1) & 0xFFFF] = (u8)v;
        return;
    }
    if (is_vdp(addr)) {
        if (addr & 4) ga_vdp_ctrl(m, v);
        else          ga_vdp_data(m, v);
        return;
    }
    if (addr == 0xA14000) {
        m->tmss_writes++;
        m->tmss_value = v;
        return;
    }
    if (addr == 0xA1000D || addr == 0xA1000B || addr == 0xA10009) {
        if (v & 0x4000) m->io_ports_set = 1;
        return;
    }
    ga_write8(m, addr, (u8)(v >> 8));
    ga_write8(m, addr + 1, (u8)v);
}

void ga_write32(GaMachine *m, u32 addr, u32 v) {
    addr &= 0xFFFFFF;
    if (addr == 0xA14000) {
        m->tmss_writes++;
        m->tmss_value = v;
        return;
    }
    ga_write16(m, addr, (u16)(v >> 16));       /* 68000: palavra alta primeiro */
    ga_write16(m, addr + 2, (u16)v);
}

/* ------------------------------------------------------------------ */
/* VDP                                                               */
/* ------------------------------------------------------------------ */
void ga_vdp_ctrl(GaMachine *m, u16 v) {
    GaVdp *d = &m->vdp;

    d->ctrl_writes++;

    if ((v & 0xC000) == 0x8000) {              /* escrita de registrador */
        d->reg[(v >> 8) & 0x1F] = (u8)v;
        d->reg_writes++;
        return;
    }
    if (!d->pending) {
        d->first = v;
        d->pending = 1;
        return;
    }
    d->pending = 0;
    d->is_write = (u8)((d->first >> 14) & 1);
    d->cd = (u8)(((d->first >> 15) & 1) | ((v >> 3) & 6));
    d->addr = (u32)((d->first & 0x3FFF) | ((v & 7) << 14));

    /* Fill de VRAM: comando de escrita em VRAM, bit 7 da 2ª palavra e modo
     * de DMA = fill (R23 bits 7-6 = 10) com DMA ligado (R1 bit 4). */
    if (d->cd == 0 && d->is_write && (v & 0x80) &&
        (d->reg[1] & 0x10) && (d->reg[0x17] & 0xC0) == 0x80) {
        u32 len = (u32)(d->reg[0x13] | (d->reg[0x14] << 8));
        d->fill_pending = 1;
        d->fill_len = len ? len : 0x10000u;
        d->fill_addr = d->addr;
    }
}

static void vdp_put_word(GaMachine *m, u16 v) {
    GaVdp *d = &m->vdp;

    switch (d->cd) {
    case 0:                                    /* VRAM */
        m->vram[d->addr & 0xFFFF] = (u8)(v >> 8);
        m->vram[(d->addr + 1) & 0xFFFF] = (u8)v;
        break;
    case 1:                                    /* CRAM (escrita) */
        m->cram[(d->addr & 0x7F) >> 1] = (u16)(v & 0x0EEE);
        break;
    case 2:                                    /* VSRAM (10 bits por palavra) */
        if (((d->addr & 0x7F) >> 1) < GA_VSRAM_WORDS)
            m->vsram[(d->addr & 0x7F) >> 1] = (u16)(v & 0x03FF);
        break;
    default:
        break;
    }
    d->addr += d->reg[15];
}

void ga_vdp_data(GaMachine *m, u16 v) {
    GaVdp *d = &m->vdp;

    d->data_writes++;
    if (d->fill_pending) {
        u8 byte = (u8)(v >> 8);                /* fill usa o byte alto */
        u32 i;
        for (i = 0; i < d->fill_len; i++) {
            m->vram[(d->fill_addr ^ 1) & 0xFFFF] = byte;
            d->fill_addr += d->reg[15];
        }
        d->fill_pending = 0;
        d->dma_fills++;
        return;
    }
    vdp_put_word(m, v);
}

void ga_vdp_data8(GaMachine *m, u8 byte) {
    GaVdp *d = &m->vdp;

    d->data_writes++;
    if (d->fill_pending) {
        u32 i;
        for (i = 0; i < d->fill_len; i++) {
            m->vram[(d->fill_addr ^ 1) & 0xFFFF] = byte;
            d->fill_addr += d->reg[15];
        }
        d->fill_pending = 0;
        d->dma_fills++;
        return;
    }
    if (d->cd == 0) {
        m->vram[d->addr & 0xFFFF] = byte;
        d->addr += d->reg[15];
    }
}

void ga_vdp_fill(GaMachine *m, u32 cmd, u32 count_bytes, u8 value) {
    /* Sequência literal de $2B64: R15=1, comprimento em $93/$94, fonte em
     * $97, comando com o bit de fill, byte de gatilho, R15=2. */
    u32 regs = (count_bytes - 1) & 0xFFFF;
    ga_vdp_ctrl(m, 0x8F01);
    ga_vdp_ctrl(m, (u16)(0x9400 | ((regs >> 8) & 0xFF)));
    ga_vdp_ctrl(m, (u16)(0x9300 | (regs & 0xFF)));
    ga_vdp_ctrl(m, 0x9780);
    ga_vdp_ctrl(m, (u16)(cmd >> 16));
    ga_vdp_ctrl(m, (u16)(cmd | 0x80));
    ga_vdp_data8(m, value);
    ga_vdp_ctrl(m, 0x8F02);
}

void ga_vdp_load_words(GaMachine *m, u32 cmd, const u8 *src_be, u32 count) {
    u32 i;
    ga_vdp_ctrl(m, (u16)(cmd >> 16));
    ga_vdp_ctrl(m, (u16)cmd);
    for (i = 0; i < count; i++)
        ga_vdp_data(m, (u16)((src_be[2 * i] << 8) | src_be[2 * i + 1]));
}

void ga_vdp_dma_burst(GaMachine *m, u32 d0, u32 d1, u16 d2, u32 d3,
                      const u8 *ram_src) {
    u32 words, i;

    /* $F400 (= cópia de $2AAA): grava os 4 comandos de DMA no controle. */
    ga_vdp_ctrl(m, (u16)(d0 >> 16));
    ga_vdp_ctrl(m, (u16)d0);
    ga_vdp_ctrl(m, (u16)(d1 >> 16));
    ga_vdp_ctrl(m, (u16)d1);
    ga_vdp_ctrl(m, d2);
    ga_vdp_ctrl(m, (u16)(d3 >> 16));
    ga_vdp_ctrl(m, (u16)d3);

    /* O hardware transfere em segundo plano; aqui é síncrono (só estado). */
    words = (u32)(m->vdp.reg[0x13] | (m->vdp.reg[0x14] << 8));
    if (words == 0)
        words = 0x10000;
    for (i = 0; i < words; i++) {
        u16 w = (u16)((ram_src[2 * i] << 8) | ram_src[2 * i + 1]);
        vdp_put_word(m, w);
    }
    m->vdp.dma_copies++;
}

/* $2ABA (cópia em RAM $F410): DMA de `words` palavras de um endereço do 68k
 * (ROM ou RAM) para o VDP com o comando `cmd`. Programa R20/R19 (comprimento),
 * R22/R21/R23 (fonte >> 1, `andi.l #$7FFFFF`) e escreve o comando com o bit 7
 * ($2AF8 `ori.w #$80,d7`). A cópia é síncrona; os registradores ficam como no
 * console (o oráculo de tela compara os registradores do VDP). */
void ga_dma_f410(GaMachine *m, u32 cmd, u32 src, u32 words) {
    u32 d5 = (src >> 1) & 0x7FFFFFu;                       /* $2AD4/$2AD6 */
    const u8 *p;

    static u8 buf[0x20000];
    u32 n = (words ? words : 0x10000u) * 2u, i;

    src &= 0xFFFFFF;
    /* A fonte é lida pelo barramento (ga_read8): RAM com volta em 64 KiB,
     * ROM, e fora da ROM o que o port devolve para o barramento (0). Ler
     * direto de m->rom + src estourava a memória com ponteiros fora da ROM. */
    for (i = 0; i < n; i++)
        buf[i] = ga_read8(m, src + i);
    p = buf;
    ga_vdp_dma_burst(m,
        ((u32)(0x9400 | ((words >> 8) & 0xFF)) << 16) | (u32)(0x9300 | (words & 0xFF)),
        ((u32)(0x9600 | ((d5 >> 8) & 0xFF)) << 16) | (u32)(0x9500 | (d5 & 0xFF)),
        (u16)(0x9700 | ((d5 >> 16) & 0xFF)),
        cmd | 0x80u, p);
}

/* $2DA6: zera a paleta-alvo ($C000, 64 longs) e cai no $2DB8 (bset/bclr do
 * pedido em $C17C bit0): copia NA HORA a paleta corrente ($C080) para a CRAM
 * pela rotina $F400 e deixa o pedido desligado. */
void ga_clear_c000(GaMachine *m) {
    u32 i;
    for (i = 0; i < 0x40; i++)                                /* $2DA6..$2DAE */
        ga_write32(m, 0xFFC000 + i * 4, 0);
    m->ram[0xC17C] &= (u8)~0x01;                              /* $2DB2 bset / $2DB8 bclr */
    ga_vdp_dma_burst(m, 0x94009340u, 0x96E09540u, 0x977F, 0xC0000080u,
                     &m->ram[0xC080]);                        /* $2DC0..$2DD6 jsr $F400 */
}
