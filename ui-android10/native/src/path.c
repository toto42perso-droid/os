/* path.c -- parseur de pathData SVG + rastériseur vectoriel anti-aliasé + jeu d'icones.
 *
 * Un seul rastériseur pour TOUT : icones Material (.dri) ET glyphes Roboto (.drp).
 *   -> pas de FreeType, pas d'atlas bitmap, nettete optimale a toute densite,
 *      recoloration/redimensionnement gratuit, surcout memoise nul.
 * Regle de remplissage : winding non nul (identique a SVG/Material).
 * Antialiasing : sous-lignes + couverture horizontale analytique exacte.
 */
#include "dr/dr.h"
#include "dr_internal.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <ctype.h>

#define DR_MAX_CONTOURS 96
#define DR_TOL          0.16f          /* tolerance d'applatissement (px)      */

typedef struct {
    int   off;                          /* index du 1er sommet dans pool        */
    int   closed;
    float minx, miny, maxx, maxy;       /* bbox du contour (device)             */
} DrContour;

struct DrPath {
    float      *pool;                   /* paires x,y, coordonnees DEVICE        */
    int         pooln, poolcap;
    DrContour   c[DR_MAX_CONTOURS];
    int         nc;
    /* etat du parse, en unites utilisateur */
    float       ux, uy, usx, usy, ulx, uly;
    int         lastcmd;
    DrRect      bbox;
};

static void add_pt(DrPath *p, float x, float y) {
    if (p->pooln + 2 > p->poolcap) {
        int nc = p->poolcap ? p->poolcap * 2 : 1024;
        float *np = realloc(p->pool, (size_t)nc * sizeof(float));
        if (!np) return;
        p->pool = np; p->poolcap = nc;
    }
    p->pool[p->pooln] = x; p->pool[p->pooln + 1] = y;
    p->pooln += 2;
    DrContour *k = &p->c[p->nc - 1];
    if (x < k->minx) k->minx = x;
    if (x > k->maxx) k->maxx = x;
    if (y < k->miny) k->miny = y;
    if (y > k->maxy) k->maxy = y;
}
static void begin_contour(DrPath *p) {
    if (p->nc) {
        DrContour *k = &p->c[p->nc - 1];
        int n = (p->pooln - k->off) / 2;
        if (n < 3) { p->pooln = k->off; p->nc--; }
    }
    if (p->nc >= DR_MAX_CONTOURS) return;
    DrContour k = { p->pooln, 0, 1e9f, 1e9f, -1e9f, -1e9f };
    p->c[p->nc++] = k;
}
static void end_contour(DrPath *p) {
    if (!p->nc) return;
    DrContour *k = &p->c[p->nc - 1];
    int n = (p->pooln - k->off) / 2;
    if (n < 3) { p->pooln = k->off; p->nc--; return; }
    k->closed = 1;
}
void dr_path_reset(DrPath *p) { if (p) { p->pooln = 0; p->nc = 0; } }
DrPath *dr_path_new(void) { return calloc(1, sizeof(DrPath)); }
void dr_path_free(DrPath *p) { if (p) { free(p->pool); free(p); } }
int  dr_path_count(DrPath *p) { return p ? p->nc : 0; }
void dr_path_bounds(DrPath *p, DrRect *out) { *out = p->bbox; }

/* ------------------------------------------------------------ lexique --- */

static const char *p_skip(const char *s) {
    while (*s && (*s == ' ' || *s == ',' || *s == '\t' || *s == '\n' || *s == '\r')) s++;
    return s;
}
static const char *p_num(const char *s, float *out) {
    char *e;
    s = p_skip(s);          /* separateur SVG : espace et/ou virgule         */
    double v = strtod(s, &e);
    if (e == s) return NULL;
    *out = (float)v;
    return e;
}

