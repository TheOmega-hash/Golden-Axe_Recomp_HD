/* ga_aspect.h — video menu (F1) and --wide aspect presets.
 *
 * The frame height is the console height (224 px); the width comes from the aspect:
 *
 *   4:3   -> 320 px (the VDP NATIVE frame; the console is 320x224 and the port
 *            maintains this pixel-perfect core)
 *   16:9  -> 224*16/9  = 398.2 -> 400 (rounded to a multiple of 8)
 *   16:10 -> 224*16/10 = 358.4 -> 360 (rounded to a multiple of 8)
 *
 * The extra width (`wide_extra = width - 320`) is always even, so the console frame
 * stays centered (`xoff = extra/2`) and the 320 px core remains identical to normal mode
 * (see decomp_test [18]/[23] and the game).
 * The numeric `--wide` (320..512) is still accepted for compatibility, as well as
 * the "N:M" label (e.g., `--wide 16:9`).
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

/* Width of an "N:M" aspect (multiple of 8, minimum 320); -1 if invalid. */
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

/* Width from the label: first the presets ("4:3" = 320 native),
 * then the generic "N:M". Returns -1 if not a label. */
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

/* Preset name for a width; NULL if custom. */
static inline const char *ga_aspect_name(int width)
{
    int i;
    for (i = 0; i < GA_ASPECT_COUNT; i++)
        if (ga_aspects[i].width == width)
            return ga_aspects[i].name;
    return NULL;
}

#endif /* GA_ASPECT_H */
