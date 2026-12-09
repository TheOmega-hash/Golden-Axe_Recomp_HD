/* objhd.c — imagem HD inteira por objeto. Ver objhd.h. */
#include "objhd.h"
#include "png.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#define MKDIR(p) mkdir(p, 0755)
#endif

typedef struct ObjImg {
    uint32_t shape, cores;            /* cores = 0: valid for any palette */
    char path[512];
    int tried;                        /* 1 = already tried to load               */
    int meta_done;                    /* 1 = .txt (scale/offset/mask) already read */
    uint32_t *rgba;
    int w, h, scale, ox, oy;
    uint32_t mask;                    /* contorno 1x da pose (.txt, 4o campo)  */
} ObjImg;

#define OH_HASH 16384

struct ObjHd {
    ObjImg *img;
    int n, cap;
    int *tab;                         /* open hash (shape ^ colors) -> index */
    uint64_t *seen;                   /* capture: keys already recorded          */
    int seen_n, seen_cap;
    int hit, miss;
};

/* ------------------------------------------------------------------ */

static uint32_t fnv(uint32_t h, uint32_t v)
{
    h ^= v & 0xFF; h *= 16777619u;
    h ^= (v >> 8) & 0xFF; h *= 16777619u;
    h ^= (v >> 16) & 0xFF; h *= 16777619u;
    h ^= (v >> 24) & 0xFF; h *= 16777619u;
    return h;
}

static int tab_slot(uint32_t shape, uint32_t cores)
{
    return (int)((shape * 2654435761u ^ cores * 40503u) & (OH_HASH - 1));
}

static int find(const ObjHd *o, uint32_t shape, uint32_t cores)
{
    int s = tab_slot(shape, cores);
    for (int k = 0; k < OH_HASH; k++) {
        int i = o->tab[(s + k) & (OH_HASH - 1)];
        if (i < 0) return -1;
        if (o->img[i].shape == shape && o->img[i].cores == cores) return i;
    }
    return -1;
}

static void insert(ObjHd *o, int idx)
{
    int s = tab_slot(o->img[idx].shape, o->img[idx].cores);
    for (int k = 0; k < OH_HASH; k++) {
        int *p = &o->tab[(s + k) & (OH_HASH - 1)];
        if (*p < 0) { *p = idx; return; }
    }
}

ObjHd *objhd_new(void)
{
    ObjHd *o = calloc(1, sizeof *o);
    if (!o) return NULL;
    o->tab = malloc(sizeof(int) * OH_HASH);
    if (!o->tab) { free(o); return NULL; }
    for (int i = 0; i < OH_HASH; i++) o->tab[i] = -1;
    return o;
}

void objhd_free(ObjHd *o)
{
    if (!o) return;
    for (int i = 0; i < o->n; i++) free(o->img[i].rgba);
    free(o->img); free(o->tab); free(o->seen);
    free(o);
}

int objhd_count(const ObjHd *o) { return o ? o->n : 0; }

void objhd_stats(const ObjHd *o, int *hit, int *miss)
{
    if (hit) *hit = o ? o->hit : 0;
    if (miss) *miss = o ? o->miss : 0;
}

static int is_hex(const char *s, int n)
{
    for (int i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            return 0;
    }
    return 1;
}

static void scan(ObjHd *o, const char *dir, int depth)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    if (!d) return;
    while ((e = readdir(d))) {
        const char *nm = e->d_name;
        size_t L = strlen(nm);
        char path[512];
        if (nm[0] == '.' || nm[0] == '_') continue;     /* _work, _ref etc.  */
        snprintf(path, sizeof path, "%s/%s", dir, nm);
        if (L > 4 && !strcmp(nm + L - 4, ".png")) {
            uint32_t shape = 0, cores = 0;
            if (L == 12 && is_hex(nm, 8)) {
                shape = (uint32_t)strtoul(nm, NULL, 16);
            } else if (L == 21 && nm[8] == '_' && is_hex(nm, 8) && is_hex(nm + 9, 8)) {
                char a[9], b[9];
                memcpy(a, nm, 8); a[8] = 0; memcpy(b, nm + 9, 8); b[8] = 0;
                shape = (uint32_t)strtoul(a, NULL, 16);
                cores = (uint32_t)strtoul(b, NULL, 16);
            } else continue;
            if (find(o, shape, cores) >= 0) continue;
            if (o->n == o->cap) {
                int nc = o->cap ? o->cap * 2 : 256;
                ObjImg *ni = realloc(o->img, sizeof(ObjImg) * (size_t)nc);
                if (!ni) break;
                o->img = ni; o->cap = nc;
            }
            memset(&o->img[o->n], 0, sizeof(ObjImg));
            o->img[o->n].shape = shape;
            o->img[o->n].cores = cores;
            snprintf(o->img[o->n].path, sizeof o->img[o->n].path, "%s", path);
            insert(o, o->n);
            o->n++;
        } else if (depth < 4 && !strchr(nm, '.')) {
            scan(o, path, depth + 1);
        }
    }
    closedir(d);
}

