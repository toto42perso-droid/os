/* dev.c -- trois applications « systeme et code », frontaux tactiles de
 * binaires reels presents dans l'image :
 *
 *   com.droid.edit  "Editeur"   -> Geany (le fichier est relu a chaque ouvertures)
 *   com.droid.git   "Depots"    -> git (les commandes tournent via DrProc)
 *   com.droid.top   "Moniteur"  -> htop (lit /proc directement)
 *
 * Aucune de ces trois applis n'imite des donnees : l'editeur ouvre un vrai
 * fichier, l'onglet « Depot » execute `git status|log|diff`, le moniteur
 * calcule l'occupation CPU en faisant la difference de deux lectures de
 * /proc/stat.  Si le binaire est absent, l'UI l'ecrit au lieu de mentir.
 */
#include "appkit.h"
#include "procrun.h"
#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static const char *env_or(const char *k, const char *d) {
    const char *v = getenv(k);
    return (v && *v) ? v : d;
}

/* =====================================================================
 * 1. Editeur de code (Geany)
 * ===================================================================== */
#define ED_MAX 900
typedef struct {
    char  path[512];
    char *line[ED_MAX];
    int   nline, caret, top, dirty;
    int   tab;                     /* 0 texte  1 ouverture  2 outils          */
    int   show_ws, tab_spaces;
    char  recent[6][128];
    int   nrecent;
    char  status[96];
    char  toast[96]; float toast_t;
    DrScroller sc;
    DrRect  rows[14], tools[4], tabs;
    int     nrow;
} Edit;

static const char *ED_TABS[3] = { "Texte", "Ouverture", "Outils" };
static const char *KW[] = { "if", "else", "for", "while", "return", "static", "const", "int",
                            "void", "char", "struct", "typedef", "sizeof", "break", "continue",
                            "float", "unsigned", "switch", "case", "NULL", NULL };

static void ed_close(Edit *e) {
    for (int i = 0; i < e->nline; i++) free(e->line[i]);
    e->nline = 0;
    e->caret = e->top = 0;
}

static int ed_open(Edit *e, const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) { snprintf(e->status, sizeof e->status, "lecture refusee : %s", path); return -1; }
    ed_close(e);
    char buf[512];
    while (e->nline < ED_MAX && fgets(buf, sizeof buf, f)) {
        size_t l = strlen(buf);
        while (l && (buf[l - 1] == '\n' || buf[l - 1] == '\r')) buf[--l] = 0;
        e->line[e->nline] = strdup(buf);
        if (!e->line[e->nline]) break;
        e->nline++;
    }
    fclose(f);
    snprintf(e->path, sizeof e->path, "%s", path);
    e->dirty = 0;
    snprintf(e->status, sizeof e->status, "%s  -  %d lignes", path, e->nline);
    for (int i = e->nrecent - 1; i > 0; i--) snprintf(e->recent[i], sizeof e->recent[0], "%s", e->recent[i - 1]);
    if (e->nrecent < 6) e->nrecent++;
    snprintf(e->recent[0], sizeof e->recent[0], "%s", path);
    return 0;
}

static void ed_scan(Edit *e) {
    const char *root = env_or("DROID_FILES_ROOT", ".");
    DIR *d = opendir(root);
    e->nrecent = 0;
    if (!d) return;
    struct dirent *en;
    while ((en = readdir(d)) && e->nrecent < 6) {
        if (en->d_name[0] == '.') continue;
        size_t l = strlen(en->d_name);
        const char *ext = l > 4 ? en->d_name + l - 4 : "";
        int ok = !strcmp(ext, ".c") || !strcmp(ext, ".h") || !strcmp(ext, ".md") ||
                 !strcmp(ext, ".py") || !strcmp(ext, ".sh") || !strcmp(ext, ".txt") || !strcmp(ext, ".json");
        if (!ok) continue;
        snprintf(e->recent[e->nrecent++], sizeof e->recent[0], "%s/%s", root, en->d_name);
    }
    closedir(d);
    for (int i = 1; i < e->nrecent; i++)
        for (int j = i; j > 0 && strcmp(e->recent[j - 1], e->recent[j]) > 0; j--) {
            char t[128];
            snprintf(t, sizeof t, "%s", e->recent[j - 1]);
            snprintf(e->recent[j - 1], sizeof e->recent[0], "%s", e->recent[j]);
            snprintf(e->recent[j], sizeof e->recent[0], "%s", t);
        }
}

