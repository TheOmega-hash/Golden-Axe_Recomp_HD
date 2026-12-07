/* ga_menu.c — menu de abertura HD. Ver ga_menu.h. */
#include "ga_menu.h"
#include "ga_update.h"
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

/* reduction by area average (only to load large graphics once) */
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

/* UTF-8 -> Latin-1 (what the font has) */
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
                int lim = f->larg[c - 32] + 2;        /* only the letter itself */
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

#ifndef __ANDROID__
/* Pop-ups (Windows): new version and optional downloads, per language */
typedef struct PopText {
    const char *newver, *hd, *pc6, *yes, *no, *ok, *downloading, *verifying, *installing,
               *done_release, *done_hd, *done_pc6, *error, *background;
} PopText;
static const PopText POP[4] = {
    {"Nova versão %s disponível! Baixar agora?", "As texturas HD não estão instaladas. Baixar agora (150 MB)?",
     "Os cenários 6x não estão instalados. Baixar agora (230 MB)?", "Sim", "Não", "OK",
     "Baixando", "Verificando...", "Instalando...", "Nova versão salva em Downloads. Extraia o ZIP para atualizar.",
     "Texturas instaladas! Reiniciando o jogo...", "Cenários 6x instalados!", "Não foi possível baixar",
     "Esc: continuar em segundo plano"},
    {"New version %s available! Download now?", "HD textures are not installed. Download now (150 MB)?",
     "6x backgrounds are not installed. Download now (230 MB)?", "Yes", "No", "OK",
     "Downloading", "Verifying...", "Installing...", "New version saved to Downloads. Extract the ZIP to update.",
     "Textures installed! Restarting the game...", "6x backgrounds installed!", "Download failed",
     "Esc: continue in the background"},
    {"¡Nueva versión %s disponible! ¿Descargar ahora?", "Las texturas HD no están instaladas. ¿Descargar ahora (150 MB)?",
     "Los escenarios 6x no están instalados. ¿Descargar ahora (230 MB)?", "Sí", "No", "OK",
     "Descargando", "Verificando...", "Instalando...", "Nueva versión guardada en Descargas. Extrae el ZIP para actualizar.",
     "¡Texturas instaladas! Reiniciando el juego...", "¡Escenarios 6x instalados!", "No se pudo descargar",
     "Esc: continuar en segundo plano"},
    {"Nouvelle version %s disponible ! Télécharger ?", "Les textures HD ne sont pas installées. Télécharger (150 Mo) ?",
     "Les décors 6x ne sont pas installés. Télécharger (230 Mo) ?", "Oui", "Non", "OK",
     "Téléchargement", "Vérification...", "Installation...", "Nouvelle version enregistrée dans Téléchargements. Extrayez le ZIP.",
     "Textures installées ! Redémarrage du jeu...", "Décors 6x installés !", "Échec du téléchargement",
     "Échap : continuer en arrière-plan"}
};
#endif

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
/* ---- language flags (drawn in code, 4x4 supersampling) ---------------- */
static uint32_t flag_color(int lang, float u, float v)   /* u,v in [0,1) */
{
    switch (lang) {
    case 0: {                                             /* Brazil */
        float du = u - 0.5f, dv = v - 0.5f;
        float r2 = (du * 1.5f) * (du * 1.5f) + dv * dv;
        if (r2 < 0.30f * 0.30f) {
            float band = dv + 0.10f - du * 0.35f;         /* white band across the globe */
            return (band > -0.025f && band < 0.025f) ? 0xFFFFFFFFu : 0xFF002776u;
        }
        if (fabsf(du) / 0.42f + fabsf(dv) / 0.38f < 1.0f) return 0xFFFFDF00u;
        return 0xFF009C3Bu;
    }
    case 1: {                                             /* United Kingdom */
        float x = u * 2.0f - 1.0f, y = v * 2.0f - 1.0f;   /* -1..1, aspect 3:2 */
        float ax = fabsf(x), ay = fabsf(y);
        float d1 = fabsf(x * 0.6667f - y), d2 = fabsf(x * 0.6667f + y);
        if (ax < 0.10f || ay < 0.15f) return 0xFFC8102Eu;  /* red cross */
        if (ax < 0.17f || ay < 0.26f) return 0xFFFFFFFFu;  /* white cross */
        if ((x * y > 0 ? d1 : d2) < 0.07f) return 0xFFC8102Eu; /* red diagonal */
        if (d1 < 0.18f || d2 < 0.18f) return 0xFFFFFFFFu;  /* white diagonal */
        return 0xFF012169u;
    }
    case 2:                                               /* Spain */
        return (v < 0.25f || v >= 0.75f) ? 0xFFAA151Bu : 0xFFF1BF00u;
    default:                                              /* France */
        return u < 1.0f / 3 ? 0xFF0055A4u : u < 2.0f / 3 ? 0xFFFFFFFFu : 0xFFEF4135u;
    }
}

