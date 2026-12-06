/* ga_smoke.c — partículas de poeira/neblina/magia (ver ga_smoke.h).
 *
 * Sem SDL e sem dependência do jogo: o único vínculo é o PNG do core
 * (src/core/png.c) para carregar a arte do usuário. Sem PNG do tipo, a arte
 * padrão é GERADA em memória — nada depende de arquivo que não exista.
 *
 * As camadas são rasterizadas com alfa PRÉ-MULTIPLICADO (RGB já multiplicado
 * pelo alfa) para a composição no `vdp_render` ser uma soma barata. Cada
 * camada guarda um "dirty rect" do quadro anterior: só essa região é limpa no
 * começo do próximo quadro (não precisa zerar o buffer inteiro).
 *
 * As camadas ficam em resolução BASE (320x224; base_w x 224 no widescreen),
 * não na resolução de saída: o custo da neblina não cresce com a escala e o
 * `vdp_render` amplia a camada por pixel inteiro junto com o quadro (uma
 * amostra por pixel base, reusada no bloco `scale` x `scale`).
 */
#include "ga_smoke.h"
#include "png.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <dirent.h>

typedef struct SmokeTex {
    int w, h;
    uint32_t *rgba;
} SmokeTex;

typedef struct SmokePart {
    float x, y;          /* px de TELA (base); neblina: mundo da parallax    */
    float vx, vy;        /* px/s                                              */
    float age, life;     /* segundos                                          */
    float size, grow;    /* diâmetro base (px) e crescimento por segundo      */
    float alpha;         /* 0..255 no pico                                    */
    int kind;            /* GA_SMOKE_KIND_*                                   */
} SmokePart;

typedef struct Dirty {
    int x0, y0, x1, y1, any;
} Dirty;

struct GaSmoke {
    int mode;            /* bits GA_SMOKE_*                                   */
    int intensity;       /* % (0..200)                                        */
    int fog_layer;       /* 0 off, 1 atrás, 2 na frente                       */
    int fog_active;      /* 0 = neblina fora de cena (menus)                  */
    int additive;        /* 1 = mistura aditiva                               */
    int scale;           /* escala da saída do último frame (1..6)            */

    SmokeTex tex[3][8];
    int tex_n[3];

    SmokePart p[GA_SMOKE_MAX];
    int n;
    int born;
    uint32_t rng;

    /* jogador: detecção de transições (pulo/pouso/magia/corrida) */
    int have_player;
    int prev_state, prev_air, prev_facing;
    float run_accum;

    int camx, camy;

    /* Camadas no tamanho BASE (320x224, ou base_w x 224 no widescreen): a
     * rasterização não cresce com a escala de saída — o render amplia por
     * pixel inteiro, como o resto do quadro. `scale` só serve para mapear a
     * amostra de saída de volta ao pixel base (ga_smoke_sample). */
    uint32_t *mid, *fog;
    int bw, bh;
    Dirty dmid, dfog;
    int active;
};

/* ---- ruído/pseudo-aleatório determinístico --------------------------------- */

static uint32_t rnd_next(GaSmoke *s) {
    s->rng = s->rng * 1664525u + 1013904223u;
    return s->rng;
}

static float rnd_f(GaSmoke *s) {
    return (float)(rnd_next(s) >> 8) * (1.0f / 16777216.0f);
}

/* Valor no lattice com interpolação bilinear e repetição (o blob fica
 * "fofinho" sem depender de ruído externo). */
static float lat_sample(const float *lat, int n, float u, float v) {
    float fx = u * (float)n - 0.5f, fy = v * (float)n - 0.5f;
    int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
    float tx = fx - (float)x0, ty = fy - (float)y0;
    int x1 = x0 + 1, y1 = y0 + 1;
    float a, b, c, d;

    x0 = ((x0 % n) + n) % n; x1 = ((x1 % n) + n) % n;
    y0 = ((y0 % n) + n) % n; y1 = ((y1 % n) + n) % n;
    a = lat[y0 * n + x0]; b = lat[y0 * n + x1];
    c = lat[y1 * n + x0]; d = lat[y1 * n + x1];
    return (a * (1.0f - tx) + b * tx) * (1.0f - ty) +
           (c * (1.0f - tx) + d * tx) * ty;
}

