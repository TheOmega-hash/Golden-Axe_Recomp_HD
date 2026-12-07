/* ga_touch.c — screen control and physical control. See ga_touch.h. */
#include "ga_touch.h"
#include <math.h>
#include <string.h>

#define NF 10
typedef struct { SDL_FingerID id; float x, y; int on; } Dedo;
static Dedo dedos[NF];
static SDL_GameController *ctl[4];
static int toque_visto, W = 1920, H = 1080, back_quadros;
static int hd_requested;
#ifdef __ANDROID__
static SDL_FingerID hd_finger;
static int hd_finger_down;
#endif
static SDL_FRect hd_rect(void)
{
    float s = (float)(W < H ? W : H), m = s * 0.05f;
    SDL_FRect r = { W - m - s * 0.16f, m * 0.6f, s * 0.16f, s * 0.081f };
    return r;
}
int ga_pad_take_hd_toggle(void)
{
    int requested = hd_requested;
    hd_requested = 0;
    return requested;
}

void ga_pad_init(void)
{
    SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (SDL_IsGameController(i))
            for (int k = 0; k < 4; k++)
                if (!ctl[k]) { ctl[k] = SDL_GameControllerOpen(i); break; }
}

static int tem_controle(void)
{
    for (int k = 0; k < 4; k++) if (ctl[k]) return 1;
    return 0;
}

void ga_pad_event(const SDL_Event *e)
{
    int i;
    switch (e->type) {
    case SDL_FINGERDOWN:
#ifdef __ANDROID__
        {
            SDL_FRect r = hd_rect();
            float x = e->tfinger.x * W, y = e->tfinger.y * H;
            if (x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h) {
                hd_requested = 1;
                hd_finger = e->tfinger.fingerId;
                hd_finger_down = 1;
                break;
            }
        }
#endif
        /* fall through */
    case SDL_FINGERMOTION:
#ifdef __ANDROID__
        if (hd_finger_down && e->tfinger.fingerId == hd_finger) break;
#endif
        toque_visto = 1;
        for (i = 0; i < NF; i++) if (dedos[i].on && dedos[i].id == e->tfinger.fingerId) break;
        if (i == NF) for (i = 0; i < NF; i++) if (!dedos[i].on) break;
        if (i < NF) { dedos[i].id = e->tfinger.fingerId; dedos[i].x = e->tfinger.x; dedos[i].y = e->tfinger.y; dedos[i].on = 1; }
        break;
    case SDL_FINGERUP:
#ifdef __ANDROID__
        if (hd_finger_down && e->tfinger.fingerId == hd_finger) { hd_finger_down = 0; break; }
#endif
        for (i = 0; i < NF; i++) if (dedos[i].on && dedos[i].id == e->tfinger.fingerId) dedos[i].on = 0;
        break;
    case SDL_CONTROLLERDEVICEADDED:
        for (int k = 0; k < 4; k++) {
            if (ctl[k] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(ctl[k])) ==
                              SDL_JoystickGetDeviceInstanceID(e->cdevice.which)) break;
            if (!ctl[k]) { ctl[k] = SDL_GameControllerOpen(e->cdevice.which); break; }
        }
        break;
    case SDL_CONTROLLERDEVICEREMOVED:
        for (int k = 0; k < 4; k++)
            if (ctl[k] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(ctl[k])) == e->cdevice.which) {
                SDL_GameControllerClose(ctl[k]); ctl[k] = NULL;
            }
        break;
    case SDL_KEYDOWN:   /* Android "back" button = START (pause) */
        if (e->key.keysym.sym == SDLK_AC_BACK) back_quadros = 8;
        break;
    default: break;
    }
}

/* ---- positions (in output pixels) ---- */
typedef struct { float x, y, r; } Circ;
static void layout(Circ *dp, Circ *ba, Circ *bb, Circ *bc, SDL_FRect *st)
{
    float s = (float)(W < H ? W : H), m = s * 0.05f;
    float R = s * 0.15f, rb = s * 0.085f;
    dp->x = m + R * 1.25f; dp->y = H - m - R * 1.25f; dp->r = R;
    ba->x = W - m - rb * 6.2f; ba->y = H - m - rb * 1.3f; ba->r = rb;
    bb->x = W - m - rb * 3.7f; bb->y = H - m - rb * 2.2f; bb->r = rb;
    bc->x = W - m - rb * 1.2f; bc->y = H - m - rb * 3.1f; bc->r = rb;
    st->w = rb * 2.6f; st->h = rb * 0.95f; st->x = (W - st->w) / 2; st->y = m * 0.6f;
}

