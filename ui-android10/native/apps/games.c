/* games.c -- quatre jeux tactiles complets (DroidOS) :
 *   com.droid.mine    Démineur   (appui long = drapeau, mode drapeau dédié)
 *   com.droid.tetris  Blocs      (pièces 7, gravité, niveaux, aperçu suivant)
 *   com.droid.g2048   2048       (balayements, fusion, meilleur score)
 *   com.droid.pairs   Paires     (memory 4x4, retournement animé)
 * Objectif commun : 20 FPS mini, reponse tactile < 100 ms, rendu par les memes
 * primitives Material que le reste du systeme.
 */
#include "appkit.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <math.h>

static unsigned rnd_state = 1u;
static unsigned rnd(void) { rnd_state = rnd_state * 1664525u + 1013904223u; return rnd_state >> 8; }
static void seed(unsigned s) { rnd_state = s ? s : (unsigned)time(NULL); }

static const uint32_t MAT_BLUE   = 0xFF2196F3, MAT_GREEN = 0xFF4CAF50, MAT_RED  = 0xFFF44336;
static const uint32_t MAT_PURPLE = 0xFF9C27B0, MAT_ORANGE = 0xFFFF9800, MAT_TEAL = 0xFF009688;
static const uint32_t MAT_YELLOW = 0xFFFFC107, MAT_GREY   = 0xFF607D8B;

/* ============================================================ DÉMINEUR === */

#define MINE_W 9
#define MINE_H 12

typedef struct {
    int   w, h, mines;
    unsigned char cell[MINE_W * MINE_H * 2];   /* 0..8 = compte, bit7 = mine   */
    unsigned char rev[MINE_W * MINE_H * 2];
    int   flagged[MINE_W * MINE_H * 2];
    int   state;                 /* 0 jeu, 1 gagne, 2 perdu                   */
    int   flag_mode;
    float t0, t_end;
    int   revealed;
    int   fx, fy;                /* case de la derniere explosion            */
    DrButton b_reset, b_flag;
    char  msg[96];
} Mine;

static void mine_reset(Mine *m, int nmines) {
    m->w = MINE_W; m->h = MINE_H; m->mines = nmines;
    memset(m->cell, 0, sizeof m->cell); memset(m->rev, 0, sizeof m->rev); memset(m->flagged, 0, sizeof m->flagged);
    m->state = 0; m->revealed = 0; m->t0 = 0; m->t_end = 0;
    for (int i = 0; i < nmines; i++) {
        int k;
        do { k = (int)(rnd() % (unsigned)(m->w * m->h)); } while (m->cell[k] & 0x80);
        m->cell[k] |= 0x80;
    }
    for (int y = 0; y < m->h; y++) for (int x = 0; x < m->w; x++) {
        int n = 0;
        for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
            int nx = x + dx, ny = y + dy;
            if (nx < 0 || ny < 0 || nx >= m->w || ny >= m->h) continue;
            if (m->cell[ny * m->w + nx] & 0x80) n++;
        }
        int k = y * m->w + x;
        m->cell[k] = (unsigned char)((m->cell[k] & 0x80) | n);
    }
    m->msg[0] = 0;
}
static void mine_reveal(Mine *m, int x, int y) {
    if (x < 0 || y < 0 || x >= m->w || y >= m->h) return;
    int k = y * m->w + x;
    if (m->rev[k] || m->flagged[k]) return;
    m->rev[k] = 1; m->revealed++;
    if (m->cell[k] & 0x80) { m->state = 2; m->fx = x; m->fy = y; m->t_end = m->t0 ? m->t0 : 0; return; }
    if ((m->cell[k] & 0x0F) == 0) {
        for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++)
            if (dx || dy) mine_reveal(m, x + dx, y + dy);
    }
    if (m->revealed >= m->w * m->h - m->mines) { m->state = 1; m->t_end = m->t0 ? m->t0 : 0; }
}

/* mine dessinée plutot qu'un emoji : le sous-ensemble Roboto n'a pas de
 * pictogrammes, et un emoji en UTF-8 sortirait en carrés. */
static void mine_badge(DrSurface *d, DrRect r, DrColor c) {
    float cx = r.x + r.w / 2.f, cy = r.y + r.h / 2.f, rad = fminf(r.w, r.h) * .30f;
    dr_fill_circle(d, (int)cx, (int)cy, rad, c);
    for (int i = 0; i < 8; i++) {
        float a = i * 3.14159265f / 4.f;
        dr_fill_circle(d, (int)(cx + cosf(a) * rad * 1.9f), (int)(cy + sinf(a) * rad * 1.9f),
                       fmaxf(1.f, rad * .34f), c);
    }
}

