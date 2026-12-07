/* vdp.c — modelo de VDP do Mega Drive (modo 5), suficiente para reproduzir os
 * quadros do Golden Axe a partir da VRAM/CRAM/VSRAM, como o hardware faria.
 *
 * O que este modelo cobre:
 *   - registradores 0..19 (com os valores de boot do Golden Axe);
 *   - VRAM 64 KiB com auto-incremento e comandos de endereço (VRAM/CRAM/VSRAM);
 *   - planos A e B com tabelas de nomes (prioridade, linha de paleta, flips),
 *     dimensões/mascara de repetição (registrador 16) e scroll por linha (VSRAM);
 *   - plano de janela (registros 17/18 definem o canto inicial);
 *   - sprites: tabela na VRAM, tamanhos 8x8/8x16/16x16/32x32 (registrador 1 bits
 *     5-4), limite de 80 por quadro e 20 por linha (H40) / 16 (H32);
 *   - mistura com prioridade: B < A < sprites, respeitando o bit de prioridade e a
 *     transparência (índice 0 da paleta).
 *
 * Pontos honestamente simplificados (documentados para a fase de paridade):
 *   - janela horizontal por linha usa apenas o limite global (r17/r18);
 *   - scroll horizontal é mantido por linha em `hscroll[]` (no hardware ele vem de
 *     escritas durante o HBlank; o port preenche esse vetor diretamente);
 *   - sombras/realces (shadow/highlight) e entrelaçado ainda não são implementados.
 */
#include "vdp.h"
#include "png.h"
#include "ga_smoke.h"

/* Ferramentas que linkam o vdp.c sem o módulo de fumaça (ex.: verify_tex)
 * continuam compilando: sem ga_smoke.c o linker resolve estes símbolos fracos
 * e o render fica exatamente o do console (nenhuma camada é composta). Com o
 * módulo presente, as definições fortes de ga_smoke.c vencem. */
#if defined(__GNUC__)
__attribute__((weak)) int ga_smoke_sample(const struct GaSmoke *s, int layer,
                                          int x, int y, uint32_t *out)
{
    (void)s; (void)layer; (void)x; (void)y; (void)out;
    return 0;
}
__attribute__((weak)) int ga_smoke_sample_base(const struct GaSmoke *s,
                                               int layer, int x, int y,
                                               uint32_t *out)
{
    (void)s; (void)layer; (void)x; (void)y; (void)out;
    return 0;
}
__attribute__((weak)) int ga_smoke_mode(const struct GaSmoke *s)
{
    (void)s;
    return 0;
}
__attribute__((weak)) int ga_smoke_additive(const struct GaSmoke *s)
{
    (void)s;
    return 0;
}
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>

/* Valores de registradores do boot do Golden Axe (tabela em $D64). */
static const uint16_t kGaBootRegs[] = {
    0x8004, 0x8134, 0x9011, 0x8B00, 0x8C81, 0x832C, 0x8554, 0x8D2B,
    0x8230, 0x8407, 0x8600, 0x8700, 0x8A00, 0x8E00, 0x8F02, 0x9100, 0x9200
};

static uint32_t sprite_base(const Vdp *v);

void vdp_write_reg(Vdp *v, int r, uint8_t val)
{
    if (r < 0 || r >= (int)(sizeof(v->reg) / sizeof(v->reg[0]))) return;
    v->reg[r] = val;
    if (r == 1) {
        v->display_enable = (val & 0x80) ? 1 : 0;
        /* bits 5-4: tamanho dos sprites (0=8x8, 1=8x16, 2=16x16, 3=32x32) */
    }
}

void vdp_init(Vdp *v)
{
    memset(v, 0, sizeof(*v));
    for (size_t i = 0; i < sizeof(kGaBootRegs) / sizeof(kGaBootRegs[0]); ++i) {
        uint16_t w = kGaBootRegs[i];
        vdp_write_reg(v, (w >> 8) & 0x1F, w & 0xFF);
    }
    v->ctrl_mem = 0;
    v->ctrl_addr = 0;
    v->frame_seconds = 1.0 / 60.0;          /* NTSC; PAL = 1/50 (r1 bit 3 decide) */
    v->bg_planes = 2;                       /* fundo = plano B (mundo) por padrão */
    v->bg_scale = 1;                        /* PNG do fundo 1:1 (sem reescala)    */
    v->bg_filter = 1;                       /* reduz com box average por padrão   */
    v->hd_filter = 1;                       /* tiles/atlas/sprites idem o fundo   */
    v->out_scale = 1;                       /* framebuffer 1x (quadro do console) */
    v->atlas_scale = 1;                     /* sem atlas: fator 1 (neutro)        */
}

void vdp_write_ctrl(Vdp *v, uint16_t cmd)
{
    if ((cmd & 0x8000) && !(cmd & 0x4000)) {         /* 0b10rrrrrrr vvvvvvvv */
        vdp_write_reg(v, (cmd >> 8) & 0x1F, cmd & 0xFF);
        return;
    }
    switch ((cmd >> 14) & 3) {
    case 0:                                          /* bits altos do endereço */
        v->ctrl_addr = (v->ctrl_addr & 0x3FFFu) | (((uint32_t)(cmd & 0x3Fu)) << 14);
        break;
    case 1:                                          /* VRAM: bits baixos (14) */
        v->ctrl_mem = 0;
        v->ctrl_addr = cmd & 0x3FFFu;
        break;
    case 2:                                          /* VSRAM (0b10 com bit 15 limpo) */
        v->ctrl_mem = 2;
        v->ctrl_addr = cmd & 0x7Eu;
        break;
    default:                                         /* CRAM */
        v->ctrl_mem = 1;
        v->ctrl_addr = cmd & 0x7Eu;
        break;
    }
}

void vdp_write_data(Vdp *v, uint16_t val)
{
    if (v->ctrl_mem == 1) {                          /* CRAM */
        uint32_t i = (v->ctrl_addr >> 1) & (VDP_CRAM_COLORS - 1);
        v->cram[i] = val & 0x1FF;
        v->ctrl_addr += 2;
    } else if (v->ctrl_mem == 2) {                   /* VSRAM */
        uint32_t i = (v->ctrl_addr >> 1) % VDP_VSRAM_WORDS;
        v->vsram[i] = (int16_t)(val & 0x3FF);
        if (v->vsram[i] > 511 - 256) v->vsram[i] -= 512;   /* sinal em 9 bits */
        v->ctrl_addr += 2;
    } else {                                         /* VRAM (auto-incremento r15) */
        uint32_t a = v->ctrl_addr & 0xFFFF;
        v->vram[a] = (uint8_t)(val >> 8);
        if ((v->reg[15] & 1) == 0) {                 /* incremento par: escreve os 2 bytes */
            v->vram[(a + 1) & 0xFFFF] = (uint8_t)(val & 0xFF);
            v->ctrl_addr += 2;
        } else {
            v->ctrl_addr += 1;                       /* incremento ímpar: só o byte alto */
        }
    }
}

void vdp_write_vram(Vdp *v, uint32_t addr, const uint8_t *src, uint32_t len)
{
    for (uint32_t i = 0; i < len; ++i) v->vram[(addr + i) & 0xFFFF] = src[i];
}

void vdp_clear_vram(Vdp *v)
{
    if (v) memset(v->vram, 0, sizeof(v->vram));
}

/* Tira todos os sprites da tela, do jeito que um jogo faz: movendo o sprite para fora
 * da área visível. O campo de posição tem enrolamento módulo 512, então "esconder" não é
 * simplesmente usar um valor grande — com y = 511 o sprite voltaria a aparecer nas
 * primeiras linhas (py = y + 1). Usamos y = -32 (0x1E0), que deixa até o maior sprite
 * (32x32) inteiramente acima da tela: py = y + 32 ≥ 32 para qualquer linha visível. */
void vdp_hide_sprites(Vdp *v)
{
    if (!v) return;
    const uint32_t st = sprite_base(v);
    for (uint32_t s = 0; s < VDP_MAX_SPRITES; ++s) {
        const uint32_t a = (st + s * 8u) & 0xFFFFu;
        v->vram[a] = 0x01;                    v->vram[(a + 1u) & 0xFFFFu] = 0xE0;   /* y = -32 */
        v->vram[(a + 2u) & 0xFFFFu] = 0x00;   v->vram[(a + 3u) & 0xFFFFu] = 0x00;   /* padrão/atributos */
        v->vram[(a + 4u) & 0xFFFFu] = 0x00;   v->vram[(a + 5u) & 0xFFFFu] = 0x00;   /* x */
        v->vram[(a + 6u) & 0xFFFFu] = 0x00;   v->vram[(a + 7u) & 0xFFFFu] = 0x00;   /* link */
    }
}

/* Copia células para a VRAM. Os dados das capturas já estão no formato nativo do
 * mode 5 (4bpp empacotado: 2 pixels por byte) — ao contrário do Master System, o
 * VDP do Mega Drive NÃO usa bitplanes (confirmado no jgenesis e no Genesis Plus GX,
 * update_bg_pattern_cache_m5). O nome "chunky" ficou por herança das ferramentas. */
void vdp_upload_chunky(Vdp *v, uint32_t vram_addr, const uint8_t *chunky, uint32_t n_cells)
{
    vdp_write_vram(v, vram_addr, chunky, n_cells * 32u);
}

void vdp_load_palette_line(Vdp *v, int line, const uint16_t *words16)
{
    if (line < 0 || line > 3) return;
    for (int i = 0; i < 16; ++i) v->cram[line * 16 + i] = words16[i] & 0x1FF;
}

/* Formato de CRAM do Mega Drive: ----BBB0 GGG0 RRR0 (9 bits usados). Cada canal tem
 * 8 níveis; a conversão para 8 bits usa a escala NÃO LINEAR do hardware usada pelo
 * jgenesis (vdp/colors.rs) e por tools/galayers.py — sem ela as cores saem ~30 %
 * mais escuras que a captura (as ferramentas antigas usavam 5 bits). */
static const uint8_t NL[8] = { 0, 52, 87, 116, 144, 172, 206, 255 };

uint32_t vdp_cram_rgb(const Vdp *v, uint16_t idx)
{
    uint32_t c = v->cram[idx & (VDP_CRAM_COLORS - 1)];
    uint32_t r = (c >> 1) & 7u;                      /* bits 3-1 = R */
    uint32_t g = (c >> 5) & 7u;                      /* bits 7-5 = G */
    uint32_t b = (c >> 9) & 7u;                      /* bits 11-9 = B */
    return 0xFF000000u | ((uint32_t)NL[r] << 16)
                       | ((uint32_t)NL[g] << 8)
                       |  (uint32_t)NL[b];
}

/* ---- endereços derivados dos registradores --------------------------------- */

static int vdp_h32(const Vdp *v) { return (v->reg[12] & 0x01) ? 0 : 1; }   /* R12 RS1 */

static uint32_t plane_a_base(const Vdp *v) { return ((uint32_t)((v->reg[2] >> 3) & 7)) << 13; }
static uint32_t plane_b_base(const Vdp *v) { return ((uint32_t)(v->reg[4] & 7)) << 13; }
static uint32_t window_base(const Vdp *v)   { return ((uint32_t)((v->reg[3] >> 1) & 0x3F)) << 11; }
static uint32_t sprite_base(const Vdp *v)   { return ((uint32_t)(v->reg[5] & 0xFE)) << 9; }

/* Dimensões dos planos (registrador 16): bits 1-0 = largura, bits 5-4 = altura;
 * 00=32, 01=64, 10/11=128 células (o stride da tabela de nomes é a largura). */
static void plane_size(const Vdp *v, int *nx, int *ny)
{
    static const int sz[4] = {32, 64, 128, 128};
    *nx = sz[v->reg[16] & 3];
    *ny = sz[(v->reg[16] >> 4) & 3];
}

static uint16_t rd_word_le(const Vdp *v, uint32_t a)
{
    a &= 0xFFFF;
    return (uint16_t)((v->vram[a] << 8) | v->vram[(a + 1) & 0xFFFF]);
}

/* Acessores públicos dos endereços derivados. */
uint32_t vdp_plane_a_base(const Vdp *v) { return plane_a_base(v); }
uint32_t vdp_plane_b_base(const Vdp *v) { return plane_b_base(v); }
uint32_t vdp_window_base(const Vdp *v)  { return window_base(v); }
uint32_t vdp_sprite_base(const Vdp *v)  { return sprite_base(v); }
void     vdp_plane_size(const Vdp *v, int *nx, int *ny) { plane_size(v, nx, ny); }

/* ---- pacote de texturas HD (opcional) ------------------------------------ */

#define HD_HASH_SIZE 8192

static uint32_t hd_key(uint16_t pattern, uint8_t pal, uint8_t flip, uint8_t row) {
    return (uint32_t)(pattern & 0x7FF) | ((uint32_t)(pal & 3) << 11) |
           ((uint32_t)(flip & 3) << 13) | ((uint32_t)row << 15);
}

/* Nome do arquivo de chave: p%03X_pal%u_f%u_%08X[_c%08X].png. O sufixo `_c`
 * (hash da CRAM) só sai no dump novo; pacotes antigos continuam sem. */
static void hd_name(char *out, size_t n, uint16_t pattern, uint8_t pal,
                    uint8_t flip, uint32_t thash, uint32_t cram) {
    if (cram)
        snprintf(out, n, "p%03X_pal%u_f%u_%08X_c%08X.png", pattern, pal, flip,
                 thash, cram);
    else
        snprintf(out, n, "p%03X_pal%u_f%u_%08X.png", pattern, pal, flip, thash);
}

/* Hash do CONTEÚDO (32 bytes) do padrão na VRAM. É o que amarra um PNG do
 * pacote ao quadro de animação de onde ele foi despejado: o jogador/inimigo
 * reusa os mesmos números de padrão em quadros diferentes, então sem o hash o
 * override desenhava o quadro antigo por cima do atual. */
static uint32_t hd_pattern_hash(const Vdp *v, uint16_t pattern) {
    uint32_t a = ((uint32_t)(pattern & 0x7FF) << 5) & 0xFFFF;
    uint32_t h = 2166136261u;
    int i;
    for (i = 0; i < 32; i++) {
        h ^= v->vram[(a + (uint32_t)i) & 0xFFFF];
        h *= 16777619u;
    }
    return h ? h : 1u;
}

static uint32_t hd_pat_hash_cached(const Vdp *v, uint16_t pattern) {
    uint32_t p = (uint32_t)(pattern & 0x7FF);
    Vdp *m = (Vdp *)v;                       /* cache mutável (const p/ fora) */
    if (!m->pat_hash_ok[p]) {
        m->pat_hash[p] = hd_pattern_hash(v, pattern);
        m->pat_hash_ok[p] = 1;
    }
    return m->pat_hash[p];
}

/* Hash das 16 cores da linha de paleta (CRAM). O MESMO padrão pode ser
 * recolorido pela CRAM (o $31 verde e o $32 roxo do Stage 1 compartilham a
 * arte): sem esse hash os dois despejos disputavam a mesma chave e um inimigo
 * saía com a cor do outro. O dump grava `_c%08X` no nome; o loader só aplica
 * quando a linha de paleta ainda é aquela (num flash a cor muda e o override
 * cai para o VDP — o comportamento seguro). */
static uint32_t hd_cram_hash_calc(const Vdp *v, uint8_t pal) {
    uint32_t h = 2166136261u;
    int i;
    for (i = 0; i < 16; i++) {
        uint16_t c = v->cram[((uint16_t)(pal & 3) * 16u + (uint16_t)i) & 63u];
        h ^= (uint32_t)(c & 0xFF); h *= 16777619u;
        h ^= (uint32_t)(c >> 8);   h *= 16777619u;
    }
    return h ? h : 1u;
}

/* Versão com cache por quadro (o render amostra milhares de células; a CRAM
 * só muda entre quadros, e `vdp_render` zera o cache no começo). */
static uint32_t hd_cram_hash(const Vdp *v, uint8_t pal) {
    Vdp *m = (Vdp *)v;
    if (!m->hd_cram_ok[pal & 3]) {
        m->hd_cram[pal & 3] = hd_cram_hash_calc(v, pal);
        m->hd_cram_ok[pal & 3] = 1;
    }
    return m->hd_cram[pal & 3];
}

