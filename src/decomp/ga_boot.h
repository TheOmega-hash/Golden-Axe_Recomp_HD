/* ga_boot.h — API da descompilação do boot do Golden Axe (Fase 3). */
#ifndef GA_BOOT_H
#define GA_BOOT_H

#include "ga_machine.h"

/* $ABE — entrada de reset: TMSS, checksum, limpeza da RAM, semente. */
void ga_boot_reset(GaMachine *m);
/* $B44 — init do sistema (RAM, versão, subsistemas, VDP, portas). */
void ga_boot_init(GaMachine *m);
/* $B8C — uma iteração do laço principal (tranca de modo + despacho). */
void ga_main_step(GaMachine *m);
/* $CBC — pede VBlank em $C183 e espera o ISR atendê-lo. No port o VBlank é
 * disparado na hora por ga_vblank_isr(). */
void ga_wait_vblank(GaMachine *m);
/* $CBE — como o $CBC, mas com o pedido em d0 (o wipe usa 1: só a DMA da SAT). */
void ga_wait_vblank_n(GaMachine *m, u8 d0);
/* $C0C — ISR de VBlank (ga_vblank.c). */
void ga_vblank_isr(GaMachine *m);
/* $3282 — leitura dos controles (3 botões) para $C176..$C179. */
void ga_joypad_read(GaMachine *m);

/* Motor de objetos e filas (ga_objects.c). */
void ga_ba4c(u32 *pd0, u32 *pd1, u16 d2, u16 d3, u8 d5);  /* $BA4C: vetor normalizado
                                                           * p/ maior eixo; d5 = offset
                                                           * da tabela $BA8E (0,4,8,12) */
void ga_object_kill(GaMachine *m, u32 base);       /* $B41C */
void ga_objects_clear(GaMachine *m);               /* $B43C ($D000, 64) */
void ga_objects_clear_2(GaMachine *m);             /* $B42E ($D100, 62) */
void ga_queue_ram(GaMachine *m, u32 *pos);         /* $2D8A -> $C000+off */
void ga_queue_cram(GaMachine *m, u32 *pos);        /* $2D6E -> $C080+off */
void ga_emit_commands(GaMachine *m, u32 *pos);     /* $2E0C/$2E12 */
void ga_emit_commands_base(GaMachine *m, u32 *pos, u16 base);  /* $2E12 (d6) */
void ga_title_patch(GaMachine *m);                 /* $2080 */
void ga_objects_run(GaMachine *m);                 /* $B638/$B73A */
void ga_mode_title(GaMachine *m);                  /* $3824 (modo 1) */
void ga_mode_select(GaMachine *m);                 /* $4016 (modo 2: seleção de personagem) */
void ga_mode_stage(GaMachine *m);                  /* $1116 (modo 3: Stage 1) */
void ga_mode_demo(GaMachine *m);                   /* $1808 (modo 4: demo/atrativo) */
void ga_mode_clear(GaMachine *m);                  /* $2712 (modo $1C: STAGE CLEAR) */
void ga_mode_attract_interlude(GaMachine *m);  /* $5276: modo 5 (ga_mode5.c) */
void ga_mode_score(GaMachine *m);  /* $5A94: modo 8 (ga_mode8.c) */
void ga_vblank_mode8(GaMachine *m);  /* VBlank $5F0E (ga_mode8.c) */
void ga_mode_09(GaMachine *m);  /* $4528: modo 9 (ga_mode_fim.c) */
void ga_mode_10(GaMachine *m);  /* $462C: modo 10 (ga_mode_fim.c) */
void ga_mode_11(GaMachine *m);  /* $46C2: modo 11 (ga_mode_fim.c) */
void ga_mode_12(GaMachine *m);  /* $63EC: modo 12 (ga_mode_fim.c) */
void ga_mode_13(GaMachine *m);  /* $49B2: modo 13 (ga_mode_duel.c) */
void ga_mode_14(GaMachine *m);  /* $4B64: modo 14 (ga_mode_duel.c) */
void ga_mode_15(GaMachine *m);  /* $4E46: modo 15 (ga_mode_duel.c) */
void ga_vblank_mode14(GaMachine *m);  /* VBlank $4E40 -> $203A (ga_mode_duel.c) */
void ga_player_state74(GaMachine *m, u32 a0, u32 a2, u32 a6);  /* $81E2: estado $74 do jogador (ga_mode_fim.c) */
void ga_vdp_vblank_off(GaMachine *m);     /* $2C84: R1 sem VBlank (sombra $C117) */
void ga_vdp_vblank_on(GaMachine *m);      /* $2C7C: R1 com VBlank */
void ga_vdp_hscroll_full(GaMachine *m);   /* $2CA2: R12 hscroll de tela inteira */
void ga_vdp_hscroll_cell(GaMachine *m);   /* $2C94: R12 hscroll por célula */
void ga_mode_game_over(GaMachine *m);             /* $51C6 (modo $40: GAME OVER) */
void ga_mode_map(GaMachine *m);                    /* $55DE (modo $18: mapa entre fases) */
/* $3068: fade do staging $C080 para preto (8x2 passadas) com upload por VBlank. */
void ga_fade_to_black(GaMachine *m);
/* $354E/$359E: "wipe" de 4 retângulos com $C1B4 (usado ao sair da seleção). */
void ga_wipe_start(GaMachine *m);
/* $354E com a cor do $C1B4 ($855E | (d1 & $6000)) do chamador. */
void ga_wipe_start_color(GaMachine *m, u16 d1);   /* $354E (d1 da ROM) */
void ga_wipe_step(GaMachine *m);                   /* chamado pelo ISR ($C1C) */
/* $B8F4/$B926: posicao do objeto pela orbita (tabela de senos $B94C). */
void ga_object_orbit(GaMachine *m, u32 a0, s16 step);