static void draw_flag(uint32_t *fb, int x0, int y0, int w, int h, int lang)
{
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            unsigned r = 0, g = 0, b = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    uint32_t c = flag_color(lang, (x + (sx + 0.5f) / 4) / w, (y + (sy + 0.5f) / 4) / h);
                    r += (c >> 16) & 0xFF; g += (c >> 8) & 0xFF; b += c & 0xFF;
                }
            int px = x0 + x, py = y0 + y;
            if (px >= 0 && px < MW && py >= 0 && py < MH)
                fb[py * MW + px] = 0xFF000000u | ((r / 16) << 16) | ((g / 16) << 8) | (b / 16);
        }
    rect(fb, x0 - 1, y0 - 1, w + 2, 1, 0xC0000000u);           /* thin dark frame */
    rect(fb, x0 - 1, y0 + h, w + 2, 1, 0xC0000000u);
    rect(fb, x0 - 1, y0, 1, h, 0xC0000000u);
    rect(fb, x0 + w, y0, 1, h, 0xC0000000u);
}

/* First launch: language from the operating system (pt, en, es, fr); anything else -> English. */
int ga_menu_lang_auto(void)
{
    int lang = 1;
    SDL_Locale *loc = SDL_GetPreferredLocales();
    if (loc) {
        for (SDL_Locale *l = loc; l->language; l++) {
            const char *s = l->language;
            int k = !strncmp(s, "pt", 2) ? 0 : !strncmp(s, "en", 2) ? 1 : !strncmp(s, "es", 2) ? 2 : !strncmp(s, "fr", 2) ? 3 : -1;
            if (k >= 0) { lang = k; break; }
        }
        SDL_free(loc);
    }
    return lang;
}

static const char *IDIOMAS[4] = {"Português", "English", "Español", "Français"};
static const char *HEROI_ARQ[3] = {"char_ax.png", "char_tyris.png", "char_gilius.png"};

#ifndef __ANDROID__
/* simple word wrap for status messages */
static void texto_wrap(uint32_t *fb, const Fonte *f, int x, int y, int maxw, const char *s, uint32_t cor)
{
    char line[256];
    int n = 0;
    line[0] = 0;
    while (*s) {
        const char *e = s;
        char word[128], test[400];
        int wl;
        while (*e && *e != ' ') e++;
        wl = (int)(e - s);
        if (wl > 126) wl = 126;
        memcpy(word, s, (size_t)wl);
        word[wl] = 0;
        snprintf(test, sizeof test, "%s%s%s", line, n ? " " : "", word);
        if (n && texto_w(f, test) > maxw) {
            texto(fb, f, x, y, line, cor, 1);
            y += 28;
            snprintf(line, sizeof line, "%s", word);
        } else snprintf(line, sizeof line, "%s", test);
        n = 1;
        s = *e ? e + 1 : e;
    }
    if (line[0]) texto(fb, f, x, y, line, cor, 1);
}
#endif

int ga_menu_run(SDL_Window *win, SDL_Renderer *ren, const char *dir, GaMenuChoice *c)
{
    Img fundo[9], heroi[3], titulo;
    Fonte fg, fp;
    uint32_t *fb = malloc(MW * MH * 4);
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, MW, MH);
    SDL_GameController *pad = NULL;
    int sel = IT_MENUS, fim = -1, quadro = 0, heroi_ant = c->heroi, troca = 255;
    int item_y[N_IT];
#ifndef __ANDROID__
    int pop = 0, pop_act = -1, pop_sel = 0, pop_job = -1, nova_vista = 0, pop_t = 0;  /* 1 ask, 2 progress, 3 message */
    char tag_nova[64] = "", pop_msg[600] = "";
    ga_update_start(GA_UPD_CHECK);                        /* background update check */
    if (ga_update_available() && !ga_update_pack_installed(0)) c->hd_fundo = c->hd_heroi = 0;
#else
    const int pop = 0;
#endif
#ifdef __ANDROID__
    const int row_start = 166, row_step = 49;
#else
    const int row_start = 150, row_step = 45;