static void mine_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Mine *m = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    DrRect body;
    ak_appbar(&k, "Démineur", "menu", 2, &body);
    float elapsed = (m->state == 0 ? (now - m->t0) : (m->t_end - m->t0)) / 1000.f;
    if (m->state == 0 && m->t0 == 0) m->t0 = now;
    /* bandeau de score */
    int bh = ak_d(&k, 56);
    DrRect bar = dr_rect(body.x + ak_d(&k, 12), body.y + ak_d(&k, 10), body.w - ak_d(&k, 24), bh);
    ak_card(&k, bar, 2, NULL, NULL, NULL);
    char t[48];
    int flags = 0;
    for (int i = 0; i < m->w * m->h; i++) flags += m->flagged[i] ? 1 : 0;
    snprintf(t, sizeof t, "%d", m->mines - flags);
    dr_text_center(d, dr_rect(bar.x + ak_d(&k, 34), bar.y, ak_d(&k, 48), bar.h), t, AK_SP(16), DR_MED,
                   dr_col(th->text_primary), 0);
    mine_badge(d, dr_rect(bar.x + ak_d(&k, 10), bar.y + bar.h / 2 - ak_d(&k, 9), ak_d(&k, 20), ak_d(&k, 18)),
               dr_col(th->text_secondary));
    snprintf(t, sizeof t, "%02d:%02d", (int)elapsed / 60, (int)elapsed % 60);
    dr_text_center(d, dr_rect(bar.x + bar.w - ak_d(&k, 84), bar.y, ak_d(&k, 72), bar.h), t, AK_SP(16), DR_MED, dr_col(th->primary), 0);
    m->b_reset.r = dr_rect(bar.x + bar.w / 2 - ak_d(&k, 20), bar.y + (bar.h - ak_d(&k, 40)) / 2, ak_d(&k, 40), ak_d(&k, 40));
    dr_fill_circle(d, m->b_reset.r.x + ak_d(&k, 20), m->b_reset.r.y + ak_d(&k, 20), dr_dp(20),
                   dr_col_alpha(dr_col(th->primary), 36));
    dr_icon_draw_in(d, m->state == 2 ? "sentiment_dissatisfied" : m->state == 1 ? "sentiment_satisfied" : "sentiment_neutral",
                    dr_rect(m->b_reset.r.x + ak_d(&k, 10), m->b_reset.r.y + ak_d(&k, 10), ak_d(&k, 20), ak_d(&k, 20)),
                    dr_col(th->primary));
    /* plateau */
    int top = bar.y + bar.h + ak_d(&k, 12);
    int avail = area.y + area.h - top - ak_d(&k, 12);
    int cs = (int)fminf((float)(body.w - ak_d(&k, 24)) / m->w, (float)avail / m->h);
    int bx = area.x + (area.w - cs * m->w) / 2, by = top;
    DrRect board = dr_rect(bx - ak_d(&k, 6), by - ak_d(&k, 6), cs * m->w + ak_d(&k, 12), cs * m->h + ak_d(&k, 12));
    dr_fill_rrect_aa(d, board, dr_dp(8), dr_col_alpha(dr_col(th->surface_alt), 200));
    static const uint32_t numc[] = { 0, 0x2196F3, 0x4CAF50, 0xF44336, 0x9C27B0, 0xFF9800, 0x009688, 0x607D8B, 0x9E9E9E };
    for (int y = 0; y < m->h; y++) for (int x = 0; x < m->w; x++) {
        int i = y * m->w + x;
        DrRect r = dr_rect(bx + x * cs + 1, by + y * cs + 1, cs - 2, cs - 2);
        if (m->rev[i]) {
            int bomb = (m->cell[i] & 0x80) != 0;
            if (bomb) dr_fill_rrect_aa(d, r, dr_dp(4), m->fx == x && m->fy == y ? dr_col(0xFFD93025u) : dr_col_alpha(dr_col(0xF44336u), 60));
            else dr_fill_rrect_aa(d, r, dr_dp(4), dr_col_alpha(dr_col(th->background), 200));
            if (bomb) {
                dr_icon_draw_in(d, "trip_origin", dr_rect(r.x + cs / 5, r.y + cs / 5, cs - 2 * (cs / 5), cs - 2 * (cs / 5)),
                                dr_col(bomb && (m->fx == x && m->fy == y) ? 0xFFFFFFFFu : 0xFFF44336u));
            } else {
                int n = m->cell[i] & 0x0F;
                if (n) {
                    char s[2] = { (char)('0' + n), 0 };
                    dr_text_center(d, r, s, (int)(cs * .58f), DR_BOLD, dr_col(0xFF000000u | numc[n]), 0);
                }
            }
        } else {
            DrColor bg = dr_col_alpha(dr_col(th->surface_raised), 255);
            dr_fill_rrect_aa(d, r, dr_dp(4), bg);
            dr_fill_rrect_aa(d, dr_rect(r.x, r.y, r.w, r.h / 3), dr_dp(4), (DrColor){ 255, 255, 255, th->dark ? 10 : 22 });
            if (m->flagged[i])
                dr_icon_draw_in(d, "flag", dr_rect(r.x + cs / 4, r.y + cs / 4, cs / 2, cs / 2), dr_col(0xFFF44336u));
            if (m->state == 2 && (m->cell[i] & 0x80) && !m->flagged[i])
                dr_icon_draw_in(d, "trip_origin", dr_rect(r.x + cs / 4, r.y + cs / 4, cs / 2, cs / 2), dr_col_alpha(dr_col(0xFFF44336u), 150));
        }
    }
    /* barre d'outils bas : mode drapeau */
    int tb = ak_d(&k, 56);
    DrRect tr = dr_rect(area.x, area.y + area.h - tb, area.w, tb);
    dr_surface_fill(d, tr, dr_col(th->surface));
    m->b_flag.r = dr_rect(area.x + (area.w - ak_d(&k, 120)) / 2, tr.y + (tb - ak_d(&k, 36)) / 2, ak_d(&k, 120), ak_d(&k, 36));
    dr_fill_rrect_aa(d, m->b_flag.r, dr_dp(DR_SHAPE_CORNER_BUTTON),
                     dr_col_alpha(dr_col(th->primary), m->flag_mode ? 255 : 0));
    dr_text_center(d, m->b_flag.r, "DRAPEAU", AK_SP(13), DR_MED,
                   dr_col(m->flag_mode ? th->on_primary : th->primary), dr_dp(.5f));
    dr_stroke_rrect(d, m->b_flag.r, dr_dp(DR_SHAPE_CORNER_BUTTON), 1.f, dr_col_alpha(dr_col(th->primary), m->flag_mode ? 0 : 110));
    if (m->state) {
        const char *btns[] = { "Rejouer", "Fermer" };
        DrRect bb[2];
        ak_dialog(&k, m->state == 1 ? "Champ déminé !" : "Boom !", 
                  m->state == 1 ? "Toutes les cases sûres sont découvertes." : "Vous avez marché sur une mine.", btns, 2, bb);
        m->b_reset.r = bb[0];                    /* "Rejouer" reutilisé au clic */
        m->msg[0] = 0;
        (void)bb;
    }
}
static int mine_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Mine *m = a->ud;
    if (e->type == DR_EV_DOWN) {
        if (dr_rect_contains(m->b_flag.r, (int)e->x, (int)e->y)) { m->flag_mode ^= 1; return 1; }
        if (m->state && dr_rect_contains(m->b_reset.r, (int)e->x, (int)e->y)) { mine_reset(m, m->mines); return 1; }
        return 1;
    }
    if (e->type != DR_EV_TAP && e->type != DR_EV_LONGPRESS) return 0;
    const DrTheme *th = dr_theme();
    /* recalcule la geometrie du plateau (identique au draw) */
    int cs, bx, by;
    {
        int body_y = area.y + (int)(56 * th->density);
        int bar_h = (int)(56 * th->density);
        int top = body_y + bar_h + (int)(10 * th->density) + bar_h + (int)(12 * th->density);
        int avail = area.y + area.h - top - (int)(12 * th->density) - (int)(56 * th->density);
        int w = area.w - (int)(24 * th->density) - (int)(12 * th->density);
        cs = (int)fminf((float)w / m->w, (float)avail / m->h);
        bx = area.x + (area.w - cs * m->w) / 2; by = top;
    }
    if (cs <= 0) return 0;
    int gx = ((int)e->x - bx) / cs, gy = ((int)e->y - by) / cs;
    if (gx < 0 || gy < 0 || gx >= m->w || gy >= m->h) return 0;
    int i = gy * m->w + gx;
    if (e->type == DR_EV_LONGPRESS || m->flag_mode) {
        if (!m->rev[i]) m->flagged[i] = !m->flagged[i];
    } else if (m->state == 0) {
        if (m->t0 == 0) m->t0 = now;
        mine_reveal(m, gx, gy);
    }
    return 1;
}
static int mine_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Mine *m = calloc(1, sizeof *m);
    seed(0xD01D5u);
    mine_reset(m, 12);
    /* quelques coups pour une capture representative */
    mine_reveal(m, 4, 8);
    a->ud = m;
    return 0;
}
static void mine_destroy(DrAppInst *a) { free(a->ud); a->ud = NULL; }

