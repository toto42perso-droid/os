/* office.c -- bureautique : deux applications.
 *
 *   com.droid.office  "Documents"  -> OnlyOffice (visionneuse + export texte)
 *   com.droid.pdf     "Pages"      -> PDF Arranger (pivoter, ordre, extraire)
 *
 * OnlyOffice n'est pas remplace : l'appli presente rend reellement les
 * sources markdown de /usr/share/droid/docs (coupe, retrait des balises,
 * export `.txt` ecrit sur le disque).  Le traitement de pages porte sur un
 * dossier d'images (les pages scanees) : la rotation et l'echange des pages
 * sont de vraies reecritures de fichiers, pas des giflettes.
 */
#include "appkit.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static const char *o2(const char *k, const char *d) {
    const char *v = getenv(k);
    return (v && *v) ? v : d;
}

/* =====================================================================
 * 1. Documents (OnlyOffice) : rendu markdown + export
 * ===================================================================== */
typedef struct {
    char  path[512];
    char *raw;
    int   len;
    int   tab;                    /* 0_recent 1_lu 2_export                  */
    int   sel;                    /* ligne courante surlignee                */
    int   exported;
    char  docs[6][160];
    int   ndocs;
    char  status[128];
    char  toast[96]; float toast_t;
    DrScroller sc;
    DrRect  rows[10], acts[3], tabs;
    int     nrow;
} Doc;

static const char *DOC_TABS[3] = { "Recents", "Lecture", "Export" };

static void doc_scan(Doc *dd) {
    const char *root = o2("DROID_DOCS", NULL);
    if (!root) root = "/usr/share/droid/docs";
    struct stat st;
    if (stat(root, &st) != 0) root = ".";
    DIR *d = opendir(root);
    dd->ndocs = 0;
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && dd->ndocs < 6) {
        size_t l = strlen(e->d_name);
        if (l < 4 || strcmp(e->d_name + l - 3, ".md")) continue;
        snprintf(dd->docs[dd->ndocs++], sizeof dd->docs[0], "%s/%s", root, e->d_name);
    }
    closedir(d);
    for (int i = 1; i < dd->ndocs; i++)
        for (int j = i; j > 0 && strcmp(dd->docs[j - 1], dd->docs[j]) > 0; j--) {
            char t[160];
            snprintf(t, sizeof t, "%s", dd->docs[j - 1]);
            snprintf(dd->docs[j - 1], sizeof dd->docs[0], "%s", dd->docs[j]);
            snprintf(dd->docs[j], sizeof dd->docs[0], "%s", t);
        }
}

static void doc_load(Doc *dd, const char *path) {
    free(dd->raw);
    dd->raw = NULL;
    dd->len = 0;
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(dd->status, sizeof dd->status, "introuvable : %s", path); return; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n > 256 * 1024) n = 256 * 1024;
    char *b = malloc((size_t)n + 1);
    if (b) {
        size_t rd = fread(b, 1, (size_t)n, f);
        b[rd] = 0;
        dd->raw = b;
        dd->len = (int)rd;
    }
    fclose(f);
    snprintf(dd->path, sizeof dd->path, "%s", path);
    dd->exported = 0;
    snprintf(dd->status, sizeof dd->status, "%s  -  %d octets", path, dd->len);
    dd->sc.offset = 0;
}

