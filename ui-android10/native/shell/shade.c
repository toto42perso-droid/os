/* shade.c -- SystemUI : panneau de réglages rapides, ombrage de notifications,
 * écran de verrouillage, aperçus des tâches (recents) et menu d'alimentation.
 *
 * Fidélité Android 10 (Q) :
 *   - QS = page plein écran, coins inférieurs arrondis, poignée centrale,
 *     slider de luminosité en haut, tuiles 2 colonnes (icône + 2 lignes +
 *     mini-switch), pied de page power/réglages/compte ;
 *   - tuile active = fond teinté de l'accent + icône accent (comportement Q) ;
 *   - notifications = cartes séparées (pas de "shelf"), en-tête date à gauche,
 *     engrenage à droite, pied « Tout effacer ».
 */
#include "shell.h"
#include "dr_internal.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

/* ------------------------------------------------------------ géométrie --- */

static int qs_top(DrShell *s)          { return dshell_status_rect(s).y + dshell_status_rect(s).h; }
static int qs_tiles_top(DrShell *s)    { return qs_top(s) + dr_dpi(48) + dr_dpi(44); }
/* hauteur de tuile calculee pour que la grille tienne entre l'en-tete et le
 * pied : sur un 16:9 court, les 6 rangees rentrent en retrecissant les tuiles
 * (plutot que de passer sur le pied de panneau).  Plancher a 44dp.          */
static int qs_tile_h(DrShell *s) {
    int rows = (s->ntiles + 1) / 2;
    int gap = dr_dpi(DR_SYSTEM_UI_QS_TILE_GAP);
    int avail = s->h - dshell_nav_rect(s).h - dr_dpi(56) - qs_tiles_top(s) - dr_dpi(12);
    int h = rows > 0 ? (avail - (rows - 1) * gap) / rows : dr_dpi(DR_SYSTEM_UI_QS_TILE_H);
    int want = dr_dpi(DR_SYSTEM_UI_QS_TILE_H);
    if (h > want) h = want;
    if (h < dr_dpi(44)) h = dr_dpi(44);
    return h;
}

/* La grille tient rarement entre l'en-tete et le pied sur un cadre court : le
 * plancher a 44dp de qs_tile_h() la faisait deborder par-dessus le pied de
 * panneau et la barre de navigation (constate sur les captures du volet : la
 * 5e rangee etait a moitie recouverte).  Le pied garde donc sa bande, la grille
 * est bornee a ce qui reste et deroule ce qui ne rentre pas. */
static int qs_band_bottom(DrShell *s) { return s->h - dshell_nav_rect(s).h - dr_dpi(56); }
static int qs_grid_h(DrShell *s) {
    int rows = (s->ntiles + 1) / 2;
    if (rows <= 0) return 0;
    return rows * qs_tile_h(s) + (rows - 1) * dr_dpi(DR_SYSTEM_UI_QS_TILE_GAP);
}
static void qs_sync_scroll(DrShell *s) {
    int avail = qs_band_bottom(s) - qs_tiles_top(s);
    if (avail < dr_dpi(48)) avail = dr_dpi(48);
    float mn = qs_grid_h(s) > avail ? -(float)(qs_grid_h(s) - avail) : 0.f;
    dr_scroller_set_bounds(&s->qsc, mn, 0);
    if (s->qsc.offset > 0.f) s->qsc.offset = 0.f;
    if (s->qsc.offset < mn)  s->qsc.offset = mn;
}

DrRect shell_tile_rect(DrShell *s, int i) {
    int pad = dr_dpi(12), gap = dr_dpi(DR_SYSTEM_UI_QS_TILE_GAP);
    int w = (s->w - 2 * pad - gap) / 2;
    int h = qs_tile_h(s);
    int col = i & 1, row = i >> 1;
    int y = qs_tiles_top(s) + row * (h + gap) + (int)lroundf(s->qsc.offset);
    return dr_rect(pad + col * (w + gap), y, w, h);
}
static DrRect qs_footer_rect(DrShell *s) {
    return dr_rect(0, s->h - dshell_nav_rect(s).h - dr_dpi(56), s->w, dr_dpi(56));
}

/* ------------------------------------------------------------- tuiles --- */

