/* ga_menu.c — menu de abertura HD. Ver ga_menu.h. */
#include "ga_menu.h"
#include "ga_font.h"
#include "../core/png.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define MW 960
#define MH 672

typedef struct Img { uint32_t *px; int w, h; } Img;
typedef struct Fonte { Img a; int cw, ch; int larg[224]; } Fonte;

static void img_free(Img *i) { free(i->px); i->px = NULL; i->w = i->h = 0; }

static int img_load(Img *i, const char *dir, const char *nome)
{
    char p[1024];
    snprintf(p, sizeof p, "%s/%s", dir, nome);
    i->px = NULL;
    if (!ga_png_read_rgba(p, &i->px, &i->w, &i->h)) { i->px = NULL; return 0; }
    return 1;
}

/* redução por média de área (só para carregar as artes grandes uma vez) */
static void img_fit(Img *i, int maxw, int maxh)
{
    double s = 1.0;
    int nw, nh;
    uint32_t *o;
    if (!i->px) return;
    if (i->w > maxw) s = (double)maxw / i->w;
    if (i->h * s > maxh) s = (double)maxh / i->h;
    if (s >= 0.999) return;
    nw = (int)(i->w * s); nh = (int)(i->h * s);
    o = malloc((size_t)nw * nh * 4);
    if (!o) return;
    for (int y = 0; y < nh; y++)
        for (int x = 0; x < nw; x++) {
            int x0 = (int)(x / s), x1 = (int)((x + 1) / s), y0 = (int)(y / s), y1 = (int)((y + 1) / s);
            unsigned long long sa = 0, sr = 0, sg = 0, sb = 0, n = 0;
            if (x1 <= x0) x1 = x0 + 1;
            if (y1 <= y0) y1 = y0 + 1;
            for (int yy = y0; yy < y1 && yy < i->h; yy++)
                for (int xx = x0; xx < x1 && xx < i->w; xx++) {
                    uint32_t q = i->px[(size_t)yy * i->w + xx];
                    unsigned a = q >> 24;
                    sa += a; sr += ((q >> 16) & 0xFF) * a; sg += ((q >> 8) & 0xFF) * a; sb += (q & 0xFF) * a; n++;
                }
            o[(size_t)y * nw + x] = sa ? (uint32_t)(((sa / n) << 24) | ((sr / sa) << 16) | ((sg / sa) << 8) | (sb / sa)) : 0;
        }
    free(i->px);
    i->px = o; i->w = nw; i->h = nh;
}

static inline uint32_t over(uint32_t top, uint32_t bot, unsigned extra)
{
    unsigned a = ((top >> 24) * extra) / 255u, ia = 255u - a;
    if (!a) return bot;
    return 0xFF000000u |
           (((((top >> 16) & 0xFF) * a + ((bot >> 16) & 0xFF) * ia) / 255u) << 16) |
           (((((top >> 8) & 0xFF) * a + ((bot >> 8) & 0xFF) * ia) / 255u) << 8) |
           (((top & 0xFF) * a + (bot & 0xFF) * ia) / 255u);
}

static void blit(uint32_t *fb, const Img *i, int x, int y, unsigned alfa)
{
    if (!i->px) return;
    for (int yy = 0; yy < i->h; yy++) {
        int py = y + yy;
        if (py < 0 || py >= MH) continue;
        for (int xx = 0; xx < i->w; xx++) {
            int px = x + xx;
            if (px < 0 || px >= MW) continue;
            fb[py * MW + px] = over(i->px[(size_t)yy * i->w + xx], fb[py * MW + px], alfa);
        }
    }
}

static void rect(uint32_t *fb, int x, int y, int w, int h, uint32_t argb)
{
    for (int yy = y; yy < y + h; yy++) {
        if (yy < 0 || yy >= MH) continue;
        for (int xx = x; xx < x + w; xx++)
            if (xx >= 0 && xx < MW) fb[yy * MW + xx] = over(argb, fb[yy * MW + xx], 255);
    }
}