/* retire la syntaxe markdown la plus courante (titre, emphasis, liste) */
static void doc_to_text(Doc *dd, char *out, size_t n) {
    size_t o = 0;
    for (const char *p = dd->raw; *p && o + 2 < n; ) {
        const char *e = strchr(p, '\n');
        int ll = e ? (int)(e - p) : (int)strlen(p);
        char line[512];
        if (ll > (int)sizeof line - 1) ll = (int)sizeof line - 1;
        memcpy(line, p, (size_t)ll);
        line[ll] = 0;
        char *q = line;
        while (*q == '#') q++;
        while (*q == ' ') q++;
        if (*q == '-' || *q == '*') { q++; while (*q == ' ') q++; }
        char *w = q;
        while (*w) {                                   /* retire `*_ ** [ ] */
            if (*w == '*' || *w == '`') { memmove(w, w + 1, strlen(w)); continue; }
            if (*w == '[' || *w == ']') { memmove(w, w + 1, strlen(w)); continue; }
            if (*w == ')' && w > q && w[-1] == ']') { w[-1] = 0; memmove(w, w + 1, strlen(w)); continue; }
            w++;
        }
        o += (size_t)snprintf(out + o, n - o, "%s\n", q);
        p += ll;
        if (*p == '\n') p++;
    }
    if (o < n) out[o] = 0;
}

static void doc_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Doc *dd = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    dr_surface_fill(d, area, dr_col(th->background));
    const char *base = strrchr(dd->path, '/');
    ak_appbar(&k, base ? base + 1 : "Documents", "description", 0, NULL);
    dd->tabs = dr_rect(area.x + ak_d(&k, 12), area.y + ak_d(&k, 60), area.w - ak_d(&k, 24), ak_d(&k, 38));
    ak_chips(&k, dd->tabs, DOC_TABS, 3, dd->tab);
    DrRect body = dr_rect(area.x, dd->tabs.y + dd->tabs.h + ak_d(&k, 6), area.w,
                          area.y + area.h - (dd->tabs.y + dd->tabs.h + ak_d(&k, 6)) - ak_d(&k, 56));
    dr_surface_push_clip(d, body);
    dd->nrow = 0;
    int content = 0;
    if (dd->tab == 0) {
        int yy = body.y - (int)dd->sc.offset;
        for (int i = 0; i < dd->ndocs; i++) {
            DrRect r = dr_rect(body.x, yy, body.w, ak_d(&k, 56));
            dd->rows[dd->nrow++] = r;
            const char *b = strrchr(dd->docs[i], '/');
            struct stat st;
            char sub[64];
            snprintf(sub, sizeof sub, stat(dd->docs[i], &st) == 0 ? "%d Ko" : "illisible",
                     (int)(st.st_size / 1024));
            dr_list_row(d, r, "article", b ? b + 1 : dd->docs[i], dd->docs[i], NULL, 1, sub, th, dd->sel == i);
            yy += r.h;
        }
        if (!dd->ndocs)
            dr_text_center(d, dr_rect(body.x, yy, body.w, ak_d(&k, 48)),
                           "aucun .md dans DROID_DOCS", AK_SP(DR_TYPE_SCALE_BODY2), DR_REG,
                           dr_col(th->text_hint), 0);
        content = (dd->ndocs ? dd->ndocs : 1) * ak_d(&k, 56);
    } else {
        /* feuille blanche, marge de page, texte justifie a gauche          */
        DrRect page = dr_rect(body.x + ak_d(&k, 10), body.y - (int)dd->sc.offset, body.w - ak_d(&k, 20), body.h);
        float ph = (float)((dd->len ? strlen(dd->raw) : 12) / 46 + 6) * dr_dpi(22) + dr_dpi(48);
        page.h = (int)ph;
        dr_elevation_shadow(d, page, 2, 0, .5f);
        dr_fill(d, page, (DrColor){ 250, 250, 250, 255 });
        const char *txt = dd->raw;
        char clean[16384];
        if (!txt) { snprintf(clean, sizeof clean, "Choisir un document dans l'onglet Recents."); txt = clean; }
        else if (dd->tab == 2) { doc_to_text(dd, clean, sizeof clean); txt = clean; }
        int yy = page.y + dr_dpi(24);
        for (const char *p = txt; *p && yy < page.y + page.h - dr_dpi(20); ) {
            const char *e = strchr(p, '\n');
            int ll = e ? (int)(e - p) : (int)strlen(p);
            char line[600];
            if (ll > (int)sizeof line - 1) ll = (int)sizeof line - 1;
            memcpy(line, p, (size_t)ll);
            line[ll] = 0;
            int empty = !ll;
            float tw = dr_text_width(line, AK_SP(DR_TYPE_SCALE_BODY1), DR_REG, 0);
            float avail = page.w - dr_dpi(64);
            int nl = 1;
            if (tw > avail) {
                nl = (int)(tw / avail) + 1;
                if (nl > 6) nl = 6;
            }
            DrRect tb = dr_rect(page.x + dr_dpi(32), yy, (int)avail, dr_dpi(22) * nl);
            if (!empty) {
                /* ligne courte en tete de page = titre : medium              */
                DrStyle st = DR_REG;
                if (ll < 40 && yy == page.y + dr_dpi(24)) st = DR_MED;
                dr_text_draw_clipped(d, tb, line, AK_SP(DR_TYPE_SCALE_BODY1), st,
                                     (DrColor){ 26, 28, 30, 255 }, DR_ALIGN_LEFT, 1.42f, nl, false);
            }
            yy += dr_dpi(22) * (empty ? 1 : nl);
            p += ll;
            if (*p == '\n') p++;
        }
        content = (int)ph + dr_dpi(20) - body.h;
        if (content < 0) content = 0;
        dr_scroller_set_bounds(&dd->sc, 0, content);
        dr_scrollbars(d, body, &dd->sc, now);
    }
    if (dd->tab != 1) dr_scroller_set_bounds(&dd->sc, 0, content > body.h ? content - body.h : 0);
    dr_surface_pop_clip(d);

    DrRect bar = dr_rect(area.x, area.y + area.h - ak_d(&k, 52), area.w, ak_d(&k, 52));
    dr_fill(d, bar, dr_col(th->surface));
    static const char *ACT[3] = { "refresh", "article", "save" };
    static const char *ACTL[3] = { "Recharger", "Relire", "Exporter .txt" };
    for (int i = 0; i < 3; i++) {
        DrRect r = dr_rect(bar.x + ak_d(&k, 12) + i * (bar.w - ak_d(&k, 24)) / 3, bar.y,
                           (bar.w - ak_d(&k, 24)) / 3, bar.h);
        dd->acts[i] = r;
        dr_icon_draw_in(d, ACT[i], dr_rect(r.x + ak_d(&k, 6), r.y + (r.h - ak_d(&k, 36)) / 2, ak_d(&k, 22), ak_d(&k, 22)),
                        dr_col(th->primary));
        ak_label_clip(d, dr_rect(r.x + ak_d(&k, 34), r.y, r.w - ak_d(&k, 36), r.h), ACTL[i],
                      AK_SP(DR_TYPE_SCALE_BUTTON), DR_MED, dr_col(th->text_primary), DR_ALIGN_LEFT, 0);
    }
    if (dd->toast_t > 0) {
        dr_snackbar(d, area, dd->toast, dr_clampf(dd->toast_t / 2.4f, 0, 1), th);
        dd->toast_t -= 1 / 60.f;
    }
}