static uint8_t botoes_toque(void)
{
    Circ dp, a, b, c;
    SDL_FRect st;
    uint8_t v = 0xFF;
    layout(&dp, &a, &b, &c, &st);
    for (int i = 0; i < NF; i++) {
        float x, y, dx, dy, d;
        if (!dedos[i].on) continue;
        x = dedos[i].x * W; y = dedos[i].y * H;
        dx = x - dp.x; dy = y - dp.y; d = sqrtf(dx * dx + dy * dy);
        if (d < dp.r * 1.9f && d > dp.r * 0.15f) {
            if (dx < -0.38f * d) v &= (uint8_t)~0x04;
            if (dx > 0.38f * d) v &= (uint8_t)~0x08;
            if (dy < -0.38f * d) v &= (uint8_t)~0x01;
            if (dy > 0.38f * d) v &= (uint8_t)~0x02;
            continue;
        }
        {
            const Circ *bt[3] = { &a, &b, &c };
            const uint8_t mk[3] = { 0x40, 0x10, 0x20 };
            int best = -1; float bd = 1e9f;
            for (int k = 0; k < 3; k++) {
                float ex = x - bt[k]->x, ey = y - bt[k]->y, dd = sqrtf(ex * ex + ey * ey);
                if (dd < bt[k]->r * 1.45f && dd < bd) { bd = dd; best = k; }
            }
            if (best >= 0) { v &= (uint8_t)~mk[best]; continue; }
        }
        if (x >= st.x - st.h && x <= st.x + st.w + st.h && y <= st.y + st.h * 2.2f) v &= (uint8_t)~0x80;
    }
    return v;
}

static uint8_t botoes_controle(void)
{
    uint8_t v = 0xFF;
    for (int k = 0; k < 4; k++) {
        SDL_GameController *g = ctl[k];
        int ax, ay;
        if (!g) continue;
        ax = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_LEFTX);
        ay = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_LEFTY);
        if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_DPAD_UP) || ay < -16000) v &= (uint8_t)~0x01;
        if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_DPAD_DOWN) || ay > 16000) v &= (uint8_t)~0x02;
        if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_DPAD_LEFT) || ax < -16000) v &= (uint8_t)~0x04;
        if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_DPAD_RIGHT) || ax > 16000) v &= (uint8_t)~0x08;
        if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_A)) v &= (uint8_t)~0x10;   /* B: golpe  */
        if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_B)) v &= (uint8_t)~0x20;   /* C: pulo   */
        if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_X) ||
            SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_Y)) v &= (uint8_t)~0x40;   /* A: magia  */
        if (SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_START) ||
            SDL_GameControllerGetButton(g, SDL_CONTROLLER_BUTTON_BACK)) v &= (uint8_t)~0x80;
    }
    return v;
}

uint8_t ga_pad_buttons(void)
{
    uint8_t v = botoes_controle();
    if (ga_pad_visible()) v &= botoes_toque();
    if (back_quadros > 0) { back_quadros--; v &= (uint8_t)~0x80; }
    return v;
}

int ga_pad_visible(void)
{
#ifdef __ANDROID__
    return toque_visto || !tem_controle();
#else
    return toque_visto;
#endif
}

/* ---- desenho ---- */
static void circulo(SDL_Renderer *r, float cx, float cy, float rad)
{
    for (int y = (int)-rad; y <= (int)rad; y++) {
        float w = sqrtf(rad * rad - (float)y * y);
        SDL_RenderDrawLineF(r, cx - w, cy + y, cx + w, cy + y);
    }
}

