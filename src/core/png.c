/* png.c — Minimal PNG (see png.h). */
#include "png.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* utilidades                                                          */
/* ------------------------------------------------------------------ */

static uint32_t crc_table[256];
static int crc_ready;

static void crc_init(void) {
    uint32_t i, k;
    for (i = 0; i < 256; i++) {
        uint32_t c = i;
        for (k = 0; k < 8; k++)
            c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crc_table[i] = c;
    }
    crc_ready = 1;
}

static uint32_t crc32_buf(const uint8_t *p, uint32_t n, uint32_t crc) {
    uint32_t i;
    if (!crc_ready) crc_init();
    for (i = 0; i < n; i++)
        crc = crc_table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return crc;
}

static uint32_t adler32_buf(const uint8_t *p, uint32_t n) {
    uint32_t a = 1, b = 0, i;
    for (i = 0; i < n; i++) {
        a = (a + p[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}

/* ------------------------------------------------------------------ */
/* output (zlib with STORED blocks)                                    */
/* ------------------------------------------------------------------ */

static int write_chunk(FILE *f, const char *type, const uint8_t *data,
                       uint32_t len) {
    uint8_t hdr[8], crcb[4];
    uint32_t crc;
    put_be32(hdr, len);
    memcpy(hdr + 4, type, 4);
    if (fwrite(hdr, 1, 8, f) != 8) return 0;
    if (len && fwrite(data, 1, len, f) != len) return 0;
    crc = crc32_buf((const uint8_t *)type, 4, 0xFFFFFFFFu);
    if (len) crc = crc32_buf(data, len, crc);
    crc = ~crc;
    put_be32(crcb, crc);
    return fwrite(crcb, 1, 4, f) == 4;
}

int ga_png_write_rgba(const char *path, const uint32_t *rgba, int w, int h) {
    FILE *f;
    uint8_t ihdr[13];
    uint8_t *raw, *z;
    uint32_t raw_len, z_len, off, i;
    int ok = 1;

    if (!path || !rgba || w <= 0 || h <= 0) return 0;
    f = fopen(path, "wb");
    if (!f) return 0;

    /* IHDR */
    put_be32(ihdr, (uint32_t)w);
    put_be32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8;          /* bit depth   */
    ihdr[9] = 6;          /* color RGBA  */
    ihdr[10] = 0;         /* compression  */
    ihdr[11] = 0;         /* filtro      */
    ihdr[12] = 0;         /* no Adam7   */
    ok &= fwrite("\x89PNG\r\n\x1a\n", 1, 8, f) == 8;
    ok &= write_chunk(f, "IHDR", ihdr, 13);

    /* raw data with filter 0 per line */
    raw_len = (uint32_t)h * (1u + (uint32_t)w * 4u);
    raw = malloc(raw_len);
    if (!raw) { fclose(f); return 0; }
    for (i = 0; i < (uint32_t)h; i++) {
        uint8_t *row = raw + i * (1u + (uint32_t)w * 4u);
        int x;
        row[0] = 0;
        for (x = 0; x < w; x++) {
            uint32_t c = rgba[(size_t)i * (size_t)w + (size_t)x];
            /* framebuffer convention for port: 0xAARRGGBB */
            row[1 + x * 4 + 0] = (uint8_t)((c >> 16) & 0xFF);
            row[1 + x * 4 + 1] = (uint8_t)((c >> 8) & 0xFF);
            row[1 + x * 4 + 2] = (uint8_t)(c & 0xFF);
            row[1 + x * 4 + 3] = (uint8_t)((c >> 24) & 0xFF);
        }
    }

    /* zlib: header + STORED blocks (max 65535) + adler32 */
    z_len = 2 + raw_len + (raw_len / 65535u + 1u) * 5u + 4u;
    z = malloc(z_len);
    if (!z) { free(raw); fclose(f); return 0; }
    off = 0;
    z[off++] = 0x78; z[off++] = 0x01;
    {
        uint32_t pos = 0;
        while (pos < raw_len) {
            uint32_t n = raw_len - pos;
            if (n > 65535u) n = 65535u;
            z[off++] = (uint8_t)(pos + n >= raw_len ? 1 : 0);   /* BFINAL */
            z[off++] = (uint8_t)(n & 0xFF);
            z[off++] = (uint8_t)(n >> 8);
            z[off++] = (uint8_t)(~n & 0xFF);
            z[off++] = (uint8_t)((~n >> 8) & 0xFF);
            memcpy(z + off, raw + pos, n);
            off += n;
            pos += n;
        }
    }
    put_be32(z + off, adler32_buf(raw, raw_len));
    off += 4;
    ok &= write_chunk(f, "IDAT", z, off);
    ok &= write_chunk(f, "IEND", NULL, 0);
    free(z);
    free(raw);
    fclose(f);
    return ok;
}

/* ------------------------------------------------------------------ */
/* leitura: inflate (RFC 1951)                                         */
/* ------------------------------------------------------------------ */

typedef struct {
    const uint8_t *src;
    uint32_t len, pos;
    uint32_t bitbuf;
    int bitcnt;
    int err;
} BitIn;

static uint32_t bits(BitIn *b, int n) {
    uint32_t v;
    while (b->bitcnt < n) {
        if (b->pos >= b->len) { b->err = 1; return 0; }
        b->bitbuf |= (uint32_t)b->src[b->pos++] << b->bitcnt;
        b->bitcnt += 8;
    }
    v = b->bitbuf & ((1u << n) - 1u);
    b->bitbuf >>= n;
    b->bitcnt -= n;
    return v;
}

/* Canonical Huffman + fast table: the next HUFF_FAST bits resolve almost every code
 * in one lookup (entry = len << 9 | symbol, 0 = longer code -> bit-by-bit path).
 * The bit-by-bit decode alone cost ~16 ms per small HD image. */
#define HUFF_FAST 10
typedef struct {
    uint16_t counts[16];
    uint16_t syms[288];
    uint16_t fast[1 << HUFF_FAST];
} Huff;

static int huff_build(Huff *h, const uint8_t *lens, int n) {
    int i, left;
    uint16_t offs[16];
    memset(h->counts, 0, sizeof h->counts);
    memset(h->fast, 0, sizeof h->fast);
    for (i = 0; i < n; i++) h->counts[lens[i]]++;
    if (h->counts[0] == n) return 0;            /* tudo zero: tabela vazia */
    h->counts[0] = 0;
    left = 1;
    for (i = 1; i < 16; i++) {
        left <<= 1;
        left -= h->counts[i];
        if (left < 0) return -1;
    }
    offs[1] = 0;
    for (i = 1; i < 15; i++) offs[i + 1] = (uint16_t)(offs[i] + h->counts[i]);
    for (i = 0; i < n; i++)
        if (lens[i]) h->syms[offs[lens[i]]++] = (uint16_t)i;
    {   /* fast table: codes of up to HUFF_FAST bits, stored bit-reversed (LSB first) */
        int code = 0, idx = 0, len, q;
        for (len = 1; len < 16; len++) {
            for (q = 0; q < h->counts[len]; q++, code++) {
                if (len <= HUFF_FAST) {
                    int rev = 0, c = code, r;
                    for (r = 0; r < len; r++) { rev = (rev << 1) | (c & 1); c >>= 1; }
                    for (; rev < (1 << HUFF_FAST); rev += 1 << len)
                        h->fast[rev] = (uint16_t)((len << 9) | h->syms[idx + q]);
                }
            }
            idx += h->counts[len];
            code <<= 1;
        }
    }
    return 0;
}

static inline int huff_decode(BitIn *b, const Huff *h) {
    int code = 0, first = 0, index = 0, len;
    while (b->bitcnt < HUFF_FAST && b->pos < b->len) {
        b->bitbuf |= (uint32_t)b->src[b->pos++] << b->bitcnt;
        b->bitcnt += 8;
    }
    {
        uint16_t e = h->fast[b->bitbuf & ((1u << HUFF_FAST) - 1u)];
        if (e && (int)(e >> 9) <= b->bitcnt) {
            b->bitbuf >>= (e >> 9);
            b->bitcnt -= (int)(e >> 9);
            return e & 511;
        }
    }
    for (len = 1; len < 16; len++) {
        code |= (int)bits(b, 1);
        if (b->err) return -1;
        if (code - first < h->counts[len])
            return h->syms[index + (code - first)];
        index += h->counts[len];
        first = (first + h->counts[len]) << 1;
        code <<= 1;
    }
    return -1;
}

static const uint16_t len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59,
    67, 83, 99, 115, 131, 163, 195, 227, 258
};
static const uint8_t len_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
    4, 4, 4, 4, 5, 5, 5, 5, 0
};
static const uint16_t dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513,
    769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};
