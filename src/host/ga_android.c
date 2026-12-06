/* ga_android.c — preparo no Android (antes do main do jogo).
 * Os arquivos do jogo (cenário HD, personagens, HUD, menu e a ROM) vêm nos
 * assets do APK, listados em assets/manifest.txt ("tamanho caminho" por
 * linha). Na 1a abertura (ou quando o tamanho muda) cada um é copiado para o
 * armazenamento do app, com uma barra de progresso; depois o processo entra
 * nessa pasta (chdir) e o jogo lê tudo pelos mesmos caminhos do PC.
 * O registro (stdout) vai para <armazenamento>/ga_log.txt e, se der, também
 * para /storage/emulated/0/Android/media/com.goldenaxe.hd/ga_log.txt. */
#ifdef __ANDROID__
#include <SDL.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "ga_android.h"

static char base[600];

static void mkdirs(const char *p)
{
    char t[700];
    snprintf(t, sizeof t, "%s", p);
    for (char *c = t + 1; *c; c++)
        if (*c == '/') { *c = 0; mkdir(t, 0755); *c = '/'; }
    mkdir(t, 0755);
}

static long tamanho(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 ? (long)st.st_size : -1;
}

static int copia(const char *rel, const char *dst, long *feito, long total,
                 SDL_Renderer *r, int w, int h)
{
    SDL_RWops *in = SDL_RWFromFile(rel, "rb");
    char part[720], dir[700];
    static char buf[1 << 20];
    FILE *f;
    size_t n;
    if (!in) { printf("[android] asset ausente: %s\n", rel); return 0; }
    snprintf(dir, sizeof dir, "%s", dst);
    if (strrchr(dir, '/')) { *strrchr(dir, '/') = 0; mkdirs(dir); }
    snprintf(part, sizeof part, "%s.part", dst);
    if (!(f = fopen(part, "wb"))) { SDL_RWclose(in); return 0; }
    while ((n = SDL_RWread(in, buf, 1, sizeof buf)) > 0) {
        fwrite(buf, 1, n, f);
        *feito += (long)n;
        if (r) {   /* barra de progresso */
            SDL_Event e;
            SDL_Rect fundo = { w / 6, h / 2 - h / 40, w * 2 / 3, h / 20 };
            SDL_Rect barra = fundo;
            while (SDL_PollEvent(&e)) { }
            barra.w = (int)((double)fundo.w * (double)*feito / (double)(total > 0 ? total : 1));
            SDL_SetRenderDrawColor(r, 12, 10, 8, 255); SDL_RenderClear(r);
            SDL_SetRenderDrawColor(r, 60, 50, 40, 255); SDL_RenderFillRect(r, &fundo);
            SDL_SetRenderDrawColor(r, 230, 180, 60, 255); SDL_RenderFillRect(r, &barra);
            SDL_RenderPresent(r);
        }
    }
    fclose(f);
    SDL_RWclose(in);
    return rename(part, dst) == 0;
}

int ga_android_prepare(void)
{
    const char *ext = SDL_AndroidGetExternalStoragePath();
    SDL_RWops *rw;
    char *txt = NULL, path[800], logp[700];
    long total = 0, feito = 0;
    int nfalta = 0;
    snprintf(base, sizeof base, "%s", ext ? ext : SDL_AndroidGetInternalStoragePath());
    mkdirs(base);
    /* registro */
    mkdirs("/storage/emulated/0/Android/media/com.goldenaxe.hd");
    if (!freopen("/storage/emulated/0/Android/media/com.goldenaxe.hd/ga_log.txt", "w", stdout)) {
        snprintf(logp, sizeof logp, "%s/ga_log.txt", base);
        freopen(logp, "w", stdout);
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    dup2(fileno(stdout), 2);
    printf("[android] armazenamento: %s\n", base);
    /* manifesto */
    rw = SDL_RWFromFile("manifest.txt", "rb");
    if (rw) {
        Sint64 n = SDL_RWsize(rw);
        txt = calloc(1, (size_t)(n > 0 ? n : 0) + 1);
        if (txt && n > 0) SDL_RWread(rw, txt, 1, (size_t)n);
        SDL_RWclose(rw);
    }
    if (txt) {
        /* 1a passada: o que falta copiar */
        for (char *l = txt; *l;) {
            char *e = strchr(l, '\n'), *sp;
            long sz;
            if (e) *e = 0;
            if ((sp = strchr(l, ' '))) {
                char *rel = sp + 1;
                size_t L = strlen(rel);
                if (L && rel[L - 1] == '\r') rel[L - 1] = 0;
                sz = atol(l);
                snprintf(path, sizeof path, "%s/%s", base, rel);
                if (tamanho(path) != sz) { total += sz; nfalta++; }
            }
            if (!e) break;
            *e = '\n'; l = e + 1;
        }
        printf("[android] %d arquivo(s) a copiar (%ld bytes)\n", nfalta, total);
        if (nfalta) {
            SDL_Window *w = NULL;
            SDL_Renderer *r = NULL;
            int ww = 1280, wh = 720;
            if (SDL_Init(SDL_INIT_VIDEO) == 0) {
                w = SDL_CreateWindow("Golden Axe HD", 0, 0, 0, 0, SDL_WINDOW_FULLSCREEN_DESKTOP);
                if (w) r = SDL_CreateRenderer(w, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
                if (r) SDL_GetRendererOutputSize(r, &ww, &wh);
            }
            for (char *l = txt; *l;) {
                char *e = strchr(l, '\n'), *sp;
                if (e) *e = 0;
                if ((sp = strchr(l, ' '))) {
                    char *rel = sp + 1;
                    size_t L = strlen(rel);
                    if (L && rel[L - 1] == '\r') rel[L - 1] = 0;
                    snprintf(path, sizeof path, "%s/%s", base, rel);
                    if (tamanho(path) != atol(l) && !copia(rel, path, &feito, total, r, ww, wh))
                        printf("[android] falhou: %s\n", rel);
                }
                if (!e) break;
                l = e + 1;
            }
            if (r) SDL_DestroyRenderer(r);
            if (w) SDL_DestroyWindow(w);
        }
        free(txt);
    } else {
        printf("[android] sem manifest.txt nos assets\n");
    }
    if (chdir(base) != 0) printf("[android] chdir falhou: %s\n", strerror(errno));
    return 1;
}
#endif
