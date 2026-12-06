/* ga_machine.h — alvo mínimo da descompilação (Fase 3): a "máquina" que o
 * código 68000→C transliterado enxerga.
 *
 * Não é um emulador: é só o que o boot do Golden Axe efetivamente toca —
 * ROM, RAM de trabalho em $FF0000, as portas do VDP ($C00000 dados /
 * $C00004 controle) e o VBlank. A semântica do VDP foi conferida contra o
 * núcleo usado como oráculo (jgenesis, backend/genesis-core/src/vdp.rs):
 *
 *   - 1ª palavra do comando: bit15 = CD0, bit14 = 0 lê / 1 escreve,
 *     bits 13-0 = A13-A0;
 *   - 2ª palavra do comando: bits 4-3 = CD2/CD1, bits 2-0 = A16-A14,
 *     bit 7 = dispara DMA (se o bit 4 de R1 estiver ligado);
 *   - CD = 000 VRAM, 010 VSRAM, 001 (escrita) CRAM;
 *   - preenchimento de VRAM: comando de escrita em VRAM com o bit 7 da
 *     2ª palavra ligado; a escrita de dados seguinte dispara o fill, que
 *     grava bytes em (endereço ^ 1) avançando pelo auto-incremento;
 *   - o comprimento da DMA vale R13 | R14<<8 (0 = 65536) e não muda por
 *     incremento; o valor de preenchimento é o byte alto do dado escrito.
 *
 * Tudo o que o teste observa é lido daqui, sem interpolação.
 */
#ifndef GA_MACHINE_H
#define GA_MACHINE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int8_t   s8;
typedef int16_t  s16;
typedef int32_t  s32;

#define GA_RAM_SIZE    0x10000u
#define GA_VRAM_SIZE   0x10000u
#define GA_CRAM_WORDS  0x40u      /* 64 cores                        */
#define GA_VSRAM_WORDS 0x28u      /* 40 palavras                     */

typedef struct GaVdp {
    u32 addr;                     /* endereço corrente (VRAM/CRAM/VSRAM)   */
    u8  cd;                       /* 3 bits de código do último comando    */
    u8  is_write;                 /* bit 14 da 1ª palavra                  */
    u8  pending;                  /* 1 = falta a 2ª palavra do comando     */
    u16 first;                    /* 1ª palavra guardada                   */
    u8  reg[0x20];                /* registradores 0..23                   */

    u8  fill_pending;             /* fill armado, dispara na escrita dados */
    u32 fill_addr;                /* endereço de destino do fill           */
    u32 fill_len;                 /* bytes a preencher (= R13|R14<<8)      */

    u32 ctrl_writes, data_writes, reg_writes, dma_fills, dma_copies;
} GaVdp;