static void ed_draw_line(DrSurface *d, Edit *e, int idx, int x, int y, int lh, const DrTheme *th, int px) {
    char buf[512];
    snprintf(buf, sizeof buf, "%d", idx + 1);
    int gutter = dr_dpi(40);
    dr_text_center(d, dr_rect(x - gutter, y, gutter - dr_dpi(8), lh), buf, px - 2, DR_REG,
                   dr_col_alpha(dr_col(th->text_hint), e->caret == idx ? 255 : 150), 0);
    const char *s = e->line[idx];
    if (e->show_ws) {
        for (const char *p = s; *p; p++)
            if (*p == ' ' && (p[1] == 0 || p == s)) { /* rien : marques visibles plus bas */ }
    }
    int cx = x;
    while (*s) {
        while (*s == ' ') {
            if (e->show_ws) dr_fill_circle(d, cx + px / 6, y + lh / 2, 1.2f, dr_col_alpha(dr_col(th->text_hint), 120));
            cx += (int)(dr_text_width(" ", px, DR_REG, 0) + .5f);
            s++;
        }
        if (!*s) break;
        const char *w = s;
        while (*w && (isalnum((unsigned char)*w) || *w == '_' || *w == '.' || *w == '#')) w++;
        int kw = 0;
        int wl = (int)(w - s);
        for (int i = 0; KW[i]; i++)
            if ((int)strlen(KW[i]) == wl && !strncmp(KW[i], s, (size_t)wl)) kw = 1;
        char tok[64];
        snprintf(tok, sizeof tok, "%.*s", wl, s);
        DrColor c = dr_col(kw ? th->primary : th->text_primary);
        dr_text_draw(d, cx, y + lh / 2 + (int)(dr_font_ascent(px, DR_REG) - dr_font_capheight(px, DR_REG)) / 2 +
                     (int)(dr_font_capheight(px, DR_REG) * .5f), tok, px, kw ? DR_MED : DR_REG, c, 0);
        cx += (int)(dr_text_width(tok, px, DR_REG, 0) + .5f);
        s = w;
    }
    if (e->caret == idx)
        dr_fill(d, dr_rect(x - dr_dpi(2), y + dr_dpi(3), dr_dpi(2), lh - dr_dpi(6)),
                dr_col_alpha(dr_col(th->primary), 220));
}

static void ed_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Edit *e = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    dr_surface_fill(d, area, dr_col(th->background));
    char t[560];
    const char *base = strrchr(e->path, '/');
    snprintf(t, sizeof t, "%s%s", base ? base + 1 : "Sans titre", e->dirty ? "  -  modifie" : "");
    ak_appbar(&k, t, "code", 1, NULL);
    e->tabs = dr_rect(area.x + ak_d(&k, 12), area.y + ak_d(&k, 60), area.w - ak_d(&k, 24), ak_d(&k, 36));
    ak_chips(&k, e->tabs, ED_TABS, 3, e->tab);
    DrRect body = dr_rect(area.x, e->tabs.y + e->tabs.h + ak_d(&k, 6), area.w,
                          area.y + area.h - (e->tabs.y + e->tabs.h + ak_d(&k, 6)));
    dr_surface_push_clip(d, body);
    int lh = ak_d(&k, 20), px = AK_SP(13);
    e->nrow = 0;
    if (e->tab == 0) {
        int content = e->nline * lh + ak_d(&k, 8);
        int first = (int)e->sc.offset / lh;
        int yy = body.y + (e->top = first) * 0;
        for (int i = first; i < e->nline && (i - first) * lh < body.h + lh; i++) {
            DrRect r = dr_rect(body.x, yy, body.w, lh);
            if (i >= first && (i - first) < 14) {
                if (e->caret == i) dr_blend(d, r, dr_col_alpha(dr_col(th->primary), 22));
                ed_draw_line(d, e, i, body.x + ak_d(&k, 46), yy, lh, th, px);
            }
            if (e->nrow < 14) e->rows[e->nrow++] = r;
            yy += lh;
        }
        dr_scroller_set_bounds(&e->sc, 0, content > body.h ? content - body.h : 0);
        dr_scrollbars(d, body, &e->sc, now);
    } else if (e->tab == 1) {
        int yy = body.y - (int)e->sc.offset;
        for (int i = 0; i < e->nrecent; i++) {
            DrRect r = dr_rect(body.x, yy, body.w, ak_d(&k, 52));
            e->rows[e->nrow++] = r;
            const char *b = strrchr(e->recent[i], '/');
            dr_list_row(d, r, "description", b ? b + 1 : e->recent[i], e->recent[i], NULL, 3, NULL, th, 0);
            yy += r.h;
        }
        if (!e->nrecent)
            dr_text_center(d, dr_rect(body.x, yy, body.w, ak_d(&k, 48)),
                           "aucun source dans DROID_FILES_ROOT", AK_SP(DR_TYPE_SCALE_BODY2), DR_REG,
                           dr_col(th->text_hint), 0);
        dr_scroller_set_bounds(&e->sc, 0, 0);
    } else {
        int yy = body.y - (int)e->sc.offset + ak_d(&k, 4);
        static const char *TOOLS[4] = { "Marquer les espaces", "Tabulations en 4 espaces",
                                        "Retirer les fins de ligne", "Enregistrer" };
        for (int i = 0; i < 4; i++) {
            DrRect r = dr_rect(body.x, yy, body.w, ak_d(&k, 52));
            e->tools[i] = r;
            const char *ic = i == 0 ? (e->show_ws ? "check_circle" : "radio_button_unchecked")
                           : i == 1 ? (e->tab_spaces ? "check_circle" : "radio_button_unchecked")
                           : i == 2 ? "content_cut" : "save";
            dr_list_row(d, r, ic, TOOLS[i], i == 3 ? "reecrit le fichier a l'identique" : NULL, NULL, 0,
                        NULL, th, 0);
            yy += r.h;
        }
        yy += ak_d(&k, 8);
        dr_text_center(d, dr_rect(body.x, yy, body.w, ak_d(&k, 40)), e->status, AK_SP(DR_TYPE_SCALE_CAPTION),
                       DR_REG, dr_col(th->text_secondary), 0);
        dr_scroller_set_bounds(&e->sc, 0, 0);
    }
    dr_surface_pop_clip(d);
    dr_fill(d, dr_rect(area.x, area.y + area.h - ak_d(&k, 22), area.w, ak_d(&k, 22)),
            dr_col_alpha(dr_col(th->surface_alt), 255));
    dr_text_center(d, dr_rect(area.x + ak_d(&k, 12), area.y + area.h - ak_d(&k, 22), area.w - ak_d(&k, 24), ak_d(&k, 22)),
                   e->status, AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col(th->text_hint), 0);
    if (e->toast_t > 0) {
        dr_snackbar(d, area, e->toast, dr_clampf(e->toast_t / 2.4f, 0, 1), th);
        e->toast_t -= 1 / 60.f;
    }
    (void)t;
}