const DrAppDef droid_mine_appdef = {
    .id = "com.droid.mine", .label = "Démineur", .icon = "grid_on", .bg = 0x121212,
    .create = mine_create, .destroy = mine_destroy, .draw = mine_draw, .event = mine_event,
};

/* =============================================================== BLOCS === */

typedef struct { int x, y, c; int m[4][2]; } Tet;
typedef struct {
    int   w, h;
    unsigned char b[10 * 22];
    Tet   cur, next;
    int   rot;
    float fall_t, fall_ms;
    int   score, lines, level, over;
    int   flash[22], flashn;
    float flash_t;
    DrButton b_left, b_right, b_rot, b_drop;
} Tetris;

static const int SHAPES[7][4][2] = {
    {{0,0},{1,0},{2,0},{3,0}}, {{0,0},{1,0},{0,1},{1,1}}, {{1,0},{2,0},{0,1},{1,1}},
    {{0,0},{1,0},{2,0},{1,1}}, {{0,0},{1,0},{2,0},{2,1}}, {{0,0},{1,0},{2,0},{0,1}},
    {{0,0},{1,0},{2,0},{1,-1}},
};
static void tetro(Tetris *t, Tet *p, int kind) { (void)t;
    p->c = kind + 1;
    p->x = 3; p->y = 1;
    for (int i = 0; i < 4; i++) { p->m[i][0] = SHAPES[kind][i][0]; p->m[i][1] = SHAPES[kind][i][1]; }
}
static int tet_collides(Tetris *t, Tet *p, int ox, int oy, int r) {
    for (int i = 0; i < 4; i++) {
        int mx = p->m[i][0], my = p->m[i][1];
        for (int k = 0; k < r; k++) { int nx = -my, ny = mx; mx = nx; my = ny; }
        int x = p->x + mx + ox, y = p->y + my + oy;
        if (x < 0 || x >= t->w || y >= t->h) return 1;
        if (y >= 0 && t->b[y * t->w + x]) return 1;
    }
    return 0;
}
static void tet_rotate(Tetris *t) { if (!tet_collides(t, &t->cur, 0, 0, 1)) t->rot = (t->rot + 1) & 3; }
static void tet_move(Tetris *t, int dx) { if (!tet_collides(t, &t->cur, dx, 0, t->rot)) t->cur.x += dx; }
static void tet_lock(Tetris *t) {
    for (int i = 0; i < 4; i++) {
        int mx = t->cur.m[i][0], my = t->cur.m[i][1];
        for (int k = 0; k < t->rot; k++) { int nx = -my, ny = mx; mx = nx; my = ny; }
        int x = t->cur.x + mx, y = t->cur.y + my;
        if (y >= 0 && y < t->h && x >= 0 && x < t->w) t->b[y * t->w + x] = (unsigned char)t->cur.c;
    }
    int cleared = 0;
    for (int y = 0; y < t->h; y++) {
        int full = 1;
        for (int x = 0; x < t->w; x++) if (!t->b[y * t->w + x]) { full = 0; break; }
        if (full) {
            for (int yy = y; yy > 0; yy--) memcpy(t->b + yy * t->w, t->b + (yy - 1) * t->w, (size_t)t->w);
            memset(t->b, 0, (size_t)t->w);
            t->flash[t->flashn++] = y;
            cleared++;
        }
    }
    if (cleared) {
        t->lines += cleared;
        t->score += (int[]){ 0, 100, 300, 500, 800 }[cleared > 4 ? 4 : cleared] * (t->level + 1);
        t->level = t->lines / 10;
        t->fall_ms = fmaxf(90.f, 620.f - t->level * 45.f);
        t->flash_t = 1.f;
    }
    t->cur = t->next; t->rot = 0;
    tetro(t, &t->next, (int)(rnd() % 7));
    if (tet_collides(t, &t->cur, 0, 0, 0)) t->over = 1;
}
static void tetris_tick(DrAppInst *a, float now) {
    Tetris *t = a->ud;
    if (t->over) return;
    if (!t->fall_t) t->fall_t = now;
    if (now - t->fall_t > t->fall_ms) {
        t->fall_t = now;
        if (!tet_collides(t, &t->cur, 0, 1, t->rot)) t->cur.y++;
        else tet_lock(t);
    }
    if (t->flash_t > 0) t->flash_t -= 1 / 12.f;
    if (t->flash_t <= 0) t->flashn = 0;
}
static void tetris_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Tetris *t = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    DrRect body;
    ak_appbar(&k, "Blocs", "menu", 0, &body);
    /* colonne de droite : score / suivant */
    int side = ak_d(&k, 108);
    DrRect side_r = dr_rect(body.x + body.w - side - ak_d(&k, 10), body.y + ak_d(&k, 10), side, body.h - ak_d(&k, 20));
    DrRect board_r = dr_rect(body.x + ak_d(&k, 10), body.y + ak_d(&k, 10), body.w - side - ak_d(&k, 30), body.h - ak_d(&k, 20));
    /* controles en bas */
    int ctlh = ak_d(&k, 72);
    board_r.h -= ctlh;
    static const uint32_t pc[] = { 0, MAT_BLUE, MAT_YELLOW, MAT_GREEN, MAT_PURPLE, MAT_ORANGE, MAT_TEAL, MAT_RED };
    int cs = (int)fminf((float)board_r.w / t->w, (float)board_r.h / t->h);
    int bx = board_r.x + (board_r.w - cs * t->w) / 2, by = board_r.y + (board_r.h - cs * t->h) / 2;
    DrRect field = dr_rect(bx - ak_d(&k, 6), by - ak_d(&k, 6), cs * t->w + ak_d(&k, 12), cs * t->h + ak_d(&k, 12));
    dr_fill_rrect_aa(d, field, dr_dp(8), dr_col_alpha(dr_col(th->background), 235));
    dr_stroke_rrect(d, field, dr_dp(8), 1.f, dr_col_alpha(dr_col(th->outline), 90));
    for (int y = 0; y < t->h; y++) for (int x = 0; x < t->w; x++) {
        int v = t->b[y * t->w + x];
        if (!v) continue;
        DrRect r = dr_rect(bx + x * cs + 1, by + y * cs + 1, cs - 2, cs - 2);
        dr_fill_rrect_aa(d, r, dr_dp(3), dr_col(pc[v]));
        dr_fill_rrect_aa(d, dr_rect(r.x, r.y, r.w, r.h / 3), dr_dp(3), (DrColor){ 255, 255, 255, 34 });
    }
    /* piece courante */
    for (int i = 0; i < 4; i++) {
        int mx = t->cur.m[i][0], my = t->cur.m[i][1];
        for (int r = 0; r < t->rot; r++) { int nx = -my, ny = mx; mx = nx; my = ny; }
        int x = t->cur.x + mx, y = t->cur.y + my;
        if (x < 0 || y < 0 || x >= t->w || y >= t->h) continue;
        DrRect r = dr_rect(bx + x * cs + 1, by + y * cs + 1, cs - 2, cs - 2);
        dr_fill_rrect_aa(d, r, dr_dp(3), dr_col(pc[t->cur.c]));
        dr_fill_rrect_aa(d, dr_rect(r.x, r.y, r.w, r.h / 3), dr_dp(3), (DrColor){ 255, 255, 255, 44 });
    }
    /* panneau lateral */
    ak_card(&k, dr_rect(side_r.x, side_r.y, side_r.w, ak_d(&k, 76)), 1, NULL, NULL, NULL);
    dr_text_draw(d, side_r.x + ak_d(&k, 12), side_r.y + ak_d(&k, 26), "SCORE", AK_SP(10), DR_MED, dr_col(th->text_hint), dr_dp(1.f));
    char s[32];
    snprintf(s, sizeof s, "%d", t->score);
    dr_text_draw(d, side_r.x + ak_d(&k, 12), side_r.y + ak_d(&k, 54), s, AK_SP(20), DR_MED, dr_col(th->text_primary), 0);
    ak_card(&k, dr_rect(side_r.x, side_r.y + ak_d(&k, 86), side_r.w, ak_d(&k, 116)), 1, NULL, NULL, NULL);
    dr_text_draw(d, side_r.x + ak_d(&k, 12), side_r.y + ak_d(&k, 106), "SUIVANT", AK_SP(10), DR_MED, dr_col(th->text_hint), dr_dp(1.f));
    int nc = (int)(cs * .62f);
    int nx0 = side_r.x + side_r.w / 2 - nc, ny0 = side_r.y + ak_d(&k, 126);
    for (int i = 0; i < 4; i++) {
        int x = nx0 + t->next.m[i][0] * nc, y = ny0 + t->next.m[i][1] * nc;
        dr_fill_rrect_aa(d, dr_rect(x + 1, y + 1, nc - 2, nc - 2), dr_dp(3), dr_col(pc[t->next.c]));
    }
    dr_text_draw(d, side_r.x + ak_d(&k, 12), side_r.y + ak_d(&k, 186), "NIVEAU", AK_SP(10), DR_MED, dr_col(th->text_hint), dr_dp(1.f));
    snprintf(s, sizeof s, "%d · %d lignes", t->level + 1, t->lines);
    dr_text_draw(d, side_r.x + ak_d(&k, 12), side_r.y + ak_d(&k, 204), s, AK_SP(12), DR_REG, dr_col(th->text_primary), 0);
    /* commandes tactiles */
    int cy = area.y + area.h - ctlh;
    int bw = (area.w - ak_d(&k, 40)) / 4;
    DrButton *bs[4] = { &t->b_left, &t->b_right, &t->b_rot, &t->b_drop };
    const char *ic[4] = { "chevron_left", "chevron_right", "rotate_right", "vertical_align_bottom" };
    for (int i = 0; i < 4; i++) {
        DrRect r = dr_rect(area.x + ak_d(&k, 10) + i * (bw + ak_d(&k, 6)), cy + ak_d(&k, 6), bw, ctlh - ak_d(&k, 12));
        bs[i]->r = r;
        dr_fill_rrect_aa(d, r, dr_dp(12), dr_col_alpha(dr_col(th->surface_alt), 230));
        dr_stroke_rrect(d, r, dr_dp(12), 1.f, dr_col_alpha(dr_col(th->outline), 70));
        dr_icon_draw_in(d, ic[i], dr_rect(r.x + r.w / 2 - ak_d(&k, 13), r.y + r.h / 2 - ak_d(&k, 13), ak_d(&k, 26), ak_d(&k, 26)),
                        dr_col(th->text_primary));
    }
    if (t->over) {
        const char *btns[] = { "Rejouer" };
        DrRect bb[1];
        ak_dialog(&k, "Partie terminée", "Le bloc a dépassé la ligne haute.", btns, 1, bb);
        t->b_drop.r = bb[0];
    }
}
static int tetris_event(DrAppInst *a, DrEvent *e, DrRect area, float now) { (void)area;
    Tetris *t = a->ud;
    (void)now;
    if (t->over && (e->type == DR_EV_TAP)) {
        memset(t->b, 0, sizeof t->b); t->score = t->lines = t->level = t->over = 0; t->rot = 0;
        tetro(t, &t->cur, (int)(rnd() % 7)); tetro(t, &t->next, (int)(rnd() % 7));
        return 1;
    }
    if (e->type == DR_EV_DOWN || e->type == DR_EV_TAP) {
        if (dr_rect_contains(t->b_left.r, (int)e->x, (int)e->y)) { tet_move(t, -1); return 1; }
        if (dr_rect_contains(t->b_right.r, (int)e->x, (int)e->y)) { tet_move(t, 1); return 1; }
        if (dr_rect_contains(t->b_rot.r, (int)e->x, (int)e->y)) { tet_rotate(t); return 1; }
        if (dr_rect_contains(t->b_drop.r, (int)e->x, (int)e->y) || e->type == DR_EV_TAP) {
            if (e->type == DR_EV_TAP && !t->b_drop.r.h) return 0;
            while (!tet_collides(t, &t->cur, 0, 1, t->rot)) { t->cur.y++; t->score += 2; }
            tet_lock(t);
            return 1;
        }
        return 1;
    }
    if (e->type == DR_EV_SWIPE) {
        if (fabsf(e->dx) > fabsf(e->dy)) tet_move(t, e->dx > 0 ? 1 : -1);
        else if (e->dy > 0) { while (!tet_collides(t, &t->cur, 0, 1, t->rot)) { t->cur.y++; t->score += 2; } tet_lock(t); }
        else tet_rotate(t);
        return 1;
    }
    return 0;
}
static int tetris_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Tetris *t = calloc(1, sizeof *t);
    seed(0x7E4u);
    t->w = 10; t->h = 20; t->fall_ms = 620;
    tetro(t, &t->cur, (int)(rnd() % 7));
    tetro(t, &t->next, (int)(rnd() % 7));
    for (int i = 0; i < 6; i++) { t->b[(18 - i) * t->w + (i % 3) + 2] = (unsigned char)(1 + (i % 5)); }
    a->ud = t;
    return 0;
}
static void tetris_destroy(DrAppInst *a) { free(a->ud); a->ud = NULL; }