/* Busca a textura da chave. `cur` é o hash de conteúdo do padrão na VRAM e
 * `cram` o hash da linha de paleta: com MAIS DE UMA entrada para a mesma
 * chave (padrão animado e/ou recolorido), prefere a que casa com os dois —
 * sem isso a escolha dependia da ordem de carga e um dos quadros saía com a
 * arte/cor do outro. Entradas sem hash de conteúdo (`thash == 0`, pacote
 * antigo) continuam valendo. `cram == 0` busca o formato antigo (sem CRAM no
 * nome), que vale para qualquer paleta. Devolve -1 se não existe. */
static int hd_find(const Vdp *v, uint32_t key, uint32_t cur, uint32_t cram) {
    uint32_t h;
    int first = -1;
    if (!v->hd_hash || !v->hd_count)
        return -1;
    h = (key * 2654435761u) >> 19;                 /* 13 bits -> 8192 */
    for (;;) {
        int idx = v->hd_hash[h & (HD_HASH_SIZE - 1)];
        if (idx == 0)
            return first;
        if (v->hd[idx - 1].key == key && v->hd[idx - 1].cram == cram) {
            if (cur == 0)
                return idx - 1;              /* "a chave existe?" (atlas) */
            if (v->hd[idx - 1].thash == cur)
                return idx - 1;
            if (v->hd[idx - 1].thash == 0 && first < 0)
                first = idx - 1;
        }
        h++;
    }
}

static void hd_insert(Vdp *v, int idx) {
    uint32_t h = (v->hd[idx].key * 2654435761u) >> 19;
    while (v->hd_hash[h & (HD_HASH_SIZE - 1)] != 0)
        h++;
    v->hd_hash[h & (HD_HASH_SIZE - 1)] = idx + 1;
}

void vdp_hd_tex_clear(Vdp *v) {
    if (!v) return;
    if (v->hd_hash) {
        free(v->hd_hash);
        v->hd_hash = NULL;
    }
    if (v->hd) {
        int i;
        for (i = 0; i < v->hd_count; i++) {
            free(v->hd[i].filtered);
            if (v->hd[i].owned)
                free(v->hd[i].rgba);       /* atlas: pixels são do atlas_rgba */
        }
        free(v->hd);
        v->hd = NULL;
    }
    free(v->atlas_rgba);
    v->atlas_rgba = NULL;
    v->atlas_w = v->atlas_h = 0;
    v->atlas_scale = 1;
    v->hd_count = 0;
    v->hd_cap = 0;
    v->hd_sprites_only = 0;
    v->hd_sem_hash = 0;
}

void vdp_hd_tex_free(Vdp *v) {
    if (!v) return;
    vdp_hd_tex_clear(v);
    free(v->hd_lazy);
    v->hd_lazy = NULL;
    v->hd_lazy_count = v->hd_lazy_cap = 0;
    v->hd_lazy_dir[0] = '\0';
}

int vdp_hd_tex_count(const Vdp *v) { return v ? v->hd_count : 0; }
void vdp_hd_tex_set_sprites_only(Vdp *v, int on) { if (v) v->hd_sprites_only = on ? 1 : 0; }

/* Textura HD resolvida para UMA célula 8x8, em coordenadas de TELA. `tex` NULL
 * = sem override; (dx,dy) = posição de tela dentro da célula (0..7). O PNG do
 * pacote é gravado "como aparece" (o dump já aplica o flip), e o render passa a
 * posição de tela — NÃO o pixel do padrão já espelhado, senão o flip seria
 * aplicado duas vezes (era o bug do esticamento). */
typedef struct HdCell {
    const VdpHdTex *tex;
    int dx, dy;
} HdCell;

/* Resolve a textura da chave (mesmas regras do antigo `hd_sample`): hash de
 * conteúdo e da CRAM escolhem a variante certa e desligam o override quando a
 * VRAM/CRAM mudou. Devolve NULL se não há textura (o pixel cai no VDP). */
static const VdpHdTex *hd_resolve_uncached(const Vdp *v, uint16_t pattern, uint8_t pal,
                                  uint8_t flip, int dy, HdCell *out) {
    int idx;
    VdpHdTex *t;                  /* mutável: guarda seen_hash/ambiguous */
    uint32_t cur;

    if (!v->hd_count || dy < 0 || dy > 7)
        return NULL;
    /* O hash do conteúdo do padrão e o da CRAM valem para as buscas: com
     * chaves repetidas (quadros da mesma animação e inimigos recoloridos) eles
     * escolhem a entrada certa. Prioridade: linha+CRAM, bloco+CRAM e depois o
     * pacote antigo sem CRAM (que vale para qualquer paleta). */
    cur = hd_pat_hash_cached(v, pattern);
    {
        uint32_t cram = hd_cram_hash(v, pal);
        idx = hd_find(v, hd_key(pattern, pal, flip, (uint8_t)dy), cur, cram);
        if (idx < 0)
            idx = hd_find(v, hd_key(pattern, pal, flip, 0xFF), cur, cram);
        if (idx < 0)
            idx = hd_find(v, hd_key(pattern, pal, flip, (uint8_t)dy), cur, 0);
        if (idx < 0)
            idx = hd_find(v, hd_key(pattern, pal, flip, 0xFF), cur, 0);
    }
    if (idx < 0)
        return NULL;
    t = &v->hd[idx];
    if (t->w <= 0 || t->h <= 0)
        return NULL;
    /* Pacote com hash (dump novo): só vale se a VRAM ainda tem o conteúdo do
     * quadro despejado. Pacote sem hash: aplica sempre, mas se o conteúdo do
     * padrão mudar (padrão animado) o override é desligado na hora — antes ele
     * desenhava o quadro errado sobre o certo. */
    if (t->thash) {
        if (cur != t->thash)
            return NULL;
    } else if (t->ambiguous) {
        return NULL;
    } else if (t->seen_hash == 0) {
        t->seen_hash = cur;
    } else if (t->seen_hash != cur) {
        t->ambiguous = 1;
        return NULL;
    }
    out->tex = t;
    return t;
}

/* VRAM/CRAM e pacote sao constantes durante um render. Reutiliza inclusive
 * os misses dos pixels vizinhos; o inicio do quadro invalida todos os slots. */
static const VdpHdTex *hd_resolve(const Vdp *v, uint16_t pattern, uint8_t pal,
                                 uint8_t flip, int dy, HdCell *out) {
    Vdp *m = (Vdp *)v;
    uint32_t key = hd_key(pattern, pal, flip, (uint8_t)dy) + 1u;
    unsigned slot = (key * 2654435761u) >> 22;
    if (m->hd_resolved_key[slot] != key) {
        m->hd_resolved[slot] = hd_resolve_uncached(v, pattern, pal, flip, dy, out);
        m->hd_resolved_key[slot] = key;
    }
    out->tex = m->hd_resolved[slot];
    return out->tex;
}

/* Amostra NEAREST da célula (regra antiga): sx = dx*w/8, sy = dy*h/8, com
 * clamp para dentro do PNG. Na variante de linha (`_y`), só a 1ª linha do
 * arquivo é usada. */
static uint32_t hd_nearest(const VdpHdTex *t, int dx, int dy) {
    int stride = t->stride ? t->stride : t->w;
    int sx = dx * t->w / 8;
    int sy = (t->row == 0xFF) ? (dy * t->h / 8) : 0;
    if (sx >= t->w) sx = t->w - 1;
    if (sy >= t->h) sy = t->h - 1;
    return t->rgba[(size_t)sy * (size_t)stride + (size_t)sx];
}

/* Amostra a célula para o subpixel (rx,ry) do pixel base, com escala de saída
 * S. Com o filtro HD ligado e o PNG maior que a célula na SAÍDA (w > 8*S no
 * eixo), faz box average por COBERTURA daquele subpixel: o intervalo coberto
 * em unidades do PNG é [g*w, (g+1)*w) com g = dx*S+rx e denominador 8*S — o
 * mesmo mapeamento contínuo da célula, SEM clamp/bleed das bordas vizinhas
 * (o último subpixel termina exatamente no fim da região). Alfa é
 * pré-multiplicado (transparente não puxa o RGB). A cor devolvida mantém o
 * alfa médio da área: o compositor final mistura a borda semi-transparente
 * com o cenário, em vez de desenhá-la como um bloco opaco.
 * Eixos menores/iguais à saída e o filtro desligado continuam nearest — com o
 * pacote HD ausente o caminho nem é chamado (paridade byte a byte). */
static int hd_cell_sample_uncached(const Vdp *v, const HdCell *hc, int rx, int ry, int S,
                          uint32_t *out) {
    const VdpHdTex *t = hc->tex;
    const int D = 8 * S;
    int box_x, box_y, jx0, jx1, jy0, jy1, jx, jy;
    int nx = 0, ny = 0;
    int x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    uint64_t sr = 0, sg = 0, sb = 0, sa = 0, sw = 0;

    if (!t)
        return 0;
    box_x = (t->w > D);
    box_y = (t->row == 0xFF) && (t->h > D);
    if (!v->hd_filter || (!box_x && !box_y)) {
        *out = hd_nearest(t, hc->dx, hc->dy);
        return ((*out >> 24) & 0xFF) != 0;
    }
    if (box_x) {
        x0 = (hc->dx * S + rx) * t->w;
        x1 = x0 + t->w;
        jx0 = x0 / D;
        jx1 = (x1 - 1) / D;
    } else {
        nx = hc->dx * t->w / 8;
        if (nx >= t->w) nx = t->w - 1;
        jx0 = jx1 = 0;
    }
    if (box_y) {
        y0 = (hc->dy * S + ry) * t->h;
        y1 = y0 + t->h;
        jy0 = y0 / D;
        jy1 = (y1 - 1) / D;
    } else {
        ny = (t->row == 0xFF) ? (hc->dy * t->h / 8) : 0;
        if (ny >= t->h) ny = t->h - 1;
        jy0 = jy1 = 0;
    }
    {
        const int stride = t->stride ? t->stride : t->w;
        for (jx = jx0; jx <= jx1; jx++) {
            int wx = 1, sx;
            if (box_x) {
                int lox = (x0 > jx * D) ? x0 : jx * D;
                int hix = (x1 < (jx + 1) * D) ? x1 : (jx + 1) * D;
                wx = hix - lox;
                if (wx <= 0)
                    continue;
                sx = jx;
            } else {
                sx = nx;
            }
            for (jy = jy0; jy <= jy1; jy++) {
                int wy = 1, sy;
                uint32_t c;
                int a;
                if (box_y) {
                    int loy = (y0 > jy * D) ? y0 : jy * D;
                    int hiy = (y1 < (jy + 1) * D) ? y1 : (jy + 1) * D;
                    wy = hiy - loy;
                    if (wy <= 0)
                        continue;
                    sy = jy;
                } else {
                    sy = ny;
                }
                c = t->rgba[(size_t)sy * (size_t)stride + (size_t)sx];
                a = (int)((c >> 24) & 0xFF);
                sr += (uint64_t)((c >> 16) & 0xFF) * (uint64_t)a *
                      (uint64_t)(wx * wy);
                sg += (uint64_t)((c >> 8) & 0xFF) * (uint64_t)a *
                      (uint64_t)(wx * wy);
                sb += (uint64_t)(c & 0xFF) * (uint64_t)a *
                      (uint64_t)(wx * wy);
                sa += (uint64_t)a * (uint64_t)(wx * wy);
                sw += (uint64_t)(wx * wy);
            }
        }
    }
    if (sa == 0 || sw == 0)
        return 0;
    *out = ((uint32_t)(sa / sw) << 24) | ((uint32_t)(sr / sa) << 16) |
           ((uint32_t)(sg / sa) << 8) | (uint32_t)(sb / sa);
    return ((*out >> 24) & 0xFF) != 0;
}

/* `top` usa alfa convencional (não pré-multiplicado) e fica sobre `bottom`.
 * O framebuffer continua opaco; a transparência dos PNGs HD só define quanto
 * da arte entra sobre o pixel que o Mega Drive já renderizou por baixo. */
