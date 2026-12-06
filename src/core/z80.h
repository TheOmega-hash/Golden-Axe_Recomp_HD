/* z80.h — intérprete Z80 mínimo para rodar o driver de som da ROM.
 *
 * O driver do Golden Axe (0xDF8 bytes em $1D2F0, copiado para $A00000 pelo
 * $3332) roda no Z80 do Mega Drive: a RAM de 8 KiB em $0000-$1FFF, o YM2612
 * em $4000/$4001 e o PSG em $7F11. O núcleo não conhece esses periféricos:
 * recebe callbacks de leitura/escrita/in/out (ver `ga_sound.c`).
 *
 * A execução é por orçamento de ciclos (`z80_run`), com IM 1 (o VBlank do VDP
 * vira IRQ em $0038 — é o relógio que o driver usa).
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
    int      ei_delay;           /* EI só passa a valer depois da próxima   */
    uint64_t cycles;             /* ciclos executados (T-states)            */

    void *user;
    uint8_t  (*read)(void *user, uint16_t addr);
    void       (*write)(void *user, uint16_t addr, uint8_t val);
    uint8_t  (*in)(void *user, uint16_t port);
    void       (*out)(void *user, uint16_t port, uint8_t val);
} Z80;

void z80_init(Z80 *z);
/* Executa até consumir `cycles` T-states. Devolve os ciclos executados. */
int  z80_run(Z80 *z, int cycles);
/* Levanta a linha de IRQ (o VBlank do VDP). */
void z80_irq(Z80 *z);
void z80_reset(Z80 *z);

/* observabilidade: opcode não implementado (0 = nenhum) */
extern int z80_bad_op;
extern uint16_t z80_bad_pc;
extern uint8_t z80_bad_byte;

#ifdef __cplusplus
}
#endif
#endif /* GA_Z80_H */