static void draw_tile(DrShell *s, DrSurface *d, int i, float now) {
    DrTile *t = &s->tiles[i];
    DrRect r = shell_tile_rect(s, i);
    float p = dr_tween_value(&t->sw.tw, now);
    if (t->sw.tw.done) p = t->on ? 1.f : 0.f;
    uint32_t off_bg = s->th.qs_tile_off, on_bg = s->th.qs_tile_on;
    uint32_t bg = dr_mix(off_bg, on_bg, p * (s->th.dark ? .28f : .16f));
    if (!s->th.dark) bg = dr_mix(off_bg, on_bg, p * .16f);
    dr_fill_rrect_aa(d, r, dr_dp(DR_SHAPE_CORNER_TILE), dr_col(bg));
    int tall = r.h >= dr_dpi(52);        /* deux lignes, ou une seule si serrees */
    int isz = tall ? dr_dpi(22) : dr_dpi(20);
    DrRect ib = tall ? dr_rect(r.x + dr_dpi(12), r.y + dr_dpi(8), isz, isz)
                    : dr_rect(r.x + dr_dpi(12), r.y + (r.h - isz) / 2, isz, isz);
    DrColor icon_c = (p > .5f) ? dr_col(s->th.qs_tile_on) : dr_col(s->th.text_primary);
    if (s->th.dark && p > .5f) icon_c = dr_col(0xFFE8F0FEu);
    dr_icon_draw_in(d, t->icon, ib, icon_c);
    int swx = r.x + r.w - dr_dpi(46);
    if (tall) {
        /* libelle sous l'icone ; l'etat n'est garde que s'il rentre           */
        int ly = ib.y + isz + dr_dpi(6);
        int two = (ly + dr_dpi(28) <= r.y + r.h);
        if (!two && ly + dr_dpi(16) > r.y + r.h) ly = r.y + r.h - dr_dpi(16);
        dr_text_center(d, dr_rect(r.x + dr_dpi(12), ly, swx - r.x - dr_dpi(16), dr_dpi(16)),
                       t->label, (int)dr_sp(13), DR_MED, dr_col(s->th.text_primary), 0);
        if (two)
            dr_text_center(d, dr_rect(r.x + dr_dpi(12), ly + dr_dpi(14), r.w - dr_dpi(24), dr_dpi(13)),
                           t->on ? t->sub_on : t->sub_off, (int)dr_sp(11), DR_REG,
                           dr_col_alpha(dr_col(s->th.text_secondary), 220), 0);
    } else {
        /* tuile serree : icone + libelle sur la meme ligne, etat en suffixe   */
        int tx = ib.x + isz + dr_dpi(10);
        dr_text_center(d, dr_rect(tx, r.y, swx - tx, r.h), t->label,
                       (int)dr_sp(13), DR_MED, dr_col(s->th.text_primary), 0);
    }
    /* mini switch en bas à droite */
    t->sw.r = dr_rect(r.x + r.w - dr_dpi(42), r.y + r.h - dr_dpi(26), dr_dpi(34), dr_dpi(20));
    dr_switch(d, &t->sw, &s->th, now);
    t->btn.r = r;
}

static void draw_qs_handle(DrSurface *d, int w, int y) {
    int hw = dr_dpi(28), hh = dr_dpi(4);
    dr_fill_rrect_aa(d, dr_rect(w / 2 - hw / 2, y, hw, hh), hh / 2.f, (DrColor){ 255, 255, 255, 80 });
}

void shell_draw_qs(DrShell *s, DrSurface *d, float now) {
    float a = s->qs;
    int top = qs_top(s) - (int)roundf((1.f - a) * (s->h * .5f));
    DrRect panel = dr_rect(0, top, s->w, s->h - top);
    dr_surface_push_clip(d, dr_rect(0, 0, s->w, s->h));
    /* scrim d'arrière-plan */
    dr_surface_blend(d, dr_rect(0, 0, s->w, s->h), (DrColor){ 0, 0, 0, (uint8_t)(150 * a) });
    dr_fill(d, panel, dr_col(s->th.qs_bg));
    draw_qs_handle(d, s->w, top + dr_dpi(6));
    /* en-tête : fermer à gauche, édition à droite */
    int isz = dr_dpi(24), hb = qs_top(s);
    s->qs_close.r   = dr_rect(dr_dpi(4), hb - dr_dpi(2), dr_dpi(44), dr_dpi(44));
    s->qs_edit_btn.r= dr_rect(s->w - dr_dpi(48), hb - dr_dpi(2), dr_dpi(44), dr_dpi(44));
    dr_icon_draw_in(d, "close", dr_rect(s->qs_close.r.x + 10, s->qs_close.r.y + 10, isz, isz), dr_col(s->th.text_primary));
    dr_icon_draw_in(d, "edit",  dr_rect(s->qs_edit_btn.r.x + 10, s->qs_edit_btn.r.y + 10, isz, isz), dr_col(s->th.text_primary));
    /* horloge + date, comme Q (coin haut droit de la page QS) */
    dr_text_draw(d, dr_dpi(56), hb + dr_dpi(22), s->st.time, (int)dr_sp(18), DR_MED, dr_col(s->th.text_primary), dr_dp(.2f));
    dr_text_draw(d, dr_dpi(56) + dr_dpi(52), hb + dr_dpi(22), s->st.date, (int)dr_sp(12), DR_REG,
                 dr_col_alpha(dr_col(s->th.text_secondary), 230), 0);
    /* slider de luminosité */
    s->bright.r = dr_rect(dr_dpi(12), qs_top(s) + dr_dpi(44), s->w - dr_dpi(24), dr_dpi(40));
    dr_slider(d, &s->bright, "brightness_low", &s->th);
    /* tuiles : bornees a leur bande, deroulables */
    qs_sync_scroll(s);
    int n = s->ntiles;
    int band_y = qs_tiles_top(s), band_h = qs_band_bottom(s) - band_y;
    dr_surface_push_clip(d, dr_rect(0, band_y, s->w, band_h));
    for (int i = 0; i < n; i++) {
        DrRect r = shell_tile_rect(s, i);
        int visible = r.y + r.h > band_y && r.y < band_y + band_h;
        draw_tile(s, d, i, now);
        if (!visible) {
            /* une tuile hors champ ne se laisse pas cliquer : son rectangle
             * sert aussi de zone chaude, on le vide. */
            s->tiles[i].btn.r = dr_rect(0, 0, 0, 0);
            s->tiles[i].sw.r  = dr_rect(0, 0, 0, 0);
            continue;
        }
        if (s->tiles[i].btn.hot)
            dr_fill_rrect_aa(d, r, dr_dp(DR_SHAPE_CORNER_TILE), dr_col_alpha(dr_col(s->th.text_primary), 10));
    }
    dr_surface_pop_clip(d);
    /* pied de page */
    DrRect f = qs_footer_rect(s);
    int px = f.x + f.w - dr_dpi(16) - isz;
    int py = f.y + f.h / 2 - isz / 2;
    s->qs_user.r    = dr_rect(px - dr_dpi(96), f.y, dr_dpi(44), f.h);
    s->qs_settings.r= dr_rect(px - dr_dpi(48), f.y, dr_dpi(44), f.h);
    s->qs_power.r   = dr_rect(px, f.y, dr_dpi(44), f.h);
    dr_icon_draw_in(d, "account_circle", dr_rect(px - dr_dpi(96) + 10, py, isz, isz), dr_col_alpha(dr_col(s->th.text_primary), 220));
    dr_icon_draw_in(d, "settings",       dr_rect(px - dr_dpi(48) + 10, py, isz, isz), dr_col_alpha(dr_col(s->th.text_primary), 220));
    dr_icon_draw_in(d, "power_settings_new", dr_rect(px - 10 + dr_dpi(0), py, isz, isz), dr_col_alpha(dr_col(s->th.text_primary), 220));
    dr_surface_pop_clip(d);
}