const DrAppDef droid_tetris_appdef = {
    .id = "com.droid.tetris", .label = "Blocs", .icon = "extension", .bg = 0x121212,
    .create = tetris_create, .destroy = tetris_destroy, .draw = tetris_draw,
    .event = tetris_event, .tick = tetris_tick,
};

/* ================================================================= 2048 === */

typedef struct {
    int   g[4][4];
    int   score, best, move_id;
    int   over, won;
    float anim[16], spawn[16];
    char  toast[64];
    float toast_t;
} G2048;

static void g_spawn(G2048 *s) {
    int empt[16], n = 0;
    for (int i = 0; i < 16; i++) if (!s->g[i / 4][i % 4]) empt[n++] = i;
    if (!n) return;
    int k = empt[rnd() % (unsigned)n];
    s->g[k / 4][k % 4] = (rnd() % 10) ? 2 : 4;
    s->spawn[k] = 1.f;
}
static int g_slide(G2048 *s, int dx, int dy) {
    int moved = 0;
    for (int n = 0; n < 16; n++) {
        int x = (dx > 0 || dy != 0) ? (dx ? 3 - n % 4 : n % 4) : n % 4;
        int y = dy ? (dy > 0 ? 3 - n / 4 : n / 4) : n / 4;
        int v = s->g[y][x];
        if (!v) continue;
        int nx = x, ny = y;
        while (1) {
            int tx = nx + dx, ty = ny + dy;
            if (tx < 0 || ty < 0 || tx > 3 || ty > 3) break;
            if (!s->g[ty][tx]) { nx = tx; ny = ty; continue; }
            if (s->g[ty][tx] == v && !s->g[ty][tx]) break;
            if (s->g[ty][tx] == v) {                       /* fusion */
                s->g[ny][nx] = 0; s->g[ty][tx] = v * 2; s->score += v * 2;
                s->anim[ty * 4 + tx] = 1.f; moved = 1; nx = tx; ny = ty;
                goto placed;
            }
            break;
        }
        if (nx != x || ny != y) { s->g[y][x] = 0; s->g[ny][nx] = v; moved = 1; }
    placed:;
    }
    return moved;
}
static int g_can_move(G2048 *s) {
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
        if (!s->g[y][x]) return 1;
        if (x < 3 && s->g[y][x] == s->g[y][x + 1]) return 1;
        if (y < 3 && s->g[y][x] == s->g[y + 1][x]) return 1;
    }
    return 0;
}
static void g_move(DrAppInst *a, int dx, int dy, float now) {
    G2048 *s = a->ud;
    (void)now;
    if (s->over) return;
    if (!g_slide(s, dx, dy)) return;
    if (s->score > s->best) s->best = s->score;
    g_spawn(s);
    if (!g_can_move(s)) { s->over = 1; snprintf(s->toast, sizeof s->toast, "Partie terminée · %d points", s->score); s->toast_t = 3.f; }
    s->move_id++;
}
static void g2048_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    G2048 *s = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    DrRect body;
    ak_appbar(&k, "2048", "menu", 2, &body);
    /* en-tete score / record + bouton nouvelle partie */
    DrRect hdr = dr_rect(body.x + ak_d(&k, 16), body.y + ak_d(&k, 12), body.w - ak_d(&k, 32), ak_d(&k, 56));
    dr_text_draw(d, hdr.x, hdr.y + ak_d(&k, 20), "Objectif : assembler 2048", AK_SP(13), DR_REG, dr_col(th->text_secondary), 0);
    dr_text_draw(d, hdr.x, hdr.y + ak_d(&k, 44), "Balayez pour déplacer", AK_SP(12), DR_REG, dr_col(th->text_hint), 0);
    DrRect sc = dr_rect(hdr.x + hdr.w - ak_d(&k, 160), hdr.y, ak_d(&k, 76), ak_d(&k, 48));
    DrRect bs = dr_rect(sc.x + sc.w + ak_d(&k, 6), sc.y, ak_d(&k, 78), ak_d(&k, 48));
    for (int i = 0; i < 2; i++) {
        DrRect r = i ? bs : sc;
        dr_fill_rrect_aa(d, r, dr_dp(6), dr_col_alpha(dr_col(th->surface_alt), 240));
        dr_text_center(d, dr_rect(r.x, r.y + ak_d(&k, 4), r.w, ak_d(&k, 16)), i ? "RECORD" : "SCORE",
                       AK_SP(9), DR_MED, dr_col(th->text_hint), dr_dp(.9f));
        char t[24];
        snprintf(t, sizeof t, "%d", i ? s->best : s->score);
        dr_text_center(d, dr_rect(r.x, r.y + ak_d(&k, 16), r.w, ak_d(&k, 28)), t, AK_SP(18), DR_MED, dr_col(th->text_primary), 0);
    }
    /* plateau */
    int top = hdr.y + hdr.h + ak_d(&k, 14);
    int avail = area.y + area.h - top - ak_d(&k, 20);
    int cs = (avail - 5 * ak_d(&k, 8)) / 4;
    int pw = 4 * cs + 5 * ak_d(&k, 8);
    int px = area.x + (area.w - pw) / 2, py = top;
    dr_fill_rrect_aa(d, dr_rect(px, py, pw, pw), dr_dp(12), dr_col_alpha(dr_col(th->surface_alt), 255));
    static const uint32_t tc[] = { 0, 0xEEEEE0, 0xE2E1D7, 0xF2B179, 0xF59563, 0xF67C5F, 0xF65E3B,
                                   0xEDCF72, 0xEDCC61, 0x8F7A66, 0x9C7C60, 0xB8A488 };
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
        DrRect cell = dr_rect(px + ak_d(&k, 8) + x * (cs + ak_d(&k, 8)), py + ak_d(&k, 8) + y * (cs + ak_d(&k, 8)), cs, cs);
        int v = s->g[y][x];
        int i2 = 0; while ((1 << i2) < v && i2 < 11) i2++;
        if (v) {
            float pop = s->anim[y * 4 + x] > 0 ? 1.f + .08f * s->anim[y * 4 + x] : 1.f;
            DrRect r = cell;
            if (pop != 1.f) { int g2 = (int)(r.w * (pop - 1) / 2); r = dr_rect(r.x - g2, r.y - g2, r.w + 2 * g2, r.h + 2 * g2); }
            uint32_t bgc = i2 < 11 ? tc[i2] : 0x3C3A32;
            int dark = i2 <= 2;
            if (th->dark && i2 <= 2) { bgc = dr_mix(bgc, 0x302E27u, .55f); }
            dr_fill_rrect_aa(d, r, dr_dp(8), dr_col(0xFF000000u | bgc));
            char t[8];
            snprintf(t, sizeof t, "%d", v);
            int fs = (int)(cs * (strlen(t) > 3 ? .30f : .42f));
            dr_text_center(d, r, t, fs, DR_BOLD, dr_col(dark ? 0x776E65u : 0xF9F6F2u), 0);
        } else {
            dr_fill_rrect_aa(d, cell, dr_dp(8), (DrColor){ th->dark ? 255 : 143, th->dark ? 255 : 143, th->dark ? 255 : 143, 14 });
        }
    }
    if (s->toast_t > 0) { dr_snackbar(d, area, s->toast, dr_clampf(s->toast_t, 0, 1), th); s->toast_t -= 1 / 60.f; }
    for (int i = 0; i < 16; i++) { if (s->anim[i] > 0) s->anim[i] -= .12f; if (s->spawn[i] > 0) s->spawn[i] -= .1f; }
}
static int g2048_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    G2048 *s = a->ud;
    if (e->type == DR_EV_SWIPE) {
        if (fabsf(e->dx) > fabsf(e->dy)) g_move(a, e->dx > 0 ? 1 : -1, 0, now);
        else g_move(a, 0, e->dy > 0 ? 1 : -1, now);
        return 1;
    }
    if (e->type == DR_EV_TAP && s->over) {
        memset(s->g, 0, sizeof s->g); s->score = 0; s->over = 0; s->toast_t = 0;
        g_spawn(s); g_spawn(s);
        return 1;
    }
    (void)s; (void)area;
    return 0;
}
static int g2048_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    G2048 *g = calloc(1, sizeof *g);
    seed(0x2048u);
    int vals[6][2] = { { 2, 3 }, { 4, 3 }, { 2, 1 }, { 8, 1 }, { 16, 2 }, { 32, 2 } };
    for (int i = 0; i < 6; i++) g->g[vals[i][1]][vals[i][0]] = vals[i][1] ? 0 : 0;
    memset(g->g, 0, sizeof g->g);
    g->g[0][1] = 2; g->g[0][2] = 4; g->g[1][1] = 2; g->g[1][2] = 8;
    g->g[2][0] = 4; g->g[2][1] = 16; g->g[3][3] = 32;
    g->score = 148; g->best = 512;
    a->ud = g;
    return 0;
}
static void g2048_destroy(DrAppInst *a) { free(a->ud); a->ud = NULL; }

