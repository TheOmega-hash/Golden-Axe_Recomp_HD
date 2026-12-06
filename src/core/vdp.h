/* vdp.h — modelo de VDP (YM7101) do Mega Drive: VRAM, CRAM, VSRAM, registradores,
 * planos A/B, janela, sprites e prioridade.
 *
 * Objetivo: dar ao port a mesma semântica de vídeo do hardware, para que o
 * conteúdo montado a partir dos assets extraídos (células chunky → VRAM planar)
 * seja desenhado exatamente como o console desenharia — base da comparação
 * pixel a pixel com o jogo original.
 *
 * Valores observados no Golden Axe (tabela de inicialização em $D64):
 *   R0=$04  R1=$34 (sprites 32x32)  R2=$30 (plano A @ $C000)  R3=$2C (janela @ $B000)
 *   R4=$07  (plano B @ $E000)       R5=$54 (tabela de sprites @ $A800)
 *   R16=$11 (dimensões dos planos)  R13=$2B (tabela de scroll vertical/VSRAM)
 */
#ifndef VDP_H
#define VDP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VDP_VRAM_SIZE   0x10000u      /* 64 KiB                                  */
#define VDP_CRAM_COLORS 64u           /* 4 linhas x 16 cores                     */
#define VDP_VSRAM_WORDS 64u           /* scroll vertical por linha (H40 usa 32)  */
#define VDP_MAX_SPRITES 80u           /* limite por quadro                       */

/* Textura do pacote HD (opcional): substitui um bloco 8x8 (ou a linha `_y`) na
 * hora de desenhar. A chave é (padrão, linha de paleta, flip H/V); o PNG está
 * na orientação de TELA (o dump já aplica o flip) e pode ter qualquer tamanho.
 * A amostra é confinada à célula: com o filtro HD ligado (padrão) e o PNG maior
 * que a célula NA SAÍDA (w > 8*escala), usa box average por cobertura no
 * subpixel (nada vem da célula vizinha; alfa pré-multiplicado); senão é
 * nearest-neighbor (sx = x*w/8, sy = y*h/8). 16x16/32x32/48x48 preenchem a
 * célula sem invadir as vizinhas e tamanhos fora do múltiplo de 8 (ex.: 10x10)
 * também são aceitos. Alfa 0 deixa o pixel original do VDP (transparência para
 * os recortes); alfa != 0 substitui. */
typedef struct VdpHdTex {
    uint32_t key;                 /* pattern | pal<<11 | flip<<13 | row<<15     */
    uint16_t pattern;
    uint8_t  pal;
    uint8_t  flip;                /* bit0 = H, bit1 = V                          */
    uint8_t  row;                 /* 0xFF = bloco inteiro; senão linha 0..7      */
    int      w, h;
    uint32_t *rgba;               /* 0xAARRGGBB                                  */
    int      stride;              /* pixels por linha (0 = w; atlas > w)         */
    uint8_t  owned;               /* 1 = `rgba` é malloc (free no clear); 0 =
                                   * região de um atlas (dono = v->atlas_rgba)   */
    /* Hash do conteúdo do padrão na VRAM quando o PNG foi despejado (nome
     * `..._%08X.png`). 0 = pacote antigo, sem hash: o override vale sempre.
     * Com hash != 0 o override SÓ é aplicado se a VRAM ainda tiver aquele
     * conteúdo — é o que impede o padrão animado (o jogador/inimigo reusa os
     * mesmos números de padrão em quadros diferentes) de desenhar o quadro
     * errado por cima do certo ("duas poses sobrepostas"). */
    uint32_t thash;
    /* Hash das 16 cores da linha de paleta na CRAM (`..._c%08X.png`). 0 =
     * pacote sem CRAM (vale para qualquer paleta; é o formato antigo). Com
     * CRAM != 0 o override só vale quando a linha de paleta é aquela: dois
     * inimigos que compartilham o MESMO padrão e são recoloridos pela CRAM
     * (ex.: o verde $31 e o roxo $32 do Stage 1) ganham PNGs distintos em vez
     * de um sobrescrever o outro. */
    uint32_t cram;
    uint32_t seen_hash;           /* 1º conteúdo visto (pacote sem hash)         */
    uint8_t  ambiguous;           /* conteúdo mudou: desliga o override          */
    uint32_t *filtered;           /* amostras box da escala atual, sob demanda */
    int filtered_scale;
} VdpHdTex;