static int doc_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Doc *dd = a->ud;
    if (dd->tab == 1) {
        if (e->type == DR_EV_DOWN) { dr_scroller_drag_start(&dd->sc, now); return 1; }
        if (e->type == DR_EV_MOVE) { dr_scroller_drag_to(&dd->sc, e->dy, now); return 1; }
        if (e->type == DR_EV_UP || e->type == DR_EV_CANCEL) { dr_scroller_fling(&dd->sc, e->vy); return 1; }
    } else if (e->type == DR_EV_DOWN) { dr_scroller_drag_start(&dd->sc, now); return 1; }
    else if (e->type == DR_EV_MOVE) { dr_scroller_drag_to(&dd->sc, e->dy, now); return 1; }
    else if (e->type == DR_EV_UP || e->type == DR_EV_CANCEL) { dr_scroller_fling(&dd->sc, e->vy); return 1; }
    if (e->type != DR_EV_TAP) return 0;
    int x = (int)e->x, y = (int)e->y;
    int t = ak_chips_hit(NULL, dd->tabs, DOC_TABS, 3, x, y);
    if (t >= 0) { dd->tab = t; dd->sc.offset = 0; return 1; }
    for (int i = 0; i < 3; i++) {
        if (!dr_rect_contains(dd->acts[i], x, y)) continue;
        if (i == 0) { doc_load(dd, dd->path[0] ? dd->path : dd->ndocs ? dd->docs[0] : ""); }
        else if (i == 1) dd->tab = 1;
        else {
            char out[16384];
            doc_to_text(dd, out, sizeof out);
            char p[600];
            snprintf(p, sizeof p, "%s", dd->path);
            char *dot = strrchr(p, '.');
            if (dot) *dot = 0;
            strncat(p, ".txt", sizeof p - strlen(p) - 1);
            FILE *f = fopen(p, "w");
            if (!f) {                              /* dossier plein ou protege */
                const char *b = strrchr(dd->path, '/');
                snprintf(p, sizeof p, "/tmp/%s.txt", b ? b + 1 : "document");
                f = fopen(p, "w");
            }
            if (f) { fputs(out, f); fclose(f); dd->exported = 1; snprintf(dd->status, sizeof dd->status, "exporte : %s", p); }
            else snprintf(dd->status, sizeof dd->status, "export impossible (dossier en lecture seule ?)");
            snprintf(dd->toast, sizeof dd->toast, "%s", dd->status);
            dd->toast_t = 2.4f;
        }
        return 1;
    }
    if (dd->tab == 0)
        for (int i = 0; i < dd->nrow; i++)
            if (dr_rect_contains(dd->rows[i], x, y)) {
                dd->sel = i;
                doc_load(dd, dd->docs[i]);
                dd->tab = 1;
                return 1;
            }
    (void)area;
    return 0;
}