typedef struct GaMachine {
    const u8 *rom;
    u32 rom_size;

    u8  ram[GA_RAM_SIZE];         /* $FF0000..$FFFFFF                      */
    u8  vram[GA_VRAM_SIZE];
    u16 cram[GA_CRAM_WORDS];      /* 9 bits por cor                        */
    u16 vsram[GA_VSRAM_WORDS];

    /* Espaço do Z80 ($A00000..$A01FFF): 8 KiB de RAM + portas $A01Cxx/$A01FFE.
     * O 68000 só enxerga essa área com o barramento pedido em $A11100, mas
     * aqui ela é sempre acessível (o port não modela o árbitro de barramento). */
    u8  z80_space[0x2000];
    u32 z80_bus_requests;         /* escritas em $A11100                   */
    u32 z80_driver_loads;         /* chamadas de $3332 (reset do driver)   */

    /* Log dos comandos de som enviados ao driver (observabilidade do teste). */
    u8  snd_log_addr[64];         /* offset dentro de $A00000              */
    u8  snd_log_val[64];
    u32 snd_log_len;
    /* Totais por porta (não circulares): [5] = $A01C05 (música $345E),
     * [6] = $A01C06, [7] = $A01C07 (efeitos $3492). */
    u32 snd_cmd_count[8];

    GaVdp vdp;

    /* portas de hardware observadas pelo boot */
    u8  hw_version;               /* $A10001                               */
    u8  port_a1000d;              /* $A1000D (bit 6 = TMSS já satisfeito)  */
    u32 tmss_writes;              /* escritas de "SEGA" em $A14000         */
    u32 tmss_value;

    /* controles (3 botões): bits ativos-BAIXO 0=up 1=down 2=left 3=right
     * 4=B 5=C 6=A 7=Start; `pad_th` é o TH escrito na porta de dados. */
    u8  pad_buttons[2];
    u8  pad_th[2];
    int joypad_reads;             /* chamadas a $3282                     */

    /* observabilidade para os testes (sem alterar a semântica) */
    u16 checksum_calc;
    u16 checksum_stored;
    int checksum_ok;
    int boot_halted;
    u16 d0_bbf8;                  /* palavra baixa de d0 que o $BBF8/$BBC6 deixa
                                   * (os chamadores fazem move.b #imm,d0 por cima) */
    u16 d2_sobra;                 /* d2 que o executor de ondas ($13634) deixa:
                                   * a ROM chega ao jogador com ele (ver $7C92) */              /* $B2A: checksum errado (tela vermelha) */
    u8  vblank_flag;              /* $C183: pedido de VBlank pendente      */
    u32 frames;
    u32 mode_entry;               /* endereço do handler de modo chamado   */
    int mode_calls;
    u32 mode_unhandled;           /* bitmask: entrada da tabela $BB8 pedida mas
                                   * ainda SEM handler transliterado. A meta do
                                   * port é fechar com este campo em 0. */
    u32 vblank_mode_entry;        /* handler de VBlank do modo ($C78)      */
    int vblank_mode_calls;
    int title_first;              /* modo 1: primeira entrada em $3824     */
    int select_first;             /* modo 2: primeira entrada em $4016     */
    u8  sat_link;                 /* proximo link da lista de sprites      */
    u32 last_object_type;         /* último tipo visto por $B73A           */

    /* Rastro da SAT por objeto (--dump-sprites): cada objeto que emite células
     * em $CB00 registra o intervalo [first, first+count) — o índice da célula
     * na SAT (a sombra vira a VRAM $A800 no DMA, então o índice bate com o do
     * `vdp_sprite_scan`). 0xFF/0 = o objeto não emitiu nada no quadro. É o que
     * permite agrupar a figura pelos sprites do PRÓPRIO objeto em vez de
     * adivinhar por proximidade. Ver obj_emit_cells em ga_objects.c. */
    u8  oam_slot_first[64];
    u8  oam_slot_count[64];
    u32 oam_frame;                /* m->frames quando o rastro oam_slot_* foi montado */

    /* modo 3 (stage): observabilidade */
    int stage_first;              /* primeira entrada em $1116             */
    u32 stage_frames;             /* quadros de jogo processados           */
    u32 stage_pauses;             /* pausas (Start)                        */
    u32 hud_updates;              /* chamadas de $1DFE (HUD, pendente)     */
    int stage_hud_setup;          /* $1ECE chamado                         */
    u16 stage_font_setup;         /* d1 de $36F0 (fonte do HUD)            */
    u32 scene_loads;              /* chamadas de $13DA                     */
    u32 rle_maps;                 /* chamadas de $104E                     */

    /* quadro vivo do stage (rodada "Stage 1 vivo") */
    u32 camera_script_runs;       /* $1B8C                                  */
    u32 camera_runs;              /* $D86                                   */
    u32 spawner_runs;             /* $135E2/$13634                          */
    u32 spawner_waves;            /* ondas de $C27A criadas                 */
    u32 spawner_objects;          /* objetos criados em $D100               */
    u32 wipe_passes;              /* passadas de $3506                      */
    u32 stage_obj_runs;           /* $B662                                  */
    u32 stage_obj_dispatches;     /* $B76C pelo motor do stage              */
    u32 stage_player_frames;      /* $6BB6 (tipo 8) executado               */
    u8  stage_player_state;       /* $42 do jogador 1                       */
    u32 stage_player_states_vistos; /* bitmask dos estados ainda pendentes  */
    u32 stage_banner_calls;       /* $53F2 (letreiro da fase, pendente)     */
    u32 stage_target_runs;        /* $C0EC/$C2C2                            */
    u32 stage_frame_runs;         /* $114C                                  */
    u32 anim_uploads;             /* partes DMA do streamer $8774           */
    u32 stage_enemy_inits;        /* inimigos $31..$3E inicializados        */
    u32 stage_enemy_pending;      /* bitmask de estados de AI ainda pendentes */
    u32 stage_23da_pending;       /* ramos de $23DA ainda pendentes         */
    u32 stage_credits_runs;       /* chamadas de $20F0                      */
    u32 boss_inits;               /* inits dos objetos do fim de fase ($2B/$2C/$2D) */
    u32 stage_clears;             /* $1196 ($8162 do estado $70 do jogador) */

    /* modo 4 (demo/atrativo, $1808) */
    int demo_first;               /* primeira entrada em $1808              */
    u32 demo_frames;              /* quadros do laço do demo                */
    u32 demo_input_loads;         /* palavras consumidas do stream $1A2C..  */
    u32 demo_ends;                /* saídas do demo ($1834/$188A)           */

    /* efeitos colaterais dos subsistemas ainda não transliterados */
    int ram_vdp_routine_installed;      /* jsr $2A98                     */
    int z80_driver_loaded;              /* jsr $3332                     */
    int io_ports_set;                   /* bsr $326C                     */
    int sega_logo_called;               /* jsr $234                      */
    u32 z80_driver_src, z80_driver_len;
    u32 nemesis_consumed;               /* bytes usados do stream $650   */
    int nemesis_error;                  /* != 0 se a decodificação falhou */

    /* Widescreen (host): largura extra além dos 320 px do console; 0 = modo
     * console (TUDO idêntico ao original). O jogo em si não tem wide — o
     * console é 320 —, então o port só adapta o que é coordenada de TELA:
     * o X de spawn das ondas (nascem fora da vista LARGA), o limite direito
     * da câmera (a borda visível não passa do fim do mundo) e o grampo
     * lateral do jogador (sem "parede invisível" dentro do quadro largo). */
    int wide_extra;

    /* gancho do host chamado a cada espera de VBlank (apresenta/renderiza um quadro).
     * O teste da descompilação deixa NULL e só o ISR roda. */
    void (*vblank_hook)(struct GaMachine *m, void *user);
    void *vblank_user;
} GaMachine;