/* Índice leve de um pacote de atores: guarda apenas a chave e o nome do PNG.
 * Os pixels só são lidos quando o padrão correspondente aparece na SAT. */
typedef struct VdpHdFile {
    uint16_t pattern;
    uint8_t pal, flip, row;
    uint32_t thash, cram;
    char name[96];
} VdpHdFile;

/* Sistema de partículas de fumaça (src/core/ga_smoke.c) — opcional: NULL =
 * render idêntico ao do console (paridade byte a byte). O host chama
 * `ga_smoke_frame` antes do `vdp_render`, que só compõe as camadas. */
struct GaSmoke;

/* Imagem HD inteira de um objeto (ver objhd.h): desenhada por cima do quadro
 * depois da composição, com as células do objeto escondidas (spr_hide). */
#define VDP_MAX_OBJDRAW 64
typedef struct VdpObjDraw {
    const uint32_t *rgba;             /* imagem HD (ARGB)                       */
    int w, h, scale;                  /* tamanho e fator da imagem              */
    int ox, oy;                       /* pixel da imagem no canto da caixa 1x   */
    int box_x, box_y, box_w, box_h;   /* caixa do objeto na TELA (1x, sem xoff) */
    int mirror;                       /* 1 = desenha espelhada                  */
    int first;                        /* 1a entrada da SAT (ordem de frente)    */
    int prio;                         /* bit de prioridade do sprite            */
    uint32_t tint;                    /* != 0: pinta com esta cor (piscar)      */
} VdpObjDraw;