static const uint8_t dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8,
    9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

static int inflate_block(BitIn *b, uint8_t **out, uint32_t *out_len,
                         uint32_t *cap) {
    Huff lit, dist;
    for (;;) {
        int final = (int)bits(b, 1);
        int type = (int)bits(b, 2);
        if (b->err) return 0;
        if (type == 0) {                        /* STORED */
            uint32_t n;
            b->pos -= (uint32_t)(b->bitcnt >> 3); /* whole bytes read ahead go back */
            b->bitbuf = 0; b->bitcnt = 0;       /* alinha no byte */
            if (b->pos + 4 > b->len) return 0;
            n = (uint32_t)b->src[b->pos] | ((uint32_t)b->src[b->pos + 1] << 8);
            b->pos += 4;
            if (b->pos + n > b->len) return 0;
            if (*out_len + n > *cap) {
                *cap = (*cap + n) * 2 + 1024;
                *out = realloc(*out, *cap);
                if (!*out) return 0;
            }
            memcpy(*out + *out_len, b->src + b->pos, n);
            *out_len += n;
            b->pos += n;
        } else if (type == 1 || type == 2) {
            if (type == 1) {
                uint8_t lens[288];
                int i;
                for (i = 0; i < 144; i++) lens[i] = 8;
                for (; i < 256; i++) lens[i] = 9;
                for (; i < 280; i++) lens[i] = 7;
                for (; i < 288; i++) lens[i] = 8;
                if (huff_build(&lit, lens, 288) != 0) return 0;
                for (i = 0; i < 30; i++) lens[i] = 5;
                if (huff_build(&dist, lens, 30) != 0) return 0;
            } else {
                static const uint8_t ord[19] = {
                    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
                };
                uint8_t lens[320];
                int hlit, hdist, hclen, i, n;
                hlit = (int)bits(b, 5) + 257;
                hdist = (int)bits(b, 5) + 1;
                hclen = (int)bits(b, 4) + 4;
                if (b->err || hlit > 286 || hdist > 30) return 0;
                memset(lens, 0, sizeof lens);
                for (i = 0; i < hclen; i++)
                    lens[ord[i]] = (uint8_t)bits(b, 3);
                if (huff_build(&dist, lens, 19) != 0) return 0;
                n = 0;
                while (n < hlit + hdist) {
                    int sym = huff_decode(b, &dist);
                    if (sym < 0) return 0;
                    if (sym < 16) {
                        lens[n++] = (uint8_t)sym;
                    } else {
                        int rep, val = 0;
                        if (sym == 16) {
                            if (n == 0) return 0;
                            val = lens[n - 1];
                            rep = 3 + (int)bits(b, 2);
                        } else if (sym == 17) {
                            rep = 3 + (int)bits(b, 3);
                        } else {
                            rep = 11 + (int)bits(b, 7);
                        }
                        while (rep-- && n < hlit + hdist) lens[n++] = (uint8_t)val;
                    }
                }
                if (n > hlit + hdist) return 0;
                if (huff_build(&lit, lens, hlit) != 0) return 0;
                if (huff_build(&dist, lens + hlit, hdist) != 0) return 0;
            }
            for (;;) {
                int sym = huff_decode(b, &lit);
                if (sym < 0) return 0;
                if (sym < 256) {
                    if (*out_len + 1 > *cap) {
                        *cap = *cap * 2 + 1024;
                        *out = realloc(*out, *cap);
                        if (!*out) return 0;
                    }
                    (*out)[(*out_len)++] = (uint8_t)sym;
                } else if (sym == 256) {
                    break;
                } else {
                    int le, ls = sym - 257, ds, de;
                    uint32_t length, distance;
                    if (ls >= 29) return 0;
                    le = len_extra[ls];
                    length = len_base[ls] + (le ? bits(b, le) : 0);
                    ds = huff_decode(b, &dist);
                    if (ds < 0 || ds >= 30) return 0;
                    de = dist_extra[ds];
                    distance = dist_base[ds] + (de ? bits(b, de) : 0);
                    if (distance > *out_len) return 0;
                    if (*out_len + length > *cap) {
                        *cap = (*cap + length) * 2 + 1024;
                        *out = realloc(*out, *cap);
                        if (!*out) return 0;
                    }
                    while (length--) {
                        (*out)[*out_len] = (*out)[*out_len - distance];
                        (*out_len)++;
                    }
                }
                if (b->err) return 0;
            }
        } else {
            return 0;                           /* reservado */
        }
        if (final) break;
    }
    return 1;
}

