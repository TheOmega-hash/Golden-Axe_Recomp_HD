/* ga_smoke.h — sistema de partículas de fumaça/poeira/neblina do port.
 *
 * Módulo OPCIONAL e puramente visual: ele não lê nem escreve a RAM do jogo e
 * não conhece o VDP. O host alimenta os EVENTOS (posição/estado do jogador,
 * magia, câmera), o módulo envelhece as partículas e rasteriza duas camadas de
 * overlay (meio e neblina) em resolução BASE; o `vdp_render` (src/core/vdp.c)
 * as compõe por cima do quadro do console, ampliadas por pixel inteiro junto
 * com o resto do quadro, quando o ponteiro `Vdp.smoke` está ligado. Com o modo
 * 0 (desligado) nenhum pixel é alterado — é a prova de paridade byte a byte.
 *
 * Camadas (ordem de composição do render):
 *   FOG_BACK  — atrás dos planos (só aparece onde o VDP é transparente);
 *   MID       — poeira e magia: por cima dos planos e ATRÁS dos sprites;
 *   FOG_FRONT — na frente de tudo (neblina ambiente, alfa baixo).
 *
 * Arte: pasta com PNGs `poeira_*.png`, `magia_*.png`, `neblina_*.png` (ou
 * `dust_*`, `magic_*`, `fog_*`); qualquer tamanho, amostra nearest, quadros em
 * ordem alfabética. Sem arquivo do tipo, o módulo GERA a arte padrão em memória
 * (nada depende de arquivo externo). Ver data/mods/fumaca/README.md.
 *
 * Tudo em coordenadas de TELA do quadro do host (base, já com o xoff do
 * widescreen quando for o caso): x em 0..base_w-1, y em 0..223.
 */
#ifndef GA_SMOKE_H
#define GA_SMOKE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bits do modo (F5 cicla 0 -> 1 -> 3 -> 7 -> 0). */
#define GA_SMOKE_OFF   0
#define GA_SMOKE_DUST  1     /* poeira nos pés (correr/pular/aterrissar) */
#define GA_SMOKE_FOG   2     /* neblina ambiente                         */
#define GA_SMOKE_MAGIC 4     /* baforada nas magias                      */
#define GA_SMOKE_ALL   7

/* Camadas de composição (o render decide onde cada uma entra). */
#define GA_SMOKE_LAYER_FOG_BACK  0
#define GA_SMOKE_LAYER_MID       1
#define GA_SMOKE_LAYER_FOG_FRONT 2

/* Tipos de partícula para os eventos/arte. */
#define GA_SMOKE_KIND_DUST  0
#define GA_SMOKE_KIND_MAGIC 1
#define GA_SMOKE_KIND_FOG   2

#define GA_SMOKE_MAX 128     /* limite duro de partículas (recicla)      */

typedef struct GaSmoke GaSmoke;

GaSmoke *ga_smoke_create(void);
void     ga_smoke_free(GaSmoke *s);

/* Modo (bits GA_SMOKE_*). */
void ga_smoke_set_mode(GaSmoke *s, int mode);
int  ga_smoke_mode(const GaSmoke *s);

/* Intensidade em % (0..200; 100 = padrão). Vale para todas as partículas. */
void ga_smoke_set_intensity(GaSmoke *s, int pct);
int  ga_smoke_intensity(const GaSmoke *s);

/* Camada da neblina: 0 = desligada, 1 = atrás, 2 = na frente. */
void ga_smoke_set_fog_layer(GaSmoke *s, int layer);
int  ga_smoke_fog_layer(const GaSmoke *s);
/* Ligar/desligar a neblina sem mudar a camada configurada (o host só a liga
 * nas cenas de jogo; no título/seleção ela não aparece). */
void ga_smoke_set_fog_active(GaSmoke *s, int on);
int  ga_smoke_fog_active(const GaSmoke *s);

/* Mistura: 0 = normal (alfa), 1 = aditiva (soma de cor). */
void ga_smoke_set_additive(GaSmoke *s, int on);
int  ga_smoke_additive(const GaSmoke *s);

/* Carrega a arte de `dir` (NULL ou pasta sem PNG do tipo = gera a padrão em
 * memória). Devolve o total de texturas disponíveis (>= 3). */
int  ga_smoke_set_dir(GaSmoke *s, const char *dir);
int  ga_smoke_tex_count(const GaSmoke *s);
/* Grava a arte padrão como PNGs em `dir` (cria a pasta) — é o ponto de partida
 * para o usuário editar. Devolve o nº de arquivos escritos (0 = falha). */
int  ga_smoke_write_defaults(const char *dir);

/* Nome legível do modo ("DESLIGADO", "POEIRA", "POEIRA+NEBLINA", "TUDO"...).
 * Devolve um buffer estático; não é thread-safe. */
const char *ga_smoke_mode_name(int mode);
/* "off/desligado/0", "poeira/dust/1", "neblina/fog/2", "magia/magic/4",
 * "tudo/all/7" ou combinações "poeira+neblina"/"1+2". -1 = inválido. */
int  ga_smoke_parse_mode(const char *str);

/* Eventos do jogo (1x por quadro). x/y em px de TELA (base, com xoff). */
void ga_smoke_player(GaSmoke *s, int x, int y, int vx, int vy,
                     int state, int air, int facing);
void ga_smoke_player_off(GaSmoke *s);          /* jogador saiu de cena */
void ga_smoke_magic(GaSmoke *s, int x, int y, int power);
/* Rajada avulsa (kind GA_SMOKE_KIND_*); usada pelos testes. */
void ga_smoke_burst(GaSmoke *s, int kind, int x, int y, int vx, int vy);
/* Câmera do mundo (px) para a parallax da neblina. */
void ga_smoke_camera(GaSmoke *s, int camx, int camy);

/* Avança 1/60 s, atualiza as emissões contínuas e rasteriza as camadas em
 * resolução BASE (w/scale x h/scale: 320x224 ou o widescreen). O custo NÃO
 * cresce com a escala de saída — o `vdp_render` amplia a camada por pixel
 * inteiro junto com o quadro. Chame ANTES do `vdp_render`. */
void ga_smoke_frame(GaSmoke *s, int w, int h, int scale);

/* Amostra a camada na coordenada de SAÍDA (x,y): mapeia para o pixel base
 * (nearest) — todo o bloco `scale` x `scale` devolve o mesmo valor. Devolve 1
 * se há pixel (o valor sai em 0xAARRGGBB com RGB PRÉ-MULTIPLICADO pelo alfa). */
int ga_smoke_sample(const GaSmoke *s, int layer, int x, int y, uint32_t *out);

/* Igual ao anterior, mas em coordenada BASE (é o que o vdp_render usa: uma
 * amostra por pixel base, reusada no bloco de saída). */
int ga_smoke_sample_base(const GaSmoke *s, int layer, int x, int y,
                         uint32_t *out);

/* Inspeção/testes: devolve o ponteiro da camada (NULL se ainda não foi
 * rasterizada) e as dimensões BASE nos apontadores de saída. O ponteiro só
 * muda quando as dimensões base mudam — chamadas com a mesma saída não alocam
 * de novo. */
const uint32_t *ga_smoke_layer(const GaSmoke *s, int layer, int *w, int *h);

/* Estatísticas (testes/log). */
int ga_smoke_alive(const GaSmoke *s);
int ga_smoke_born(const GaSmoke *s);
int ga_smoke_limit(void);

#ifdef __cplusplus
}
#endif
#endif /* GA_SMOKE_H */
