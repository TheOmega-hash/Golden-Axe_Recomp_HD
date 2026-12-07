/* ga_machine.h — minimum target of decompilation (Phase 3): the "machine" that the
 * 68000→C transliterated code sees.
 *
 * It is not an emulator: it is only what the Golden Axe boot effectively touches —
 * ROM, working RAM at $FF0000, the VDP ports ($C00000 data /
 * $C00004 control) and VBlank. The VDP semantics were verified against the
 * core used as an oracle (jgenesis, backend/genesis-core/src/vdp.rs):
 *
 *   - 1st word of the command: bit15 = CD0, bit14 = 0 read / 1 write,
 *     bits 13-0 = A13-A0;
 *   - 2nd word of the command: bits 4-3 = CD2/CD1, bits 2-0 = A16-A14,
 *     bit 7 = triggers DMA (if bit 4 of R1 is enabled);
 *   - CD = 000 VRAM, 010 VSRAM, 001 (write) CRAM;
 *   - VRAM fill: write command to VRAM with bit 7 of the
 *     2nd word enabled; the following data write triggers the fill, which
 *     writes bytes at (address ^ 1) advancing via auto-increment;
 *   - DMA length equals R13 | R14<<8 (0 = 65536) and does not change due to
 *     increment; the fill value is the high byte of the written data.
 *
 * Everything the test observes is read from here, without interpolation.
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
    u32 addr;                     /* current address (VRAM/CRAM/VSRAM)   */
    u8  cd;                       /* 3-bit code of the last command      */
    u8  is_write;                 /* bit 14 of the 1st word                 */
    u8  pending;                  /* 1 = 2nd command word still pending    */
    u16 first;                    /* stored 1st word                       */
    u8  reg[0x20];                /* registradores 0..23                   */

    u8  fill_pending;             /* fill armado, dispara na escrita dados */
    u32 fill_addr;                /* destination address of the fill     */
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

    /* Z80 space ($A00000..$A01FFF): 8 KiB of RAM + ports $A01Cxx/$A01FFE.
     * The 68000 only sees this area with the bus request at $A11100, but
     * here it is always accessible (the port does not model the bus arbiter). */
    u8  z80_space[0x2000];
    u32 z80_bus_requests;         /* escritas em $A11100                   */
    u32 z80_driver_loads;         /* chamadas de $3332 (reset do driver)   */

    /* Log of sound commands sent to the driver (test observability). */
    u8  snd_log_addr[64];         /* offset dentro de $A00000              */
    u8  snd_log_val[64];
    u32 snd_log_len;
    /* Totals per port (non-circular): [5] = $A01C05 (music $345E),
     * [6] = $A01C06, [7] = $A01C07 (effects $3492). */
    u32 snd_cmd_count[8];

    GaVdp vdp;

    /* hardware ports observed by the boot */
    u8  hw_version;               /* $A10001                               */
    u8  port_a1000d;              /* $A1000D (bit 6 = TMSS already satisfied)  */
    u32 tmss_writes;              /* escritas de "SEGA" em $A14000         */
    u32 tmss_value;

    /* controls (3 buttons): active bits-LOW 0=up 1=down 2=left 3=right
     * 4=B 5=C 6=A 7=Start; `pad_th` is the TH written to the data port. */
    u8  pad_buttons[2];
    u8  pad_th[2];
    int joypad_reads;             /* chamadas a $3282                     */

    /* observability for tests (without altering semantics) */
    u16 checksum_calc;
    u16 checksum_stored;
    int checksum_ok;
    int boot_halted;
    u16 d0_bbf8;                  /* low word of d0 that $BBF8/$BBC6 leaves
                                   * (the callers do move.b #imm,d0 over it) */
    u16 d2_sobra;                 /* d2 that the wave executor ($13634) leaves:
                                   * the ROM arrives at the player with it (see $7C92) */              /* $B2A: wrong checksum (red screen) */
    u8  vblank_flag;              /* $C183: pedido de VBlank pendente      */
    u32 frames;
    u32 mode_entry;               /* handler mode address called          */
    int mode_calls;
    u32 mode_unhandled;           /* bitmask: entry of table $BB8 requested but
                                   * still WITHOUT transliterated handler. The goal of
                                   * the port is to close with this field at 0. */
    u32 vblank_mode_entry;        /* handler de VBlank do modo ($C78)      */
    int vblank_mode_calls;
    int title_first;              /* modo 1: primeira entrada em $3824     */
    int select_first;             /* modo 2: primeira entrada em $4016     */
    u8  sat_link;                 /* proximo link da lista de sprites      */
    u32 last_object_type;         /* last type seen by $B73A             */

    /* SAT trace per object (--dump-sprites): each object emitting cells
     * at $CB00 registers the interval [first, first+count) — the cell index
     * in the SAT (the shadow becomes VRAM $A800 in DMA, so the index matches
     * the one in `vdp_sprite_scan`). 0xFF/0 = the object emitted nothing in
     * the frame. This is what allows grouping the figure by the object's
     * OWN sprites instead of guessing by proximity. See obj_emit_cells in
     * ga_objects.c. */
    u8  oam_slot_first[64];
    u8  oam_slot_count[64];
    u32 oam_frame;                /* m->frames when the oam_slot_* trace was built */

    /* modo 3 (stage): observabilidade */
    int stage_first;              /* primeira entrada em $1116             */
    u32 stage_frames;             /* game boards processed                 */
    u32 stage_pauses;             /* pausas (Start)                        */
    u32 hud_updates;              /* chamadas de $1DFE (HUD, pendente)     */
    int stage_hud_setup;          /* $1ECE chamado                         */
    u16 stage_font_setup;         /* d1 de $36F0 (fonte do HUD)            */
    u32 scene_loads;              /* chamadas de $13DA                     */
    u32 rle_maps;                 /* chamadas de $104E                     */

    /* live view of the stage (round "Stage 1 live") */
    u32 camera_script_runs;       /* $1B8C                                  */
    u32 camera_runs;              /* $D86                                   */
    u32 spawner_runs;             /* $135E2/$13634                          */
    u32 spawner_waves;            /* ondas de $C27A criadas                 */
    u32 spawner_objects;          /* objetos criados em $D100               */
    u32 wipe_passes;              /* passadas de $3506                      */
    u32 stage_obj_runs;           /* $B662                                  */
    u32 stage_obj_dispatches;     /* $B76C by the stage motor              */
    u32 stage_player_frames;      /* $6BB6 (tipo 8) executado               */
    u8  stage_player_state;       /* $42 do jogador 1                       */
    u32 stage_player_states_vistos; /* bitmask of pending states  */
    u32 stage_banner_calls;       /* $53F2 (phase display, pending)     */
    u32 stage_target_runs;        /* $C0EC/$C2C2                            */
    u32 stage_frame_runs;         /* $114C                                  */
    u32 anim_uploads;             /* partes DMA do streamer $8774           */
    u32 stage_enemy_inits;        /* inimigos $31..$3E inicializados        */
    u32 stage_enemy_pending;      /* bitmask of pending AI states */
    u32 stage_23da_pending;       /* $23DA branches still pending         */
    u32 stage_credits_runs;       /* chamadas de $20F0                      */
    u32 boss_inits;               /* end-of-phase object inits ($2B/$2C/$2D) */
    u32 stage_clears;             /* $1196 ($8162 do estado $70 do jogador) */

    /* modo 4 (demo/atrativo, $1808) */
    int demo_first;               /* primeira entrada em $1808              */
    u32 demo_frames;              /* demo loop frames                      */
    u32 demo_input_loads;         /* palavras consumidas do stream $1A2C..  */
    u32 demo_ends;                /* demo outputs ($1834/$188A)           */

    /* side effects of subsystems not yet transliterated */
    int ram_vdp_routine_installed;      /* jsr $2A98                     */
    int z80_driver_loaded;              /* jsr $3332                     */
    int io_ports_set;                   /* bsr $326C                     */
    int sega_logo_called;               /* jsr $234                      */
    u32 z80_driver_src, z80_driver_len;
    u32 nemesis_consumed;               /* bytes usados do stream $650   */
    int nemesis_error;                  /* != 0 if decoding failed */

    /* Widescreen (host): extra width beyond the console's 320 px; 0 = console mode
     * (everything identical to the original). The game itself has no wide — the
     * console is 320 —, so the port only adapts what is SCREEN coordinate:
     * the X of wave spawns (they appear outside the WIDE view), the right limit
     * of the camera (the visible edge does not go beyond the end of the world)
     * and the side clip of the player (no "invisible wall" inside the wide frame). */
    int wide_extra;

    /* host hook called on every VBlank wait (presents/render a frame).
     * The decompilation test leaves NULL and only the ISR runs. */
    void (*vblank_hook)(struct GaMachine *m, void *user);
    void *vblank_user;
} GaMachine;