/* Titulo/menu (modo 1) — ga_objects.c. */
u32 ga_plane_words_decode(GaMachine *m, u32 *pos, u16 base, u8 *dst,
                          u32 dst_words);          /* $3120 (RLE de palavras) */
void ga_row_copy_words(GaMachine *m, u32 cmd, const u8 *ram_src, u32 width,
                       u32 height);                /* $2BE6 */
void ga_fade_core(GaMachine *m, u16 d0, u32 a0, u32 a1, u8 d2); /* $2FCA */
void ga_cram_lerp(GaMachine *m);                   /* $2FBE/$2FF6 */
void ga_title_init(GaMachine *m);                  /* $3DAA (1a entrada do modo 1) */
void ga_title_animate(GaMachine *m);               /* $3ED4 ($3F08/$3FD2/$3F7C) */
void ga_title_scroll(GaMachine *m);                /* $3EF0 (rolagem do título) */
/* $3FEE: escreve $C218/$C21C na VSRAM e $C21A no hscroll[0]. */
void ga_vblank_mode1_scrolls(GaMachine *m);

/* Stage 1 (ga_stage.c) — modo 3 ($1116) e o carregador de cenas ($13DA). */
u32  ga_rle_map(GaMachine *m, u32 src, u32 dst, u16 width);      /* $104E */
void ga_stage_map_upload(GaMachine *m, u16 d0, u16 d1);          /* $FC8 */
void ga_scene_load(GaMachine *m);                                /* $13DA */
void ga_scene_load_d0(GaMachine *m, u32 off);                    /* $13E0 (cena*4) */
void ga_stage_art_setup(GaMachine *m);                           /* $11D2 */
void ga_stage_spawn_players(GaMachine *m, u16 d1);               /* $12E0 */
void ga_stage_sound_cmd(GaMachine *m, u8 d7);                    /* $345E */
u16  ga_stage_block_word(GaMachine *m, u16 d0, u16 d1, s16 d2,
                         s16 d3);                                /* $C07C/$C0D0 */
void ga_stage_banner(GaMachine *m, u16 d0);                      /* $53F2 */
void ga_stage_banner_close(GaMachine *m);                        /* $807E-$8098 */
void ga_vblank_stage_scrolls(GaMachine *m);                      /* $F56 */
void ga_vblank_mode3(GaMachine *m);                              /* $13CC */
void ga_vblank_mode4(GaMachine *m);                              /* $1980 */