/* Gera um "puff" radial com ruído: alfa 0 fora do raio, cor constante. */
static void gen_blob(uint32_t *px, int w, int h, uint32_t seed,
                     int cr, int cg, int cb, int max_a,
                     float rx, float ry) {
    float lat[64];
    uint32_t st = seed;
    int i, x, y;

    for (i = 0; i < 64; i++) {
        st = st * 1664525u + 1013904223u;
        lat[i] = (float)(st >> 8) * (1.0f / 16777216.0f);
    }
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            float u = ((float)x + 0.5f) / (float)w;
            float v = ((float)y + 0.5f) / (float)h;
            float dx = (u - 0.5f) / rx, dy = (v - 0.5f) / ry;
            float d = sqrtf(dx * dx + dy * dy);
            float fall = 1.0f - d, n, a;
            int A;
            if (fall <= 0.0f) { px[y * w + x] = 0; continue; }
            fall = fall * fall * (3.0f - 2.0f * fall);   /* smoothstep */
            n = 0.45f + 0.75f * lat_sample(lat, 8, u, v);
            if (n > 1.0f) n = 1.0f;
            a = fall * n;
            A = (int)(a * (float)max_a + 0.5f);
            if (A <= 0) { px[y * w + x] = 0; continue; }
            if (A > 255) A = 255;
            px[y * w + x] = ((uint32_t)A << 24) | ((uint32_t)cr << 16) |
                            ((uint32_t)cg << 8) | (uint32_t)cb;
        }
}

static int tex_alloc(SmokeTex *t, int w, int h) {
    t->rgba = (uint32_t *)malloc((size_t)w * (size_t)h * 4u);
    if (!t->rgba)
        return 0;
    t->w = w;
    t->h = h;
    return 1;
}

static void tex_free_all(GaSmoke *s) {
    int k, i;
    for (k = 0; k < 3; k++) {
        for (i = 0; i < s->tex_n[k]; i++) {
            free(s->tex[k][i].rgba);
            s->tex[k][i].rgba = NULL;
            s->tex[k][i].w = s->tex[k][i].h = 0;
        }
        s->tex_n[k] = 0;
    }
}

/* Arte padrão de UM tipo (4 quadros de poeira/magia, 3 de neblina). */
static void gen_kind_defaults(GaSmoke *s, int kind) {
    int i;
    if (s->tex_n[kind])
        return;
    if (kind == GA_SMOKE_KIND_DUST) {
        for (i = 0; i < 4; i++) {
            SmokeTex *t = &s->tex[kind][i];
            if (!tex_alloc(t, 32, 32))
                break;
            gen_blob(t->rgba, 32, 32, 0x1234u + (uint32_t)i * 7919u,
                     214, 202, 182, 225, 0.46f, 0.38f);
            s->tex_n[kind]++;
        }
    } else if (kind == GA_SMOKE_KIND_MAGIC) {
        for (i = 0; i < 4; i++) {
            SmokeTex *t = &s->tex[kind][i];
            int cg = 210 + i * 8, cb = 120 + i * 18;
            if (cg > 255) cg = 255;
            if (cb > 255) cb = 255;
            if (!tex_alloc(t, 48, 48))
                break;
            gen_blob(t->rgba, 48, 48, 0x5678u + (uint32_t)i * 104729u,
                     255, cg, cb, 240, 0.44f, 0.44f);
            s->tex_n[kind]++;
        }
    } else {
        for (i = 0; i < 3; i++) {
            SmokeTex *t = &s->tex[kind][i];
            if (!tex_alloc(t, 128, 64))
                break;
            gen_blob(t->rgba, 128, 64, 0x9ABCu + (uint32_t)i * 15485863u,
                     198, 208, 224, 96, 0.5f, 0.42f);
            s->tex_n[kind]++;
        }
    }
}

/* ---- carga da arte do usuário ---------------------------------------------- */

static int ci_char(char c) {
    if (c >= 'A' && c <= 'Z')
        return c + 32;
    return c;
}

static int name_has_prefix_ci(const char *n, const char *p) {
    while (*p) {
        if (ci_char(*n) != *p)
            return 0;
        n++;
        p++;
    }
    return 1;
}

static int name_ends_png_ci(const char *n) {
    size_t len = strlen(n);
    return len >= 4 && ci_char(n[len - 4]) == '.' && ci_char(n[len - 3]) == 'p' &&
           ci_char(n[len - 2]) == 'n' && ci_char(n[len - 1]) == 'g';
}

/* Tipo da textura pelo nome: poeira/dust, magia/magic, neblina/fog. */
static int kind_of_name(const char *n) {
    if (!name_ends_png_ci(n))
        return -1;
    if (name_has_prefix_ci(n, "poeira") || name_has_prefix_ci(n, "dust"))
        return GA_SMOKE_KIND_DUST;
    if (name_has_prefix_ci(n, "magia") || name_has_prefix_ci(n, "magic"))
        return GA_SMOKE_KIND_MAGIC;
    if (name_has_prefix_ci(n, "neblina") || name_has_prefix_ci(n, "fog"))
        return GA_SMOKE_KIND_FOG;
    return -1;
}