void shell_qs_press(DrShell *s, DrEvent *ev, float now) {
    qs_sync_scroll(s);
    dr_scroller_drag_start(&s->qsc, now);
    s->qsc_last_dy = 0.f;
    s->qsc_off0 = s->qsc.offset;
    s->qs_scrolled = 0;
    s->qs_press_tile = -1;
    int band_y = qs_tiles_top(s), band_bot = qs_band_bottom(s);
    for (int i = 0; i < s->ntiles; i++) {
        DrRect r = shell_tile_rect(s, i);
        /* une tuile sortie de la bande n'est pas peinte : elle ne doit
         * pas non plus repondre a l'appui, sinon l'en-tete commanderait le
         * Wi-Fi sans qu'on le voie changer */
        int visible = r.y + r.h > band_y && r.y < band_bot;
        if (visible && dr_rect_contains(r, (int)ev->x, (int)ev->y)) { s->qs_press_tile = i; s->tiles[i].btn.down = 1; }
        else s->tiles[i].btn.down = 0;
        s->tiles[i].btn.hot = visible && dr_rect_contains(r, (int)ev->x, (int)ev->y);
    }
    if (dr_rect_contains(s->bright.r, (int)ev->x, (int)ev->y)) { s->qs_drag_bright = 1; s->bright.drag = 1; }
    s->qs_drag_y0 = ev->y;
    s->qs0 = s->qs;
    (void)now;
}
static void qs_update_bright(DrShell *s, float x) {
    DrRect r = s->bright.r;
    int icon = dr_dpi(18), pad = dr_dpi(4);
    float v = (x - (r.x + icon + pad * 2)) / (float)(r.w - 2 * (icon + pad * 2));
    s->bright.value = dr_clampf(v, 0, 1);
    s->st.brightness_pct = (int)(s->bright.value * 100 + .5f);
}
void shell_qs_drag(DrShell *s, DrEvent *ev, float now) {
    if (s->qs_drag_bright) { qs_update_bright(s, ev->x); return; }
    float dy = ev->y - s->qs_drag_y0;
    if (s->qsc.min < 0.f) {
        /* Scroll imbrique, comme dans SystemUI : la grille prend ce qu'elle
         * peut, le reste remonte au volet.  Les deux gestes cohabitent donc
         * dans le meme glisser — derouler six rangees puis replier d'un seul
         * geste — au lieu de s'exclure (le premier jetait la liste a sa borne
         * et ne laissait rien au panneau, ou l'inverse).
         * Signe : la grille est posee a `rangee + offset`, donc le deplacement
         * du doigt s'applique tel quel a l'offset. */
        dr_scroller_drag_to(&s->qsc, dy - s->qsc_last_dy, now);
        /* pas de band caoutchouc ici : le rebond appartient au volet.  Sans
         * bornage, drag_to laisse l'offset depasser la borne, `moved` avale
         * tout le geste et le panneau ne recoit plus rien. */
        if (s->qsc.offset > 0.f) s->qsc.offset = 0.f;
        else if (s->qsc.offset < s->qsc.min) s->qsc.offset = s->qsc.min;
        s->qsc_last_dy = dy;
        float moved = s->qsc.offset - s->qsc_off0;
        if (fabsf(moved) > .35f) s->qs_scrolled = 1;
        dy -= moved;
    }
    if (fabsf(dy) > dr_dp(6)) s->qs = dr_clampf(s->qs0 + dy / (float)(s->h * .5f), 0, 1);
}
void shell_qs_release(DrShell *s, DrEvent *ev, float now) {
    s->bright.drag = 0;
    if (s->qs_drag_bright) { s->qs_drag_bright = 0; return; }
    /* relache : -vy, pas +vy — dr_scroller_update integre offset -= vel*dt, et
     * ici le contenu est pose a +offset : les deux signes doivent se rejoindre
     * ou l'elan part a l'oppose du doigt (et remet la grille a zero). */
    /* relache : -vy, pas +vy — dr_scroller_update integre `offset -= vel*dt`
     * alors que le contenu est pose a +offset : sans cette Rencontre l'elan
     * part a l'oppose du doigt et remet la grille a zero. */
    if (s->qsc.min < -.5f && s->qs > .99f) dr_scroller_fling(&s->qsc, -ev->vy);
    /* un glisser qui n'a fait que derouler la grille ne doit ni basculer la
     * tuile sous le doigt, ni replier : le volet n'a pas bouge. */
    if (s->qs_scrolled && fabsf(s->qs - s->qs0) < .02f) { s->qs_scrolled = 0; return; }
    s->qs_scrolled = 0;
    if (fabsf(ev->y - s->qs_drag_y0) > dr_dpi(24)) {
        s->qs_drag_bright = 0;
        s->qs_target = s->qs > .55f ? 1 : 0;
        if (s->qs_target == 0) { s->shade_target = 1; }
        return;
    }
    if (s->qs_press_tile >= 0) {
        int i = s->qs_press_tile;
        s->tiles[i].btn.down = 0;
        if (dr_rect_contains(shell_tile_rect(s, i), (int)ev->x, (int)ev->y)) {
            int on = !s->tiles[i].on;
            dshell_tile_apply(s, s->tiles[i].key, on);
            if (!strcmp(s->tiles[i].key, "torch")) s->st.torch = on;
        }
        s->qs_press_tile = -1;
        return;
    }
    if (dr_rect_contains(s->qs_close.r, (int)ev->x, (int)ev->y)) { s->qs_target = 0; s->shade_target = 1; return; }
    if (dr_rect_contains(s->qs_edit_btn.r, (int)ev->x, (int)ev->y)) { s->qs_edit ^= 1; return; }
    if (dr_rect_contains(s->qs_power.r, (int)ev->x, (int)ev->y)) { s->qs_target = 0; s->power_menu = 1; return; }
    if (dr_rect_contains(s->qs_settings.r, (int)ev->x, (int)ev->y)) { s->qs_target = 0; s->shade_target = 0; dshell_open_app(s, "com.droid.settings"); return; }
    if (dr_rect_contains(s->qs_user.r, (int)ev->x, (int)ev->y)) { s->qs_target = 0; dshell_open_app(s, "com.droid.settings"); return; }
    (void)now;
}
void shell_qs_longpress(DrShell *s, DrEvent *ev) {
    for (int i = 0; i < s->ntiles; i++)
        if (dr_rect_contains(shell_tile_rect(s, i), (int)ev->x, (int)ev->y)) {
            s->qs_target = 0;
            dshell_open_app(s, "com.droid.settings");
            break;
        }
}

