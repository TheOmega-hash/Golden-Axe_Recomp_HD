/* ga_sound.c — Z80 + YM2612 + PSG sobre a RAM do driver (ver ga_sound.h). */
#include "ga_sound.h"

#include <string.h>

/* ---- log de oráculo (mesmo formato do gadump) ------------------------ */

/* Registro de 8 bytes: frame u32 LE, porta, registrador, dado, reservado.
 * Porta 0..3 = $4000..$4003 do Z80 (YM); 4 = PSG ($7F11). O frame é 0-based:
 * o quadro N é o N-ésimo `ga_sound_frame` (o emulador conta igual). */
static void snd_log_write(GaSound *s, u8 port, u8 reg, u8 data) {
    u8 rec[8];
    u32 f;

    if (!s->ym_log_file)
        return;
    f = s->frames ? (u32)(s->frames - 1) : 0;
    rec[0] = (u8)f;
    rec[1] = (u8)(f >> 8);
    rec[2] = (u8)(f >> 16);
    rec[3] = (u8)(f >> 24);
    rec[4] = port;
    rec[5] = reg;
    rec[6] = data;
    rec[7] = 0;
    fwrite(rec, 1, sizeof rec, s->ym_log_file);
    s->ym_log_writes++;
}

/* ---- mapa de memória do Z80 ------------------------------------------ */

static uint8_t snd_read(void *user, uint16_t addr) {
    GaSound *s = (GaSound *)user;
    if (addr < 0x2000) {
        s->rd_lo++;
        return s->m->z80_space[addr];
    }
    if (addr < 0x4000) {                   /* espelho de $0000-$1FFF */
        s->rd_mirror++;
        return s->m->z80_space[addr & 0x1FFF];
    }
    if (addr == 0x4000 || addr == 0x4001)
        return 0x00;                       /* status do YM: nunca ocupado */
    if (addr >= 0x8000) {
        /* janela de banco: lê o barramento do 68K (a música vive na ROM) */
        u32 m68k = (s->z80_bank << 15) | (u32)(addr & 0x7FFF);
        u8 v = ga_read8(s->m, m68k);
        u32 slot = s->hi_n & 255u;
        s->rd_hi++;
        s->hi_addr[slot] = addr;
        s->hi_val[slot] = v;
        s->hi_pc[slot] = s->z80.pc;
        s->hi_n++;
        return v;
    }
    if (addr >= 0x7F00) {
        s->rd_io++;
        return 0xFF;                       /* PSG/VDP não têm leitura útil */
    }
    return 0xFF;
}

static void snd_write(void *user, uint16_t addr, uint8_t val) {
    GaSound *s = (GaSound *)user;
    if (addr < 0x2000) {
        s->wr_lo++;
        s->m->z80_space[addr] = val;
        return;
    }
    if (addr < 0x4000) {                   /* espelho de $0000-$1FFF */
        s->wr_mirror++;
        s->m->z80_space[addr & 0x1FFF] = val;
        return;
    }
    if (addr == 0x6000 || addr == 0x6001) {
        /* registro de banco: o bit 0 de cada escrita entra pelo topo (9 bits) */
        s->wr_6000++;
        s->z80_bank = (s->z80_bank >> 1) | ((u32)(val & 1) << 8);
        return;
    }
    if (addr >= 0x8000) {
        u32 m68k = (s->z80_bank << 15) | (u32)(addr & 0x7FFF);
        s->wr_hi++;
        ga_write8(s->m, m68k, val);
        return;
    }
    if (addr >= 0x4000 && addr <= 0x4003) {
        /* as duas portas do YM (banco 0 em $4000/$4001 e banco 1 em
         * $4002/$4003); o driver pode usar as duas */
        u32 slot = s->ym_log_n & 511u;
        s->ym_port[addr & 3]++;
        s->ym_log_port[slot] = (u8)(addr & 3);
        s->ym_log_reg[slot] = (u8)((addr & 1) ? s->ym.addr[(addr >> 1) & 1]
                                              : val);
        s->ym_log_val[slot] = val;
        s->ym_log_pc[slot] = s->z80.pc;
        s->ym_log_ret[slot] = (u16)(s->z80.read(s->z80.user, s->z80.sp) |
                                    (s->z80.read(s->z80.user,
                                                 (u16)(s->z80.sp + 1)) << 8));
        s->ym_log_n++;
        snd_log_write(s, (u8)(addr & 3), s->ym_log_reg[slot], val);
        ym2612_write(&s->ym, addr & 3, val);
        s->ym_writes++;
        return;
    }
    if (addr == 0x7F11) {
        /* log circular das últimas escritas do PSG (diagnóstico) */
        u32 slot = s->psg_log_n & 31u;
        s->psg_log_val[slot] = val;
        s->psg_log_pc[slot] = s->z80.pc;
        s->psg_log_n++;
        snd_log_write(s, 4, 0xFF, val);
        sn76489_write(&s->psg, val);
        s->psg_writes++;
        return;
    }
}

