/* z80.c — intérprete Z80 (ver z80.h).
 *
 * Cobre o conjunto documentado que os drivers de som de Mega Drive usam:
 * loads de 8/16 bits, aritmética/rotações, saltos/chamadas, stack, trocas,
 * prefixos CB (rotações, BIT/RES/SET), ED (LDI/LDIR, NEG, IM, ADC/SBC HL,
 * LD A,I/R, RRD/RLD) e DD/FD (IX/IY, inclusive (IX+d)). Instruções não
 * implementadas param o Z80 e contam em `z80_bad_op` (observabilidade).
 */
#include "z80.h"

#include <string.h>

/* bits de flag */
#define CF 0x01
#define NF 0x02
#define PF 0x04
#define XF 0x08
#define HF 0x10
#define YF 0x20
#define ZF 0x40
#define SF 0x80

static const uint8_t szp[256] = {
    0x40,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
    0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x28,0x28,0x28,0x28,0x28,0x28,0x28,0x28,
    0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x28,0x28,0x28,0x28,0x28,0x28,0x28,0x28,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,
    0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x28,0x28,0x28,0x28,0x28,0x28,0x28,0x28,
    0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x28,0x28,0x28,0x28,0x28,0x28,0x28,0x28,
    0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x88,0x88,0x88,0x88,0x88,0x88,0x88,0x88,
    0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x88,0x88,0x88,0x88,0x88,0x88,0x88,0x88,
    0xA0,0xA0,0xA0,0xA0,0xA0,0xA0,0xA0,0xA0,0xA8,0xA8,0xA8,0xA8,0xA8,0xA8,0xA8,0xA8,
    0xA0,0xA0,0xA0,0xA0,0xA0,0xA0,0xA0,0xA0,0xA8,0xA8,0xA8,0xA8,0xA8,0xA8,0xA8,0xA8,
    0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x88,0x88,0x88,0x88,0x88,0x88,0x88,0x88,
    0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x88,0x88,0x88,0x88,0x88,0x88,0x88,0x88,
    0xA0,0xA0,0xA0,0xA0,0xA0,0xA0,0xA0,0xA0,0xA8,0xA8,0xA8,0xA8,0xA8,0xA8,0xA8,0xA8,
    0xA0,0xA0,0xA0,0xA0,0xA0,0xA0,0xA0,0xA0,0xA8,0xA8,0xA8,0xA8,0xA8,0xA8,0xA8,0xA8
};

static const uint8_t parity[256] = {
    1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
    0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
    0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
    1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
    0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,
    1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
    1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1,0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,
    0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,1,0,0,1,0,1,1,0,0,1,1,0,1,0,0,1
};

int z80_bad_op = 0;
uint16_t z80_bad_pc = 0;
uint8_t z80_bad_byte = 0;

static uint8_t rd(Z80 *z, uint16_t a) { return z->read(z->user, a); }
static void wr(Z80 *z, uint16_t a, uint8_t v) { z->write(z->user, a, v); }
static uint8_t fetch(Z80 *z) { return rd(z, z->pc++); }
static uint16_t fetch16(Z80 *z) {
    uint16_t v = rd(z, z->pc);
    v |= (uint16_t)rd(z, z->pc + 1) << 8;
    z->pc += 2;
    return v;
}
static uint8_t inb(Z80 *z, uint16_t p) { return z->in(z->user, p); }
static void outb(Z80 *z, uint16_t p, uint8_t v) { z->out(z->user, p, v); }

/* acessos de 16 bits pela metade alta/baixa */
static uint16_t get_bc(Z80 *z) { return (uint16_t)((z->b << 8) | z->c); }
static uint16_t get_de(Z80 *z) { return (uint16_t)((z->d << 8) | z->e); }
static uint16_t get_hl(Z80 *z) { return (uint16_t)((z->h << 8) | z->l); }
static void set_bc(Z80 *z, uint16_t v) { z->b = (uint8_t)(v >> 8); z->c = (uint8_t)v; }
static void set_de(Z80 *z, uint16_t v) { z->d = (uint8_t)(v >> 8); z->e = (uint8_t)v; }
static void set_hl(Z80 *z, uint16_t v) { z->h = (uint8_t)(v >> 8); z->l = (uint8_t)v; }

static void push16(Z80 *z, uint16_t v) {
    z->sp--; wr(z, z->sp, (uint8_t)(v >> 8));
    z->sp--; wr(z, z->sp, (uint8_t)v);
}
static uint16_t pop16(Z80 *z) {
    uint16_t v = rd(z, z->sp);
    z->sp++;
    v |= (uint16_t)rd(z, z->sp) << 8;
    z->sp++;
    return v;
}