static inline uint32_t rgba_over(uint32_t top, uint32_t bottom)
{
    const unsigned a = top >> 24;
    /* Fundos HD e quase todos os pixels internos dos sprites são opacos.
     * Evita três divisões por pixel no caso dominante do render 4x/6x. */
    if (a == 255u) return top;
    if (a == 0u) return bottom;
    const unsigned ia = 255u - a;
    const unsigned r = (((top >> 16) & 0xFFu) * a +
                        ((bottom >> 16) & 0xFFu) * ia + 127u) / 255u;
    const unsigned g = (((top >> 8) & 0xFFu) * a +
                        ((bottom >> 8) & 0xFFu) * ia + 127u) / 255u;
    const unsigned b = ((top & 0xFFu) * a + (bottom & 0xFFu) * ia + 127u) / 255u;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static int hd_cell_varies(const Vdp *v, const HdCell *hc, int S) {
    return hc->tex && v->hd_filter &&
        (hc->tex->w > 8 * S || (hc->tex->row == 0xFF && hc->tex->h > 8 * S));
}

/* Filtra apenas as amostras realmente vistas. 0 = pendente, 1 = transparente;
 * as amostras box opacas sempre tem alfa FF. O pacote libera o cache junto
 * com a textura; mudar escala descarta o tamanho anterior. */
static int hd_cell_sample(const Vdp *v, const HdCell *hc, int rx, int ry, int S,
                          uint32_t *out) {
    VdpHdTex *t = (VdpHdTex *)hc->tex;
    int D = 8 * S;
    size_t pos;
    uint32_t c;
    if (!hd_cell_varies(v, hc, S))
        return hd_cell_sample_uncached(v, hc, rx, ry, S, out);
    if (t->filtered_scale != S) {
        free(t->filtered);
        t->filtered = (uint32_t *)calloc((size_t)D * D, sizeof(uint32_t));
        t->filtered_scale = S;
    }
    if (!t->filtered)
        return hd_cell_sample_uncached(v, hc, rx, ry, S, out);
    pos = (size_t)(hc->dy * S + ry) * D + hc->dx * S + rx;
    c = t->filtered[pos];
    if (!c) {
        if (!hd_cell_sample_uncached(v, hc, rx, ry, S, &c)) c = 1;
        t->filtered[pos] = c;
    }
    if (c == 1) return 0;
    *out = c;
    return 1;
}

/* Marca a chave (do bloco) como usada no quadro (para o dump). */
static void hd_mark(Vdp *v, uint16_t pattern, uint8_t pal, uint8_t flip) {
    uint32_t key;
    int i;
    if (!v->hd_dump_on ||
        v->hd_seen_n >= (int)(sizeof v->hd_seen / sizeof v->hd_seen[0]))
        return;
    key = hd_key(pattern, pal, flip, 0xFF);
    for (i = 0; i < v->hd_seen_n; i++)
        if (v->hd_seen[i] == key)
            return;
    v->hd_seen[v->hd_seen_n++] = key;
}

/* Marca a chave como vinda de um SPRITE (personagem). Acumula entre quadros
 * quando o modo --dump-chars está ligado (a lista não é zerada a cada quadro). */
static void hd_mark_spr(Vdp *v, uint16_t pattern, uint8_t pal, uint8_t flip) {
    uint32_t key;
    int i;
    if (!v->hd_dump_on || !v->hd_dump_spr ||
        v->hd_seen_spr_n >= (int)(sizeof v->hd_seen_spr /
                                  sizeof v->hd_seen_spr[0]))
        return;
    key = hd_key(pattern, pal, flip, 0xFF);
    for (i = 0; i < v->hd_seen_spr_n; i++)
        if (v->hd_seen_spr[i] == key)
            return;
    v->hd_seen_spr[v->hd_seen_spr_n++] = key;
}

/* Nome de chave aceito pelo loader:
 *   p%x_pal%u_f%u[_y%u][_%x][_c%x].png
 * O `_c%x` é o hash da CRAM da linha de paleta (opcional; pacote antigo não
 * tem e vale para qualquer paleta). */
static int hd_parse_name(const char *name, unsigned *pattern, unsigned *pal,
                         unsigned *flip, unsigned *row, unsigned *thash,
                         unsigned *cram) {
    unsigned p, pa, fl, r = 0xFF, th = 0, cr = 0;

    if (sscanf(name, "p%x_pal%u_f%u_y%u_%x_c%x.png",
               &p, &pa, &fl, &r, &th, &cr) == 6) {
        if (r > 7) return 0;
    } else if (sscanf(name, "p%x_pal%u_f%u_%x_c%x.png",
                      &p, &pa, &fl, &th, &cr) == 5) {
        r = 0xFF;
    } else if (sscanf(name, "p%x_pal%u_f%u_y%u_%x.png", &p, &pa, &fl, &r,
                      &th) == 5) {
        if (r > 7) return 0;
    } else if (sscanf(name, "p%x_pal%u_f%u_%x.png", &p, &pa, &fl, &th) == 4) {
        r = 0xFF;
    } else if (sscanf(name, "p%x_pal%u_f%u_y%u.png", &p, &pa, &fl, &r) == 4) {
        if (r > 7) return 0;
    } else {
        r = 0xFF;
        if (sscanf(name, "p%x_pal%u_f%u.png", &p, &pa, &fl) != 3)
            return 0;
    }
    if (p > 0x7FF || pa > 3 || fl > 3)
        return 0;
    *pattern = p; *pal = pa; *flip = fl; *row = r; *thash = th; *cram = cr;
    return 1;
}

/* Garante a tabela hash e espaço no vetor do pacote. 1 = ok. */
static int hd_reserve(Vdp *v) {
    if (!v->hd_hash) {
        v->hd_hash = calloc(HD_HASH_SIZE, sizeof(int));
        if (!v->hd_hash)
            return 0;
    }
    if (v->hd_count == v->hd_cap) {
        int cap = v->hd_cap ? v->hd_cap * 2 : 64;
        VdpHdTex *n = realloc(v->hd, (size_t)cap * sizeof *n);
        if (!n)
            return 0;
        v->hd = n;
        v->hd_cap = cap;
    }
    return 1;
}

/* Lê um arquivo de nome "p%03X_pal%u_f%u[_y%u][_hash][_cCRAM].png" e
 * acrescenta ao pacote. */
static int hd_load_file(Vdp *v, const char *dir, const char *name) {
    char path[1024];
    unsigned pattern, pal, flip, row, thash, cram;
    uint32_t *rgba = NULL;
    int w = 0, h = 0;
    VdpHdTex *t;

    if (!hd_parse_name(name, &pattern, &pal, &flip, &row, &thash, &cram))
        return 0;
    /* A carga sob demanda visita o índice mais de uma vez durante animações.
     * Se esta variante exata já está em memória, não decodifica o PNG de novo. */
    if (hd_find(v, hd_key((uint16_t)pattern, (uint8_t)pal, (uint8_t)flip,
                          (uint8_t)row), (uint32_t)thash, (uint32_t)cram) >= 0)
        return 0;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (!ga_png_read_rgba(path, &rgba, &w, &h) || w <= 0 || h <= 0)
        return 0;
    if (!hd_reserve(v)) { free(rgba); return 0; }
    t = &v->hd[v->hd_count];
    memset(t, 0, sizeof *t);
    t->key = hd_key((uint16_t)pattern, (uint8_t)pal, (uint8_t)flip,
                    (uint8_t)row);
    t->pattern = (uint16_t)pattern;
    t->pal = (uint8_t)pal;
    t->flip = (uint8_t)flip;
    t->row = (uint8_t)row;
    t->w = w;
    t->h = h;
    t->stride = w;
    t->owned = 1;
    t->rgba = rgba;
    t->thash = (uint32_t)thash;
    t->cram = (uint32_t)cram;
    if (!t->thash)
        v->hd_sem_hash = 1;       /* pacote antigo: o render avisa e protege */
    hd_insert(v, v->hd_count);
    v->hd_count++;
    return 1;
}

static int hd_load_dir(Vdp *v, const char *dir, int clear) {
    DIR *d;
    struct dirent *e;
    int n = 0;

    if (!v || !dir)
        return 0;
    if (clear)
        vdp_hd_tex_clear(v);
    d = opendir(dir);
    if (!d)
        return 0;
    while ((e = readdir(d)) != NULL) {
        char sub[1024];
        DIR *d2;
        struct dirent *e2;
        if (e->d_name[0] == '.')
            continue;
        if (strstr(e->d_name, ".png")) {
            n += hd_load_file(v, dir, e->d_name);
            continue;
        }
        /* subpasta (ex.: title/, select/, stage1/): carrega um nível */
        snprintf(sub, sizeof sub, "%s/%s", dir, e->d_name);
        d2 = opendir(sub);
        if (!d2)
            continue;
        while ((e2 = readdir(d2)) != NULL) {
            if (e2->d_name[0] == 'p' && strstr(e2->d_name, ".png"))
                n += hd_load_file(v, sub, e2->d_name);
        }
        closedir(d2);
    }
    closedir(d);
    return n;
}

int vdp_hd_tex_load(Vdp *v, const char *dir) {
    return hd_load_dir(v, dir, 1);
}

int vdp_hd_tex_load_add(Vdp *v, const char *dir) {
    return hd_load_dir(v, dir, 0);
}

/* Constrói o índice de nomes sem abrir os PNGs. O dump de inimigos pode ter
 * milhares de variantes; listar os nomes custa pouco, decodificar todas elas
 * na tela de abertura custa gigabytes. */
static int hd_lazy_index(Vdp *v, const char *dir) {
    DIR *d;
    struct dirent *e;

    if (!v || !dir) return 0;
    if (v->hd_lazy_dir[0] && !strcmp(v->hd_lazy_dir, dir))
        return v->hd_lazy_count;
    free(v->hd_lazy);
    v->hd_lazy = NULL;
    v->hd_lazy_count = v->hd_lazy_cap = 0;
    v->hd_lazy_dir[0] = '\0';
    d = opendir(dir);
    if (!d) return 0;
    while ((e = readdir(d)) != NULL) {
        unsigned p, pa, fl, row, th, cr;
        VdpHdFile *f;
        if (e->d_name[0] == '.') continue;
        if (!hd_parse_name(e->d_name, &p, &pa, &fl, &row, &th, &cr)) continue;
        if (v->hd_lazy_count == v->hd_lazy_cap) {
            int cap = v->hd_lazy_cap ? v->hd_lazy_cap * 2 : 256;
            VdpHdFile *n = realloc(v->hd_lazy, (size_t)cap * sizeof *n);
            if (!n) break;
            v->hd_lazy = n;
            v->hd_lazy_cap = cap;
        }
        f = &v->hd_lazy[v->hd_lazy_count++];
        f->pattern = (uint16_t)p; f->pal = (uint8_t)pa;
        f->flip = (uint8_t)fl; f->row = (uint8_t)row;
        f->thash = (uint32_t)th; f->cram = (uint32_t)cr;
        snprintf(f->name, sizeof f->name, "%s", e->d_name);
    }
    closedir(d);
    snprintf(v->hd_lazy_dir, sizeof v->hd_lazy_dir, "%s", dir);
    return v->hd_lazy_count;
}

int vdp_hd_tex_load_sprites_used(Vdp *v, const char *dir) {
    VdpSprite spr[VDP_MAX_SPRITES];
    uint8_t want[2048][4][4] = {{{0}}};
    uint32_t phash[2048] = {0}, chash[4] = {0};
    int ns, i, tx, ty, n = 0;

    if (!v || !dir || hd_lazy_index(v, dir) <= 0) return 0;
    ns = vdp_sprite_scan(v, spr, VDP_MAX_SPRITES);
    for (i = 0; i < ns; i++) {
        const VdpSprite *s = &spr[i];
        for (ty = 0; ty < s->vsz; ty++) for (tx = 0; tx < s->hsz; tx++) {
            uint16_t p = (uint16_t)((s->pattern + tx * s->vsz + ty) & 0x7FF);
            want[p][s->pal & 3][s->flip & 3] = 1;
            if (!phash[p]) phash[p] = hd_pattern_hash(v, p);
            if (!chash[s->pal & 3]) chash[s->pal & 3] = hd_cram_hash_calc(v, s->pal);
        }
    }
    for (i = 0; i < v->hd_lazy_count; i++) {
        const VdpHdFile *f = &v->hd_lazy[i];
        if (want[f->pattern][f->pal][f->flip] &&
            f->thash == phash[f->pattern] && f->cram == chash[f->pal])
            n += hd_load_file(v, dir, f->name);
    }
    return n;
}

/* ---- pacote-atlas (um PNG + keys.txt por cena) ---------------------------- */

/* Registra as células de um atlas já carregado. Percorre as linhas
 * `celula=... x= y= w= h= chave=p...png pasta=...` do keys.txt; x/y/w/h estão
 * na geometria BASE (1x) e são multiplicados pelo fator k derivado do PNG
 * (atlas_editado / base). Chaves já cobertas pelo pacote por tile são puladas
 * (o por-tile, carregado antes, vence); variantes da mesma chave dentro do
 * atlas entram todas. Devolve o nº de células registradas. */
static int hd_atlas_cells(Vdp *v, const char *keys_path, int base_w, int base_h,
                          int k) {
    char line[2048];
    FILE *f = fopen(keys_path, "rb");
    int n = 0;

    if (!f)
        return 0;
    while (fgets(line, sizeof line, f)) {
        int x, y, w, h;
        char chave[512], pasta[512];
        unsigned pattern, pal, flip, row, thash, cram;
        uint32_t key;
        VdpHdTex *t;

        if (strncmp(line, "celula=", 7) != 0)
            continue;
        if (sscanf(line, "celula=%*d x=%d y=%d w=%d h=%d chave=%511s pasta=%511s",
                   &x, &y, &w, &h, chave, pasta) != 6)
            continue;
        if (!hd_parse_name(chave, &pattern, &pal, &flip, &row, &thash, &cram))
            continue;
        if (x < 0 || y < 0 || w <= 0 || h <= 0 ||
            x + w > base_w || y + h > base_h)
            continue;
        key = hd_key((uint16_t)pattern, (uint8_t)pal, (uint8_t)flip,
                     (uint8_t)row);
        /* Chave já coberta pelo pacote por tile: ele vence. Duplicatas do
         * próprio atlas (mesma chave, hashes de quadros diferentes) entram
         * todas — a busca escolhe a que casa com a VRAM. */
        {
            int ex = hd_find(v, key, 0, (uint32_t)cram);
            if (ex < 0)
                ex = hd_find(v, key, 0, 0);
            if (ex >= 0 && v->hd[ex].owned)
                continue;
        }
        if (!hd_reserve(v))
            break;
        t = &v->hd[v->hd_count];
        memset(t, 0, sizeof *t);
        t->key = key;
        t->pattern = (uint16_t)pattern;
        t->pal = (uint8_t)pal;
        t->flip = (uint8_t)flip;
        t->row = (uint8_t)row;
        t->w = w * k;                     /* tamanho da célula no atlas     */
        t->h = h * k;
        t->stride = v->atlas_w;           /* pixels por linha do atlas      */
        t->owned = 0;                     /* pixels são de v->atlas_rgba    */
        t->rgba = v->atlas_rgba + (size_t)(y * k) * (size_t)v->atlas_w +
                  (size_t)(x * k);
        t->thash = (uint32_t)thash;
        t->cram = (uint32_t)cram;
        if (!t->thash)
            v->hd_sem_hash = 1;
        hd_insert(v, v->hd_count);
        v->hd_count++;
        n++;
    }
    fclose(f);
    return n;
}

static int hd_atlas_load_ex(Vdp *v, const char *png_path, const char *keys_path,
                            int clear) {
    uint32_t *rgba = NULL;
    int aw = 0, ah = 0, base_w = 0, base_h = 0, k, n;
    char line[2048];
    FILE *f;

    if (!v || !png_path || !keys_path)
        return 0;
    if (!ga_png_read_rgba(png_path, &rgba, &aw, &ah) || aw <= 0 || ah <= 0)
        return 0;
    f = fopen(keys_path, "rb");
    if (!f) {
        free(rgba);
        return 0;
    }
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "# atlas=", 8) == 0) {
            if (sscanf(line, "# atlas=%*dx%*d base=%dx%d", &base_w, &base_h) != 2)
                base_w = base_h = 0;
            break;
        }
    }
    if (base_w <= 0 || base_h <= 0 || (aw % base_w) || (ah % base_h)) {
        fprintf(stderr, "[atlas] %s: cabecalho `# atlas=... base=...` ausente "
                        "ou PNG %dx%d nao e multiplo inteiro da base\n",
                keys_path, aw, ah);
        fclose(f);
        free(rgba);
        return 0;
    }
    k = aw / base_w;
    if (k != ah / base_h || k < 1) {
        fprintf(stderr, "[atlas] %s: fator inconsistente (W %d, H %d)\n",
                keys_path, aw / base_w, ah / base_h);
        fclose(f);
        free(rgba);
        return 0;
    }
    if (clear)
        vdp_hd_tex_clear(v);
    else if (v->atlas_rgba)
        vdp_hd_tex_clear(v);              /* troca de atlas: substitui tudo */
    v->atlas_rgba = rgba;
    v->atlas_w = aw;
    v->atlas_h = ah;
    v->atlas_scale = k;
    n = hd_atlas_cells(v, keys_path, base_w, base_h, k);
    fclose(f);
    return n;
}

int vdp_hd_atlas_load(Vdp *v, const char *png_path, const char *keys_path) {
    return hd_atlas_load_ex(v, png_path, keys_path, 1);
}

int vdp_hd_atlas_load_add(Vdp *v, const char *png_path, const char *keys_path) {
    return hd_atlas_load_ex(v, png_path, keys_path, 0);
}

int vdp_hd_atlas_scale(const Vdp *v) { return v ? v->atlas_scale : 1; }

/* ---- monta um atlas a partir de PNGs de chave (--dump-atlas) -------------- */

#define ATLAS_MAX_TILES 8192
#define ATLAS_MAX_RECS  (ATLAS_MAX_TILES * 4)
#define ATLAS_PAD 4

typedef struct {
    uint32_t *rgba;
    int w, h;
    uint64_t hash;
    int cx, cy;
} AtlasTile;

typedef struct {
    char file[512];
    char dir[512];
    int cell;
} AtlasKeyRec;