typedef struct Vdp {
    uint16_t reg[24];                 /* registradores 0..19 (janela/plano/tamanho)*/
    uint8_t  vram[VDP_VRAM_SIZE];     /* VRAM (planos, padrões, tabela de sprites)*/
    uint16_t cram[VDP_CRAM_COLORS];   /* cor 9 bits: ----BBB0 GGG0 RRR0         */
    int32_t  vsram[VDP_VSRAM_WORDS];  /* scroll vertical por linha (pixels)      */
    int16_t  hscroll[256];            /* scroll horizontal do plano A por linha   */
    int16_t  hscroll_b[256];          /* scroll horizontal do plano B (2ª palavra)*/

    /* estado/controle */
    uint32_t ctrl_addr;               /* endereço corrente de VRAM/CRAM/VSRAM    */
    int      ctrl_mem;                /* 0=VRAM 1=CRAM 2=VSRAM (bits 15-14 do cmd)*/
    uint32_t dma_src;                 /* fonte da DMA (68k->VDP)                 */
    uint32_t dma_len;
    int      display_enable;          /* r1 bit 7                                */
    int      vblank_flag;             /* status: VBlank                          */
    int      sprite_overflow;         /* status: >20 sprites numa linha (H40)    */
    int      sprite_collision;        /* status: colisão de sprites              */
    double   frame_seconds;           /* período do quadro (1/60 ou 1/50)        */

    /* pacote de texturas HD (opcional; NULL = render idêntico ao de sempre) */
    VdpHdTex *hd;                     /* vetor de texturas carregadas            */
    int       hd_count, hd_cap;
    int       hd_sprites_only;        /* pacote de atores não altera planos      */
    VdpHdFile *hd_lazy;                /* índice de PNGs carregados sob demanda   */
    int       hd_lazy_count, hd_lazy_cap;
    char      hd_lazy_dir[1024];
    int      *hd_hash;                /* tabela hash de índices (8192 slots)     */
    uint32_t  pat_hash[2048];         /* hash do conteúdo de cada padrão (cache) */
    uint8_t   pat_hash_ok[2048];      /* 1 = pat_hash[] válido neste quadro      */
    uint32_t  hd_cram[4];             /* hash da CRAM de cada linha de paleta    */
    uint8_t   hd_cram_ok[4];          /* cache por quadro (vdp_render zera)      */
    uint32_t  hd_resolved_key[1024];  /* chave+1; zero = slot vazio no quadro */
    const VdpHdTex *hd_resolved[1024]; /* inclui buscas sem correspondencia */
    int       hd_sem_hash;            /* 1 = pacote sem hash de conteúdo (aviso) */
    int       hd_used;                /* textura usada no quadro (p/ o dump)     */
    int       hd_dump_on;             /* 1 = coleta as chaves vistas no quadro   */
    uint32_t  hd_seen[2048];          /* chaves coletadas no quadro              */
    int       hd_seen_n;
    int       hd_dump_spr;            /* 1 = dump só das chaves de SPRITE        */
    uint32_t  hd_seen_spr[2048];      /* chaves de sprite (personagens)          */
    int       hd_seen_spr_n;

    /* Pacote-atlas (opcional): UM PNG por cena com as células em grade + um
     * keys.txt (`celula=... x= y= w= h= chave=`). As texturas registradas
     * apontam para dentro deste buffer (não copiam pixels); `atlas_scale` é o
     * fator derivado do PNG vs. a base 1x do keys.txt (ex.: atlas 4x = 4). */
    uint32_t *atlas_rgba;
    int       atlas_w, atlas_h;
    int       atlas_scale;            /* fator derivado (1 = 1:1)                */

    /* fundo em PNG único por cena (opcional; NULL = sem override de fundo).
     * O PNG é amostrado nas MESMAS coordenadas de plano que o render usa para
     * a tabela de nomes (px = x - hscroll, py = y + vsram), com repetição nas
     * bordas; alfa 0 cai no desenho original. `bg_planes`: bit0 = plano A,
     * bit1 = plano B (padrão 2: só o mundo; o HUD do Stage 1 é o plano A).
     * `bg_world_w/h` = tamanho do mundo em px (dado pelo host): quando o PNG é
     * um múltiplo inteiro do mundo (ex.: 4x), a amostra vira `px * bg_scale`
     * — o PNG 4x é reduzido para o mundo SEM esticar e sem perder o alinhamento
     * da câmera (ver docs/MODS-FUNDO.md). 0 = 1:1 (comportamento antigo). */
    uint32_t *bg_rgba;
    int       bg_w, bg_h;
    int       bg_planes;
    int       bg_world_w, bg_world_h;
    int       bg_scale;               /* fator inteiro derivado (1 = 1:1)    */
    int       bg_filter;              /* 1 = box average quando saida < fator */
    int       hd_filter;              /* 1 = box average nos tiles/atlas/sprites
                                       * quando a saida < fator da textura   */
    int       hd_sky_stage1;          /* céu/nuvens HD atrás do Stage 1        */
    uint32_t  hd_sky_tick;            /* avanço determinístico da nuvem        */
    int       out_scale;              /* escala do framebuffer (1 = console)  */

    /* widescreen opcional: largura extra (px) além dos 320 do console; 0 =
     * quadro do console. O quadro de 320 px fica CENTRADO (o mundo e os
     * sprites deslocam de wide_extra/2) e o plano A (HUD) acompanha o mesmo
     * deslocamento, ficando ancorado como no console. */
    int       wide_extra;

    /* Limites do mundo em px (opcional; 0 = desligado): só valem no
     * widescreen. A borda do quadro largo pode cair FORA da tira do mundo
     * (ex.: no início/fim do Stage 1, câmera 0 ou $C228); em vez de mostrar
     * o plano "enrolado" (o mod 512 do plano traria a outra ponta do mapa),
     * a amostra do plano B é grampeada em [0, world_w-1] x [0, world_h-1] —
     * a coluna da borda se repete e o resto do quadro fica idêntico. */
    int       world_w, world_h;
    /* instrumentação opcional (prova de geometria): quando `hd_cell_mask` não é
     * NULL, o render marca com 1 cada célula 8x8 da tela onde um PNG do pacote
     * substituiu pixel. `hd_cell_stride` = células por linha. NULL = sem coleta. */
    uint8_t  *hd_cell_mask;
    int       hd_cell_stride;

    /* fumaça/poeira/neblina (mod): camadas já rasterizadas pelo host via
     * `ga_smoke_frame`; o render só as compõe. NULL ou modo 0 = paridade. */
    struct GaSmoke *smoke;

    /* imagem HD inteira por objeto (objhd.c); objdraw_n = 0 -> render idêntico */
    uint8_t    spr_hide[VDP_MAX_SPRITES];   /* 1 = célula do objeto HD (pula)   */
    VdpObjDraw objdraw[VDP_MAX_OBJDRAW];
    int        objdraw_n;
    /* magia do plano A como imagem inteira (objhd_plane): células escondidas
     * do plano A, por índice da tabela de nomes (cy*nx+cx); pa_hide_on = 0 -> nada */
    uint8_t    pa_hide[8192];
    int        pa_hide_on;
    uint8_t   *tag_hi;                /* por pixel base: plano prio 1 opaco      */
    int8_t    *tag_spr;               /* por pixel base: SAT do sprite visível   */
    int        tag_cap;
    int        objhd_off;             /* 1 = desliga a imagem por objeto (tecla) */
    /* fundo HD só onde o plano B ainda é o mapa da fase (host monta a cada
     * quadro a palavra esperada de cada célula do mundo; a caixa de diálogo e
     * outras escritas diretas na VRAM ficam com o desenho original). NULL = sem
     * checagem. */
    const uint16_t *bg_expect;
    int        bg_expect_w, bg_expect_h;   /* em células 8x8 */
} Vdp;

