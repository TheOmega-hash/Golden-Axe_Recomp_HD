/* sn76489.h — PSG (SN76489) of the Mega Drive: 3 tones + noise.
 *
 * The driver writes bytes to the Z80 port $7F11 (the latch alternates between
 * the register and the data). The volume is active-low (0 = maximum) with 4 bits.
 */
#ifndef GA_SN76489_H
#define GA_SN76489_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Sn76489 {
    uint16_t tone[4];             /* N de contagem (10 bits)               */
    uint8_t  vol[4];              /* 0 = maximum .. 15 = mute               */
    uint8_t  latch;               /* last selected register                 */
    uint8_t  noise_mode;          /* bit2 = branco, bits1-0 = taxa         */
    uint32_t counter[4];
    uint32_t lfsr;
    int      out[4];
    unsigned sample_rate;
    unsigned clock_div;           /* clock/(16*sample_rate)                */
} Sn76489;

void sn76489_init(Sn76489 *s, unsigned sample_rate);
void sn76489_write(Sn76489 *s, unsigned value);
void sn76489_render(Sn76489 *s, int16_t *dst, unsigned frames);

#ifdef __cplusplus
}
#endif
#endif /* GA_SN76489_H */