static uint8_t snd_in(void *user, uint16_t port) {
    (void)user;
    (void)port;
    return 0xFF;                           /* nada lido pelas portas do Z80 */
}

static void snd_out(void *user, uint16_t port, uint8_t val) {
    GaSound *s = (GaSound *)user;
    (void)s;
    (void)port;
    (void)val;
}

/* ---- API ------------------------------------------------------------- */

void ga_sound_init(GaSound *s, GaMachine *m, unsigned sample_rate) {
    memset(s, 0, sizeof *s);
    s->m = m;
    s->sample_rate = sample_rate ? sample_rate : 44100;
    s->samples_per_frame = s->sample_rate / 60u;
    if (s->samples_per_frame > GA_SOUND_MAX_SAMPLES)
        s->samples_per_frame = GA_SOUND_MAX_SAMPLES;
    s->cycles_per_frame = 3579545u / 60u;  /* clock do Z80 (NTSC) */
    ym2612_init(&s->ym, s->sample_rate);
    sn76489_init(&s->psg, s->sample_rate);
    z80_init(&s->z80);
    s->z80.user = s;
    s->z80.read = snd_read;
    s->z80.write = snd_write;
    s->z80.in = snd_in;
    s->z80.out = snd_out;
    s->enabled = 1;
}

void ga_sound_core_reset(GaSound *s) {
    z80_reset(&s->z80);
    ym2612_init(&s->ym, s->sample_rate);
    sn76489_init(&s->psg, s->sample_rate);
}

int ga_sound_log_open(GaSound *s, const char *path) {
    ga_sound_log_close(s);
    s->ym_log_writes = 0;
    s->ym_log_file = fopen(path, "wb");
    if (!s->ym_log_file)
        return 0;
    printf("[som] log de oráculo: %s (frame u32 LE, porta, reg, dado)\n", path);
    return 1;
}

