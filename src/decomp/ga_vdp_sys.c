/* ga_vdp_sys.c — init do VDP do sistema ($D0C) e os escritores de VRAM que
 * ele usa ($2B08, $2BB8, $2B1E, $2B42, $2B4C, $2B5A, $2B64, $2BC0).
 *
 * $D0C faz, nesta ordem:
 *   17 registradores de controle (tabela $D64)
 *   sombra de 10 bytes em $C114
 *   CRAM[$40] = 0                 ($2B08 zera o hscroll[0] em $AC00)
 *   VSRAM zerada                  ($2BB8, 41 palavras)
 *   tabela de sprites + 320 words ($2B1E; em RAM e VRAM)
 *   fill do plano A, B e janela   ($2B42/$2B4C/$2B5A via $2B64)
 *   16 words zero em VRAM $0000   (salto direto para $2BC0)
 */
#include "ga_boot.h"

/* 17 palavras de controle lidas de $D64 (big-endian). R5 difere da tabela do
 * letreiro SEGA ($5F2): aqui $54 -> tabela de sprites em $A800. */
static const u16 k_sys_regs[17] = {
    0x8004, 0x8134, 0x9011, 0x8B00, 0x8C81, 0x832C, 0x8554, 0x8D2B, 0x8230,
    0x8407, 0x8600, 0x8700, 0x8A00, 0x8E00, 0x8F02, 0x9100, 0x9200,
};

/* $2BC0: escreve `words` palavras de `value` a partir do comando `cmd`. */
static void vdp_fill_words(GaMachine *m, u32 cmd, u32 words, u16 value) {
    u32 i;
    ga_vdp_ctrl(m, (u16)(cmd >> 16));
    ga_vdp_ctrl(m, (u16)cmd);
    for (i = 0; i < words; i++)
        ga_vdp_data(m, value);
}

/* $D40 — limpeza de tela (a segunda metade do init do VDP, chamada tambem
 * pelo titulo em $3DAA): hscroll[0], VSRAM, tabela de sprites, planos A/B e
 * janela, e 16 palavras na VRAM $0000. */
void ga_vdp_clear_screen(GaMachine *m) {
    u32 i;

    /* $2B08 — zera hscroll[0] (VRAM $AC00) */
    ga_vdp_ctrl(m, 0x6C00);
    ga_vdp_ctrl(m, 0x0002);
    ga_vdp_data(m, 0x0000);
    ga_vdp_data(m, 0x0000);

    /* $2BB8 — zera a VSRAM (41 palavras; a ultima cai fora das 40) */
    vdp_fill_words(m, 0x40000010, 0x29, 0);

    /* $2B1E — zera a tabela de sprites (RAM $CB00 + VRAM $A800) e chama
     * $B43C, que limpa os 64 objetos de RAM $D000. */
    ga_objects_clear(m);
    for (i = 0; i < 0x140; i++)
        ga_write16(m, 0xFFCB00 + i * 2, 0);
    ga_vdp_fill(m, 0x68000002, 0x140, 0);

    /* $2B42 — 0x2000 bytes no plano A (VRAM $C000) */
    ga_vdp_fill(m, 0x40000003, 0x2000, 0);
    /* $2B4C — 0x2000 bytes no plano B (VRAM $E000) */
    ga_vdp_fill(m, 0x60000003, 0x2000, 0);
    /* $2B5A — 0x0E00 bytes na janela (VRAM $B000) */
    ga_vdp_fill(m, 0x70000002, 0x0E00, 0);

    /* $D58-$D60: 16 words zero na VRAM $0000 */
    vdp_fill_words(m, 0x40000000, 16, 0);
}

void ga_vdp_system_init(GaMachine *m) {
    u32 i;

    /* $D0C-$D1A: registradores */
    for (i = 0; i < 17; i++)
        ga_vdp_ctrl(m, k_sys_regs[i]);

    /* $D1E-$D2C: sombra dos 10 primeiros bytes em $C114 */
    for (i = 0; i < 10; i++) {
        u8 b = (u8)(k_sys_regs[i >> 1] >> ((i & 1) ? 0 : 8));
        ga_write8(m, 0xFFC114 + i, b);
    }

    /* $D2E-$D3C: CRAM[$40] = 0 (primeira cor da paleta 2) */
    ga_vdp_ctrl(m, 0xC000);
    ga_vdp_ctrl(m, 0x0040);
    ga_vdp_data(m, 0x0000);

    /* $D40: limpeza de tela */
    ga_vdp_clear_screen(m);
}
