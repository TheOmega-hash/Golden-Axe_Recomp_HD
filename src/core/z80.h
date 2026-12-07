/* z80.h — minimal Z80 interpreter to run the ROM sound driver.
 *
 * The Golden Axe driver (0xDF8 bytes at $1D2F0, copied to $A00000 by
 * $3332) runs on the Mega Drive Z80: 8 KiB RAM at $0000-$1FFF, the YM2612
 * at $4000/$4001, and the PSG at $7F11. The core does not know these
 * peripherals: it receives read/write/in/out callbacks (see `ga_sound.c`).
 *
 * Execution is by cycle budget (`z80_run`), with IM 1 (the VDP VBlank
 * becomes an IRQ at $0038 — this is the clock the driver uses).
 */
#ifndef GA_Z80_H
#define GA_Z80_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Z80 {
    uint8_t  a, f, b, c, d, e, h, l;
    uint8_t  a2, f2, b2, c2, d2, e2, h2, l2;
    uint16_t ix, iy, sp, pc;
    uint8_t  i, r;
    uint8_t  iff1, iff2, im;
    int      halted;
    int      irq_line;           /* 1 = pedido de IRQ pendente (VBlank)     */
    int      ei_delay;           /* EI only takes effect after the next   */
    uint64_t cycles;             /* ciclos executados (T-states)            */

    void *user;
    uint8_t  (*read)(void *user, uint16_t addr);
    void       (*write)(void *user, uint16_t addr, uint8_t val);
    uint8_t  (*in)(void *user, uint16_t port);
    void       (*out)(void *user, uint16_t port, uint8_t val);
} Z80;

void z80_init(Z80 *z);
/* Executes until consuming `cycles` T-states. Returns the cycles executed. */
int  z80_run(Z80 *z, int cycles);
/* Levanta a linha de IRQ (o VBlank do VDP). */
void z80_irq(Z80 *z);
void z80_reset(Z80 *z);

/* observability: opcode not implemented (0 = none) */
extern int z80_bad_op;
extern uint16_t z80_bad_pc;
extern uint8_t z80_bad_byte;

#ifdef __cplusplus
}
#endif
#endif /* GA_Z80_H */
