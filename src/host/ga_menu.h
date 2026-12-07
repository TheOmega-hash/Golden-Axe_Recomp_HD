/* ga_menu.h — HD opening menu (before the game), in the X-Men HD style.
 *
 * Custom screen 960x672 (4:3, with window borders): background = HD art of the
 * chosen level (blurred), large hero on the left, title and options on the right.
 * Keyboard (arrows/WASD, Enter/Space/Z, Esc), mouse (move/click, scroll) and
 * controller (directional/analog, A/Start, B). Assets are in data/menu/
 * (tools/menu_assets.py + hero art). */
#ifndef GA_MENU_H
#define GA_MENU_H
#include <SDL.h>

typedef struct GaMenuChoice {
    int resolucao;   /* render HD no PC: 4 ou 6 vezes */
    int idioma;       /* 0 Portuguese, 1 English, 2 Spanish, 3 French */
    int heroi;        /* 0 Ax, 1 Tyris, 2 Gilius                         */
    int inicio;       /* -1 = game title screen; 0..7 = direct level */
    int hd_fundo;     /* 1 = HD background                                    */
    int hd_heroi;     /* 1 = personagens HD                              */
    int tela_cheia;   /* 1 = fullscreen                                        */
} GaMenuChoice;

/* Runs the menu in the host window/renderer. `c` enters with current values and
 * exits with the selection. Returns 1 = play, 0 = quit. `dir` = assets folder. */
/* Language index from the system locale: 0 pt, 1 en, 2 es, 3 fr (default 1). */
int ga_menu_lang_auto(void);

int ga_menu_run(SDL_Window *win, SDL_Renderer *ren, const char *dir, GaMenuChoice *c);

#endif