/* soma/subtração de 8 bits com os flags completos */
static uint8_t add8(Z80 *z, uint8_t a, uint8_t b, uint8_t cin) {
    uint16_t r = (uint16_t)a + b + cin;
    uint8_t v = (uint8_t)r;
    uint8_t f = (uint8_t)(szp[v] | ((r > 0xFF) ? CF : 0));
    if (((a ^ b ^ v) & 0x10)) f |= HF;
    if (((a ^ b ^ 0x80) & (a ^ v) & 0x80)) f |= PF;
    z->f = f;
    return v;
}
static uint8_t sub8(Z80 *z, uint8_t a, uint8_t b, uint8_t cin) {
    uint16_t r = (uint16_t)a - b - cin;
    uint8_t v = (uint8_t)r;
    uint8_t f = (uint8_t)(szp[v] | ((r > 0xFF) ? CF : 0) | NF);
    if (((a ^ b ^ v) & 0x10)) f |= HF;
    if (((a ^ b) & (a ^ v) & 0x80)) f |= PF;
    z->f = f;
    return v;
}
static uint8_t and8(Z80 *z, uint8_t a, uint8_t b) { uint8_t v = (uint8_t)(a & b); z->f = (uint8_t)(szp[v] | HF | (parity[v] ? PF : 0)); return v; }
static uint8_t or8(Z80 *z, uint8_t a, uint8_t b) { uint8_t v = (uint8_t)(a | b); z->f = (uint8_t)(szp[v] | (parity[v] ? PF : 0)); return v; }
static uint8_t xor8(Z80 *z, uint8_t a, uint8_t b) { uint8_t v = (uint8_t)(a ^ b); z->f = (uint8_t)(szp[v] | (parity[v] ? PF : 0)); return v; }

/* INC/DEC de 8 bits preservam o carry */
static uint8_t inc8(Z80 *z, uint8_t v) {
    uint8_t r = (uint8_t)(v + 1);
    z->f = (uint8_t)((z->f & CF) | szp[r] | ((r & 0x0F) == 0 ? HF : 0) |
                     ((v == 0x7F) ? PF : 0));
    return r;
}
static uint8_t dec8(Z80 *z, uint8_t v) {
    uint8_t r = (uint8_t)(v - 1);
    z->f = (uint8_t)((z->f & CF) | NF | szp[r] |
                     (((v & 0x0F) == 0) ? HF : 0) | ((v == 0x80) ? PF : 0));
    return r;
}

static uint8_t alu(Z80 *z, int op, uint8_t v) {
    switch (op) {
    case 0: return add8(z, z->a, v, 0);
    case 1: return add8(z, z->a, v, (uint8_t)(z->f & CF));
    case 2: return sub8(z, z->a, v, 0);
    case 3: return sub8(z, z->a, v, (uint8_t)(z->f & CF));
    case 4: return and8(z, z->a, v);
    case 5: return xor8(z, z->a, v);
    case 6: return or8(z, z->a, v);
    default: return sub8(z, z->a, v, 0);          /* CP */
    }
}

static uint16_t add16(Z80 *z, uint16_t a, uint16_t b) {
    uint32_t r = (uint32_t)a + b;
    z->f = (uint8_t)((z->f & (SF | ZF | PF)) |
                     (((a ^ b ^ r) & 0x1000) ? HF : 0) |
                     ((r > 0xFFFF) ? CF : 0) |
                     (((r >> 8) & (YF | XF))));
    return (uint16_t)r;
}
static uint16_t adc16(Z80 *z, uint16_t a, uint16_t b) {
    uint32_t r = (uint32_t)a + b + (z->f & CF);
    uint16_t v = (uint16_t)r;
    z->f = (uint8_t)(((v >> 8) & (SF | YF | XF)) | (v ? 0 : ZF) |
                     (((a ^ b ^ v) & 0x1000) ? HF : 0) |
                     ((r > 0xFFFF) ? CF : 0) |
                     (((a ^ b ^ 0x8000) & (a ^ v) & 0x8000) ? PF : 0));
    return v;
}
static uint16_t sbc16(Z80 *z, uint16_t a, uint16_t b) {
    uint32_t r = (uint32_t)a - b - (z->f & CF);
    uint16_t v = (uint16_t)r;
    z->f = (uint8_t)(NF | ((v >> 8) & (SF | YF | XF)) | (v ? 0 : ZF) |
                     (((a ^ b ^ v) & 0x1000) ? HF : 0) |
                     ((r > 0xFFFF) ? CF : 0) |
                     (((a ^ b) & (a ^ v) & 0x8000) ? PF : 0));
    return v;
}

static uint8_t rlc(Z80 *z, uint8_t v) { uint8_t c = (uint8_t)(v >> 7); v = (uint8_t)((v << 1) | c); z->f = (uint8_t)(szp[v] | (c ? CF : 0) | (parity[v] ? PF : 0)); return v; }
static uint8_t rrc(Z80 *z, uint8_t v) { uint8_t c = (uint8_t)(v & 1); v = (uint8_t)((v >> 1) | (c << 7)); z->f = (uint8_t)(szp[v] | (c ? CF : 0) | (parity[v] ? PF : 0)); return v; }
static uint8_t rl(Z80 *z, uint8_t v) { uint8_t c = (uint8_t)(v >> 7); v = (uint8_t)((v << 1) | (z->f & CF)); z->f = (uint8_t)(szp[v] | (c ? CF : 0) | (parity[v] ? PF : 0)); return v; }
static uint8_t rr(Z80 *z, uint8_t v) { uint8_t c = (uint8_t)(v & 1); v = (uint8_t)((v >> 1) | ((z->f & CF) << 7)); z->f = (uint8_t)(szp[v] | (c ? CF : 0) | (parity[v] ? PF : 0)); return v; }
static uint8_t sla(Z80 *z, uint8_t v) { uint8_t c = (uint8_t)(v >> 7); v <<= 1; z->f = (uint8_t)(szp[v] | (c ? CF : 0) | (parity[v] ? PF : 0)); return v; }
static uint8_t sra(Z80 *z, uint8_t v) { uint8_t c = (uint8_t)(v & 1); v = (uint8_t)((v >> 1) | (v & 0x80)); z->f = (uint8_t)(szp[v] | (c ? CF : 0) | (parity[v] ? PF : 0)); return v; }
static uint8_t sll(Z80 *z, uint8_t v) { uint8_t c = (uint8_t)(v >> 7); v = (uint8_t)((v << 1) | 1); z->f = (uint8_t)(szp[v] | (c ? CF : 0) | (parity[v] ? PF : 0)); return v; }
static uint8_t srl(Z80 *z, uint8_t v) { uint8_t c = (uint8_t)(v & 1); v >>= 1; z->f = (uint8_t)(szp[v] | (c ? CF : 0) | (parity[v] ? PF : 0)); return v; }

