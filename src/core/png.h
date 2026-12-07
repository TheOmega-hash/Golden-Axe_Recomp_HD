/* png.h — minimal PNG read/write (8 bits per channel, no interlacing)
 * for the HD texture pack of the renderer (src/core/vdp.c).
 *
 * The core is compiled without SDL (the `decomp_test` uses the VDP), so PNG
 * cannot depend on an external library: writing uses zlib with STORED blocks
 * and reading brings its own inflate (fixed and dynamic Huffman).
 *
 * Accepted formats on read: 8 or 16 bits per channel (for 16 bits the high
 * byte counts, as png_set_strip_16 in libpng — what image editors export),
 * color type 0 (grayscale), 2 (RGB), 3 (palette), 4 (grayscale+alpha)
 * and 6 (RGBA), no Adam7. The result is always RGBA8888
 * (non-premultiplied) with alpha 0 = transparent.
 */
#ifndef GA_PNG_H
#define GA_PNG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Writes `rgba` (w*h pixels, 0xAABBGGRR in little-endian) as PNG RGBA.
 * Returns 1 on success. */
int ga_png_write_rgba(const char *path, const uint32_t *rgba, int w, int h);

/* Reads a PNG and returns an RGBA buffer (malloc; free with free()). Returns 1 on
 * success; on error, *out_rgba becomes NULL. */
int ga_png_read_rgba(const char *path, uint32_t **out_rgba, int *out_w,
                     int *out_h);

#ifdef __cplusplus
}
#endif
#endif /* GA_PNG_H */