static int ed_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Edit *ed = a->ud;
    if (e->type == DR_EV_DOWN) { dr_scroller_drag_start(&ed->sc, now); return 1; }
    if (e->type == DR_EV_MOVE) { dr_scroller_drag_to(&ed->sc, e->dy, now); return 1; }
    if (e->type == DR_EV_UP || e->type == DR_EV_CANCEL) { dr_scroller_fling(&ed->sc, e->vy); return 1; }
    if (e->type != DR_EV_TAP) return 0;
    int x = (int)e->x, y = (int)e->y;
    int t = ak_chips_hit(NULL, ed->tabs, ED_TABS, 3, x, y);
    if (t >= 0) { ed->tab = t; ed->sc.offset = 0; return 1; }
    if (ed->tab == 2) {
        for (int i = 0; i < 4; i++) {
            if (!dr_rect_contains(ed->tools[i], x, y)) continue;
            if (i == 0) ed->show_ws ^= 1;
            else if (i == 1) ed->tab_spaces ^= 1;
            else if (i == 2) {
                int n = 0;
                for (int j = 0; j < ed->nline; j++) {
                    char *l = ed->line[j];
                    size_t z = strlen(l);
                    while (z && l[z - 1] == ' ') { l[--z] = 0; n++; }
                }
                ed->dirty = 1;
                snprintf(ed->toast, sizeof ed->toast, "%d espace(s) retire(s) - penser a enregistrer", n);
                ed->toast_t = 2.4f;
            } else {
                FILE *f = fopen(ed->path, "w");
                if (!f) { snprintf(ed->status, sizeof ed->status, "ecriture refusee"); return 1; }
                for (int j = 0; j < ed->nline; j++) fprintf(f, "%s\n", ed->line[j]);
                fclose(f);
                ed->dirty = 0;
                snprintf(ed->status, sizeof ed->status, "enregistre : %s", ed->path);
            }
            return 1;
        }
        return 0;
    }
    for (int i = 0; i < ed->nrow; i++) {
        if (!dr_rect_contains(ed->rows[i], x, y)) continue;
        if (ed->tab == 1) { ed_open(ed, ed->recent[i]); ed->tab = 0; }
        else ed->caret = i + ed->top;
        return 1;
    }
    (void)now;
    (void)area;
    return 0;
}

static void ed_tick(DrAppInst *a, float now) {
    Edit *e = a->ud;
    dr_scroller_update(&e->sc, now);
    int lh = dr_dpi(20);
    if (e->sc.offset / lh >= e->nline) e->sc.offset = 0;
}

static int ed_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Edit *e = calloc(1, sizeof *e);
    a->ud = e;
    dr_scroller_init(&e->sc, 0, 0);
    ed_scan(e);
    const char *f = env_or("DROID_EDIT_FILE", NULL);
    if (!f || ed_open(e, f) != 0) {
        if (e->nrecent) ed_open(e, e->recent[0]);
        else snprintf(e->status, sizeof e->status, "aucun fichier ouvert");
    }
    return 0;
}
static void ed_destroy(DrAppInst *a) {
    Edit *e = a->ud;
    if (!e) return;
    ed_close(e);
    free(e);
    a->ud = NULL;
}

/* =====================================================================
 * 2. Depot Git
 * ===================================================================== */
typedef struct {
    int   tab;                     /* 0 statut 1 journal 2 diffuses 3 commande */
    int   nres;
    char  repo[256];
    char  branch[64], ahead[32];
    char  msg[64];
    char  toast[96]; float toast_t;
    DrProc status, log, diff;
    DrScroller sc;
    DrRect  tabs, acts[4], rows[10];
    int     nrow;
    int     pending;               /* 1 = relancer status quand le fils rend la main */
} GitApp;

static const char *GT_TABS[4] = { "Statut", "Journal", "Diff", "Commande" };
static const char *GT_MSG[4] = { "Correction du rendu", "Mise a jour des jetons",
                                 "Nettoyage des commentaires", "Nouvelle application" };

static void gt_start(GitApp *g, int which) {
    DrProc *p = which == 0 ? &g->status : which == 1 ? &g->log : &g->diff;
    dr_proc_stop(p);
    if (which == 0) dr_proc_start(p, "git", "-C", g->repo, "status", "--short", "--branch", NULL);
    else if (which == 1) dr_proc_start(p, "git", "-C", g->repo, "log", "--oneline", "--decorate", "-25", NULL);
    else dr_proc_start(p, "git", "-C", g->repo, "diff", "--stat", NULL);
}