#endif
    for (int i = 0; i < N_IT; i++) item_y[i] = row_start + i * row_step;
    if (c->resolucao != 6) c->resolucao = 4;
    if (c->idioma < 0 || c->idioma >= 4) c->idioma = ga_menu_lang_auto();
    if (c->inicio < 0) c->inicio = 0;      /* "Start" is now just a phase; menus = own button */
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
#ifndef __ANDROID__
    if (getenv("GA_MENU_POP")) {                       /* test: show a pop-up (new, hd or pc6) */
        const char *p = getenv("GA_MENU_POP");
        pop = 1; pop_act = !strcmp(p, "hd") ? GA_UPD_HD : !strcmp(p, "pc6") ? GA_UPD_PC6 : GA_UPD_RELEASE;
        if (pop_act == GA_UPD_RELEASE) snprintf(tag_nova, sizeof tag_nova, "v0.7");
        nova_vista = 1;
    }
#endif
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
#ifndef __ANDROID__
                if (pop) {
                    if (k == SDLK_LEFT || k == SDLK_RIGHT || k == SDLK_a || k == SDLK_d || k == SDLK_TAB) pop_sel ^= 1;
                    else if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE || k == SDLK_z) ativa = 1;
                    else if (k == SDLK_ESCAPE) { if (pop == 1) { pop_sel = 1; ativa = 1; } else pop = 0; }
                    continue;
                }
