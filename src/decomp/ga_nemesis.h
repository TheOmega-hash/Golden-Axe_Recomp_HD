/* ga_nemesis.h — decodificador Nemesis do Golden Axe (transliterado da ROM
 * $2E60/$2E72 e validado contra tools/mdnemesis.py). Formato descrito em
 * docs/ACHADOS-NEMESIS.md §1. */
#ifndef GA_NEMESIS_H
#define GA_NEMESIS_H

#include "ga_machine.h"

/* Decodifica o stream em `src` (até `src_len` bytes) para `dst`.
 * O cabeçalho declara o número de células de 8x8 (32 bytes cada); `dst` precisa
 * comportar tiles*32 bytes. Em sucesso devolve 0 e grava em `*consumed` (se não
 * NULL) quantos bytes da fonte foram usados. Erros: -1 buffer/limites,
 * -2 fim da fonte, -3 cabeçalho/tabela inválidos, -4 destino pequeno. */
int ga_nemesis_decode(const u8 *src, u32 src_len, u8 *dst, u32 dst_len,
                      u32 *consumed);

/* $2F1C: escreve na RAM ($C900) a tabela de códigos que a ROM monta. */
void ga_nemesis_ram_table(GaMachine *m, u32 pos);

#endif /* GA_NEMESIS_H */