static void gt_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    GitApp *g = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    dr_surface_fill(d, area, dr_col(th->background));
    char t[300];
    snprintf(t, sizeof t, "%s", g->branch[0] ? g->branch : "depot");
    ak_appbar(&k, t, "layers", 0, NULL);
    g->tabs = dr_rect(area.x + ak_d(&k, 12), area.y + ak_d(&k, 60), area.w - ak_d(&k, 24), ak_d(&k, 40));
    ak_chips(&k, g->tabs, GT_TABS, 4, g->tab);
    DrProc *cur = g->tab == 0 ? &g->status : g->tab == 1 ? &g->log : g->tab == 2 ? &g->diff : NULL;
    DrRect body = dr_rect(area.x, g->tabs.y + g->tabs.h + ak_d(&k, 4), area.w,
                          area.y + area.h - (g->tabs.y + g->tabs.h + ak_d(&k, 4)) - ak_d(&k, 64));
    dr_surface_push_clip(d, body);
    int lh = ak_d(&k, 44), yy = body.y - (int)g->sc.offset, content = 0;
    g->nrow = 0;
    if (g->tab == 3) {
        DrRect r = dr_rect(body.x + ak_d(&k, 16), yy, body.w - ak_d(&k, 32), ak_d(&k, 64));
        dr_fill_rrect_aa(d, r, dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->surface_alt), 255));
        dr_text_draw_clipped(d, dr_rect(r.x + ak_d(&k, 10), r.y + ak_d(&k, 8), r.w - ak_d(&k, 20), r.h - ak_d(&k, 12)),
                             "git -C <depot> status --short --branch", AK_SP(13), DR_REG,
                             dr_col(th->text_primary), DR_ALIGN_LEFT, 1.4f, 4, true);
        yy += r.h + ak_d(&k, 10);
        snprintf(t, sizeof t, "dossier : %s", g->repo);
        dr_text_center(d, dr_rect(body.x, yy, body.w, ak_d(&k, 22)), t, AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG,
                       dr_col(th->text_hint), 0);
        yy += ak_d(&k, 28);
        const char *log = g->status.log[0] ? g->status.log : "(aucune sortie)";
        dr_text_draw_clipped(d, dr_rect(body.x + ak_d(&k, 16), yy, body.w - ak_d(&k, 32), body.h + (int)g->sc.offset),
                             log, AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(th->text_secondary), DR_ALIGN_LEFT,
                             1.55f, 400, false);
        content = (int)(strlen(log) / 30 + 4) * ak_d(&k, 18);
    } else {
        const char *log = cur && cur->log[0] ? cur->log : (cur && cur->missing ? "binaire `git` absent de l'image" : "(vide)");
        int n = 0;
        for (const char *p = log; *p && n < 10; n++) { p = strchr(p, '\n'); if (!p) break; p++; }
        char line[200];
        const char *p = log;
        for (int i = 0; i < n; i++) {
            const char *nl = strchr(p, '\n');
            int len = nl ? (int)(nl - p) : (int)strlen(p);
            snprintf(line, sizeof line, "%.*s", len > 190 ? 190 : len, p);
            DrRect r = dr_rect(body.x, yy, body.w, lh);
            g->rows[g->nrow++] = r;
            const char *ic = "description";
            DrColor c = dr_col(th->text_primary);
            if (g->tab == 0) {
                if (!strncmp(line, "## ", 3)) { ic = "layers"; snprintf(g->branch, sizeof g->branch, "%s", line + 3); }
                else if (line[0] == 'M' || line[0] == 'A' || line[0] == '?') ic = line[0] == '?' ? "add" : "edit";
                if (line[0] == 'M') c = dr_col(th->warning);
                else if (line[0] == 'D') c = dr_col(th->error);
            } else if (g->tab == 1) ic = "schedule";
            else ic = "diff" ;
            dr_fill(d, dr_rect(r.x + ak_d(&k, 16), yy, ak_d(&k, 3), lh), dr_col_alpha(c, 190));
            dr_icon_draw_in(d, ic, dr_rect(r.x + ak_d(&k, 28), yy + (lh - ak_d(&k, 20)) / 2, ak_d(&k, 20), ak_d(&k, 20)),
                            dr_col_alpha(dr_col(th->text_secondary), 220));
            dr_text_center(d, dr_rect(r.x + ak_d(&k, 58), yy, r.w - ak_d(&k, 74), lh), line, AK_SP(13), DR_REG, c, 0);
            yy += lh;
            if (!nl) { p += strlen(p); break; }
            p = nl + 1;
        }
        content = n * lh + ak_d(&k, 10);
    }
    dr_scroller_set_bounds(&g->sc, 0, content > body.h ? content - body.h : 0);
    dr_scrollbars(d, body, &g->sc, now);
    dr_surface_pop_clip(d);

    /* barre d'actions : rafraichir / stagger / committer / pousser            */
    DrRect bar = dr_rect(area.x, area.y + area.h - ak_d(&k, 60), area.w, ak_d(&k, 60));
    dr_fill(d, bar, dr_col(th->surface));
    static const char *ACT[4] = { "refresh", "content_paste", "done", "upload" };
    static const char *ACTL[4] = { "Relire", "Stager", "Committer", "Pousser" };
    int aw = bar.w / 4;
    for (int i = 0; i < 4; i++) {
        DrRect r = dr_rect(bar.x + i * aw, bar.y, aw, bar.h);
        g->acts[i] = r;
        int hot = i == g->nres;
        if (hot) dr_blend(d, r, dr_col_alpha(dr_col(th->primary), 30));
        dr_icon_draw_in(d, ACT[i], dr_rect(r.x + (r.w - ak_d(&k, 22)) / 2, r.y + ak_d(&k, 8),
                        ak_d(&k, 22), ak_d(&k, 22)), dr_col(hot ? th->primary : th->text_secondary));
        dr_text_center(d, dr_rect(r.x, r.y + ak_d(&k, 32), r.w, ak_d(&k, 20)), ACTL[i],
                       AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col(hot ? th->primary : th->text_secondary), 0);
    }
    if (g->toast_t > 0) {
        dr_snackbar(d, area, g->toast, dr_clampf(g->toast_t / 2.4f, 0, 1), th);
        g->toast_t -= 1 / 60.f;
    }
}

