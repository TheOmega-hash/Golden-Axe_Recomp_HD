/* ym2612.h — síntese FM do YM2612/OPN2 (6 canais) para o áudio do port.
 *
 * A partir da rodada "timbre", este núcleo deixou de ser uma aproximação e
 * passou a ser um porte fiel do emulador-oráculo (jgenesis `ym2612.rs` +
 * `ym2612/envelope.rs` + `ym2612/phase.rs` + `ym2612/lfo.rs`, que gerou o
 * `--audio-wav` do console): mesma tabela log-seno/pow2, mesmo envelope por
 * tabela de incrementos de atenuação, mesmos algoritmos com o pipeline de
 * operadores, feedback, detune, key scaling, MUL=0 = x0.5, LFO e DAC.
 *
 * Diferenças assumidas: gera direto na taxa do host (o incremento de fase é
 * escalado por 53267/sample_rate) e mistura em mono ((L+R)/2, igual à média
 * que o analisador faz do WAV estéreo do console).
 *
 * Registradores (endereços $4000..$4003 do Z80): `ym2612_write` recebe o
 * endereço (0..3) e o valor; $4000/$4002 são latch de endereço do banco 0/1 e
 * $4001/$4003 são a escrita de dado do banco 0/1.
 */
#ifndef GA_YM2612_H
#define GA_YM2612_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Estado de um operador (O1..O4), com os registradores já decodificados. */
typedef struct YmOperator {
    /* parâmetros ($30, $40, $50, $60, $70, $80, $90) */
    uint8_t  multiple, detune;       /* $30: MUL (0 = x0.5) e DT          */
    uint8_t  total_level;            /* $40: TL em passos de 0,75 dB      */
    uint8_t  attack_rate;            /* $50: AR                            */
    uint8_t  key_scale;              /* $50 bits 7-6: KS                   */
    uint8_t  decay_rate;             /* $60: DR                            */
    uint8_t  am_enabled;             /* $60 bit 7: AM (LFO)                */
    uint8_t  sustain_rate;           /* $70: SR                            */
    uint8_t  release_rate;           /* $80: RR                            */
    uint8_t  sustain_level;          /* $80 bits 7-4: SL                   */
    uint8_t  ssg_enabled, ssg_attack, ssg_alternate, ssg_hold;
    uint8_t  ssg_invert;             /* $90: SSG-EG (não usado pelo driver) */
    /* envelope */
    uint8_t  env_phase;              /* 0=attack 1=decay 2=sustain 3=release */
    uint16_t attenuation;            /* 0..$3FF (0 = 0 dB, $3FF = -96 dB)  */
    uint16_t key_scale_rate;         /* Rks = keycode >> (3 - KS)          */
    uint16_t cycle_count;            /* contador de 12 bits (pula o 0)     */
    /* fase (contador de 20 bits; a saída são os 10 bits de cima) */
    uint16_t f_number;
    uint8_t  block;
    uint32_t phase_counter;
    uint16_t phase_out;
    /* saída (14 bits com sinal) e pipeline */
    int16_t  out, out_prev;
    uint8_t  lfo_counter, am_sensitivity;
} YmOperator;

typedef struct YmChannel {
    YmOperator op[4];
    uint8_t  mode_multiple;          /* $27 bits 7-6: modo múltiplo do ch3 */
    uint8_t  pending_fnum_high;      /* $A4: só vale quando $A0 é escrito */
    uint8_t  pending_block;
    uint16_t f_number;
    uint8_t  block;
    uint8_t  pending_op_fnum_high[3], pending_op_block[3];  /* $AC..$AE   */
    uint16_t op_f_number[3];
    uint8_t  op_block[3];
    uint8_t  algorithm;              /* $B0 bits 0-2                       */
    uint8_t  feedback_level;         /* $B0 bits 3-5                       */
    uint8_t  am_sensitivity;         /* $B4 bits 5-4                       */
    uint8_t  fm_sensitivity;         /* $B4 bits 2-0                       */
    uint8_t  l_output, r_output;     /* $B4 bits 7-6                       */
    int16_t  current_output;
} YmChannel;

typedef struct Ym2612 {
    uint8_t  addr[2];              /* latch de endereço por PORTA (banco)   */
    uint8_t  reg[2][0x100];        /* registradores por banco               */
    uint8_t  key[6];               /* 1 = algum operador do canal em key-on */
    YmChannel ch[6];
    /* LFO ($22) */
    uint8_t  lfo_enabled, lfo_counter, lfo_divider, lfo_freq, lfo_max_div;
    uint32_t lfo_accum;            /* acumulador p/ tick na taxa do chip    */
    /* DAC do canal 6 ($2A/$2B) */
    uint8_t  dac_enabled, dac_sample;
    /* taxa */
    unsigned sample_rate;
    uint32_t env_accum;            /* envelope a 53267/3 Hz (taxa do chip)  */
    uint64_t phase_frac[6][4];     /* resto da divisão por sample_rate      */
    /* observabilidade (testes/diagnóstico) */
    uint32_t key_ons;              /* escritas de key-on                    */
    uint32_t writes;               /* escritas de registrador               */
    uint8_t  last_keyon;           /* último valor escrito em $28           */
    uint8_t  keyon_log[64];        /* log circular dos valores de $28       */
    uint32_t keyon_n;
} Ym2612;

void ym2612_init(Ym2612 *y, unsigned sample_rate);
void ym2612_write(Ym2612 *y, unsigned addr, unsigned value);
/* Gera `frames` amostras (mistura mono (L+R)/2; o host duplica/estéreo). */
void ym2612_render(Ym2612 *y, int16_t *dst, unsigned frames);

#ifdef __cplusplus
}
#endif
#endif /* GA_YM2612_H */