#endif
                if (k == SDLK_UP || k == SDLK_w) sel = (sel + N_IT - 1) % N_IT;
                else if (k == SDLK_DOWN || k == SDLK_s) sel = (sel + 1) % N_IT;
                else if (k == SDLK_LEFT || k == SDLK_a) mexe = -1;
                else if (k == SDLK_RIGHT || k == SDLK_d) mexe = 1;
                else if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE || k == SDLK_z) ativa = 1;
                else if (k == SDLK_ESCAPE) { if (sel == IT_SAIR) fim = 0; else sel = IT_SAIR; }
                else if (k == SDLK_F11) c->tela_cheia = !c->tela_cheia, SDL_SetWindowFullscreen(win, c->tela_cheia ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
            } else if (e.type == SDL_CONTROLLERBUTTONDOWN) {
                int b = e.cbutton.button;
#ifndef __ANDROID__
                if (pop) {
                    if (b == SDL_CONTROLLER_BUTTON_DPAD_LEFT || b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) pop_sel ^= 1;
                    else if (b == SDL_CONTROLLER_BUTTON_A || b == SDL_CONTROLLER_BUTTON_START) ativa = 1;
                    else if (b == SDL_CONTROLLER_BUTTON_B || b == SDL_CONTROLLER_BUTTON_BACK) { if (pop == 1) { pop_sel = 1; ativa = 1; } else pop = 0; }
                    continue;
                }
#endif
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
#ifndef __ANDROID__
        if (pop) {
            /* buttons: [Yes] at x 300..460, [No] at 500..660, y 380..424 (OK uses the Yes slot, centered) */
            if (my >= 380 && my < 424) {
                if (pop == 1 && mx >= 300 && mx < 460) { pop_sel = 0; if (clicou) ativa = 1; }
                else if (pop == 1 && mx >= 500 && mx < 660) { pop_sel = 1; if (clicou) ativa = 1; }
                else if (pop == 3 && mx >= 400 && mx < 560 && clicou) ativa = 1;
            }
            if (ativa) {
                if (pop == 1 && pop_sel == 0) {
                    if (ga_update_start(pop_act) || ga_update_busy()) { pop_job = pop_act; pop = 2; }
                    else { pop = 3; snprintf(pop_msg, sizeof pop_msg, "%s", POP[c->idioma].error); }
                } else if (pop == 1) {
                    if (pop_act == GA_UPD_HD) c->hd_fundo = c->hd_heroi = 0;
                    pop = 0;
                } else if (pop == 3) pop = 0;
            }
            ativa = 0; mexe = 0;
        }
#endif
        if (!pop && mx >= 470 && mx < MW - 20)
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
#ifndef __ANDROID__
#endif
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
#ifndef __ANDROID__
        if (mexe && !pop && ga_update_available()) {
            if ((sel == IT_FUNDO || sel == IT_HDHEROI) && (c->hd_fundo || c->hd_heroi) && !ga_update_pack_installed(0)) {
                pop = 1; pop_act = GA_UPD_HD; pop_sel = 0;
            } else if (sel == IT_RES && c->resolucao == 6 && !ga_update_pack_installed(1)) {
                pop = 1; pop_act = GA_UPD_PC6; pop_sel = 0;
            }
        }
        /* new version: ask once */
        if (!nova_vista && !pop && ga_update_newer(tag_nova, sizeof tag_nova)) {
            nova_vista = 1; pop = 1; pop_act = GA_UPD_RELEASE; pop_sel = 0;
        }
        /* job progress (also when the pop-up was hidden with Esc) */
        if (pop_job >= 0) {
            GaUpdJob j;
            ga_update_poll(pop_job, &j);
            if (j.state == GA_UPD_DONE) {
                const PopText *pt = &POP[c->idioma];
                snprintf(pop_msg, sizeof pop_msg, "%s", pop_job == GA_UPD_HD ? pt->done_hd : pop_job == GA_UPD_PC6 ? pt->done_pc6 : pt->done_release);
                if (pop_job == GA_UPD_HD) { c->hd_fundo = c->hd_heroi = 1; pop_t = quadro; }
                pop = 3; pop_act = pop_job; pop_job = -1;
            } else if (j.state == GA_UPD_ERROR) {
                snprintf(pop_msg, sizeof pop_msg, "%s: %.200s", POP[c->idioma].error, j.detail);
                pop = 3; pop_act = -1; pop_job = -1;
            }
        }
        /* HD pack installed: restart so the game loads it */
        if (pop == 3 && pop_act == GA_UPD_HD && pop_t && quadro - pop_t > 90) fim = 2;
#endif
        if (c->heroi != heroi_ant) { heroi_ant = c->heroi; troca = 0; }
        if (troca < 255) troca = troca + 24 > 255 ? 255 : troca + 24;

        /* ---- desenho ---- */
        {
            const Img *bg = &fundo[(sel == IT_MENUS || c->inicio < 0) ? 8 : c->inicio];
            if (bg->px) memcpy(fb, bg->px, MW * MH * 4);
            else for (int i = 0; i < MW * MH; i++) fb[i] = 0xFF101018u;
        }
        /* dark panel with gradient to the right */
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
            if (i == IT_IDIOMA) {                      /* flag first: findable in any language */
                draw_flag(fb, 500, y + 3, 42, 28, c->idioma);
                texto(fb, &fp, 554, y + 4, rot, on ? 0xFFFFFFFFu : 0xFFD8D0C0u, 1);
            } else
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
#ifndef __ANDROID__
        if (pop) {
            const PopText *pt = &POP[c->idioma];
            char msg[600] = "";
            int barra = -1;
            for (int k = 0; k < MW * MH; k++) fb[k] = over(0xB0000000u, fb[k], 255);
            rect(fb, 176, 206, 608, 260, 0xFFC89020u);
            rect(fb, 180, 210, 600, 252, 0xF0141418u);
            if (pop == 1) {
                if (pop_act == GA_UPD_RELEASE) snprintf(msg, sizeof msg, pt->newver, tag_nova);
                else snprintf(msg, sizeof msg, "%s", pop_act == GA_UPD_HD ? pt->hd : pt->pc6);
            } else if (pop == 2) {
                GaUpdJob j;
                ga_update_poll(pop_job, &j);
                snprintf(msg, sizeof msg, "%s %d%%", !strcmp(j.detail, "verify") ? pt->verifying :
                         !strcmp(j.detail, "install") ? pt->installing : pt->downloading, j.pct);
                barra = j.pct;
            } else snprintf(msg, sizeof msg, "%s", pop_msg);
            texto_wrap(fb, &fp, 210, 240, 540, msg, 0xFFFFE9A0u);
            if (pop == 1) {
                for (int b = 0; b < 2; b++) {
                    int bx = b ? 500 : 300, on = (pop_sel == b);
                    rect(fb, bx, 380, 160, 44, on ? 0xFFC89020u : 0xFF303038u);
                    texto_c(fb, &fp, bx + 80, 388, b ? pt->no : pt->yes, on ? 0xFFFFFFFFu : 0xFFD0C8B8u);
                }
            } else if (pop == 2) {
                rect(fb, 210, 360, 540, 22, 0xFF202028u);
                rect(fb, 210, 360, 540 * (barra < 0 ? 0 : barra) / 100, 22, 0xFFE0A030u);
                texto_c(fb, &fp, 480, 404, pt->background, 0xA0E0D8C8u);
            } else {
                rect(fb, 400, 380, 160, 44, 0xFFC89020u);
                texto_c(fb, &fp, 480, 388, pt->ok, 0xFFFFFFFFu);
            }
        }
#endif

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
        if (getenv("GA_MENU_SHOT") && quadro == 20) {   /* proof without window: records and exits */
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