static int gt_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    GitApp *g = a->ud;
    if (e->type == DR_EV_DOWN) { dr_scroller_drag_start(&g->sc, now); return 1; }
    if (e->type == DR_EV_MOVE) { dr_scroller_drag_to(&g->sc, e->dy, now); return 1; }
    if (e->type == DR_EV_UP || e->type == DR_EV_CANCEL) { dr_scroller_fling(&g->sc, e->vy); return 1; }
    if (e->type != DR_EV_TAP) return 0;
    int x = (int)e->x, y = (int)e->y;
    int t = ak_chips_hit(NULL, g->tabs, GT_TABS, 4, x, y);
    if (t >= 0) {
        g->tab = t;
        g->sc.offset = 0;
        if (t < 3) gt_start(g, t);
        return 1;
    }
    for (int i = 0; i < 4; i++) {
        if (!dr_rect_contains(g->acts[i], x, y)) continue;
        g->nres = i;
        if (i == 0) { gt_start(g, 0); gt_start(g, 1); gt_start(g, 2); }
        else if (i == 1) dr_proc_start(&g->status, "git", "-C", g->repo, "add", "-A", NULL);
        else if (i == 2) {
            g->msg[0] ? 0 : snprintf(g->msg, sizeof g->msg, "%s", GT_MSG[0]);
            dr_proc_start(&g->status, "git", "-C", g->repo, "commit", "-m", g->msg, NULL);
        } else dr_proc_start(&g->status, "git", "-C", g->repo, "push", NULL);
        g->pending = 1;
        snprintf(g->toast, sizeof g->toast, i == 1 ? "git add -A" : i == 2 ? "git commit -m \"%s\"" :
                 i == 3 ? "git push" : "relecture du depot", i == 2 ? g->msg : "");
        g->toast_t = 2.4f;
        if (i == 2) {
            int n = (int)(strlen(g->msg) - 1) % (int)(sizeof GT_MSG / sizeof GT_MSG[0]);
            snprintf(g->msg, sizeof g->msg, "%s", GT_MSG[(n + 1) % (int)(sizeof GT_MSG / sizeof GT_MSG[0])]);
        }
        return 1;
    }
    for (int i = 0; i < g->nrow; i++)
        if (dr_rect_contains(g->rows[i], x, y)) {
            g->tab = 2;
            gt_start(g, 2);
            return 1;
        }
    (void)area;
    return 0;
}

static void gt_tick(DrAppInst *a, float now) {
    GitApp *g = a->ud;
    dr_scroller_update(&g->sc, now);
    dr_proc_pump(&g->status);
    dr_proc_pump(&g->log);
    dr_proc_pump(&g->diff);
    if (g->pending && g->status.done) {
        g->pending = 0;
        gt_start(g, 0);
    }
}

static int gt_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    GitApp *g = calloc(1, sizeof *g);
    a->ud = g;
    const char *r = env_or("DROID_GIT_REPO", NULL);
    if (!r) r = env_or("DROID_FILES_ROOT", ".");
    snprintf(g->repo, sizeof g->repo, "%s", r);
    snprintf(g->msg, sizeof g->msg, "%s", GT_MSG[0]);
    dr_scroller_init(&g->sc, 0, 0);
    gt_start(g, 0);
    gt_start(g, 1);
    return 0;
}
static void gt_destroy(DrAppInst *a) {
    GitApp *g = a->ud;
    if (!g) return;
    dr_proc_stop(&g->status);
    dr_proc_stop(&g->log);
    dr_proc_stop(&g->diff);
    free(g);
    a->ud = NULL;
}

/* =====================================================================
 * 3. Moniteur systeme (htop)
 * ===================================================================== */
#define HIST 64
typedef struct { char comm[24]; int pid; float cpu; long rss_kb; char state; } Proc;
typedef struct {
    float cpu[4], cpu_hist[HIST], mem_pct, swap_pct;
    double load[3];
    unsigned long long prev_total, prev_idle;
    int   ncpu, hist_n, sel, killed;
    Proc  procs[12];
    int   nprocs;
    char  model[64];
    char  toast[96]; float toast_t;
    DrScroller sc;
    DrRect  rows[12], confirm[2];
    int     nrow;
    float   acc;
} Top;