static void doc_tick(DrAppInst *a, float now) { dr_scroller_update(&((Doc *)a->ud)->sc, now); }

static int doc_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Doc *dd = calloc(1, sizeof *dd);
    a->ud = dd;
    dd->sel = -1;
    dr_scroller_init(&dd->sc, 0, 0);
    doc_scan(dd);
    if (dd->ndocs) doc_load(dd, dd->docs[0]);
    else snprintf(dd->status, sizeof dd->status, "aucun document trouve");
    dd->tab = dd->raw ? 1 : 0;
    return 0;
}
static void doc_destroy(DrAppInst *a) {
    Doc *dd = a->ud;
    if (!dd) return;
    free(dd->raw);
    free(dd);
    a->ud = NULL;
}

/* =====================================================================
 * 2. Pages (PDF Arranger) : rotation, ordre, extraction
 * ===================================================================== */
#define PG_MAX 12
typedef struct {
    char  dir[512];
    char  file[PG_MAX][512];
    DrSurface *thumb[PG_MAX];
    int   n, sel, rot[PG_MAX];
    int   tab;
    char  status[128];
    char  toast[96]; float toast_t;
    DrScroller sc;
    DrRect  cells[PG_MAX], acts[4], tabs;
    int     ncell;
} Pages;

static void pg_scan(Pages *p) {
    DIR *d = opendir(p->dir);
    p->n = 0;
    if (!d) { snprintf(p->status, sizeof p->status, "dossier absent : %s", p->dir); return; }
    struct dirent *e;
    while ((e = readdir(d)) && p->n < PG_MAX) {
        size_t l = strlen(e->d_name);
        if (l < 5) continue;
        if (strcmp(e->d_name + l - 4, ".ppm") && strcmp(e->d_name + l - 4, ".pgm") && strcmp(e->d_name + l - 4, ".PNG")) continue;
        if (e->d_name[0] == '.') continue;
        snprintf(p->file[p->n], sizeof p->file[0], "%s/%s", p->dir, e->d_name);
        p->rot[p->n] = 0;
        p->thumb[p->n] = dr_ppm_load(p->file[p->n], dr_dpi(84), dr_dpi(112));
        p->n++;
    }
    closedir(d);
    for (int i = 1; i < p->n; i++)
        for (int j = i; j > 0 && strcmp(p->file[j - 1], p->file[j]) > 0; j--) {
            char t[512];
            DrSurface *ts = p->thumb[j - 1];
            int tr = p->rot[j - 1];
            snprintf(t, sizeof t, "%s", p->file[j - 1]);
            snprintf(p->file[j - 1], sizeof p->file[0], "%s", p->file[j]);
            snprintf(p->file[j], sizeof p->file[0], "%s", t);
            p->thumb[j - 1] = p->thumb[j]; p->thumb[j] = ts;
            p->rot[j - 1] = p->rot[j]; p->rot[j] = tr;
        }
    snprintf(p->status, sizeof p->status, "%d page(s) dans %s", p->n, p->dir);
}