/* subdivision adaptive d'une cubique (coordonnees device deja converties) */
static void cubic_to(DrPath *p, float x0, float y0, float x1, float y1,
                     float x2, float y2, float x3, float y3, int depth) {
    float d1x = 3 * x1 - 2 * x0 - x3, d1y = 3 * y1 - 2 * y0 - y3;
    float d2x = 3 * x2 - 2 * x3 - x0, d2y = 3 * y2 - 2 * y3 - y0;
    float tol = DR_TOL * DR_TOL * 16.f / 9.f;
    if ((d1x * d1x + d1y * d1y < tol && d2x * d2x + d2y * d2y < tol) || depth > 14) {
        add_pt(p, x3, y3);
        return;
    }
    float x01 = (x0 + x1) * .5f, y01 = (y0 + y1) * .5f;
    float x12 = (x1 + x2) * .5f, y12 = (y1 + y2) * .5f;
    float x23 = (x2 + x3) * .5f, y23 = (y2 + y3) * .5f;
    float xa = (x01 + x12) * .5f, ya = (y01 + y12) * .5f;
    float xb = (x12 + x23) * .5f, yb = (y12 + y23) * .5f;
    cubic_to(p, x0, y0, x01, y01, xa, ya, (xa + xb) * .5f, (ya + yb) * .5f, depth + 1);
    cubic_to(p, (xa + xb) * .5f, (ya + yb) * .5f, xb, yb, x23, y23, x3, y3, depth + 1);
}

/* arc elliptique SVG -> cubiques. Tout en unites utilisateur ; la conversion
 * device (sc/dx/dy) n'intervient qu'a l'emission. Impl. = algo du spec SVG 1.1
 * (conversion extremites -> centre, puis decoupe en segments <= 90 degres). */
static void arc_to(DrPath *p, float x0, float y0, float rx, float ry, float rot_deg,
                   int laf, int sf, float x1, float y1, float sc, float dx, float dy) {
    #define UX(v) ((v) * sc + dx)
    #define UY(v) ((v) * sc + dy)
    if (rx == 0 || ry == 0) { add_pt(p, UX(x1), UY(y1)); return; }
    rx = fabsf(rx); ry = fabsf(ry);
    const float PI = 3.14159265358979f;
    float phi = rot_deg * PI / 180.f, cp = cosf(phi), sp = sinf(phi);
    float hdx = (x0 - x1) / 2, hdy = (y0 - y1) / 2;
    float t1 = cp * hdx + sp * hdy, t2 = -sp * hdx + cp * hdy;
    float lam = (t1 * t1) / (rx * rx) + (t2 * t2) / (ry * ry);
    if (lam > 1) { rx *= sqrtf(lam); ry *= sqrtf(lam); }
    float rx2 = rx * rx, ry2 = ry * ry;
    float sgn = (laf != sf) ? 1.f : -1.f;
    float num = rx2 * ry2 - rx2 * t2 * t2 - ry2 * t1 * t1;
    float den = rx2 * t2 * t2 + ry2 * t1 * t1;
    float co = sgn * sqrtf((num > 0 ? num : 0) / (den > 0 ? den : 1));
    float cxp =  co * rx * t2 / ry, cyp = co * -ry * t1 / rx;
    float cx = cp * cxp - sp * cyp + (x0 + x1) / 2;
    float cy = sp * cxp + cp * cyp + (y0 + y1) / 2;
    float ux0 = (t1 - cxp) / rx, uy0 = (t2 - cyp) / ry;
    float ux1 = (-t1 - cxp) / rx, uy1 = (-t2 - cyp) / ry;
    float a0 = atan2f(uy0, ux0);
    float ad = atan2f(ux0 * uy1 - uy0 * ux1, ux0 * ux1 + uy0 * uy1);
    if (!sf && ad > 0) ad -= 2 * PI;
    if ( sf && ad < 0) ad += 2 * PI;
    int seg = (int)ceilf(fabsf(ad) / (PI / 2));
    if (seg < 1) seg = 1;
    float delta = ad / seg;
    /* (u,v) sur le cercle unite -> point reel sur l'ellipse tourne */
    #define MAP(u, v, outx, outy) do {                                        \
        float _e0 = (u) * rx, _e1 = (v) * ry;                                  \
        outx = cx + cp * _e0 - sp * _e1;                                       \
        outy = cy + sp * _e0 + cp * _e1;                                       \
    } while (0)
    float ax = x0, ay = y0;
    for (int i = 0; i < seg; i++) {
        float a = a0 + i * delta, b = a + delta;
        float lam43 = 4.f / 3.f * tanf((b - a) / 4.f);
        float c0 = cosf(a), s0 = sinf(a), c1 = cosf(b), s1 = sinf(b);
        float p1u = c0 - lam43 * s0, p1v = s0 + lam43 * c0;
        float p2u = c1 + lam43 * s1, p2v = s1 - lam43 * c1;
        float c1x, c1y, c2x, c2y, ex, ey;
        MAP(p1u, p1v, c1x, c1y);
        MAP(p2u, p2v, c2x, c2y);
        MAP(c1,  s1,  ex,  ey);
        cubic_to(p, UX(ax), UY(ay), UX(c1x), UY(c1y), UX(c2x), UY(c2y), UX(ex), UY(ey), 0);
        ax = ex; ay = ey;
    }
    #undef MAP
    #undef UX
    #undef UY
}