static uint64_t atlas_fnv1a(const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    size_t i;
    for (i = 0; i < n; i++) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

/* Adiciona um arquivo ao atlas (dedup por conteúdo) e grava o registro do
 * keys.txt. Devolve 1 se o arquivo entrou (novo ou repetido). */
static int atlas_add_file(AtlasTile *tiles, int *n_tiles, AtlasKeyRec *recs,
                          int *n_recs, const char *dir, const char *name) {
    char path[1024];
    unsigned pattern, pal, flip, row, thash, cram;
    uint32_t *rgba = NULL;
    int w = 0, h = 0, i;
    uint64_t hash;
    size_t bytes;

    if (!hd_parse_name(name, &pattern, &pal, &flip, &row, &thash, &cram))
        return 0;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (!ga_png_read_rgba(path, &rgba, &w, &h) || w <= 0 || h <= 0)
        return 0;
    bytes = (size_t)w * (size_t)h * 4u;
    hash = atlas_fnv1a((const uint8_t *)rgba, bytes);
    for (i = 0; i < *n_tiles; i++) {
        if (tiles[i].hash == hash && tiles[i].w == w && tiles[i].h == h &&
            memcmp(tiles[i].rgba, rgba, bytes) == 0) {
            free(rgba);
            goto record;
        }
    }
    if (*n_tiles >= ATLAS_MAX_TILES) {
        free(rgba);
        return 0;
    }
    tiles[*n_tiles].rgba = rgba;
    tiles[*n_tiles].w = w;
    tiles[*n_tiles].h = h;
    tiles[*n_tiles].hash = hash;
    i = (*n_tiles)++;
record:
    if (*n_recs < ATLAS_MAX_RECS) {
        snprintf(recs[*n_recs].file, sizeof recs[*n_recs].file, "%s", name);
        snprintf(recs[*n_recs].dir, sizeof recs[*n_recs].dir, "%s", dir);
        recs[*n_recs].cell = i;
        (*n_recs)++;
    }
    return 1;
}

/* Layout + escrita (PNG no `scale` pedido + keys.txt) a partir dos tiles já em
 * memória. É o corpo comum do `vdp_hd_atlas_build` (diretórios) e do
 * `vdp_hd_atlas_build_seen` (VRAM); não libera os tiles. */
static int atlas_layout_write(const char *out_png, const char *out_keys,
                              int scale, int cols, AtlasTile *tiles,
                              int n_tiles, AtlasKeyRec *recs, int n_recs) {
    int i, j, x, y, cell = 8, rows;
    int base_w, base_h, atlas_w, atlas_h;
    uint32_t *base = NULL, *atlas = NULL;
    FILE *f;

    if (!out_png || !out_keys || n_tiles <= 0)
        return 0;
    if (scale < 1 || scale > 16)
        scale = 1;
    for (i = 0; i < n_tiles; i++) {
        if (tiles[i].w > cell) cell = tiles[i].w;
        if (tiles[i].h > cell) cell = tiles[i].h;
    }
    if (cols <= 0) {
        cols = 1;
        while (cols * cols < n_tiles)
            cols++;
    }
    rows = (n_tiles + cols - 1) / cols;
    base_w = cols * (cell + 2 * ATLAS_PAD);
    base_h = rows * (cell + 2 * ATLAS_PAD);
    base = calloc((size_t)base_w * (size_t)base_h, 4);
    if (!base)
        return 0;
    for (i = 0; i < n_tiles; i++) {
        int ox = (cell - tiles[i].w) / 2;
        int oy = (cell - tiles[i].h) / 2;
        int cx = (i % cols) * (cell + 2 * ATLAS_PAD) + ATLAS_PAD;
        int cy = (i / cols) * (cell + 2 * ATLAS_PAD) + ATLAS_PAD;
        tiles[i].cx = cx;
        tiles[i].cy = cy;
        /* padding = borda esticada (clamp) para o upscaler nao sangrar */
        for (y = -ATLAS_PAD; y < cell + ATLAS_PAD; y++) {
            for (x = -ATLAS_PAD; x < cell + ATLAS_PAD; x++) {
                int tx = x - ox, ty = y - oy;
                if (tx < 0) tx = 0;
                if (tx >= tiles[i].w) tx = tiles[i].w - 1;
                if (ty < 0) ty = 0;
                if (ty >= tiles[i].h) ty = tiles[i].h - 1;
                base[(size_t)(cy + y) * (size_t)base_w + (size_t)(cx + x)] =
                    tiles[i].rgba[(size_t)ty * (size_t)tiles[i].w + (size_t)tx];
            }
        }
    }
    atlas_w = base_w * scale;
    atlas_h = base_h * scale;
    if (scale == 1) {
        atlas = base;
    } else {
        atlas = malloc((size_t)atlas_w * (size_t)atlas_h * 4u);
        if (!atlas) {
            free(base);
            return 0;
        }
        for (y = 0; y < atlas_h; y++)
            for (x = 0; x < atlas_w; x++)
                atlas[(size_t)y * (size_t)atlas_w + (size_t)x] =
                    base[(size_t)(y / scale) * (size_t)base_w + (size_t)(x / scale)];
    }
    if (!ga_png_write_rgba(out_png, atlas, atlas_w, atlas_h)) {
        if (atlas != base) free(atlas);
        free(base);
        return 0;
    }
    if (atlas != base)
        free(atlas);
    free(base);
    f = fopen(out_keys, "wb");
    if (f) {
        fprintf(f, "# atlas de tiles do Golden Axe (port descompilado)\n");
        fprintf(f, "# gerado por vdp_hd_atlas_build (--dump-atlas)\n");
        fprintf(f, "# tiles unicos=%d arquivos=%d\n", n_tiles, n_recs);
        fprintf(f, "# atlas=%dx%d base=%dx%d escala=%d celula=%d pad=%d cols=%d "
                   "linhas=%d\n", atlas_w, atlas_h, base_w, base_h, scale, cell,
                ATLAS_PAD, cols, rows);
        fprintf(f, "# x/y = canto do tile no atlas BASE (1x); o loader deriva o "
                   "fator do PNG\n");
        fprintf(f, "# formato: celula=<i> x=<X> y=<Y> w=<W> h=<H> chave=<arquivo.png> "
                   "pasta=<pasta>\n");
        for (j = 0; j < n_recs; j++) {
            AtlasTile *t = &tiles[recs[j].cell];
            fprintf(f, "celula=%d x=%d y=%d w=%d h=%d chave=%s pasta=%s\n",
                    recs[j].cell, t->cx, t->cy, t->w, t->h, recs[j].file,
                    recs[j].dir);
        }
        fclose(f);
    }
    return n_tiles;
}

int vdp_hd_atlas_build(const char *out_png, const char *out_keys, int scale,
                       int cols, int ndirs, const char *const *dirs) {
    AtlasTile *tiles;
    AtlasKeyRec *recs;
    int n_tiles = 0, n_recs = 0, d, i, n;

    if (!out_png || !out_keys || !dirs || ndirs <= 0)
        return 0;
    tiles = calloc(ATLAS_MAX_TILES, sizeof *tiles);
    recs = calloc(ATLAS_MAX_RECS, sizeof *recs);
    if (!tiles || !recs) {
        free(tiles);
        free(recs);
        return 0;
    }
    for (d = 0; d < ndirs; d++) {
        DIR *dp = opendir(dirs[d]);
        struct dirent *e;
        if (!dp)
            continue;
        while ((e = readdir(dp)) != NULL) {
            if (e->d_name[0] != 'p' || !strstr(e->d_name, ".png"))
                continue;
            atlas_add_file(tiles, &n_tiles, recs, &n_recs, dirs[d], e->d_name);
        }
        closedir(dp);
    }
    n = atlas_layout_write(out_png, out_keys, scale, cols, tiles, n_tiles,
                           recs, n_recs);
    for (i = 0; i < n_tiles; i++)
        free(tiles[i].rgba);
    free(tiles);
    free(recs);
    return n;
}

/* ---- --dump-atlas sem gravar os PNGs 8x8 -----------------------------------
 * O modo novo monta o atlas direto das chaves coletadas em `v->hd_seen`
 * (VRAM/CRAM) e, para acumular entre sessões, funde o atlas já gravado na
 * pasta (PNG + keys.txt): o diretório fica só com <cena>_atlas.png,
 * <cena>_atlas_4x.png e <cena>_atlas_keys.txt. O modo antigo (PNGs por tile +
 * atlas montado do disco) continua no --dump-tiles. */

typedef struct {
    char file[512];                  /* nome de chave p%03X_pal%u_f%u_%08X.png */
    char dir[512];                   /* pasta informativa do keys.txt          */
    uint32_t *rgba;
    int w, h;
} AtlasSrc;

/* Ordena por nome de arquivo: é a ordem que o `readdir` devolvia no modo
 * antigo (NTFS lista em ordem alfabética), então o atlas sai idêntico. */
static int atlas_src_cmp(const void *a, const void *b) {
    return strcmp(((const AtlasSrc *)a)->file, ((const AtlasSrc *)b)->file);
}

/* Adiciona uma fonte ao atlas (dedup por conteúdo, como o `atlas_add_file`).
 * Consome `s->rgba` (libera se for repetido); devolve 1 se entrou. */
static int atlas_add_src(AtlasTile *tiles, int *n_tiles, AtlasKeyRec *recs,
                         int *n_recs, AtlasSrc *s) {
    uint64_t hash;
    size_t bytes;
    int i;

    if (!s->rgba || s->w <= 0 || s->h <= 0)
        return 0;
    bytes = (size_t)s->w * (size_t)s->h * 4u;
    hash = atlas_fnv1a((const uint8_t *)s->rgba, bytes);
    for (i = 0; i < *n_tiles; i++) {
        if (tiles[i].hash == hash && tiles[i].w == s->w &&
            tiles[i].h == s->h &&
            memcmp(tiles[i].rgba, s->rgba, bytes) == 0) {
            free(s->rgba);
            s->rgba = NULL;
            goto record;
        }
    }
    if (*n_tiles >= ATLAS_MAX_TILES)
        return 0;                    /* sem espaço: o chamador libera */
    tiles[*n_tiles].rgba = s->rgba;
    tiles[*n_tiles].w = s->w;
    tiles[*n_tiles].h = s->h;
    tiles[*n_tiles].hash = hash;
    s->rgba = NULL;
    i = (*n_tiles)++;
record:
    if (*n_recs < ATLAS_MAX_RECS) {
        snprintf(recs[*n_recs].file, sizeof recs[*n_recs].file, "%s", s->file);
        snprintf(recs[*n_recs].dir, sizeof recs[*n_recs].dir, "%s", s->dir);
        recs[*n_recs].cell = i;
        (*n_recs)++;
    }
    return 1;
}

/* Lê um atlas já gravado (PNG + keys.txt) e devolve os tiles como fontes em
 * memória, para a rodada seguinte acumular. `skip` são os nomes da rodada
 * atual (vencem — equivale à última gravação do modo antigo). Devolve o nº de
 * fontes lidas. */
static int atlas_merge_existing(const char *png_path, const char *keys_path,
                                AtlasSrc *src, int max, const AtlasSrc *skip,
                                int n_skip) {
    uint32_t *rgba = NULL;
    int aw = 0, ah = 0, base_w = 0, base_h = 0, k, n = 0;
    char line[2048];
    FILE *f;

    if (!png_path || !keys_path || !src || max <= 0)
        return 0;
    f = fopen(keys_path, "rb");
    if (!f)
        return 0;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "# atlas=", 8) == 0) {
            if (sscanf(line, "# atlas=%*dx%*d base=%dx%d", &base_w, &base_h) != 2)
                base_w = base_h = 0;
            break;
        }
    }
    fclose(f);
    if (base_w <= 0 || base_h <= 0)
        return 0;
    if (!ga_png_read_rgba(png_path, &rgba, &aw, &ah) || aw <= 0 || ah <= 0)
        return 0;
    if ((aw % base_w) || (ah % base_h)) {
        free(rgba);
        return 0;
    }
    k = aw / base_w;
    if (k < 1 || k != ah / base_h) {
        free(rgba);
        return 0;
    }
    f = fopen(keys_path, "rb");
    if (!f) {
        free(rgba);
        return 0;
    }
    while (n < max && fgets(line, sizeof line, f)) {
        int x, y, w, h, i, dup = 0, xx, yy;
        char chave[512], pasta[512];
        uint32_t *tile;

        if (strncmp(line, "celula=", 7) != 0)
            continue;
        if (sscanf(line, "celula=%*d x=%d y=%d w=%d h=%d chave=%511s pasta=%511s",
                   &x, &y, &w, &h, chave, pasta) != 6)
            continue;
        if (x < 0 || y < 0 || w <= 0 || h <= 0 ||
            (x + w) * k > aw || (y + h) * k > ah)
            continue;
        for (i = 0; i < n_skip; i++)
            if (!strcmp(skip[i].file, chave)) {
                dup = 1;
                break;
            }
        if (dup)
            continue;                /* a rodada atual vence */
        tile = malloc((size_t)w * (size_t)h * 4u);
        if (!tile)
            continue;
        for (yy = 0; yy < h; yy++)
            for (xx = 0; xx < w; xx++)
                tile[(size_t)yy * (size_t)w + (size_t)xx] =
                    rgba[(size_t)(y * k + yy * k) * (size_t)aw +
                         (size_t)(x * k + xx * k)];
        snprintf(src[n].file, sizeof src[n].file, "%s", chave);
        snprintf(src[n].dir, sizeof src[n].dir, "%s", pasta);
        src[n].rgba = tile;
        src[n].w = w;
        src[n].h = h;
        n++;
    }
    fclose(f);
    free(rgba);
    return n;
}

static int tile_index(const Vdp *v, uint16_t pattern, int x, int y);

/* Extrai o tile 8x8 da chave (VRAM/CRAM), igual ao `vdp_hd_tex_dump_flush`. */
static uint32_t *atlas_tile_from_vdp(const Vdp *v, uint32_t key, int *w, int *h) {
    uint16_t pattern = (uint16_t)(key & 0x7FF);
    uint8_t pal = (uint8_t)((key >> 11) & 3);
    uint8_t flip = (uint8_t)((key >> 13) & 3);
    uint32_t *rgba = malloc(64u * 4u);
    int x, y;

    if (!rgba)
        return NULL;
    for (y = 0; y < 8; y++) {
        for (x = 0; x < 8; x++) {
            int sx = (flip & 1) ? 7 - x : x;
            int sy = (flip & 2) ? 7 - y : y;
            int idx = tile_index(v, pattern, sx, sy);
            rgba[y * 8 + x] = idx
                ? vdp_cram_rgb(v, (uint16_t)(pal * 16 + idx)) : 0u;
        }
    }
    *w = *h = 8;
    return rgba;
}

int vdp_hd_atlas_build_seen(const Vdp *v, const char *out_png,
                            const char *out_png4x, const char *out_keys,
                            const char *merge_png, const char *merge_keys,
                            const char *pasta) {
    AtlasSrc *src;
    AtlasTile *tiles;
    AtlasKeyRec *recs;
    int cap, n_src = 0, n_seen, n_tiles = 0, n_recs = 0, i, n;

    if (!v || !out_png || !out_keys)
        return 0;
    cap = ATLAS_MAX_RECS + 2048;
    src = calloc((size_t)cap, sizeof *src);
    tiles = calloc(ATLAS_MAX_TILES, sizeof *tiles);
    recs = calloc(ATLAS_MAX_RECS, sizeof *recs);
    if (!src || !tiles || !recs) {
        free(src);
        free(tiles);
        free(recs);
        return 0;
    }
    for (i = 0; i < v->hd_seen_n && n_src < cap; i++) {
        uint32_t key = v->hd_seen[i];
        int w = 0, h = 0;
        uint32_t *tile = atlas_tile_from_vdp(v, key, &w, &h);
        if (!tile)
            break;
        hd_name(src[n_src].file, sizeof src[n_src].file,
                (uint16_t)(key & 0x7FF), (uint8_t)((key >> 11) & 3),
                (uint8_t)((key >> 13) & 3),
                hd_pattern_hash(v, (uint16_t)(key & 0x7FF)),
                hd_cram_hash_calc(v, (uint8_t)((key >> 11) & 3)));
        snprintf(src[n_src].dir, sizeof src[n_src].dir, "%s",
                 pasta ? pasta : "");
        src[n_src].rgba = tile;
        src[n_src].w = w;
        src[n_src].h = h;
        n_src++;
    }
    n_seen = n_src;
    if (merge_png && merge_keys)
        n_src += atlas_merge_existing(merge_png, merge_keys, src + n_src,
                                      cap - n_src, src, n_seen);
    if (!n_src) {
        free(src);
        free(tiles);
        free(recs);
        return 0;
    }
    qsort(src, (size_t)n_src, sizeof *src, atlas_src_cmp);
    for (i = 0; i < n_src; i++)
        atlas_add_src(tiles, &n_tiles, recs, &n_recs, &src[i]);
    for (i = 0; i < n_src; i++)
        free(src[i].rgba);
    free(src);
    if (!n_tiles) {
        free(tiles);
        free(recs);
        return 0;
    }
    n = atlas_layout_write(out_png, out_keys, 1, 0, tiles, n_tiles, recs,
                           n_recs);
    if (n > 0 && out_png4x)
        atlas_layout_write(out_png4x, out_keys, 4, 0, tiles, n_tiles, recs,
                           n_recs);
    for (i = 0; i < n_tiles; i++)
        free(tiles[i].rgba);
    free(tiles);
    free(recs);
    return n;
}

/* ---- dump das chaves vistas ---------------------------------------------- */

void vdp_hd_tex_dump_begin(Vdp *v) {
    if (!v) return;
    v->hd_dump_on = 1;
    v->hd_dump_spr = 0;
    v->hd_seen_n = 0;
}

/* --dump-chars: coleta SÓ as chaves de sprite e acumula entre quadros. */
void vdp_hd_chars_dump_begin(Vdp *v) {
    if (!v) return;
    v->hd_dump_on = 1;
    v->hd_dump_spr = 1;
    v->hd_seen_spr_n = 0;
}

int vdp_hd_chars_dump_count(const Vdp *v) {
    return v ? v->hd_seen_spr_n : 0;
}

/* Índice de paleta do pixel (x,y) do bloco `pattern` (sem flip). */
static int tile_index(const Vdp *v, uint16_t pattern, int x, int y) {
    uint32_t pa = ((uint32_t)(pattern & 0x7FF) << 5) + (uint32_t)y * 4u;
    uint8_t b = v->vram[(pa + (uint32_t)(x >> 1)) & 0xFFFF];
    return (x & 1) ? (b & 0x0F) : (b >> 4);
}