/* -------------------------------------------------------- notifications --- */

static DrRect notif_card(DrShell *s, int i, int *h_out) {
    int x = dr_dpi(8), w = s->w - 2 * x;
    int top = qs_top(s) + dr_dpi(40);
    int hh = dr_dpi(96);
    for (int k = 0; k < i; k++) top += (s->notifs[k].progress >= 0 ? dr_dpi(20) : 0) + hh + dr_dpi(8);
    *h_out = hh + (s->notifs[i].progress >= 0 ? dr_dpi(20) : 0);
    return dr_rect(x, top, w, *h_out);
}
static void draw_notif(DrShell *s, DrSurface *d, int i, float now) {
    DrNotif *n = &s->notifs[i];
    int hh;
    DrRect r = notif_card(s, i, &hh);
    dr_elevation_shadow(d, r, 2, dr_dp(DR_SYSTEM_UI_NOTIF_CARD_RADIUS), s->th.dark ? .5f : .16f);
    dr_fill_rrect_aa(d, r, dr_dp(DR_SYSTEM_UI_NOTIF_CARD_RADIUS), dr_col(dr_mix(s->th.surface, s->th.qs_bg, s->th.dark ? .35f : 0)));
    int isz = dr_dpi(16), pad = dr_dpi(12);
    dr_icon_draw_in(d, n->app_icon, dr_rect(r.x + pad, r.y + pad, isz, isz), dr_col_alpha(dr_col(s->th.text_secondary), 235));
    dr_text_draw(d, r.x + pad + isz + dr_dpi(8), r.y + pad + dr_dpi(12), n->app, (int)dr_sp(11), DR_REG,
                 dr_col_alpha(dr_col(s->th.text_secondary), 240), dr_dp(.3f));
    dr_text_center(d, dr_rect(r.x + r.w - pad - dr_dpi(70), r.y + pad - dr_dpi(1), dr_dpi(54), dr_dpi(16)),
                   n->time, (int)dr_sp(11), DR_REG, dr_col_alpha(dr_col(s->th.text_secondary), 200), 0);
    dr_icon_draw_in(d, "close", dr_rect(r.x + r.w - pad - dr_dpi(16), r.y + pad, isz, isz),
                    dr_col_alpha(dr_col(s->th.text_secondary), 190));
    dr_text_draw(d, r.x + pad + isz + dr_dpi(8), r.y + pad + dr_dpi(34), n->title, (int)dr_sp(14), DR_MED,
                 dr_col(s->th.text_primary), 0);
    dr_text_draw_clipped(d, dr_rect(r.x + pad + isz + dr_dpi(8), r.y + pad + dr_dpi(40),
                                    r.w - 2 * pad - isz - dr_dpi(8), dr_dpi(34)),
                         n->text, (int)dr_sp(13), DR_REG, dr_col_alpha(dr_col(s->th.text_secondary), 250),
                         DR_ALIGN_LEFT, 1.3f, 2, true);
    int by = r.y + r.h - dr_dpi(16);
    if (n->progress >= 0) {
        int px = r.x + pad + isz + dr_dpi(8), pw = r.w - 2 * pad - isz - dr_dpi(8);
        dr_fill_rrect_aa(d, dr_rect(px, by - dr_dpi(14), pw, dr_dpi(3)), 1, dr_col_alpha(dr_col(s->th.text_primary), 40));
        dr_fill_rrect_aa(d, dr_rect(px, by - dr_dpi(14), (int)(pw * n->progress / 100.f), dr_dpi(3)), 1,
                         dr_col(s->th.primary));
        dr_text_draw(d, px, by - dr_dpi(18), "Téléchargement en cours", (int)dr_sp(11), DR_REG,
                     dr_col_alpha(dr_col(s->th.text_secondary), 230), 0);
    } else if (n->action) {
        DrRect ab = dr_rect(r.x + r.w - pad - dr_dpi(96), r.y + r.h - dr_dpi(40) + (n->progress >= 0 ? -dr_dpi(0) : 0),
                            dr_dpi(96), dr_dpi(32));
        dr_text_center(d, ab, n->action, (int)dr_sp(13), DR_MED, dr_col(s->th.primary), dr_dp(.3f));
    }
    (void)now;
}

