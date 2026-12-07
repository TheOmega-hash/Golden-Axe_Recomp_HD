/* ga_touch.h — screen control (touch) and physical control (SDL GameController)
 * for the game: directional left, A B C right, START top.
 * Buttons appear in the format of machine controller 1 (active-low bits:
 * 0x01 up, 0x02 down, 0x04 left, 0x08 right, 0x10 B, 0x20 C,
 * 0x40 A, 0x80 Start). */
#ifndef GA_TOUCH_H
#define GA_TOUCH_H
#include <SDL.h>
#include <stdint.h>

void    ga_pad_init(void);
void    ga_pad_event(const SDL_Event *e);
uint8_t ga_pad_buttons(void);                 /* 0xFF = nada apertado */
/* draws the touch controller over the frame (on renderer, in pixels) */
void    ga_pad_draw(SDL_Renderer *r, int hd_on, int heroi);
/* Button labels follow the menu language: 0 pt, 1 en, 2 es, 3 fr (-1 = system language). */
void    ga_pad_set_lang(int lang);
int     ga_pad_take_hd_toggle(void);
/* 1 = show touch controller (Android without physical controller, or touched) */
int     ga_pad_visible(void);

#endif
