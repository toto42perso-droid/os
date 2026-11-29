/* web.c -- "Navigateur" hors-ligne : liseuse du corpus documente dans
 * /usr/share/droid/docs (rendering markdown-lite fait maison, liens internes
 * suivis, recherche plein texte, clavier virtuel AZERTY).
 *
 * Aucun reseau n'est cablé dans cette image : le champ d'adresse sert a
 * chercher dans le corpus local, et l'app le dit au lieu de simuler le web.
 */
#include "appkit.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <ctype.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <math.h>

#define MAXDOC 32
#define MAXLINE 1400
#define MAXCHAR 176

typedef struct { char path[320], name[96], title[96]; long size; } Doc;
typedef struct { int x, y, w, kind, link; char lt[48]; char txt[MAXCHAR]; } LLine;

enum { ST_BODY, ST_H1, ST_H2, ST_H3, ST_BUL, ST_CODE, ST_QUOTE, ST_RULE, ST_RESULT };

typedef struct {
    Doc   d[MAXDOC]; int nd;
    int   cur, stack[12], nst;
    int   mode;                    /* 0 index/recherche, 1 lecture           */
    char  q[96];
    int   kb, kb_page, shift;
    LLine *ln; int nln, content_h;
    DrScroller sc;
    DrRect  kb_key[40]; int nkb;
    DrRect  kb_bar, kb_ret, kb_shift, kb_del, kb_page_r, kb_dismiss;
    DrRect  hit[MAXLINE];
    char    kb_ch[40];
    int     press_y;
    DrRect  kb_sp[6];
    int     dirty, found[MAXDOC], nfound;
    char    msg[128]; float msg_t;
    float   rscale;                /* barre de lecture : 0.85 .. 1.45         */
    int     night;                 /* -1 suit le theme, 0 papier, 1 nuit      */
    int     rbar;                  /* barre de lecture visible                 */
    DrRect  rd[3];
} Web;

/* Echelle appliquee a toutes les tailles de ligne : c'est le seul point de
 * passage, ainsi la mise en page et les zones tactiles restent d'accord.   */
static float g_rscale = 1.f;

