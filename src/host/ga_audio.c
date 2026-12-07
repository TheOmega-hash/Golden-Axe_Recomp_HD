/* ga_audio.c — dispositivo SDL2 + buffer circular (ver ga_audio.h). */
#include "ga_audio.h"

#include <SDL.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void audio_callback(void *user, Uint8 *stream, int len)
{
    GaAudio *a = (GaAudio *)user;

    a->cb_calls++;
    a->last_len = (unsigned)len;
    if (a->have_format == AUDIO_F32SYS || a->have_format == AUDIO_F32LSB ||
        a->have_format == AUDIO_F32MSB) {
        /* The callback receives the device format as-is (when no conversion is applied): 1 frame = 2 floats = 8 bytes. */
        unsigned frames = (unsigned)(len / (2 * (int)sizeof(float)));
        unsigned i;
        for (i = 0; i < frames; i++) {
            short s = 0;
            if (a->rd != a->wr) {
                s = a->ring[a->rd];
                a->rd = (a->rd + 1u) % GA_AUDIO_RING;
            } else {
                a->underruns++;
            }
            ((float *)stream)[2 * i] = (float)s / 32768.0f;
            ((float *)stream)[2 * i + 1] = (float)s / 32768.0f;
            if (s) {
                int v = s < 0 ? -(int)s : (int)s;
                if (v > a->peak_mix)
                    a->peak_mix = v;
                a->sum2_mix += (double)s * (double)s;
            }
            a->win_mix++;
            a->consumed++;
        }
        a->frames += frames;
        return;
    }
    /* S16: 1 frame = 2 shorts = 4 bytes */
    ga_audio_mix(a, (short *)stream, (unsigned)(len / (2 * (int)sizeof(short))));
}

/* Opens the device. The bug that made the game mute: SDL/WASAPI opened in
 * F32 and, with the callback requesting S16, the conversion layer requested ~2x the
 * frames from the device (len = 3528 B at 100 Hz = 882 frames per call) —
 * the ring emptied (46% of underruns) and produced choppy silence. Now, if the
 * device opens in F32, it is reopened requesting F32 (without conversion) and the
 * callback writes float; consumption matches the real rate again. */
int ga_audio_open(GaAudio *a, unsigned sample_rate)
{
    static const struct { unsigned rate; Uint16 fmt; } tries[] = {
        { 44100, AUDIO_S16SYS }, { 48000, AUDIO_S16SYS },
        { 44100, AUDIO_F32SYS }, { 48000, AUDIO_F32SYS },
    };
    unsigned i;

    memset(a, 0, sizeof *a);
    a->sample_rate = sample_rate ? sample_rate : 44100;
    a->gain_q8 = GA_AUDIO_GAIN_PADRAO;

    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "[audio] SDL_InitSubSystem(AUDIO) falhou: %s\n",
                SDL_GetError());
        return 0;
    }

    for (i = 0; i < sizeof tries / sizeof tries[0]; i++) {
        SDL_AudioSpec want, have;
        unsigned rate = sample_rate ? sample_rate : tries[i].rate;
        Uint16 fmt = tries[i].fmt;

        memset(&want, 0, sizeof want);
        want.freq = (int)rate;
        want.format = fmt;
        want.channels = 2;
        want.samples = 1024;
        want.callback = audio_callback;
        want.userdata = a;

        memset(&have, 0, sizeof have);
        if (SDL_OpenAudio(&want, &have) != 0) {
            fprintf(stderr, "[audio] tentativa %u Hz/formato %04X falhou: %s\n",
                    rate, fmt, SDL_GetError());
            continue;
        }
        /* If the device opened in F32 and we request S16, it reopens in F32: without the
         * conversion the callback receives the correct len (twice that would be consumed). */
        if (fmt == AUDIO_S16SYS &&
            (have.format == AUDIO_F32SYS || have.format == AUDIO_F32LSB ||
             have.format == AUDIO_F32MSB)) {
            SDL_CloseAudio();
            fmt = AUDIO_F32SYS;
            memset(&want, 0, sizeof want);
            want.freq = (int)rate;
            want.format = fmt;
            want.channels = 2;
            want.samples = 1024;
            want.callback = audio_callback;
            want.userdata = a;
            if (SDL_OpenAudio(&want, &have) != 0) {
                fprintf(stderr, "[audio] reabertura em F32 falhou: %s\n",
                        SDL_GetError());
                continue;
            }
            printf("[audio] dispositivo nativo em F32: reaberto pedindo F32 "
                   "(evita a conversao que consumia 2x)\n");
        }
        a->have_freq = (unsigned)have.freq;
        a->have_samples = (unsigned)have.samples;
        a->have_channels = (unsigned)have.channels;
        a->have_format = (unsigned)have.format;
        a->want_format = (unsigned)want.format;
        a->driver = SDL_GetCurrentAudioDriver();
        a->opened = 1;
        SDL_PauseAudio(0);
        printf("[audio] dispositivo aberto: driver %s, %u Hz, %u canal(is), "
               "formato obtido %04X (pedido %04X), buffer %u amostras "
               "(pedido %u Hz/%s/2/%u)\n",
               a->driver ? a->driver : "?", a->have_freq, a->have_channels,
               a->have_format, a->want_format, a->have_samples,
               a->sample_rate,
               (fmt == AUDIO_F32SYS || fmt == AUDIO_F32LSB) ? "F32" : "S16",
               (unsigned)want.samples);
        if (i > 0)
            printf("[audio] fallback: a 1a tentativa (44100/S16) nao abriu; "
                   "usei %u Hz/formato %04X\n", rate, fmt);
        return 1;
    }
    fprintf(stderr, "[audio] nenhuma configuracao abriu o dispositivo "
                    "(tentei 44100/48000 x S16/F32)\n");
    return 0;
}

