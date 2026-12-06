/* ga_audio.h — dispositivo de áudio do host (SDL2) para o núcleo Z80.
 *
 * O som agora vem de verdade: o `GaSound` (src/decomp/ga_sound.c) roda o
 * driver da ROM no Z80 e gera amostras do YM2612 + PSG; este módulo só leva
 * essas amostras ao dispositivo (buffer circular alimentado pelo host e
 * consumido pelo callback do SDL).
 *
 * `ga_audio_test_tone(1)` continua disponível para provar o caminho sem o
 * driver (tom de 440 Hz).
 *
 * Observabilidade (--audio-test): `ga_audio_report` imprime o pico/RMS das
 * amostras que o HOST enfileirou (`produced`) e das que o CALLBACK consumiu
 * (`consumed`), o nº de chamadas do callback, o `len` da última chamada e os
 * underruns do anel. Se o dispositivo abre mas o callback não consome, o
 * problema é o dispositivo; se o callback consome e o pico é 0, o problema é
 * o núcleo de som; se o pico é alto, o som está saindo.
 *
 * Ganho: as amostras do YM2612 + PSG passam por um ganho mestre Q8 (padrão
 * GA_AUDIO_GAIN_PADRAO = 1,5x) com clip — sem isso o FM simplificado saía
 * baixo demais e o usuário não ouvia a música.
 *
 * Abertura com fallback: tenta 44100/S16, 48000/S16, 44100/F32 e 48000/F32;
 * a que abrir vira o `have` e é impressa no console (com o driver do SDL).
 */
#ifndef GA_AUDIO_H
#define GA_AUDIO_H

#ifdef __cplusplus
extern "C" {
#endif

#define GA_AUDIO_RING 32768           /* amostras (frames estéreo)         */
#define GA_AUDIO_GAIN_PADRAO 256      /* 1.0x em Q8 (o núcleo já limita)    */

typedef struct GaAudio {
    int  opened;
    int  test_tone;             /* 1 = tom de teste contínuo              */
    unsigned sample_rate;
    unsigned phase;             /* fase do tom (16.16)                    */
    unsigned long long frames;  /* amostras geradas                       */
    unsigned long long ym_writes;
    unsigned long long psg_writes;
    unsigned char last_ym_addr, last_ym_data;
    unsigned char last_psg;

    /* formato que o SDL realmente abriu (SDL_OpenAudio) */
    unsigned have_freq, have_samples, have_channels, have_format;
    unsigned want_format;       /* formato pedido (S16/F32)               */
    const char *driver;         /* SDL_GetCurrentAudioDriver()            */

    /* buffer circular (produtor: host; consumidor: callback do SDL) */
    short    ring[GA_AUDIO_RING];
    volatile unsigned rd, wr;

    /* estatística desde o último report (produtor = ga_audio_push,
     * consumidor = ga_audio_mix/callback) */
    unsigned long long produced, consumed;
    unsigned long long win_push, win_mix;
    unsigned long long cb_calls;  /* chamadas do callback desde o report   */
    unsigned           last_len;  /* len (bytes) da última chamada         */
    unsigned long long underruns; /* quadros silenciosos por anel vazio    */
    int    peak_push, peak_mix;
    double sum2_push, sum2_mix;
    int    gain_q8;               /* ganho mestre (Q8; 256 = 1.0)          */
} GaAudio;

/* Abre o dispositivo (silencioso) com fallback. Devolve 0 em erro. */
int  ga_audio_open(GaAudio *a, unsigned sample_rate);
void ga_audio_close(GaAudio *a);
/* Liga/desliga o tom de teste (440 Hz). */
void ga_audio_test_tone(GaAudio *a, int on);
/* Ganho mestre em Q8 (256 = 1.0; 0/negativo = padrão). */
void ga_audio_set_gain(GaAudio *a, int q8);
/* Escritas dos chips (chamadas pelo núcleo Z80/YM/PSG). */
void ga_audio_ym2612(GaAudio *a, unsigned char addr, unsigned char data);
void ga_audio_psg(GaAudio *a, unsigned char data);
/* Enfileira `n` amostras mono (o host duplica em estéreo, com ganho). */
void ga_audio_push(GaAudio *a, const short *mono, unsigned n);
/* Mistura as amostras pendentes (chamado pelo callback SDL). */
void ga_audio_mix(GaAudio *a, short *dst, unsigned frames);
/* Imprime pico/RMS da janela (produzido/consumido) e zera se `reset`. */
void ga_audio_report(GaAudio *a, const char *tag, int reset);

#ifdef __cplusplus
}
#endif
#endif /* GA_AUDIO_H */
