/* ga_nemesis.h — decodificador Nemesis do Golden Axe (transliterado da ROM
 * $2E60/$2E72 e validado contra tools/mdnemesis.py). Formato descrito em
 * docs/ACHADOS-NEMESIS.md §1. */
#ifndef GA_NEMESIS_H
#define GA_NEMESIS_H

#include "ga_machine.h"

/* Decodes the stream in `src` (up to `src_len` bytes) into `dst`.
 * The header declares the number of 8x8 cells (32 bytes each); `dst` must
 * accommodate tiles*32 bytes. On success returns 0 and writes into `*consumed` (if not
 * NULL) how many bytes from the source were used. Errors: -1 buffer/limits,
 * -2 end of source, -3 invalid header/table, -4 destination too small. */
int ga_nemesis_decode(const u8 *src, u32 src_len, u8 *dst, u32 dst_len,
                      u32 *consumed);

/* $2F1C: writes into RAM ($C900) the code table that the ROM builds. */
void ga_nemesis_ram_table(GaMachine *m, u32 pos);

#endif /* GA_NEMESIS_H */
