/* sn76489.c — PSG do Mega Drive (ver sn76489.h). */
#include "sn76489.h"

#include <string.h>

void sn76489_init(Sn76489 *s, unsigned sample_rate) {
    memset(s, 0, sizeof *s);
    s->sample_rate = sample_rate ? sample_rate : 44100;
    /* PSG clock = 3.579545 MHz; each count step = 16 clocks */
    s->clock_div = 3579545u / (16u * s->sample_rate);
    if (!s->clock_div)
        s->clock_div = 1;
    s->vol[0] = s->vol[1] = s->vol[2] = s->vol[3] = 15;
    s->lfsr = 0x8000;
}

/* The SN76489 selects the register via the 3 latch bits (rrr): 0-2 = tone
 * for channels 0-2, 3 = noise, 4-6 = VOLUME for channels 0-2, 7 = noise
 * volume. The latch for a TONE register does not affect volume (the old port
 * read the high nibble of the latch as volume and wrote garbage volumes: channels
 * with volume 0 = maximum left a tone stuck and masked the music). */
void sn76489_write(Sn76489 *s, unsigned value) {
    if (value & 0x80) {
        s->latch = (uint8_t)((value >> 4) & 7);
        if (s->latch & 4) {
            s->vol[s->latch & 3] = (uint8_t)(value & 0x0F);
        } else if ((s->latch & 3) == 3) {
            s->noise_mode = (uint8_t)(value & 7);
        } else {
            s->tone[s->latch & 3] =
                (uint16_t)((s->tone[s->latch & 3] & 0x3F0) | (value & 0x0F));
        }
    } else {
        if (s->latch & 4) {
            s->vol[s->latch & 3] = (uint8_t)(value & 0x0F);
        } else if ((s->latch & 3) == 3) {
            s->noise_mode = (uint8_t)(value & 7);
        } else {
            s->tone[s->latch & 3] =
                (uint16_t)((s->tone[s->latch & 3] & 0x00F) | ((value & 0x3F) << 4));
        }
    }
}

void sn76489_render(Sn76489 *s, int16_t *dst, unsigned frames) {
    unsigned i;
    int ch;

    for (i = 0; i < frames; i++) {
        int mix = 0;
        for (ch = 0; ch < 4; ch++) {
            uint32_t period;
            int mute = 0;
            if (ch == 3) {
                /* noise: mode rate (0..3) */
                static const uint16_t nrate[4] = { 0x10, 0x20, 0x40, 0x08 };
                if ((s->noise_mode & 3) == 3)
                    period = s->tone[2] ? s->tone[2] : 1;
                else
                    period = nrate[s->noise_mode & 3];
            } else {
                /* Tom 0: the chip output is above the audible range (~112 kHz); the Golden Axe driver uses `tone 0 + maximum volume` as the
                 * SILENT channel (table $0650: 80 00 A0 00 C0 00). Here the channel
                 * with period 0 does not contribute (the old clamp to 1 used to produce a
                 * ~4.4 kHz stuck tone that masked the music). */
                period = s->tone[ch];
                if (period == 0)
                    mute = 1;
            }
            if (s->counter[ch] == 0) {
                s->counter[ch] = period * s->clock_div;
                s->out[ch] = !s->out[ch];
                if (ch == 3) {
                    /* LFSR: white (bit2) or periodic */
                    uint32_t bit = s->lfsr & 1;
                    if (s->noise_mode & 4) {
                        uint32_t fb = ((s->lfsr >> 0) ^ (s->lfsr >> 3)) & 1;
                        s->lfsr = (s->lfsr >> 1) | (fb << 15);
                    } else {
                        s->lfsr = (s->lfsr >> 1) | (bit << 15);
                    }
                    s->out[ch] = (int)(s->lfsr & 1);
                }
            } else {
                s->counter[ch]--;
            }
            if (!mute && s->vol[ch] != 15) {
                /* The channel is push-pull: the output is SYMMETRICAL around 0 (the
                 * original summed only the positive half-cycle and turned into a
                 * square wave with DC offset, which is inaudible but ate half of
                 * the mix's headroom). */
                int v = (15 - s->vol[ch]) * 300;
                mix += s->out[ch] ? v : -v;
            }
        }
        if (mix > 32767) mix = 32767;
        dst[i] = (int16_t)mix;
    }
}