static const char *GLIFO(char c)
{   /* 5x7, lines from top to bottom */
    switch (c) {
    case 'F': return "11111100001000011110100001000010000";
    case 'N': return "10001110011010110011100011000110001";
    case 'E': return "11111100001000011110100001000011111";
    case 'G': return "01111100001000010111100011000101111";
    case 'I': return "11111001000010000100001000010011111";
    case 'L': return "10000100001000010000100001000011111";
    case 'J': return "00111000100001000010100101001001100";
    case 'K': return "10001100101010011000101001001010001";
    case 'M': return "10001110111010110101100011000110001";
    case 'O': return "01110100011000110001100011000101110";
    case 'P': return "11110100011000111110100001000010000";
    case 'Q': return "01110100011000110001101011001001101";
    case 'U': return "10001100011000110001100011000101110";
    case 'H': return "10001100011000111111100011000110001";
    case 'D': return "11110100011000110001100011000111110";
    case 'A': return "01110100011000111111100011000110001";
    case 'B': return "11110100011000111110100011000111110";
    case 'C': return "01111100001000010000100001000001111";
    case 'S': return "01111100001000001110000010000111110";
    case 'T': return "11111001000010000100001000010000100";
    case 'R': return "11110100011000111110101001001010001";
    default: return NULL;
    }
}

static void texto(SDL_Renderer *r, const char *s, float cx, float cy, float px)
{
    int n = (int)strlen(s);
    float x0 = cx - (n * 6 - 1) * px / 2, y0 = cy - 3.5f * px;
    for (int i = 0; i < n; i++) {
        const char *g = GLIFO(s[i]);
        if (!g) continue;
        for (int y = 0; y < 7; y++)
            for (int x = 0; x < 5; x++)
                if (g[y * 5 + x] == '1') {
                    SDL_FRect q = { x0 + (i * 6 + x) * px, y0 + y * px, px, px };
                    SDL_RenderFillRectF(r, &q);
                }
    }
}

/* Capsule with the same background and border as action controls. */
static void capsula(SDL_Renderer *r, const SDL_FRect *box, int pressed)
{
    float radius = box->h * .5f;
    SDL_SetRenderDrawColor(r, pressed ? 228 : 28, pressed ? 161 : 27,
                           pressed ? 70 : 35, pressed ? 210 : 175);
    for (int y = 0; y < (int)box->h; y++) {
        float dy = (float)y + .5f - radius;
        float edge = radius - sqrtf(fmaxf(0, radius * radius - dy * dy));
        SDL_RenderDrawLineF(r, box->x + edge, box->y + y,
                           box->x + box->w - edge, box->y + y);
    }
    SDL_SetRenderDrawColor(r, 240, 212, 150, 190);
    SDL_RenderDrawLineF(r, box->x + radius, box->y + 2, box->x + box->w - radius, box->y + 2);
    SDL_RenderDrawLineF(r, box->x + radius, box->y + box->h - 2, box->x + box->w - radius, box->y + box->h - 2);
    for (int j = 0; j < 24; j++) {
        float t = 1.5707963f + 3.1415926f * j / 24, u = 1.5707963f + 3.1415926f * (j + 1) / 24;
        SDL_RenderDrawLineF(r, box->x+radius+cosf(t)*(radius-2), box->y+radius+sinf(t)*(radius-2),
                            box->x+radius+cosf(u)*(radius-2), box->y+radius+sinf(u)*(radius-2));
        t -= 3.1415926f; u -= 3.1415926f;
        SDL_RenderDrawLineF(r, box->x+box->w-radius+cosf(t)*(radius-2), box->y+radius+sinf(t)*(radius-2),
                            box->x+box->w-radius+cosf(u)*(radius-2), box->y+radius+sinf(u)*(radius-2));
    }
}