int vdp_hd_tex_dump_flush(Vdp *v, const char *dir, const char *rom_path) {
    FILE *keys;
    char path[1024], name[64];
    int i, n = 0;
    int spr = v ? v->hd_dump_spr : 0;
    uint32_t *seen = v ? (spr ? v->hd_seen_spr : v->hd_seen) : NULL;
    int seen_n = v ? (spr ? v->hd_seen_spr_n : v->hd_seen_n) : 0;

    if (!v || !dir)
        return 0;
    v->hd_dump_on = 0;
    v->hd_dump_spr = 0;
#ifdef _WIN32
    {
        char cmd[1200];
        snprintf(cmd, sizeof cmd, "if not exist \"%s\" mkdir \"%s\"", dir, dir);
        if (system(cmd) != 0) { /* o fopen abaixo falha se não der */ }
    }
#endif
    snprintf(path, sizeof path, "%s/keys.txt", dir);
    keys = fopen(path, "wb");
    if (keys) {
        if (spr)
            fprintf(keys, "# SPRITES dos personagens do Golden Axe (--dump-chars)\n");
        else
            fprintf(keys, "# pacote de texturas HD do Golden Axe (port descompilado)\n");
        fprintf(keys, "# formato: p<hex do padrao>_pal<linha 0-3>_f<flip>[_y<linha 0-7>].png\n");
        fprintf(keys, "# flip: bit0 = horizontal, bit1 = vertical (o PNG ja sai como aparece)\n");
        fprintf(keys, "# o PNG pode ser 8x8 (nativo) ou maior (ex.: 32x32); alfa 0 deixa o pixel do VDP\n");
        if (spr)
            fprintf(keys, "# edite o PNG e rode com --hd-tex <esta pasta> para o override\n");
        if (rom_path)
            fprintf(keys, "# origem: %s\n", rom_path);
        fprintf(keys, "#\n");
    }
    for (i = 0; i < seen_n; i++) {
        uint32_t key = seen[i];
        uint16_t pattern = (uint16_t)(key & 0x7FF);
        uint8_t pal = (uint8_t)((key >> 11) & 3);
        uint8_t flip = (uint8_t)((key >> 13) & 3);
        uint32_t rgba[64];
        int x, y;
        for (y = 0; y < 8; y++) {
            for (x = 0; x < 8; x++) {
                int sx = (flip & 1) ? 7 - x : x;
                int sy = (flip & 2) ? 7 - y : y;
                int idx = tile_index(v, pattern, sx, sy);
                rgba[y * 8 + x] =
                    idx ? vdp_cram_rgb(v, (uint16_t)(pal * 16 + idx)) : 0u;
            }
        }
        /* O hash do conteúdo e o da CRAM entram no nome: o loader só aplica o
         * override quando a VRAM ainda tem aquele conteúdo e a linha de paleta
         * ainda é aquela (padrão animado/recolorido = quadro certo). */
        hd_name(name, sizeof name, pattern, pal, flip,
                hd_pattern_hash(v, pattern), hd_cram_hash_calc(v, pal));
        snprintf(path, sizeof path, "%s/%s", dir, name);
        if (ga_png_write_rgba(path, rgba, 8, 8))
            n++;
    }
    /* keys.txt lista o diretório inteiro (todas as cenas já despejadas) */
    if (keys) {
        DIR *d = opendir(dir);
        struct dirent *e;
        if (d) {
            while ((e = readdir(d)) != NULL) {
                unsigned pattern, pal, flip, row = 0xFF;
                int got;
                if (e->d_name[0] != 'p')
                    continue;
                got = sscanf(e->d_name, "p%x_pal%u_f%u_y%u.png", &pattern, &pal,
                             &flip, &row);
                if (got < 3)
                    continue;
                fprintf(keys, "%s\tpadrao=$%03X paleta=%u flip=%u%s\n",
                        e->d_name, pattern, pal, flip,
                        got == 4 ? " (linha)" : "");
            }
            closedir(d);
        }
        fclose(keys);
    }
    if (spr)
        v->hd_seen_spr_n = 0;
    return n;
}

/* --dump-magic: além dos sprites, despeja os padrões de PLANO acumulados na
 * janela (a magia de tela cheia do Golden Axe é desenhada no plano A como
 * bloco de VRAM, não como sprite). Mesmo caminho do flush normal, só força a
 * lista de planos (`hd_seen`), que o --dump-chars já vinha enchendo. */
int vdp_hd_tex_dump_flush_planes(Vdp *v, const char *dir)
{
    if (!v)
        return 0;
    v->hd_dump_spr = 0;
    return vdp_hd_tex_dump_flush(v, dir, NULL);
}

/* ---- sprite composto: varredura, montagem e recorte ----------------------- */

int vdp_sprite_scan(const Vdp *v, VdpSprite *out, int max)
{
    const uint32_t st = sprite_base(v);
    int sidx = 0, guard = 0, n = 0;

    if (!v || !out || max <= 0)
        return 0;
    /* Mesma cadeia de links do render; aqui a lista é a do QUADRO inteiro
     * (não só a de uma linha). Só entram os sprites que tocam a tela de
     * 320x224, com uma margem de 32 px para os que estão entrando/saindo. */
    while (sidx < (int)VDP_MAX_SPRITES && guard++ < (int)VDP_MAX_SPRITES) {
        const uint32_t e = st + (uint32_t)sidx * 8u;
        const int sy = (rd_word_le(v, e) & 0x1FF) - 128;
        const uint16_t w1 = rd_word_le(v, e + 2);
        const uint16_t attr = rd_word_le(v, e + 4);
        const int sx = (rd_word_le(v, e + 6) & 0x1FF) - 128;
        const int vsz = ((w1 >> 8) & 3) + 1;
        const int hsz = ((w1 >> 10) & 3) + 1;
        const int W = hsz * 8, H = vsz * 8;

        if (n < max && sx + W > -32 && sx < 352 && sy + H > -32 && sy < 256) {
            VdpSprite *s = &out[n++];
            s->x = sx;
            s->y = sy;
            s->w = W;
            s->h = H;
            s->index = (uint8_t)sidx;
            s->hsz = (uint8_t)hsz;
            s->vsz = (uint8_t)vsz;
            s->pattern = (uint16_t)(attr & 0x7FF);
            s->pal = (uint8_t)((attr >> 13) & 3);
            s->flip = (uint8_t)((attr >> 11) & 3);
            s->prio = (uint8_t)((attr >> 15) & 1);
        }
        {
            const uint32_t link = (uint32_t)v->vram[(e + 3u) & 0xFFFFu] & 0x7Fu;
            if (link == 0 || link == (uint32_t)sidx)
                break;
            sidx = (int)link;
        }
    }
    return n;
}

int vdp_sprite_compose(const Vdp *v, const VdpSprite *s, uint32_t **out,
                       int *w, int *h)
{
    int dx, dy;

    if (!v || !s || !out || s->w <= 0 || s->h <= 0)
        return 0;
    *out = calloc((size_t)s->w * (size_t)s->h, 4u);
    if (!*out)
        return 0;
    for (dy = 0; dy < s->h; dy++) {
        for (dx = 0; dx < s->w; dx++) {
            /* posição de TELA -> pixel do padrão (o flip é do sprite inteiro,
             * como no render; a célula sai da posição já espelhada) */
            int px = (s->flip & 1) ? s->w - 1 - dx : dx;
            int py = (s->flip & 2) ? s->h - 1 - dy : dy;
            uint16_t pat = (uint16_t)((s->pattern +
                                       (uint16_t)((px >> 3) * s->vsz) +
                                       (uint16_t)(py >> 3)) & 0x7FF);
            (*out)[(size_t)dy * (size_t)s->w + (size_t)dx] =
                vdp_tile_pixel_rgba(v, pat, s->pal, 0, px & 7, py & 7);
        }
    }
    if (w) *w = s->w;
    if (h) *h = s->h;
    return 1;
}

int vdp_sprite_tiles(const Vdp *v, const VdpSprite *s, VdpSpriteTile *out,
                     int max)
{
    int tx, ty, n = 0;

    if (!v || !s || !out)
        return 0;
    for (ty = 0; ty < s->vsz; ty++) {
        for (tx = 0; tx < s->hsz; tx++) {
            int px = tx * 8, py = ty * 8;
            uint16_t pat;
            int bx, by;
            if (n >= max)
                return n;
            if (s->flip & 1) px = s->w - 8 - px;
            if (s->flip & 2) py = s->h - 8 - py;
            pat = (uint16_t)((s->pattern + (uint16_t)((px >> 3) * s->vsz) +
                              (uint16_t)(py >> 3)) & 0x7FF);
            out[n].x = tx * 8;
            out[n].y = ty * 8;
            out[n].pattern = pat;
            out[n].pal = s->pal;
            out[n].flip = s->flip;
            out[n].hash = hd_pattern_hash(v, pat);
            out[n].cram = hd_cram_hash_calc(v, s->pal);
            /* máscara do PRÓPRIO padrão, na orientação de TELA da célula (é a
             * mesma que o sprite_split recorta): o pixel do bloco (bx,by) vem
             * do padrão na posição (px&7,py&7) já resolvida pelo flip. */
            out[n].mask = 0;
            for (by = 0; by < 8; by++)
                for (bx = 0; bx < 8; bx++) {
                    int sx = tx * 8 + bx, sy = ty * 8 + by, sp2;
                    if (s->flip & 1) sx = s->w - 1 - sx;
                    if (s->flip & 2) sy = s->h - 1 - sy;
                    sp2 = (s->pattern + (sx >> 3) * s->vsz + (sy >> 3)) & 0x7FF;
                    if (tile_index(v, (uint16_t)sp2, sx & 7, sy & 7))
                        out[n].mask |= 1ull << (by * 8 + bx);
                }
            n++;
        }
    }
    return n;
}

/* ---- componentes conexas dos sprites (rede de segurança do dump) ----------
 * O agrupamento por proximidade pode colar sprites de OUTRO ator na figura
 * (ex.: o pé do sprite no ar fica perto da cabeça de um inimigo). Estas
 * funções dão o corte fino: separam os sprites em componentes conexas (caixas
 * que se tocam com folga `gap` px) e apontam o componente principal — o que
 * contém a âncora (pé do ator) ou, sem âncora, o de maior área (a paleta
 * dominante do grupo é o desempate). O dump usa isso para descartar ilhas
 * desconectadas; ver sprite_group_prune em src/host/main_intro.c. */

static int spr_touch(const VdpSprite *a, const VdpSprite *b, int gap)
{
    return a->x - gap <= b->x + b->w - 1 &&
           b->x - gap <= a->x + a->w - 1 &&
           a->y - gap <= b->y + b->h - 1 &&
           b->y - gap <= a->y + a->h - 1;
}

static int spr_has_point(const VdpSprite *s, int x, int y, int gap)
{
    return x >= s->x - gap && x <= s->x + s->w - 1 + gap &&
           y >= s->y - gap && y <= s->y + s->h - 1 + gap;
}

int vdp_sprite_components(const VdpSprite *sp, int n, int gap, int *comp)
{
    int i, j, k, next = 0;

    if (!sp || !comp || n <= 0)
        return 0;
    for (i = 0; i < n; i++)
        comp[i] = -1;
    for (i = 0; i < n; i++) {
        int changed = 1;
        if (comp[i] >= 0)
            continue;
        comp[i] = next;
        while (changed) {               /* fecha o componente em cadeia */
            changed = 0;
            for (j = 0; j < n; j++) {
                if (comp[j] >= 0)
                    continue;
                for (k = 0; k < n; k++)
                    if (comp[k] == next && spr_touch(&sp[j], &sp[k], gap)) {
                        comp[j] = next;
                        changed = 1;
                        break;
                    }
            }
        }
        next++;
    }
    return next;
}

int vdp_sprite_main_component(const VdpSprite *sp, int n, int gap, int anc_x,
                              int anc_y, uint8_t *keep)
{
    int comp[VDP_MAX_SPRITES];
    int pal_count[4] = { 0, 0, 0, 0 };
    int pal_dom = 0, nc, i, j, best = -1, best_score = -1, nk = 0;
    const int has_anchor = (anc_x > -16384 && anc_y > -16384);

    if (!sp || !keep || n <= 0 || n > (int)VDP_MAX_SPRITES)
        return 0;
    memset(keep, 0, (size_t)n);
    nc = vdp_sprite_components(sp, n, gap, comp);
    if (nc <= 0)
        return 0;
    for (i = 0; i < n; i++)
        if (sp[i].pal < 4)
            pal_count[sp[i].pal]++;
    for (i = 1; i < 4; i++)
        if (pal_count[i] > pal_count[pal_dom])
            pal_dom = i;
    for (i = 0; i < nc; i++) {
        int area = 0, npal = 0, anc = 0, score;
        for (j = 0; j < n; j++) {
            if (comp[j] != i)
                continue;
            area += sp[j].w * sp[j].h;
            if (sp[j].pal == pal_dom)
                npal++;
            if (has_anchor && spr_has_point(&sp[j], anc_x, anc_y, gap))
                anc = 1;
        }
        /* a âncora domina; a área decide; a paleta dominante desempata */
        score = (anc ? (1 << 28) : 0) + area + npal * 256;
        if (score > best_score) {
            best_score = score;
            best = i;
        }
    }
    for (j = 0; j < n; j++)
        if (comp[j] == best) {
            keep[j] = 1;
            nk++;
        }
    return nk;
}

/* ---- componentes conexas PIXEL a pixel da figura composta -----------------
 * O corte por caixas de sprite (`vdp_sprite_main_component`) não separa o que
 * a figura mostra separado: duas caixas podem se tocar com folga 3 px e os
 * PIXELS não (foi o salto da Tyris, com a cabeça e o martelo do inimigo na
 * mesma caixa do corpo). Aqui o rótulo é por pixel opaco, com folga `gap` px
 * em Chebyshev (8-conectado + dilatação): peças a até `gap` px viram o mesmo
 * componente (a espada/rastro do efeito cola no corpo), peças distantes
 * (outro ator) ficam ilhas e são descartadas por `vdp_sprite_mask_main`. */

int vdp_sprite_rgba_components(const uint32_t *rgba, int w, int h, int gap,
                               int *label)
{
    int *stack;
    int i, nc = 0;

    if (!rgba || !label || w <= 0 || h <= 0 || gap < 0)
        return 0;
    if (gap > 8)
        gap = 8;
    for (i = 0; i < w * h; i++)
        label[i] = -1;
    stack = malloc((size_t)w * (size_t)h * sizeof *stack);
    if (!stack)
        return 0;
    for (i = 0; i < w * h; i++) {
        int sp = 0;
        if (((rgba[i] >> 24) & 0xFF) == 0 || label[i] >= 0)
            continue;
        label[i] = nc;
        stack[sp++] = i;
        while (sp > 0) {
            int p = stack[--sp];
            int px = p % w, py = p / w, dx, dy;
            for (dy = -gap; dy <= gap; dy++)
                for (dx = -gap; dx <= gap; dx++) {
                    int qx = px + dx, qy = py + dy, q;
                    if (qx < 0 || qx >= w || qy < 0 || qy >= h)
                        continue;
                    q = qy * w + qx;
                    if (label[q] >= 0 || ((rgba[q] >> 24) & 0xFF) == 0)
                        continue;
                    label[q] = nc;
                    stack[sp++] = q;
                }
        }
        nc++;
    }
    free(stack);
    return nc;
}

int vdp_sprite_mask_main(const uint32_t *rgba, int w, int h, int gap,
                         int anc_x, int anc_y, uint8_t *mask)
{
    int *label, *count;
    int i, nc, best, kept = 0;
    const int has_anchor = (anc_x > -16384 && anc_y > -16384);

    if (!rgba || !mask || w <= 0 || h <= 0)
        return 0;
    label = malloc((size_t)w * (size_t)h * sizeof *label);
    if (!label)
        return 0;
    nc = vdp_sprite_rgba_components(rgba, w, h, gap, label);
    if (nc <= 0) {
        free(label);
        return 0;
    }
    count = calloc((size_t)nc, sizeof *count);
    if (!count) {
        free(label);
        return 0;
    }
    for (i = 0; i < w * h; i++)
        if (label[i] >= 0)
            count[label[i]]++;
    if (has_anchor && anc_x >= 0 && anc_x < w && anc_y >= 0 && anc_y < h &&
        label[anc_y * w + anc_x] >= 0) {
        best = label[anc_y * w + anc_x];
    } else {
        best = 0;
        for (i = 1; i < nc; i++)
            if (count[i] > count[best])
                best = i;
    }
    for (i = 0; i < w * h; i++) {
        int keep = (label[i] == best && ((rgba[i] >> 24) & 0xFF) != 0);
        mask[i] = (uint8_t)keep;
        kept += keep;
    }
    free(count);
    free(label);
    return kept;
}

/* ---- pacote por personagem (--hd-char) ----------------------------------- */

const char *vdp_hd_char_name(int idx)
{
    static const char *nomes[3] = { "ax", "tyris", "gilius" };
    return (idx >= 0 && idx < 3) ? nomes[idx] : NULL;
}