static int cmp_str(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Carrega os PNG de `dir` (quadros em ordem alfabética). Devolve o total. */
static int load_dir(GaSmoke *s, const char *dir) {
    DIR *d;
    struct dirent *e;
    char *names[3][16];
    int nn[3] = { 0, 0, 0 };
    int k, i, total = 0;

    d = opendir(dir);
    if (!d)
        return 0;
    while ((e = readdir(d)) != NULL) {
        int kd = kind_of_name(e->d_name);
        if (kd < 0 || nn[kd] >= 16)
            continue;
        names[kd][nn[kd]] = (char *)malloc(strlen(e->d_name) + 1);
        if (names[kd][nn[kd]]) {
            strcpy(names[kd][nn[kd]], e->d_name);
            nn[kd]++;
        }
    }
    closedir(d);
    for (k = 0; k < 3; k++) {
        qsort(names[k], (size_t)nn[k], sizeof names[k][0], cmp_str);
        for (i = 0; i < nn[k] && s->tex_n[k] < 8; i++) {
            char path[1024];
            uint32_t *rgba = NULL;
            int w = 0, h = 0;
            snprintf(path, sizeof path, "%s/%s", dir, names[k][i]);
            if (ga_png_read_rgba(path, &rgba, &w, &h) && w > 0 && h > 0) {
                SmokeTex *t = &s->tex[k][s->tex_n[k]];
                t->rgba = rgba;
                t->w = w;
                t->h = h;
                s->tex_n[k]++;
                total++;
            }
        }
        for (i = 0; i < nn[k]; i++)
            free(names[k][i]);
    }
    return total;
}

/* ---- partículas ------------------------------------------------------------ */

static float clampf(float v, float a, float b) {
    return v < a ? a : (v > b ? b : v);
}

/* Cria uma partícula. Com o vetor cheio, recicla a de menor vida restante
 * (preservando a neblina, que é de vida longa). */
static void part_spawn(GaSmoke *s, int kind, float x, float y, float vx,
                       float vy, float life, float size, float grow,
                       float alpha) {
    SmokePart *p;
    if (!s)
        return;
    if (s->n < GA_SMOKE_MAX) {
        p = &s->p[s->n++];
    } else {
        int i, worst = 0;
        float worst_rem = 1e9f;
        for (i = 0; i < s->n; i++) {
            float rem = s->p[i].life - s->p[i].age;
            if (s->p[i].kind == GA_SMOKE_KIND_FOG)
                rem -= 1000.0f;
            if (rem < worst_rem) {
                worst_rem = rem;
                worst = i;
            }
        }
        p = &s->p[worst];
    }
    p->x = x;
    p->y = y;
    p->vx = vx;
    p->vy = vy;
    p->age = 0.0f;
    p->life = life;
    p->size = size;
    p->grow = grow;
    p->alpha = alpha;
    p->kind = kind;
    s->born++;
}

void ga_smoke_burst(GaSmoke *s, int kind, int x, int y, int vx, int vy) {
    float fx = (float)x, fy = (float)y;
    if (!s)
        return;
    if (kind == GA_SMOKE_KIND_MAGIC) {
        part_spawn(s, kind, fx, fy, (float)vx, (float)vy - 20.0f,
                   0.6f + rnd_f(s) * 0.4f, 12.0f + rnd_f(s) * 10.0f,
                   22.0f, 220.0f);
    } else if (kind == GA_SMOKE_KIND_FOG) {
        part_spawn(s, kind, fx, fy, (float)vx, (float)vy,
                   25.0f + rnd_f(s) * 20.0f, 110.0f + rnd_f(s) * 50.0f,
                   0.0f, 70.0f);
    } else {
        part_spawn(s, kind, fx, fy, (float)vx, (float)vy,
                   0.4f + rnd_f(s) * 0.3f, 7.0f + rnd_f(s) * 8.0f,
                   16.0f, 190.0f);
    }
}

/* Rajada de poeira no chão (pulo/aterrissagem). */
static void emit_dust_burst(GaSmoke *s, float x, float y, int n, int jump) {
    int i;
    for (i = 0; i < n; i++) {
        float rx = (rnd_f(s) - 0.5f) * 12.0f;
        float vx = (rnd_f(s) - 0.5f) * 70.0f;
        float vy = jump ? -(10.0f + rnd_f(s) * 40.0f)
                        : -(4.0f + rnd_f(s) * 30.0f);
        part_spawn(s, GA_SMOKE_KIND_DUST, x + rx, y + (rnd_f(s) - 0.5f) * 3.0f,
                   vx, vy, 0.4f + rnd_f(s) * 0.3f, 7.0f + rnd_f(s) * 8.0f,
                   16.0f, 190.0f);
    }
}

/* Rajada da corrida/andar: pequena, atrás dos pés, na direção contrária.
 * `speed` = |vx| em px/quadro: mais rápido = nuvem um pouco maior. */
static void emit_run_puff(GaSmoke *s, float x, float y, int facing, float speed) {
    float dir = (float)facing;
    float k = speed / 4.0f;
    if (k < 0.4f) k = 0.4f;
    if (k > 1.0f) k = 1.0f;
    part_spawn(s, GA_SMOKE_KIND_DUST, x - dir * 6.0f,
               y + (rnd_f(s) - 0.5f) * 4.0f,
               -dir * (12.0f + rnd_f(s) * 20.0f) * k,
               -(4.0f + rnd_f(s) * 14.0f),
               0.3f + rnd_f(s) * 0.3f, 4.0f + (6.0f + rnd_f(s) * 5.0f) * k,
               14.0f, 120.0f + 60.0f * k);
}

static void emit_magic_burst(GaSmoke *s, float x, float y, int n) {
    int i;
    for (i = 0; i < n; i++) {
        float rx = (rnd_f(s) - 0.5f) * 22.0f;
        float ry = (rnd_f(s) - 0.5f) * 16.0f;
        part_spawn(s, GA_SMOKE_KIND_MAGIC, x + rx, y + ry,
                   (rnd_f(s) - 0.5f) * 60.0f,
                   -(20.0f + rnd_f(s) * 50.0f),
                   0.5f + rnd_f(s) * 0.4f, 12.0f + rnd_f(s) * 10.0f,
                   24.0f, 220.0f);
    }
}

void ga_smoke_player(GaSmoke *s, int x, int y, int vx, int vy,
                     int state, int air, int facing) {
    (void)vy;
    if (!s)
        return;
    if (!s->have_player) {
        s->have_player = 1;
        s->prev_state = state;
        s->prev_air = air;
        s->prev_facing = facing;
        s->run_accum = 0.0f;
        return;
    }
    if (s->mode & GA_SMOKE_DUST) {
        if (air && !s->prev_air)
            emit_dust_burst(s, (float)x, (float)y, 6, 1);       /* pulo */
        else if (!air && s->prev_air)
            emit_dust_burst(s, (float)x, (float)y, 8, 0);       /* pouso */
        /* anda/corre no chão: a distância percorrida dispara as rajadas (a
         * velocidade real vem do +$2C; o estado $08 é a corrida, mas o andar
         * acelerado também levanta poeira) */
        if (!air && abs(vx) > 0x10000) {
            float speed = (float)abs(vx) / 65536.0f;
            s->run_accum += speed;
            if (s->run_accum >= 7.0f) {
                s->run_accum = 0.0f;
                emit_run_puff(s, (float)x, (float)y, facing, speed);
            }
        } else {
            s->run_accum = 0.0f;
        }
    }
    if ((s->mode & GA_SMOKE_MAGIC) && state == 0x3C && s->prev_state != 0x3C)
        emit_magic_burst(s, (float)x, (float)y, 12);
    s->prev_state = state;
    s->prev_air = air;
    s->prev_facing = facing;
}

void ga_smoke_player_off(GaSmoke *s) {
    if (s)
        s->have_player = 0;
}

void ga_smoke_magic(GaSmoke *s, int x, int y, int power) {
    if (!s)
        return;
    if (!(s->mode & GA_SMOKE_MAGIC))
        return;
    if (power < 1)
        power = 1;
    if (power > 9)
        power = 9;
    emit_magic_burst(s, (float)x, (float)y, 3 + power);
}

void ga_smoke_camera(GaSmoke *s, int camx, int camy) {
    if (s) {
        s->camx = camx;
        s->camy = camy;
    }
}

/* ---- buffers/camadas ------------------------------------------------------- */

static int ensure_bufs(GaSmoke *s, int w, int h) {
    if (w <= 0 || h <= 0)
        return 0;
    if (s->bw == w && s->bh == h && s->mid && s->fog)
        return 1;
    free(s->mid);
    free(s->fog);
    s->mid = (uint32_t *)calloc((size_t)w * (size_t)h, 4u);
    s->fog = (uint32_t *)calloc((size_t)w * (size_t)h, 4u);
    if (!s->mid || !s->fog) {
        free(s->mid);
        free(s->fog);
        s->mid = s->fog = NULL;
        s->bw = s->bh = 0;
        return 0;
    }
    s->bw = w;
    s->bh = h;
    s->dmid.any = s->dfog.any = 0;
    return 1;
}

static void dirty_add(Dirty *d, int x0, int y0, int x1, int y1) {
    if (!d->any) {
        d->x0 = x0; d->y0 = y0; d->x1 = x1; d->y1 = y1; d->any = 1;
        return;
    }
    if (x0 < d->x0) d->x0 = x0;
    if (y0 < d->y0) d->y0 = y0;
    if (x1 > d->x1) d->x1 = x1;
    if (y1 > d->y1) d->y1 = y1;
}

static void dirty_clear_buf(uint32_t *buf, int bw, Dirty *d) {
    int y;
    if (!d->any || !buf)
        return;
    for (y = d->y0; y <= d->y1; y++) {
        size_t off = (size_t)y * (size_t)bw + (size_t)d->x0;
        memset(buf + off, 0, (size_t)(d->x1 - d->x0 + 1) * 4u);
    }
    d->any = 0;
}

/* Compõe o pixel da partícula no buffer (source-over com alfa pré-multiplicado
 * ou soma aditiva). */
static void layer_put(uint32_t *dst, int a, int r, int g, int b, int additive) {
    uint32_t d = *dst;
    int da = (int)((d >> 24) & 0xFF);
    int dr = (int)((d >> 16) & 0xFF);
    int dg = (int)((d >> 8) & 0xFF);
    int db = (int)(d & 0xFF);
    int nr, ng, nb, na;

    if (additive) {
        nr = dr + r; ng = dg + g; nb = db + b;
        if (nr > 255) nr = 255;
        if (ng > 255) ng = 255;
        if (nb > 255) nb = 255;
        na = da + a;
        if (na > 255) na = 255;
    } else {
        int ia = 255 - a;
        nr = r + dr * ia / 255;
        ng = g + dg * ia / 255;
        nb = b + db * ia / 255;
        na = a + da * ia / 255;
    }
    *dst = ((uint32_t)na << 24) | ((uint32_t)nr << 16) |
           ((uint32_t)ng << 8) | (uint32_t)nb;
}

static void raster_particle(GaSmoke *s, const SmokePart *p) {
    int k = p->kind;
    int nf = s->tex_n[k];
    SmokeTex *t;
    float u, fade, size, sx, sy, left, top, inv_ow, inv_oh;
    int A, ow, oh, x0, x1, y0, y1, ox, oy, left_i, top_i;
    uint32_t *buf;
    Dirty *dr;

    if (nf <= 0)
        return;
    t = &s->tex[k][(int)(p->age * 12.0f) % nf];
    if (!t->rgba || t->w <= 0 || t->h <= 0)
        return;
    u = p->age / p->life;
    if (u < 0.12f)
        fade = u / 0.12f;
    else
        fade = 1.0f - (u - 0.12f) / 0.88f;
    A = (int)(p->alpha * clampf(fade, 0.0f, 1.0f) *
              (float)s->intensity / 100.0f + 0.5f);
    if (A <= 0)
        return;
    if (A > 255)
        A = 255;
    size = p->size + p->grow * p->age;
    if (size < 1.0f)
        size = 1.0f;
    /* tudo em px BASE: a saída amplia por pixel inteiro (o buffer é base) */
    ow = (int)(size + 0.5f);
    if (ow < 1)
        ow = 1;
    oh = (int)((float)ow * (float)t->h / (float)t->w + 0.5f);
    if (oh < 1)
        oh = 1;
    sx = p->x;
    sy = p->y;
    if (k == GA_SMOKE_KIND_FOG) {
        sx -= (float)s->camx * 0.25f;
        sy -= (float)s->camy * 0.15f;
    }
    left = sx - (float)ow * 0.5f;
    top = sy - (float)oh * 0.5f;
    left_i = (int)floorf(left);
    top_i = (int)floorf(top);
    x0 = left_i;
    y0 = top_i;
    x1 = x0 + ow - 1;
    y1 = y0 + oh - 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > s->bw - 1) x1 = s->bw - 1;
    if (y1 > s->bh - 1) y1 = s->bh - 1;
    if (x0 > x1 || y0 > y1)
        return;
    buf = (k == GA_SMOKE_KIND_FOG) ? s->fog : s->mid;
    dr = (k == GA_SMOKE_KIND_FOG) ? &s->dfog : &s->dmid;
    inv_ow = (float)t->w / (float)ow;
    inv_oh = (float)t->h / (float)oh;
    for (oy = y0; oy <= y1; oy++) {
        int ty = (int)((float)(oy - top_i) * inv_oh);
        if (ty < 0) ty = 0;
        if (ty >= t->h) ty = t->h - 1;
        for (ox = x0; ox <= x1; ox++) {
            int tx = (int)((float)(ox - left_i) * inv_ow);
            uint32_t tc;
            int ta, a, r, g, b;
            if (tx < 0) tx = 0;
            if (tx >= t->w) tx = t->w - 1;
            tc = t->rgba[(size_t)ty * (size_t)t->w + (size_t)tx];
            ta = (int)((tc >> 24) & 0xFF);
            if (!ta)
                continue;
            a = ta * A / 255;
            if (a <= 0)
                continue;
            r = (int)((tc >> 16) & 0xFF) * a / 255;
            g = (int)((tc >> 8) & 0xFF) * a / 255;
            b = (int)(tc & 0xFF) * a / 255;
            layer_put(&buf[(size_t)oy * (size_t)s->bw + (size_t)ox], a, r, g,
                      b, s->additive);
        }
    }
    dirty_add(dr, x0, y0, x1, y1);
}