static int fonte_load(Fonte *f, const char *dir, const char *nome)
{
    char p[1024];
    FILE *fp;
    snprintf(p, sizeof p, "%s.png", nome);
    if (!img_load(&f->a, dir, p)) {
        f->cw = !strcmp(nome, "fonte_g") ? 24 : 16;
        f->ch = f->cw; for (int i = 0; i < 224; i++) f->larg[i] = f->cw;
        return 0;
    }
    snprintf(p, sizeof p, "%s/%s.txt", dir, nome);
    if (!(fp = fopen(p, "r"))) return 0;
    if (fscanf(fp, "%d %d", &f->cw, &f->ch) != 2) { fclose(fp); return 0; }
    for (int i = 0; i < 224; i++)
        if (fscanf(fp, "%d", &f->larg[i]) != 1) f->larg[i] = f->cw / 2;
    fclose(fp);
    return 1;
}

/* UTF-8 -> Latin-1 (o que a fonte tem) */
static int prox(const char **s)
{
    const unsigned char *u = (const unsigned char *)*s;
    int c = u[0];
    if (c < 0x80) { (*s)++; return c; }
    if ((c & 0xE0) == 0xC0 && u[1]) { (*s) += 2; return ((c & 0x1F) << 6) | (u[1] & 0x3F); }
    (*s)++;
    return '?';
}

static int texto_w(const Fonte *f, const char *s)
{
    int w = 0, c;
    while (*s) { c = prox(&s); if (c >= 32 && c < 256) w += f->larg[c - 32]; }
    return w;
}

static void texto(uint32_t *fb, const Fonte *f, int x, int y, const char *s, uint32_t cor, int sombra)
{
    int c;
    if (!f->a.px) {
        int scale = f->cw / 8;
        while (*s) {
            c = prox(&s);
            if (c >= 192 && c <= 197) c = 'A'; else if (c >= 224 && c <= 229) c = 'a';
            else if (c == 199 || c == 231) c = 'C'; else if ((c >= 200 && c <= 203) || (c >= 232 && c <= 235)) c = 'E';
            else if ((c >= 204 && c <= 207) || (c >= 236 && c <= 239)) c = 'I'; else if (c == 209 || c == 241) c = 'N';
            else if ((c >= 210 && c <= 214) || (c >= 242 && c <= 246)) c = 'O'; else if ((c >= 217 && c <= 220) || (c >= 249 && c <= 252)) c = 'U';
            const uint8_t *g = ga_font_glyph(c);
            for (int gy=0; gy<8; gy++) for (int gx=0; gx<8; gx++) if (g[gy] & (0x80 >> gx))
                rect(fb, x + gx * scale, y + gy * scale, scale, scale, cor);
            x += f->cw;
        }
        return;
    }
    if (sombra) texto(fb, f, x + 2, y + 2, s, 0xC0000000u, 0);
    while (*s) {
        c = prox(&s);
        if (c < 32 || c > 255) continue;
        {
            int gx = ((c - 32) % 16) * f->cw, gy = ((c - 32) / 16) * f->ch;
            for (int yy = 0; yy < f->ch; yy++) {
                int py = y + yy;
                if (py < 0 || py >= MH) continue;
                int lim = f->larg[c - 32] + 2;        /* só a própria letra */
                if (lim > f->cw) lim = f->cw;
                for (int xx = 0; xx < lim; xx++) {
                    int px = x + xx;
                    unsigned a;
                    if (px < 0 || px >= MW) continue;
                    a = f->a.px[(size_t)(gy + yy) * f->a.w + gx + xx] >> 24;
                    if (a) fb[py * MW + px] = over((cor & 0x00FFFFFFu) | (a << 24), fb[py * MW + px],
                                                   (cor >> 24));
                }
            }
        }
        x += f->larg[c - 32];
    }
}

static void texto_c(uint32_t *fb, const Fonte *f, int cx, int y, const char *s, uint32_t cor)
{
    texto(fb, f, cx - texto_w(f, s) / 2, y, s, cor, 1);
}

/* ------------------------------------------------------------------ */

