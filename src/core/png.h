/* png.h — leitura/escrita de PNG mínimo (8 bits por canal, sem entrelaçamento)
 * para o pacote de texturas HD do renderizador (src/core/vdp.c).
 *
 * O núcleo é compilado sem SDL (o `decomp_test` usa o VDP), então o PNG não
 * pode depender de biblioteca externa: a escrita usa zlib com blocos STORED e
 * a leitura traz um inflate próprio (Huffman fixo e dinâmico).
 *
 * Formatos aceitos na leitura: 8 ou 16 bits por canal (no caso de 16 bits vale
 * o byte alto, como o png_set_strip_16 do libpng — é o que os editores de
 * imagem exportam), color type 0 (cinza), 2 (RGB), 3 (paleta), 4 (cinza+alfa)
 * e 6 (RGBA), sem Adam7. O resultado sai sempre em RGBA8888
 * (não-premultiplicado) com alfa 0 = transparente.
 */
#ifndef GA_PNG_H
#define GA_PNG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Grava `rgba` (w*h pixels, 0xAABBGGRR no little-endian) como PNG RGBA.
 * Devolve 1 em sucesso. */
int ga_png_write_rgba(const char *path, const uint32_t *rgba, int w, int h);

/* Lê um PNG e devolve um buffer RGBA (malloc; libere com free()). Devolve 1 em
 * sucesso; em erro, *out_rgba fica NULL. */
int ga_png_read_rgba(const char *path, uint32_t **out_rgba, int *out_w,
                     int *out_h);

#ifdef __cplusplus
}
#endif
#endif /* GA_PNG_H */