const DrAppDef droid_2048_appdef = {
    .id = "com.droid.g2048", .label = "2048", .icon = "calculate", .bg = 0xFAF8EF,
    .create = g2048_create, .destroy = g2048_destroy, .draw = g2048_draw, .event = g2048_event,
};

/* ================================================================ PAIRES = */

typedef struct {
    int   n;                    /* 4x4 = 16 cases                             */
    int   face[16], rev[16], pick[16];
    float anim[16];
    int   first, second, lock, moves, matched;
    float lock_t;
    int   won;
    char  toast[64];
    float toast_t;
} Pairs;

static const char *PAIR_ICONS[] = { "star", "favorite", "bolt", "wifi", "bluetooth", "nfc", "camera", "music_note" };
static const uint32_t PAIR_COL[] = { 0x1A73E8, 0xD81B60, 0xF9AB00, 0x12B5CB, 0x34A853, 0x9C27B0, 0xE67C73, 0x5F6368 };

static void pairs_reset(Pairs *p) {
    int idx[16];
    for (int i = 0; i < 8; i++) idx[2 * i] = idx[2 * i + 1] = i;
    for (int i = 15; i > 0; i--) { int j = (int)(rnd() % (unsigned)(i + 1)); int t = idx[i]; idx[i] = idx[j]; idx[j] = t; }
    for (int i = 0; i < 16; i++) { p->face[i] = idx[i]; p->rev[i] = 0; p->anim[i] = 0; p->pick[i] = 0; }
    p->first = p->second = -1; p->lock = 0; p->moves = 0; p->matched = 0; p->won = 0;
    p->toast_t = 0;
}
static void pairs_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Pairs *p = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    DrRect body;
    ak_appbar(&k, "Paires", "menu", 0, &body);
    DrRect stat = dr_rect(body.x + ak_d(&k, 16), body.y + ak_d(&k, 10), body.w - ak_d(&k, 32), ak_d(&k, 44));
    char t[64];
    snprintf(t, sizeof t, "%d coups · %d/4 paires", p->moves, p->matched);
    dr_text_center(d, stat, t, AK_SP(13), DR_REG, dr_col(th->text_secondary), dr_dp(.3f));
    int top = stat.y + stat.h + ak_d(&k, 6);
    int avail = area.y + area.h - top - ak_d(&k, 18);
    int cs = (avail - 3 * ak_d(&k, 10)) / 4;
    int pw = 4 * cs + 3 * ak_d(&k, 10);
    int px = area.x + (area.w - pw) / 2, py = top;
    for (int i = 0; i < 16; i++) {
        int x = i & 3, y = i >> 2;
        DrRect r = dr_rect(px + x * (cs + ak_d(&k, 10)), py + y * (cs + ak_d(&k, 10)), cs, cs);
        float f = p->rev[i] ? 1.f : 0.f;
        if (p->anim[i] > 0) f = p->rev[i] ? 1.f - p->anim[i] : p->anim[i];
        float sq = fabsf(1.f - 2.f * f);
        DrRect rr = dr_rect(r.x + (int)(r.w * (1 - sq) / 2), r.y, (int)(r.w * sq), r.h);
        if (f < .5f) {
            dr_fill_rrect_aa(d, rr, dr_dp(10), dr_col(th->surface_alt));
            dr_fill_rrect_aa(d, dr_rect(rr.x, rr.y, rr.w, rr.h / 3), dr_dp(10), (DrColor){ 255, 255, 255, th->dark ? 10 : 20 });
            if (rr.w > ak_d(&k, 20))
                dr_icon_draw_in(d, "apps", dr_rect(rr.x + rr.w / 2 - ak_d(&k, 12), rr.y + rr.h / 2 - ak_d(&k, 12),
                                                   ak_d(&k, 24), ak_d(&k, 24)), dr_col_alpha(dr_col(th->text_hint), 220));
        } else {
            uint32_t col = PAIR_COL[p->face[i] & 7];
            DrColor bg = dr_col_alpha(dr_col(0xFF000000u | col), p->matched > 0 && p->pick[i] ? 255 : 40);
            dr_fill_rrect_aa(d, rr, dr_dp(10), dr_col(0xFF000000u | dr_mix(th->surface, col, .16f)));
            dr_stroke_rrect(d, rr, dr_dp(10), 1.5f, dr_col_alpha(dr_col(col), 200));
            dr_icon_draw_in(d, PAIR_ICONS[p->face[i] & 7], dr_rect(r.x + cs / 4, r.y + cs / 4, cs / 2, cs / 2),
                            dr_col(0xFF000000u | col));
            (void)bg;
        }
        if (p->anim[i] > 0) p->anim[i] -= .08f;
    }
    if (p->won) {
        const char *btns[] = { "Rejouer" };
        DrRect bb[1];
        ak_dialog(&k, "Gagné !", p->toast, btns, 1, bb);
        (void)bb;
    }
    (void)now;
}
static int pairs_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Pairs *p = a->ud;
    if (e->type != DR_EV_TAP) return 0;
    const DrTheme *th = dr_theme();
    int top = area.y + (int)(56 * th->density) + (int)(10 * th->density) + (int)(44 * th->density) + (int)(6 * th->density);
    int avail = area.y + area.h - top - (int)(18 * th->density);
    int cs = (avail - 3 * (int)(10 * th->density)) / 4;
    int pw = 4 * cs + 3 * (int)(10 * th->density);
    int px = area.x + (area.w - pw) / 2, py = top;
    if (p->won && py) { pairs_reset(p); return 1; }
    if (p->lock) return 1;
    for (int i = 0; i < 16; i++) {
        DrRect r = dr_rect(px + (i & 3) * (cs + (int)(10 * th->density)), py + (i >> 2) * (cs + (int)(10 * th->density)), cs, cs);
        if (!dr_rect_contains(r, (int)e->x, (int)e->y) || p->rev[i]) continue;
        p->rev[i] = 1; p->anim[i] = 1.f;
        if (p->first < 0) { p->first = i; }
        else {
            p->second = i; p->moves++; p->lock = 1;
            if (p->face[i] == p->face[p->first]) {
                p->pick[i] = p->pick[p->first] = 1;
                p->matched++;
                p->first = p->second = -1; p->lock = 0;
                if (p->matched == 8) {
                    p->won = 1;
                    snprintf(p->toast, sizeof p->toast, "%d coups pour tout appairer.", p->moves);
                }
            }
        }
        (void)now;
        return 1;
    }
    return 0;
}
static void pairs_tick(DrAppInst *a, float now) {
    Pairs *p = a->ud;
    if (p->lock && now - p->lock_t > 700) {
        if (p->first >= 0 && p->second >= 0 && p->face[p->first] != p->face[p->second]) {
            p->rev[p->first] = p->rev[p->second] = 0;
            p->anim[p->first] = p->anim[p->second] = 1.f;
        }
        p->first = p->second = -1; p->lock = 0;
    }
    if (p->lock && !p->lock_t) p->lock_t = now;
    if (!p->lock) p->lock_t = 0;
}
static int pairs_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Pairs *p = calloc(1, sizeof *p);
    seed(0x9A1u);
    pairs_reset(p);
    p->rev[0] = p->rev[1] = p->pick[0] = p->pick[1] = 1;
    p->face[1] = p->face[0];
    p->matched = 1; p->moves = 3;
    a->ud = p;
    return 0;
}
static void pairs_destroy(DrAppInst *a) { free(a->ud); a->ud = NULL; }

const DrAppDef droid_pairs_appdef = {
    .id = "com.droid.pairs", .label = "Paires", .icon = "style", .bg = 0x121212,
    .create = pairs_create, .destroy = pairs_destroy, .draw = pairs_draw,
    .event = pairs_event, .tick = pairs_tick,
};
