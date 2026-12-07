/* ga_menu.h — menu de abertura HD (antes do jogo), no estilo do X-Men HD.
 *
 * Tela própria 960x672 (4:3, com tarjas na janela): fundo = arte HD da fase
 * escolhida (desfocada), herói grande à esquerda, título e opções à direita.
 * Teclado (setas/WASD, Enter/Espaço/Z, Esc), mouse (passar/clicar, roda) e
 * controle (direcional/analógico, A/Start, B). As peças ficam em data/menu/
 * (tools/menu_assets.py + as artes dos heróis). */
#ifndef GA_MENU_H
#define GA_MENU_H
#include <SDL.h>

typedef struct GaMenuChoice {
    int resolucao;   /* render HD no PC: 4 ou 6 vezes */
    int idioma;       /* 0 português, 1 inglês, 2 espanhol, 3 francês */
    int heroi;        /* 0 Ax, 1 Tyris, 2 Gilius                         */
    int inicio;       /* -1 = tela de título do jogo; 0..7 = fase direto */
    int hd_fundo;     /* 1 = fundo HD                                    */
    int hd_heroi;     /* 1 = personagens HD                              */
    int tela_cheia;   /* 1 = tela cheia                                  */
} GaMenuChoice;

/* Roda o menu na janela/renderer do host. `c` entra com os valores atuais e
 * sai com a escolha. Devolve 1 = jogar, 0 = sair. `dir` = pasta das peças. */
int ga_menu_run(SDL_Window *win, SDL_Renderer *ren, const char *dir, GaMenuChoice *c);

#endif