/* Inicializa com os registradores do boot do Golden Axe (tabela $D64). */
void vdp_init(Vdp *v);
/* Escreve um valor de registrador (r = 0..15, val = byte). */
void vdp_write_reg(Vdp *v, int r, uint8_t val);

/* Portas do VDP: $C00004 (controle) e $C00000 (dados). */
void vdp_write_ctrl(Vdp *v, uint16_t cmd);
void vdp_write_data(Vdp *v, uint16_t val);
/* Escreve uma sequência de bytes em VRAM a partir do endereço `addr`. */
void vdp_write_vram(Vdp *v, uint32_t addr, const uint8_t *src, uint32_t len);

/* Zera toda a VRAM (estado "apagado", como um clear de vídeo). */
void vdp_clear_vram(Vdp *v);

/* Esconde os 80 sprites da tabela (y fora da tela), para que uma tabela não
   preenchida não desenhe lixo. */
void vdp_hide_sprites(Vdp *v);

/* Converte células chunky 4bpp (formato dos streams Nemesis do Golden Axe: 1 nibble
 * por pixel, byte y*4 + x/2, nibble alto = pixel par) para o formato planar da VRAM
 * (4 bytes por linha de 8 pixels: plano 0..3, bit 7 = pixel mais à esquerda). */
void vdp_upload_chunky(Vdp *v, uint32_t vram_addr, const uint8_t *chunky, uint32_t n_cells);

/* Preenche uma linha de CRAM (16 cores) a partir de words 9 bits. */
void vdp_load_palette_line(Vdp *v, int line, const uint16_t *words16);

/* Renderiza um quadro completo (planos A/B + janela + sprites) para `fb`
   (XRGB8888, `w`x`h`, pitch em uint32). Retorna nº de sprites desenhados.
   Com `vdp_set_out_scale(S)` > 1 o framebuffer é `base_w*S` x `base_h*S` e o
   fundo HD e as texturas HD (tiles/atlas/sprites) são amostrados no subpixel
   de saída (box average quando S < fator; ver `vdp_set_hd_filter`). */
int vdp_render(Vdp *v, uint32_t *fb, int w, int h);

/* Conversão de uma cor CRAM 9 bits para XRGB8888. */
uint32_t vdp_cram_rgb(const Vdp *v, uint16_t color_index);