static const char *docs_root(void) {
    const char *e = getenv("DROID_DOCS");
    if (e && *e) return e;
    if (access("/usr/share/droid/docs", R_OK) == 0) return "/usr/share/droid/docs";
    return "./docs";
}
static void web_scan(Web *w) {
    w->nd = 0;
    DIR *dir = opendir(docs_root());
    if (!dir) return;
    struct dirent *e;
    while ((e = readdir(dir)) && w->nd < MAXDOC) {
        size_t L = strlen(e->d_name);
        if (L < 4 || strcmp(e->d_name + L - 3, ".md")) continue;
        Doc *d = &w->d[w->nd];
        snprintf(d->path, sizeof d->path, "%s/%s", docs_root(), e->d_name);
        snprintf(d->name, sizeof d->name, "%s", e->d_name);
        struct stat sb;
        d->size = stat(d->path, &sb) == 0 ? sb.st_size : 0;
        snprintf(d->title, sizeof d->title, "%s", e->d_name);
        FILE *f = fopen(d->path, "r");
        if (f) {
            char ln[256];
            while (fgets(ln, sizeof ln, f)) {
                if (ln[0] == '#') { sscanf(ln, "# %95[^\n]", d->title); break; }
            }
            fclose(f);
        }
        w->nd++;
    }
    closedir(dir);
    /* ordre alphabetique stable, index.html / README en tete               */
    for (int i = 1; i < w->nd; i++)
        for (int j = i; j > 0 && strcasecmp(w->d[j].name, w->d[j - 1].name) < 0; j--) {
            Doc t = w->d[j]; w->d[j] = w->d[j - 1]; w->d[j - 1] = t;
        }
    w->dirty = 1;
}
static void add_line(Web *w, int *y, int x, int kind, const char *txt, int len, int link, const char *lt, int wmax) {
    if (w->nln >= MAXLINE) return;
    LLine *L = &w->ln[w->nln];
    int n = len > MAXCHAR - 1 ? MAXCHAR - 1 : len;
    L->kind = kind; L->x = x; L->link = link; L->w = wmax;
    L->lt[0] = 0;
    if (lt) snprintf(L->lt, sizeof L->lt, "%s", lt);
    memcpy(L->txt, txt, (size_t)n); L->txt[n] = 0;
    if (kind == ST_RULE) L->txt[0] = 0;
    L->y = *y;
    *y += kind == ST_H1 ? (int)(34 * dr_theme()->density) : (kind == ST_CODE ? (int)(17 * dr_theme()->density) : (int)(21 * dr_theme()->density));
    w->nln++;
}
static int line_px(int kind) {
    const DrTheme *th = dr_theme();
    float dp = th->density * g_rscale;
    switch (kind) {
    case ST_H1: return (int)(26 * dp);
    case ST_H2: return (int)(20 * dp);
    case ST_H3: return (int)(17 * dp);
    case ST_CODE: return (int)(14 * dp);
    default: return (int)(15 * dp);
    }
}
static DrStyle line_style(int kind) { return kind == ST_H1 || kind == ST_H2 ? DR_MED : (kind == ST_H3 ? DR_MED : DR_REG); }
static void web_layout(Web *w, DrRect body) {
    g_rscale = w->rscale > 0.f ? w->rscale : 1.f;
    if (!w->ln) w->ln = calloc(MAXLINE, sizeof *w->ln);
    w->nln = 0; w->content_h = 0;
    int wmax = body.w - (int)(32 * dr_theme()->density);
    int y = (int)(14 * dr_theme()->density);
    if (w->mode == 0) {
        char hdr[160];
        snprintf(hdr, sizeof hdr, "%s", w->q[0] ? w->q : "Documentation embarquee");
        add_line(w, &y, 0, ST_H1, hdr, (int)strlen(hdr), -1, NULL, wmax);
        snprintf(hdr, sizeof hdr, "%s · %d page%s", docs_root(), w->nd, w->nd > 1 ? "s" : "");
        add_line(w, &y, 0, ST_BODY, hdr, (int)strlen(hdr), -1, NULL, wmax);
        y += (int)(10 * dr_theme()->density);
        w->nfound = 0;
        for (int i = 0; i < w->nd; i++) {
            const char *sub = NULL;
            char sbuf[128];
            int hit = 1;
            if (w->q[0]) {
                hit = 0;
                if (strstr(w->d[i].title, w->q) || strcasestr(w->d[i].name, w->q)) hit = 1;
                else {
                    FILE *f = fopen(w->d[i].path, "r");
                    if (f) {
                        char ln[512];
                        while (fgets(ln, sizeof ln, f)) if (strcasestr(ln, w->q)) { hit = 1; break; }
                        fclose(f);
                    }
                }
                if (!hit) continue;
                snprintf(sbuf, sizeof sbuf, "contient « %s »", w->q);
                sub = sbuf;
            }
            w->found[w->nfound++] = i;
            char t[200];
            snprintf(t, sizeof t, "%s%s%s", w->d[i].title, sub ? "  ·  " : "", sub ? sub : "");
            add_line(w, &y, 0, ST_RESULT, t, (int)strlen(t), 1 + i, NULL, wmax);
            char m[96];
            snprintf(m, sizeof m, "%s · %.1f Ko", w->d[i].name, w->d[i].size / 1024.0);
            add_line(w, &y, 0, ST_BODY, m, (int)strlen(m), 0, NULL, wmax);
            y += (int)(8 * dr_theme()->density);
        }
        if (!w->nfound) {
            char m[160];
            snprintf(m, sizeof m, "Aucun resultat pour « %s » dans %s", w->q, docs_root());
            add_line(w, &y, 0, ST_BODY, m, (int)strlen(m), -1, NULL, wmax);
        }
        w->content_h = y;
        return;
    }
    if (w->cur < 0) { w->content_h = y; return; }
    FILE *f = fopen(w->d[w->cur].path, "r");
    if (!f) {
        char m[160];
        snprintf(m, sizeof m, "Lecture impossible : %s", w->d[w->cur].path);
        add_line(w, &y, 0, ST_BODY, m, (int)strlen(m), -1, NULL, wmax);
        w->content_h = y;
        return;
    }
    char raw[1024];
    int in_code = 0;
    while (fgets(raw, sizeof raw, f)) {
        int L = (int)strlen(raw);
        while (L && (raw[L - 1] == '\n' || raw[L - 1] == '\r')) raw[--L] = 0;
        if (!strncmp(raw, "```", 3)) { in_code = !in_code; continue; }
        if (in_code) { add_line(w, &y, (int)(10 * dr_theme()->density), ST_CODE, raw, L, -1, NULL, wmax - (int)(10 * dr_theme()->density)); continue; }
        if (!L) { y += (int)(8 * dr_theme()->density); continue; }
        int kind = ST_BODY, off = 0;
        char *p = raw;
        if (raw[0] == '#') {
            int hashes = 0;
            while (p[hashes] == '#') hashes++;
            while (*p == '#') p++;
            while (*p == ' ') p++;
            kind = hashes >= 3 ? ST_H3 : (hashes == 2 ? ST_H2 : ST_H1);
        } else if (raw[0] == '-' && raw[1] == ' ') { p += 2; kind = ST_BUL; off = (int)(14 * dr_theme()->density); }
        else if (raw[0] == '*' && raw[1] == ' ') { p += 2; kind = ST_BUL; off = (int)(14 * dr_theme()->density); }
        else if (raw[0] == '>') { p++; while (*p == ' ') p++; kind = ST_QUOTE; off = (int)(12 * dr_theme()->density); }
        else if (!strcmp(raw, "---") || !strcmp(raw, "***")) { add_line(w, &y, 0, ST_RULE, "", 0, -1, NULL, wmax); y += (int)(8 * dr_theme()->density); continue; }
        /* liens [txt](cible) : on garde le texte, la cible devient un saut   */
        int link = 0;
        char target[48]; target[0] = 0;
        char out[512];
        int o = 0;
        for (char *q2 = p; *q2 && o < (int)sizeof out - 4;) {
            if (q2[0] == '[') {
                char *close = strchr(q2, ']');
                char *lp = close ? strchr(close, '(') : NULL;
                char *rp = lp ? strchr(lp, ')') : NULL;
                if (lp == close + 1 && rp) {
                    size_t tl = (size_t)(lp - q2 - 1);
                    for (size_t i2 = 0; i2 < tl && o < (int)sizeof out - 2; i2++) out[o++] = q2[1 + (int)i2];
                    int nl = (int)(rp - lp - 1);
                    if (nl > 3 && nl < (int)sizeof target) {
                        memcpy(target, lp + 1, (size_t)nl); target[nl] = 0;
                        link = strstr(target, "://") ? 2 : 1;
                    } else if (nl > 0) link = 2;
                    q2 = rp + 1;
                    continue;
                }
            }
            if (q2[0] == '`') { q2++; continue; }
            if (q2[0] == '*' && q2[1] == '*') { q2 += 2; continue; }
            if (q2[0] == '<' && q2[1] == 'b' && q2[2] == 'r' && q2[3] == '>') { q2 += 4; continue; }
            out[o++] = *q2++;
        }
        out[o] = 0;
        /* re-wrap mot a mot                                                  */
        int avail = wmax - off;
        char line[MAXCHAR];
        int ll = 0;
        const char *wp = out;
        while (*wp) {
            const char *sp = wp;
            while (*sp && *sp != ' ') sp++;
            int wl = (int)(sp - wp);
            if (ll && ll + 1 + wl > (int)(avail / (line_px(kind) * .52f))) {
                add_line(w, &y, off, kind, line, ll, 0, NULL, avail);
                ll = 0; line[0] = 0;
                continue;
            }
            if (ll) line[ll++] = ' ';
            for (int i = 0; i < wl && ll < MAXCHAR - 1; i++) line[ll++] = wp[i];
            line[ll] = 0;
            wp += wl;
            while (*wp == ' ') wp++;
        }
        if (ll || kind == ST_H1 || kind == ST_H2)
            add_line(w, &y, off, kind, line, ll, link, link == 1 ? target : NULL, avail);
    }
    fclose(f);
    w->content_h = y + (int)(24 * dr_theme()->density);
}
static void say(Web *w, const char *fmt, ...);