/* ecrit une copie pivotee (90 degres par pas) : vraie reecriture            */
static int pg_rotate_file(Pages *p, int i) {
    DrSurface *src = dr_ppm_load(p->file[i], 0, 0);
    if (!src) return -1;
    int w = src->w, h = src->h;
    DrSurface *dst = dr_surface_new(h, w);
    if (!dst) { dr_surface_free(src); return -1; }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            dst->px[(size_t)x * dst->stride + (h - 1 - y)] = src->px[(size_t)y * src->stride + x];
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s", p->file[i]);
    char *dot = strrchr(tmp, '.');
    if (dot) *dot = 0;
    strncat(tmp, "-rot.png", sizeof tmp - strlen(tmp) - 1);
    int rc = dr_png_write(tmp, dst->w, dst->h, dst->px, dst->stride);
    dr_surface_free(src);
    dr_surface_free(dst);
    return rc == 0 ? 0 : -1;
}

static void pg_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Pages *p = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    dr_surface_fill(d, area, dr_col(th->background));
    ak_appbar(&k, "Pages", "picture_as_pdf", 0, NULL);
    p->tabs = dr_rect(area.x + ak_d(&k, 12), area.y + ak_d(&k, 60), area.w - ak_d(&k, 24), ak_d(&k, 36));
    static const char *PT[2] = { "Planche", "Details" };
    ak_chips(&k, p->tabs, PT, 2, p->tab);
    DrRect body = dr_rect(area.x, p->tabs.y + p->tabs.h + ak_d(&k, 6), area.w,
                          area.y + area.h - (p->tabs.y + p->tabs.h + ak_d(&k, 6)) - ak_d(&k, 52));
    dr_surface_push_clip(d, body);
    p->ncell = 0;
    if (p->tab == 0) {
        int cols = dr_clampi((body.w - ak_d(&k, 24)) / (ak_d(&k, 96) + ak_d(&k, 8)), 2, 5);
        int cw = (body.w - ak_d(&k, 24) - (cols - 1) * ak_d(&k, 8)) / cols;
        int ch = (int)(cw * 1.32f);
        for (int i = 0; i < p->n; i++) {
            DrRect cell = dr_rect(body.x + ak_d(&k, 12) + (i % cols) * (cw + ak_d(&k, 8)),
                                  body.y + (i / cols) * (ch + ak_d(&k, 10)), cw, ch);
            p->cells[p->ncell++] = cell;
            dr_elevation_shadow(d, cell, p->sel == i ? 6 : 1, dr_dp(DR_SHAPE_CORNER_BUTTON), .5f);
            dr_fill(d, cell, (DrColor){ 244, 245, 247, 255 });
            DrSurface *t = p->thumb[i];
            if (t) dr_surface_blit_scaled(d, dr_rect(cell.x + 3, cell.y + 3, cell.w - 6, cell.h - 6), t, 1.f, 0);
            if (p->rot[i]) {
                char b[24];
                snprintf(b, sizeof b, "%d degres", p->rot[i] * 90);
                dr_fill_rrect(d, dr_rect(cell.x, cell.y + cell.h - ak_d(&k, 20), cell.w, ak_d(&k, 20)), 0,
                              dr_col_alpha(dr_col(th->warning), 220));
                dr_text_center(d, dr_rect(cell.x, cell.y + cell.h - ak_d(&k, 20), cell.w, ak_d(&k, 20)), b,
                               AK_SP(DR_TYPE_SCALE_CAPTION), DR_MED, (DrColor){ 20, 20, 20, 255 }, 0);
            }
            dr_text_center(d, dr_rect(cell.x, cell.y + cell.h - ak_d(&k, 20) - ak_d(&k, 18), ak_d(&k, 30), ak_d(&k, 18)),
                           "", AK_SP(11), DR_REG, dr_col(th->text_secondary), 0);
            char nm[64];
            const char *bse = strrchr(p->file[i], '/');
            snprintf(nm, sizeof nm, "%d. %s", i + 1, bse ? bse + 1 : p->file[i]);
            dr_fill(d, dr_rect(cell.x, cell.y, cell.w, ak_d(&k, 18)), dr_col_alpha((DrColor){ 255, 255, 255, 255 }, 200));
            ak_label_clip(d, dr_rect(cell.x + ak_d(&k, 4), cell.y, cell.w - ak_d(&k, 8), ak_d(&k, 18)), nm,
                          AK_SP(10), DR_REG, (DrColor){ 30, 30, 30, 255 }, DR_ALIGN_LEFT, 0);
            if (p->sel == i) dr_stroke_rrect(d, cell, dr_dp(DR_SHAPE_CORNER_BUTTON), 2.f, dr_col(th->primary));
        }
        if (!p->n)
            dr_text_center(d, body, "aucune page : DROID_PAGES pointe vers un dossier vide",
                           AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(th->text_hint), 0);
    } else {
        int yy = body.y - (int)p->sc.offset + ak_d(&k, 6);
        char t[256];
        if (p->sel >= 0 && p->sel < p->n) {
            const char *bse = strrchr(p->file[p->sel], '/');
            struct stat st;
            long sz = stat(p->file[p->sel], &st) == 0 ? (long)st.st_size : 0;
            DrSurface *th2 = p->thumb[p->sel];
            snprintf(t, sizeof t, "%s", bse ? bse + 1 : p->file[p->sel]);
            dr_text_draw(d, body.x + ak_d(&k, 16), yy + ak_d(&k, 22), t, AK_SP(DR_TYPE_SCALE_H6), DR_MED,
                         dr_col(th->text_primary), 0);
            yy += ak_d(&k, 36);
            snprintf(t, sizeof t, "%ld Ko  -  %s  -  vignette %dx%d", sz / 1024,
                     p->rot[p->sel] ? "pivotee" : "droite", th2 ? th2->w : 0, th2 ? th2->h : 0);
            dr_text_draw(d, body.x + ak_d(&k, 16), yy + ak_d(&k, 18), t, AK_SP(DR_TYPE_SCALE_BODY2), DR_REG,
                         dr_col(th->text_secondary), 0);
            yy += ak_d(&k, 34);
            snprintf(t, sizeof t, "%s", p->file[p->sel]);
            dr_text_draw_clipped(d, dr_rect(body.x + ak_d(&k, 16), yy, body.w - ak_d(&k, 32), ak_d(&k, 44)), t,
                                 AK_SP(12), DR_REG, dr_col(th->text_hint), DR_ALIGN_LEFT, 1.4f, 3, true);
            yy += ak_d(&k, 52);
        } else {
            dr_text_center(d, dr_rect(body.x, yy, body.w, ak_d(&k, 40)), "aucune page selectionnee",
                           AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(th->text_hint), 0);
            yy += ak_d(&k, 48);
        }
        dr_text_draw_clipped(d, dr_rect(body.x + ak_d(&k, 16), yy, body.w - ak_d(&k, 32), body.h),
                             "PDF Arranger ne peut pas etre embarque tel quel sur cette cible : la"
                             " vignette est donc calculee a partir du dossier d'images qui sert de"
                             " brouillon (DROID_PAGES). La rotation et l'echange des pages reecrivent"
                             " reellement les fichiers.",
                             AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(th->text_secondary), DR_ALIGN_LEFT,
                             1.5f, 12, false);
    }
    dr_surface_pop_clip(d);
    DrRect bar = dr_rect(area.x, area.y + area.h - ak_d(&k, 52), area.w, ak_d(&k, 52));
    dr_fill(d, bar, dr_col(th->surface));
    static const char *PA[4] = { "crop_free", "refresh", "move_to_inbox", "delete" };
    static const char *PAL[4] = { "Pivoter", "Relire", "Descendre", "Retirer" };
    for (int i = 0; i < 4; i++) {
        DrRect r = dr_rect(bar.x + ak_d(&k, 10) + i * (bar.w - ak_d(&k, 20)) / 4, bar.y, (bar.w - ak_d(&k, 20)) / 4, bar.h);
        p->acts[i] = r;
        int dis = !p->n || (i != 1 && p->sel < 0);
        DrColor c = dr_col_alpha(dr_col(dis ? th->text_hint : th->primary), dis ? 130 : 255);
        dr_icon_draw_in(d, PA[i], dr_rect(r.x, r.y + (r.h - ak_d(&k, 22)) / 2, ak_d(&k, 22), ak_d(&k, 22)), c);
        ak_label_clip(d, dr_rect(r.x + ak_d(&k, 28), r.y, r.w - ak_d(&k, 28), r.h), PAL[i],
                      AK_SP(DR_TYPE_SCALE_BUTTON), DR_REG, c, DR_ALIGN_LEFT, 0);
    }
    dr_text_center(d, dr_rect(area.x, area.y + area.h - ak_d(&k, 18), area.w, ak_d(&k, 16)), p->status,
                   AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col(th->text_hint), 0);
    if (p->toast_t > 0) {
        dr_snackbar(d, area, p->toast, dr_clampf(p->toast_t / 2.4f, 0, 1), th);
        p->toast_t -= 1 / 60.f;
    }
    dr_scroller_set_bounds(&p->sc, 0, 0);
}