/* ---- pacote de texturas HD (opcional) --------------------------------------
 * O pacote é um diretório com PNGs nomeados pela chave:
 *   p%03X_pal%u_f%u.png        bloco 8x8 (flip: bit0 = H, bit1 = V)
 *   p%03X_pal%u_f%u_y%u.png    só a linha y (8x1; opcional, tem prioridade)
 * Sem pacote, `vdp_render` desenha exatamente como antes. */
void vdp_hd_tex_clear(Vdp *v);                      /* solta o pacote atual  */
int  vdp_hd_tex_load(Vdp *v, const char *dir);      /* lê os PNG do diretório */
/* Igual, mas NÃO solta o pacote atual: acrescenta os PNG por cima (as chaves
 * do mesmo arquivo viram variantes de hash, escolhidas na hora do render). É o
 * que permite combinar o pacote por tile com o atlas da mesma cena — nesse
 * caso o atlas pula as chaves que o por-tile já cobre (por-tile vence). */
int  vdp_hd_tex_load_add(Vdp *v, const char *dir);
/* Acrescenta somente PNGs do diretório cujas chaves estão nos sprites visíveis
 * agora. O índice dos nomes fica em memória; os PNGs continuam sob demanda. */
int  vdp_hd_tex_load_sprites_used(Vdp *v, const char *dir);
void vdp_hd_tex_set_sprites_only(Vdp *v, int on);
int  vdp_hd_tex_count(const Vdp *v);
void vdp_hd_tex_free(Vdp *v);

/* ---- pacote-atlas (opcional) ----------------------------------------------
 * Um PNG único em grade + o keys.txt gerado pelo `tile_atlas`/`--dump-atlas`:
 * cada linha `celula=... x= y= w= h= chave=p...png` vira uma textura virtual
 * que amostra a REGIÃO do atlas (sem cortar em arquivos por tile). O fator é
 * derivado do PNG vs. a base 1x documentada no cabeçalho
 * (`# atlas=WxH base=BWxBH ...`): atlas 4x = cada tile tem 4x o tamanho base.
 * O PNG tem que ser um múltiplo inteiro da base (ex.: 448x432 -> 1792x1728).
 * `_load` solta o pacote atual; `_load_add` acrescenta (chaves já presentes —
 * por tile — vencem). Devolve o nº de células registradas (0 = falhou). */
int  vdp_hd_atlas_load(Vdp *v, const char *png_path, const char *keys_path);
int  vdp_hd_atlas_load_add(Vdp *v, const char *png_path, const char *keys_path);
int  vdp_hd_atlas_scale(const Vdp *v);              /* fator derivado (>= 1) */

/* Monta um atlas + keys.txt a partir dos PNG de chave de `dirs` (o mesmo
 * layout do `tile_atlas`: dedup por conteúdo, padding de 4 px com borda
 * esticada, `scale` = nearest). Usado pelo `--dump-atlas` do host; devolve o
 * nº de tiles únicos (0 = nada encontrado / falha). */
int  vdp_hd_atlas_build(const char *out_png, const char *out_keys, int scale,
                        int cols, int ndirs, const char *const *dirs);

/* Monta o atlas + keys.txt direto das chaves coletadas em `v->hd_seen`
 * (VRAM/CRAM), sem gravar os PNGs 8x8 por tile — é o `--dump-atlas` novo.
 * Grava o PNG 1x, o 4x (se `out_png4x`) e o keys.txt. Se `merge_png`/
 * `merge_keys` existirem, os tiles do atlas anterior entram junto (acumula
 * entre sessões num diretório que só tem os 3 arquivos); a rodada atual vence
 * quando o nome da chave coincide. `pasta` é o texto informativo do keys.txt.
 * Devolve o nº de tiles únicos (0 = nada / falha). */
int  vdp_hd_atlas_build_seen(const Vdp *v, const char *out_png,
                             const char *out_png4x, const char *out_keys,
                             const char *merge_png, const char *merge_keys,
                             const char *pasta);