int vdp_hd_char_parse(const char *s)
{
    if (!s || !*s)
        return -1;
    if (!strcmp(s, "auto"))
        return 3;
    if ((s[0] >= '0' && s[0] <= '2') && !s[1])
        return s[0] - '0';
    return -1;
}

const char *vdp_sprite_actor_folder(const char *personagem)
{
    if (!personagem || !*personagem)
        return "hud";
    if (!strcmp(personagem, "ax") || !strcmp(personagem, "tyris") ||
        !strcmp(personagem, "gilius"))
        return personagem;
    if (!strncmp(personagem, "inim", 4))
        return "inimigos";
    return "hud";
}

int vdp_sprite_split_tiles(const uint32_t *edited, int w, int h, int k,
                           const VdpSpriteTile *tiles, int ntiles,
                           const char *dir)
{
    int i, n = 0;

    if (!edited || !tiles || !dir || k < 1)
        return 0;
    for (i = 0; i < ntiles; i++) {
        const VdpSpriteTile *t = &tiles[i];
        const int cw = 8 * k, ch = 8 * k;
        const int x0 = t->x * k, y0 = t->y * k;
        uint32_t *cell;
        char path[1200], name[64];
        int yy;

        if (x0 < 0 || y0 < 0 || x0 + cw > w || y0 + ch > h)
            continue;
        cell = malloc((size_t)cw * (size_t)ch * 4u);
        if (!cell)
            continue;
        for (yy = 0; yy < ch; yy++)
            memcpy(cell + (size_t)yy * (size_t)cw,
                   edited + (size_t)(y0 + yy) * (size_t)w + (size_t)x0,
                   (size_t)cw * 4u);
        hd_name(name, sizeof name, t->pattern, t->pal, t->flip, t->hash,
                t->cram);
        snprintf(path, sizeof path, "%s/%s", dir, name);
        if (ga_png_write_rgba(path, cell, cw, ch))
            n++;
        free(cell);
    }
    return n;
}

/* ---- fundo em PNG único por cena (opcional) ------------------------------ */

void vdp_hd_bg_clear(Vdp *v)
{
    if (!v) return;
    free(v->bg_rgba);
    v->bg_rgba = NULL;
    v->bg_w = v->bg_h = 0;
    v->bg_world_w = v->bg_world_h = 0;
    v->bg_scale = 1;
}

int vdp_hd_bg_load(Vdp *v, const char *path)
{
    uint32_t *rgba = NULL;
    int w = 0, h = 0;

    if (!v || !path)
        return 0;
    if (!ga_png_read_rgba(path, &rgba, &w, &h) || w <= 0 || h <= 0) {
        vdp_hd_bg_clear(v);
        return 0;
    }
    vdp_hd_bg_clear(v);
    v->bg_rgba = rgba;
    v->bg_w = w;
    v->bg_h = h;
    return 1;
}

/* Deriva o fator inteiro do PNG vs. o mundo exportado (o host conhece o
 * tamanho real — ver `--dump-bg`). Um PNG 4x (ex.: 6144x896 para um mundo
 * 1536x224) é amostrado como `px * 4`, ou seja, reduzido ao mundo sem
 * esticar/zoom e mantendo o alinhamento da câmera. O fator é o MENOR entre
 * largura e altura (aspect preservado); PNG menor que o mundo fica 1:1. */
void vdp_hd_bg_set_world(Vdp *v, int w, int h)
{
    int fx, fy;
    if (!v) return;
    v->bg_world_w = (w > 0) ? w : 0;
    v->bg_world_h = (h > 0) ? h : 0;
    v->bg_scale = 1;
    if (!v->bg_rgba || w <= 0 || h <= 0)
        return;
    fx = v->bg_w / w;
    fy = v->bg_h / h;
    if (fx >= 1 && fy >= 1) {
        int k = (fx < fy) ? fx : fy;
        v->bg_scale = (k >= 1) ? k : 1;
    }
}

int vdp_hd_bg_scale(const Vdp *v) { return v ? v->bg_scale : 1; }

void vdp_set_bg_filter(Vdp *v, int on) { if (v) v->bg_filter = on ? 1 : 0; }
int  vdp_bg_filter(const Vdp *v) { return (v && v->bg_filter) ? 1 : 0; }

/* Filtro das texturas HD (tiles de plano, atlas e sprites): mesmo critério do
 * fundo. Desligado força nearest (--hd-nearest); sem pacote HD o render nem
 * entra na amostra (paridade byte a byte com o console). */
void vdp_set_hd_filter(Vdp *v, int on) { if (v) v->hd_filter = on ? 1 : 0; }
int  vdp_hd_filter(const Vdp *v) { return (v && v->hd_filter) ? 1 : 0; }

void vdp_set_out_scale(Vdp *v, int scale)
{
    if (!v) return;
    if (scale < 1) scale = 1;
    if (scale > 16) scale = 16;
    v->out_scale = scale;
}

int vdp_out_scale(const Vdp *v)
{
    return (v && v->out_scale > 0) ? v->out_scale : 1;
}

int vdp_hd_bg_world(const Vdp *v, int *w, int *h)
{
    if (w) *w = v ? v->bg_world_w : 0;
    if (h) *h = v ? v->bg_world_h : 0;
    return (v && v->bg_world_w > 0) ? 1 : 0;
}

void vdp_set_wide(Vdp *v, int extra) { if (v) v->wide_extra = (extra > 0) ? extra : 0; }
int  vdp_wide(const Vdp *v) { return v ? v->wide_extra : 0; }

void vdp_set_world(Vdp *v, int w, int h) {
    if (!v) return;
    v->world_w = (w > 0) ? w : 0;
    v->world_h = (h > 0) ? h : 0;
}
void vdp_world(const Vdp *v, int *w, int *h) {
    if (w) *w = v ? v->world_w : 0;
    if (h) *h = v ? v->world_h : 0;
}

int vdp_hd_bg_on(const Vdp *v) { return (v && v->bg_rgba) ? 1 : 0; }

void vdp_hd_bg_set_planes(Vdp *v, int mask) { if (v) v->bg_planes = mask & 3; }

void vdp_hd_sky_stage1_set(Vdp *v, int on, uint32_t tick)
{
    if (!v) return;
    v->hd_sky_stage1 = on ? 1 : 0;
    v->hd_sky_tick = tick;
}

/* Disco suave inteiro (0..255), sem ponto flutuante: usado para as nuvens
 * discretas da primeira fase. A camada é desenhada ANTES dos planos, portanto
 * o PNG HD do cenário cobre as nuvens onde há árvores, muralhas ou chão. */
static int hd_sky_disc(int x, int y, int cx, int cy, int rx, int ry)
{
    int dx = x - cx, dy = y - cy;
    int d;
    if (dx < -rx || dx > rx || dy < -ry || dy > ry) return 0;
    d = (dx * dx * 255) / (rx * rx) + (dy * dy * 255) / (ry * ry);
    if (d >= 255) return 0;
    return 255 - d;
}

/* Céu HD do Stage 1: azul suave e três bancos de nuvem que atravessam a tela.
 * A posição em pixels usa o contador de VBlank; 1 ciclo dura cerca de 16 s. */
static uint32_t hd_stage1_sky_sample(const Vdp *v, int x, int y)
{
    int top, a = 0, i;
    static const int cloud_x[] = { 180, 480, 780 };
    static const int cloud_y[] = { 30, 58, 25 };

    if (!v->hd_sky_stage1 || y < 0 || y >= 118) return 0;
    top = 170 - (y * 42 / 118);
    /* nuvens movem para a esquerda; o módulo dá continuidade fora da tela */
    x = (x + (int)(v->hd_sky_tick / 3u)) % 960;
    if (x < 0) x += 960;
    for (i = 0; i < 3; i++) {
        int cx = cloud_x[i], cy = cloud_y[i];
        int q;
        q = hd_sky_disc(x, y, cx - 22, cy + 5, 30, 10);
        if (q > a) a = q;
        q = hd_sky_disc(x, y, cx + 4, cy - 2, 38, 16);
        if (q > a) a = q;
        q = hd_sky_disc(x, y, cx + 37, cy + 4, 28, 11);
        if (q > a) a = q;
    }
    /* azul com gradiente; a nuvem branca recebe borda translúcida natural */
    {
        uint32_t sky = 0xFF000000u | ((uint32_t)(95 + top / 3) << 16) |
                       ((uint32_t)(185 + top / 3) << 8) | 235u;
        if (a > 0) {
            int ca = 80 + a * 150 / 255;
            uint32_t cloud = ((uint32_t)ca << 24) | 0x00F8FCFFu;
            return rgba_over(cloud, sky);
        }
        return sky;
    }
}

void vdp_hd_bg_size(const Vdp *v, int *w, int *h)
{
    if (w) *w = v ? v->bg_w : 0;
    if (h) *h = v ? v->bg_h : 0;
}

/* Divisão com piso (o C trunca para zero; aqui precisamos do piso real para
 * coordenadas negativas de hscroll). */
static int bg_floor_div(int a, int b)
{
    int q = a / b, r = a % b;
    if (r != 0 && ((r < 0) != (b < 0)))
        q--;
    return q;
}

/* Amostra o PNG do fundo no pixel de SAÍDA. (px,py) = coordenada de plano do
 * pixel base (as mesmas da tabela de nomes: px = x − hscroll, py = y + vsram);
 * (rx,ry) = subpixel dentro do pixel base (0..S-1); S = escala de saída.
 *
 * - fator F <= S (1:1 ou ampliação): nearest no centro do pixel de saída. Com
 *   F == S a amostra cai exatamente no pixel do PNG (1:1, 0 px de diferença);
 * - fator F > S (ex.: PNG 6x numa saída 4x): box average por cobertura. Cada
 *   pixel do PNG sob o pixel de saída entra com o peso da área coberta — o
 *   detalhe do upscale de IA vira média em vez de o nearest pular 1 de cada
 *   N pixels. A cor é a média pré-multiplicada pelo alfa (não puxa o RGB dos
 *   pixels transparentes) e o resultado só é opaco se a cobertura opaca passar
 *   de metade (senão o pixel cai no VDP, como no alfa 0 do nearest).
 *   `vdp_set_bg_filter(0)` força nearest também nesse caso (A/B da prova).
 *
 * Repetição (módulo) nas bordas, como uma tira de mundo; 1 quando o pixel é
 * opaco (alfa != 0). */
static int bg_sample(const Vdp *v, int px, int py, int rx, int ry, int S,
                     uint32_t *out)
{
    int F, x0, x1, y0, y1, jx, jy;
    uint64_t sr = 0, sg = 0, sb = 0, sa = 0, sw = 0;

    if (!v->bg_rgba || v->bg_w <= 0 || v->bg_h <= 0)
        return 0;
    F = v->bg_scale;
    if (F < 1)
        F = 1;
    if (S < 1)
        S = 1;
    if (F == S) {
        /* Caso normal do pacote atual (fundo 4x em saída 4x). A fórmula
         * genérica abaixo faz divisões para cada subpixel; aqui a coordenada
         * já é exatamente px*F+rx. Os laços substituem o módulo caro e os
         * deslocamentos nunca passam de uma volta no mapa durante o jogo. */
        int sx = px * F + rx;
        int sy = py * F + ry;
        while (sx < 0) sx += v->bg_w;
        while (sx >= v->bg_w) sx -= v->bg_w;
        while (sy < 0) sy += v->bg_h;
        while (sy >= v->bg_h) sy -= v->bg_h;
        *out = v->bg_rgba[(size_t)sy * (size_t)v->bg_w + (size_t)sx];
        return ((*out >> 24) & 0xFF) != 0;
    }
    if (F <= S || !v->bg_filter) {
        /* nearest no centro do pixel de saída: em F == S dá px*F + rx */
        int bx = bg_floor_div((2 * (px * S + rx) + 1) * F, 2 * S);
        int by = bg_floor_div((2 * (py * S + ry) + 1) * F, 2 * S);
        int sx = bx % v->bg_w; if (sx < 0) sx += v->bg_w;
        int sy = by % v->bg_h; if (sy < 0) sy += v->bg_h;
        *out = v->bg_rgba[(size_t)sy * (size_t)v->bg_w + (size_t)sx];
        return ((*out >> 24) & 0xFF) != 0;
    }
    /* box average: intervalo coberto em unidades de 1/S pixel do PNG */
    x0 = (px * S + rx) * F;
    x1 = x0 + F;
    y0 = (py * S + ry) * F;
    y1 = y0 + F;
    for (jx = bg_floor_div(x0, S); jx <= bg_floor_div(x1 - 1, S); jx++) {
        int lox = (x0 > jx * S) ? x0 : jx * S;
        int hix = (x1 < (jx + 1) * S) ? x1 : (jx + 1) * S;
        int wx = hix - lox, sx;
        if (wx <= 0)
            continue;
        sx = jx % v->bg_w; if (sx < 0) sx += v->bg_w;
        for (jy = bg_floor_div(y0, S); jy <= bg_floor_div(y1 - 1, S); jy++) {
            int loy = (y0 > jy * S) ? y0 : jy * S;
            int hiy = (y1 < (jy + 1) * S) ? y1 : (jy + 1) * S;
            int wy = hiy - loy, sy;
            uint32_t c;
            int a;
            if (wy <= 0)
                continue;
            sy = jy % v->bg_h; if (sy < 0) sy += v->bg_h;
            c = v->bg_rgba[(size_t)sy * (size_t)v->bg_w + (size_t)sx];
            a = (int)((c >> 24) & 0xFF);
            sr += (uint64_t)((c >> 16) & 0xFF) * (uint64_t)a *
                  (uint64_t)(wx * wy);
            sg += (uint64_t)((c >> 8) & 0xFF) * (uint64_t)a *
                  (uint64_t)(wx * wy);
            sb += (uint64_t)(c & 0xFF) * (uint64_t)a * (uint64_t)(wx * wy);
            sa += (uint64_t)a * (uint64_t)(wx * wy);
            sw += (uint64_t)(wx * wy);
        }
    }
    if (sa == 0 || sw == 0)
        return 0;
    if (sa * 2 < sw * 128)          /* cobertura opaca < 50%: cai no VDP */
        return 0;
    *out = 0xFF000000u | ((uint32_t)(sr / sa) << 16) |
           ((uint32_t)(sg / sa) << 8) | (uint32_t)(sb / sa);
    return 1;
}

uint32_t vdp_tile_pixel_rgba(const Vdp *v, uint16_t pattern, uint8_t pal,
                             uint8_t flip, int x, int y)
{
    int sx = (flip & 1) ? 7 - x : x;
    int sy = (flip & 2) ? 7 - y : y;
    uint32_t pa = ((uint32_t)(pattern & 0x7FF) << 5) + (uint32_t)sy * 4u;
    uint8_t b = v->vram[(pa + (uint32_t)(sx >> 1)) & 0xFFFF];
    int idx = (sx & 1) ? (b & 0x0F) : (b >> 4);
    return idx ? vdp_cram_rgb(v, (uint16_t)(((pal & 3) * 16) + idx)) : 0u;
}

/* Lê o pixel (px,py) de um plano/janela e devolve a cor do VDP, a prioridade,
 * se o pixel é opaco e as coordenadas de plano para a amostra do fundo
 * (`out_bg` = 1 quando o fundo em PNG pode atuar neste plano). A textura HD da
 * célula (se houver) sai resolvida em `out_cell` — a amostra por subpixel é
 * feita em `vdp_render` (box average quando S < fator da textura), o que deixa
 * a opacidade variar dentro do pixel base como no fundo. */
