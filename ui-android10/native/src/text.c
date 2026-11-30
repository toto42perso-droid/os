/* text.c -- rendu de texte vectoriel Roboto + cache de glyphes.
 *
 * Les tracés viennent de roboto.drp (genere par scripts/gen-font.py a partir de
 * Roboto[wdth,wght].ttf). Chaque glyphe est rastérise une seule fois par taille
 * dans une vignette de couverture 8 bits, puis déposee (blit masque) : le coup
 * par frame est celui d'un memcpy alpha, pas d'un hinting FreeType.
 *
 * Poids : Regular / Medium / Bold. "Bold" est obtenu par emboldissement
 * (decalage de 1/20 em) quand le style bold n'est pas fourni, ce qui couvre
 * les titres Material sans asset supplementaire.
 */
#include "dr/dr.h"
#include "dr_internal.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

typedef struct { uint32_t cp; int adv; const char *d; } SrcGlyph;
typedef struct {
    int   upem;
    float asc, desc, gap, cap, xh;      /* en unites em                        */
    SrcGlyph *g;
    int   n;
    int   cap_;
} DrFontStyle;

static DrFontStyle g_f[DR_NSTYLES];
static int g_ready, g_loaded;
static char *g_blob;
static size_t g_blobsz;

/* ------------------------------------------------------------ cache --- */

typedef struct GlyphTile {
    uint32_t cp;
    short px, style, w, h, xoff, yoff, adv;
    uint8_t *cov;
    struct GlyphTile *next;
} GlyphTile;

#define GC_BUCKETS 1536
static GlyphTile *g_cache[GC_BUCKETS];
static GlyphTile *g_pool;
static int g_pool_n, g_pool_cap;
static DrSurface *g_tile;               /* surface de rastérisation temporaire */
static DrPath    *g_tp;
static uint8_t   *g_tilecov;

int dr_font_ready(void) { return g_ready; }
/* nombre de glyphes charges pour un style (style < 0 : total) -- verification
 * d'installation et outils de diagnostic (drshot --exit-info).             */
int dr_font_glyphs(int style) {
    if (style < 0) { int t = 0; for (int i = 0; i < DR_NSTYLES; i++) t += g_f[i].n; return t; }
    return style < DR_NSTYLES ? g_f[style].n : 0;
}

static unsigned ghash(uint32_t cp, int px, int st) {
    unsigned h = cp * 2654435761u ^ (unsigned)px * 40503u ^ (unsigned)st * 2246822519u;
    return h % GC_BUCKETS;
}
static GlyphTile *gget(uint32_t cp, int px, int st) {
    for (GlyphTile *t = g_cache[ghash(cp, px, st)]; t; t = t->next)
        if (t->cp == cp && t->px == px && t->style == st) return t;
    return NULL;
}
static GlyphTile *gput(uint32_t cp, int px, int st) {
    if (g_pool_n >= g_pool_cap) {                       /* recyclage complet   */
        for (int i = 0; i < GC_BUCKETS; i++) g_cache[i] = NULL;
        for (int i = 0; i < g_pool_cap; i++) free(g_pool[i].cov);
        g_pool_n = 0;
    }
    GlyphTile *t = &g_pool[g_pool_n++];
    memset(t, 0, sizeof *t);
    t->cp = cp; t->px = px; t->style = (short)st;
    unsigned b = ghash(cp, px, st);
    t->next = g_cache[b]; g_cache[b] = t;
    return t;
}

/* recherche binaire du glyphe source */
static SrcGlyph *ffind(DrFontStyle *f, uint32_t cp) {
    int lo = 0, hi = f->n - 1;
    while (lo <= hi) {
        int m = (lo + hi) >> 1;
        if (f->g[m].cp == cp) return &f->g[m];
        if (f->g[m].cp < cp) lo = m + 1; else hi = m - 1;
    }
    return NULL;
}
static SrcGlyph *gfind(uint32_t cp, int style) {
    SrcGlyph *s = ffind(&g_f[style], cp);
    if (!s) s = ffind(&g_f[style == DR_BOLD ? DR_BOLD : DR_REG], cp);
    if (!s && style != DR_REG) s = ffind(&g_f[DR_REG], cp);
    return s;
}

