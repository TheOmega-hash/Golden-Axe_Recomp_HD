/* ym2612.c — faithful FM synthesis of the YM2612/OPN2 (see ym2612.h).
 *
 * C port of the oracle emulator (jgenesis: `ym2612.rs`, `ym2612/envelope.rs`,
 * `ym2612/phase.rs`, `ym2612/lfo.rs`), which generated the console WAV
 * (`gadump --audio-wav`). Original references documented in the oracle:
 *
 *  - log-sine/pow2 table and algorithms:
 *      http://gendev.spritesmind.net/forum/viewtopic.php?p=6114#p6114
 *  - operator order/pipeline:
 *      http://gendev.spritesmind.net/forum/viewtopic.php?p=30063#p30063
 *  - envelope increments (rate table):
 *      http://gendev.spritesmind.net/forum/viewtopic.php?f=24&t=386&start=105
 *      (attack: ...&start=405)
 *  - detune: forum-adapted table (oracle's phase.rs)
 *
 * The Golden Axe driver uses: 6 channels, algorithms 0/2/3/4/5, feedback 0-7,
 * TL up to $7F, DT, KS=0..3, MUL (including 0 = x0.5), ADSR and the DAC mode
 * is never enabled; the LFO is also never enabled ($22 is never written) but
 * is implemented. SSG-EG ($90) is never written: flags are saved, but the
 * SSG clock (which only acts when enabled) is not executed.
 */