/* ---- sprite composto (o "sprite inteiro" para editar no Gigapixel) --------
 * Um sprite do Mega Drive é uma entrada da SAT (OAM) com 1..4 x 1..4 células
 * 8x8, paleta, flip e prioridade. Para editar/upscalar o personagem inteiro
 * (em vez de tiles 8x8 picados), o host varre a SAT do quadro com
 * `vdp_sprite_scan`, monta o PNG do sprite com `vdp_sprite_compose` (flip já
 * resolvido, alfa 0 onde transparente) e grava os metadados dos tiles. Na
 * volta, `vdp_sprite_split_tiles` recorta o PNG editado (qualquer fator
 * inteiro k) de volta nos PNGs de chave que o pacote HD consome. */

typedef struct VdpSprite {
    int x, y;              /* canto de TELA (OAM - 128), em px           */
    int w, h;              /* tamanho do sprite em px (8..32)            */
    uint8_t index;         /* índice na SAT (0..79)                      */
    uint8_t hsz, vsz;      /* tamanho em células (1..4)                  */
    uint16_t pattern;      /* padrão base (attr & 0x7FF)                 */
    uint8_t pal;           /* linha de paleta (0..3)                     */
    uint8_t flip;          /* bit0 = H, bit1 = V                         */
    uint8_t prio;          /* bit 15 do atributo                         */
} VdpSprite;

typedef struct VdpSpriteTile {
    int x, y;              /* canto de TELA da célula                    */
    uint16_t pattern;      /* padrão da célula (pós-flip, como o render) */
    uint8_t pal;           /* linha de paleta                            */
    uint8_t flip;          /* flip do SPRITE (a chave do pacote)         */
    uint32_t hash;         /* hash FNV do conteúdo do padrão na VRAM     */
    uint32_t cram;         /* hash das 16 cores da linha de paleta       */
    uint64_t mask;         /* bit (y*8+x) = pixel do PRÓPRIO padrão (1 = opaco).
                            * O sprite_split usa a máscara para não gravar no
                            * tile o pixel de um sprite POSTERIOR que cobre a
                            * célula (senão a mesma chave sai com conteúdos
                            * diferentes e o roundtrip deixa de ser 0 px). */
} VdpSpriteTile;

/* Varre a cadeia de links da SAT e devolve os sprites visíveis na tela
 * (1x = 320x224), na ordem da lista. Devolve o nº (<= max). Não altera o
 * render: é instrumentação de dump. */
int vdp_sprite_scan(const Vdp *v, VdpSprite *out, int max);

/* Monta o sprite composto em RGBA (malloc em *out; libere com free()). Aplica
 * o flip do sprite como o render (o pixel do padrão é lido na posição de
 * tela) e devolve 1 em sucesso. */
int vdp_sprite_compose(const Vdp *v, const VdpSprite *s, uint32_t **out,
                       int *w, int *h);

/* Lista os tiles 8x8 do sprite na ordem de varredura (linha a linha), com o
 * padrão já resolvido pelo flip e o hash do conteúdo na VRAM. Devolve o nº. */
int vdp_sprite_tiles(const Vdp *v, const VdpSprite *s, VdpSpriteTile *out,
                     int max);

/* Componentes conexas dos sprites (rede de segurança do agrupamento do dump):
 * dois sprites entram no mesmo componente quando as caixas se tocam com folga
 * `gap` px. Preenche `comp[i]` (id 0..nc-1) e devolve o nº de componentes.
 * `vdp_sprite_main_component` marca em `keep[i]` (1 = fica) o componente
 * principal — o que contém a âncora (pé do ator; anc_x/anc_y < -16384 ignora)
 * ou, sem âncora, o de maior área (a paleta dominante do grupo desempata) — e
 * devolve o nº de sprites mantidos. É o que descarta ilhas de OUTRO ator que
 * a heurística de proximidade colou na figura. */
int vdp_sprite_components(const VdpSprite *sp, int n, int gap, int *comp);
int vdp_sprite_main_component(const VdpSprite *sp, int n, int gap, int anc_x,
                              int anc_y, uint8_t *keep);