/* DAA: correção decimal */
static uint8_t daa(Z80 *z) {
    uint8_t a = z->a, adj = 0, cf = (uint8_t)(z->f & CF);
    if ((z->f & HF) || (a & 0x0F) > 9) adj |= 0x06;
    if (cf || a > 0x99) adj |= 0x60;
    if (z->f & NF) a = (uint8_t)(a - adj);
    else a = (uint8_t)(a + adj);
    z->f = (uint8_t)((z->f & NF) | szp[a] | (parity[a] ? PF : 0) |
                     ((cf || (z->a > 0x99)) ? CF : 0) |
                     (((z->a ^ a) & 0x10) ? HF : 0));
    return a;
}

/* troca os nibbles */
static uint8_t rrd(Z80 *z, uint8_t m) {
    uint8_t a = z->a;
    z->a = (uint8_t)((a & 0xF0) | (m & 0x0F));
    m = (uint8_t)((m >> 4) | (a << 4));
    z->f = (uint8_t)((z->f & CF) | szp[z->a] | (parity[z->a] ? PF : 0));
    return m;
}
static uint8_t rld(Z80 *z, uint8_t m) {
    uint8_t a = z->a;
    z->a = (uint8_t)((a & 0xF0) | (m >> 4));
    m = (uint8_t)((m << 4) | (a & 0x0F));
    z->f = (uint8_t)((z->f & CF) | szp[z->a] | (parity[z->a] ? PF : 0));
    return m;
}

/* operandos r do opcode base (0..7): B,C,D,E,H,L,(HL),A */
static uint8_t get_r(Z80 *z, int r) {
    switch (r) {
    case 0: return z->b;
    case 1: return z->c;
    case 2: return z->d;
    case 3: return z->e;
    case 4: return z->h;
    case 5: return z->l;
    case 6: return rd(z, get_hl(z));
    default: return z->a;
    }
}
static void set_r(Z80 *z, int r, uint8_t v) {
    switch (r) {
    case 0: z->b = v; break;
    case 1: z->c = v; break;
    case 2: z->d = v; break;
    case 3: z->e = v; break;
    case 4: z->h = v; break;
    case 5: z->l = v; break;
    case 6: wr(z, get_hl(z), v); break;
    default: z->a = v; break;
    }
}

static int cond(Z80 *z, int c) {
    switch (c) {
    case 0: return !(z->f & ZF);
    case 1: return (z->f & ZF) != 0;
    case 2: return !(z->f & CF);
    case 3: return (z->f & CF) != 0;
    case 4: return !(z->f & PF);
    case 5: return (z->f & PF) != 0;
    case 6: return !(z->f & SF);
    default: return (z->f & SF) != 0;
    }
}

static uint8_t cb_op(Z80 *z, uint8_t op, uint8_t v) {
    int x = op >> 6, y = (op >> 3) & 7, bit = (op >> 3) & 7;
    switch (x) {
    case 0:
        switch (y) {
        case 0: return rlc(z, v);
        case 1: return rrc(z, v);
        case 2: return rl(z, v);
        case 3: return rr(z, v);
        case 4: return sla(z, v);
        case 5: return sra(z, v);
        case 6: return sll(z, v);
        default: return srl(z, v);
        }
    case 1: {
        uint8_t f = (uint8_t)((z->f & CF) | HF | (v & (SF | YF | XF)));
        if (!(v & (1u << bit))) f |= ZF | PF;
        z->f = f;
        return v;
    }
    case 2: return (uint8_t)(v & ~(1u << bit));
    default: return (uint8_t)(v | (1u << bit));
    }
}

/* ---- prefixo DD/FD (IX/IY) ------------------------------------------- */

static uint16_t idx_val(Z80 *z, int iy) { return iy ? z->iy : z->ix; }
static void idx_set(Z80 *z, int iy, uint16_t v) { if (iy) z->iy = v; else z->ix = v; }