static int proc_read(int pid, Proc *p) {
    char path[64], buf[512];
    snprintf(path, sizeof path, "/proc/%d/stat", pid);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    if (!fgets(buf, sizeof buf, f)) { fclose(f); return -1; }
    fclose(f);
    char *q = strrchr(buf, ')');
    if (!q) return -1;
    p->state = q[1] == ' ' ? q[2] : q[1];
    unsigned long long ut = 0, st = 0, start = 0, rss_pages = 0;
    /* champs 14..22 apres la fermeture du parenthese : utime stime cutime cstime
       priority nice numthreads itrealvalue starttime vsize rss               */
    /* apres la parenthese fermante, le premier champ lu est le n°3 (state) :
       utime = 14, stime = 15, rss = 24  ->  11 sauts, 2 lectures, 8 sauts, 1 lecture */
    if (sscanf(q + 2,
               "%*d %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu"
               " %*u %*u %*d %*d %*d %*d %*d %*d %llu",
               &ut, &st, &rss_pages) < 3) return -1;
    (void)start;
    p->rss_kb = (long)(rss_pages * (unsigned long long)(sysconf(_SC_PAGESIZE) > 0 ? sysconf(_SC_PAGESIZE) : 4096) / 1024ULL);
    p->cpu = (double)(ut + st) / (double)sysconf(_SC_CLK_TCK);
    snprintf(p->comm, sizeof p->comm, "%.*s", (int)(q - buf - 1), buf + 1);
    return 0;
}

static void top_refresh(Top *t) {
    static unsigned long long prev[512];
    static int prevpid[512], nprev;
    DIR *d = opendir("/proc");
    unsigned long long total = 0, idle = 0;
    {
        FILE *f = fopen("/proc/stat", "r");
        char buf[512];
        if (f && fgets(buf, sizeof buf, f)) {
            unsigned long long v[10] = { 0 };
            int k = sscanf(buf, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                           &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
            for (int i = 0; i < k && i < 8; i++) total += v[i];
            idle = v[3] + v[4];
        }
        if (f) fclose(f);
    }
    if (t->prev_total && total > t->prev_total) {
        double dt = (double)(total - t->prev_total), di = (double)(idle - t->prev_idle);
        float pct = dt > 0 ? (float)(100.0 * (dt - di) / dt) : 0.f;
        t->cpu[0] = dr_clampf(pct, 0, 100);
        for (int i = HIST - 1; i > 0; i--) t->cpu_hist[i] = t->cpu_hist[i - 1];
        t->cpu_hist[0] = t->cpu[0];
        if (t->hist_n < HIST) t->hist_n++;
    }
    t->prev_total = total;
    t->prev_idle = idle;
    int cur[512], nc = 0;
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) && nc < 512) {
            int pid = atoi(e->d_name);
            if (pid <= 0) continue;
            cur[nc++] = pid;
        }
        closedir(d);
    }
    for (int i = 1; i < nc; i++)
        for (int j = i; j > 0 && cur[j - 1] > cur[j]; j--) { int x = cur[j - 1]; cur[j - 1] = cur[j]; cur[j] = x; }
    double hz = (double)sysconf(_SC_CLK_TCK);
    t->nprocs = 0;
    double best[12] = { 0 };
    for (int i = 0; i < nc; i++) {
        Proc p;
        if (proc_read(cur[i], &p) != 0) continue;
        int prev_i = -1;
        for (int j = 0; j < nprev; j++) if (prevpid[j] == cur[i]) { prev_i = j; break; }
        double dt = prev_i >= 0 ? (double)p.cpu - (double)prev[prev_i] : 0.0;
        prev[prev_i >= 0 ? prev_i : (nprev < 512 ? nprev : 0)] = (unsigned long long)(p.cpu * hz);
        if (nprev < 512 && prev_i < 0) { prevpid[nprev] = cur[i]; nprev++; }
        if (t->nprocs < 12) {
            int at = t->nprocs++;
            t->procs[at] = p;
            t->procs[at].cpu = (float)(dt < 0 ? 0 : dt);
            best[at] = dt;
            for (int j = at; j > 0 && best[j - 1] < best[j]; j--) {
                Proc tp = t->procs[j - 1]; t->procs[j - 1] = t->procs[j]; t->procs[j] = tp;
                double tb = best[j - 1]; best[j - 1] = best[j]; best[j] = tb;
            }
        }
    }
    {
        FILE *f = fopen("/proc/meminfo", "r");
        char key[32];
        long long v;
        long long tot = 0, avail = 0, stot = 0, sfree = 0;
        while (f && fscanf(f, "%31[^:]: %lld kB", key, &v) == 2) {
            if (!strcmp(key, "MemTotal")) tot = v;
            else if (!strcmp(key, "MemAvailable")) avail = v;
            else if (!strcmp(key, "SwapTotal")) stot = v;
            else if (!strcmp(key, "SwapFree")) sfree = v;
        }
        if (f) fclose(f);
        t->mem_pct = tot > 0 ? (float)(100.0 * (double)(tot - avail) / (double)tot) : 0.f;
        t->swap_pct = stot > 0 ? (float)(100.0 * (double)(stot - sfree) / (double)stot) : 0.f;
    }
    {
        FILE *f = fopen("/proc/loadavg", "r");
        double a = 0, b = 0, c = 0;
        if (f) { if (fscanf(f, "%lf %lf %lf", &a, &b, &c) == 3) { t->load[0] = a; t->load[1] = b; t->load[2] = c; } fclose(f); }
    }
    t->ncpu = (int)sysconf(_SC_NPROCESSORS_ONLN);
}

