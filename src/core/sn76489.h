/* sn76489.h — PSG (SN76489) do Mega Drive: 3 tons + ruído.
 *
 * O driver escreve bytes no port $7F11 do Z80 (o latch alterna entre o
 * registrador e o dado). O volume é ativo-baixo (0 = máximo) com 4 bits.
 */
#ifndef GA_SN76489_H
#define GA_SN76489_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Sn76489 {
    uint16_t tone[4];             /* N de contagem (10 bits)               */
    uint8_t  vol[4];              /* 0 = máximo .. 15 = mudo               */
    uint8_t  latch;               /* último registrador selecionado        */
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