/* executa uma instrução com prefixo DD/FD; devolve os ciclos */
static int exec_idx(Z80 *z, int iy) {
    uint8_t op = fetch(z);
    uint16_t ix = idx_val(z, iy);
    int base = 0;

    switch (op) {
    case 0x09: idx_set(z, iy, add16(z, ix, get_bc(z))); return 15;
    case 0x19: idx_set(z, iy, add16(z, ix, get_de(z))); return 15;
    case 0x29: idx_set(z, iy, add16(z, ix, ix)); return 15;
    case 0x39: idx_set(z, iy, add16(z, ix, z->sp)); return 15;
    case 0x21: idx_set(z, iy, fetch16(z)); return 14;
    case 0x22: {
        uint16_t a = fetch16(z);
        wr(z, a, (uint8_t)ix); wr(z, (uint16_t)(a + 1), (uint8_t)(ix >> 8));
        return 20;
    }
    case 0x2A: {
        uint16_t a = fetch16(z);
        uint16_t v = rd(z, a);
        v |= (uint16_t)rd(z, (uint16_t)(a + 1)) << 8;
        idx_set(z, iy, v);
        return 20;
    }
    case 0x23: idx_set(z, iy, (uint16_t)(ix + 1)); return 10;
    case 0x2B: idx_set(z, iy, (uint16_t)(ix - 1)); return 10;
    case 0x24: z->h = (uint8_t)(ix >> 8); return 8;   /* IXH (não-doc) */
    case 0x25: z->h = dec8(z, (uint8_t)(ix >> 8)); idx_set(z, iy, (uint16_t)((z->h << 8) | (ix & 0xFF))); return 8;
    case 0x26: z->h = fetch(z); idx_set(z, iy, (uint16_t)((z->h << 8) | (ix & 0xFF))); return 11;
    case 0x2C: z->l = (uint8_t)ix; return 8;
    case 0x2D: z->l = dec8(z, (uint8_t)ix); idx_set(z, iy, (uint16_t)((ix & 0xFF00) | z->l)); return 8;
    case 0x2E: z->l = fetch(z); idx_set(z, iy, (uint16_t)((ix & 0xFF00) | z->l)); return 11;
    case 0x34: case 0x35: {
        int8_t d = (int8_t)fetch(z);
        uint16_t a = (uint16_t)(ix + d);
        uint8_t v = rd(z, a);
        v = (op == 0x34) ? inc8(z, v) : dec8(z, v);
        wr(z, a, v);
        return 23;
    }
    case 0x36: {
        int8_t d = (int8_t)fetch(z);
        uint8_t n = fetch(z);
        wr(z, (uint16_t)(ix + d), n);
        return 19;
    }
    case 0x46: case 0x4E: case 0x56: case 0x5E:
    case 0x66: case 0x6E: case 0x7E: {
        int8_t d = (int8_t)fetch(z);
        set_r(z, (op >> 3) & 7, rd(z, (uint16_t)(ix + d)));
        return 19;
    }
    case 0x70: case 0x71: case 0x72: case 0x73:
    case 0x74: case 0x75: case 0x77: {
        int8_t d = (int8_t)fetch(z);
        wr(z, (uint16_t)(ix + d), get_r(z, op & 7));
        return 19;
    }
    case 0x86: case 0x8E: case 0x96: case 0x9E:
    case 0xA6: case 0xAE: case 0xB6: case 0xBE: {
        int8_t d = (int8_t)fetch(z);
        uint8_t v = rd(z, (uint16_t)(ix + d));
        int o = (op >> 3) & 7;
        if (o == 7) sub8(z, z->a, v, 0);
        else z->a = alu(z, o, v);
        return 19;
    }
    case 0xE1: idx_set(z, iy, pop16(z)); return 14;
    case 0xE5: push16(z, ix); return 15;
    case 0xE3: {
        uint16_t v = pop16(z);
        push16(z, ix);
        idx_set(z, iy, v);
        return 23;
    }
    case 0xE9: z->pc = ix; return 8;
    case 0xF9: z->sp = ix; return 10;
    case 0xCB: {
        int8_t d = (int8_t)fetch(z);
        uint8_t sub = fetch(z);
        uint16_t a = (uint16_t)(ix + d);
        uint8_t v = rd(z, a);
        if ((sub & 0xC0) == 0) {
            uint8_t r = cb_op(z, sub, v);
            wr(z, a, r);
            set_r(z, (sub >> 3) & 7, r);            /* forma não-doc: copia */
        } else if ((sub & 0xC0) == 0x40) {
            cb_op(z, sub, v);                       /* BIT */
        } else {
            wr(z, a, cb_op(z, sub, v));
        }
        return 23;
    }
    case 0xDD: case 0xFD:
        return exec_idx(z, iy) + 4;                 /* prefixo duplo */
    default:
        base = 1;
        break;
    }
    if (base) {
        /* instruções que não usam (IX+d): reexecuta o opcode sem o prefixo */
        z->pc--;
        switch (op) {
        case 0x44: z->b = (uint8_t)(ix >> 8); return 8;
        case 0x45: z->b = (uint8_t)ix; return 8;
        case 0x4C: z->c = (uint8_t)(ix >> 8); return 8;
        case 0x4D: z->c = (uint8_t)ix; return 8;
        case 0x54: z->d = (uint8_t)(ix >> 8); return 8;
        case 0x55: z->d = (uint8_t)ix; return 8;
        case 0x5C: z->e = (uint8_t)(ix >> 8); return 8;
        case 0x5D: z->e = (uint8_t)ix; return 8;
        case 0x7C: z->a = (uint8_t)(ix >> 8); return 8;
        case 0x7D: z->a = (uint8_t)ix; return 8;
        case 0x84: z->a = add8(z, z->a, (uint8_t)(ix >> 8), 0); return 8;
        case 0x85: z->a = add8(z, z->a, (uint8_t)ix, 0); return 8;
        case 0x8C: z->a = add8(z, z->a, (uint8_t)(ix >> 8), (uint8_t)(z->f & CF)); return 8;
        case 0x8D: z->a = add8(z, z->a, (uint8_t)ix, (uint8_t)(z->f & CF)); return 8;
        case 0x94: z->a = sub8(z, z->a, (uint8_t)(ix >> 8), 0); return 8;
        case 0x95: z->a = sub8(z, z->a, (uint8_t)ix, 0); return 8;
        case 0x9C: z->a = sub8(z, z->a, (uint8_t)(ix >> 8), (uint8_t)(z->f & CF)); return 8;
        case 0x9D: z->a = sub8(z, z->a, (uint8_t)ix, (uint8_t)(z->f & CF)); return 8;
        case 0xA4: z->a = and8(z, z->a, (uint8_t)(ix >> 8)); return 8;
        case 0xA5: z->a = and8(z, z->a, (uint8_t)ix); return 8;
        case 0xAC: z->a = xor8(z, z->a, (uint8_t)(ix >> 8)); return 8;
        case 0xAD: z->a = xor8(z, z->a, (uint8_t)ix); return 8;
        case 0xB4: z->a = or8(z, z->a, (uint8_t)(ix >> 8)); return 8;
        case 0xB5: z->a = or8(z, z->a, (uint8_t)ix); return 8;
        case 0xBC: sub8(z, z->a, (uint8_t)(ix >> 8), 0); return 8;
        case 0xBD: sub8(z, z->a, (uint8_t)ix, 0); return 8;
        default:
            /* reexecuta o handler normal (o prefixo é ignorado) */
            return 4;                        /* +4 do prefixo no caller */
        }
    }
    return 4;
}