static int count_fog(const GaSmoke *s) {
    int i, n = 0;
    for (i = 0; i < s->n; i++)
        if (s->p[i].kind == GA_SMOKE_KIND_FOG)
            n++;
    return n;
}

/* Mantém a neblina ambiente: poucos blobs grandes, vida longa e deriva lenta. */
static void fog_maintain(GaSmoke *s) {
    int target = 4 + s->intensity / 12;
    int cur = count_fog(s);
    int tw = (s->tex_n[GA_SMOKE_KIND_FOG] > 0)
                 ? s->tex[GA_SMOKE_KIND_FOG][0].w : 128;
    if (target > 20)
        target = 20;
    while (cur < target && s->n < GA_SMOKE_MAX) {
        float x = rnd_f(s) * (float)(s->bw + tw);
        float y = rnd_f(s) * (float)(s->bh + 32) - 16.0f;
        part_spawn(s, GA_SMOKE_KIND_FOG, x, y, 4.0f + rnd_f(s) * 8.0f,
                   (rnd_f(s) - 0.5f) * 2.0f, 30.0f + rnd_f(s) * 30.0f,
                   110.0f + rnd_f(s) * 50.0f, 0.0f,
                   70.0f + rnd_f(s) * 40.0f);
        cur++;
    }
}