void shell_draw_shade(DrShell *s, DrSurface *d, float now) {
    float a = s->shade;
    int top = qs_top(s) - (int)roundf((1.f - a) * (s->h * .35f));
    DrRect panel = dr_rect(0, top, s->w, s->h - top);
    dr_surface_push_clip(d, panel);
    dr_fill(d, panel, dr_col(s->th.qs_bg));
    dr_surface_pop_clip(d);
    /* coins inférieurs arrondis */
    int rad = dr_dpi(DR_SHAPE_CORNER_SHEET);
    int bot = panel.y + panel.h;
    if (a > .6f && bot < s->h) {
        for (int y = 0; y < rad; y++) {
            float dy = (float)(rad - y);
            int xw = (int)(rad - sqrtf((float)rad * rad - dy * dy));
            if (xw <= 0) continue;
            DrColor bg = dr_col(s->th.qs_bg);
            dr_fill_px(d, dr_rect(0, bot - rad + y, xw, 1), dr_premul((DrColor){0,0,0,0}));
            dr_fill_px(d, dr_rect(0, bot - y, xw, 1), dr_premul(bg));
            dr_fill_px(d, dr_rect(s->w - xw, bot - y, xw, 1), dr_premul(bg));
        }
    }
    dr_surface_push_clip(d, dr_rect(0, 0, s->w, bot + 1));
    /* en-tête : date + engrenage */
    int hb = qs_top(s);
    /* l'heure est deja dans la barre d'etat : l'en-tete du store porte la
     * date seule, comme Android 10.                                           */
    dr_text_center(d, dr_rect(dr_dpi(16), hb, s->w - dr_dpi(120), dr_dpi(36)), s->st.date,
                   (int)dr_sp(13), DR_MED, dr_col_alpha(dr_col(s->th.text_primary), 230), dr_dp(.4f));
    dr_icon_draw_in(d, "settings", dr_rect(s->w - dr_dpi(44), hb + dr_dpi(6), dr_dpi(24), dr_dpi(24)),
                    dr_col(s->th.text_primary));
    s->qs_settings.r = dr_rect(s->w - dr_dpi(52), hb, dr_dpi(44), dr_dpi(36));
    /* les cartes restent dans leur bande : le pied « Tout effacer » a sa
     * place, et une carte ne se plaque plus dessus (constate en 640x400 : la
     * troisieme debordait sur le pied).  Sans defilement de la liste, ce qui
     * ne rentre pas n'est pas accessible — limite assumee, docs/07.         */
    DrRect f = dr_rect(0, s->h - dshell_nav_rect(s).h - dr_dpi(48), s->w, dr_dpi(48));
    int cardbot = f.y - dr_dpi(8);
    dr_surface_push_clip(d, dr_rect(0, 0, s->w, cardbot < bot + 1 ? cardbot : bot + 1));
    for (int i = 0; i < s->nnotifs; i++) draw_notif(s, d, i, now);
    dr_surface_pop_clip(d);
    dr_text_center(d, dr_rect(dr_dpi(16), f.y, dr_dpi(140), f.h), "Tout effacer", (int)dr_sp(13), DR_MED,
                   dr_col(s->th.primary), dr_dp(.3f));
    s->notif_clear.r = dr_rect(dr_dpi(8), f.y, dr_dpi(160), f.h);
    dr_icon_draw_in(d, "notifications_off", dr_rect(s->w - dr_dpi(56), f.y + (f.h - dr_dpi(22)) / 2, dr_dpi(22), dr_dpi(22)),
                    dr_col_alpha(dr_col(s->th.text_secondary), 230));
    dr_surface_pop_clip(d);
}
void shell_shade_press(DrShell *s, DrEvent *ev, float now) {
    s->shade_drag_y0 = ev->y;
    s->shade0 = s->shade;
    s->shade_drag = 1;
    (void)now;
}
void shell_shade_drag(DrShell *s, DrEvent *ev, float now) {
    s->shade = dr_clampf(s->shade0 + (ev->y - s->shade_drag_y0) / (float)(s->h * .6f), 0, 1);
    (void)now;
}
void shell_shade_release(DrShell *s, DrEvent *ev, float now) {
    s->shade_drag = 0;
    if (ev->type == DR_EV_TAP) { shell_shade_tap(s, ev, now); return; }
    float dy = ev->y - s->shade_drag_y0;
    /* remonter le volet le replie ; le tirer encore alors qu'il est plein donne
     * les reglages rapides (comme Android 10). */
    if (dy < -dr_dpi(28)) { s->shade_target = 0; s->qs_target = 0; return; }
    if (dy > dr_dpi(28) && s->shade > .9f) { s->qs_target = 1; return; }
    s->shade_target = (s->shade > .45f || ev->vy > 1200) ? 1 : 0;
}
void shell_shade_tap(DrShell *s, DrEvent *ev, float now) {
    if (dr_rect_contains(s->qs_settings.r, (int)ev->x, (int)ev->y)) {
        s->shade_target = 0; s->qs_target = 1; s->qs = .01f;
        return;
    }
    if (dr_rect_contains(s->notif_clear.r, (int)ev->x, (int)ev->y)) { s->nnotifs = 0; return; }
    for (int i = 0; i < s->nnotifs; i++) {
        int hh;
        DrRect r = notif_card(s, i, &hh);
        if (dr_rect_contains(r, (int)ev->x, (int)ev->y)) {
            if (s->notifs[i].action && ev->x > r.x + r.w - dr_dpi(110) && ev->y > r.y + r.h - dr_dpi(44)) {
                /* action de la notification -> app concernée */
                s->shade_target = 0;
                dshell_open_app(s, i == 0 ? "com.droid.settings" : "com.droid.files");
                return;
            }
            /* repli : ouvrir l'app de la notification */
            s->shade_target = 0;
            dshell_open_app(s, !strcmp(s->notifs[i].app_icon, "folder") ? "com.droid.files" : "com.droid.settings");
            return;
        }
    }
    (void)now;
}