static void top_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Top *t = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    dr_surface_fill(d, area, dr_col(th->background));
    char t2[160];
    snprintf(t2, sizeof t2, "Moniteur  -  %d coeur%s", t->ncpu > 1 ? t->ncpu : 1, t->ncpu > 1 ? "s" : "");
    ak_appbar(&k, t2, "speed", 0, NULL);
    int y = area.y + ak_d(&k, 56);
    /* graphe CPU */
    DrRect g = dr_rect(area.x + ak_d(&k, 12), y + ak_d(&k, 4), area.w - ak_d(&k, 24), ak_d(&k, 76));
    dr_fill_rrect_aa(d, g, dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->surface_alt), 255));
    /* une colonne par echantillon, largeur figee : le graphe ne depend pas du
       nombre d'echantillons deja emmagasines (evite les barres geantes)      */
    float bw = (float)g.w / (float)HIST;
    int bh0 = g.h - ak_d(&k, 30);
    for (int i = 0; i < t->hist_n; i++) {
        float v = dr_clampf(t->cpu_hist[i] / 100.f, 0.f, 1.f);
        int bx = g.x + g.w - (int)ceilf((float)(i + 1) * bw);
        int bh = (int)(bh0 * v);
        if (bh < 0) bh = 0;
        DrRect bar = dr_rect(bx, g.y + g.h - ak_d(&k, 14) - bh, (int)bw, bh);
        dr_fill(d, bar, dr_col_alpha(dr_col(th->primary), (uint8_t)(90 + 140 * v)));
    }
    dr_line(d, g.x, g.y + g.h - ak_d(&k, 14), g.x + g.w, g.y + g.h - ak_d(&k, 14), 1.f,
            dr_col_alpha(dr_col(th->divider), 160));
    snprintf(t2, sizeof t2, "CPU %.0f %%   MEM %.0f %%   %.2f %.2f %.2f", t->cpu[0], t->mem_pct,
             t->load[0], t->load[1], t->load[2]);
    dr_text_center(d, dr_rect(g.x + ak_d(&k, 8), g.y + ak_d(&k, 2), g.w - ak_d(&k, 16), ak_d(&k, 20)), t2,
                   AK_SP(DR_TYPE_SCALE_CAPTION), DR_MED, dr_col(th->text_primary), .3f);
    DrRect mb = dr_rect(g.x + ak_d(&k, 8), g.y + g.h - ak_d(&k, 10), g.w - ak_d(&k, 16), ak_d(&k, 4));
    dr_fill_rrect(d, mb, 2.f, dr_col_alpha(dr_col(th->outline), 130));
    DrRect mf = mb;
    mf.w = (int)(mb.w * t->mem_pct / 100.f);
    dr_fill_rrect(d, mf, 2.f, dr_col(th->success));
    y += g.h + ak_d(&k, 10);
    /* en-tete de liste */
    dr_fill(d, dr_rect(area.x + ak_d(&k, 12), y, area.w - ak_d(&k, 24), 1), dr_col_alpha(dr_col(th->divider), 255));
    y += 1;
    DrRect body = dr_rect(area.x, y, area.w, area.y + area.h - y - ak_d(&k, 4));
    dr_text_center(d, dr_rect(body.x + ak_d(&k, 16), body.y, ak_d(&k, 60), ak_d(&k, 26)), "PID",
                   AK_SP(DR_TYPE_SCALE_CAPTION), DR_MED, dr_col(th->text_hint), .5f);
    ak_label_clip(d, dr_rect(body.x + ak_d(&k, 70), body.y, body.w - ak_d(&k, 200), ak_d(&k, 26)), "PROCESSUS",
                  AK_SP(DR_TYPE_SCALE_CAPTION), DR_MED, dr_col(th->text_hint), DR_ALIGN_LEFT, .5f);
    dr_text_center(d, dr_rect(body.x + body.w - ak_d(&k, 128), body.y, ak_d(&k, 56), ak_d(&k, 26)), "CPU",
                   AK_SP(DR_TYPE_SCALE_CAPTION), DR_MED, dr_col(th->text_hint), .5f);
    dr_text_center(d, dr_rect(body.x + body.w - ak_d(&k, 70), body.y, ak_d(&k, 62), ak_d(&k, 26)), "MEM",
                   AK_SP(DR_TYPE_SCALE_CAPTION), DR_MED, dr_col(th->text_hint), .5f);
    body.y += ak_d(&k, 26);
    body.h -= ak_d(&k, 26);
    dr_surface_push_clip(d, body);
    int lh = ak_d(&k, 34), yy = body.y - (int)t->sc.offset;
    t->nrow = 0;
    for (int i = 0; i < t->nprocs; i++) {
        DrRect r = dr_rect(body.x, yy, body.w, lh);
        if (t->nrow < 12) t->rows[t->nrow++] = r;
        if (t->sel == i) dr_blend(d, r, dr_col_alpha(dr_col(th->primary), 40));
        snprintf(t2, sizeof t2, "%d", t->procs[i].pid);
        dr_text_center(d, dr_rect(body.x + ak_d(&k, 16), yy, ak_d(&k, 60), lh), t2, AK_SP(12), DR_REG,
                       dr_col(th->text_secondary), 0);
        ak_label_clip(d, dr_rect(body.x + ak_d(&k, 70), yy, body.w - ak_d(&k, 200), lh), t->procs[i].comm,
                      AK_SP(13), DR_MED, dr_col(th->text_primary), DR_ALIGN_LEFT, 0);
        snprintf(t2, sizeof t2, "%.1f%%", t->procs[i].cpu * 100.f);
        DrColor cc = t->procs[i].cpu > .5f ? dr_col(th->warning) : dr_col(th->text_secondary);
        dr_text_center(d, dr_rect(body.x + body.w - ak_d(&k, 128), yy, ak_d(&k, 56), lh), t2, AK_SP(12), DR_MED, cc, 0);
        snprintf(t2, sizeof t2, "%ld Mo", t->procs[i].rss_kb / 1024);
        dr_text_center(d, dr_rect(body.x + body.w - ak_d(&k, 70), yy, ak_d(&k, 62), lh), t2, AK_SP(12), DR_REG,
                       dr_col(th->text_secondary), 0);
        yy += lh;
    }
    dr_scroller_set_bounds(&t->sc, 0, t->nprocs * lh > body.h ? t->nprocs * lh - body.h : 0);
    dr_scrollbars(d, body, &t->sc, now);
    dr_surface_pop_clip(d);
    if (t->sel >= 0 && t->sel < t->nprocs) {
        DrRect bar = dr_rect(area.x, area.y + area.h - ak_d(&k, 52), area.w, ak_d(&k, 52));
        dr_fill(d, bar, dr_col(th->surface));
        snprintf(t2, sizeof t2, "%s (%d)  -  etat %c", t->procs[t->sel].comm, t->procs[t->sel].pid,
                 t->procs[t->sel].state ? t->procs[t->sel].state : '?');
        ak_label_clip(d, dr_rect(bar.x + ak_d(&k, 12), bar.y, bar.w - ak_d(&k, 190), bar.h), t2,
                      AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(th->text_secondary), DR_ALIGN_LEFT, 0);
        for (int i = 0; i < 2; i++) {
            DrRect r = dr_rect(bar.x + bar.w - ak_d(&k, 176) + i * ak_d(&k, 88), bar.y + ak_d(&k, 8),
                               ak_d(&k, 84), ak_d(&k, 36));
            t->confirm[i] = r;
            dr_text_center(d, r, i ? "Fermer le fil" : "Tuer (SIGTERM)", AK_SP(DR_TYPE_SCALE_BUTTON), DR_MED,
                           dr_col(i ? th->text_secondary : th->error), 0);
        }
    }
    if (t->toast_t > 0) {
        dr_snackbar(d, area, t->toast, dr_clampf(t->toast_t / 2.4f, 0, 1), th);
        t->toast_t -= 1 / 60.f;
    }
}

