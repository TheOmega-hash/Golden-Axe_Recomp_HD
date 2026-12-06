/* ga_aspect.h — presets de aspecto do menu de vídeo (F1) e do --wide.
 *
 * A altura do quadro é a do console (224 px); a largura vem do aspecto:
 *
 *   4:3   -> 320 px (o quadro NATIVO do VDP; o console é 320x224 e o port
 *            mantém esse miolo pixel a pixel)
 *   16:9  -> 224*16/9  = 398,2 -> 400 (arredondado para múltiplo de 8)
 *   16:10 -> 224*16/10 = 358,4 -> 360 (arredondado para múltiplo de 8)
 *
 * A largura extra (`wide_extra = largura - 320`) é sempre par, então o quadro
 * do console fica centrado (`xoff = extra/2`) e o miolo de 320 px continua
 * idêntico ao modo normal (prova no decomp_test [18]/[23] e no jogo).
 * O `--wide` numérico (320..512) continua aceito por compatibilidade, assim
 * como o rótulo "N:M" (ex.: `--wide 16:9`).
 */
#ifndef GA_ASPECT_H
#define GA_ASPECT_H

#include <string.h>

#define GA_ASPECT_H_PX 224

typedef struct GaAspect {
    const char *name;
    int width;
} GaAspect;

static const GaAspect ga_aspects[] = {
    { "4:3",   320 },
    { "16:9",  400 },
    { "16:10", 360 },
};
#define GA_ASPECT_COUNT ((int)(sizeof ga_aspects / sizeof ga_aspects[0]))

/* Largura extra (wide_extra) do preset i. */
static inline int ga_aspect_wide(int i)
{
    return ga_aspects[i].width - 320;
}

/* Largura de um aspecto "N:M" (múltiplo de 8, mínimo 320); -1 se inválido. */
static inline int ga_aspect_width_num(int num, int den)
{
    int w;
    if (num <= 0 || den <= 0)
        return -1;
    w = (GA_ASPECT_H_PX * num + den / 2) / den;
    w = (w + 7) & ~7;
    if (w < 320)
        w = 320;
    return w;
}

/* Largura a partir do rótulo: primeiro os presets ("4:3" = 320 nativos),
 * senão o "N:M" genérico. Devolve -1 se não for um rótulo. */
static inline int ga_aspect_width_label(const char *s)
{
    int i, num = 0, den = 0;
    const char *p = s;
    for (i = 0; i < GA_ASPECT_COUNT; i++)
        if (!strcmp(s, ga_aspects[i].name))
            return ga_aspects[i].width;
    while (*p >= '0' && *p <= '9')
        num = num * 10 + (*p++ - '0');
    if (*p != ':')
        return -1;
    p++;
    while (*p >= '0' && *p <= '9')
        den = den * 10 + (*p++ - '0');
    if (*p)
        return -1;
    return ga_aspect_width_num(num, den);
}

/* Nome do preset para uma largura; NULL se for personalizada. */
static inline const char *ga_aspect_name(int width)
{
    int i;
    for (i = 0; i < GA_ASPECT_COUNT; i++)
        if (ga_aspects[i].width == width)
            return ga_aspects[i].name;
    return NULL;
}

#endif /* GA_ASPECT_H */
