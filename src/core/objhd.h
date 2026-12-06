/* objhd.h — imagem HD inteira por objeto (modelo do X-Men HD).
 *
 * Em vez de trocar tile a tile, cada objeto do jogo (jogador, inimigo, efeito)
 * é composto em 1x a partir das entradas da tabela de sprites que ele ocupou
 * (o port registra isso em `obj_emit_cells`, $B5CE: oam_slot_first/count).
 * A forma 1x vira uma chave; se o pacote tem uma imagem para ela, o VDP
 * esconde as células do objeto (o que está atrás é composto normalmente) e
 * desenha a imagem inteira por cima.
 *
 * Chave: `forma` = FNV-1a de (w, h, índice de cor de cada pixel) e `cores` =
 * FNV-1a das cores RGB das linhas de paleta usadas. Arquivos do pacote:
 *   <forma>_<cores>.png   exata (8+8 dígitos hex)
 *   <forma>.png           vale para qualquer paleta (flash de dano etc.)
 *   + .txt opcional: "escala ox oy" (pixel da imagem que cai no canto
 *     superior esquerdo da caixa 1x). Sem .txt: escala = largura/caixa, 0 0.
 * A imagem também serve para o objeto ESPELHADO (o hash da forma espelhada é
 * procurado e a imagem é desenhada invertida).
 */
#ifndef GA_OBJHD_H
#define GA_OBJHD_H
#include <stdint.h>
#include "vdp.h"

typedef struct ObjHdInfo {            /* um objeto do quadro (dado do jogo)   */
    uint8_t first, count;             /* entradas da SAT (oam_slot_*)         */
    uint8_t type;                     /* byte 0 do objeto ($D000 + 128*slot)  */
    uint8_t group;                    /* 0 ax, 1 tyris, 2 gilius, 0xFF outro  */
    uint32_t frame;                   /* +$0A: ponteiro do quadro na ROM      */
    int16_t org_x, org_y;             /* origem do objeto na TELA (1x, sem xoff):
                                       * +$1C - 128 e +$18 - 128 ($B5CE)       */
} ObjHdInfo;

struct ObjHd;
typedef struct ObjHd ObjHd;

ObjHd *objhd_new(void);
void   objhd_free(ObjHd *o);
/* Indexa os PNGs de `dir` (e subpastas); carrega sob demanda. Devolve o nº. */
int    objhd_load_dir(ObjHd *o, const char *dir);
int    objhd_count(const ObjHd *o);
/* Monta as imagens do quadro no VDP (v->objdraw / v->spr_hide). `n` objetos.
 * Com `o` NULL ou vazio, limpa (render idêntico ao original). */
int    objhd_frame(ObjHd *o, Vdp *v, const ObjHdInfo *info, int n);
/* Captura: grava cada forma ainda não vista em `dir/<grupo>/<forma>_<cores>.png`
 * (1x, RGBA) + .json. Devolve quantas novas gravou no quadro. */
int    objhd_dump(ObjHd *o, const Vdp *v, const ObjHdInfo *info, int n,
                  const char *dir, const char *scene, uint32_t frame_no);
/* Magia do plano A: cada explosão (componente de células) vira imagem inteira
 * (pacote: <forma>.png; ver tools/pahd_comp.py). Chamar DEPOIS do objhd_frame. */
int    objhd_plane(ObjHd *o, Vdp *v);
/* estatística do último quadro: objetos com imagem / sem imagem */
void   objhd_stats(const ObjHd *o, int *hit, int *miss);

#endif