int dr_path_parse(DrPath *p, const char *d, float sc, float dx, float dy) {
    if (!p || !d) return -1;
    dr_path_reset(p);
    #define DX(v) ((v) * sc + dx)
    #define DY(v) ((v) * sc + dy)
    float x = 0, y = 0;
    char cmd = 0;
    int rel = 0;
    while (*d) {
        d = p_skip(d);
        if (!*d) break;
        if (isalpha((unsigned char)*d)) { cmd = *d++; rel = islower((unsigned char)cmd); }
        else if (!cmd) break;
        float a, b, c, e, f, g, rx, ry, ro;
        int la, sf;
        const char *n;
        char cc = (char)toupper((unsigned char)cmd);
        switch (cc) {
        case 'M':
            if (!(n = p_num(d, &a)) || !(n = p_num(n, &b))) return -1;
            d = n;
            x = rel ? x + a : a; y = rel ? y + b : b;
            begin_contour(p);
            add_pt(p, DX(x), DY(y));
            p->ux = p->usx = x; p->uy = p->usy = y;
            cmd = 'L'; rel = 0;
            break;
        case 'L':
            if (!(n = p_num(d, &a)) || !(n = p_num(n, &b))) return -1;
            d = n;
            x = rel ? x + a : a; y = rel ? y + b : b;
            p->ux = x; p->uy = y;
            if (!p->nc) begin_contour(p);
            add_pt(p, DX(x), DY(y));
            break;
        case 'H':
            if (!(n = p_num(d, &a))) return -1;
            d = n; x = rel ? x + a : a; p->ux = x;
            if (!p->nc) begin_contour(p);
            add_pt(p, DX(x), DY(y));
            break;
        case 'V':
            if (!(n = p_num(d, &a))) return -1;
            d = n; y = rel ? y + a : a; p->uy = y;
            if (!p->nc) begin_contour(p);
            add_pt(p, DX(x), DY(y));
            break;
        case 'C':
            if (!(n = p_num(d, &a)) || !(n = p_num(n, &b)) || !(n = p_num(n, &c)) ||
                !(n = p_num(n, &e)) || !(n = p_num(n, &f)) || !(n = p_num(n, &g))) return -1;
            d = n; {
            float ox = p->ux, oy = p->uy;
            float x1 = (rel ? ox : 0) + a, y1 = (rel ? oy : 0) + b;
            float x2 = (rel ? ox : 0) + c, y2 = (rel ? oy : 0) + e;
            float x3 = (rel ? ox : 0) + f, y3 = (rel ? oy : 0) + g;
            if (!p->nc) begin_contour(p);
            cubic_to(p, DX(ox), DY(oy), DX(x1), DY(y1), DX(x2), DY(y2), DX(x3), DY(y3), 0);
            p->ulx = x2; p->uly = y2; x = x3; y = y3; p->ux = x; p->uy = y;
            }
            break;
        case 'S':
            if (!(n = p_num(d, &c)) || !(n = p_num(n, &e)) || !(n = p_num(n, &f)) ||
                !(n = p_num(n, &g))) return -1;
            d = n; {
            float ox = p->ux, oy = p->uy;
            float px = (p->lastcmd == 'C' || p->lastcmd == 'S') ? 2 * ox - p->ulx : ox;
            float py = (p->lastcmd == 'C' || p->lastcmd == 'S') ? 2 * oy - p->uly : oy;
            float x2 = (rel ? ox : 0) + c, y2 = (rel ? oy : 0) + e;
            float x3 = (rel ? ox : 0) + f, y3 = (rel ? oy : 0) + g;
            if (!p->nc) begin_contour(p);
            cubic_to(p, DX(ox), DY(oy), DX(px), DY(py), DX(x2), DY(y2), DX(x3), DY(y3), 0);
            p->ulx = x2; p->uly = y2; x = x3; y = y3; p->ux = x; p->uy = y;
            }
            break;
        case 'Q':
            if (!(n = p_num(d, &c)) || !(n = p_num(n, &e)) || !(n = p_num(n, &f)) ||
                !(n = p_num(n, &g))) return -1;
            d = n; {
            float ox = p->ux, oy = p->uy;
            float qx = (rel ? ox : 0) + c, qy = (rel ? oy : 0) + e;
            float ex = (rel ? ox : 0) + f, ey = (rel ? oy : 0) + g;
            float c1x = ox + 2.f / 3.f * (qx - ox), c1y = oy + 2.f / 3.f * (qy - oy);
            float c2x = ex + 2.f / 3.f * (qx - ex), c2y = ey + 2.f / 3.f * (qy - ey);
            if (!p->nc) begin_contour(p);
            cubic_to(p, DX(ox), DY(oy), DX(c1x), DY(c1y), DX(c2x), DY(c2y), DX(ex), DY(ey), 0);
            p->ulx = qx; p->uly = qy; x = ex; y = ey; p->ux = x; p->uy = y;
            }
            break;
        case 'T':
            if (!(n = p_num(d, &f)) || !(n = p_num(n, &g))) return -1;
            d = n; {
            float ox = p->ux, oy = p->uy;
            float px = (p->lastcmd == 'Q' || p->lastcmd == 'T') ? 2 * ox - p->ulx : ox;
            float py = (p->lastcmd == 'Q' || p->lastcmd == 'T') ? 2 * oy - p->uly : oy;
            float ex = (rel ? ox : 0) + f, ey = (rel ? oy : 0) + g;
            float c1x = ox + 2.f / 3.f * (px - ox), c1y = oy + 2.f / 3.f * (py - oy);
            float c2x = ex + 2.f / 3.f * (px - ex), c2y = ey + 2.f / 3.f * (py - ey);
            if (!p->nc) begin_contour(p);
            cubic_to(p, DX(ox), DY(oy), DX(c1x), DY(c1y), DX(c2x), DY(c2y), DX(ex), DY(ey), 0);
            p->ulx = px; p->uly = py; x = ex; y = ey; p->ux = x; p->uy = y;
            }
            break;
        case 'A':
            if (!(n = p_num(d, &rx)) || !(n = p_num(n, &ry)) || !(n = p_num(n, &ro)) ||
                !(n = p_num(n, &a))  || !(n = p_num(n, &b)) || !(n = p_num(n, &c)) ||
                !(n = p_num(n, &e))) return -1;
            d = n;
            la = (int)a; sf = (int)b;
            {
                float ox = p->ux, oy = p->uy;
                float nx = (rel ? ox : 0) + c, ny = (rel ? oy : 0) + e;
                if (!p->nc) begin_contour(p);
                arc_to(p, ox, oy, rx, ry, ro, la, sf, nx, ny, sc, dx, dy);
                x = nx; y = ny; p->ux = x; p->uy = y;
            }
            break;
        case 'Z':
            end_contour(p);
            x = p->usx; y = p->usy; p->ux = x; p->uy = y;
            break;
        default:
            return -1;
        }
        p->lastcmd = cc;
    }
    end_contour(p);
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
    for (int i = 0; i < p->nc; i++) {
        if (p->c[i].minx < minx) minx = p->c[i].minx;
        if (p->c[i].maxx > maxx) maxx = p->c[i].maxx;
        if (p->c[i].miny < miny) miny = p->c[i].miny;
        if (p->c[i].maxy > maxy) maxy = p->c[i].maxy;
    }
    if (minx > maxx) { minx = miny = maxx = maxy = 0; }
    p->bbox = dr_rect((int)floorf(minx), (int)floorf(miny),
                      (int)ceilf(maxx) - (int)floorf(minx) + 1,
                      (int)ceilf(maxy) - (int)floorf(miny) + 1);
    return p->nc;
}