#include "ym2612.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Native chip sample rate: clock/144 (7670453/144 = 53267 Hz).
 * The envelope runs at 53267/3 = 17.756 Hz (oracle's divisor 3); the phase
 * increment is scaled by YM_CHIP_RATE/sample_rate. */
#define YM_CHIP_RATE 53267u

/* Operator output: 14-bit signed. The chip's 9-bit DAC discards the
 * 5 low bits (the oracle uses quantize_ym2612_output = 1). */
#define YM_OP_MIN  (-8192)
#define YM_OP_MAX  8160    /* $1FFF & ~$1F */
#define YM_OUT_MASK ((int16_t)~31)

/* ---- tables (computed once, like in the oracle) ------------------- */

static uint16_t log_sine[512];     /* attenuation -log2(sine), 4.8 fixed     */
static uint16_t pow2_tab[256];     /* 2^-n, n = (i+1)/256, 0.11 fixo      */
static int tables_ready;

/* attenuation increments per rate (0..63) and cycle counter position (bits
 * 2-0 after shift) — oracle's envelope.rs. */
static const uint8_t env_inc[64][8] = {
    {0,0,0,0,0,0,0,0}, {0,0,0,0,0,0,0,0}, {0,1,0,1,0,1,0,1}, {0,1,0,1,0,1,0,1},
    {0,1,0,1,0,1,0,1}, {0,1,0,1,0,1,0,1}, {0,1,1,1,0,1,1,1}, {0,1,1,1,0,1,1,1},
    {0,1,0,1,0,1,0,1}, {0,1,0,1,1,1,0,1}, {0,1,1,1,0,1,1,1}, {0,1,1,1,1,1,1,1},
    {0,1,0,1,0,1,0,1}, {0,1,0,1,1,1,0,1}, {0,1,1,1,0,1,1,1}, {0,1,1,1,1,1,1,1},
    {0,1,0,1,0,1,0,1}, {0,1,0,1,1,1,0,1}, {0,1,1,1,0,1,1,1}, {0,1,1,1,1,1,1,1},
    {0,1,0,1,0,1,0,1}, {0,1,0,1,1,1,0,1}, {0,1,1,1,0,1,1,1}, {0,1,1,1,1,1,1,1},
    {0,1,0,1,0,1,0,1}, {0,1,0,1,1,1,0,1}, {0,1,1,1,0,1,1,1}, {0,1,1,1,1,1,1,1},
    {0,1,0,1,0,1,0,1}, {0,1,0,1,1,1,0,1}, {0,1,1,1,0,1,1,1}, {0,1,1,1,1,1,1,1},
    {0,1,0,1,0,1,0,1}, {0,1,0,1,1,1,0,1}, {0,1,1,1,0,1,1,1}, {0,1,1,1,1,1,1,1},
    {0,1,0,1,0,1,0,1}, {0,1,0,1,1,1,0,1}, {0,1,1,1,0,1,1,1}, {0,1,1,1,1,1,1,1},
    {0,1,0,1,0,1,0,1}, {0,1,0,1,1,1,0,1}, {0,1,1,1,0,1,1,1}, {0,1,1,1,1,1,1,1},
    {0,1,0,1,0,1,0,1}, {0,1,0,1,1,1,0,1}, {0,1,1,1,0,1,1,1}, {0,1,1,1,1,1,1,1},
    {1,1,1,1,1,1,1,1}, {1,1,1,2,1,1,1,2}, {1,2,1,2,1,2,1,2}, {1,2,2,2,1,2,2,2},
    {2,2,2,2,2,2,2,2}, {2,2,2,4,2,2,2,4}, {2,4,2,4,2,4,2,4}, {2,4,4,4,2,4,4,4},
    {4,4,4,4,4,4,4,4}, {4,4,4,8,4,4,4,8}, {4,8,4,8,4,8,4,8}, {4,8,8,8,4,8,8,8},
    {8,8,8,8,8,8,8,8}, {8,8,8,8,8,8,8,8}, {8,8,8,8,8,8,8,8}, {8,8,8,8,8,8,8,8},
};

/* detune por key code (block*4 + f11*2 + ...) e por DT&3; DT bit 2 = sinal. */
static const uint8_t detune_tab[32][4] = {
    {0,  0,  1,  2},  {0,  0,  1,  2},  {0,  0,  1,  2},  {0,  0,  1,  2},
    {0,  1,  2,  2},  {0,  1,  2,  3},  {0,  1,  2,  3},  {0,  1,  2,  3},
    {0,  1,  2,  4},  {0,  1,  3,  4},  {0,  1,  3,  4},  {0,  1,  3,  5},
    {0,  2,  4,  5},  {0,  2,  4,  6},  {0,  2,  4,  6},  {0,  2,  5,  7},
    {0,  2,  5,  8},  {0,  3,  6,  8},  {0,  3,  6,  9},  {0,  3,  7, 10},
    {0,  4,  8, 11},  {0,  4,  8, 12},  {0,  4,  9, 13},  {0,  5, 10, 14},
    {0,  5, 11, 16},  {0,  6, 12, 17},  {0,  6, 13, 19},  {0,  7, 14, 20},
    {0,  8, 16, 22},  {0,  8, 16, 22},  {0,  8, 16, 22},  {0,  8, 16, 22},
};

/* LFO: divisors by frequency ($22 bits 0-2) and FM table (lfo.rs). */
static const uint8_t lfo_div[8] = { 108, 77, 71, 67, 62, 44, 8, 5 };
static const uint8_t lfo_fm_inc[8][8] = {
    {0, 0, 0, 0, 0, 0, 0, 0},
    {0, 0, 0, 0, 4, 4, 4, 4},
    {0, 0, 0, 4, 4, 4, 8, 8},
    {0, 0, 4, 4, 8, 8, 12, 12},
    {0, 0, 4, 8, 8, 8, 12, 16},
    {0, 0, 8, 12, 16, 16, 20, 24},
    {0, 0, 16, 24, 32, 32, 40, 48},
    {0, 0, 32, 48, 64, 64, 80, 96},
};

static void tables_init(void) {
    int i;
    for (i = 0; i < 512; i++) {
        unsigned j = i;
        double n, sine;
        if (j & 0x100)
            j = (~j) & 0xFF;              /* segundo quarto de onda */
        n = (double)((j << 1) | 1);       /* index 0..PI/2 shifted */
        sine = sin(n / 512.0 * M_PI / 2.0);
        log_sine[i] = (uint16_t)round(-log2(sine) * 256.0);
    }
    for (i = 0; i < 256; i++) {
        double n = (double)(i + 1) / 256.0;
        pow2_tab[i] = (uint16_t)round(pow(2.0, -n) * 2048.0);
    }
    tables_ready = 1;
}

/* attenuation (5.8 fixed in log2) -> amplitude (same as oracle). */
static uint16_t att_to_amp(uint16_t att) {
    unsigned ip = (att >> 8) & 0x1F;
    if (ip >= 13)
        return 0;
    return (uint16_t)((pow2_tab[att & 0xFF] << 2) >> ip);
}

/* envelope key code (block, F11 and the combination of F10..F8). */
static uint8_t key_code(uint16_t fnum, uint8_t block) {
    unsigned f11 = (fnum >> 10) & 1;
    unsigned f10 = (fnum >> 9) & 1;
    unsigned f9 = (fnum >> 8) & 1;
    unsigned f8 = (fnum >> 7) & 1;
    return (uint8_t)((block << 2) | (f11 << 1) |
                     ((f11 && (f10 || f9 || f8)) ||
                      (!f11 && f10 && f9 && f8)));
}

/* ---- LFO ------------------------------------------------------------- */

static uint16_t lfo_freq_mod(uint8_t counter, uint8_t fm_sens, uint16_t fnum) {
    unsigned idx, i;
    uint16_t raw, inc = 0;
    if (fm_sens == 0)
        return (uint16_t)(fnum << 1);
    idx = (counter & 0x20) ? (unsigned)((0x1F - (counter & 0x1F)) >> 2)
                           : (unsigned)((counter & 0x1F) >> 2);
    raw = lfo_fm_inc[fm_sens & 7][idx];
    /* only the 7 high bits of the F-number sum the increment */
    for (i = 4; i < 11; i++)
        inc = (uint16_t)(inc + ((fnum >> i) & 1) * (raw >> (10 - i)));
    if (counter & 0x40)
        return (uint16_t)(((fnum << 1) - inc) & 0xFFF);
    return (uint16_t)(((fnum << 1) + inc) & 0xFFF);
}

static uint16_t lfo_amp_mod(uint8_t counter, uint8_t am_sens) {
    unsigned a = (counter & 0x40) ? (unsigned)(counter & 0x3F)
                                  : (unsigned)(0x3F - counter);
    a <<= 1;
    switch (am_sens) {
    case 0:  return 0;
    case 1:  return (uint16_t)(a >> 3);
    case 2:  return (uint16_t)(a >> 1);
    default: return (uint16_t)a;
    }
}

static void lfo_tick(Ym2612 *y) {
    y->lfo_divider++;
    if (y->lfo_divider >= y->lfo_max_div) {
        y->lfo_divider = 0;
        if (y->lfo_enabled)
            y->lfo_counter = (uint8_t)((y->lfo_counter + 1) & 0x7F);
    }
}

/* ---- envelope (porte de envelope.rs) --------------------------------- */

static void env_update_ksr(YmOperator *o) {
    o->key_scale_rate = (uint16_t)(key_code(o->f_number, o->block) >>
                                   (3 - o->key_scale));
}

static void env_clock(YmOperator *o) {
    uint16_t sustain_level, r, rate, inc;
    unsigned shift, idx;

    /* 12-bit counter that skips 0 (verified in hardware) */
    o->cycle_count = (uint16_t)((o->cycle_count + 1) & 0x1FFF);
    o->cycle_count = (uint16_t)((o->cycle_count & 0xFFF) +
                                (o->cycle_count >> 12));

    sustain_level = (o->sustain_level == 15)
                        ? (uint16_t)((0x3FF >> 5) << 5)
                        : (uint16_t)(o->sustain_level << 5);

    if (o->env_phase == 0 && o->attenuation == 0)
        o->env_phase = 1;                          /* attack -> decay     */
    if (o->env_phase == 1 && o->attenuation >= sustain_level)
        o->env_phase = 2;                          /* decay -> sustain    */

    switch (o->env_phase) {
    case 0:  r = o->attack_rate; break;
    case 1:  r = o->decay_rate; break;
    case 2:  r = o->sustain_rate; break;
    default: r = (uint16_t)((o->release_rate << 1) | 1); break;
    }
    rate = (r == 0) ? 0 : (uint16_t)(2 * r + o->key_scale_rate);
    if (rate > 63)
        rate = 63;

    shift = (rate >> 2) >= 11 ? 0 : 11 - (rate >> 2);
    if ((o->cycle_count & ((1u << shift) - 1)) != 0)
        return;
    idx = (o->cycle_count >> shift) & 7;
    inc = env_inc[rate][idx];

    if (o->env_phase == 0) {
        /* att += (!att * inc) >> 4 — the multiplication overflows to 16 bits,
         * like in hardware (spritesmind forum formula). Rates 62/63 do
         * nothing on attack (key-on already skips phase). */
        if (rate <= 61) {
            uint16_t notatt = (uint16_t)~o->attenuation;
            uint16_t step = (uint16_t)((uint16_t)(notatt * inc) >> 4);
            o->attenuation = (uint16_t)((o->attenuation + step) & 0x3FF);
        }
    } else {
        uint16_t a = o->attenuation;
        if (o->ssg_enabled) {
            /* in SSG-EG mode attenuation runs 4x, but only below $200 */
            if (a < 0x200)
                a = (uint16_t)(a + 4 * inc);
        } else {
            a = (uint16_t)(a + inc);
        }
        if (a > 0x3FF)
            a = 0x3FF;
        o->attenuation = a;
    }
}

static void env_key_on(YmOperator *o) {
    unsigned rate;
    if (o->env_phase != 3)
        return;                                    /* already in key-on */
    rate = 2u * o->attack_rate + o->key_scale_rate;
    if (rate >= 62) {
        o->env_phase = 1;                          /* pula o ataque */
        o->attenuation = 0;
    } else {
        o->env_phase = 0;
    }
    o->ssg_invert = 0;
}

static void env_key_off(YmOperator *o) {
    if (o->ssg_enabled && o->env_phase != 3 &&
        o->ssg_invert != o->ssg_attack)
        o->attenuation = (uint16_t)(0x200 - o->attenuation) & 0x3FF;
    o->env_phase = 3;
}

static uint16_t env_current_att(const YmOperator *o) {
    uint16_t att = o->attenuation;
    if (o->ssg_enabled && o->env_phase != 3 &&
        o->ssg_invert != o->ssg_attack)
        att = (uint16_t)(0x200 - att) & 0x3FF;
    att = (uint16_t)(att + (o->total_level << 3));  /* TL: 0,75 dB/passo */
    if (att > 0x3FF)
        att = 0x3FF;
    return att;
}

/* ---- operator phase and output (port of phase.rs + sample_clock) ------ */

static uint32_t phase_increment(const YmOperator *o, uint8_t lfo_counter,
                                uint8_t fm_sens) {
    uint16_t mod_fnum = lfo_freq_mod(lfo_counter, fm_sens, o->f_number);
    uint32_t shifted = ((uint32_t)mod_fnum << o->block) >> 2;
    uint8_t kc = key_code(o->f_number, o->block);
    uint32_t det = detune_tab[kc][o->detune & 3];
    uint32_t detuned = (o->detune & 4) ? ((shifted - det) & 0x1FFFF)
                                       : ((shifted + det) & 0x1FFFF);
    return (o->multiple == 0) ? (detuned >> 1) : (detuned * o->multiple);
}

static void phase_clock(Ym2612 *y, int ch, int op, uint8_t lfo_counter,
                        uint8_t fm_sens) {
    YmOperator *o = &y->ch[ch].op[op];
    uint32_t inc = phase_increment(o, lfo_counter, fm_sens);
    uint64_t acc = y->phase_frac[ch][op] + (uint64_t)inc * YM_CHIP_RATE;
    uint32_t host_inc = (uint32_t)(acc / y->sample_rate);
    y->phase_frac[ch][op] = acc % y->sample_rate;
    o->phase_counter = (o->phase_counter + host_inc) & 0xFFFFF;
    o->phase_out = (uint16_t)(o->phase_counter >> 10);
}

static int16_t op_sample_clock(YmOperator *o, int16_t mod) {
    uint16_t phase = (uint16_t)(o->phase_out + (uint16_t)mod);
    unsigned sign = phase & 0x200;
    uint16_t sine_att = log_sine[phase & 0x1FF];
    uint16_t env_att = env_current_att(o);
    uint16_t amp;

    if (o->am_enabled) {
        uint16_t v = (uint16_t)(env_att +
                                lfo_amp_mod(o->lfo_counter, o->am_sensitivity));
        if (v > 0x3FF)
            v = 0x3FF;
        env_att = v;
    }
    amp = att_to_amp((uint16_t)(sine_att + (env_att << 2)));
    o->out_prev = o->out;
    o->out = sign ? (int16_t)-(int16_t)amp : (int16_t)amp;
    return o->out;
}

static int16_t clamp_carriers(int32_t sum) {
    if (sum > YM_OP_MAX)
        sum = YM_OP_MAX;
    if (sum < YM_OP_MIN)
        sum = YM_OP_MIN;
    return (int16_t)sum;
}

/* ---- channel: algorithms with the chip pipeline ------------------------ */

static int16_t channel_sample(YmChannel *ch) {
    int32_t fbmod = 0;
    int16_t s = 0;

    if (ch->feedback_level)
        fbmod = (ch->op[0].out + ch->op[0].out_prev) >>
                (10 - ch->feedback_level);

    switch (ch->algorithm) {
    case 0: {
        int16_t m1 = op_sample_clock(&ch->op[0], (int16_t)fbmod);
        int16_t m2_old = ch->op[1].out;
        op_sample_clock(&ch->op[1], (int16_t)(m1 >> 1));
        {
            int16_t m3 = op_sample_clock(&ch->op[2], (int16_t)(m2_old >> 1));
            s = (int16_t)(op_sample_clock(&ch->op[3], (int16_t)(m3 >> 1)) &
                          YM_OUT_MASK);
        }
        break;
    }
    case 1: {
        int16_t m1_old = ch->op[0].out;
        int16_t m2_old;
        op_sample_clock(&ch->op[0], (int16_t)fbmod);
        m2_old = ch->op[1].out;
        op_sample_clock(&ch->op[1], 0);
        {
            int16_t m3 = op_sample_clock(&ch->op[2],
                                         (int16_t)((m1_old + m2_old) >> 1));
            s = (int16_t)(op_sample_clock(&ch->op[3], (int16_t)(m3 >> 1)) &
                          YM_OUT_MASK);
        }
        break;
    }
    case 2: {
        int16_t m1 = op_sample_clock(&ch->op[0], (int16_t)fbmod);
        int16_t m2_old = ch->op[1].out;
        op_sample_clock(&ch->op[1], 0);
        {
            int16_t m3 = op_sample_clock(&ch->op[2], (int16_t)(m2_old >> 1));
            s = (int16_t)(op_sample_clock(&ch->op[3],
                                          (int16_t)((m1 + m3) >> 1)) &
                          YM_OUT_MASK);
        }
        break;
    }
    case 3: {
        int16_t m1 = op_sample_clock(&ch->op[0], (int16_t)fbmod);
        int16_t m2_old = ch->op[1].out;
        op_sample_clock(&ch->op[1], (int16_t)(m1 >> 1));
        {
            int16_t m3 = op_sample_clock(&ch->op[2], 0);
            s = (int16_t)(op_sample_clock(&ch->op[3],
                                          (int16_t)((m2_old + m3) >> 1)) &
                          YM_OUT_MASK);
        }
        break;
    }
    case 4: {
        int16_t m1 = op_sample_clock(&ch->op[0], (int16_t)fbmod);
        int16_t c2 = op_sample_clock(&ch->op[1], (int16_t)(m1 >> 1));
        int16_t m3 = op_sample_clock(&ch->op[2], 0);
        int16_t c4 = op_sample_clock(&ch->op[3], (int16_t)(m3 >> 1));
        s = clamp_carriers(c2 + c4);
        break;
    }
    case 5: {
        int16_t m1_old = ch->op[0].out;
        int16_t m1 = op_sample_clock(&ch->op[0], (int16_t)fbmod);
        int16_t c2 = op_sample_clock(&ch->op[1], (int16_t)(m1 >> 1));
        int16_t c3 = op_sample_clock(&ch->op[2], (int16_t)(m1_old >> 1));
        int16_t c4 = op_sample_clock(&ch->op[3], (int16_t)(m1 >> 1));
        s = clamp_carriers(c2 + c3 + c4);
        break;
    }
    case 6: {
        int16_t m1 = op_sample_clock(&ch->op[0], (int16_t)fbmod);
        int16_t c2 = op_sample_clock(&ch->op[1], (int16_t)(m1 >> 1));
        int16_t c3 = op_sample_clock(&ch->op[2], 0);
        int16_t c4 = op_sample_clock(&ch->op[3], 0);
        s = clamp_carriers(c2 + c3 + c4);
        break;
    }
    default: {
        int16_t c1 = op_sample_clock(&ch->op[0], (int16_t)fbmod);
        int16_t c2 = op_sample_clock(&ch->op[1], 0);
        int16_t c3 = op_sample_clock(&ch->op[2], 0);
        int16_t c4 = op_sample_clock(&ch->op[3], 0);
        s = clamp_carriers(c1 + c2 + c3 + c4);
        break;
    }
    }
    ch->current_output = s;
    return s;
}

/* panning + "ladder effect" (+4/-3 DAC step offset of 1/32) — the
 * oracle enables emulate_ym2612_ladder_effect by default. */
static int16_t apply_panning(int16_t sample, int pan) {
    int p = pan ? 1 : 0;
    int adj = sample >= 0 ? 4 : -(4 - p);
    return (int16_t)(sample * p + (adj << 5));
}

/* ---- escrita de registradores ---------------------------------------- */

static void update_phase_generators(YmChannel *c) {
    int i;
    if (!c->mode_multiple) {
        for (i = 0; i < 4; i++) {
            c->op[i].f_number = c->f_number;
            c->op[i].block = c->block;
            env_update_ksr(&c->op[i]);
        }
    } else {
        for (i = 0; i < 3; i++) {
            c->op[i].f_number = c->op_f_number[i];
            c->op[i].block = c->op_block[i];
            env_update_ksr(&c->op[i]);
        }
        c->op[3].f_number = c->f_number;
        c->op[3].block = c->block;
        env_update_ksr(&c->op[3]);
    }
}

static void write_op_reg(Ym2612 *y, unsigned base, uint8_t reg, uint8_t value) {
    unsigned off = reg & 3;
    unsigned opi;
    YmOperator *o;

    if (off == 3)
        return;                       /* channel 4 does not exist in the group */
    /* the order of operators in the registers is 1, 3, 2, 4 */
    opi = ((reg & 0x08) >> 3) | ((reg & 0x04) >> 1);
    o = &y->ch[base + off].op[opi];
    switch (reg >> 4) {
    case 0x3:
        o->multiple = value & 0x0F;
        o->detune = (value >> 4) & 0x07;
        break;
    case 0x4:
        o->total_level = value & 0x7F;
        break;
    case 0x5:
        o->attack_rate = value & 0x1F;
        o->key_scale = (value >> 6) & 0x03;
        env_update_ksr(o);
        break;
    case 0x6:
        o->decay_rate = value & 0x1F;
        o->am_enabled = (value >> 7) & 1;
        break;
    case 0x7:
        o->sustain_rate = value & 0x1F;
        break;
    case 0x8:
        o->release_rate = value & 0x0F;
        o->sustain_level = (value >> 4) & 0x0F;
        break;
    default:                      /* $90: SSG-EG (saved; clock not running) */
        o->ssg_enabled = (value >> 3) & 1;
        o->ssg_attack = (value >> 2) & 1;
        o->ssg_alternate = (value >> 1) & 1;
        o->ssg_hold = value & 1;
        break;
    }
}

static void write_ch_reg(Ym2612 *y, unsigned base, uint8_t reg, uint8_t value) {
    unsigned off = reg & 3;
    YmChannel *c;

    if (reg >= 0xA0 && reg <= 0xA2) {
        c = &y->ch[base + off];
        c->f_number = (uint16_t)((c->pending_fnum_high << 8) | value);
        c->block = c->pending_block;
        update_phase_generators(c);
    } else if (reg >= 0xA4 && reg <= 0xA6) {
        c = &y->ch[base + off];
        c->pending_fnum_high = value & 7;
        c->pending_block = (value >> 3) & 7;
    } else if (reg >= 0xA8 && reg <= 0xAA) {
        unsigned opi = (reg == 0xA8) ? 2u : (reg == 0xA9) ? 0u : 1u;
        c = &y->ch[base + 2];
        c->op_f_number[opi] =
            (uint16_t)((c->pending_op_fnum_high[opi] << 8) | value);
        c->op_block[opi] = c->pending_op_block[opi];
        if (c->mode_multiple)
            update_phase_generators(c);
    } else if (reg >= 0xAC && reg <= 0xAE) {
        unsigned opi = (reg == 0xAC) ? 2u : (reg == 0xAD) ? 0u : 1u;
        c = &y->ch[base + 2];
        c->pending_op_fnum_high[opi] = value & 7;
        c->pending_op_block[opi] = (value >> 3) & 7;
    } else if (reg >= 0xB0 && reg <= 0xB2) {
        c = &y->ch[base + off];
        c->algorithm = value & 7;
        c->feedback_level = (value >> 3) & 7;
    } else if (reg >= 0xB4 && reg <= 0xB6) {
        c = &y->ch[base + off];
        c->l_output = (value >> 7) & 1;
        c->r_output = (value >> 6) & 1;
        c->am_sensitivity = (value >> 4) & 3;
        c->fm_sensitivity = value & 7;
    }
}

static void write_group(Ym2612 *y, unsigned group, uint8_t reg, uint8_t value) {
    unsigned base = group ? 3u : 0u;

    if (!group) {
        switch (reg) {
        case 0x22:                       /* LFO: on/off + frequency */
            y->lfo_enabled = (value >> 3) & 1;
            if (!y->lfo_enabled)
                y->lfo_counter = 0;
            y->lfo_freq = value & 7;
            y->lfo_max_div = lfo_div[y->lfo_freq];
            return;
        case 0x24: case 0x25: case 0x26:
            return;                      /* timers (the port does not use timer IRQ) */
        case 0x27:                       /* multiple mode of channel 3 */
            y->ch[2].mode_multiple = (value & 0xC0) ? 1 : 0;
            update_phase_generators(&y->ch[2]);
            return;
        case 0x28: {                     /* key on/off por operador */
            /* the group comes from bit 2 of the value (0 = channels 1-3, 1 = 4-6),
             * not from the port where $28 was written */
            unsigned idx = ((value & 0x04) ? 3u : 0u) + (value & 3);
            YmChannel *c;
            unsigned any = 0;
            int i;
            if ((value & 3) >= 3 || idx >= 6)
                return;
            c = &y->ch[idx];
            for (i = 0; i < 4; i++) {
                int on = (value >> (4 + i)) & 1;
                if (on) {
                    if (c->op[i].env_phase == 3) {
                        c->op[i].phase_counter = 0;
                        c->op[i].phase_out = 0;
                        c->op[i].out = 0;
                        c->op[i].out_prev = 0;
                        env_key_on(&c->op[i]);
                    }
                } else {
                    env_key_off(&c->op[i]);
                }
                if (c->op[i].env_phase != 3)
                    any = 1;
            }
            y->key[idx] = (uint8_t)(any ? 1 : 0);
            return;
        }
        case 0x2A:                       /* DAC: amostra do canal 6 */
            y->dac_sample = value;
            return;
        case 0x2B:
            y->dac_enabled = (value >> 7) & 1;
            return;
        default:
            break;
        }
    }
    if (reg >= 0x30 && reg <= 0x9F)
        write_op_reg(y, base, reg, value);
    else if (reg >= 0xA0 && reg <= 0xBF)
        write_ch_reg(y, base, reg, value);
}

void ym2612_write(Ym2612 *y, unsigned addr, unsigned value) {
    unsigned bank, reg;

    if (addr & 1) {
        /* data write: each PORT has its own address latch
         * ($4000/$4001 = bank 0, $4002/$4003 = bank 1) — the driver interleaves
         * the two ports, so a single latch swaps the registers. */
        bank = (addr >> 1) & 1;
        reg = y->addr[bank];
        y->reg[bank][reg] = (uint8_t)value;
        y->writes++;
        if (reg == 0x28) {
            y->last_keyon = (uint8_t)value;
            y->keyon_log[y->keyon_n & 63u] = (uint8_t)value;
            y->keyon_n++;
            if ((value & 0xF0) != 0)
                y->key_ons++;
        }
        write_group(y, bank, (uint8_t)reg, (uint8_t)value);
        return;
    }
    y->addr[(addr >> 1) & 1] = (uint8_t)value;
}

/* ---- API ------------------------------------------------------------- */

void ym2612_init(Ym2612 *y, unsigned sample_rate) {
    int ch, op;

    memset(y, 0, sizeof *y);
    y->sample_rate = sample_rate ? sample_rate : 44100;
    y->lfo_max_div = lfo_div[0];
    for (ch = 0; ch < 6; ch++) {
        for (op = 0; op < 4; op++) {
            YmOperator *o = &y->ch[ch].op[op];
            o->attenuation = 0x3FF;      /* silence */
            o->env_phase = 3;            /* release */
            o->cycle_count = 1;          /* initial oracle state */
        }
        y->ch[ch].l_output = 1;
        y->ch[ch].r_output = 1;
    }
    if (!tables_ready)
        tables_init();
}

void ym2612_render(Ym2612 *y, int16_t *dst, unsigned frames) {
    unsigned i;
    int ch, op;

    if (!tables_ready)
        tables_init();
    for (i = 0; i < frames; i++) {
        /* envelope: an update every 3 chip samples */
        y->env_accum += YM_CHIP_RATE;
        if (y->env_accum >= 3u * y->sample_rate) {
            y->env_accum -= 3u * y->sample_rate;
            for (ch = 0; ch < 6; ch++)
                for (op = 0; op < 4; op++)
                    env_clock(&y->ch[ch].op[op]);
        }
        /* LFO: one tick per chip sample */
        y->lfo_accum += YM_CHIP_RATE;
        while (y->lfo_accum >= y->sample_rate) {
            y->lfo_accum -= y->sample_rate;
            lfo_tick(y);
        }
        {
            int32_t sum_l = 0, sum_r = 0;
            for (ch = 0; ch < 6; ch++) {
                YmChannel *c = &y->ch[ch];
                int16_t smp;

                for (op = 0; op < 4; op++) {
                    phase_clock(y, ch, op, y->lfo_counter, c->fm_sensitivity);
                    c->op[op].lfo_counter = y->lfo_counter;
                    c->op[op].am_sensitivity = c->am_sensitivity;
                }
                if (ch == 5 && y->dac_enabled)
                    /* channel 6 in DAC mode: 8-bit signed PCM sample
                     * (same conversion as the oracle) */
                    smp = (int16_t)((y->dac_sample - 128) << 6);
                else
                    smp = channel_sample(c);
                sum_l += apply_panning(smp, c->l_output);
                sum_r += apply_panning(smp, c->r_output);
            }
            {
                /* mono (L+R)/2 on the console WAV scale: each channel is at most +-49152, so (L+R)/2 * 32767/49152. */
                int32_t mono2 = sum_l + sum_r;
                int64_t v = ((int64_t)mono2 * 32767 +
                             (mono2 >= 0 ? 49152 : -49152)) / 98304;
                if (v > 32767)
                    v = 32767;
                if (v < -32768)
                    v = -32768;
                dst[i] = (int16_t)v;
            }
        }
    }
}