static int top_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Top *t = a->ud;
    if (e->type == DR_EV_DOWN) { dr_scroller_drag_start(&t->sc, now); return 1; }
    if (e->type == DR_EV_MOVE) { dr_scroller_drag_to(&t->sc, e->dy, now); return 1; }
    if (e->type == DR_EV_UP || e->type == DR_EV_CANCEL) { dr_scroller_fling(&t->sc, e->vy); return 1; }
    if (e->type != DR_EV_TAP) return 0;
    int x = (int)e->x, y = (int)e->y;
    if (t->sel >= 0) {
        if (dr_rect_contains(t->confirm[0], x, y) || dr_rect_contains(t->confirm[1], x, y)) {
            int sig = dr_rect_contains(t->confirm[1], x, y) ? SIGTERM : SIGKILL;
            int pid = t->procs[t->sel].pid;
            if (pid > 1 && kill(pid, sig) == 0) {
                snprintf(t->toast, sizeof t->toast, "signal %d envoye a %d", sig, pid);
                top_refresh(t);
            } else snprintf(t->toast, sizeof t->toast, "signal refuse (droits ?)");
            t->toast_t = 2.4f;
            t->sel = -1;
            return 1;
        }
    }
    for (int i = 0; i < t->nrow; i++)
        if (dr_rect_contains(t->rows[i], x, y)) { t->sel = (t->sel == i) ? -1 : i; return 1; }
    t->sel = -1;
    (void)area;
    return 0;
}

static void top_tick(DrAppInst *a, float now) {
    Top *t = a->ud;
    dr_scroller_update(&t->sc, now);
    t->acc += 1 / 60.f;
    if (t->acc >= 1.f) { t->acc = 0; top_refresh(t); }
}

static int top_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Top *t = calloc(1, sizeof *t);
    a->ud = t;
    t->sel = -1;
    dr_scroller_init(&t->sc, 0, 0);
    top_refresh(t);
    top_refresh(t);
    return 0;
}
static void top_destroy(DrAppInst *a) { free(a->ud); a->ud = NULL; }

/* ------------------------------------------------------------ registres --- */
const DrAppDef droid_edit_appdef = {
    .id = "com.droid.edit", .label = "Éditeur", .icon = "code", .bg = 0x101418,
    .create = ed_create, .destroy = ed_destroy, .draw = ed_draw, .event = ed_event, .tick = ed_tick,
};
const DrAppDef droid_git_appdef = {
    .id = "com.droid.git", .label = "Dépôts", .icon = "layers", .bg = 0x121212,
    .create = gt_create, .destroy = gt_destroy, .draw = gt_draw, .event = gt_event, .tick = gt_tick,
};
const DrAppDef droid_top_appdef = {
    .id = "com.droid.top", .label = "Moniteur", .icon = "speed", .bg = 0x0d1117,
    .create = top_create, .destroy = top_destroy, .draw = top_draw, .event = top_event, .tick = top_tick,
};