void ga_audio_close(GaAudio *a)
{
    if (!a->opened)
        return;
    SDL_CloseAudio();
    a->opened = 0;
}

void ga_audio_test_tone(GaAudio *a, int on)
{
    a->test_tone = on ? 1 : 0;
}

void ga_audio_set_gain(GaAudio *a, int q8)
{
    a->gain_q8 = q8 > 0 ? q8 : GA_AUDIO_GAIN_PADRAO;
}

void ga_audio_ym2612(GaAudio *a, unsigned char addr, unsigned char data)
{
    a->ym_writes++;
    a->last_ym_addr = addr;
    a->last_ym_data = data;
}

void ga_audio_psg(GaAudio *a, unsigned char data)
{
    a->psg_writes++;
    a->last_psg = data;
}

void ga_audio_push(GaAudio *a, const short *mono, unsigned n)
{
    unsigned i;
    int g = a->gain_q8;
    for (i = 0; i < n; i++) {
        unsigned next = (a->wr + 1u) % GA_AUDIO_RING;
        int v = (int)mono[i] * g / 256;      /* ganho mestre (Q8) */
        short s;
        if (next == a->rd)
            return;                          /* cheio: descarta o resto */
        if (v > 32767) v = 32767;
        if (v < -32768) v = -32768;
        s = (short)v;
        a->ring[a->wr] = s;
        a->wr = next;
        v = s < 0 ? -s : s;
        if (v > a->peak_push)
            a->peak_push = v;
        a->sum2_push += (double)s * (double)s;
        a->win_push++;
        a->produced++;
    }
}

void ga_audio_mix(GaAudio *a, short *dst, unsigned frames)
{
    unsigned i;

    if (a->test_tone) {
        /* 440 Hz tone: phase at 16.16 (advance = 440 * 65536 / rate). */
        unsigned step = (unsigned)((440u * 65536u) / a->sample_rate);
        for (i = 0; i < frames; i++) {
            short s = (a->phase & 0x8000u) ? 6000 : (short)-6000;
            dst[2 * i] = s;
            dst[2 * i + 1] = s;
            a->phase += step;
        }
    } else {
        for (i = 0; i < frames; i++) {
            short s = 0;
            if (a->rd != a->wr) {
                s = a->ring[a->rd];
                a->rd = (a->rd + 1u) % GA_AUDIO_RING;
            } else {
                a->underruns++;              /* empty ring: silence output */
            }
            dst[2 * i] = s;
            dst[2 * i + 1] = s;
            if (s) {
                int v = s < 0 ? -(int)s : (int)s;
                if (v > a->peak_mix)
                    a->peak_mix = v;
                a->sum2_mix += (double)s * (double)s;
            }
            a->win_mix++;
            a->consumed++;
        }
    }
    a->frames += frames;
}

void ga_audio_report(GaAudio *a, const char *tag, int reset)
{
    double rms_p = a->win_push ? sqrt(a->sum2_push / (double)a->win_push) : 0.0;
    double rms_m = a->win_mix ? sqrt(a->sum2_mix / (double)a->win_mix) : 0.0;

    printf("[audio] %s: produzido %llu amostras (pico %d, rms %.0f) | "
           "consumido %llu (pico %d, rms %.0f, subruns %llu, %llu cb, "
           "ultimo len %u B)%s\n",
           tag ? tag : "", a->win_push, a->peak_push, rms_p,
           a->win_mix, a->peak_mix, rms_m, a->underruns, a->cb_calls,
           a->last_len, a->opened ? "" : " [dispositivo NAO aberto]");
    if (reset) {
        a->win_push = a->win_mix = 0;
        a->peak_push = a->peak_mix = 0;
        a->sum2_push = a->sum2_mix = 0.0;
        a->underruns = 0;
        a->cb_calls = 0;
    }
}