/* ---- prefixo ED ------------------------------------------------------ */

static int exec_ed(Z80 *z) {
    uint8_t op = fetch(z);
    switch (op) {
    case 0x40: case 0x48: case 0x50: case 0x58:
    case 0x60: case 0x68: case 0x70: case 0x78: {
        uint8_t v = inb(z, get_bc(z));
        if (op != 0x70) set_r(z, (op >> 3) & 7, v);
        z->f = (uint8_t)((z->f & CF) | szp[v] | (parity[v] ? PF : 0));
        return 12;
    }
    case 0x41: case 0x49: case 0x51: case 0x59:
    case 0x61: case 0x69: case 0x71: case 0x79:
        outb(z, get_bc(z), op == 0x71 ? 0 : get_r(z, (op >> 3) & 7));
        return 12;
    case 0x42: set_hl(z, sbc16(z, get_hl(z), get_bc(z))); return 15;
    case 0x4A: set_hl(z, adc16(z, get_hl(z), get_bc(z))); return 15;
    case 0x52: set_hl(z, sbc16(z, get_hl(z), get_de(z))); return 15;
    case 0x5A: set_hl(z, adc16(z, get_hl(z), get_de(z))); return 15;
    case 0x62: set_hl(z, sbc16(z, get_hl(z), get_hl(z))); return 15;
    case 0x6A: set_hl(z, adc16(z, get_hl(z), get_hl(z))); return 15;
    case 0x72: set_hl(z, sbc16(z, get_hl(z), z->sp)); return 15;
    case 0x7A: set_hl(z, adc16(z, get_hl(z), z->sp)); return 15;
    case 0x43: case 0x53: case 0x63: case 0x73: {
        uint16_t a = fetch16(z);
        uint16_t v = (op == 0x43) ? get_bc(z) : (op == 0x53) ? get_de(z)
                   : (op == 0x63) ? get_hl(z) : z->sp;
        wr(z, a, (uint8_t)v); wr(z, (uint16_t)(a + 1), (uint8_t)(v >> 8));
        return 20;
    }
    case 0x4B: case 0x5B: case 0x6B: case 0x7B: {
        uint16_t a = fetch16(z);
        uint16_t v = rd(z, a);
        v |= (uint16_t)rd(z, (uint16_t)(a + 1)) << 8;
        if (op == 0x4B) set_bc(z, v);
        else if (op == 0x5B) set_de(z, v);
        else if (op == 0x6B) set_hl(z, v);
        else z->sp = v;
        return 20;
    }
    case 0x44: case 0x4C: case 0x54: case 0x5C:
    case 0x64: case 0x6C: case 0x74: case 0x7C: {
        uint8_t v = sub8(z, 0, get_r(z, (op >> 3) & 7), 0);
        set_r(z, (op >> 3) & 7, v);
        return 8;
    }
    case 0x45: case 0x4D: case 0x55: case 0x5D:
    case 0x65: case 0x6D: case 0x75: case 0x7D:
        z->pc = pop16(z);
        return 14;
    case 0x46: case 0x4E: case 0x66: case 0x6E: z->im = 0; return 8;
    case 0x56: case 0x76: z->im = 1; return 8;
    case 0x5E: case 0x7E: z->im = 2; return 8;
    case 0x47: z->i = z->a; return 9;
    case 0x4F: z->r = z->a; return 9;
    case 0x57: z->a = z->i;
        z->f = (uint8_t)((z->f & CF) | szp[z->a] | (z->iff2 ? PF : 0));
        return 9;
    case 0x5F: z->a = z->r;
        z->f = (uint8_t)((z->f & CF) | szp[z->a] | (z->iff2 ? PF : 0));
        return 9;
    case 0x6F: {
        uint8_t m = rd(z, get_hl(z));
        wr(z, get_hl(z), rrd(z, m));
        return 18;
    }
    case 0x67: {
        uint8_t m = rd(z, get_hl(z));
        wr(z, get_hl(z), rld(z, m));
        return 18;
    }
    case 0xA0: case 0xA8: case 0xB0: case 0xB8: {   /* LDI/LDD/LDIR/LDDR */
        uint8_t v = rd(z, get_hl(z));
        wr(z, get_de(z), v);
        {
            int dir = (op == 0xA0 || op == 0xB0) ? 1 : -1;
            set_hl(z, (uint16_t)(get_hl(z) + dir));
            set_de(z, (uint16_t)(get_de(z) + dir));
        }
        {
            uint16_t bc = (uint16_t)(get_bc(z) - 1);
            set_bc(z, bc);
            z->f = (uint8_t)((z->f & (SF | ZF | CF)) | (bc ? PF : 0));
            if (op >= 0xB0 && bc != 0) {
                /* LDIR/LDDR: repete a instrução (ED + opcode) até BC = 0 */
                z->pc -= 2;
            }
        }
        return (op >= 0xB0) ? 21 : 16;
    }
    case 0xA1: case 0xA9: case 0xB1: case 0xB9: {   /* CPI/CPD/CPIR/CPDR */
        uint8_t v = rd(z, get_hl(z));
        uint8_t r = sub8(z, z->a, v, 0);
        (void)r;
        {
            int dir = (op == 0xA1 || op == 0xB1) ? 1 : -1;
            set_hl(z, (uint16_t)(get_hl(z) + dir));
        }
        {
            uint16_t bc = (uint16_t)(get_bc(z) - 1);
            set_bc(z, bc);
            z->f = (uint8_t)((z->f & ~(YF | XF)) | (bc ? PF : 0) |
                             ((uint8_t)(z->a - v - ((z->f & HF) ? 1 : 0)) & YF) |
                             ((uint8_t)(z->a - v) & XF));
            if (op >= 0xB0 && bc != 0 && !(z->f & ZF))
                z->pc -= 2;                        /* repete até achar ou BC = 0 */
        }
        return (op >= 0xB0) ? 21 : 16;
    }
    case 0xA2: case 0xAA: case 0xB2: case 0xBA: {   /* INI/IND/INIR/INDR */
        uint8_t v = inb(z, get_bc(z));
        wr(z, get_hl(z), v);
        {
            int dir = (op == 0xA2 || op == 0xB2) ? 1 : -1;
            set_hl(z, (uint16_t)(get_hl(z) + dir));
        }
        z->b = dec8(z, z->b);
        if (op >= 0xB0 && z->b != 0)
            z->pc -= 2;
        return 16;
    }
    case 0xA3: case 0xAB: case 0xB3: case 0xBB: {   /* OUTI/OUTD/OTIR/OTDR */
        uint8_t v = rd(z, get_hl(z));
        outb(z, get_bc(z), v);
        {
            int dir = (op == 0xA3 || op == 0xB3) ? 1 : -1;
            set_hl(z, (uint16_t)(get_hl(z) + dir));
        }
        z->b = dec8(z, z->b);
        if (op >= 0xB0 && z->b != 0)
            z->pc -= 2;
        return 16;
    }
    default:
        z80_bad_op++;
        z80_bad_pc = z->pc;
        z80_bad_byte = op;
        z->halted = 1;
        return 8;
    }
}