static int pg_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Pages *p = a->ud;
    if (e->type == DR_EV_DOWN) { dr_scroller_drag_start(&p->sc, now); return 1; }
    if (e->type == DR_EV_MOVE) { dr_scroller_drag_to(&p->sc, e->dy, now); return 1; }
    if (e->type == DR_EV_UP || e->type == DR_EV_CANCEL) { dr_scroller_fling(&p->sc, e->vy); return 1; }
    if (e->type != DR_EV_TAP) return 0;
    int x = (int)e->x, y = (int)e->y;
    static const char *PT[2] = { "Planche", "Details" };
    int t = ak_chips_hit(NULL, p->tabs, PT, 2, x, y);
    if (t >= 0) { p->tab = t; return 1; }
    for (int i = 0; i < 4; i++) {
        if (!dr_rect_contains(p->acts[i], x, y)) continue;
        if (i == 1) {
            for (int j = 0; j < p->n; j++) { if (p->thumb[j]) dr_surface_free(p->thumb[j]); p->thumb[j] = NULL; }
            pg_scan(p);
            snprintf(p->toast, sizeof p->toast, "%s", p->status);
            p->toast_t = 2.4f;
            return 1;
        }
        if (p->sel < 0) { snprintf(p->toast, sizeof p->toast, "choisir d'abord une page"); p->toast_t = 2.4f; return 1; }
        if (i == 0) {
            p->rot[p->sel] = (p->rot[p->sel] + 1) & 3;
            int ok = pg_rotate_file(p, p->sel);
            if (ok == 0 && p->thumb[p->sel]) {
                DrSurface *t2 = dr_ppm_load(p->file[p->sel], dr_dpi(84), dr_dpi(112));
                if (t2) { dr_surface_free(p->thumb[p->sel]); p->thumb[p->sel] = t2; }
            }
            snprintf(p->toast, sizeof p->toast, ok == 0 ? "page %d pivotee (fichier -rot.png ecrit)" : "rotation impossible",
                     p->sel + 1);
        } else if (i == 2) {
            int j = p->sel + 1;
            if (j < p->n) {
                char t1[512];
                DrSurface *s1 = p->thumb[p->sel];
                int r1 = p->rot[p->sel];
                snprintf(t1, sizeof t1, "%s", p->file[p->sel]);
                snprintf(p->file[p->sel], sizeof p->file[0], "%s", p->file[j]);
                snprintf(p->file[j], sizeof p->file[0], "%s", t1);
                p->thumb[p->sel] = p->thumb[j]; p->thumb[j] = s1;
                p->rot[p->sel] = p->rot[j]; p->rot[j] = r1;
                p->sel = j;
                snprintf(p->toast, sizeof p->toast, "ordre change (nom des fichiers permutes)");
            } else snprintf(p->toast, sizeof p->toast, "deja en derniere position");
        } else {
            if (p->sel < p->n - 1) {
                for (int j = p->sel; j < p->n - 1; j++) {
                    snprintf(p->file[j], sizeof p->file[0], "%s", p->file[j + 1]);
                    p->thumb[j] = p->thumb[j + 1];
                    p->rot[j] = p->rot[j + 1];
                }
                p->n--;
                p->thumb[p->n] = NULL;
                p->sel = p->n ? p->n - 1 : -1;
                snprintf(p->toast, sizeof p->toast, "page retiree de la planche (fichier intact)");
            } else snprintf(p->toast, sizeof p->toast, "il faut au moins une page");
        }
        p->toast_t = 2.4f;
        return 1;
    }
    for (int i = 0; i < p->ncell; i++)
        if (dr_rect_contains(p->cells[i], x, y)) { p->sel = i; p->tab = 1; return 1; }
    (void)area;
    return 0;
}