/* Componentes conexas PIXEL a pixel de uma figura já composta (RGBA): dois
 * pixels opacos entram no mesmo componente quando estão a até `gap` px (folga
 * de Chebyshev; gap 0 = 8-conectado). Preenche `label[i]` (id 0..nc-1; -1 nos
 * transparentes) e devolve o nº de componentes. É o corte fino do
 * `--dump-sprites`: as caixas dos sprites podem se tocar com folga sem que os
 * PIXELS se toquem (o caso do salto da Tyris, em que a caixa do corpo encosta
 * na do martelo de outro ator). */
int vdp_sprite_rgba_components(const uint32_t *rgba, int w, int h, int gap,
                               int *label);
/* Marca em `mask` (w*h bytes) só os pixels do componente principal — o que
 * contém a âncora (anc_x/anc_y em coords da figura; valores < -16384 ignoram)
 * ou, sem âncora, o de maior área. Devolve o nº de pixels opacos mantidos.
 * Depois de aplicar a máscara a figura tem exatamente 1 componente (folga
 * `gap`). */
int vdp_sprite_mask_main(const uint32_t *rgba, int w, int h, int gap,
                         int anc_x, int anc_y, uint8_t *mask);

/* ---- pacote por personagem (--hd-char) ------------------------------------
 * O dump organiza as figuras por ator (`ax`/`tyris`/`gilius`, `inimigos`,
 * `hud`) e o host carrega o conjunto do personagem selecionado. Estes
 * helpers são usados pelo host e pelo dump; ficam no core para o
 * `decomp_test` conferir o parse. */
const char *vdp_hd_char_name(int idx);          /* 0..2 -> ax/tyris/gilius */
int  vdp_hd_char_parse(const char *s);          /* "0".."2" / "auto" (-1 = erro) */
/* Subpasta do dump para o campo `personagem` do JSON ("inimXX" -> "inimigos";
 * vazio/NULL -> "hud"). Devolve um literal estável. */
const char *vdp_sprite_actor_folder(const char *personagem);

/* Recorta o sprite editado (`edited` w x h, fator k >= 1) nas células k*8 x
 * k*8 e grava um PNG por chave no diretório `dir` (que precisa existir), no
 * formato do pacote HD: p%03X_pal%u_f%u_%08X.png. Devolve o nº de PNGs. */
int vdp_sprite_split_tiles(const uint32_t *edited, int w, int h, int k,
                           const VdpSpriteTile *tiles, int ntiles,
                           const char *dir);

/* Dump: liga a coleta das chaves vistas no próximo `vdp_render` e grava um PNG
 * por chave + keys.txt no diretório (cria se não existir). Devolve o nº de PNGs. */
void vdp_hd_tex_dump_begin(Vdp *v);
int  vdp_hd_tex_dump_flush(Vdp *v, const char *dir, const char *rom_path);
/* Igual, mas coleta só as chaves de SPRITE (os personagens/atores desenhados
 * na SAT) — é a base do --dump-chars. As chaves acumulam entre quadros. */
void vdp_hd_chars_dump_begin(Vdp *v);
int  vdp_hd_chars_dump_count(const Vdp *v);
/* --dump-magic: despeja também os padrões de PLANO vistos na janela (a arte de
 * tela cheia da magia é desenhada no plano A). Chame DEPOIS do flush dos
 * sprites, com a coleta de chars ligada; o keys.txt é reescrito com o dir todo. */
int  vdp_hd_tex_dump_flush_planes(Vdp *v, const char *dir);

/* ---- fundo em PNG único por cena (opcional) --------------------------------
 * `data/hd_bg/<cena>.png`: um PNG por cena com o fundo inteiro (ex.: a tira do
 * mundo do Stage 1, 1536x224). Os pixels dos planos escolhidos por `bg_planes`
 * (bit0 = A, bit1 = B; padrão B) são amostrados do PNG nas mesmas coordenadas
 * de plano do render — px = x - hscroll, py = y + vsram — com repetição
 * (módulo) nas bordas; alfa 0 deixa o pixel original do VDP (os buracos do
 * céu/backdrop e o HUD/sprite seguem normais). Sem PNG, render idêntico. */