void ga_smoke_frame(GaSmoke *s, int w, int h, int scale) {
    const float dt = 1.0f / 60.0f;
    int i, bw, bh;

    if (!s)
        return;
    if (scale < 1)
        scale = 1;
    s->scale = scale;
    /* w/h são a SAÍDA; as camadas são rasterizadas no tamanho BASE (a
     * divisão é para cima, como o vdp_render faz para o quadro do console) */
    bw = (w + scale - 1) / scale;
    bh = (h + scale - 1) / scale;
    if (!ensure_bufs(s, bw, bh))
        return;
    dirty_clear_buf(s->mid, s->bw, &s->dmid);
    dirty_clear_buf(s->fog, s->bw, &s->dfog);
    s->active = 0;
    if (s->mode == 0)
        return;
    s->active = 1;

    /* envelhece e integra */
    i = 0;
    while (i < s->n) {
        SmokePart *p = &s->p[i];
        float drag = (p->kind == GA_SMOKE_KIND_DUST) ? 2.2f
                   : (p->kind == GA_SMOKE_KIND_MAGIC) ? 1.2f : 0.0f;
        p->age += dt;
        if (p->age >= p->life) {
            s->p[i] = s->p[--s->n];
            continue;
        }
        p->vx *= (1.0f - drag * dt);
        p->vy *= (1.0f - drag * dt);
        p->x += p->vx * dt;
        p->y += p->vy * dt;
        if (p->kind == GA_SMOKE_KIND_FOG) {
            /* parallax: mantém a posição relativa à câmera dentro da faixa */
            float period = (float)(s->bw +
                           (s->tex_n[GA_SMOKE_KIND_FOG] > 0
                                ? s->tex[GA_SMOKE_KIND_FOG][0].w : 128));
            float rel = p->x - (float)s->camx * 0.25f;
            while (rel < 0.0f) { p->x += period; rel += period; }
            while (rel >= period) { p->x -= period; rel -= period; }
        }
        i++;
    }

    if ((s->mode & GA_SMOKE_FOG) && s->fog_layer && s->fog_active)
        fog_maintain(s);

    for (i = 0; i < s->n; i++)
        raster_particle(s, &s->p[i]);
}