/* ------------------------------------------------- rastérisation AA --- */

#define DR_MAX_X 512

void dr_path_fill(DrSurface *s, DrPath *p, DrColor col) {
    if (!p->nc || col.a == 0) return;
    DrPixel c = dr_premul(col);
    DrRect box = dr_rect_intersect(p->bbox, s->clip);
    if (dr_rect_empty(box)) return;
    int top = box.y, bot = box.y + box.h;
    int SS = (bot - top) <= 96 ? 4 : 2;       /* sous-lignes par ligne          */
    static float xs[DR_MAX_X];
    static signed char ws[DR_MAX_X];

    /* table d'aretes plate (evite de re-indexer les contours par sous-ligne) */
    int ne = 0, cap = 64;
    float *ed = malloc((size_t)cap * 8 * sizeof(float));
    signed char *dir = malloc((size_t)cap * 8);
    if (!ed || !dir) { free(ed); free(dir); return; }
    for (int k = 0; k < p->nc; k++) {
        DrContour *ct = &p->c[k];
        int n = (ct->off >= p->pooln) ? 0 : (p->pooln - ct->off) / 2;
        const float *pts = p->pool + ct->off;
        if (n < 2) continue;
        int lim = ct->closed ? n : n - 1;
        for (int e = 0; e < lim; e++) {
            int e2 = (e + 1 == n) ? 0 : e + 1;
            float x0 = pts[e * 2], y0 = pts[e * 2 + 1];
            float x1 = pts[e2 * 2], y1 = pts[e2 * 2 + 1];
            if (y0 == y1) continue;
            if ((int)floorf(y0 < y1 ? y0 : y1) >= bot || (int)ceilf(y0 > y1 ? y0 : y1) <= top) continue;
            if (ne + 1 > cap) {
                cap *= 2;
                float *t0 = realloc(ed, (size_t)cap * 8 * sizeof(float));
                signed char *t1 = realloc(dir, (size_t)cap * 8);
                if (!t0 || !t1) { free(ed); free(dir); return; }
                ed = t0; dir = t1;
            }
            ed[ne * 8 + 0] = x0; ed[ne * 8 + 1] = y0;
            ed[ne * 8 + 2] = x1; ed[ne * 8 + 3] = y1;
            ed[ne * 8 + 4] = (x1 - x0) / (y1 - y0);
            dir[ne] = (y1 > y0) ? 1 : -1;              /* sens du franchissement */
            ne++;
        }
    }
    for (int y = top; y < bot; y++) {
        for (int j = 0; j < SS; j++) {
            float sy = (float)y + ((float)j + .5f) / (float)SS;
            int n = 0;
            for (int i = 0; i < ne; i++) {
                float y0 = ed[i * 8 + 1], y1 = ed[i * 8 + 3];
                float lo = y0 < y1 ? y0 : y1, hi = y0 < y1 ? y1 : y0;
                if (sy < lo || sy >= hi) continue;
                if (n >= DR_MAX_X) break;
                xs[n] = ed[i * 8] + ed[i * 8 + 4] * (sy - y0);
                ws[n] = dir[i];
                n++;
            }
            if (n < 2) continue;
            for (int a = 1; a < n; a++) {                /* tri par insertion      */
                float v = xs[a]; signed char w = ws[a];
                int b = a - 1;
                while (b >= 0 && xs[b] > v) { xs[b + 1] = xs[b]; ws[b + 1] = ws[b]; b--; }
                xs[b + 1] = v; ws[b + 1] = w;
            }
            int wind = 0;
            float start = 0;
            for (int a = 0; a < n; a++) {
                if (wind == 0) start = xs[a];
                wind += ws[a];
                if (wind == 0) {
                    float x0 = start, x1 = xs[a];
                    if (x1 - x0 <= 0.f) continue;
                    int ix0 = (int)floorf(x0), ix1 = (int)ceilf(x1);
                    if (ix0 < box.x) ix0 = box.x;
                    if (ix1 > box.x + box.w) ix1 = box.x + box.w;
                    for (int x = ix0; x < ix1; x++) {
                        float cv = dr_span_cov(x0, x1, x) / (float)SS;
                        if (cv > 0.f) dr_put_aa(s, x, y, c, cv);
                    }
                }
            }
        }
    }
    free(ed); free(dir);
    dr_surface_damage(s, box);
}

