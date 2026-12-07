/* ga_sound.h — sound core: Z80 + YM2612 + PSG running the ROM driver.
 *
 * The `GaMachine` copies the sound driver to `$A00000` and writes commands to
 * `$A01C05/06/07` (which, from the Z80 side, are positions $1C05/06/07 in RAM).
 * This module runs the Z80 over the same 8 KiB space and delivers writes to
 * $4000/$4001 (YM2612) and $7F11 (PSG) to the chips.
 *
 * The VDP's VBlank raises the Z80's IRQ (IM 1 -> $0038), which is the driver's
 * clock. `ga_sound_frame` runs the cycles of a frame and generates the samples.
 */
#ifndef GA_SOUND_H
#define GA_SOUND_H

#include <stdio.h>

#include "ga_machine.h"
#include "../core/sn76489.h"
#include "../core/ym2612.h"
#include "../core/z80.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GA_SOUND_MAX_SAMPLES 4096

typedef struct GaSound {
    Z80      z80;
    Ym2612   ym;
    Sn76489  psg;
    GaMachine *m;

    unsigned sample_rate;
    unsigned samples_per_frame;
    unsigned cycles_per_frame;
    unsigned cycles_rest;             /* sobra de ciclos entre quadros       */

    int16_t  buf[GA_SOUND_MAX_SAMPLES];
    unsigned buf_len;

    int      enabled;
    u32      frames;
    u32      driver_loads;            /* last $3332 seen (Z80 reset)   */
    u32      ym_writes;               /* escritas em $4000/$4001             */
    u32      ym_port[4];              /* escritas por porta $4000..$4003     */
    /* circular log of the last YM writes (address+data), for diagnostics */
    u8       ym_log_port[512], ym_log_reg[512], ym_log_val[512];
    u16      ym_log_pc[512], ym_log_ret[512];
    u32      ym_log_n;
    u32      psg_writes;              /* escritas em $7F11                   */
    /* circular log of the last 32 PSG writes (value + PC of the Z80) */
    u8       psg_log_val[32];
    u16      psg_log_pc[32];
    u32      psg_log_n;
    u32      irqs;                    /* VBlanks entregues ao Z80            */
    u32      bad_ops;                 /* unimplemented opcodes           */
    /* Oracle log (same format as gadump/jgenesis): 8 bytes per write
     * — frame u32 LE, port, register, data, reserved. `--ym-log`. */
    FILE    *ym_log_file;
    unsigned long long ym_log_writes;
    /* Z80 bus observability (driver diagnostics) */
    u32      rd_lo, rd_mirror, rd_hi, rd_io, wr_lo, wr_mirror, wr_hi, wr_6000;
    /* Z80 bank ($6000): 9 bits shifted one by one; maps $8000-$FFFF
     * to the 68K bus in (bank << 15) | (address & $7FFF). */
    u32      z80_bank;
    /* ring of the last reads of the database window (diagnostics) */
    u16      hi_addr[256], hi_pc[256];
    u8       hi_val[256];
    u32      hi_n;
} GaSound;

void ga_sound_init(GaSound *s, GaMachine *m, unsigned sample_rate);
void ga_sound_core_reset(GaSound *s);
/* Runs a frame (VBlank IRQ + cycles) and generates the frame samples. */
void ga_sound_frame(GaSound *s);
/* Mixes the samples of the last frame into `dst` (stereo S16). */
unsigned ga_sound_mix(GaSound *s, int16_t *dst, unsigned frames);
/* Abre/fecha o log de escritas do YM2612/PSG (formato do gadump). */
int  ga_sound_log_open(GaSound *s, const char *path);
void ga_sound_log_close(GaSound *s);

#ifdef __cplusplus
}
#endif
#endif /* GA_SOUND_H */