/* ---- execução -------------------------------------------------------- */

int z80_step(Z80 *z) {
    uint8_t op;
    int cyc = 4;

    if (z->halted) {
        if (z->irq_line && z->iff1) {
            z->halted = 0;
        } else {
            z->cycles += 4;
            return 4;
        }
    }

    if (z->irq_line && z->iff1) {
        z->irq_line = 0;
        z->iff1 = z->iff2 = 0;
        z->r++;
        push16(z, z->pc);
        z->pc = 0x0038;
        z->cycles += 13;
        return 13;
    }

    op = fetch(z);
    z->r = (uint8_t)((z->r & 0x80) | ((z->r + 1) & 0x7F));

    switch (op) {
    case 0x00: cyc = 4; break;                        /* NOP */
    case 0x08: {                                      /* EX AF,AF' */
        uint8_t t;
        t = z->a; z->a = z->a2; z->a2 = t;
        t = z->f; z->f = z->f2; z->f2 = t;
        cyc = 4; break;
    }
    case 0x10: {                                      /* DJNZ */
        int8_t d = (int8_t)fetch(z);
        z->b = (uint8_t)(z->b - 1);
        if (z->b) { z->pc = (uint16_t)(z->pc + d); cyc = 13; }
        else cyc = 8;
        break;
    }
    case 0x18: { int8_t d = (int8_t)fetch(z); z->pc = (uint16_t)(z->pc + d); cyc = 12; break; }
    case 0x20: case 0x28: case 0x30: case 0x38: {     /* JR cc */
        int8_t d = (int8_t)fetch(z);
        if (cond(z, (op >> 3) & 3)) { z->pc = (uint16_t)(z->pc + d); cyc = 12; }
        else cyc = 7;
        break;
    }
    case 0x01: set_bc(z, fetch16(z)); cyc = 10; break;
    case 0x11: set_de(z, fetch16(z)); cyc = 10; break;
    case 0x21: set_hl(z, fetch16(z)); cyc = 10; break;
    case 0x31: z->sp = fetch16(z); cyc = 10; break;
    case 0x09: set_hl(z, add16(z, get_hl(z), get_bc(z))); cyc = 11; break;
    case 0x19: set_hl(z, add16(z, get_hl(z), get_de(z))); cyc = 11; break;
    case 0x29: set_hl(z, add16(z, get_hl(z), get_hl(z))); cyc = 11; break;
    case 0x39: set_hl(z, add16(z, get_hl(z), z->sp)); cyc = 11; break;
    case 0x02: wr(z, get_bc(z), z->a); cyc = 7; break;
    case 0x12: wr(z, get_de(z), z->a); cyc = 7; break;
    case 0x0A: z->a = rd(z, get_bc(z)); cyc = 7; break;
    case 0x1A: z->a = rd(z, get_de(z)); cyc = 7; break;
    case 0x22: { uint16_t a = fetch16(z); wr(z, a, (uint8_t)get_hl(z)); wr(z, (uint16_t)(a + 1), (uint8_t)(get_hl(z) >> 8)); cyc = 16; break; }
    case 0x2A: { uint16_t a = fetch16(z); uint16_t v = rd(z, a); v |= (uint16_t)rd(z, (uint16_t)(a + 1)) << 8; set_hl(z, v); cyc = 16; break; }
    case 0x32: { uint16_t a = fetch16(z); wr(z, a, z->a); cyc = 13; break; }
    case 0x3A: { uint16_t a = fetch16(z); z->a = rd(z, a); cyc = 13; break; }
    case 0x03: set_bc(z, (uint16_t)(get_bc(z) + 1)); cyc = 6; break;
    case 0x13: set_de(z, (uint16_t)(get_de(z) + 1)); cyc = 6; break;
    case 0x23: set_hl(z, (uint16_t)(get_hl(z) + 1)); cyc = 6; break;
    case 0x33: z->sp++; cyc = 6; break;
    case 0x0B: set_bc(z, (uint16_t)(get_bc(z) - 1)); cyc = 6; break;
    case 0x1B: set_de(z, (uint16_t)(get_de(z) - 1)); cyc = 6; break;
    case 0x2B: set_hl(z, (uint16_t)(get_hl(z) - 1)); cyc = 6; break;
    case 0x3B: z->sp--; cyc = 6; break;
    case 0x04: case 0x0C: case 0x14: case 0x1C:
    case 0x24: case 0x2C: case 0x34: case 0x3C:
        set_r(z, (op >> 3) & 7, inc8(z, get_r(z, (op >> 3) & 7)));
        cyc = (op == 0x34) ? 11 : 4;
        break;
    case 0x05: case 0x0D: case 0x15: case 0x1D:
    case 0x25: case 0x2D: case 0x35: case 0x3D:
        set_r(z, (op >> 3) & 7, dec8(z, get_r(z, (op >> 3) & 7)));
        cyc = (op == 0x35) ? 11 : 4;
        break;
    case 0x06: case 0x0E: case 0x16: case 0x1E:
    case 0x26: case 0x2E: case 0x36: case 0x3E:
        set_r(z, (op >> 3) & 7, fetch(z));
        cyc = (op == 0x36) ? 10 : 7;
        break;
    case 0x07: z->a = rlc(z, z->a); z->f &= (uint8_t)~(SF | ZF | PF); cyc = 4; break;
    case 0x0F: z->a = rrc(z, z->a); z->f &= (uint8_t)~(SF | ZF | PF); cyc = 4; break;
    case 0x17: z->a = rl(z, z->a); z->f &= (uint8_t)~(SF | ZF | PF); cyc = 4; break;
    case 0x1F: z->a = rr(z, z->a); z->f &= (uint8_t)~(SF | ZF | PF); cyc = 4; break;
    case 0x27: z->a = daa(z); cyc = 4; break;
    case 0x2F: z->a = (uint8_t)~z->a; z->f = (uint8_t)((z->f & (CF | PF | ZF | SF)) | HF | NF); cyc = 4; break;
    case 0x37: z->f = (uint8_t)((z->f & (SF | ZF | PF)) | CF); cyc = 4; break;
    case 0x3F: z->f = (uint8_t)((z->f & (SF | ZF | PF)) | ((z->f & CF) ? HF : 0)); cyc = 4; break;
    case 0x76: z->halted = 1; cyc = 4; break;
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
    case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
    case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
    case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
    case 0x68: case 0x69: case 0x6A: case 0x6B: case 0x6C: case 0x6D: case 0x6E: case 0x6F:
    case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x77:
    case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F:
        if (op == 0x76) { cyc = 4; break; }
        set_r(z, (op >> 3) & 7, get_r(z, op & 7));
        cyc = ((op & 7) == 6 || ((op >> 3) & 7) == 6) ? 7 : 4;
        break;
    case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
    case 0x88: case 0x89: case 0x8A: case 0x8B: case 0x8C: case 0x8D: case 0x8E: case 0x8F:
    case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
    case 0x98: case 0x99: case 0x9A: case 0x9B: case 0x9C: case 0x9D: case 0x9E: case 0x9F:
    case 0xA0: case 0xA1: case 0xA2: case 0xA3: case 0xA4: case 0xA5: case 0xA6: case 0xA7:
    case 0xA8: case 0xA9: case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF:
    case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7:
    case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF:
        if (op >= 0xC0) break;
        {
            int o = (op >> 3) & 7;
            uint8_t v = get_r(z, op & 7);
            if (o == 7) sub8(z, z->a, v, 0);
            else z->a = alu(z, o, v);
            cyc = ((op & 7) == 6) ? 7 : 4;
        }
        break;
    case 0xC0: case 0xC8: case 0xD0: case 0xD8:
    case 0xE0: case 0xE8: case 0xF0: case 0xF8:
        if (cond(z, (op >> 3) & 7)) { z->pc = pop16(z); cyc = 11; }
        else cyc = 5;
        break;
    case 0xC1: set_bc(z, pop16(z)); cyc = 10; break;
    case 0xD1: set_de(z, pop16(z)); cyc = 10; break;
    case 0xE1: set_hl(z, pop16(z)); cyc = 10; break;
    case 0xF1: { uint16_t v = pop16(z); z->a = (uint8_t)(v >> 8); z->f = (uint8_t)v; cyc = 10; break; }
    case 0xC5: push16(z, get_bc(z)); cyc = 11; break;
    case 0xD5: push16(z, get_de(z)); cyc = 11; break;
    case 0xE5: push16(z, get_hl(z)); cyc = 11; break;
    case 0xF5: push16(z, (uint16_t)((z->a << 8) | z->f)); cyc = 11; break;
    case 0xC2: case 0xCA: case 0xD2: case 0xDA:
    case 0xE2: case 0xEA: case 0xF2: case 0xFA: {
        uint16_t a = fetch16(z);
        if (cond(z, (op >> 3) & 7)) { z->pc = a; cyc = 10; }
        else cyc = 7;
        break;
    }
    case 0xC3: z->pc = fetch16(z); cyc = 10; break;
    case 0xC4: case 0xCC: case 0xD4: case 0xDC:
    case 0xE4: case 0xEC: case 0xF4: case 0xFC: {
        uint16_t a = fetch16(z);
        if (cond(z, (op >> 3) & 7)) { push16(z, z->pc); z->pc = a; cyc = 17; }
        else cyc = 10;
        break;
    }
    case 0xCD: { uint16_t a = fetch16(z); push16(z, z->pc); z->pc = a; cyc = 17; break; }
    case 0xC6: z->a = add8(z, z->a, fetch(z), 0); cyc = 7; break;
    case 0xCE: z->a = add8(z, z->a, fetch(z), (uint8_t)(z->f & CF)); cyc = 7; break;
    case 0xD6: z->a = sub8(z, z->a, fetch(z), 0); cyc = 7; break;
    case 0xDE: z->a = sub8(z, z->a, fetch(z), (uint8_t)(z->f & CF)); cyc = 7; break;
    case 0xE6: z->a = and8(z, z->a, fetch(z)); cyc = 7; break;
    case 0xEE: z->a = xor8(z, z->a, fetch(z)); cyc = 7; break;
    case 0xF6: z->a = or8(z, z->a, fetch(z)); cyc = 7; break;
    case 0xFE: sub8(z, z->a, fetch(z), 0); cyc = 7; break;
    case 0xC7: case 0xCF: case 0xD7: case 0xDF:
    case 0xE7: case 0xEF: case 0xF7: case 0xFF:
        push16(z, z->pc);
        z->pc = (uint16_t)(op & 0x38);
        cyc = 11;
        break;
    case 0xC9: z->pc = pop16(z); cyc = 10; break;
    case 0xD9: {                                      /* EXX */
        uint8_t t;
        t = z->b; z->b = z->b2; z->b2 = t;
        t = z->c; z->c = z->c2; z->c2 = t;
        t = z->d; z->d = z->d2; z->d2 = t;
        t = z->e; z->e = z->e2; z->e2 = t;
        t = z->h; z->h = z->h2; z->h2 = t;
        t = z->l; z->l = z->l2; z->l2 = t;
        cyc = 4; break;
    }
    case 0xE3: {                                      /* EX (SP),HL */
        uint16_t v = pop16(z);
        push16(z, get_hl(z));
        set_hl(z, v);
        cyc = 19; break;
    }
    case 0xE9: z->pc = get_hl(z); cyc = 4; break;
    case 0xEB: {                                      /* EX DE,HL */
        uint8_t t;
        t = z->d; z->d = z->h; z->h = t;
        t = z->e; z->e = z->l; z->l = t;
        cyc = 4; break;
    }
    case 0xF3: z->iff1 = z->iff2 = 0; cyc = 4; break;
    case 0xFB: z->iff1 = z->iff2 = 1; cyc = 4; break;
    case 0xF9: z->sp = get_hl(z); cyc = 6; break;
    case 0xDB: z->a = inb(z, (uint16_t)((fetch(z) << 8) | z->a)); cyc = 11; break;
    case 0xD3: outb(z, (uint16_t)((fetch(z) << 8) | z->a), z->a); cyc = 11; break;
    case 0xCB: {
        uint8_t sub = fetch(z);
        int r = sub & 7;
        uint8_t v = get_r(z, r);
        v = cb_op(z, sub, v);
        if ((sub & 0xC0) != 0x40) set_r(z, r, v);
        cyc = (r == 6) ? 15 : 8;
        break;
    }
    case 0xDD: cyc = 4 + exec_idx(z, 0); break;
    case 0xFD: cyc = 4 + exec_idx(z, 1); break;
    case 0xED: cyc = exec_ed(z); break;
    default:
        z80_bad_op++;
        z80_bad_pc = z->pc;
        z80_bad_byte = op;
        z->halted = 1;
        cyc = 4;
        break;
    }

    z->cycles += (uint64_t)cyc;
    return cyc;
}

void z80_init(Z80 *z) {
    memset(z, 0, sizeof *z);
    z80_reset(z);
}

void z80_reset(Z80 *z) {
    z->pc = 0;
    z->sp = 0xFFFF;
    z->a = z->f = z->b = z->c = z->d = z->e = z->h = z->l = 0xFF;
    z->iff1 = z->iff2 = 0;
    z->im = 0;
    z->halted = 0;
    z->irq_line = 0;
}

void z80_irq(Z80 *z) { z->irq_line = 1; }

int z80_run(Z80 *z, int cycles) {
    int used = 0;
    while (used < cycles) {
        used += z80_step(z);
        if (z80_bad_op)
            break;
    }
    return used;
}