static uint32_t plane_pixel_color(const Vdp *v, uint32_t nametable, int px, int py,
                                  int nx, int ny, int bg_plane, int *out_prio,
                                  int *out_op, int *out_bg,
                                  int *out_bpx, int *out_bpy, HdCell *out_cell, int restore_world) {
    int cx = ((px >> 3) % nx + nx) % nx;
    int cy = ((py >> 3) % ny + ny) % ny;
    uint16_t e = rd_word_le(v, nametable + (uint32_t)(cy * nx + cx) * 2u);
    /* Em área extra, a VRAM pode conter uma caixa de diálogo que o console
     * não mostraria. No visual original reconstrói o tile do próprio mapa. */
    if (restore_world && v->bg_expect && v->bg_expect_w > 0 && v->bg_expect_h > 0) {
        int wx = ((px >> 3) % v->bg_expect_w + v->bg_expect_w) % v->bg_expect_w;
        int wy = ((py >> 3) % v->bg_expect_h + v->bg_expect_h) % v->bg_expect_h;
        e = v->bg_expect[wy * v->bg_expect_w + wx];
    }
    int dx = px & 7, dy = py & 7;                    /* posição na TELA (p/ o PNG) */
    int x = dx, y = dy;                              /* pixel do padrão (p/ a VRAM) */
    int pal, prio;

    out_cell->tex = NULL;
    out_cell->dx = dx;
    out_cell->dy = dy;
    if (bg_plane == 1 && v->pa_hide_on && !v->objhd_off &&
        v->pa_hide[(cy * nx + cx) & 8191]) {        /* explosão desenhada inteira */
        *out_bg = 0; *out_bpx = px; *out_bpy = py;
        *out_prio = 0; *out_op = 0;
        return 0;
    }
    *out_bg = (bg_plane && (v->bg_planes & bg_plane)) ? 1 : 0;
    if (*out_bg && v->bg_expect && v->bg_expect_w > 0 && v->bg_expect_h > 0) {
        int wx = ((px >> 3) % v->bg_expect_w + v->bg_expect_w) % v->bg_expect_w;
        int wy = ((py >> 3) % v->bg_expect_h + v->bg_expect_h) % v->bg_expect_h;
        if (v->bg_expect[wy * v->bg_expect_w + wx] != e) {
            /* célula fora do mapa: o jogo escreveu por cima (caixa de diálogo, magia).
             * Padrão VAZIO = o jogo só apagou o cenário (dragão da Tyris): no HD o
             * cenário continua. */
            const uint8_t *pp = &v->vram[((uint32_t)(e & 0x7FF) << 5) & 0xFFFF];
            int vazio = 1;
            for (int i = 0; i < 32; i++) if (pp[i]) { vazio = 0; break; }
            if (!vazio) *out_bg = 0;
        }
    }
    *out_bpx = px;
    *out_bpy = py;
    if (e & 0x1000) y = 7 - y;                       /* bit 12 = flip vertical */
    if (e & 0x0800) x = 7 - x;                       /* bit 11 = flip horizontal */
    pal = (e >> 13) & 3;
    prio = (e >> 15) & 1;
    hd_mark((Vdp *)v, (uint16_t)(e & 0x7FF), (uint8_t)pal, (uint8_t)((e >> 11) & 3));
    if (v->hd_count && !v->hd_sprites_only)
        hd_resolve(v, (uint16_t)(e & 0x7FF), (uint8_t)pal,
                   (uint8_t)((e >> 11) & 3), dy, out_cell);
    {
        uint32_t pa = ((uint32_t)(e & 0x7FF) << 5) + (uint32_t)y * 4u;
        uint8_t b = v->vram[(pa + (uint32_t)(x >> 1)) & 0xFFFF];
        int value = (x & 1) ? (b & 0x0F) : (b >> 4);
        *out_prio = prio;
        *out_op = value != 0;
        return vdp_cram_rgb(v, (uint16_t)(pal * 16 + value));
    }
}

/* Cor do VDP de um pixel de sprite 8x8 dentro da célula e a textura HD
 * resolvida. (dx,dy) = posição de TELA dentro da célula (p/ o PNG, que é "como
 * aparece"); (x,y) = pixel do padrão a ler na VRAM (já com o flip aplicado).
 * `out_op` = opacidade do VDP; `out_hd` = a amostra NEAREST da textura tem
 * alfa != 0 (é o critério de seleção do sprite no pixel base, o mesmo de
 * antes); a cor/opacidade final de cada subpixel sai do `hd_cell_sample`. */
static uint32_t sprite_pixel_color(const Vdp *v, uint16_t pattern, int pal,
                                   int flip, int dx, int dy, int x, int y,
                                   int *out_op, int *out_hd, HdCell *out_cell) {
    out_cell->tex = NULL;
    out_cell->dx = dx;
    out_cell->dy = dy;
    *out_hd = 0;
    hd_mark((Vdp *)v, pattern, (uint8_t)pal, (uint8_t)flip);
    hd_mark_spr((Vdp *)v, pattern, (uint8_t)pal, (uint8_t)flip);
    if (v->hd_count && hd_resolve(v, pattern, (uint8_t)pal, (uint8_t)flip,
                                  dy, out_cell))
        *out_hd = ((hd_nearest(out_cell->tex, dx, dy) >> 24) & 0xFF) != 0;
    {
        uint32_t pa = ((uint32_t)(pattern & 0x7FF) << 5) + (uint32_t)y * 4u;
        uint8_t b = v->vram[(pa + (uint32_t)(x >> 1)) & 0xFFFF];
        int idx = (x & 1) ? (b & 0x0F) : (b >> 4);
        *out_op = idx != 0;
        return vdp_cram_rgb(v, (uint16_t)(pal * 16 + idx));
    }
}

/* Compõe uma cor da fumaça (RGB JÁ pré-multiplicado pelo alfa) sobre o pixel
 * do VDP. Normal = source-over; aditiva = soma com saturação. Sem fumaça no
 * pixel (a == 0) devolve o destino intacto — é o que garante a paridade com o
 * modo desligado.
 *
 * `always_inline`: no laço de saída (até 2,6 M pixels em 6x) a chamada de
 * função dominava o custo do blend; os chamadores só entram aqui quando a
 * amostra tem alfa (a != 0).
 *
 * Normal em SWAR: multiplica os canais R/B e G juntos (2 muls de 32 bits em
 * vez de 3 divisões por canal) com >> 8 no lugar de /255 — o erro é de no
 * máximo 1 LSB por canal e não há estouro entre bytes (cada lane fica
 * <= 65025 e a soma final <= 255). */
static inline __attribute__((always_inline))
uint32_t smoke_blend(uint32_t sc, uint32_t dst, int additive)
{
    uint32_t a = (sc >> 24) & 0xFF;
    uint32_t r, g, b;

    if (additive) {
        r = ((dst >> 16) & 0xFF) + ((sc >> 16) & 0xFF);
        g = ((dst >> 8) & 0xFF) + ((sc >> 8) & 0xFF);
        b = (dst & 0xFF) + (sc & 0xFF);
        if (r > 255) r = 255;
        if (g > 255) g = 255;
        if (b > 255) b = 255;
        return 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    {
        uint32_t ia = 255 - a;
        uint32_t rb = (((dst & 0x00FF00FFu) * ia) >> 8) & 0x00FF00FFu;
        uint32_t gg = (((dst & 0x0000FF00u) * ia) >> 8) & 0x0000FF00u;
        return 0xFF000000u | (rb + (sc & 0x00FF00FFu)) |
               (gg + (sc & 0x0000FF00u));
    }
}

static int fdiv(int a, int b) { return (a >= 0) ? a / b : -((-a + b - 1) / b); }

/* Desenha as imagens HD inteiras dos objetos (objhd.c) por cima do quadro.
 * Ordem: da entrada da SAT maior (atrás) para a menor (frente). Um pixel não
 * é pintado quando, no pixel base, há plano de prioridade 1 opaco e o objeto
 * tem prioridade 0, ou quando um sprite NÃO escondido de índice menor (mais à
 * frente) está visível. A amostra é a do centro do pixel de saída; com a
 * imagem maior que a saída faz a média do bloco. */
static void objdraw_pass(Vdp *v, uint32_t *fb, int w, int h, int S,
                         int bw, int bh, int xoff)
{
    int order[VDP_MAX_OBJDRAW], n = v->objdraw_n;
    for (int i = 0; i < n; i++) order[i] = i;
    for (int i = 1; i < n; i++) {                 /* insertion sort por first */
        int t = order[i], j = i - 1;
        while (j >= 0 && v->objdraw[order[j]].first < v->objdraw[t].first) {
            order[j + 1] = order[j]; j--;
        }
        order[j + 1] = t;
    }
    for (int oi = 0; oi < n; oi++) {
        const VdpObjDraw *d = &v->objdraw[order[oi]];
        const int K = d->scale > 0 ? d->scale : 1;
        const int bxs = d->box_x + xoff, bys = d->box_y;
        const int Xlo = d->mirror ? d->ox + d->box_w * K - d->w : -d->ox;
        const int Ylo = -d->oy;
        int x0 = fdiv((Xlo + bxs * K) * S, K) - 1;
        int x1 = fdiv((Xlo + d->w + bxs * K) * S, K) + 2;
        int y0 = fdiv((Ylo + bys * K) * S, K) - 1;
        int y1 = fdiv((Ylo + d->h + bys * K) * S, K) + 2;
        const int blk = (K > S) ? K / S : 1;      /* média do bloco (redução) */
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > w) x1 = w;
        if (y1 > h) y1 = h;
        for (int y = y0; y < y1; y++) {
            const int by = y / S;
            int Yc, iy;
            if (by >= bh) break;
            Yc = fdiv((2 * y + 1) * K, 2 * S) - bys * K;
            iy = d->oy + Yc - blk / 2;
            if (iy + blk <= 0 || iy >= d->h) continue;
            for (int x = x0; x < x1; x++) {
                const int bx = x / S;
                const size_t ti = (size_t)by * (size_t)bw + (size_t)bx;
                int Xc, ix;
                uint32_t px;
                if (bx >= bw) break;
                if (v->tag_hi[ti] && !d->prio) continue;
                if (v->tag_spr[ti] >= 0 && v->tag_spr[ti] < d->first) continue;
                Xc = fdiv((2 * x + 1) * K, 2 * S) - bxs * K;
                ix = d->mirror ? d->ox + d->box_w * K - 1 - Xc : d->ox + Xc;
                ix -= blk / 2;
                if (ix + blk <= 0 || ix >= d->w) continue;
                if (blk <= 1) {
                    px = d->rgba[(size_t)iy * (size_t)d->w + (size_t)ix];
                } else {
                    unsigned sa = 0, sr = 0, sg = 0, sb = 0, cnt = 0;
                    for (int yy = iy; yy < iy + blk; yy++) {
                        if (yy < 0 || yy >= d->h) continue;
                        for (int xx = ix; xx < ix + blk; xx++) {
                            uint32_t q;
                            unsigned a;
                            if (xx < 0 || xx >= d->w) continue;
                            q = d->rgba[(size_t)yy * (size_t)d->w + (size_t)xx];
                            a = q >> 24;
                            sa += a; sr += ((q >> 16) & 0xFF) * a;
                            sg += ((q >> 8) & 0xFF) * a; sb += (q & 0xFF) * a;
                            cnt++;
                        }
                    }
                    if (!cnt || !sa) continue;
                    px = ((sa / cnt) << 24) | ((sr / sa) << 16) |
                         ((sg / sa) << 8) | (sb / sa);
                }
                if ((d->tint >> 24) == 0x01 && (px >> 24)) {   /* flash colorido da magia: */
                    const uint32_t t = d->tint;                /* HD x cor, mantém volume */
                    unsigned l = (((px >> 16) & 0xFF) * 3u + ((px >> 8) & 0xFF) * 6u + (px & 0xFF)) / 10u;
                    unsigned r = ((t >> 16) & 0xFF) * l / 160u, g = ((t >> 8) & 0xFF) * l / 160u,
                             b = (t & 0xFF) * l / 160u;
                    px = (px & 0xFF000000u) | ((r > 255 ? 255 : r) << 16) |
                         ((g > 255 ? 255 : g) << 8) | (b > 255 ? 255 : b);
                } else if (d->tint && (px >> 24)) {   /* piscar: silhueta da cor do jogo */
                    const uint32_t t = d->tint;
                    px = (px & 0xFF000000u) |
                         ((((t >> 16) & 0xFF) * 4u + ((px >> 16) & 0xFF)) / 5u << 16) |
                         ((((t >> 8) & 0xFF) * 4u + ((px >> 8) & 0xFF)) / 5u << 8) |
                         (((t & 0xFF) * 4u + (px & 0xFF)) / 5u);
                }
                if (px >> 24)
                    fb[(size_t)y * (size_t)w + (size_t)x] =
                        rgba_over(px, fb[(size_t)y * (size_t)w + (size_t)x]);
            }
        }
    }
}