void ga_sound_log_close(GaSound *s) {
    if (!s->ym_log_file)
        return;
    fflush(s->ym_log_file);
    fclose(s->ym_log_file);
    s->ym_log_file = NULL;
    printf("[som] log de oráculo: %llu escritas\n", s->ym_log_writes);
    /* Histograma dos PCs das últimas 512 escritas (diagnóstico: mostra onde o
     * driver passa o tempo quando o fluxo diverge do oráculo). */
    {
        u16 pcs[64];
        u32 cnt[64];
        int n = 0, i, j;
        for (i = 0; i < 512; i++) {
            u16 p = s->ym_log_pc[i];
            for (j = 0; j < n; j++)
                if (pcs[j] == p) { cnt[j]++; break; }
            if (j == n && n < 64) { pcs[n] = p; cnt[n] = 1; n++; }
        }
        for (i = 0; i < n; i++)
            for (j = i + 1; j < n; j++)
                if (cnt[j] > cnt[i]) {
                    u32 tc = cnt[i]; u16 tp = pcs[i];
                    cnt[i] = cnt[j]; pcs[i] = pcs[j];
                    cnt[j] = tc; pcs[j] = tp;
                }
        printf("[som] PCs do Z80 nas últimas escritas:");
        for (i = 0; i < n && i < 8; i++)
            printf(" $%04X x%u", pcs[i], cnt[i]);
        printf("\n");
        /* retorno (topo da pilha) = chamador da rotina de escrita do YM */
        n = 0;
        for (i = 0; i < 512; i++) {
            u16 p = s->ym_log_ret[i];
            for (j = 0; j < n; j++)
                if (pcs[j] == p) { cnt[j]++; break; }
            if (j == n && n < 64) { pcs[n] = p; cnt[n] = 1; n++; }
        }
        for (i = 0; i < n; i++)
            for (j = i + 1; j < n; j++)
                if (cnt[j] > cnt[i]) {
                    u32 tc = cnt[i]; u16 tp = pcs[i];
                    cnt[i] = cnt[j]; pcs[i] = pcs[j];
                    cnt[j] = tc; pcs[j] = tp;
                }
        printf("[som] chamadores (topo da pilha):");
        for (i = 0; i < n && i < 8; i++)
            printf(" $%04X x%u", pcs[i], cnt[i]);
        printf("\n");
        printf("[som] barramento Z80: RAM %u+%u, IO %u, ALTO($8000+) %u leituras, "
               "escritas RAM %u+%u, banco $6000 x%u (banco atual $%X), ALTO %u\n",
               s->rd_lo, s->rd_mirror, s->rd_io, s->rd_hi,
               s->wr_lo, s->wr_mirror, s->wr_6000, s->z80_bank, s->wr_hi);
        {
            u32 n2 = s->ym_log_n < 512 ? s->ym_log_n : 512;
            u32 base = s->ym_log_n - n2;
            u32 k;
            printf("[som] últimas escritas do YM (n=%u):\n", s->ym_log_n);
            for (k = n2 > 16 ? n2 - 16 : 0; k < n2; k++) {
                u32 idx = (base + k) & 511u;
                printf("    [%u] pc=$%04X ret=$%04X porta=$%u reg=$%02X val=$%02X\n",
                       base + k, s->ym_log_pc[idx], s->ym_log_ret[idx],
                       s->ym_log_port[idx], s->ym_log_reg[idx],
                       s->ym_log_val[idx]);
            }
        }
        printf("[som] estado final do Z80: pc=$%04X sp=$%04X iff1=%u iff2=%u "
               "halted=%u im=%u bad_op=%d\n",
               s->z80.pc, s->z80.sp, s->z80.iff1, s->z80.iff2, s->z80.halted,
               s->z80.im, z80_bad_op);
        {
            u32 n2 = s->hi_n < 256 ? s->hi_n : 256;
            u32 base = s->hi_n - n2;
            u32 k;
            printf("[som] últimas %u leituras da janela de banco "
                   "(banco=$%X):\n", n2, s->z80_bank);
            for (k = n2 > 12 ? n2 - 12 : 0; k < n2; k++) {
                u32 idx = (base + k) & 255u;
                printf("    [%u] $%04X (68K $%06X) = $%02X (pc=$%04X)\n",
                       base + k, s->hi_addr[idx],
                       (s->z80_bank << 15) | (s->hi_addr[idx] & 0x7FFF),
                       s->hi_val[idx], s->hi_pc[idx]);
            }
        }
    }
}

void ga_sound_frame(GaSound *s) {
    unsigned cycles;

    if (!s->enabled)
        return;
    if (s->driver_loads != s->m->z80_driver_loads) {
        /* o $3332 recarregou o driver: o Z80 recomeça do zero */
        s->driver_loads = s->m->z80_driver_loads;
        ga_sound_core_reset(s);
    }
    s->frames++;
    z80_irq(&s->z80);
    s->irqs++;
    cycles = s->cycles_per_frame + s->cycles_rest;
    {
        int used = z80_run(&s->z80, (int)cycles);
        s->cycles_rest = cycles - (unsigned)used;
    }
    s->bad_ops = (u32)z80_bad_op;
    {
        int16_t ym[GA_SOUND_MAX_SAMPLES];
        int16_t psg[GA_SOUND_MAX_SAMPLES];
        unsigned n = s->samples_per_frame;
        ym2612_render(&s->ym, ym, n);
        sn76489_render(&s->psg, psg, n);
        for (unsigned i = 0; i < n; i++) {
            int v = ym[i] + psg[i];
            /* Limitador suave nos picos (o FM simplificado com 6 canais chega
             * perto do fundo de escala): acima de ±24576 comprime 3:1 em vez
             * de cortar seco — mantém a música alta sem distorção audível. */
            if (v > 24576)
                v = 24576 + (v - 24576) / 3;
            else if (v < -24576)
                v = -24576 + (v + 24576) / 3;
            if (v > 32767) v = 32767;
            if (v < -32768) v = -32768;
            s->buf[i] = (int16_t)v;
        }
        s->buf_len = n;
    }
}

unsigned ga_sound_mix(GaSound *s, int16_t *dst, unsigned frames) {
    unsigned n = frames < s->buf_len ? frames : s->buf_len;
    unsigned i;
    for (i = 0; i < n; i++) {
        dst[2 * i] = s->buf[i];
        dst[2 * i + 1] = s->buf[i];
    }
    return n;
}
