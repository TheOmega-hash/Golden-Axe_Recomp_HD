/* ga_audio.h — host audio device (SDL2) for the Z80 core.
 *
 * Sound is now real: `GaSound` (src/decomp/ga_sound.c) runs the ROM driver
 * on the Z80 and generates YM2612 + PSG samples; this module just feeds those
 * samples to the device (circular buffer fed by the host and consumed by the
 * SDL callback).
 *
 * `ga_audio_test_tone(1)` remains available to prove the path without the
 * driver (440 Hz tone).
 *
 * Observability (--audio-test): `ga_audio_report` prints the peak/RMS of the
 * samples queued by the HOST (`produced`) and those consumed by the CALLBACK
 * (`consumed`), the number of callback calls, the `len` of the last call, and
 * ring underruns. If the device opens but the callback doesn't consume, the
 * problem is the device; if the callback consumes and the peak is 0, the
 * problem is the sound core; if the peak is high, sound is coming out.
 *
 * Gain: YM2612 + PSG samples pass through a master Q8 gain (default
 * GA_AUDIO_GAIN_PADRAO = 1.5x) with clipping — without this, simplified FM
 * would come out too low and the user wouldn't hear the music.
 *
 * Opening with fallback: tries 44100/S16, 48000/S16, 44100/F32, and 48000/F32;
 * whichever opens becomes `have` and is printed to the console (with the SDL
 * driver).
 */
#ifndef GA_AUDIO_H
#define GA_AUDIO_H

#ifdef __cplusplus
extern "C" {
#endif

#define GA_AUDIO_RING 32768           /* samples (stereo frames)         */
#define GA_AUDIO_GAIN_PADRAO 256      /* 1.0x in Q8 (the core already limits)    */

typedef struct GaAudio {
    int  opened;
    int  test_tone;             /* 1 = continuous test tone              */
    unsigned sample_rate;
    unsigned phase;             /* tone phase (16.16)                    */
    unsigned long long frames;  /* amostras geradas                       */
    unsigned long long ym_writes;
    unsigned long long psg_writes;
    unsigned char last_ym_addr, last_ym_data;
    unsigned char last_psg;

    /* the format that SDL actually opened (SDL_OpenAudio) */
    unsigned have_freq, have_samples, have_channels, have_format;
    unsigned want_format;       /* formato pedido (S16/F32)               */
    const char *driver;         /* SDL_GetCurrentAudioDriver()            */

    /* buffer circular (produtor: host; consumidor: callback do SDL) */
    short    ring[GA_AUDIO_RING];
    volatile unsigned rd, wr;

    /* statistics since the last report (producer = ga_audio_push,
     * consumer = ga_audio_mix/callback) */
    unsigned long long produced, consumed;
    unsigned long long win_push, win_mix;
    unsigned long long cb_calls;  /* chamadas do callback desde o report   */
    unsigned           last_len;  /* length (bytes) of the last call         */
    unsigned long long underruns; /* quadros silenciosos por anel vazio    */
    int    peak_push, peak_mix;
    double sum2_push, sum2_mix;
    int    gain_q8;               /* ganho mestre (Q8; 256 = 1.0)          */
} GaAudio;

/* Opens the device (silent) with fallback. Returns 0 on error. */
int  ga_audio_open(GaAudio *a, unsigned sample_rate);
void ga_audio_close(GaAudio *a);
/* Liga/desliga o tom de teste (440 Hz). */
void ga_audio_test_tone(GaAudio *a, int on);
/* Master gain in Q8 (256 = 1.0; 0/negative = default). */
void ga_audio_set_gain(GaAudio *a, int q8);
/* Chip writes (called by the Z80/YM/PSG core). */
void ga_audio_ym2612(GaAudio *a, unsigned char addr, unsigned char data);
void ga_audio_psg(GaAudio *a, unsigned char data);
/* Queue `n` mono samples (the host duplicates in stereo, with gain). */
void ga_audio_push(GaAudio *a, const short *mono, unsigned n);
/* Mixes pending samples (called by the SDL callback). */
void ga_audio_mix(GaAudio *a, short *dst, unsigned frames);
/* Imprime pico/RMS da janela (produzido/consumido) e zera se `reset`. */
void ga_audio_report(GaAudio *a, const char *tag, int reset);

#ifdef __cplusplus
}
#endif
#endif /* GA_AUDIO_H */