void ga_machine_init(GaMachine *m, const u8 *rom, u32 rom_size);

/* Widescreen displacement: half of the extra width (the console frame
 * is centered). 0 in console mode. The original game has no wide — it's an
 * adaptation of the port to SCREEN coordinates (see `wide_extra`). */
static inline int ga_wide_xoff(const GaMachine *m) {
    return (m && m->wide_extra > 0) ? m->wide_extra / 2 : 0;
}

/* Memory map as seen by the game (big-endian, like on the 68000). */
u8  ga_read8 (GaMachine *m, u32 addr);
u16 ga_read16(GaMachine *m, u32 addr);
u32 ga_read32(GaMachine *m, u32 addr);
void ga_write8 (GaMachine *m, u32 addr, u8  v);
void ga_write16(GaMachine *m, u32 addr, u16 v);
void ga_write32(GaMachine *m, u32 addr, u32 v);

/* VDP ports. `ga_vdp_fill` reproduces the sequence of $2B64 commands
 * (R15=1, R14/R13=length, R23=0, command, trigger byte, R15=2). */
void ga_vdp_ctrl(GaMachine *m, u16 word);
void ga_vdp_data(GaMachine *m, u16 word);
void ga_vdp_data8(GaMachine *m, u8 byte);
void ga_vdp_fill(GaMachine *m, u32 cmd, u32 count_bytes, u8 value);

/* $498: write command + `count` words (big-endian) to the data port. */
void ga_vdp_load_words(GaMachine *m, u32 cmd, const u8 *src_be, u32 count);

/* $F400 (copy of $2AAA): issues the 4 DMA commands (d0..d3) and executes the
 * transfer of `ram_src` (68k RAM, big-endian) to the VDP; the length comes
 * from R13 | R14<<8 (0 = 65536 words). */
void ga_dma_f410(GaMachine *m, u32 cmd, u32 src, u32 words); /* $2ABA/$F410 */
void ga_clear_c000(GaMachine *m);                              /* $2DA6 */
void ga_vdp_dma_burst(GaMachine *m, u32 d0, u32 d1, u16 d2, u32 d3,
                      const u8 *ram_src);

/* Debug trace (only with -DGA_TRACE): GA_T(m, a0, "label") prints the
 * label when object a0 and the frame match ga_trace_a0/ga_trace_frame
 * (the harness src/tools/parity_mode.c links with --trace FRAME:OBJ). */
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
