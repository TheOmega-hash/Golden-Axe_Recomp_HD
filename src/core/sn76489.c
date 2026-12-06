/* sn76489.c — PSG do Mega Drive (ver sn76489.h). */
#include "sn76489.h"

#include <string.h>

void sn76489_init(Sn76489 *s, unsigned sample_rate) {
    memset(s, 0, sizeof *s);
    s->sample_rate = sample_rate ? sample_rate : 44100;
    /* clock do PSG = 3.579545 MHz; cada passo de contagem = 16 clocks */
    s->clock_div = 3579545u / (16u * s->sample_rate);
    if (!s->clock_div)
        s->clock_div = 1;
    s->vol[0] = s->vol[1] = s->vol[2] = s->vol[3] = 15;
    s->lfsr = 0x8000;
}

/* O SN76489 seleciona o registrador pelos 3 bits do latch (rrr): 0-2 = tom
 * dos canais 0-2, 3 = ruído, 4-6 = VOLUME dos canais 0-2, 7 = volume do
 * ruído. O latch de um registrador de TOM não mexe no volume (o port antigo
 * lia o nibble alto do latch como volume e escrevia volumes lixo: canais com
 * volume 0 = máximo deixavam um tom preso e mascaravam a música). */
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
                /* ruído: taxa do modo (0..3) */
                static const uint16_t nrate[4] = { 0x10, 0x20, 0x40, 0x08 };
                if ((s->noise_mode & 3) == 3)
                    period = s->tone[2] ? s->tone[2] : 1;
                else
                    period = nrate[s->noise_mode & 3];
            } else {
                /* Tom 0: no chip a saída fica acima do audível (~112 kHz); o
                 * driver do Golden Axe usa `tone 0 + volume máximo` como canal
                 * SILENCIOSO (tabela $0650: 80 00 A0 00 C0 00). Aqui o canal
                 * com período 0 não contribui (o clamp antigo para 1 virava um
                 * tom de ~4,4 kHz preso que mascarava a música). */
                period = s->tone[ch];
                if (period == 0)
                    mute = 1;
            }
            if (s->counter[ch] == 0) {
                s->counter[ch] = period * s->clock_div;
                s->out[ch] = !s->out[ch];
                if (ch == 3) {
                    /* LFSR: branco (bit2) ou periódico */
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
                /* O canal é push-pull: a saída é SIMÉTRICA em torno de 0 (o
                 * original somava só o semiciclo positivo e virava um quadrado
                 * com offset DC, que não é audível mas comia metade do
                 * headroom do mix). */
                int v = (15 - s->vol[ch]) * 300;
                mix += s->out[ch] ? v : -v;
            }
        }
        if (mix > 32767) mix = 32767;
        dst[i] = (int16_t)mix;
    }
}