int  vdp_hd_bg_load(Vdp *v, const char *path);   /* lê 1 PNG; 1 = carregou   */
void vdp_hd_bg_clear(Vdp *v);                    /* solta o fundo atual      */
int  vdp_hd_bg_on(const Vdp *v);                 /* 1 = há fundo carregado   */
void vdp_hd_bg_set_planes(Vdp *v, int mask);     /* bit0 = A, bit1 = B       */
void vdp_hd_bg_size(const Vdp *v, int *w, int *h);
/* Tamanho do mundo em px (ex.: 1536x224 no Stage 1). Deriva o fator inteiro
 * do PNG vs. o mundo (min das divisões; 1 = 1:1) para o PNG 4x ser reduzido
 * sem esticar. Chame depois do load e sempre que a cena/world mudar. */
void vdp_hd_bg_set_world(Vdp *v, int w, int h);
int  vdp_hd_bg_scale(const Vdp *v);              /* fator derivado (>= 1)    */
int  vdp_hd_bg_world(const Vdp *v, int *w, int *h);
/* Camada procedural usada somente no céu transparente do fundo HD do Stage 1. */
void vdp_hd_sky_stage1_set(Vdp *v, int on, uint32_t tick);
/* Liga/desliga o filtro do fundo HD (padrão 1). Com o filtro ligado, saída
 * menor que o fator (ex.: PNG 6x em janela 4x) amostra o bloco por box average
 * em vez de pular pixels; saída >= fator continua nearest (1:1/ampliação).
 * Com o filtro desligado é sempre nearest — é o A/B da prova. */
void vdp_set_bg_filter(Vdp *v, int on);
int  vdp_bg_filter(const Vdp *v);
/* Liga/desliga o filtro das TEXTURAS HD (tiles de plano, atlas e sprites;
 * padrão 1). Com o filtro ligado, cada célula cujo PNG é maior que a célula na
 * saída (w > 8*S, ex.: fonte 16x com saída 5x) é amostrada por box average por
 * cobertura no subpixel — o detalhe do remaster não vira blocão. Saída >=
 * fator continua nearest (1:1/ampliação). Com o filtro desligado é sempre
 * nearest (--hd-nearest). Sem pacote HD nada muda (paridade byte a byte). */
void vdp_set_hd_filter(Vdp *v, int on);
int  vdp_hd_filter(const Vdp *v);
/* Escala do framebuffer do render: `vdp_render` escreve `w = base*escala` x
 * `h = altura*escala` pixels e amostra o fundo HD e as texturas HD no subpixel
 * de saída. A escala 1 é o quadro do console (comportamento antigo). */
void vdp_set_out_scale(Vdp *v, int scale);
int  vdp_out_scale(const Vdp *v);

/* Widescreen: largura extra total em px (0 = console). Ímpar arredonda para
 * baixo no deslocamento (extra/2). O valor efetivo no render é este. */
void vdp_set_wide(Vdp *v, int extra);
int  vdp_wide(const Vdp *v);

/* Limites do mundo em px (o host informa; 0/0 = desligado). No widescreen, a
 * amostra do plano B é grampeada nesse retângulo para a área extra não mostrar
 * o plano enrolado fora do mundo (ver `world_w` no struct). */
void vdp_set_world(Vdp *v, int w, int h);
void vdp_world(const Vdp *v, int *w, int *h);

/* Cor de UM pixel de um bloco (x,y = posição de TELA na célula, 0..7; o flip
 * H/V do word é aplicado aqui). Devolve 0xAARRGGBB com alfa 0 no índice 0 —
 * é o que o exportador de fundo usa para montar o PNG da cena. */
uint32_t vdp_tile_pixel_rgba(const Vdp *v, uint16_t pattern, uint8_t pal,
                             uint8_t flip, int x, int y);

/* Endereços derivados dos registradores (úteis para quem monta conteúdo na VRAM). */
uint32_t vdp_plane_a_base(const Vdp *v);
uint32_t vdp_plane_b_base(const Vdp *v);
uint32_t vdp_window_base(const Vdp *v);
uint32_t vdp_sprite_base(const Vdp *v);
void     vdp_plane_size(const Vdp *v, int *nx, int *ny);

#ifdef __cplusplus
}
#endif
#endif /* VDP_H */