/* Amostra em coordenada BASE (o vdp_render chama uma vez por pixel base e
 * reusa o valor nos `scale` x `scale` pixels de saída do bloco). */
int ga_smoke_sample_base(const GaSmoke *s, int layer, int x, int y,
                         uint32_t *out) {
    uint32_t c;
    if (!s || !s->mid || !s->fog || x < 0 || y < 0 || x >= s->bw || y >= s->bh)
        return 0;
    if (layer == GA_SMOKE_LAYER_MID) {
        if (!(s->mode & (GA_SMOKE_DUST | GA_SMOKE_MAGIC)))
            return 0;
        c = s->mid[(size_t)y * (size_t)s->bw + (size_t)x];
    } else if (layer == GA_SMOKE_LAYER_FOG_BACK) {
        if (!(s->mode & GA_SMOKE_FOG) || s->fog_layer != 1 || !s->fog_active)
            return 0;
        c = s->fog[(size_t)y * (size_t)s->bw + (size_t)x];
    } else if (layer == GA_SMOKE_LAYER_FOG_FRONT) {
        if (!(s->mode & GA_SMOKE_FOG) || s->fog_layer != 2 || !s->fog_active)
            return 0;
        c = s->fog[(size_t)y * (size_t)s->bw + (size_t)x];
    } else {
        return 0;
    }
    *out = c;
    return (c >> 24) != 0;
}