static int zlib_inflate(const uint8_t *src, uint32_t len, uint8_t **out,
                        uint32_t *out_len, uint32_t size_hint) {
    BitIn b;
    uint32_t cap = size_hint > (1u << 16) ? size_hint : (1u << 16);   /* final size: no realloc */
    uint8_t *buf = malloc(cap);
    if (!buf) return 0;
    b.src = src; b.len = len; b.pos = 0; b.bitbuf = 0; b.bitcnt = 0; b.err = 0;
    if (len < 2 || (src[0] & 0x0F) != 8) { free(buf); return 0; }
    b.pos = 2;                                   /* pula o header zlib */
    *out_len = 0;
    if (!inflate_block(&b, &buf, out_len, &cap)) { free(buf); return 0; }
    *out = buf;
    return 1;
}

/* ------------------------------------------------------------------ */
/* leitura: chunks                                                     */
/* ------------------------------------------------------------------ */

static uint32_t rd_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static int paeth(int a, int b, int c) {
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

int ga_png_read_rgba(const char *path, uint32_t **out_rgba, int *out_w,
                     int *out_h) {
    FILE *f = fopen(path, "rb");
    uint8_t *file = NULL, *idat = NULL, *raw = NULL;
    uint32_t fsize = 0, idat_len = 0, raw_len = 0;
    uint32_t w = 0, h = 0;
    int depth = 0, ctype = 0, interlace = 0;
    uint32_t pos;
    uint8_t palette[256][3];
    int pal_count = 0;
    uint8_t trns[256];
    int trns_count = 0;
    uint32_t *rgba = NULL;
    int ok = 0;

    *out_rgba = NULL;
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    fsize = (uint32_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    file = malloc(fsize ? fsize : 1);
    if (!file || fread(file, 1, fsize, f) != fsize) { fclose(f); free(file); return 0; }
    fclose(f);

    if (fsize < 8 || memcmp(file, "\x89PNG\r\n\x1a\n", 8) != 0) { free(file); return 0; }

    for (pos = 8; pos + 12 <= fsize; ) {
        uint32_t clen = rd_be32(file + pos);
        const uint8_t *type = file + pos + 4;
        const uint8_t *data = file + pos + 8;
        if (pos + 12 + clen > fsize) break;
        if (!memcmp(type, "IHDR", 4)) {
            if (clen < 13) break;
            w = rd_be32(data);
            h = rd_be32(data + 4);
            depth = data[8];
            ctype = data[9];
            interlace = data[12];
        } else if (!memcmp(type, "PLTE", 4)) {
            pal_count = (int)(clen / 3);
            if (pal_count > 256) pal_count = 256;
            memcpy(palette, data, (size_t)pal_count * 3u);
        } else if (!memcmp(type, "tRNS", 4)) {
            trns_count = (int)clen;
            if (trns_count > 256) trns_count = 256;
            memcpy(trns, data, (size_t)trns_count);
        } else if (!memcmp(type, "IDAT", 4)) {
            uint8_t *n = realloc(idat, idat_len + clen);
            if (!n) { free(idat); idat = NULL; idat_len = 0; break; }
            idat = n;
            memcpy(idat + idat_len, data, clen);
            idat_len += clen;
        } else if (!memcmp(type, "IEND", 4)) {
            break;
        }
        pos += 12 + clen;
    }

    if (!w || !h || !idat || interlace != 0) {
        free(file); free(idat);
        return 0;
    }
    /* profundidade: cinza/RGB/RGBA em 8 ou 16 bits; paleta aceita 1/2/4/8 */
    if (ctype == 3) {
        if (depth != 1 && depth != 2 && depth != 4 && depth != 8) {
            free(file); free(idat);
            return 0;
        }
    } else if (depth != 8 && depth != 16) {
        free(file); free(idat);
        return 0;
    }
    {
        int channels = (ctype == 0) ? 1 : (ctype == 2) ? 3 : (ctype == 3) ? 1
                     : (ctype == 4) ? 2 : (ctype == 6) ? 4 : 0;
        int bps = depth / 8;              /* bytes por amostra (16 bits = 2) */
        int bpp = channels * bps;         /* bytes por pixel (offset do filtro) */
        uint32_t stride = (ctype == 3)
                              ? (((uint32_t)w * (uint32_t)depth + 7u) / 8u)
                              : w * (uint32_t)bpp;
        uint32_t need = h * (stride + 1u);
        uint8_t *unf;
        uint32_t y;

        if (!channels) { free(file); free(idat); return 0; }
        if (!zlib_inflate(idat, idat_len, &raw, &raw_len, need)) {
            free(file); free(idat);
            return 0;
        }
        free(idat);
        if (raw_len < need) { free(raw); free(file); return 0; }
        unf = malloc(need);
        if (!unf) { free(raw); free(file); return 0; }
        for (y = 0; y < h; y++) {
            const uint8_t *src_row = raw + y * (stride + 1u);
            uint8_t *row = unf + y * stride;
            const uint8_t *prev = (y ? unf + (y - 1) * stride : NULL);
            int ft = src_row[0];
            uint32_t x;
            for (x = 0; x < stride; x++) {
                int a = (x >= (uint32_t)bpp) ? row[x - bpp] : 0;
                int b = prev ? prev[x] : 0;
                int c = (prev && x >= (uint32_t)bpp) ? prev[x - bpp] : 0;
                int v = src_row[1 + x];
                switch (ft) {
                case 0: break;
                case 1: v += a; break;
                case 2: v += b; break;
                case 3: v += (a + b) >> 1; break;
                case 4: v += paeth(a, b, c); break;
                default: free(unf); free(raw); free(file); return 0;
                }
                row[x] = (uint8_t)v;
            }
        }
        free(raw);
        rgba = malloc((size_t)w * h * 4u);
        if (!rgba) { free(unf); free(file); return 0; }
        for (y = 0; y < h; y++) {
            const uint8_t *row = unf + y * stride;
            uint32_t x;
            for (x = 0; x < w; x++) {
                uint32_t r = 0, g = 0, b = 0, a = 255;
                /* 16 bits per channel: the high byte (big-endian) is the 8-bit value */
                switch (ctype) {
                case 0: r = g = b = row[x * (uint32_t)bps]; break;
                case 4:
                    r = g = b = row[x * 2u * (uint32_t)bps];
                    a = row[x * 2u * (uint32_t)bps + (uint32_t)bps];
                    break;
                case 2:
                    r = row[x * 3u * (uint32_t)bps];
                    g = row[x * 3u * (uint32_t)bps + (uint32_t)bps];
                    b = row[x * 3u * (uint32_t)bps + 2u * (uint32_t)bps];
                    break;
                case 6:
                    r = row[x * 4u * (uint32_t)bps];
                    g = row[x * 4u * (uint32_t)bps + (uint32_t)bps];
                    b = row[x * 4u * (uint32_t)bps + 2u * (uint32_t)bps];
                    a = row[x * 4u * (uint32_t)bps + 3u * (uint32_t)bps];
                    break;
                case 3: {
                    int idx;
                    if (depth == 8) {
                        idx = row[x];
                    } else {
                        int per = 8 / depth;
                        int shift = (per - 1 - (int)(x % (uint32_t)per)) * depth;
                        idx = (row[x / (uint32_t)per] >> shift) & ((1 << depth) - 1);
                    }
                    if (idx >= pal_count) { r = g = b = 0; a = 0; }
                    else {
                        r = palette[idx][0]; g = palette[idx][1]; b = palette[idx][2];
                        a = (idx < trns_count) ? trns[idx] : 255;
                    }
                    break;
                }
                }
                rgba[(size_t)y * w + x] = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }
        free(unf);
        ok = 1;
    }
    free(file);
    if (ok) {
        *out_rgba = rgba;
        if (out_w) *out_w = (int)w;
        if (out_h) *out_h = (int)h;
    } else {
        free(rgba);
    }
    return ok;
}
