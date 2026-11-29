/* ui_home.c -- géométrie et interactions de l'accueil / du tiroir, et vignettes
 * de tâches. Les rectangles sont calcules ici et utilises aussi par le rendu
 * (render_home_layer) : une seule source de verite pour le toucher.
 */
#include "shell.h"
#include "dr_internal.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

extern const char *dshell_page_app(int pg, int i);

DrRect dshell_home_grid(DrShell *s, int *cols, int *rows) {
    DrRect c = dshell_content(s);
    *cols = DR_SYSTEM_UI_HOME_GRID_COLS;
    *rows = 2;
    return dr_rect(c.x + dr_dpi(12), c.y + dr_dpi(56), c.w - dr_dpi(24),
                   (c.h - dr_dpi(56) - DR_HOME_STACK) * 2 / 3);
}
DrRect dshell_search_rect(DrShell *s) {
    DrRect c = dshell_content(s);
    int dot = dr_dpi(DR_SYSTEM_UI_PAGE_DOT);
    int dy2 = c.y + c.h - DR_HOME_STACK + dr_dpi(4);
    (void)dot;
    return dr_rect(c.x + dr_dpi(16), dy2 + dr_dpi(16), c.w - dr_dpi(32), dr_dpi(DR_SYSTEM_UI_SEARCH_PILL_H));
}
DrRect dshell_dock_rect(DrShell *s) {
    DrRect pill = dshell_search_rect(s);
    return dr_rect(dshell_content(s).x + dr_dpi(10), pill.y + pill.h + dr_dpi(10),
                   dshell_content(s).w - dr_dpi(20), dr_dpi(56));
}
int dshell_dock_count(void) {
    int n = 0;
    for (int i = 0; i < dr_app_n(); i++) if (dr_app_dock(i)) n++;
    return n;
}
/* cellule i de la page pg (grille). Utilisee par le rendu ET le hit-test. */
DrRect dshell_home_cell(DrShell *s, int pg, int i, int *idx) {
    int cols, rows;
    DrRect g = dshell_home_grid(s, &cols, &rows);
    DrRect c = dshell_content(s);
    int cw = g.w / cols, chh = g.h / rows;
    (void)c;
    int col = i % cols, row = i / cols;
    if (idx) {
        const char *pkg = dshell_page_app(pg, i);
        *idx = pkg ? dr_app_index_of(pkg) : -1;
    } else if (idx) *idx = -1;
    return dr_rect(g.x + pg * c.w + col * cw, g.y + row * chh, cw, chh);
}

void shell_home_tap(DrShell *s, DrEvent *ev, float now) {
    int cols, rows;
    dshell_home_grid(s, &cols, &rows);
    for (int i = 0; i < cols * rows; i++) {
        int idx;
        DrRect r = dshell_home_cell(s, s->page, i, &idx);
        if (idx < 0) continue;
        if (dr_rect_contains(r, (int)ev->x, (int)ev->y)) {
            dshell_open_app(s, dr_app_pkg(idx));
            return;
        }
    }
    /* dock */
    DrRect dock = dshell_dock_rect(s);
    int n = dshell_dock_count();
    if (n && dr_rect_contains(dock, (int)ev->x, (int)ev->y)) {
        int dw2 = dock.w / n;
        int k = (int)(ev->x - dock.x) / dw2;
        int j = 0;
        for (int i = 0; i < dr_app_n(); i++) {
            if (!dr_app_dock(i)) continue;
            if (j == k) { dshell_open_app(s, dr_app_pkg(i)); return; }
            j++;
        }
    }
    (void)now;
}

void shell_drawer_tap(DrShell *s, DrEvent *ev, float now) {
    DrRect c = dshell_content(s);
    if (s->drawer < .98f) return;
    int pad = dr_dpi(20);
    int f = dr_dpi(44);
    int y0 = c.y + pad + f + dr_dpi(24) + dr_dpi(40);
    int rowh = dr_dpi(48);
    int i = ((int)ev->y - y0 + (int)(-s->dsc.offset)) / rowh;
    if ((int)ev->y < y0) { return; }
    int idx = dr_app_alpha_index(i);
    if (idx >= 0) {
        int isz = dr_dpi(36);
        DrRect r = dr_rect(0, y0 + i * rowh - (int)s->dsc.offset - c.y + c.y, s->w, rowh);
        (void)isz; (void)r;
        dshell_open_app(s, dr_app_pkg(idx));
    }
    (void)now;
}

/* ------------------------------------------------------------- vignettes --- */

DrTask *task_ensure(DrShell *s, int app_idx) {
    for (int i = 0; i < s->ntasks; i++) if (s->tasks[i].app_idx == app_idx) return &s->tasks[i];
    if (s->ntasks >= 6) return NULL;
    DrTask *t = &s->tasks[s->ntasks++];
    memset(t, 0, sizeof *t);
    t->app_idx = app_idx;
    t->stale = 1;
    const DrAppDef *def = dr_app_get(app_idx);
    DrRect c = dshell_content(s);
    t->inst = calloc(1, sizeof(DrAppInst));
    t->inst->def = def;
    t->inst->shell = s;
    t->inst->area = dr_rect(0, 0, c.w, c.h);
    if (def && def->create) def->create(t->inst, NULL, t->inst->area);
    return t;
}

/* Vignette = rendu reel de l'app a 1/3 d'echelle (comme les captures de tache
 * d'Android) ; recalcul seulement quand la tache est marquee stale. */
void shell_render_thumb(DrShell *s, DrTask *t) {
    if (!t || !t->inst || !t->inst->def || !t->inst->def->draw) { t->stale = 0; return; }
    DrRect c = dshell_content(s);
    int tw = c.w / 3, th = c.h / 3;
    if (!t->thumb || t->thumb->w != tw || t->thumb->h != th) {
        dr_surface_free(t->thumb);
        t->thumb = dr_surface_new(tw, th);
    }
    if (!t->thumb) { t->stale = 0; return; }
    dr_surface_clear(t->thumb, dr_premul(dr_col(t->inst->def->bg)));
    DrRect a = dr_rect(0, 0, tw, th);
    t->inst->def->draw(t->inst, t->thumb, a, s->now);
    t->stale = 0;
}
