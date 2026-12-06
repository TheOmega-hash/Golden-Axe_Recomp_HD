/* ga_sound.h — núcleo de som: Z80 + YM2612 + PSG rodando o driver da ROM.
 *
 * O `GaMachine` copia o driver de som para `$A00000` e escreve os comandos em
 * `$A01C05/06/07` (que, do lado do Z80, são as posições $1C05/06/07 da RAM).
 * Este módulo executa o Z80 sobre o mesmo espaço de 8 KiB e entrega as
 * escritas em $4000/$4001 (YM2612) e $7F11 (PSG) aos chips.
 *
 * O VBlank do VDP levanta a IRQ do Z80 (IM 1 -> $0038), que é o relógio do
 * driver. `ga_sound_frame` roda os ciclos de um quadro e gera as amostras.
 */
#ifndef GA_SOUND_H
#define GA_SOUND_H

#include <stdio.h>

#include "ga_machine.h"
#include "../core/sn76489.h"
#include "../core/ym2612.h"
#include "../core/z80.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GA_SOUND_MAX_SAMPLES 4096

typedef struct GaSound {
    Z80      z80;
    Ym2612   ym;
    Sn76489  psg;
    GaMachine *m;

    unsigned sample_rate;
    unsigned samples_per_frame;
    unsigned cycles_per_frame;
    unsigned cycles_rest;             /* sobra de ciclos entre quadros       */

    int16_t  buf[GA_SOUND_MAX_SAMPLES];
    unsigned buf_len;

    int      enabled;
    u32      frames;
    u32      driver_loads;            /* último $3332 visto (reset do Z80)   */
    u32      ym_writes;               /* escritas em $4000/$4001             */
    u32      ym_port[4];              /* escritas por porta $4000..$4003     */
    /* log circular das últimas escritas do YM (endereço+dado), p/ diagnóstico */
    u8       ym_log_port[512], ym_log_reg[512], ym_log_val[512];
    u16      ym_log_pc[512], ym_log_ret[512];
    u32      ym_log_n;
    u32      psg_writes;              /* escritas em $7F11                   */
    /* log circular das últimas 32 escritas do PSG (valor + PC do Z80) */
    u8       psg_log_val[32];
    u16      psg_log_pc[32];
    u32      psg_log_n;
    u32      irqs;                    /* VBlanks entregues ao Z80            */
    u32      bad_ops;                 /* opcodes não implementados           */
    /* Log de oráculo (mesmo formato do gadump/jgenesis): 8 bytes por escrita
     * — frame u32 LE, porta, registrador, dado, reservado. `--ym-log`. */
    FILE    *ym_log_file;
    unsigned long long ym_log_writes;
    /* observabilidade do barramento do Z80 (diagnóstico do driver) */
    u32      rd_lo, rd_mirror, rd_hi, rd_io, wr_lo, wr_mirror, wr_hi, wr_6000;
    /* banco do Z80 ($6000): 9 bits deslocados um a um; mapeia $8000-$FFFF
     * para o barramento do 68K em (banco << 15) | (endereço & $7FFF). */
    u32      z80_bank;
    /* anel das últimas leituras da janela de banco (diagnóstico) */
    u16      hi_addr[256], hi_pc[256];
    u8       hi_val[256];
    u32      hi_n;
} GaSound;

void ga_sound_init(GaSound *s, GaMachine *m, unsigned sample_rate);
void ga_sound_core_reset(GaSound *s);
/* Roda um quadro (IRQ de VBlank + ciclos) e gera as amostras do quadro. */
void ga_sound_frame(GaSound *s);
/* Mistura as amostras do último quadro em `dst` (estéreo S16). */
unsigned ga_sound_mix(GaSound *s, int16_t *dst, unsigned frames);
/* Abre/fecha o log de escritas do YM2612/PSG (formato do gadump). */
int  ga_sound_log_open(GaSound *s, const char *path);
void ga_sound_log_close(GaSound *s);

#ifdef __cplusplus
}
#endif
#endif /* GA_SOUND_H */
