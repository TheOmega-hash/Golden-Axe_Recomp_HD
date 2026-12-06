/* ga_touch.h — controle na tela (toque) e controle físico (SDL GameController)
 * para o jogo: direcional à esquerda, A B C à direita, START no alto.
 * Os botões saem no formato do controle 1 da máquina (bits ativos-baixo:
 * 0x01 cima, 0x02 baixo, 0x04 esquerda, 0x08 direita, 0x10 B, 0x20 C,
 * 0x40 A, 0x80 Start). */
#ifndef GA_TOUCH_H
#define GA_TOUCH_H
#include <SDL.h>
#include <stdint.h>

void    ga_pad_init(void);
void    ga_pad_event(const SDL_Event *e);
uint8_t ga_pad_buttons(void);                 /* 0xFF = nada apertado */
/* desenha o controle de toque por cima do quadro (no renderer, em pixels) */
void    ga_pad_draw(SDL_Renderer *r, int hd_on, int heroi);
int     ga_pad_take_hd_toggle(void);
/* 1 = mostrar o controle de toque (Android sem controle físico, ou tocou) */
int     ga_pad_visible(void);

#endif