void ga_machine_init(GaMachine *m, const u8 *rom, u32 rom_size);

/* Deslocamento do widescreen: metade da largura extra (o quadro do console
 * fica centrado). 0 no modo console. O jogo original não tem wide — é uma
 * adaptação do port para as coordenadas de TELA (ver `wide_extra`). */
static inline int ga_wide_xoff(const GaMachine *m) {
    return (m && m->wide_extra > 0) ? m->wide_extra / 2 : 0;
}

/* Mapa de memória visto pelo jogo (big-endian, como no 68000). */
u8  ga_read8 (GaMachine *m, u32 addr);
u16 ga_read16(GaMachine *m, u32 addr);
u32 ga_read32(GaMachine *m, u32 addr);
void ga_write8 (GaMachine *m, u32 addr, u8  v);
void ga_write16(GaMachine *m, u32 addr, u16 v);
void ga_write32(GaMachine *m, u32 addr, u32 v);

/* Portas do VDP. `ga_vdp_fill` reproduz a sequência de comandos de $2B64
 * (R15=1, R14/R13=comprimento, R23=0, comando, byte de gatilho, R15=2). */
void ga_vdp_ctrl(GaMachine *m, u16 word);
void ga_vdp_data(GaMachine *m, u16 word);
void ga_vdp_data8(GaMachine *m, u8 byte);
void ga_vdp_fill(GaMachine *m, u32 cmd, u32 count_bytes, u8 value);

/* $498: comando de escrita + `count` palavras (big-endian) para o port de dados. */
void ga_vdp_load_words(GaMachine *m, u32 cmd, const u8 *src_be, u32 count);

/* $F400 (cópia de $2AAA): emite os 4 comandos de DMA (d0..d3) e executa a
 * transferência de `ram_src` (RAM do 68k, big-endian) para o VDP; o
 * comprimento sai de R13 | R14<<8 (0 = 65536 palavras). */
void ga_dma_f410(GaMachine *m, u32 cmd, u32 src, u32 words); /* $2ABA/$F410 */
void ga_clear_c000(GaMachine *m);                              /* $2DA6 */
void ga_vdp_dma_burst(GaMachine *m, u32 d0, u32 d1, u16 d2, u32 d3,
                      const u8 *ram_src);

/* Rastro de depuração (só com -DGA_TRACE): GA_T(m, a0, "rótulo") imprime o
 * rótulo quando o objeto a0 e o quadro batem com ga_trace_a0/ga_trace_frame
 * (o harness src/tools/modo_paridade.c liga com --trace QUADRO:OBJ). */
#ifdef GA_TRACE
#include <stdio.h>
extern u32 ga_trace_a0, ga_trace_frame;
#define GA_HIT(m, a0) ((((u32)(a0)) & 0xFFFF) == (ga_trace_a0 & 0xFFFF) && \
                       (m)->frames == ga_trace_frame)
#define GA_T(m, a0, lbl) do { if (GA_HIT(m, a0)) \
    fprintf(stderr, "[T] %s\n", (lbl)); } while (0)
#define GA_TV(m, a0, lbl, v) do { if (GA_HIT(m, a0)) \
    fprintf(stderr, "[T] %s = %ld ($%lX)\n", (lbl), (long)(v), (unsigned long)(v)); } while (0)
#else
#define GA_T(m, a0, lbl) ((void)0)
#define GA_TV(m, a0, lbl, v) ((void)0)
#endif

#ifdef __cplusplus
}
#endif
#endif /* GA_MACHINE_H */