/* $23DA — máquina de estados do stage (fim de onda/chefe/vitória). */
void ga_stage_states(GaMachine *m);
/* $8820 — primeiro objeto livre de $D580 (modo $1C). */
u32 ga_object_alloc_580(GaMachine *m);
/* $863E — reinicia a animação do objeto no índice d0 (modo $1C). */
void ga_object_anim_reset(GaMachine *m, u32 a0, u16 d0);
/* $20F0 — créditos/continue. */
void ga_stage_credits(GaMachine *m);
/* $2B42 — fill do plano A (VRAM $C000) com 0. */
void ga_stage_plan_a_fill(GaMachine *m);
/* $F410 ($60000003): sobe o buffer do plano B ($FF0000) para a VRAM $6000. */
void ga_stage_plan_b_upload(GaMachine *m);
/* $2FA2 — fade da CRAM por passos (d0+1 cores de $C000+d1 para $C080+d1). */
void ga_stage_palette_fade(GaMachine *m, u16 d0, u16 d1, u16 d2);
/* $1196 — próxima cena do stage (wipe $855E + modo $0C + $FE2C++). */
void ga_stage_next_scene(GaMachine *m);

/* Stage 1 vivo (ga_stage.c/ga_objects.c). */
u16  ga_stage_bfd6(GaMachine *m, u32 a0, s16 d2, s16 d3, u16 *d4, u16 *d5,
                   int *carry);                                  /* $BFD6 */
int  ga_stage_bfbc(GaMachine *m, u32 a0, s16 d2, s16 d3);        /* $BFBC */
/* $BFBC com a amostra d7 de saída (usado pelo $C912). */
int  ga_stage_bfbc_d7(GaMachine *m, u32 a0, s16 d2, s16 d3, u16 *pd7);
/* $C028: pouso (d7 <= +$24) usado pela voadora/queda do jogador. */
int  ga_stage_c028(GaMachine *m, u32 a0, s16 d2, s16 d3, u16 *pd7);
/* $84A8: coloca o objeto no chão (d0 = X, d2 = Y base, d3 = limite). */
void ga_stage_ground_snap(GaMachine *m, u32 a0, u16 d0, u16 d2, u16 d3);
u16  ga_stage_84fa(GaMachine *m, u32 a0);
void ga_stage_camera_script(GaMachine *m);                       /* $1B8C */
void ga_stage_camera(GaMachine *m);                              /* $D86 */
void ga_stage_spawner(GaMachine *m);                             /* $135E2 */
void ga_stage_frame(GaMachine *m);                               /* $114C */
void ga_stage_objects_run(GaMachine *m);                         /* $B662 */
void ga_stage_targets_players(GaMachine *m);                     /* $C0EC */
void ga_stage_targets_enemies(GaMachine *m);                     /* $C2C2 */
void ga_vblank_anim_upload(GaMachine *m);                        /* $8774 */

/* HUD do stage (ga_objects.c). */
void ga_hud_setup(GaMachine *m);                                 /* $1ECE */
void ga_hud_vblank(GaMachine *m);                                /* $1DFE */
void ga_hud_2260(GaMachine *m);                                  /* $2260 */

/* $3332 — reset do Z80 + upload do driver de som para $A00000 (ga_boot.c). */
void ga_sound_reset(GaMachine *m);
/* $3402/$340A — recarrega um banco do driver (sound test). */
void ga_sound_load_driver(GaMachine *m, u32 src, u8 d7);
void ga_sound_bank(GaMachine *m, u8 sel);
/* $3492 — efeito sonoro na porta $A01C07. */
void ga_sound_sfx(GaMachine *m, u8 d7);
/* $34C8 — comando pela porta $A01C06. */
void ga_sound_cmd6(GaMachine *m, u8 d7);

/* $D0C — init do VDP do sistema (ga_vdp_sys.c). */
void ga_vdp_system_init(GaMachine *m);
/* $D40 — limpeza de tela (hscroll, VSRAM, sprites, planos A/B e janela). */
void ga_vdp_clear_screen(GaMachine *m);
/* $234 — letreiro SEGA: 19 registradores de $5F2, Nemesis de $650 para
 * $FF1000, nome no plano A, paleta em $C080 e a fila de pintura ($4B2). */
void ga_sega_logo(GaMachine *m);

/* Endereços dos 16 handlers de modo (tabela de `bra.w` em $BB8). */
extern const u32 ga_mode_addrs[17];   /* 16 da tabela $BB8 + $BF8 (modo $40) */

void ga_direct_player_init(GaMachine *m, u8 character);

#endif /* GA_BOOT_H */