int objhd_load_dir(ObjHd *o, const char *dir)
{
    if (!o || !dir) return 0;
    scan(o, dir, 0);
    return o->n;
}

/* loads the image and .txt (scale ox oy). `boxw` serves as default. */
/* Only the .txt of the pose (scale, offset and 1x outline): the blink silhouette search
 * compares outlines of every pose and must not decode every PNG of the pack for that
 * (the first white blink used to load ~500 MB in one frame). */
static void meta(ObjHd *o, int i)
{
    ObjImg *im = &o->img[i];
    char txt[512];
    FILE *f;
    if (im->meta_done) return;
    im->meta_done = 1;
    im->scale = 0; im->ox = im->oy = 0; im->mask = 0;
    snprintf(txt, sizeof txt, "%s", im->path);
    strcpy(txt + strlen(txt) - 4, ".txt");
    if ((f = fopen(txt, "r"))) {
        if (fscanf(f, "%d %d %d", &im->scale, &im->ox, &im->oy) != 3)
            im->scale = 0;
        else if (fscanf(f, "%x", &im->mask) != 1)
            im->mask = 0;
        fclose(f);
    }
}

static ObjImg *get(ObjHd *o, int i, int boxw)
{
    ObjImg *im = &o->img[i];
    if (!im->tried) {
        im->tried = 1;
        meta(o, i);
        if (!ga_png_read_rgba(im->path, &im->rgba, &im->w, &im->h))
            im->rgba = NULL;
        if (im->scale <= 0 && im->rgba && boxw > 0)
            im->scale = im->w / boxw > 0 ? im->w / boxw : 1;
    }
    return im->rgba ? im : NULL;
}

/* Images needed for the first time in this frame: collected during a pass and decoded
 * together on all cores (a magic brings several new images in the same frame and
 * decoding them one by one caused a 30-40 ms hitch). Then the pass runs again with the
 * same result as before. Different indices write different entries: thread-safe. */
#define OBJ_PEND 64
typedef struct { int n; int idx[OBJ_PEND]; int boxw[OBJ_PEND]; } Pend;

static int pend_add(const ObjHd *o, Pend *p, int i, int boxw)
{
    if (i < 0 || o->img[i].tried) return 0;
    for (int k = 0; k < p->n; k++) if (p->idx[k] == i) return 1;
    if (p->n >= OBJ_PEND) return 0;             /* full: load now, in the pass */
    p->idx[p->n] = i; p->boxw[p->n] = boxw; p->n++;
    return 1;
}

static void pend_decode(ObjHd *o, Pend *p)
{
#ifdef _OPENMP
#pragma omp parallel for schedule(dynamic, 1) if(p->n > 1)
#endif
    for (int k = 0; k < p->n; k++)
        get(o, p->idx[k], p->boxw[k]);
    p->n = 0;
}

/* ------------------------------------------------------------------ */
/* 1x composition of the object (indices) from the SAT in VRAM           */

typedef struct Comp {
    int x0, y0, w, h;                 /* box on SCREEN (1x, without xoff)         */
    uint8_t *pix;                     /* (pal<<4 | cor), 0 = transparente     */
    uint32_t shape, shape_flip, cores;
    uint32_t mask, mask_flip;         /* outline (only opaque/transparent)     */
    uint32_t tint;                    /* average color (for the blink silhouette) */
    int prio;
} Comp;

static uint16_t rw(const Vdp *v, uint32_t a)
{
    a &= 0xFFFF;
    return (uint16_t)((v->vram[a] << 8) | v->vram[(a + 1) & 0xFFFF]);
}