/* Amostra em coordenada de SAÍDA: mapeia para o pixel base (nearest) e
 * devolve o mesmo valor para todo o bloco `scale` x `scale` (é assim que o
 * render amplia as camadas junto com o quadro). */
int ga_smoke_sample(const GaSmoke *s, int layer, int x, int y, uint32_t *out) {
    int S;
    if (!s || x < 0 || y < 0)
        return 0;
    S = (s->scale > 0) ? s->scale : 1;
    return ga_smoke_sample_base(s, layer, x / S, y / S, out);
}

const uint32_t *ga_smoke_layer(const GaSmoke *s, int layer, int *w, int *h) {
    if (!s)
        return NULL;
    if (w)
        *w = s->bw;
    if (h)
        *h = s->bh;
    if (layer == GA_SMOKE_LAYER_MID)
        return s->mid;
    if (layer == GA_SMOKE_LAYER_FOG_BACK || layer == GA_SMOKE_LAYER_FOG_FRONT)
        return s->fog;
    return NULL;
}

/* ---- configuração/arte padrão ---------------------------------------------- */

int ga_smoke_write_defaults(const char *dir) {
    GaSmoke *s;
    int k, i, n = 0;
    static const char *kn[3] = { "poeira", "magia", "neblina" };

    if (!dir || !*dir)
        return 0;
#ifdef _WIN32
    {
        char cmd[1200];
        snprintf(cmd, sizeof cmd, "if not exist \"%s\" mkdir \"%s\"", dir, dir);
        if (system(cmd) != 0) { /* o fopen abaixo falha se não der */ }
    }
#endif
    s = ga_smoke_create();
    if (!s)
        return 0;
    for (k = 0; k < 3; k++) {
        gen_kind_defaults(s, k);
        for (i = 0; i < s->tex_n[k]; i++) {
            char path[1024];
            snprintf(path, sizeof path, "%s/%s_%d.png", dir, kn[k], i);
            if (ga_png_write_rgba(path, s->tex[k][i].rgba, s->tex[k][i].w,
                                  s->tex[k][i].h))
                n++;
        }
    }
    ga_smoke_free(s);
    return n;
}

int ga_smoke_set_dir(GaSmoke *s, const char *dir) {
    if (!s)
        return 0;
    tex_free_all(s);
    if (dir)
        load_dir(s, dir);
    gen_kind_defaults(s, GA_SMOKE_KIND_DUST);
    gen_kind_defaults(s, GA_SMOKE_KIND_MAGIC);
    gen_kind_defaults(s, GA_SMOKE_KIND_FOG);
    return s->tex_n[0] + s->tex_n[1] + s->tex_n[2];
}

int ga_smoke_tex_count(const GaSmoke *s) {
    return s ? s->tex_n[0] + s->tex_n[1] + s->tex_n[2] : 0;
}

void ga_smoke_set_mode(GaSmoke *s, int mode) { if (s) s->mode = mode & GA_SMOKE_ALL; }
int  ga_smoke_mode(const GaSmoke *s) { return s ? s->mode : 0; }

void ga_smoke_set_intensity(GaSmoke *s, int pct) {
    if (!s) return;
    if (pct < 0) pct = 0;
    if (pct > 200) pct = 200;
    s->intensity = pct;
}
int ga_smoke_intensity(const GaSmoke *s) { return s ? s->intensity : 100; }