/* ------------------------------------------------------------- verrou --- */

void shell_draw_lock(DrShell *s, DrSurface *d, float now) {
    DrRect full = dr_rect(0, 0, s->w, s->h);
    float u = s->unlock;
    dr_surface_push_clip(d, full);
    dr_surface_blend(d, full, (DrColor){ 0, 0, 0, (uint8_t)(110 * (1 - u * .35f)) });
    DrRect c = dshell_content(s);
    int cy = c.y + (int)(c.h * .16f);
    /* cadenas */
    dr_icon_draw_in(d, "lock", dr_rect(s->w / 2 - dr_dpi(11), cy, dr_dpi(22), dr_dpi(22)),
                    (DrColor){ 255, 255, 255, 170 });
    /* horloge */
    int clock_px = (int)dr_sp(DR_SYSTEM_UI_LOCK_CLOCK_SP);
    char hh[16];
    snprintf(hh, sizeof hh, "%s", s->st.time);
    DrRect cb = dr_rect(0, cy + dr_dpi(26), s->w, clock_px + dr_dpi(10));
    dr_text_center(d, cb, hh, clock_px, DR_REG, dr_col(0xF2FFFFFF), dr_dp(-1.2f));
    dr_text_center(d, dr_rect(0, cb.y + cb.h - dr_dpi(2), s->w, dr_dpi(20)), s->st.date,
                   (int)dr_sp(DR_SYSTEM_UI_LOCK_DATE_SP), DR_REG, (DrColor){ 255, 255, 255, 210 }, dr_dp(.2f));
    /* notifications sur l'écran verrouillé */
    if (s->nnotifs) {
        DrRect nb = dr_rect(dr_dpi(12), cb.y + cb.h + dr_dpi(30), s->w - dr_dpi(24), dr_dpi(64));
        dr_elevation_shadow(d, nb, 3, dr_dp(DR_SYSTEM_UI_NOTIF_CARD_RADIUS), .45f);
        dr_fill_rrect_aa(d, nb, dr_dp(DR_SYSTEM_UI_NOTIF_CARD_RADIUS), (DrColor){ 32, 33, 36, 225 });
        int isz = dr_dpi(16);
        dr_icon_draw_in(d, s->notifs[0].app_icon, dr_rect(nb.x + dr_dpi(12), nb.y + dr_dpi(12), isz, isz),
                        (DrColor){ 255, 255, 255, 190 });
        dr_text_draw(d, nb.x + dr_dpi(12) + isz + dr_dpi(8), nb.y + dr_dpi(24), s->notifs[0].app,
                     (int)dr_sp(11), DR_REG, (DrColor){ 255, 255, 255, 180 }, dr_dp(.3f));
        dr_text_center(d, dr_rect(nb.x + nb.w - dr_dpi(70), nb.y + dr_dpi(8) - dr_dpi(1), dr_dpi(58), dr_dpi(16)),
                       s->notifs[0].time, (int)dr_sp(11), DR_REG, (DrColor){ 255, 255, 255, 150 }, 0);
        dr_text_draw(d, nb.x + dr_dpi(12), nb.y + dr_dpi(44), s->notifs[0].title, (int)dr_sp(13), DR_MED, dr_col(0xFFFFFFFF), 0);
    }
    /* raccourcis bas d'écran */
    int scz = dr_dpi(48), sy = s->h - dshell_nav_rect(s).h - dr_dpi(28) - scz;
    DrRect lr = dr_rect(dr_dpi(20), sy, scz, scz), rr = dr_rect(s->w - dr_dpi(20) - scz, sy, scz, scz);
    s->b_lockphone.r = lr; s->b_lockcam.r = rr;
    for (int k = 0; k < 2; k++) {
        DrRect r = k ? rr : lr;
        dr_fill_circle(d, r.x + r.w / 2, r.y + r.h / 2, r.w / 2.f, (DrColor){ 255, 255, 255, 44 });
        dr_icon_draw_in(d, k ? "photo_camera" : "call",
                        dr_rect(r.x + dr_dpi(12), r.y + dr_dpi(12), scz - dr_dpi(24), scz - dr_dpi(24)), dr_col(0xFFFFFFFF));
    }
    /* invitation à balayer */
    float pulse = .55f + .45f * (0.5f + 0.5f * sinf(now / 620.f));
    int pw = dr_dpi(DR_SYSTEM_UI_GESTURE_PILL_W), ph = dr_dpi(DR_SYSTEM_UI_GESTURE_PILL_H);
    dr_fill_rrect_aa(d, dr_rect(s->w / 2 - pw / 2, s->h - dr_dpi(16) - ph, pw, ph), ph / 2.f,
                     (DrColor){ 255, 255, 255, (uint8_t)(200 * pulse) });
    dr_text_center(d, dr_rect(0, s->h - dr_dpi(46), s->w, dr_dpi(18)), "Balayer pour déverrouiller",
                   (int)dr_sp(12), DR_REG, (DrColor){ 255, 255, 255, (uint8_t)(200 * pulse) }, dr_dp(.4f));
    dr_surface_pop_clip(d);
}
void shell_lock_drag(DrShell *s, DrEvent *ev, float now) {
    s->unlock = dr_clampf(s->lock0 + (ev->y - s->lock_drag_y0) / (float)(s->h * .5f), 0, 1);
    (void)now;
}
void shell_lock_release(DrShell *s, DrEvent *ev, float now) {
    if (ev->type == DR_EV_TAP) {
        if (dr_rect_contains(s->b_lockcam.r, (int)ev->x, (int)ev->y)) { s->camera = 1; s->unlock_target = 1; return; }
        if (dr_rect_contains(s->b_lockphone.r, (int)ev->x, (int)ev->y)) { s->dialer = 1; s->unlock_target = 1; return; }
        if (ev->y < s->h - dr_dpi(120)) { s->qs_target = 1; return; }
    }
    if (ev->type == DR_EV_DOWN) { s->lock_drag_y0 = ev->y; s->lock0 = s->unlock; return; }
    s->unlock_target = (s->unlock > .35f || ev->vy < -900) ? 1 : 0;
    (void)now;
}