/* SCREEN position of the cell from the object origin: the X/Y of the SAT has 9 bits and
 * wraps around near the edge (cell off-screen to the left becomes x ~ 380);
 * the cell displacement relative to the origin fits in -256..255. */
static int rel9(int raw, int org) { return org + ((((raw - 128) - org) + 256) & 511) - 256; }

static int compose(const Vdp *v, int first, int count, int ox, int oy, Comp *c)
{
    const uint32_t st = vdp_sprite_base(v);
    int x0 = 100000, y0 = 100000, x1 = -100000, y1 = -100000;
    int k;
    memset(c, 0, sizeof *c);
    if (count <= 0 || count > 32 || first < 0 || first + count > (int)VDP_MAX_SPRITES) {
        if (getenv("GA_OBJ_LOG") && count > 32)
            printf("[obj] descartado: %d celulas\n", count);
        return 0;
    }
    for (k = 0; k < count; k++) {
        uint32_t e = st + (uint32_t)(first + k) * 8u;
        int sy = rel9(rw(v, e) & 0x1FF, oy);
        uint16_t w1 = rw(v, e + 2);
        int sx = rel9(rw(v, e + 6) & 0x1FF, ox);
        int W = (((w1 >> 10) & 3) + 1) * 8, H = (((w1 >> 8) & 3) + 1) * 8;
        if (sx < x0) x0 = sx;
        if (sy < y0) y0 = sy;
        if (sx + W > x1) x1 = sx + W;
        if (sy + H > y1) y1 = sy + H;
    }
    c->x0 = x0; c->y0 = y0; c->w = x1 - x0; c->h = y1 - y0;
    if (c->w <= 0 || c->h <= 0 || c->w > 200 || c->h > 200) {   /* invalid trail */
        if (getenv("GA_OBJ_LOG"))
            printf("[obj] descartado: celulas %d caixa %dx%d\n", count, c->w, c->h);
        return 0;
    }
    c->pix = calloc((size_t)c->w * (size_t)c->h, 1);
    if (!c->pix) return 0;
    /* from last to first: the smaller index (front) overwrites */
    for (k = count - 1; k >= 0; k--) {
        uint32_t e = st + (uint32_t)(first + k) * 8u;
        int sy = rel9(rw(v, e) & 0x1FF, oy);
        uint16_t w1 = rw(v, e + 2);
        uint16_t attr = rw(v, e + 4);
        int sx = rel9(rw(v, e + 6) & 0x1FF, ox);
        int hsz = ((w1 >> 10) & 3) + 1, vsz = ((w1 >> 8) & 3) + 1;
        int W = hsz * 8, H = vsz * 8, pal = (attr >> 13) & 3;
        if (k == 0) c->prio = (attr >> 15) & 1;
        for (int ly = 0; ly < H; ly++)
            for (int lx = 0; lx < W; lx++) {
                int px = (attr & 0x0800) ? W - 1 - lx : lx;
                int py = (attr & 0x1000) ? H - 1 - ly : ly;
                uint16_t pat = (uint16_t)(((attr & 0x7FF) + (px >> 3) * vsz + (py >> 3)) & 0x7FF);
                uint32_t pa = ((uint32_t)pat << 5) + (uint32_t)(py & 7) * 4u;
                uint8_t b = v->vram[(pa + (uint32_t)((px & 7) >> 1)) & 0xFFFF];
                int idx = ((px & 7) & 1) ? (b & 0x0F) : (b >> 4);
                if (idx)
                    c->pix[(size_t)(sy - y0 + ly) * (size_t)c->w + (size_t)(sx - x0 + lx)] =
                        (uint8_t)((pal << 4) | idx);
            }
    }
    /* chaves */
    {
        uint32_t h = 2166136261u, hf = 2166136261u, hc = 2166136261u;
        uint32_t mk = 2166136261u, mkf = 2166136261u;
        unsigned sr = 0, sg = 0, sb = 0, cnt = 0;
        int used[4] = {0, 0, 0, 0};
        h = fnv(h, (uint32_t)c->w); h = fnv(h, (uint32_t)c->h);
        hf = fnv(hf, (uint32_t)c->w); hf = fnv(hf, (uint32_t)c->h);
        mk = fnv(mk, (uint32_t)c->w); mk = fnv(mk, (uint32_t)c->h);
        mkf = fnv(mkf, (uint32_t)c->w); mkf = fnv(mkf, (uint32_t)c->h);
        for (int y = 0; y < c->h; y++)
            for (int x = 0; x < c->w; x++) {
                uint8_t p = c->pix[(size_t)y * c->w + x];
                uint8_t q = c->pix[(size_t)y * c->w + (c->w - 1 - x)];
                h = fnv(h, p & 0x0F);
                hf = fnv(hf, q & 0x0F);
                mk = fnv(mk, p ? 1u : 0u);
                mkf = fnv(mkf, q ? 1u : 0u);
                if (p) {
                    uint32_t col = vdp_cram_rgb(v, p);
                    used[p >> 4] = 1;
                    sr += (col >> 16) & 0xFF; sg += (col >> 8) & 0xFF; sb += col & 0xFF; cnt++;
                }
            }
        for (int l = 0; l < 4; l++)
            if (used[l])
                for (int i = 1; i < 16; i++)
                    hc = fnv(hc, vdp_cram_rgb(v, (uint16_t)(l * 16 + i)) & 0xFFFFFF);
        c->shape = h; c->shape_flip = hf; c->cores = hc;
        c->mask = mk; c->mask_flip = mkf;
        c->tint = cnt ? (0xFF000000u | ((sr / cnt) << 16) | ((sg / cnt) << 8) | (sb / cnt)) : 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */

int objhd_frame(ObjHd *o, Vdp *v, const ObjHdInfo *info, int n)
{
    Pend pend;
    pend.n = 0;
    memset(v->spr_hide, 0, sizeof v->spr_hide);
    v->objdraw_n = 0;
    if (!o) return 0;
    o->hit = o->miss = 0;
    if (!o->n) return 0;
    for (int i = 0; i < n && v->objdraw_n < VDP_MAX_OBJDRAW; i++) {
        Comp c;
        int idx, mirror = 0;
        uint32_t flash = 0;
        ObjImg *im;
        if (!info[i].count) continue;
        if (!compose(v, info[i].first, info[i].count, info[i].org_x, info[i].org_y, &c)) continue;
        idx = find(o, c.shape, c.cores);
        if (idx < 0) idx = find(o, c.shape, 0);
        if (idx < 0) { idx = find(o, c.shape_flip, c.cores); mirror = 1; }
        if (idx < 0) { idx = find(o, c.shape_flip, 0); mirror = 1; }
        if (idx < 0) {          /* same pose with another palette (magic flash, variant) */
            for (int j = 0; j < o->n && idx < 0; j++)
                if (o->img[j].shape == c.shape) { idx = j; mirror = 0; }
                else if (o->img[j].shape == c.shape_flip) { idx = j; mirror = 1; }
            if (idx >= 0) {
                unsigned r = (c.tint >> 16) & 0xFF, g = (c.tint >> 8) & 0xFF, b = c.tint & 0xFF;
                if (r > 2 * g && r > 2 * b) flash = 0x01000000u | (c.tint & 0xFFFFFFu);
            }
        }
        if (pend_add(o, &pend, idx, c.w)) { free(c.pix); continue; }   /* decoded below */
        im = idx >= 0 ? get(o, idx, c.w) : NULL;
        if (!im && c.tint && ((c.tint >> 16) & 0xFF) + ((c.tint >> 8) & 0xFF) + (c.tint & 0xFF) > 600) {
            /* bright blink silhouette: same pose by the outline, painted */
            for (int j = 0; j < o->n && !im; j++) {
                meta(o, j);
                if (o->img[j].mask && o->img[j].mask == c.mask) { im = get(o, j, c.w); mirror = 0; }
                else if (o->img[j].mask && o->img[j].mask == c.mask_flip) { im = get(o, j, c.w); mirror = 1; }
            }
            if (im) flash = c.tint;
        }
        if (!im) {
            static int log = -1;
            if (log < 0) log = getenv("GA_OBJ_LOG") ? 1 : 0;
            if (log && info[i].group < 3)
                printf("[obj] sem imagem: grupo %u forma %08X (espelho %08X) %dx%d\n",
                       info[i].group, c.shape, c.shape_flip, c.w, c.h);
            o->miss++; free(c.pix); continue;
        }
        o->hit++;
        {
            VdpObjDraw *d = &v->objdraw[v->objdraw_n++];
            d->rgba = im->rgba; d->w = im->w; d->h = im->h;
            d->scale = im->scale; d->ox = im->ox; d->oy = im->oy;
            d->box_x = c.x0; d->box_y = c.y0; d->box_w = c.w; d->box_h = c.h;
            d->mirror = mirror; d->first = info[i].first; d->prio = c.prio;
            d->tint = flash;
        }
        for (int k = 0; k < info[i].count; k++)
            v->spr_hide[info[i].first + k] = 1;
        free(c.pix);
    }
    if (pend.n) {                               /* new images: decode together, redo */
        pend_decode(o, &pend);
        return objhd_frame(o, v, info, n);
    }
    return v->objdraw_n;
}

static const char *group_name(uint8_t g, uint8_t type, char *buf)
{
    static const char *nm[3] = {"ax", "tyris", "gilius"};
    if (g < 3) return nm[g];
    sprintf(buf, "t%02X", type & 0x7F);
    return buf;
}

int objhd_dump(ObjHd *o, const Vdp *v, const ObjHdInfo *info, int n,
               const char *dir, const char *scene, uint32_t frame_no)
{
    int novos = 0;
    MKDIR(dir);
    for (int i = 0; i < n; i++) {
        Comp c;
        int at = -1;
        uint32_t luz = 0;
        if (!info[i].count) continue;
        if (!compose(v, info[i].first, info[i].count, info[i].org_x, info[i].org_y, &c)) continue;
        /* one image per shape (the fade/flash of palette uses the same); the mirrored
         * shape counts as the same pose. Rewrites if it became more
         * clear (the 1st appearance usually happens on the fade-in). */
        {
            uint32_t opac = 0;
            for (int p = 0; p < c.w * c.h; p++)
                if (c.pix[p]) {
                    uint32_t q = vdp_cram_rgb(v, c.pix[p]);
                    luz += ((q >> 16) & 0xFF) + ((q >> 8) & 0xFF) + (q & 0xFF);
                    opac++;
                }
            if (opac && luz > 660u * opac)
                luz = 1;          /* white blink: only stays if there is no normal version */
        }
        for (int s = 0; s < o->seen_n; s++)
            if ((uint32_t)o->seen[s] == c.shape || (uint32_t)o->seen[s] == c.shape_flip) {
                at = s; break;
            }
        if (at >= 0 && (uint32_t)(o->seen[at] >> 32) >= luz) { free(c.pix); continue; }
        {
            char gb[8], sub[600], path[700];
            uint32_t *rgba;
            uint32_t nome = c.shape;
            int espelhado = 0;
            FILE *f;
            if (at < 0) {
                if (o->seen_n == o->seen_cap) {
                    int nc = o->seen_cap ? o->seen_cap * 2 : 1024;
                    uint64_t *ns = realloc(o->seen, sizeof(uint64_t) * (size_t)nc);
                    if (!ns) { free(c.pix); return novos; }
                    o->seen = ns; o->seen_cap = nc;
                }
                at = o->seen_n++;
                novos++;
            } else if ((uint32_t)o->seen[at] != c.shape) {
                nome = (uint32_t)o->seen[at];     /* mesma pose, espelhada */
                espelhado = 1;
            }
            o->seen[at] = ((uint64_t)luz << 32) | nome;
            snprintf(sub, sizeof sub, "%s/%s", dir, group_name(info[i].group, info[i].type, gb));
            MKDIR(sub);
            rgba = calloc((size_t)c.w * c.h, 4);
            if (rgba) {
                for (int y = 0; y < c.h; y++)
                    for (int x = 0; x < c.w; x++) {
                        int sx = espelhado ? c.w - 1 - x : x;
                        uint8_t p = c.pix[(size_t)y * c.w + sx];
                        if (p) rgba[(size_t)y * c.w + x] = vdp_cram_rgb(v, p);
                    }
                snprintf(path, sizeof path, "%s/%08X.png", sub, nome);
                ga_png_write_rgba(path, rgba, c.w, c.h);
                free(rgba);
            }
            snprintf(path, sizeof path, "%s/%08X.json", sub, nome);
            if ((f = fopen(path, "w"))) {
                int ox = info[i].org_x - c.x0;
                if (espelhado) ox = c.w - 1 - ox;
                fprintf(f, "{\"forma\":\"%08X\",\"espelho\":\"%08X\",\"cores\":\"%08X\","
                           "\"tipo\":%u,\"grupo\":%u,\"quadro_rom\":\"%06X\",\"w\":%d,\"h\":%d,"
                           "\"celulas\":%u,\"orig_x\":%d,\"orig_y\":%d,\"luz\":%u,"
                           "\"cena\":\"%s\",\"visto_em\":%u}\n",
                        nome, espelhado ? c.shape : c.shape_flip, c.cores,
                        info[i].type, info[i].group, info[i].frame & 0xFFFFFF,
                        c.w, c.h, info[i].count, ox, info[i].org_y - c.y0, luz,
                        scene ? scene : "", frame_no);
                fclose(f);
            }
        }
        free(c.pix);
    }
    return novos;
}

/* ------------------------------------------------------------------ */
/* Plane A Magic as whole image (tools/pahd_comp.py = same key).
 * Filled cells (non-empty default) on SCREEN lines 3..24, connected in 8
 * neighbors, form a component; shape = FNV of [dx | dy<<8 | flip<<16 |
 * pal<<20, hash of the default] in order (dy, dx). With image in the pack,
 * cells disappear from Plane A (pa_hide) and the image is drawn by objdraw_pass. */
static uint32_t pat_hash(const Vdp *v, unsigned pat)
{
    uint32_t a = (pat & 0x7FFu) << 5, h = 2166136261u;
    for (int i = 0; i < 32; i++) { h ^= v->vram[(a + (uint32_t)i) & 0xFFFF]; h *= 16777619u; }
    return h ? h : 1u;
}

int objhd_plane(ObjHd *o, Vdp *v)
{
    enum { PW = 128, PH = 64, R0 = 3, R1 = 25 };      /* linhas 3..24 do PLANO (= captura) */
    static uint16_t ent[PH][PW];
    static int16_t comp[PH][PW];
    static int stk[PW * PH][2];
    static int16_t extm[PH][PW];                   /* edge cells (lines 0-2/25+) connected */
    int nx, ny, vs, vr0, n = 0, RT;
    uint32_t base;
    if (v->pa_hide_on) { memset(v->pa_hide, 0, sizeof v->pa_hide); v->pa_hide_on = 0; }
    Pend pend;
    int objdraw0 = v->objdraw_n;               /* to redo the pass after decoding */
    pend.n = 0;
    if (!o || !o->n || v->objdraw_n >= VDP_MAX_OBJDRAW) return 0;
    vdp_plane_size(v, &nx, &ny);
    if (nx <= 0 || ny < R1 || nx > PW || ny > PH || nx * ny > 8192) return 0;
    if (v->reg[11] & 4) return 0;                       /* rolagem vertical por coluna */
    vs = (int)v->vsram[0];
    base = vdp_plane_a_base(v);
    RT = ny < 28 ? ny : 28;
    /* Two search windows. Row r of the arrays below is plane row (vr0 + r) % ny.
     * Window 0 (vr0 = 0): plane rows 3..24, the window every image of the pack was captured
     * with - keeps all the magic that already matched.
     * Window 1 (vr0 = first plane row on SCREEN), only when the plane is scrolled vertically:
     * window 0 then looks at rows above the screen and cuts the magic in another place
     * (stage 1, vsram 128: Gilius' lightning level 4 never matched). It only looks at cells
     * that window 0 did not replace. GA_PA_JANELA=0/1 forces a single window (tests). */
    int vt = (((vs % (ny * 8)) + ny * 8) % (ny * 8)) >> 3;
    for (int janela = 0; janela < 2; janela++) {
    {
        static int forca = -2;
        if (forca == -2) { const char *s = getenv("GA_PA_JANELA"); forca = s ? atoi(s) : -1; }
        if (forca >= 0 && janela != forca) continue;
        if (janela == 1 && !vt) break;
        vr0 = janela ? vt : 0;
    }
    for (int cy = 0; cy < RT; cy++)
        for (int cx = 0; cx < nx; cx++) {
            uint16_t e = rw(v, base + (uint32_t)(((vr0 + cy) % ny) * nx + cx) * 2u);
            int vazio = 1;
            if (v->pa_hide_on && v->pa_hide[(((vr0 + cy) % ny) * nx + cx) & 8191])
                e = 0;                          /* already replaced by window 0 */
            if (e & 0x7FF) {
                const uint8_t *p = &v->vram[((uint32_t)(e & 0x7FF) << 5) & 0xFFFF];
                for (int i = 0; i < 32; i++) if (p[i]) { vazio = 0; break; }
            }
            ent[cy][cx] = vazio ? 0 : e;
            comp[cy][cx] = -1;
            extm[cy][cx] = -1;
        }
    for (int sy = R0; sy < R1; sy++)
        for (int sx = 0; sx < nx; sx++) {
            int sp = 0, k = 0, x0 = sx, y0 = sy, x1 = sx, y1 = sy, hi = 0, idx, px, py, hs;
            uint32_t h = 2166136261u;
            ObjImg *im;
            if (!ent[sy][sx] || comp[sy][sx] >= 0) continue;
            comp[sy][sx] = (int16_t)n;
            stk[sp][0] = sx; stk[sp][1] = sy; sp++;
            while (sp) {
                int x, y;
                sp--; x = stk[sp][0]; y = stk[sp][1];
                k++;
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int qx = x + dx, qy = y + dy;
                        if (qx < 0 || qx >= nx || qy < R0 || qy >= R1) continue;
                        if (!ent[qy][qx] || comp[qy][qx] >= 0) continue;
                        comp[qy][qx] = (int16_t)n;
                        stk[sp][0] = qx; stk[sp][1] = qy; sp++;
                    }
            }
            n++;
            if (k < 4 || y1 == y0) continue;
            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++) {
                    uint16_t e;
                    if (comp[y][x] != n - 1) continue;
                    e = ent[y][x];
                    h = fnv(h, (uint32_t)(x - x0) | ((uint32_t)(y - y0) << 8) |
                               ((uint32_t)((e >> 11) & 3) << 16) | ((uint32_t)((e >> 13) & 3) << 20));
                    h = fnv(h, pat_hash(v, e & 0x7FF));
                    hi += (e >> 15) & 1;
                }
            /* extension: cells in the border lines (0..2 and 25+) connected to the component
             * (dragon head, etc.) disappear and enter the image; the key does not change */
            int ex0 = x0, ey0 = y0, ex1 = x1, ey1 = y1;
            for (int pass = 0; pass < 2; pass++) {
                int r0 = pass ? R1 : R0 - 1, r1 = pass ? RT : -1, dr = pass ? 1 : -1;
                for (int r = r0; r != r1; r += dr) {
                    int mudou = 1;
                    while (mudou) {
                        mudou = 0;
                        for (int x = x0 - 1; x <= x1 + 1; x++) {     /* only in the width of the explosion */
                            if (x < 0 || x >= nx || !ent[r][x] || extm[r][x] >= 0) continue;
                            {   /* all-black cell = HUD fill, not magic */
                                int preto = 1;
                                for (int yy = 0; yy < 8 && preto; yy++)
                                    for (int xx = 0; xx < 8; xx++) {
                                        uint32_t q = vdp_tile_pixel_rgba(v, ent[r][x] & 0x7FF, (ent[r][x] >> 13) & 3, (ent[r][x] >> 11) & 3, xx, yy);
                                        if ((q >> 24) && (((q >> 16) & 255) > 24 || ((q >> 8) & 255) > 24 || (q & 255) > 24)) { preto = 0; break; }
                                    }
                                if (preto) continue;
                            }
                            for (int dy = -1; dy <= 1 && extm[r][x] < 0; dy++)
                                for (int dx = -1; dx <= 1; dx++) {
                                    int qx = x + dx, qy = r + dy;
                                    if (qx < 0 || qx >= nx || qy < 0 || qy >= RT || (dx == 0 && dy == 0)) continue;
                                    if (comp[qy][qx] == n - 1 || extm[qy][qx] == n - 1) { extm[r][x] = (int16_t)(n - 1); mudou = 1; break; }
                                }
                            if (extm[r][x] == n - 1) {
                                if (x < ex0) ex0 = x;
                                if (x > ex1) ex1 = x;
                                if (r < ey0) ey0 = r;
                                if (r > ey1) ey1 = r;
                            }
                        }
                    }
                }
            }
            idx = find(o, h, 0);
            if (pend_add(o, &pend, idx, (x1 - x0 + 1) * 8)) continue;   /* decoded below */
            im = idx >= 0 ? get(o, idx, (x1 - x0 + 1) * 8) : NULL;
            /* position on SCREEN: plane A moves with scrolling (render: plane = screen - hs, screen + vs) */
            py = (vr0 + y0) * 8 - vs;
            py = ((py % (ny * 8)) + ny * 8) % (ny * 8);
            if (py >= 224) py -= ny * 8;
            {
                int ly = py + (y1 - y0 + 1) * 4;               /* linha do meio do componente */
                if (ly < 0) ly = 0;
                if (ly > 223) ly = 223;
                {   /* horizontal scrolling mode (R11): 0 = entire screen uses input 0 */
                    int hm = v->reg[11] & 3;
                    hs = v->hscroll[hm == 0 ? 0 : hm == 1 ? (ly & 7) : hm == 2 ? (ly & ~7) : ly];
                }
            }
            px = x0 * 8 + hs;
            px = ((px % (nx * 8)) + nx * 8) % (nx * 8);
            if (px >= 320) px -= nx * 8;
            {
                static int log = -1;
                if (log < 0) log = getenv("GA_PA_LOG") ? 1 : 0;
                if (log) printf("[pa] forma %08X %dx%d células %d tela %d,%d %s\n", h, x1 - x0 + 1,
                                y1 - y0 + 1, k, px, py, im ? "HD" : "sem imagem");
            }
            if (vr0 == vt && getenv("GA_PA_SAVE")   /* capture: only the window that is the screen */ &&
                (!im || (getenv("GA_PA_SAVE_EXT") && (ex0 != x0 || ey0 != y0 || ex1 != x1 || ey1 != y1)))) {   /* capture: form without image -> <dir>/<form>.png (1x) */
                static uint32_t vistas[2048];
                static int nvis;
                int ja = 0;
                for (int q = 0; q < nvis; q++) if (vistas[q] == h) { ja = 1; break; }
                if (!ja && nvis < 2048) {
                    int bw = (ex1 - ex0 + 1) * 8, bh = (ey1 - ey0 + 1) * 8;
                    uint32_t *px1 = calloc((size_t)bw * bh, 4);
                    char nome[600];
                    vistas[nvis++] = h;
                    if (px1) {
                        for (int y = ey0; y <= ey1; y++)
                            for (int x = ex0; x <= ex1; x++) {
                                uint16_t e = ent[y][x];
                                if (comp[y][x] != n - 1 && extm[y][x] != n - 1) continue;
                                for (int yy = 0; yy < 8; yy++)
                                    for (int xx = 0; xx < 8; xx++)
                                        px1[((y - ey0) * 8 + yy) * bw + (x - ex0) * 8 + xx] =
                                            vdp_tile_pixel_rgba(v, e & 0x7FF, (e >> 13) & 3, (e >> 11) & 3, xx, yy);
                            }
                        snprintf(nome, sizeof nome, "%s/%08X.png", getenv("GA_PA_SAVE"), h);
                        ga_png_write_rgba(nome, px1, bw, bh);
                        free(px1);
                        if (ex0 != x0 || ey0 != y0 || ex1 != x1 || ey1 != y1) {
                            FILE *fb;
                            snprintf(nome, sizeof nome, "%s/%08X.box", getenv("GA_PA_SAVE"), h);
                            if ((fb = fopen(nome, "w"))) { fprintf(fb, "%d %d\n", x0 - ex0, y0 - ey0); fclose(fb); }
                        }
                    }
                }
            }
            if (!im || v->objdraw_n >= VDP_MAX_OBJDRAW) continue;
            {
                VdpObjDraw *d = &v->objdraw[v->objdraw_n++];
                d->rgba = im->rgba; d->w = im->w; d->h = im->h;
                d->scale = im->scale; d->ox = im->ox; d->oy = im->oy;
                d->box_x = px; d->box_y = py;
                d->box_w = (x1 - x0 + 1) * 8; d->box_h = (y1 - y0 + 1) * 8;
                d->mirror = 0; d->tint = 0;
                d->prio = hi * 2 >= k;
                d->first = d->prio ? -1 : 127;     /* prio 1: in front of sprites */
            }
            for (int y = ey0; y <= ey1; y++)
                for (int x = ex0; x <= ex1; x++)
                    if (comp[y][x] == n - 1 || extm[y][x] == n - 1) {
                        v->pa_hide[(((vr0 + y) % ny) * nx + x) & 8191] = 1;
                        v->pa_hide_on = 1;
                    }
        }
    }
    if (pend.n) {                               /* new images: decode together, redo */
        pend_decode(o, &pend);
        v->objdraw_n = objdraw0;
        return objhd_plane(o, v);
    }
    return n;
}