/* ------------------------------------------------------- jeu d'icones --- */

typedef struct { const char *name; const char *data; } DrIcon;
static DrIcon  *g_icons;
static int      g_nicons;
static char    *g_blob;
static int      g_grid = 24;
static DrPath  *g_scratch;

static int icon_cmp(const void *a, const void *b) {
    const DrIcon *x = a, *y = b;
    return strcmp(x->name, y->name);
}
int dr_icons_load(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)sz + 1);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); fclose(f); return -1; }
    buf[sz] = 0;
    fclose(f);
    int hdr = sscanf(buf, "DRI1 %d %d", &g_nicons, &g_grid);
    if (hdr < 2) { free(buf); return -1; }
    char *nl = strchr(buf, '\n');
    if (!nl) { free(buf); return -1; }
    *nl = 0;
    g_blob = buf;
    g_icons = malloc(sizeof(DrIcon) * (size_t)g_nicons + 16);
    int n = 0;
    char *p = nl + 1;
    while (*p && n < g_nicons + 8) {
        char *eol = strchr(p, '\n');
        if (eol) *eol = 0;
        char *tab = strchr(p, '\t');
        if (!tab) { if (!eol) break; p = eol + 1; continue; }
        *tab = 0;
        g_icons[n].name = p;
        g_icons[n].data = tab + 1;
        n++;
        if (!eol) break;
        p = eol + 1;
    }
    g_nicons = n;
    qsort(g_icons, (size_t)n, sizeof(DrIcon), icon_cmp);
    if (!g_scratch) g_scratch = dr_path_new();
    return n;
}
int dr_icons_count(void) { return g_nicons; }
const char *dr_icons_name(int i) { return (i >= 0 && i < g_nicons) ? g_icons[i].name : ""; }
int dr_icon_index(const char *name) {
    int lo = 0, hi = g_nicons - 1;
    while (lo <= hi) {
        int m = (lo + hi) >> 1;
        int r = strcmp(g_icons[m].name, name);
        if (!r) return m;
        if (r < 0) lo = m + 1; else hi = m - 1;
    }
    return -1;
}
bool dr_icon_draw_idx(DrSurface *s, int idx, DrRect box, DrColor c) {
    if (idx < 0 || idx >= g_nicons || !g_scratch) return false;
    float sc = (float)(box.w < box.h ? box.w : box.h) / (float)g_grid;
    if (sc <= 0) return false;
    float ox = box.x + (box.w - g_grid * sc) / 2.f;
    float oy = box.y + (box.h - g_grid * sc) / 2.f;
    const char *d = g_icons[idx].data;
    int guard = 0;
    while (*d && guard++ < 16) {
        size_t len = strcspn(d, "\x1f");
        char tmp[4096];
        if (len >= sizeof tmp) len = sizeof tmp - 1;
        memcpy(tmp, d, len); tmp[len] = 0;
        dr_path_parse(g_scratch, tmp, sc, ox, oy);
        dr_path_fill(s, g_scratch, c);
        d += len;
        if (*d == '\x1f') d++;
    }
    return true;
}
bool dr_icon_draw_in(DrSurface *s, const char *name, DrRect box, DrColor c) {
    int i = dr_icon_index(name);
    return i >= 0 && dr_icon_draw_idx(s, i, box, c);
}
bool dr_icon_draw(DrSurface *s, const char *name, int cx, int cy, int size, DrColor c) {
    return dr_icon_draw_in(s, name, dr_rect(cx - size / 2, cy - size / 2, size, size), c);
}