/* ------------------------------------------------------------- récents --- */

void shell_layout_recents(DrShell *s) {
    if (!s->ntasks) {
        /* au moins une tâche pour la démonstration / reprise de session */
        task_ensure(s, dr_app_index_of("com.droid.files"));
        task_ensure(s, dr_app_index_of("com.droid.settings"));
    }
    s->recents_x = 0;
}
static DrRect recents_card(DrShell *s, int i) {
    DrRect c = dshell_content(s);
    int w = (int)(s->w * .80f), gap = dr_dpi(12);
    int h = c.h - dr_dpi(16);
    float x = s->w / 2.f + (i - s->recents_x) * (w + gap) - w / 2.f;
    return dr_rect((int)(x + .5f), c.y + dr_dpi(8), w, h);
}
void shell_draw_recents(DrShell *s, DrSurface *d, float now) {
    DrRect c = dshell_content(s);
    dr_surface_blend(d, dr_rect(0, 0, s->w, s->h), (DrColor){ 0, 0, 0, (uint8_t)(180 * s->recents) });
    int n = s->ntasks;
    for (int k = n - 1; k >= 0; k--) {
        DrTask *t = &s->tasks[k];
        if (!t->inst) continue;
        DrRect r = recents_card(s, k);
        float dist = fabsf((float)(k) - s->recents_x);
        float sc = 1.f - .06f * fminf(dist, 1.f);
        DrRect rr = dr_rect(r.x + (int)(r.w * (1 - sc) / 2), r.y + (int)(r.h * (1 - sc) / 2),
                            (int)(r.w * sc), (int)(r.h * sc));
        if (rr.x > s->w || rr.x + rr.w < 0) continue;
        float alpha = dist > 1.2f ? .45f : 1.f;
        dr_elevation_shadow(d, rr, 10, dr_dp(8), .5f * alpha);
        dr_fill_rrect_aa(d, rr, dr_dp(8), dr_col_alpha(dr_col(s->th.surface), (uint8_t)(255 * alpha)));
        int hb = dr_dpi(40);
        dr_fill_rrect_aa(d, dr_rect(rr.x, rr.y + rr.h - hb, rr.w, hb), dr_dp(8),
                         dr_col_alpha(dr_col(s->th.surface_alt), (uint8_t)(255 * alpha)));
        int isz = dr_dpi(18);
        dr_adaptive_icon(d, dr_rect(rr.x + dr_dpi(12), rr.y + hb / 2 - isz / 2 - dr_dpi(1), isz + dr_dpi(4), isz + dr_dpi(4)),
                         dshell_app_color(t->app_idx), dr_app_icon(t->app_idx), 1);
        dr_text_center(d, dr_rect(rr.x + dr_dpi(44), rr.y, rr.w - dr_dpi(100), hb), dr_app_label(t->app_idx),
                       (int)dr_sp(13), DR_REG, dr_col_alpha(dr_col(s->th.text_primary), (uint8_t)(235 * alpha)), 0);
        dr_icon_draw_in(d, "close", dr_rect(rr.x + rr.w - dr_dpi(38), rr.y + hb / 2 - dr_dpi(9), dr_dpi(18), dr_dpi(18)),
                        dr_col_alpha(dr_col(s->th.text_secondary), (uint8_t)(230 * alpha)));
        if (t->thumb)
            dr_surface_blit_scaled(d, dr_rect(rr.x + dr_dpi(1), rr.y + hb, rr.w - dr_dpi(2), rr.h - hb - dr_dpi(1)),
                                   t->thumb, alpha, 1);
    }
    DrRect f = dr_rect(0, s->h - dshell_nav_rect(s).h - dr_dpi(56), s->w, dr_dpi(56));
    s->b_clearall.r = dr_rect(s->w / 2 - dr_dpi(70), f.y, dr_dpi(140), f.h);
    dr_text_center(d, s->b_clearall.r, "Effacer tout", (int)dr_sp(13), DR_MED, dr_col(0xFF8AB4F8u), dr_dp(.4f));
    (void)now; (void)c;
}
void shell_recents_press(DrShell *s, DrEvent *ev, float now) {
    s->recents_drag = 0;
    s->recents_x0 = s->recents_x;
    s->recents_press_y = ev->y;
    s->recents_drag_idx = -1;
    for (int i = 0; i < s->ntasks; i++)
        if (dr_rect_contains(recents_card(s, i), (int)ev->x, (int)ev->y)) s->recents_drag_idx = i;
    (void)now;
}
void shell_recents_drag(DrShell *s, DrEvent *ev, float now) {
    DrRect c = dshell_content(s);
    if (s->recents_drag_idx >= 0 && ev->dy < 0 && fabsf(ev->dy) > fabsf(ev->dx)) {
        /* balayage vers le haut = fermeture de la tâche */
        DrTask *t = &s->tasks[s->recents_drag_idx];
        t->dismiss = dr_clampf(-ev->dy / (float)c.h * 2.f, 0, 1);
        return;
    }
    s->recents_drag = 1;
    s->recents_x = s->recents_x0 - (ev->x - (s->w / 2.f)) / (float)(s->w * .8f);
    s->recents_x = dr_clampf(s->recents_x, -.5f, (float)(s->ntasks - 1) + .5f);
    (void)now;
}
void shell_recents_release(DrShell *s, DrEvent *ev, float now) {
    DrRect c = dshell_content(s);
    for (int i = 0; i < s->ntasks; i++) {
        DrTask *t = &s->tasks[i];
        if (t->dismiss > .3f) {                       /* tâche fermée */
            if (t->inst) {
                if (t->inst->def && t->inst->def->destroy) t->inst->def->destroy(t->inst);
                free(t->inst); t->inst = NULL;
            }
            dr_surface_free(t->thumb);
            for (int k = i; k + 1 < s->ntasks; k++) s->tasks[k] = s->tasks[k + 1];
            s->ntasks--;
            memset(&s->tasks[s->ntasks], 0, sizeof(DrTask));
            i--;
            s->recents_x = dr_clampf(s->recents_x, 0, fmaxf(0.f, (float)s->ntasks - 1));
            t->dismiss = 0;
            continue;
        }
        t->dismiss = 0;
    }
    if (s->recents_drag) {
        s->recents_drag = 0;
        float snap = s->recents_x;
        if (ev->vx < -500 || ev->dx < -s->w * .2f) snap = ceilf(s->recents_x);
        else if (ev->vx > 500 || ev->dx > s->w * .2f) snap = floorf(s->recents_x);
        else snap = roundf(s->recents_x);
        s->recents_x = dr_clampf(snap, 0, fmaxf(0.f, (float)s->ntasks - 1));
        s->tasksel = (int)(s->recents_x + .5f);
        return;
    }
    if (dr_rect_contains(s->b_clearall.r, (int)ev->x, (int)ev->y)) {
        for (int i = 0; i < s->ntasks; i++) {
            if (s->tasks[i].inst) free(s->tasks[i].inst);
            dr_surface_free(s->tasks[i].thumb);
        }
        s->ntasks = 0;
        s->recents_target = 0;
        s->scene = SC_HOME;
        return;
    }
    for (int i = 0; i < s->ntasks; i++) {
        if (dr_rect_contains(recents_card(s, i), (int)ev->x, (int)ev->y)) {
            if (ev->x > recents_card(s, i).x + recents_card(s, i).w - dr_dpi(48) &&
                ev->y < recents_card(s, i).y + dr_dpi(40)) {
                /* croix de fermeture */
                s->recents_drag_idx = i;
                s->tasks[i].dismiss = 1;
                shell_recents_release(s, ev, now);
                return;
            }
            s->tasksel = i;
            s->recents_target = 0;
            dshell_open_app(s, dr_app_pkg(s->tasks[i].app_idx));
            return;
        }
    }
    if (ev->y > s->h - dr_dpi(90) || ev->dy > dr_dpi(60)) s->recents_target = 0;
    (void)c; (void)now;
}