static void web_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Web *w = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    g_rscale = w->rscale > 0.f ? w->rscale : 1.f;
    int kbh = w->kb ? (int)(4 * 44 * th->density) + (int)(10 * th->density) : 0;
    DrRect body = dr_rect(area.x, area.y + (int)(56 * th->density), area.w,
                          area.h - (int)(56 * th->density) - kbh);
    /* barre d'adresse                                                        */
    DrRect bar = dr_rect(area.x, area.y, area.w, (int)(56 * th->density));
    dr_surface_fill(d, bar, dr_col(th->surface));
    DrRect field = dr_rect(bar.x + (int)(12 * th->density), bar.y + (int)(10 * th->density),
                           bar.w - (int)(2 * 44 * th->density) - (int)(24 * th->density), (int)(36 * th->density));
    dr_fill_rrect_aa(d, field, dr_dp(DR_SHAPE_CORNER_CARD), dr_col_alpha(dr_col(th->surface_alt), 255));
    char addr[224];
    if (w->mode == 1 && w->cur >= 0) snprintf(addr, sizeof addr, "file://%s", w->d[w->cur].name);
    else snprintf(addr, sizeof addr, "%s", w->q[0] ? w->q : "chercher dans la documentation locale");
    ak_label_clip(d, dr_rect(field.x + (int)(12 * th->density), field.y, field.w - (int)(24 * th->density), field.h),
                  addr, AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(w->q[0] || w->mode ? th->text_primary : th->text_hint),
                  DR_ALIGN_LEFT, 0);
    w->kb_bar = field;
    dr_icon_draw_in(d, w->mode == 1 ? "arrow_back" : "apps",
                    dr_rect(bar.x + bar.w - (int)(88 * th->density), bar.y + (int)(16 * th->density), (int)(24 * th->density), (int)(24 * th->density)),
                    dr_col(th->text_primary));
    dr_icon_draw_in(d, "search", dr_rect(bar.x + bar.w - (int)(44 * th->density), bar.y + (int)(16 * th->density), (int)(24 * th->density), (int)(24 * th->density)),
                    dr_col(th->text_primary));
    DrRect sep = dr_rect(bar.x, bar.y + bar.h - 1, bar.w, 1);
    dr_surface_blend(d, sep, dr_col_alpha(dr_col(th->divider), 200));
    if (w->dirty) { dr_surface_push_clip(d, dr_rect(0, 0, 0, 0)); dr_surface_pop_clip(d); }
    /* barre de lecture (A-, A+, theme papier/nuit) : 44 dp en bas            */
    int rbh = w->mode == 1 ? (int)(44 * th->density) : 0;
    if (rbh) {
        DrRect rb = dr_rect(area.x, area.y + area.h - rbh - kbh, area.w, rbh);
        dr_gradient_v(d, rb, 0x00000000u, w->night ? 0xEE000000u : 0xE6FFFFFFu);
        int bw = (int)(36 * th->density), by = rb.y + (rbh - bw) / 2;
        static const char *LB[3] = { "A-", "A+", "dark_mode" };
        for (int i = 0; i < 3; i++) {
            DrRect r = dr_rect(rb.x + (int)(10 * th->density) + i * (bw + (int)(6 * th->density)), by, bw, bw);
            w->rd[i] = r;
            dr_fill_rrect_aa(d, r, dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->text_primary), 22));
            if (i < 2) {
                int base = (int)(15 * th->density);
                dr_text_center(d, r, i ? "A+" : "A-", i ? base + (int)(3 * th->density) : base - (int)(2 * th->density),
                               DR_MED, dr_col(th->text_primary), 0);
            } else {
                dr_icon_draw_in(d, LB[2], dr_rect(r.x + (bw - (int)(20 * th->density)) / 2,
                                r.y + (bw - (int)(20 * th->density)) / 2, (int)(20 * th->density), (int)(20 * th->density)),
                                dr_col(th->text_primary));
            }
        }
        char sz[48];
        snprintf(sz, sizeof sz, "%.0f %%  -  %s", w->rscale * 100,
                 w->night < 0 ? "theme" : w->night ? "nuit" : "papier");
        ak_label(d, dr_rect(w->rd[2].x + w->rd[2].w + (int)(10 * th->density), rb.y,
                            rb.w - (w->rd[2].x + w->rd[2].w - rb.x) - (int)(12 * th->density), rb.h),
                 sz, (int)(12 * th->density), DR_REG, dr_col(th->text_secondary), DR_ALIGN_LEFT, .4f);
    }
    /* progression de lecture                                                  */
    if (w->mode == 1 && w->content_h > body.h) {
        float p = dr_clampf(-w->sc.offset / (float)(w->content_h - body.h), 0, 1);
        dr_surface_fill(d, dr_rect(body.x, body.y, (int)(body.w * p), 2), dr_col_alpha(dr_col(th->primary), 220));
    }
    if (w->dirty) { web_layout(w, body); w->dirty = 0; }
    int reader = (w->mode == 1 && w->night >= 0);
    if (reader)
        dr_surface_fill(d, body, dr_col(w->night ? 0x14161Au : 0xF6F3ECu));
    dr_surface_push_clip(d, body);
    int n = 0;
    for (int i = 0; i < w->nln; i++) {
        LLine *L = &w->ln[i];
        int yy = body.y + L->y + (int)w->sc.offset;
        w->hit[i] = dr_rect(body.x + L->x, yy, L->w, L->kind == ST_RESULT ? (int)(22 * th->density) : line_px(L->kind) + (int)(4 * th->density));
        if (yy + 40 < body.y || yy > body.y + body.h) continue;
        DrColor c = dr_col(reader ? (w->night ? 0xDAD7D0u : 0x20211Eu) : th->text_primary);
        if (L->kind == ST_CODE) c = dr_col(reader ? (w->night ? 0xA8D8B0u : 0x1F6F42u) : th->success);
        else if (L->kind == ST_QUOTE) c = dr_col(th->text_secondary);
        else if (L->kind == ST_RESULT) c = dr_col(th->primary);
        else if (L->kind == ST_H2 || L->kind == ST_H3) c = dr_col(th->text_primary);
        if (L->kind == ST_RULE) {
            dr_surface_blend(d, dr_rect(body.x + (int)(16 * th->density), yy + (int)(8 * th->density),
                                        body.w - (int)(32 * th->density), 1), dr_col_alpha(dr_col(th->divider), 200));
            continue;
        }
        if (L->kind == ST_CODE)
            dr_surface_fill(d, dr_rect(body.x, yy - (int)(2 * th->density), body.w, line_px(L->kind) + (int)(5 * th->density)),
                            dr_col_alpha(dr_col(th->surface_alt), 190));
        if (L->kind == ST_BUL)
            dr_fill_circle(d, body.x + (int)(10 * th->density), yy + (int)(8 * th->density), (int)(2.2f * th->density), dr_col(th->text_secondary));
        DrStyle st = line_style(L->kind);
        ak_label(d, dr_rect(body.x + L->x, yy, L->w, L->kind == ST_RESULT ? (int)(22 * th->density) : line_px(L->kind) + (int)(2 * th->density)),
                 L->txt, line_px(L->kind), st, c, DR_ALIGN_LEFT, 0);
        if (L->kind == ST_RESULT)
            dr_surface_blend(d, dr_rect(body.x + L->x, yy + (int)(20 * th->density), (int)dr_text_width(L->txt, line_px(L->kind), st, 0), 1),
                             dr_col_alpha(dr_col(th->primary), 140));
        n++;
    }
    dr_surface_pop_clip(d);
    dr_scroller_set_bounds(&w->sc, body.h - w->content_h > 0 ? 0 : body.h - w->content_h, 0);
    dr_scrollbars(d, body, &w->sc, now);
    /* clavier                                                               */
    if (w->kb) {
        DrRect kb = dr_rect(area.x, area.y + area.h - kbh, area.w, kbh);
        dr_surface_fill(d, kb, dr_col(dr_elevated_color(th->surface, 8, th->dark)));
        dr_surface_blend(d, dr_rect(kb.x, kb.y, kb.w, 1), dr_col_alpha(dr_col(th->divider), 220));
        static const char *PAGE0[4] = { "azertyuiop", "qsdfghjklm", "wxcvbn" };
        static const char *PAGE1[4] = { "0123456789", "-_/:;()&@\"", "\'.,?;:!§" };
        const char **pg = w->kb_page ? PAGE1 : PAGE0;
        int rows = 3;
        int rh = (int)(44 * th->density);
        w->nkb = 0;
        int special_row_y = kb.y + rh * rows;
        for (int r = 0; r < rows; r++) {
            const char *row = pg[r];
            int cnt = (int)strlen(row);
            int kw = (kb.w - (int)(8 * th->density) * (cnt + 1)) / cnt;
            int x = kb.x + (kb.w - (kw * cnt + (int)(8 * th->density) * (cnt - 1))) / 2;
            for (int i = 0; i < cnt; i++) {
                DrRect r2 = dr_rect(x + i * (kw + (int)(8 * th->density)), kb.y + r * rh + (int)(6 * th->density), kw, rh - (int)(4 * th->density));
                if (w->nkb < 40) { w->kb_key[w->nkb] = r2; w->kb_ch[w->nkb] = row[i]; w->nkb++; }
                dr_fill_rrect_aa(d, r2, dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->surface_alt), 255));
                char one[2] = { row[i], 0 };
                if (w->shift && !w->kb_page) { one[0] = (char)toupper((unsigned char)row[i]); }
                ak_label(d, r2, one, (int)(18 * th->density), DR_REG, dr_col(th->text_primary), DR_ALIGN_CENTER, 0);
            }
        }
        /* rangee du bas : maj, espace, retour, page, effacer                 */
        int x = kb.x + (int)(8 * th->density);
        int bw = (kb.w - (int)(5 * 8 * th->density)) / 6;
        static const char *SP[6] = { "shift", "space", "backspace", "123", "abc", "keyboard_hide" };
        for (int i = 0; i < 6; i++) {
            DrRect r2 = dr_rect(x + i * (bw + (int)(8 * th->density)), special_row_y, bw, rh - (int)(4 * th->density));
            dr_fill_rrect_aa(d, r2, dr_dp(DR_SHAPE_CORNER_BUTTON),
                             dr_col_alpha(dr_col(i == 1 ? th->surface_alt : th->surface_raised), i == 1 ? 255 : 200));
            dr_icon_draw_in(d, SP[i], dr_rect(r2.x + r2.w / 2 - (int)(11 * th->density), r2.y + r2.h / 2 - (int)(11 * th->density),
                                             (int)(22 * th->density), (int)(22 * th->density)), dr_col(th->text_primary));
            w->kb_sp[i] = r2;
        }
    }
    if (w->msg_t > 0) { dr_snackbar(d, area, w->msg, dr_clampf(w->msg_t, 0, 1), th); w->msg_t -= 1 / 45.f; }
}
static void say(Web *w, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vsnprintf(w->msg, sizeof w->msg, fmt, ap); va_end(ap);
    w->msg_t = 2.4f;
}
static void web_open(Web *w, int i) {
    if (i < 0 || i >= w->nd) return;
    if (w->mode == 1 && w->cur == i) return;
    if (w->nst < 12) w->stack[w->nst++] = w->mode == 1 ? w->cur : -1;
    w->cur = i; w->mode = 1; w->kb = 0; w->sc.offset = 0; w->dirty = 1;
}
static int web_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Web *w = a->ud;
    const DrTheme *th = dr_theme();
    if (e->type == DR_EV_DOWN) { dr_scroller_drag_start(&w->sc, now); w->press_y = e->y; return 1; }
    if (e->type == DR_EV_MOVE) { if (!w->kb || e->y < area.y + area.h - (int)(4 * 44 * th->density)) dr_scroller_drag_to(&w->sc, e->dy, now); return 1; }
    if (e->type == DR_EV_SWIPE) { dr_scroller_fling(&w->sc, e->vy); return 1; }
    if (e->type == DR_EV_UP) { if (!w->kb) dr_scroller_fling(&w->sc, e->vy); return 1; }
    if (e->type != DR_EV_TAP) return 0;
    int x = (int)e->x, y = (int)e->y;
    DrRect kb = dr_rect(area.x, area.y + area.h - (w->kb ? (int)(4 * 44 * th->density) + (int)(10 * th->density) : 0), area.w, (int)(4 * 44 * th->density));
    if (w->kb && y >= kb.y) {
        for (int i = 0; i < w->nkb; i++)
            if (dr_rect_contains(w->kb_key[i], x, y)) {
                int L = (int)strlen(w->q);
                if (L < (int)sizeof w->q - 2) {
                    char ch = w->kb_ch[i];
                    if (w->shift) ch = (char)toupper((unsigned char)ch);
                    w->q[L] = ch; w->q[L + 1] = 0;
                }
                w->dirty = 1;
                return 1;
            }
        int bw = kb.w / 6;
        int sy = kb.y + (int)(3 * 44 * th->density);
        int idx = dr_clampi((x - kb.x) / (bw + 1), 0, 5);
        if (y < sy + (int)(44 * th->density) && y >= sy) {
            switch (idx) {
            case 0: w->shift ^= 1; break;
            case 1: { int L = (int)strlen(w->q); if (L < (int)sizeof w->q - 2) { w->q[L] = ' '; w->q[L + 1] = 0; } w->dirty = 1; break; }
            case 2: { int L = (int)strlen(w->q); if (L) w->q[L - 1] = 0; w->dirty = 1; break; }
            case 3: case 4: w->kb_page ^= 1; break;
            case 5: w->kb = 0; w->dirty = 1; break;
            }
        }
        return 1;
    }
    /* barre d'adresse + icones                                               */
    if (y < area.y + (int)(56 * th->density)) {
        if (x > area.x + area.w - (int)(44 * th->density)) { w->kb ^= 1; return 1; }
        if (x > area.x + area.w - (int)(88 * th->density)) {
            if (w->mode == 1) { w->mode = 0; w->cur = w->nst ? w->stack[--w->nst] : -1; if (w->cur < 0) w->mode = 0; w->dirty = 1; }
            else w->kb ^= 1;
            return 1;
        }
        if (dr_rect_contains(w->kb_bar, x, y)) { w->kb = 1; return 1; }
        return 1;
    }
    /* barre de lecture : taille du texte et rendu papier/nuit               */
    if (w->mode == 1) {
        for (int i = 0; i < 3; i++) {
            if (!dr_rect_contains(w->rd[i], x, y)) continue;
            if (i == 0) w->rscale = dr_clampf(w->rscale - .12f, .8f, 1.6f);
            else if (i == 1) w->rscale = dr_clampf(w->rscale + .12f, .8f, 1.6f);
            else w->night = w->night < 0 ? 0 : (w->night == 0 ? 1 : -1);
            w->dirty = 1;
            snprintf(w->msg, sizeof w->msg, i == 2 ? (w->night < 0 ? "retour au theme systeme" :
                     w->night ? "mode nuit" : "mode papier") : "taille du texte : %.0f %%", w->rscale * 100);
            w->msg_t = 1.6f;
            return 1;
        }
    }
    /* lignes de contenu                                                      */
    DrRect body = dr_rect(area.x, area.y + (int)(56 * th->density), area.w,
                          area.h - (int)(56 * th->density) - (w->kb ? (int)(4 * 44 * th->density) + (int)(10 * th->density) : 0));
    for (int i = 0; i < w->nln; i++) {
        LLine *L = &w->ln[i];
        if (!L->link && L->kind != ST_RESULT) continue;
        if (!dr_rect_contains(w->hit[i], x, y)) continue;
        if (L->kind == ST_RESULT) { web_open(w, L->link - 1); return 1; }
        if (L->link == 2) { say(w, "Lien externe ignore · aucune pile reseau dans cette image"); return 1; }
        for (int j = 0; j < w->nd; j++) {
            const char *base = strrchr(L->lt, '/');
            base = base ? base + 1 : L->lt;
            if (!strcasecmp(w->d[j].name, base) || !strcasecmp(w->d[j].name, "") ) { web_open(w, j); return 1; }
            if (!strcasecmp(w->d[j].name, base)) { web_open(w, j); return 1; }
        }
        say(w, "Document absent : %s", L->lt);
        return 1;
    }
    (void)body;
    return 1;
}
static void web_tick(DrAppInst *a, float now) { dr_scroller_update(&((Web *)a->ud)->sc, now); }
static int web_create(DrAppInst *a, DrSurface *s, DrRect area) {
    /* (l'echelle de lecture et le mode nuit partent a 1.0 / theme systeme)  */
    (void)s; (void)area;
    Web *w = calloc(1, sizeof *w);
    w->rscale = 1.f;
    w->night = -1;                 /* -1 = suivant le theme du systeme        */
    dr_scroller_init(&w->sc, 0, 0);
    web_scan(w);
    w->dirty = 1;
    a->ud = w;
    return 0;
}
static void web_destroy(DrAppInst *a) { Web *w = a->ud; if (w) { free(w->ln); free(w); } a->ud = NULL; }

const DrAppDef droid_web_appdef = {
    .id = "com.droid.web", .label = "Navigateur", .icon = "language", .bg = 0x121212,
    .create = web_create, .destroy = web_destroy, .draw = web_draw,
    .event = web_event, .tick = web_tick,
};