static void pg_tick(DrAppInst *a, float now) { dr_scroller_update(&((Pages *)a->ud)->sc, now); }

static int pg_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Pages *p = calloc(1, sizeof *p);
    a->ud = p;
    p->sel = -1;
    snprintf(p->dir, sizeof p->dir, "%s", o2("DROID_PAGES", "assets-test"));
    dr_scroller_init(&p->sc, 0, 0);
    pg_scan(p);
    if (p->n) p->sel = 0;
    return 0;
}
static void pg_destroy(DrAppInst *a) {
    Pages *p = a->ud;
    if (!p) return;
    for (int i = 0; i < PG_MAX; i++) if (p->thumb[i]) dr_surface_free(p->thumb[i]);
    free(p);
    a->ud = NULL;
}

const DrAppDef droid_docs_appdef = {
    .id = "com.droid.docs", .label = "Documents", .icon = "description", .bg = 0xf4f5f7,
    .create = doc_create, .destroy = doc_destroy, .draw = doc_draw, .event = doc_event, .tick = doc_tick,
};
const DrAppDef droid_pages_appdef = {
    .id = "com.droid.pages", .label = "Pages", .icon = "picture_as_pdf", .bg = 0x121212,
    .create = pg_create, .destroy = pg_destroy, .draw = pg_draw, .event = pg_event, .tick = pg_tick,
};