int vdp_render(Vdp *v, uint32_t *fb, int w, int h)
{
    if (!v || !fb) return 0;

    /* `out_scale` > 1: o host renderiza no tamanho da janela (ex.: 4x) e o
     * fundo HD é amostrado no subpixel de saída — sem isso o PNG 6x era
     * reduzido ao quadro de 320x224 e o detalhe do upscale se perdia. O
     * conteúdo do VDP (planos/janela/sprites) é resolvido por pixel BASE e
     * replicado; só a amostra do fundo varia dentro do pixel. */
    const int S = (v->out_scale > 0) ? v->out_scale : 1;
    const int bw = (w + S - 1) / S;                  /* largura do console   */
    const int bh = (h + S - 1) / S;                  /* altura do console    */

    /* O cache do hash de conteúdo dos padrões vale para o quadro: a VRAM pode
     * mudar (upload de animação) entre quadros. O mesmo para a CRAM (flash da
     * magia/dano), que decide a variante `_c` da chave. */
    if (v->hd_count) {
        memset(v->pat_hash_ok, 0, sizeof v->pat_hash_ok);
        memset(v->hd_cram_ok, 0, sizeof v->hd_cram_ok);
        memset(v->hd_resolved_key, 0, sizeof v->hd_resolved_key);
    }

    int pnx, pny;
    plane_size(v, &pnx, &pny);

    const uint32_t abase = plane_a_base(v);
    const uint32_t bbase = plane_b_base(v);
    const uint32_t wbase = window_base(v);
    const int win_x = v->reg[17] & 0xFF;             /* 0 = janela começa na coluna 0 */
    const int win_y = v->reg[18] & 0xFF;
    /* R7: bits 5-4 = linha de paleta, bits 3-0 = cor do fundo */
    const uint32_t backdrop =
        vdp_cram_rgb(v, ((v->reg[7] >> 4) & 3) * 16 + (v->reg[7] & 0x0F));
    const int max_per_line = vdp_h32(v) ? 16 : 20;
    const uint32_t st = sprite_base(v);
    /* widescreen: o quadro de 320 px do console fica centrado — todo o
     * conteúdo (planos, janela e sprites) desloca de xoff. Com 0, idêntico. */
    const int xoff = v->wide_extra / 2;
    /* fumaça: mistura global (0 normal, 1 aditiva); NULL/modo 0 = desligada.
     * `smoke_on` evita até a chamada de amostra por pixel no modo desligado. */
    const int smoke_on = (v->smoke && ga_smoke_mode(v->smoke)) ? 1 : 0;
    const int smoke_add = v->smoke ? ga_smoke_additive(v->smoke) : 0;

    int drawn_total = 0;
    v->sprite_overflow = 0;

    /* imagem HD por objeto (objhd.c): só com imagens no quadro. Sem elas nada
     * abaixo muda (paridade com o render do console). */
    const int objhd = (v->objdraw_n > 0 && !v->objhd_off) ? 1 : 0;
    if (objhd && v->tag_cap < bw * bh) {
        free(v->tag_hi); free(v->tag_spr);
        v->tag_hi = malloc((size_t)bw * (size_t)bh);
        v->tag_spr = malloc((size_t)bw * (size_t)bh);
        v->tag_cap = (v->tag_hi && v->tag_spr) ? bw * bh : 0;
    }
    const int objtag = objhd && v->tag_cap >= bw * bh;

    for (int by = 0; by < bh; ++by) {
        /* scroll vertical: R11 bit 2 = 0 -> tela inteira, com a VSRAM[0] para
         * o plano A e a VSRAM[1] para o plano B (caso do titulo/opcoes);
         * 1 -> por coluna de 16 px (2 palavras por coluna). */
        const int vs_two_cell = (v->reg[11] & 0x04) != 0;
        const int vy_a = (int)v->vsram[0];
        const int vy_b = (int)v->vsram[1];
        /* scroll horizontal: o modo sao os bits 1-0 do R11 (o R12 so tem o
         * tamanho H40 e o RS0):
         *   00 = tela inteira; 01 = invalido (repete as 8 primeiras linhas);
         *   10 = por celula (a cada 8 linhas); 11 = por linha.
         * A tabela tem DUAS palavras por entrada: a 1a e do plano A e a 2a do
         * plano B. O host preenche `hscroll[]` por linha (base+4*y). */
        const int hmode = v->reg[11] & 0x03;
        const int hidx = (hmode == 0) ? 0
                       : (hmode == 1) ? (by & 7)
                       : (hmode == 2) ? (by & ~7) : by;
        const int hmax = (int)(sizeof(v->hscroll) / sizeof(v->hscroll[0]));
        const int hs = (hidx < hmax) ? (int)v->hscroll[hidx] : 0;
        const int hs_b = (hidx < hmax) ? (int)v->hscroll_b[hidx] : 0;
        /* Base da composição: só existe quando o host confirmou o fundo HD
         * do Stage 1. Nos demais modos continua exatamente o backdrop VDP. */
        const uint32_t sky_col = hd_stage1_sky_sample(v, 0, by);

        /* varredura de sprites da linha: segue a cadeia de link a partir do sprite 0.
         * Tamanho por sprite: word1 bits 8-9 = altura-1 células, bits 10-11 = largura-1;
         * x=0 (SAT) fica 128 px à esquerda da tela, então x=0 esconde o sprite. */
        int list[VDP_MAX_SPRITES];
        int n = 0;
        {
            int sidx = 0, guard = 0;
            while (sidx < (int)VDP_MAX_SPRITES && guard++ < (int)VDP_MAX_SPRITES) {
                const uint32_t e = st + (uint32_t)sidx * 8u;
                const int sy = (rd_word_le(v, e) & 0x1FF) - 128;   /* bias de 128 px */
                const uint16_t w1 = rd_word_le(v, e + 2);
                const int vsz = ((w1 >> 8) & 3) + 1;
                int py = by - sy; if (py < 0) py += 512;
                if (py < vsz * 8) {
                    list[n++] = sidx;
                    if (n >= max_per_line) { v->sprite_overflow = 1; break; }
                }
                {
                    const uint32_t link = (uint32_t)v->vram[(e + 3u) & 0xFFFFu] & 0x7Fu;
                    if (link == 0 || link == (uint32_t)sidx) break;
                    sidx = (int)link;
                }
            }
        }

        for (int bx = 0; bx < bw; ++bx) {
            /* Candidatos por camada (cor, opacidade e bit 15 da tabela/atributo).
             * O vencedor sai do CÓDIGO EFETIVO do hardware, o mesmo do
             * `determine_pixel_color` do jgenesis (oráculo):
             *   sprite prio1 = 3 > plano A prio1 = plano B prio1 = 2
             *   > sprite prio0 = 1 > plano A prio0 = plano B prio0 = 0,
             * com o plano A ganhando o empate contra o B (A é sempre a frente
             * de B quando os dois têm o mesmo bit). Era o caso do menu do
             * título: plano A prio0 sobre nuvens (plano B prio0) — a regra
             * antiga deixava o B por cima e o texto sumia atrás das nuvens.
             * As coordenadas de plano de A/B ficam guardadas para a amostra do
             * fundo HD, que varia por subpixel de saída. */
            uint32_t a_col = 0, b_col = 0, s_col = 0;
            int a_op = 0, b_op = 0, s_op = 0;
            int s_vdp_op = 0;                /* opacidade do VDP (sem override) */
            int a_prio = 0, b_prio = 0, s_prio = 0;
            int a_bg = 0, b_bg = 0;
            int a_bpx = 0, a_bpy = 0, b_bpx = 0, b_bpy = 0;
            HdCell a_cell, b_cell, s_cell;   /* textura HD de cada camada */
            int hd_hit = 0;                  /* override HD aplicado neste pixel */

            a_cell.tex = b_cell.tex = s_cell.tex = NULL;
            const int in_window = ((win_x == 0 || bx + 1 >= win_x) &&
                                   (win_y == 0 || by + 1 >= win_y) &&
                                   (win_x != 0 || win_y != 0) &&
                                   (xoff == 0 || (bx >= xoff && bx < xoff + (vdp_h32(v) ? 256 : 320))));
            if (in_window) {
                /* a janela substitui o plano A (mesmo buffer no hardware) */
                a_col = plane_pixel_color(v, wbase, bx - xoff, by, pnx, pny, 0,
                                          &a_prio, &a_op,
                                          &a_bg, &a_bpx, &a_bpy, &a_cell, 0);
            } else {
                int vya = vy_a, vyb = vy_b;
                int bpx = bx - xoff - hs_b;
                if (xoff > 0 && v->world_w <= 0 && vdp_h32(v)) {
                    /* telas H32 (abertura/título/seleção) no 16:9: fora dos 256 px a arte
                     * não existe -> o plano B é REFLETIDO na borda da tela (nuvens/céu
                     * continuam). Planos A e sprites não mudam. */
                    int rel = bx - xoff;
                    if (rel < 0) rel = -rel - 1;
                    if (rel >= 256) rel = 511 - rel;
                    if (rel < 0) rel = 0;
                    bpx = rel - hs_b;
                }
                int bpy = by + vyb;
                if (vs_two_cell) {
                    int col = bx >> 4;
                    vya = (int)v->vsram[(2 * col) % VDP_VSRAM_WORDS];
                    vyb = (int)v->vsram[(2 * col + 1) % VDP_VSRAM_WORDS];
                    bpy = by + vyb;
                }
                /* Widescreen + mundo conhecido: fora da tira do mundo (início/
                 * fim da fase) a amostra do plano B é REFLETIDA na borda — o
                 * plano é um anel de 512 px e, sem isso, a área extra mostraria
                 * a outra ponta do mapa. O miolo de 320 px nunca é tocado
                 * (a câmera do console não sai do mundo). A reflexão (período
                 * 2*world) dá uma continuação visual do cenário; sem mundo
                 * conhecido nada é alterado. */
                if (xoff > 0 && v->world_w > 0) {
                    int period = 2 * v->world_w;
                    bpx %= period;
                    if (bpx < 0) bpx += period;
                    if (bpx >= v->world_w) bpx = period - 1 - bpx;
                    if (v->world_h > 0) {
                        period = 2 * v->world_h;
                        bpy %= period;
                        if (bpy < 0) bpy += period;
                        if (bpy >= v->world_h) bpy = period - 1 - bpy;
                    }
                }
                b_col = plane_pixel_color(v, bbase, bpx, bpy, pnx, pny,
                                          2, &b_prio, &b_op,
                                          &b_bg, &b_bpx, &b_bpy, &b_cell,
                                          xoff > 0 && v->world_w > 0 && !v->bg_rgba &&
                                          (bx < xoff || bx >= xoff + 320));
                /* laterais do widescreen: o reflexo do plano B não pode trazer o que o
                 * jogo escreveu por cima do mapa (caixa de diálogo) -> só a arte HD */
                if (xoff > 0 && (bx < xoff || bx >= xoff + 320) && !b_bg &&
                    (v->bg_planes & 2) && v->bg_rgba && v->bg_expect)
                    b_bg = 1;
                /* Widescreen: o plano A é uma camada de TELA (HUD/letreiros)
                 * desenhada pelo console para x = 0..319. Fora do quadro do
                 * console ele NÃO existe: sem o corte, a amostra dava a
                 * volta no plano (512 px) e trazia o preenchimento morto do
                 * HUD (a "cunha" $A55E) para a área extra — barras pretas
                 * no começo/fim da fase. Com o corte, a área extra mostra o
                 * plano B (mundo) e o miolo de 320 px fica idêntico. */
                if (xoff == 0 || (bx >= xoff && bx < xoff + (vdp_h32(v) ? 256 : 320)))
                    a_col = plane_pixel_color(v, abase, bx - xoff - hs,
                                              by + vya, pnx, pny, 1,
                                              &a_prio, &a_op,
                                              &a_bg, &a_bpx, &a_bpy, &a_cell, 0);
            }

            /* Sprites: a lista está em ordem de link (índice menor = maior
             * prioridade), então o pixel "no topo" é o primeiro não transparente
             * varrendo do INÍCIO — é ele (com o bit de prioridade dele) que
             * entra na disputa contra os planos. */
            int s_win = -1;                  /* entrada da SAT visível       */
            for (int k = 0; k < n && !s_op; ++k) {
                if (objtag && v->spr_hide[list[k]])
                    continue;                    /* célula de objeto HD          */
                const uint32_t e = st + (uint32_t)list[k] * 8u;
                const uint16_t w1 = rd_word_le(v, e + 2);
                const uint16_t attr = rd_word_le(v, e + 4);
                const int sy = (rd_word_le(v, e) & 0x1FF) - 128;   /* bias de 128 px */
                const int hsz = ((w1 >> 10) & 3) + 1;
                const int vsz = ((w1 >> 8) & 3) + 1;
                const int W = hsz * 8, H = vsz * 8;
                const int sx = (rd_word_le(v, e + 6) & 0x1FF) - 128;
                int lx = bx - xoff - sx; if (lx < 0) lx += 512;    /* local, posição de TELA */
                int ly = by - sy; if (ly < 0) ly += 512;
                int flip = (int)((attr >> 11) & 3);
                int pal = (int)((attr >> 13) & 3);
                int px, py;
                int op, hd_s = 0;
                if (lx >= W || ly >= H) continue;
                /* atributo de sprite: bit 15 = prioridade, bits 14-13 = linha de
                 * paleta, bit 12 = flip vertical, bit 11 = flip horizontal,
                 * bits 10-0 = índice do padrão. */
                px = lx; py = ly;                                   /* pixel do padrão */
                if (attr & 0x0800) px = W - 1 - px;                  /* flip X (bit 11) */
                if (attr & 0x1000) py = H - 1 - py;                  /* flip Y (bit 12) */
                /* células 8x8 em ordem "coluna primeiro": TL, BL, ..., TR, ... */
                s_col = sprite_pixel_color(v, (uint16_t)((attr & 0x7FF) + (px >> 3) * vsz + (py >> 3)),
                                           pal, flip, lx & 7, ly & 7, px & 7, py & 7,
                                           &op, &hd_s, &s_cell);
                /* O sprite "no topo" é o primeiro opaco no pixel base — pelo
                 * VDP ou pela amostra nearest da textura HD (mesmo critério de
                 * antes). A cor/opacidade de cada SUBPIXEL sai do
                 * `hd_cell_sample` no laço de saída. */
                if (!op && !hd_s) continue;                          /* transparente */
                s_op = 1;
                /* A textura HD é um recorte RGBA completo. Quando ela existe,
                 * seu alfa também decide os vazios: deixar o pixel do VDP por
                 * baixo fazia o contorno marrom/vermelho do sprite 16-bit
                 * vazar como uma aura quadriculada atrás do personagem. */
                s_vdp_op = s_cell.tex ? 0 : op;
                s_prio = (attr >> 15) & 1;
                s_win = list[k];
            }
            if (objtag) {
                const size_t ti = (size_t)by * (size_t)bw + (size_t)bx;
                v->tag_hi[ti] = (uint8_t)((a_op && a_prio) || (b_op && b_prio));
                v->tag_spr[ti] = (int8_t)(s_op ? s_win : -1);
            }

            /* Fumaça: as camadas estão em resolução BASE, então todo o bloco
             * `scale` x `scale` deste pixel base compartilha a MESMA amostra —
             * ler uma vez por pixel base (e não por pixel de saída) tirava o
             * gargalo do blend em 4x/6x sem mudar nenhum pixel. */
            uint32_t sm_back = 0, sm_mid = 0, sm_front = 0;
            int sm_back_on = 0, sm_mid_on = 0, sm_front_on = 0;
            if (smoke_on) {
                sm_back_on = ga_smoke_sample_base(v->smoke,
                                                  GA_SMOKE_LAYER_FOG_BACK,
                                                  bx, by, &sm_back);
                sm_mid_on = ga_smoke_sample_base(v->smoke,
                                                 GA_SMOKE_LAYER_MID,
                                                 bx, by, &sm_mid);
                sm_front_on = ga_smoke_sample_base(v->smoke,
                                                   GA_SMOKE_LAYER_FOG_FRONT,
                                                   bx, by, &sm_front);
            }

            /* Pixel de SAÍDA: o fundo HD e as texturas HD (tiles/atlas/sprites)
             * são amostrados no subpixel — box average quando o fator passa da
             * escala — e a prioridade é resolvida com a opacidade efetiva de
             * cada camada. Sem pacote HD (`tex == NULL`) nada disto muda o
             * resultado: paridade byte a byte com o render do console. */
            const int uniform = !a_bg && !b_bg &&
                !hd_cell_varies(v, &a_cell, S) &&
                !hd_cell_varies(v, &b_cell, S) &&
                !hd_cell_varies(v, &s_cell, S);
            uint32_t block_color = 0;
            for (int ry = 0; ry < S; ++ry) {
                const int y = by * S + ry;
                uint32_t *row;
                if (y >= h) break;
                row = fb + (size_t)y * (size_t)w;
                for (int rx = 0; rx < S; ++rx) {
                    const int x = bx * S + rx;
                    uint32_t ac = a_col, bc = b_col, sc = s_col;
                    int ao = a_op, bo = b_op, so = s_vdp_op;
                    uint32_t c;
                    int best = -1, best_code = -1;   /* 0 = A, 1 = B, 2 = sprite */
                    if (x >= w) break;
                    if (uniform && (rx || ry)) {
                        row[x] = block_color;
                        continue;
                    }
                    /* Override HD da célula: aplica antes do fundo (o fundo,
                     * quando existe, vence — é o comportamento antigo). */
                    if (a_cell.tex && hd_cell_sample(v, &a_cell, rx, ry, S, &c)) {
                        ac = c; ao = 1; hd_hit = 1;
                    }
                    if (b_cell.tex && hd_cell_sample(v, &b_cell, rx, ry, S, &c)) {
                        bc = c; bo = 1; hd_hit = 1;
                    }
                    if (a_bg && bg_sample(v, a_bpx, a_bpy, rx, ry, S, &c)) {
                        ac = c; ao = 1; hd_hit = 1;
                    }
                    if (b_bg && bg_sample(v, b_bpx, b_bpy, rx, ry, S, &c)) {
                        bc = c; bo = 1; hd_hit = 1;
                    }
                    if (s_cell.tex && hd_cell_sample(v, &s_cell, rx, ry, S, &c)) {
                        sc = c; so = 1; hd_hit = 1;
                    }
                    /* Compõe do fundo para a frente. O VDP original só tem
                     * pixels opacos, mas os PNGs remasterizados trazem uma
                     * faixa de alfa parcial para anti-alias. Antes qualquer
                     * alfa != 0 apagava o cenário por completo, deixando
                     * retângulos escuros nos limites dos tiles. A ordem é a
                     * mesma do código efetivo do hardware: B, A (vence os
                     * empates), sprite prio 0, B/A prio 1 e sprite prio 1. */
                    c = sky_col ? hd_stage1_sky_sample(v, bx - xoff, by)
                                : backdrop;
                    if (bo && !b_prio) c = rgba_over(bc, c);
                    if (ao && !a_prio) c = rgba_over(ac, c);
                    if (so && !s_prio) c = rgba_over(sc, c);
                    if (bo &&  b_prio) c = rgba_over(bc, c);
                    if (ao &&  a_prio) c = rgba_over(ac, c);
                    if (so &&  s_prio) c = rgba_over(sc, c);

                    /* A fumaça continua usando o vencedor frontal para saber
                     * se deve ficar atrás ou na frente do sprite. */
                    if (bo) { best_code = b_prio ? 2 : 0; best = 1; }
                    if (ao) { int p = a_prio ? 2 : 0;
                              if (p >= best_code) { best_code = p; best = 0; } }
                    if (so) { int p = s_prio ? 3 : 1;
                              if (p > best_code) { best_code = p; best = 2; } }
                    /* fumaça (mod): poeira/magia por cima dos planos e ATRÁS
                     * dos sprites (camada do meio); neblina atrás (só onde o
                     * VDP caiu no backdrop) ou na frente de tudo. Sem o
                     * sistema (ou com modo 0) nenhum pixel muda. As amostras
                     * são as do pixel base (valem para todo o bloco). */
                    if (smoke_on) {
                        if (best == 2) {
                            if (sm_front_on)
                                c = smoke_blend(sm_front, c, smoke_add);
                        } else {
                            if (best == -1 && sm_back_on)
                                c = smoke_blend(sm_back, c, smoke_add);
                            if (sm_mid_on)
                                c = smoke_blend(sm_mid, c, smoke_add);
                            if (sm_front_on)
                                c = smoke_blend(sm_front, c, smoke_add);
                        }
                    }
                    row[x] = c;
                    block_color = c;
                }
            }

            /* instrumentação opcional: célula da tela onde o pacote HD atuou */
            if (hd_hit && v->hd_cell_mask)
                v->hd_cell_mask[(by >> 3) * v->hd_cell_stride + (bx >> 3)] = 1;
        }
        drawn_total += n;
    }
    if (objtag)
        objdraw_pass(v, fb, w, h, S, bw, bh, xoff);
    return drawn_total;
}
