/* ym2612.h — YM2612/OPN2 FM synthesis (6 channels) for the port audio.
 *
 * Starting from the "timbre" tick, this core is no longer an approximation but
 * a faithful port of the oracle emulator (jgenesis `ym2612.rs` +
 * `ym2612/envelope.rs` + `ym2612/phase.rs` + `ym2612/lfo.rs`, which generated
 * the console's `--audio-wav`): same log-sine/pow2 table, same envelope via
 * attenuation increment table, same algorithms with the operator pipeline,
 * feedback, detune, key scaling, MUL=0 = x0.5, LFO and DAC.
 *
 * Assumed differences: generates directly at the host rate (phase increment is
 * scaled by 53267/sample_rate) and mixes in mono ((L+R)/2, same as the
 * analyzer's average of the console's stereo WAV).
 *
 * Registers (Z80 addresses $4000..$4003): `ym2612_write` receives the
 * address (0..3) and the value; $4000/$4002 are bank 0/1 address latches and
 * $4001/$4003 are bank 0/1 data writes.
 */
#ifndef GA_YM2612_H
#define GA_YM2612_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* State of an operator (O1..O4), with registers already decoded. */
typedef struct YmOperator {
    /* parameters ($30, $40, $50, $60, $70, $80, $90) */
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
    uint8_t  ssg_invert;             /* $90: SSG-EG (not used by the driver) */
    /* envelope */
    uint8_t  env_phase;              /* 0=attack 1=decay 2=sustain 3=release */
    uint16_t attenuation;            /* 0..$3FF (0 = 0 dB, $3FF = -96 dB)  */
    uint16_t key_scale_rate;         /* Rks = keycode >> (3 - KS)          */
    uint16_t cycle_count;            /* contador de 12 bits (pula o 0)     */
    /* phase (20-bit counter; output is the top 10 bits) */
    uint16_t f_number;
    uint8_t  block;
    uint32_t phase_counter;
    uint16_t phase_out;
    /* output (14-bit signed) and pipeline */
    int16_t  out, out_prev;
    uint8_t  lfo_counter, am_sensitivity;
} YmOperator;

typedef struct YmChannel {
    YmOperator op[4];
    uint8_t  mode_multiple;          /* $27 bits 7-6: ch3 multi mode */
    uint8_t  pending_fnum_high;      /* $A4: valid only when $A0 is written */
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
    uint8_t  addr[2];              /* address latch via PORTA (bank)   */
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
    uint64_t phase_frac[6][4];     /* remainder of division by sample_rate      */
    /* observability (tests/diagnostics) */
    uint32_t key_ons;              /* escritas de key-on                    */
    uint32_t writes;               /* escritas de registrador               */
    uint8_t  last_keyon;           /* last value written to $28           */
    uint8_t  keyon_log[64];        /* circular log of $28 values         */
    uint32_t keyon_n;
} Ym2612;

void ym2612_init(Ym2612 *y, unsigned sample_rate);
void ym2612_write(Ym2612 *y, unsigned addr, unsigned value);
/* Generates `frames` samples (mono mix (L+R)/2; host duplicates/stereo). */
void ym2612_render(Ym2612 *y, int16_t *dst, unsigned frames);

#ifdef __cplusplus
}
#endif
#endif /* GA_YM2612_H */