enum { IT_MENUS, IT_JOGAR, IT_HEROI, IT_INICIO, IT_FUNDO, IT_HDHEROI, IT_TELA,
#ifndef __ANDROID__
       IT_RES,
#endif
       IT_IDIOMA, IT_SAIR, N_IT };

static const char *HEROI_NOME[3] = {"AX BATTLER", "TYRIS FLARE", "GILIUS THUNDERHEAD"};
typedef struct MenuText {
    const char *normal, *selected, *hero, *stage, *background, *characters, *fullscreen, *resolution, *language, *exit;
    const char *yes, *no, *hint1, *hint2, *desc[3];
} MenuText;
static const MenuText TEXTOS[4] = {
    {"JOGO NORMAL", "INICIAR COM SELEÇÃO", "Herói", "Fase", "Cenário HD", "Heróis HD", "Tela cheia", "Resolução HD", "Idioma", "Sair", "Sim", "Não", "Setas: escolher e mudar", "Enter: confirmar    Esc: sair", {"Bárbaro: espada e força", "Amazona: magia de fogo", "Anão: machado e resistência"}},
    {"NORMAL GAME", "START WITH SELECTION", "Hero", "Stage", "HD background", "HD heroes", "Fullscreen", "HD resolution", "Language", "Exit", "Yes", "No", "Arrows: select and change", "Enter: confirm    Esc: exit", {"Barbarian: sword and strength", "Amazon: fire magic", "Dwarf: axe and endurance"}},
    {"JUEGO NORMAL", "INICIAR CON SELECCIÓN", "Héroe", "Fase", "Escenario HD", "Héroes HD", "Pantalla", "Resolución HD", "Idioma", "Salir", "Sí", "No", "Flechas: elegir y cambiar", "Enter: confirmar    Esc: salir", {"Bárbaro: espada y fuerza", "Amazona: magia de fuego", "Enano: hacha y resistencia"}},
    {"JEU NORMAL", "JOUER AVEC SÉLECTION", "Héros", "Niveau", "Décor HD", "Héros HD", "Plein écran", "Résolution HD", "Langue", "Quitter", "Oui", "Non", "Flèches : choisir et changer", "Entrée : valider    Échap : quitter", {"Barbare : épée et force", "Amazone : magie du feu", "Nain : hache et endurance"}}
};
static const char *IDIOMAS[4] = {"Português", "English", "Español", "Français"};
static const char *HEROI_ARQ[3] = {"char_ax.png", "char_tyris.png", "char_gilius.png"};

int ga_menu_run(SDL_Window *win, SDL_Renderer *ren, const char *dir, GaMenuChoice *c)
{
    Img fundo[9], heroi[3], titulo;
    Fonte fg, fp;
    uint32_t *fb = malloc(MW * MH * 4);
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, MW, MH);
    SDL_GameController *pad = NULL;
    int sel = IT_MENUS, fim = -1, quadro = 0, heroi_ant = c->heroi, troca = 255;
    int item_y[N_IT];
#ifdef __ANDROID__
    const int row_start = 166, row_step = 49;
#else
    const int row_start = 150, row_step = 45;