/* Polygons in coordinates relative to the radius, rasterized by SDL. */
typedef struct { float x, y; } Ponto;
static void poligono(SDL_Renderer *r, float cx, float cy, float size,
                     const Ponto *p, int n)
{
    float miny = p[0].y, maxy = p[0].y;
    for (int i = 1; i < n; i++) { if (p[i].y < miny) miny = p[i].y; if (p[i].y > maxy) maxy = p[i].y; }
    for (int y = (int)(cy + miny * size); y <= (int)(cy + maxy * size); y++) {
        float scan = ((float)y + 0.5f - cy) / size, x[24]; int count = 0;
        for (int i = 0; i < n; i++) {
            Ponto a = p[i], b = p[(i + 1) % n];
            if ((a.y <= scan && b.y > scan) || (b.y <= scan && a.y > scan))
                x[count++] = a.x + (scan - a.y) * (b.x - a.x) / (b.y - a.y);
        }
        for (int i = 1; i < count; i++) { float v = x[i]; int j = i; while (j && x[j-1] > v) { x[j] = x[j-1]; j--; } x[j] = v; }
        for (int i = 0; i + 1 < count; i += 2)
            SDL_RenderDrawLineF(r, cx + x[i]*size, (float)y, cx + x[i+1]*size, (float)y);
    }
}
static void icone_acao(SDL_Renderer *r, const Circ *b, int tipo, int heroi)
{
    float x = b->x, y = b->y - b->r * 0.12f, z = b->r;
    static const Ponto jump[] = {{-.45f,-.12f},{0,-.56f},{.45f,-.12f},{.20f,-.12f},{.20f,.25f},{-.20f,.25f},{-.20f,-.12f}};
    static const Ponto sword[] = {{-.42f,.25f},{.23f,-.40f},{.52f,-.52f},{.40f,-.23f},{-.25f,.42f}};
    static const Ponto guard[] = {{-.48f,.08f},{-.08f,.48f},{-.17f,.56f},{-.56f,.17f}};
    static const Ponto flame[] = {{0,-.62f},{.04f,-.24f},{.22f,-.36f},{.40f,-.03f},{.36f,.23f},{.18f,.40f},{-.12f,.40f},{-.34f,.20f},{-.37f,-.02f},{-.16f,-.35f},{-.12f,-.10f}};
    static const Ponto flame_inner[] = {{0,-.15f},{.17f,.09f},{.14f,.25f},{0,.32f},{-.16f,.24f},{-.14f,.08f}};
    static const Ponto bolt[] = {{.08f,-.62f},{-.35f,.01f},{-.05f,.01f},{-.17f,.43f},{.40f,-.19f},{.08f,-.19f},{.25f,-.62f}};
    static const Ponto burst[] = {{0,-.60f},{.12f,-.29f},{.43f,-.46f},{.29f,-.12f},{.56f,0},{.29f,.10f},{.41f,.38f},{.12f,.27f},{0,.48f},{-.12f,.27f},{-.41f,.38f},{-.29f,.10f},{-.56f,0},{-.29f,-.12f},{-.43f,-.46f},{-.12f,-.29f}};
    SDL_SetRenderDrawColor(r, 255, 250, 232, 240);
    if (tipo == 2) poligono(r,x,y,z,jump,7);
    else if (tipo == 1) {
        poligono(r,x,y,z,sword,5); SDL_SetRenderDrawColor(r,255,201,100,245);
        poligono(r,x,y,z,guard,4);
    } else if (heroi == 1) {
        SDL_SetRenderDrawColor(r,255,130,45,245); poligono(r,x,y,z,flame,11);
        SDL_SetRenderDrawColor(r,255,238,142,255); poligono(r,x,y,z,flame_inner,6);
    } else if (heroi == 2) {
        SDL_SetRenderDrawColor(r,255,238,116,255); poligono(r,x,y,z,bolt,7);
    } else {
        SDL_SetRenderDrawColor(r,255,191,79,245); poligono(r,x,y,z,burst,16);
        SDL_SetRenderDrawColor(r,255,246,207,245); circulo(r,x,y,z*.14f);
    }
}

static int pad_lang = -1;

/* system language (same rule as the title menu): pt, en, es, fr; anything else -> English */
static int pad_lang_auto(void)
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

void ga_pad_set_lang(int lang)
{
    pad_lang = lang;
}