void ga_smoke_set_fog_layer(GaSmoke *s, int layer) {
    if (!s) return;
    if (layer < 0) layer = 0;
    if (layer > 2) layer = 2;
    s->fog_layer = layer;
}
int ga_smoke_fog_layer(const GaSmoke *s) { return s ? s->fog_layer : 0; }

void ga_smoke_set_fog_active(GaSmoke *s, int on) {
    if (s) s->fog_active = on ? 1 : 0;
}
int ga_smoke_fog_active(const GaSmoke *s) { return s ? s->fog_active : 0; }

void ga_smoke_set_additive(GaSmoke *s, int on) { if (s) s->additive = on ? 1 : 0; }
int  ga_smoke_additive(const GaSmoke *s) { return s ? s->additive : 0; }

const char *ga_smoke_mode_name(int mode) {
    static char buf[48];
    mode &= GA_SMOKE_ALL;
    if (mode == 0)
        return "DESLIGADO";
    if (mode == GA_SMOKE_ALL)
        return "TUDO";
    buf[0] = 0;
    if (mode & GA_SMOKE_DUST)
        strcat(buf, "POEIRA");
    if (mode & GA_SMOKE_FOG) {
        if (buf[0]) strcat(buf, "+");
        strcat(buf, "NEBLINA");
    }
    if (mode & GA_SMOKE_MAGIC) {
        if (buf[0]) strcat(buf, "+");
        strcat(buf, "MAGIA");
    }
    return buf;
}

static void str_lower(char *p) {
    for (; *p; p++)
        if (*p >= 'A' && *p <= 'Z')
            *p += 32;
}

int ga_smoke_parse_mode(const char *str) {
    char tmp[64];
    const char *q;
    char *p;
    int mode = 0, any = 0;

    if (!str || !*str)
        return -1;
    for (q = str; *q >= '0' && *q <= '9'; q++)
        ;
    if (*q == 0) {
        int v = atoi(str);
        return (v < 0 || v > GA_SMOKE_ALL) ? -1 : v;
    }
    snprintf(tmp, sizeof tmp, "%s", str);
    p = tmp;
    while (*p) {
        char tok[32];
        int n = 0, bit = -1;
        while (*p && *p != '+' && n < 31)
            tok[n++] = *p++;
        tok[n] = 0;
        if (*p == '+')
            p++;
        while (tok[0] == ' ' || tok[0] == '\t') memmove(tok, tok + 1, strlen(tok));
        for (n = (int)strlen(tok); n > 0 && (tok[n-1] == ' ' || tok[n-1] == '\t'); n--)
            tok[n-1] = 0;
        str_lower(tok);
        if (!strcmp(tok, "off") || !strcmp(tok, "desligado") || !strcmp(tok, "nenhum"))
            bit = 0;
        else if (!strcmp(tok, "poeira") || !strcmp(tok, "dust"))
            bit = GA_SMOKE_DUST;
        else if (!strcmp(tok, "neblina") || !strcmp(tok, "fog"))
            bit = GA_SMOKE_FOG;
        else if (!strcmp(tok, "magia") || !strcmp(tok, "magic"))
            bit = GA_SMOKE_MAGIC;
        else if (!strcmp(tok, "tudo") || !strcmp(tok, "all"))
            bit = GA_SMOKE_ALL;
        else if (tok[0] >= '0' && tok[0] <= '9') {
            int v = atoi(tok);
            if (v >= 0 && v <= GA_SMOKE_ALL)
                bit = v;
        }
        if (bit < 0)
            return -1;
        mode |= bit;
        any = 1;
    }
    return any ? (mode & GA_SMOKE_ALL) : -1;
}

/* ---- ciclo de vida --------------------------------------------------------- */

GaSmoke *ga_smoke_create(void) {
    GaSmoke *s = (GaSmoke *)calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->mode = GA_SMOKE_OFF;
    s->intensity = 100;
    s->fog_layer = 2;
    s->fog_active = 1;
    s->additive = 0;
    s->rng = 0xC0FFEEu;
    gen_kind_defaults(s, GA_SMOKE_KIND_DUST);
    gen_kind_defaults(s, GA_SMOKE_KIND_MAGIC);
    gen_kind_defaults(s, GA_SMOKE_KIND_FOG);
    return s;
}

void ga_smoke_free(GaSmoke *s) {
    if (!s)
        return;
    tex_free_all(s);
    free(s->mid);
    free(s->fog);
    free(s);
}

int ga_smoke_alive(const GaSmoke *s) { return s ? s->n : 0; }
int ga_smoke_born(const GaSmoke *s) { return s ? s->born : 0; }
int ga_smoke_limit(void) { return GA_SMOKE_MAX; }