#endif
    for (int i = 0; i < N_IT; i++) item_y[i] = row_start + i * row_step;
    if (c->resolucao != 6) c->resolucao = 4;
    if (c->idioma < 0 || c->idioma >= 4) c->idioma = 0;
    if (c->inicio < 0) c->inicio = 0;      /* "Início" agora é só a fase; menus = botão próprio */
    char nome[64];

    if (!fb || !tex) { free(fb); if (tex) SDL_DestroyTexture(tex); return 1; }
    memset(&fg, 0, sizeof fg); memset(&fp, 0, sizeof fp);
    fonte_load(&fg, dir, "fonte_g");
    fonte_load(&fp, dir, "fonte_p");
    for (int i = 0; i < 9; i++) {
        if (i < 8) snprintf(nome, sizeof nome, "fase_%d.png", i < 7 ? i + 1 : 7);
        else snprintf(nome, sizeof nome, "fase_titulo.png");
        if (!img_load(&fundo[i], dir, nome)) { fundo[i].px = NULL; continue; }
        if (fundo[i].w != MW || fundo[i].h != MH) img_fit(&fundo[i], MW, MH);
    }
    for (int i = 0; i < 3; i++) {
        if (img_load(&heroi[i], dir, HEROI_ARQ[i])) img_fit(&heroi[i], 420, 520);
    }
    if (img_load(&titulo, dir, "titulo.png")) img_fit(&titulo, 470, 130);
    if (getenv("GA_MENU_PRE")) {               /* teste: escolha pronta "heroi,inicio" */
        sscanf(getenv("GA_MENU_PRE"), "%d,%d", &c->heroi, &c->inicio);
        heroi_ant = c->heroi;
    }
    if (getenv("GA_MENU_LANG")) { int lang = atoi(getenv("GA_MENU_LANG")); if (lang >= 0 && lang < 4) c->idioma = lang; }
    SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
    for (int i = 0; i < SDL_NumJoysticks() && !pad; i++)
        if (SDL_IsGameController(i)) pad = SDL_GameControllerOpen(i);

    while (fim < 0) {
        SDL_Event e;
        int mexe = 0, ativa = 0, mx = -1, my = -1, clicou = 0;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) fim = 0;
            else if (e.type == SDL_KEYDOWN) {
                SDL_Keycode k = e.key.keysym.sym;
                if (k == SDLK_UP || k == SDLK_w) sel = (sel + N_IT - 1) % N_IT;
                else if (k == SDLK_DOWN || k == SDLK_s) sel = (sel + 1) % N_IT;
                else if (k == SDLK_LEFT || k == SDLK_a) mexe = -1;
                else if (k == SDLK_RIGHT || k == SDLK_d) mexe = 1;
                else if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE || k == SDLK_z) ativa = 1;
                else if (k == SDLK_ESCAPE) { if (sel == IT_SAIR) fim = 0; else sel = IT_SAIR; }
                else if (k == SDLK_F11) c->tela_cheia = !c->tela_cheia, SDL_SetWindowFullscreen(win, c->tela_cheia ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
            } else if (e.type == SDL_CONTROLLERBUTTONDOWN) {
                int b = e.cbutton.button;
                if (b == SDL_CONTROLLER_BUTTON_DPAD_UP) sel = (sel + N_IT - 1) % N_IT;
                else if (b == SDL_CONTROLLER_BUTTON_DPAD_DOWN) sel = (sel + 1) % N_IT;
                else if (b == SDL_CONTROLLER_BUTTON_DPAD_LEFT) mexe = -1;
                else if (b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) mexe = 1;
                else if (b == SDL_CONTROLLER_BUTTON_A || b == SDL_CONTROLLER_BUTTON_START) ativa = 1;
                else if (b == SDL_CONTROLLER_BUTTON_B || b == SDL_CONTROLLER_BUTTON_BACK) sel = IT_SAIR;
            } else if (e.type == SDL_CONTROLLERDEVICEADDED && !pad) {
                pad = SDL_GameControllerOpen(e.cdevice.which);
            } else if (e.type == SDL_MOUSEMOTION || e.type == SDL_MOUSEBUTTONDOWN) {
                int ww, wh, lx, ly;
                float sx, sy;
                SDL_GetRendererOutputSize(ren, &ww, &wh);
                SDL_GetWindowSize(win, &lx, &ly);
                sx = (float)ww / lx; sy = (float)wh / ly;
                {
                    double esc = fmin((double)ww / MW, (double)wh / MH);
                    int ox = (int)((ww - MW * esc) / 2), oy = (int)((wh - MH * esc) / 2);
                    int ex = e.type == SDL_MOUSEMOTION ? e.motion.x : e.button.x;
                    int ey = e.type == SDL_MOUSEMOTION ? e.motion.y : e.button.y;
                    mx = (int)((ex * sx - ox) / esc); my = (int)((ey * sy - oy) / esc);
                }
                if (e.type == SDL_MOUSEBUTTONDOWN) clicou = e.button.button == SDL_BUTTON_LEFT ? 1 : 0;
            } else if (e.type == SDL_MOUSEWHEEL) {
                mexe = e.wheel.y > 0 ? 1 : (e.wheel.y < 0 ? -1 : 0);
            }
        }
        /* mouse: passar por cima escolhe; clique ativa (nas setas < > muda) */
        if (mx >= 470 && mx < MW - 20)
            for (int i = 0; i < N_IT; i++)
                if (my >= item_y[i] - 6 && my < item_y[i] + 40) {
                    sel = i;
                    if (clicou) {
                        if (i == IT_HEROI || i == IT_INICIO || i == IT_IDIOMA) mexe = mx < 700 ? -1 : 1;
                        else ativa = 1;
                    }
                }
        if (ativa) {
            if (sel == IT_JOGAR) fim = 1;
            else if (sel == IT_MENUS) { c->inicio = -1; fim = 1; }
            else if (sel == IT_SAIR) fim = 0;
            else mexe = 1;
        }
        if (mexe) {
            switch (sel) {
            case IT_HEROI: c->heroi = (c->heroi + 3 + mexe) % 3; break;
            case IT_INICIO: c->inicio = (c->inicio + 8 + mexe) % 8; break;
            #ifndef __ANDROID__
            case IT_RES: c->resolucao = c->resolucao == 6 ? 4 : 6; break;
#endif
            case IT_IDIOMA: c->idioma = (c->idioma + 4 + mexe) % 4; break;
            case IT_FUNDO: c->hd_fundo = !c->hd_fundo; break;
            case IT_HDHEROI: c->hd_heroi = !c->hd_heroi; break;
            case IT_TELA:
                c->tela_cheia = !c->tela_cheia;
                SDL_SetWindowFullscreen(win, c->tela_cheia ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                break;
            default: break;
            }
        }
        if (c->heroi != heroi_ant) { heroi_ant = c->heroi; troca = 0; }
        if (troca < 255) troca = troca + 24 > 255 ? 255 : troca + 24;

        /* ---- desenho ---- */
        {
            const Img *bg = &fundo[(sel == IT_MENUS || c->inicio < 0) ? 8 : c->inicio];
            if (bg->px) memcpy(fb, bg->px, MW * MH * 4);
            else for (int i = 0; i < MW * MH; i++) fb[i] = 0xFF101018u;
        }
        /* painel escuro em degradê à direita */
        for (int y = 0; y < MH; y++)
            for (int x = 440; x < MW; x++) {
                unsigned a = (unsigned)(x < 520 ? (x - 440) * 170 / 80 : 170);
                fb[y * MW + x] = over(a << 24, fb[y * MW + x], 255);
            }
        if (heroi[c->heroi].px) {
            const Img *hi = &heroi[c->heroi];
            int dx = (troca < 255) ? (255 - troca) / 10 : 0;
            blit(fb, hi, 235 - hi->w / 2 - dx, MH - 88 - hi->h, (unsigned)troca);
        }
        if (texto_w(&fg, HEROI_NOME[c->heroi]) > 430)
            texto_c(fb, &fp, 235, MH - 70, HEROI_NOME[c->heroi], 0xFFFFE9A0u);
        else
            texto_c(fb, &fg, 235, MH - 78, HEROI_NOME[c->heroi], 0xFFFFE9A0u);
        texto_c(fb, &fp, 235, MH - 36, TEXTOS[c->idioma].desc[c->heroi], 0xFFE0D8C8u);
        if (titulo.px) blit(fb, &titulo, 705 - titulo.w / 2, 30, 255);
        else texto_c(fb, &fg, 700, 60, "GOLDEN AXE HD", 0xFFFFD060u);

        for (int i = 0; i < N_IT; i++) {
            char v[64];
            const char *rot = "";
            const MenuText *t = &TEXTOS[c->idioma];
            int y = row_start + i * row_step, on = (i == sel);
            item_y[i] = y;
            v[0] = 0;
            switch (i) {
            case IT_JOGAR: rot = t->selected; break;
            case IT_MENUS: rot = t->normal; break;
            case IT_HEROI: rot = t->hero; snprintf(v, sizeof v, "%s", c->heroi == 0 ? "Ax" : c->heroi == 1 ? "Tyris" : "Gilius"); break;
            case IT_INICIO: rot = t->stage;
                snprintf(v, sizeof v, "%d", (c->inicio < 0 ? 0 : c->inicio) + 1);
                break;
            case IT_FUNDO: rot = t->background; snprintf(v, sizeof v, "%s", c->hd_fundo ? t->yes : t->no); break;
            case IT_HDHEROI: rot = t->characters; snprintf(v, sizeof v, "%s", c->hd_heroi ? t->yes : t->no); break;
            case IT_TELA: rot = t->fullscreen; snprintf(v, sizeof v, "%s", c->tela_cheia ? t->yes : t->no); break;
#ifndef __ANDROID__
            case IT_RES: rot = t->resolution; snprintf(v, sizeof v, "%dx", c->resolucao); break;
#endif
            case IT_IDIOMA: rot = t->language; snprintf(v, sizeof v, "%s", IDIOMAS[c->idioma]); break;
            case IT_SAIR: rot = t->exit; break;
            }
            if (on) {
                unsigned pul = (unsigned)(90 + 40 * sin(quadro * 0.12));
                rect(fb, 478, y - 6, MW - 498, row_step - 1, (pul << 24) | 0x00C89020u);
                rect(fb, 478, y - 6, 4, row_step - 1, 0xFFFFD060u);
            }
            const Fonte *label_font = &fg;
            if (texto_w(&fg, rot) > 410 || (v[0] && texto_w(&fg, rot) + texto_w(&fg, v) + 90 > 416)) label_font = &fp;
            texto(fb, label_font, 500, y, rot, on ? 0xFFFFFFFFu : 0xFFD8D0C0u, 1);
            if (v[0]) {
                int vw = texto_w(&fg, v);
                int vx = MW - 44 - vw;
                if (i == IT_HEROI || i == IT_INICIO || i == IT_IDIOMA) {
                    vx = MW - 64 - vw;
                    texto(fb, &fg, vx - 34, y, "<", on ? 0xFFFFD060u : 0x80FFFFFFu, 1);
                    texto(fb, &fg, MW - 48, y, ">", on ? 0xFFFFD060u : 0x80FFFFFFu, 1);
                }
                texto(fb, &fg, vx, y, v, on ? 0xFFFFE9A0u : 0xFFC8C0B0u, 1);
            }
        }
        texto(fb, &fp, 500, MH - 62, TEXTOS[c->idioma].hint1, 0xC0E0D8C8u, 1);
        texto(fb, &fp, 500, MH - 34, TEXTOS[c->idioma].hint2, 0xC0E0D8C8u, 1);

        {
            int ww, wh;
            SDL_Rect dst;
            double esc;
            SDL_GetRendererOutputSize(ren, &ww, &wh);
            esc = fmin((double)ww / MW, (double)wh / MH);
            dst.w = (int)(MW * esc); dst.h = (int)(MH * esc);
            dst.x = (ww - dst.w) / 2; dst.y = (wh - dst.h) / 2;
            SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear);
            SDL_UpdateTexture(tex, NULL, fb, MW * 4);
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
            SDL_RenderClear(ren);
            SDL_RenderCopy(ren, tex, NULL, &dst);
            SDL_RenderPresent(ren);
        }
        quadro++;
        if (getenv("GA_MENU_SHOT") && quadro == 20) {   /* prova sem janela: grava e sai */
            ga_png_write_rgba(getenv("GA_MENU_SHOT"), fb, MW, MH);
            fim = getenv("GA_MENU_JOGAR") ? 1 : 0;
        }
        SDL_Delay(15);
    }
    for (int i = 0; i < 9; i++) img_free(&fundo[i]);
    for (int i = 0; i < 3; i++) img_free(&heroi[i]);
    img_free(&titulo); img_free(&fg.a); img_free(&fp.a);
    if (pad) SDL_GameControllerClose(pad);
    SDL_DestroyTexture(tex);
    free(fb);
    return fim;
}