void ga_pad_draw(SDL_Renderer *r, int hd_on, int heroi)
{
    Circ dp, a, b, c;
    SDL_FRect st;
    uint8_t v;
    int w, h;
    if (SDL_GetRendererOutputSize(r, &w, &h) == 0 && w > 0 && h > 0) { W = w; H = h; }
#ifdef __ANDROID__
    {
        SDL_FRect button = hd_rect();
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
        capsula(r, &button, 0);
        SDL_SetRenderDrawColor(r, 255, 250, 232, 240);
        texto(r, "HD", button.x + button.w * .30f, button.y + button.h * .5f, button.h * .065f);
        SDL_SetRenderDrawColor(r, hd_on ? 115 : 180, hd_on ? 230 : 175, hd_on ? 138 : 170, 245);
        texto(r, hd_on ? "ON" : "OFF", button.x + button.w * .73f, button.y + button.h * .5f, button.h * .045f);
    }
#else
    (void)hd_on;
#endif
    if (!ga_pad_visible()) return;
    layout(&dp, &a, &b, &c, &st);
    v = botoes_toque();
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    /* direcional: base + cruz */
    SDL_SetRenderDrawColor(r, 255, 255, 255, 28);
    circulo(r, dp.x, dp.y, dp.r * 1.15f);
    {
        float bw = dp.r * 0.62f, L = dp.r * 1.0f;
        SDL_FRect hz = { dp.x - L, dp.y - bw / 2, 2 * L, bw }, vt = { dp.x - bw / 2, dp.y - L, bw, 2 * L };
        SDL_SetRenderDrawColor(r, 230, 230, 230, 70);
        SDL_RenderFillRectF(r, &hz); SDL_RenderFillRectF(r, &vt);
        SDL_SetRenderDrawColor(r, 255, 210, 90, 150);
        if (!(v & 0x01)) { SDL_FRect q = { dp.x - bw / 2, dp.y - L, bw, L * 0.55f }; SDL_RenderFillRectF(r, &q); }
        if (!(v & 0x02)) { SDL_FRect q = { dp.x - bw / 2, dp.y + L * 0.45f, bw, L * 0.55f }; SDL_RenderFillRectF(r, &q); }
        if (!(v & 0x04)) { SDL_FRect q = { dp.x - L, dp.y - bw / 2, L * 0.55f, bw }; SDL_RenderFillRectF(r, &q); }
        if (!(v & 0x08)) { SDL_FRect q = { dp.x + L * 0.45f, dp.y - bw / 2, L * 0.55f, bw }; SDL_RenderFillRectF(r, &q); }
    }
    {
        const Circ *bt[3] = { &a, &b, &c };
        const uint8_t mk[3] = { 0x40, 0x10, 0x20 };
        static const char *NM[4][3] = {
            { "MAGIA", "ATAQUE", "PULO" }, { "MAGIC", "ATTACK", "JUMP" },
            { "MAGIA", "ATAQUE", "SALTO" }, { "MAGIE", "ATTAQUE", "SAUT" } };
        if (pad_lang < 0 || pad_lang > 3) pad_lang = pad_lang_auto();   /* not chosen yet: system language */
        const char *const *nm = NM[pad_lang];
        for (int k = 0; k < 3; k++) {
            int on = !(v & mk[k]);
            SDL_SetRenderDrawColor(r, on ? 228 : 28, on ? 161 : 27, on ? 70 : 35, on ? 210 : 150);
            circulo(r, bt[k]->x, bt[k]->y, bt[k]->r);
            SDL_SetRenderDrawColor(r, 240, 212, 150, on ? 230 : 160);
            for (int j = 0; j < 64; j++) {
                float t = 6.2831853f * j / 64, t2 = 6.2831853f * (j + 1) / 64;
                SDL_RenderDrawLineF(r, bt[k]->x+cosf(t)*bt[k]->r*.91f,bt[k]->y+sinf(t)*bt[k]->r*.91f,
                                   bt[k]->x+cosf(t2)*bt[k]->r*.91f,bt[k]->y+sinf(t2)*bt[k]->r*.91f);
            }
            icone_acao(r, bt[k], k, heroi);
            SDL_SetRenderDrawColor(r, 255, 255, 255, 230);
            texto(r, nm[k], bt[k]->x, bt[k]->y + bt[k]->r * .61f, bt[k]->r * .047f);
        }
    }
    capsula(r, &st, !(v & 0x80));
    SDL_SetRenderDrawColor(r, 255, 250, 232, 235);
    {
        SDL_FRect bar1 = { st.x + st.w * .18f, st.y + st.h * .28f, st.h * .09f, st.h * .44f };
        SDL_FRect bar2 = { st.x + st.w * .18f + st.h * .16f, st.y + st.h * .28f, st.h * .09f, st.h * .44f };
        SDL_RenderFillRectF(r, &bar1); SDL_RenderFillRectF(r, &bar2);
    }
    texto(r, "START", st.x + st.w * .64f, st.y + st.h / 2, st.h * .064f);
}