int dr_font_load(const char *path) {
    if (g_loaded) return g_ready;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)sz + 1);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); fclose(f); return -1; }
    buf[sz] = 0;
    fclose(f);
    g_blob = buf; g_blobsz = (size_t)sz;
    int upem = 1000;
    if (sscanf(buf, "DRP1 %d", &upem) != 1) return -1;
    g_loaded = 1;
    char *nl = strchr(buf, '\n');
    if (!nl) return -1;
    *nl = 0;
    int cur = -1;
    int nstyle = 0;
    for (char *p = nl + 1; *p;) {
        char *eol = strchr(p, '\n');
        if (eol) *eol = 0;
        if (p[0] == 'F' && p[1] == ' ') {
            char nm[32];
            if (sscanf(p + 2, "%31s %d %f %f %f %f %f", nm, &g_f[nstyle].upem,
                       &g_f[nstyle].asc, &g_f[nstyle].desc, &g_f[nstyle].gap,
                       &g_f[nstyle].cap, &g_f[nstyle].xh) >= 3) {
                if (!strcmp(nm, "Regular")) cur = DR_REG;
                else if (!strcmp(nm, "Medium")) cur = DR_MED;
                else if (!strcmp(nm, "Bold")) cur = DR_BOLD;
                else cur = nstyle;
                if (cur >= 0 && cur < DR_NSTYLES) {
                    g_f[cur].upem = g_f[cur].upem ? g_f[cur].upem : upem;
                    nstyle = cur + 1;
                }
            }
        } else if (p[0] == 'G' && p[1] == ' ' && cur >= 0 && cur < DR_NSTYLES) {
            unsigned cp; int adv; char *d;
            if (sscanf(p + 2, "%X %d", &cp, &adv) == 2) {
                d = strchr(p + 2, ' ');
                d = d ? strchr(d + 1, ' ') : NULL;
                if (d) {
                    DrFontStyle *fs = &g_f[cur];
                    if (fs->n >= fs->cap_) {
                        int nc = fs->cap_ ? fs->cap_ * 2 : 256;
                        SrcGlyph *ng = realloc(fs->g, sizeof(SrcGlyph) * (size_t)nc);
                        if (!ng) break;
                        fs->g = ng; fs->cap_ = nc;
                    }
                    fs->g[fs->n].cp = cp;
                    fs->g[fs->n].adv = adv;
                    fs->g[fs->n].d = d + 1;
                    fs->n++;
                }
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    if (getenv("DROID_FONT_DEBUG")) {
        for (int st = 0; st < DR_NSTYLES; st++)
            fprintf(stderr, "[font] style %d : n=%d upem=%d asc=%g\n", st, g_f[st].n, g_f[st].upem, (double)g_f[st].asc);
    }
    /* les glyphes sont deja tries par cp croissant (generator) : on verifie */
    for (int st = 0; st < DR_NSTYLES; st++) {
        DrFontStyle *fs = &g_f[st];
        for (int i = 1; i < fs->n; i++) {              /* insertion si besoin   */
            SrcGlyph v = fs->g[i];
            int j = i - 1;
            while (j >= 0 && fs->g[j].cp > v.cp) { fs->g[j + 1] = fs->g[j]; j--; }
            fs->g[j + 1] = v;
        }
        if (fs->n) {
            /* dedup: garder la 1re occurrence */
            int w = 1;
            for (int i = 1; i < fs->n; i++) if (fs->g[i].cp != fs->g[w - 1].cp) fs->g[w++] = fs->g[i];
            fs->n = w;
        }
        if (!fs->asc) fs->asc = 0.75f;
        if (!fs->desc) fs->desc = -0.25f;
        if (fs->upem <= 0) fs->upem = 1000;
        /* normalise en em (le fichier est deja en unites UPEM) */
    }
    g_pool_cap = 4096;
    g_pool = calloc((size_t)g_pool_cap, sizeof(GlyphTile));
    g_tile = dr_surface_new(1, 1);
    g_tp = dr_path_new();
    g_ready = (g_f[DR_REG].n > 32);
    return g_ready;
}

/* ------------------------------------------------------------ metriques */

static float fscale(int px, int st) { return (float)px / (float)g_f[st].upem; }
float dr_font_ascent(int px, DrStyle st)     { return  g_f[st].asc * fscale(px, st); }
float dr_font_descent(int px, DrStyle st)    { return -g_f[st].desc * fscale(px, st); }
float dr_font_capheight(int px, DrStyle st)  { return (g_f[st].cap ? g_f[st].cap : 700) * fscale(px, st); }
float dr_font_lineheight(int px, DrStyle st) { return (g_f[st].asc - g_f[st].desc + g_f[st].gap) * fscale(px, st); }

static int embolden(int st) { return st; }

int dr_utf8_next(const char *s, int *len) {
    unsigned char c = (unsigned char)s[0];
    if (!c) { *len = 0; return 0; }
    if (c < 0x80)  { *len = 1; return c; }
    if (c < 0xC0)  { *len = 1; return 0xFFFD; }
    if (c < 0xE0)  { if ((s[1] & 0xC0) != 0x80) { *len = 1; return 0xFFFD; }
                     *len = 2; return ((c & 0x1F) << 6) | (s[1] & 0x3F); }
    if (c < 0xF0)  { if ((s[1] & 0xC0) != 0x80 || (s[2] & 0xC0) != 0x80) { *len = 1; return 0xFFFD; }
                     *len = 3; return ((c & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F); }
    if (c < 0xF8)  { *len = 4;
                     return ((c & 0x07) << 18) | ((s[1] & 0x3F) << 12) | ((s[2] & 0x3F) << 6) | (s[3] & 0x3F); }
    *len = 1; return 0xFFFD;
}

static float glyph_adv(uint32_t cp, int px, int st) {
    SrcGlyph *s = gfind(cp, embolden(st));
    return (s ? (float)s->adv : 560.f) * fscale(px, st);
}

float dr_text_width(const char *utf8, int px, DrStyle st, float tracking) {
    if (!g_ready) return (float)strlen(utf8) * px * 0.5f;
    float w = 0;
    int len;
    for (const char *p = utf8; *p;) {
        uint32_t cp = (uint32_t)dr_utf8_next(p, &len);
        p += len;
        if (cp == '\t') { w += 4 * glyph_adv(' ', px, st); continue; }
        w += glyph_adv(cp, px, st) + tracking;
    }
    return w;
}

/* ------------------------------------------------- rastérisation glyphe --- */

static GlyphTile *rasterize(uint32_t cp, int px, int st) {
    SrcGlyph *s = gfind(cp, st);
    if (!s) return NULL;
    GlyphTile *t = gput(cp, px, st);
    float sc = fscale(px, st);
    float asc = g_f[st].asc * sc, desc = -g_f[st].desc * sc;
    int w = (int)ceilf(s->adv * sc) + 3;
    int h = (int)ceilf(asc + desc) + 3;
    if (w < 3) w = 3;
    if (h < 3) h = 3;
    if (w * h > 4096 * 4) { t->w = t->h = 0; return t; }
    int ox = 1, oy = (int)ceilf(asc) + 1;            /* origine = coin haut-gauche */
    DrSurface *tmp = g_tile;
    if (tmp->w < w || tmp->h < h) {
        dr_surface_free(tmp);
        tmp = dr_surface_new(w > tmp->w ? w : w * 3 / 2, h > tmp->h ? h : h * 3 / 2);
        g_tile = tmp;
        free(g_tilecov);
        g_tilecov = malloc((size_t)tmp->w * tmp->h);
    }
    if (!g_tilecov) { t->w = t->h = 0; return t; }
    dr_surface_clear(tmp, 0);
    DrRect oldclip = tmp->clip;
    tmp->clip = dr_rect(0, 0, w, h);
    dr_path_reset(g_tp);
    /* letranger : coordonnees en haut-a-gauche = (ox, oy) + (cp.x*sc, cp.y*sc) */
    dr_path_parse(g_tp, s->d, sc, ox - 0.f, oy + 0.f);
    /* le .drp est deja en coordonnees ecran (y vers le bas, baseline = 0) */
    dr_path_fill(tmp, g_tp, (DrColor){ 255, 255, 255, 255 });
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            g_tilecov[(size_t)y * w + x] = (uint8_t)((tmp->px[(size_t)y * tmp->stride + x] >> 24) & 255);
    tmp->clip = oldclip;
    t->w = (short)w; t->h = (short)h; t->xoff = (short)ox; t->yoff = (short)oy;
    t->adv = (short)(s->adv * sc + 0.5f);
    t->cov = malloc((size_t)w * h);
    if (t->cov) memcpy(t->cov, g_tilecov, (size_t)w * h);
    return t;
}

/* Depose le texte. `y` = baseline. Retourne la largeur consommee. */
static float draw_run(DrSurface *s, int x, int y_base, const char *utf8, int px, DrStyle st,
                      DrColor col, float tracking, int maxw, int *outw) {
    int cx = x;
    float wtot = 0;
    int len;
    float sc = fscale(px, st);
    float emb = (st == DR_BOLD) ? 0.030f * px : 0.f;   /* emboldissement       */
    for (const char *p = utf8; *p;) {
        uint32_t cp = (uint32_t)dr_utf8_next(p, &len);
        p += len;
        if (cp == '\n' || cp == '\t') continue;
        if (maxw && wtot + glyph_adv(cp, px, st) > maxw) break;
        GlyphTile *t = g_ready ? gget(cp, px, st) : NULL;
        if (g_ready) {
            if (!t) t = rasterize(cp, px, st);
            if (t && t->cov && t->w > 0) {
                int gx = cx - t->xoff, gy = y_base - t->yoff;
                DrRect vis = dr_rect_intersect(dr_rect(gx, gy, t->w, t->h), s->clip);
                if (!dr_rect_empty(vis)) {
                    for (int yy = vis.y - gy; yy < vis.y - gy + vis.h; yy++) {
                        const uint8_t *mrow = t->cov + (size_t)yy * t->w + (vis.x - gx);
                        DrPixel *dst = s->px + (size_t)(gy + yy) * s->stride + vis.x;
                        int n = vis.w;
                        for (int i = 0; i < n; i++) {
                            uint32_t a = mrow[i];
                            if (!a) continue;
                            dst[i] = dr_bl(dr_scale_pm(dr_premul(col), a / 255.f), dst[i]);
                            if (emb > 0 && i + 1 < n && mrow[i] < 200) {
                                uint32_t a2 = (a + mrow[i + 1]) / 2;
                                if (a2 > a) dst[i + 1] = dr_bl(dr_scale_pm(dr_premul(col), a2 / 255.f), dst[i + 1]);
                            }
                        }
                    }
                }
            }
        } else {
            dr_blend_px(s, dr_rect(cx, y_base - (int)(-g_f[st].asc * sc), (int)(glyph_adv(cp, px, st)), 1), dr_premul(col));
        }
        float adv = glyph_adv(cp, px, st);
        cx += (int)(adv + tracking + 0.5f);
        wtot += adv + tracking;
    }
    if (outw) *outw = cx - x;
    (void)sc;
    return wtot;
}

void dr_text_draw(DrSurface *s, int x, int y_baseline, const char *utf8,
                  int px, DrStyle st, DrColor c, float tracking) {
    draw_run(s, x, y_baseline, utf8, px, st, c, tracking, 0, NULL);
}

/* ------------------------------------------------------------ mise en page */
/* Decoupage glouton mot a mot. Remplit `lines` (segments [off,len) dans txt),
 * renvoie le nombre de lignes emises et pose *overflow si maxlines est depasse. */
#define DR_MAX_LINES 24
typedef struct { int off, len; float w; } DrLine;

static int wrap_text(const char *txt, int px, DrStyle st, int maxw, int maxlines,
                     DrLine *lines, int *overflow) {
    int n = 0, i = 0;
    if (overflow) *overflow = 0;
    while (txt[i]) {
        if (maxlines && n >= maxlines) { if (overflow) *overflow = 1; break; }
        int start = i, w = 0, brk = -1, brkw = 0;
        while (txt[i] && txt[i] != '\n') {
            /* longueur du mot courant */
            int ws = i;
            while (txt[i] && txt[i] != ' ' && txt[i] != '\n') {
                int l; dr_utf8_next(txt + i, &l); i += l ? l : 1;
            }
            float ww = 0;
            for (int k = ws; k < i; k++) {
                int l; uint32_t cp = (uint32_t)dr_utf8_next(txt + k, &l);
                if (!l) break;
                ww += glyph_adv(cp, px, st);
                k += l - 1;
            }
            float spw = (w && ws > start && txt[ws - 1] == ' ') ? glyph_adv(' ', px, st) : 0.f;
            if (maxw > 0 && w > 0 && w + spw + ww > maxw) {
                if (brk > 0) { i = brk; w = brkw; }            /* couper au blanc */
                /* sinon (mot plus large que la ligne) on le garde tel quel */
                break;
            }
            w += (int)(spw + ww + 0.5f);
            while (txt[i] == ' ') i++;        /* consomme les blancs : sans ce
                                               * pas la boucle ne avancerait pas */
            if (txt[i] && txt[i] != '\n') { brk = i; brkw = w; }
        }
        if (w <= 0) w = 1;
        lines[n].off = start; lines[n].len = i - start; lines[n].w = (float)w;
        /* retire les blancs de fin */
        while (lines[n].len > 0 && txt[start + lines[n].len - 1] == ' ') lines[n].len--;
        n++;
        if (txt[i] == '\n') i++;
        else if (!txt[i]) break;
        else if (brk > 0 && brk <= i) i = brk;
    }
    return n;
}

void dr_text_draw_clipped(DrSurface *s, DrRect box, const char *utf8, int px, DrStyle st,
                          DrColor c, DrAlign al, float line_mult, int maxlines, bool ellipsize) {
    if (px <= 0) px = 28;
    DrLine lines[DR_MAX_LINES + 1];
    int overflow = 0;
    int n = wrap_text(utf8, px, st, box.w, maxlines > 0 ? maxlines + 1 : 0, lines, &overflow);
    if (n > DR_MAX_LINES) n = DR_MAX_LINES;
    if (maxlines > 0 && n > maxlines) {
        n = maxlines;
        if (ellipsize) lines[n - 1].len -= 1;              /* place pour le '...' */
    }
    float lh = (float)(int)(px * (line_mult > 1.f ? line_mult : 1.35f) + .5f);
    float asc = dr_font_ascent(px, st);
    float cap = dr_font_capheight(px, st);
    float blockh = lh * n;
    float pad = (box.h - blockh) / 2.f;
    if (pad < 0) pad = 0;
    float y = box.y + pad + asc;
    if (n == 1) y = box.y + (box.h + cap) / 2.f;            /* centrage optique */
    static const char ELL[] = "\342\200\246";               /* ...             */
    for (int i = 0; i < n; i++) {
        char buf[768];
        int len = lines[i].len;
        if (len > (int)sizeof buf - 8) len = (int)sizeof buf - 8;
        memcpy(buf, utf8 + lines[i].off, (size_t)len);
        buf[len] = 0;
        int draw = len;
        while (draw > 0 && (buf[draw - 1] == ' ' || buf[draw - 1] == '\r')) buf[--draw] = 0;
        if (i == n - 1 && ellipsize && overflow) {
            /* rogne jusqu'a ce que la ligne + ellipse rentre */
            while (draw > 1 && dr_text_width(buf, px, st, 0) + 12 > box.w) buf[--draw] = 0;
            strncat(buf, ELL, sizeof buf - strlen(buf) - 1);
        }
        float tw = dr_text_width(buf, px, st, 0);
        int x = box.x;
        if (al == DR_ALIGN_CENTER) x = box.x + (int)((box.w - tw) / 2 + .5f);
        else if (al == DR_ALIGN_RIGHT) x = box.x + (int)(box.w - tw + .5f);
        dr_text_draw(s, x, (int)(y + .5f), buf, px, st, c, 0);
        y += lh;
    }
}

void dr_text_center(DrSurface *s, DrRect box, const char *utf8, int px, DrStyle st, DrColor c, float tracking) {
    float tw = dr_text_width(utf8, px, st, tracking);
    int x = box.x + (int)((box.w - tw) / 2 + 0.5f);
    float cap = dr_font_capheight(px, st);
    int yb = box.y + (int)((box.h + cap) / 2 + 0.5f);
    dr_text_draw(s, x, yb, utf8, px, st, c, tracking);
}