/* ---------------------------------------------------------- alim. --- */

void shell_draw_power(DrShell *s, DrSurface *d, float now) {
    dr_surface_blend(d, dr_rect(0, 0, s->w, s->h), (DrColor){ 0, 0, 0, 140 });
    int dw = (int)(s->w * .78f), dh = dr_dpi(180);
    DrRect r = dr_rect((s->w - dw) / 2, (s->h - dh) / 2 - dr_dpi(20), dw, dh);
    dr_elevation_shadow(d, r, 24, dr_dp(4), .6f);
    dr_fill_rrect_aa(d, r, dr_dp(DR_SHAPE_CORNER_DIALOG), dr_col(dr_elevated_color(s->th.surface, 6, s->th.dark)));
    dr_text_draw(d, r.x + dr_dpi(24), r.y + dr_dpi(40), "Options d'alimentation", (int)dr_sp(DR_TYPE_SCALE_H6),
                 DR_MED, dr_col(s->th.text_primary), 0);
    dr_text_draw(d, r.x + dr_dpi(24), r.y + dr_dpi(66),
                 "DroidOS · RAM 214 Mo/512 Mo · /userdata 48,2/64 Go",
                 (int)dr_sp(DR_TYPE_SCALE_BODY2), DR_REG, dr_col_alpha(dr_col(s->th.text_secondary), 235), 0);
    int bw = dr_dpi(88), bh = dr_dpi(36);
    s->pw_cancel.r   = dr_rect(r.x + r.w - 3 * bw - dr_dpi(16), r.y + r.h - bh - dr_dpi(12), bw - dr_dpi(8), bh);
    s->pw_restart.r  = dr_rect(s->pw_cancel.r.x + s->pw_cancel.r.w + dr_dpi(8), s->pw_cancel.r.y, bw, bh);
    s->pw_poweroff.r = dr_rect(s->pw_restart.r.x + s->pw_restart.r.w + dr_dpi(8), s->pw_cancel.r.y, bw, bh);
    DrButton sv = s->pw_poweroff;
    s->pw_poweroff.r = dr_rect(s->pw_poweroff.r.x, s->pw_poweroff.r.y, bw - dr_dpi(4), bh);
    (void)sv;
    dr_button(d, &s->pw_cancel, "Annuler", &s->th, true, now);
    dr_button(d, &s->pw_restart, "Redémarrer", &s->th, true, now);
    dr_button(d, &s->pw_poweroff, "Éteindre", &s->th, true, now);
}
