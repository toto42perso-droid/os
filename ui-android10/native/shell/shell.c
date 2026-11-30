/* shell.c -- DroidShell : papier peint, accueil, tiroir, barres systeme, composeur.
 *
 * Composition par frame :
 *   wall (cachee) -> home_layer (cachee) -> [tiroir | app | lock] -> shade/qs
 *   -> recents -> power -> status bar -> nav bar
 * Les couches statiques sont rastérizées une seule fois puis recomposées par
 * copie : c'est ce qui tient 60 FPS en rendu logiciel sur un petit ARM. Seules
 * les zones dynamiques (horloge, ondulations, animations, app) sont redessinées.
 */
#include "shell.h"
#include "dr_internal.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <dirent.h>
#include <unistd.h>

uint32_t dshell_app_color(int idx) {
    static const uint32_t c[] = {
        0x1967D2, 0x7B1FA2, 0x5F6368, 0xF29900, 0x12B5CB,
        0xEF6C00, 0xC2185B, 0x00897B, 0x3F51B5, 0xD81B60, 0x455A64,
    };
    int n = (int)(sizeof c / sizeof c[0]);
    return c[((idx % n) + n) % n];
}

/* --------------------------------------------------------- géométrie --- */

DrRect dshell_status_rect(DrShell *s) { return dr_rect(0, 0, s->w, dr_dpi(DR_SYSTEM_UI_STATUS_BAR_HEIGHT)); }
DrRect dshell_nav_rect(DrShell *s) {
    int h = s->nav_gestures ? dr_dpi(DR_SYSTEM_UI_GESTURE_INSET) : dr_dpi(DR_SYSTEM_UI_NAV_BAR_HEIGHT);
    return dr_rect(0, s->h - h, s->w, h);
}
DrRect dshell_content(DrShell *s) {
    DrRect a = dshell_status_rect(s), n = dshell_nav_rect(s);
    return dr_rect(0, a.y + a.h, s->w, n.y - (a.y + a.h));
}

/* ------------------------------------------------------------ helpers --- */

static void anim1(float *v, float target, float dt, float ms) {
    if (ms < 1) ms = 1;
    float d = dt / ms;
    if (*v < target) *v = fminf(target, *v + d);
    else if (*v > target) *v = fmaxf(target, *v - d);
}

/* Icone adaptative Material : fond (rond ou squircle) + glyphe blanc. */
void dr_adaptive_icon(DrSurface *d, DrRect box, uint32_t bg, const char *glyph, int shape) {
    float r = shape == 0 ? box.w / 2.f : box.w * 0.27f;
    dr_elevation_shadow(d, box, 1.5f, r, 0.35f);
    dr_fill_rrect_aa(d, box, r, dr_col(0xFF000000u | bg));
    dr_fill_rrect_aa(d, dr_rect(box.x + 1, box.y + 1, box.w - 2, box.h / 3), r * .7f,
                     (DrColor){ 255, 255, 255, 14 });
    int gs = (int)(box.w * 0.54f);
    dr_icon_draw_in(d, glyph, dr_rect(box.x + (box.w - gs) / 2, box.y + (box.h - gs) / 2, gs, gs),
                    (DrColor){ 255, 255, 255, 255 });
}

/* -------------------------------------------------------- papier peint --- */

static void render_wallpaper(DrShell *s) {
    if (s->wall && !s->wall_dirty) return;
    if (s->wall) dr_surface_free(s->wall);
    s->wall = dr_surface_new(s->w, s->h);
    if (!s->wall) return;
    DrSurface *d = s->wall;
    uint32_t a = s->th.wall_a, b = s->th.wall_b, c = s->th.wall_c;
    int dark = s->th.dark;
    dr_fill_px(d, dr_rect(0, 0, d->w, d->h), dr_rgb_opaque(a));
    dr_gradient_radial(d, dr_rect(0, 0, d->w, d->h), (int)(d->w * .85f), (int)(d->h * .14f),
                       (int)(d->w * .95f), dr_mix(a, b, dark ? .82f : .62f), a);
    dr_gradient_radial(d, dr_rect(0, 0, d->w, d->h), (int)(d->w * .05f), (int)(d->h * .60f),
                       (int)(d->w * 1.05f), dr_mix(a, c, dark ? .58f : .46f), a);
    dr_gradient_radial(d, dr_rect(0, 0, d->w, d->h), (int)(d->w * .62f), (int)(d->h * 1.02f),
                       (int)(d->w * .85f), dr_mix(a, s->th.primary, dark ? .26f : .20f), a);
    dr_gradient_v(d, dr_rect(0, 0, d->w, d->h), dr_mix(a, 0xFFFFFFu, dark ? .04f : .12f),
                  dr_mix(a, 0x000000u, dark ? .42f : .05f));
    /* grande vague diagonale (signature Material 2019) */
    for (int y = 0; y < d->h; y++) {
        float t = (float)y / (float)d->h;
        int edge = (int)(d->w * (0.06f + 1.05f * t + 0.10f * sinf(t * 5.4f + 0.6f)));
        if (edge <= 0 || edge >= d->w) continue;
        DrColor ov = { 255, 255, 255, (uint8_t)(dark ? 8 : 16) };
        dr_blend_px(d, dr_rect(edge, y, d->w - edge, 1), dr_premul(ov));
    }
    /* dithering : casse le banding des grands aplats, coute ~1 % d'une frame */
    for (int y = 0; y < d->h; y++) {
        DrPixel *row = d->px + (size_t)y * d->stride;
        for (int x = 0; x < d->w; x++) {
            int n = (((x * 7 + y * 13 + ((x * y) & 7)) >> 1) & 3) - 1;
            DrPixel p = row[x];
            uint32_t r = dr_clampi((int)((p >> 16) & 255) + n, 0, 255);
            uint32_t g = dr_clampi((int)((p >> 8) & 255) + n, 0, 255);
            uint32_t b2 = dr_clampi((int)(p & 255) + n, 0, 255);
            row[x] = 0xFF000000u | (r << 16) | (g << 8) | b2;
        }
    }
    s->wall_dirty = 0;
}

/* -------------------------------------------------------------- accueil --- */

static const char *g_page_apps[2][8] = {
    { "com.droid.files", "com.droid.web", "com.droid.settings", "com.droid.clock",
      "com.droid.gallery", "com.droid.music", "com.droid.calc", "com.droid.mine" },
    { "com.droid.tetris", "com.droid.g2048", "com.droid.pairs", NULL,
      NULL, NULL, NULL, NULL },
};

void dshell_set_tile(DrShell *s, const char *key, int on) {
    for (int i = 0; i < s->ntiles; i++) {
        if (strcmp(s->tiles[i].key, key)) continue;
        s->tiles[i].on = on;
        dr_tween_start(&s->tiles[i].sw.tw, s->tiles[i].sw.on, (float)on,
                       DR_MOTION_DURATION_SHORT, DR_EASE_EMPHASIZED);
        s->tiles[i].sw.on = on;
    }
}
int dshell_tile_on(DrShell *s, const char *key) {
    for (int i = 0; i < s->ntiles; i++) if (!strcmp(s->tiles[i].key, key)) return s->tiles[i].on;
    return 0;
}

/* Luminosite reelle du panneau : la premiere dalle exposee par le noyau.  Le
 * shell est le seul proprietaire de l'ecran, c'est donc lui qui ecrit dans
 * /sys/class/backlight/<dalle>/brightness ; DROID_BACKLIGHT=0 le lui interdit
 * (utile sur un poste de developpement ou l'on ne veut pas d'effet de bord). */
static void apply_backlight(int pct) {
    const char *no = getenv("DROID_BACKLIGHT");
    if (no && !strcmp(no, "0")) return;
    DIR *d = opendir("/sys/class/backlight");
    if (!d) return;
    char dir[256] = "";
    struct dirent *e;
    while ((e = readdir(d)))
        if (e->d_name[0] != '.' && !dir[0])
            snprintf(dir, sizeof dir, "/sys/class/backlight/%.224s", e->d_name);
    closedir(d);
    if (!dir[0]) return;
    char p[512];
    int max = 255;
    snprintf(p, sizeof p, "%s/max_brightness", dir);
    FILE *f = fopen(p, "r");
    if (f) { if (fscanf(f, "%d", &max) != 1 || max < 1) max = 255; fclose(f); }
    snprintf(p, sizeof p, "%s/brightness", dir);
    f = fopen(p, "w");
    if (!f) {
        if (getenv("DROID_VERBOSE")) fprintf(stderr, "[shell] luminosite : %s non inscriptible\n", p);
        return;
    }
    fprintf(f, "%d\n", dr_clampi((int)(pct * (float)max / 100.f + .5f), 1, max));
    fclose(f);
}

/* Le shell est la seule source de verite de l'etat "radio" : il le recopie
 * dans /run/droid/state, que dr_status_read() relit et que les processus
 * hors du shell (apps autonomes, led de notification, veille) peuvent lire.
 * Ecriture via un fichier temporaire + rename : le lecteur voit soit l'ancien
 * soit le nouveau contenu, jamais un etat a moiti ecrit.                    */
static void state_save(DrShell *s) {
    FILE *f = fopen("/run/droid/state.tmp", "w");
    if (!f) return;                       /* hors cible : le cache memoire suffit */
    fprintf(f, "wifi=%d\nbt=%d\ndnd=%d\nhotspot=%d\nairplane=%d\nbrightness=%d\ndbm=%d\n",
            s->st.wifi_on, s->st.bt_on, s->st.dnd_on, s->st.hotspot_on, s->st.airplane,
            s->st.brightness_pct, s->st.wifi_dbm);
    fclose(f);
    rename("/run/droid/state.tmp", "/run/droid/state");
}

/* applique un reglage rapide : tuile + barre d'etat + persistance          */
void dshell_tile_apply(DrShell *s, const char *key, int on) {
    dshell_set_tile(s, key, on);
    if (!strcmp(key, "wifi"))     { s->st.wifi_on = on; if (on) s->st.wifi_dbm = -47; else s->st.wifi_dbm = 0; }
    else if (!strcmp(key, "bt"))  s->st.bt_on = on;
    else if (!strcmp(key, "dnd")) s->st.dnd_on = on;
    else if (!strcmp(key, "hotspot")) s->st.hotspot_on = on;
    else if (!strcmp(key, "airplane")) {
        s->st.airplane = on;
        if (on) { s->st.wifi_on = 0; s->st.bt_on = 0; s->st.wifi_dbm = 0;
                  dshell_set_tile(s, "wifi", 0); dshell_set_tile(s, "bt", 0); }
    } else if (!strcmp(key, "saver")) {
        if (on) { s->st.brightness_pct = 40; s->bright.value = .4f; apply_backlight(40); }
    }
    if (!strcmp(key, "theme")) dshell_set_theme(s, on);
    state_save(s);
    s->status_t = 0;                      /* la barre d'etat se remet a jour   */
}

void dshell_set_theme(DrShell *s, int dark) {
    if (s->th.dark == (bool)dark) return;
    s->th.dark = dark;
    dr_theme_install(&s->th);
    s->wall_dirty = s->home_dirty = s->drawer_dirty = 1;
    for (int k = 0; k < s->ntasks; k++) s->tasks[k].stale = 1;
    if (s->app) s->app->needs_redraw = 1;
}

static void render_home_layer(DrShell *s) {
    if (s->home_layer && !s->home_dirty) return;
    DrRect c = dshell_content(s);
    if (s->home_layer) dr_surface_free(s->home_layer);
    s->home_layer = dr_surface_new(s->w, s->h);
    DrSurface *d = s->home_layer;
    if (!d) return;
    dr_surface_clear(d, 0);

    /* widget « En un coup d'œil » */
    char ag[128];
    snprintf(ag, sizeof ag, "%s · 8° Ciel dégagé", s->st.date);
    int gx = c.x + dr_dpi(20);
    dr_text_draw(d, gx + 1, c.y + dr_dpi(26) + 1, ag, (int)dr_sp(DR_TYPE_SCALE_BODY2), DR_REG,
                 (DrColor){ 0, 0, 0, 110 }, dr_dp(.3f));
    dr_text_draw(d, gx, c.y + dr_dpi(26), ag, (int)dr_sp(DR_TYPE_SCALE_BODY2), DR_REG,
                 dr_col(0xE8FFFFFF), dr_dp(.3f));

    int cols, rows;
    dshell_home_grid(s, &cols, &rows);
    int isz = dr_dpi(DR_SYSTEM_UI_APP_ICON);
    int lblsz = (int)dr_sp(DR_SYSTEM_UI_APP_LABEL_SP);
    for (int pg = 0; pg < s->npages; pg++) {
        for (int i = 0; i < cols * rows; i++) {
            int idx;
            DrRect cell = dshell_home_cell(s, pg, i, &idx);
            if (idx < 0) continue;
            dr_adaptive_icon(d, dr_rect(cell.x + (cell.w - isz) / 2, cell.y, isz, isz),
                             dshell_app_color(idx), dr_app_icon(idx), 1);
            DrRect lb = dr_rect(cell.x + dr_dpi(2), cell.y + isz + dr_dpi(7),
                                cell.w - dr_dpi(4), (int)(lblsz * 1.35f));
            dr_text_center(d, lb, dr_app_label(idx), lblsz, DR_REG, dr_col(0xFFFFFFFF), dr_dp(.2f));
        }
    }
    /* points de page */
    int dot = dr_dpi(DR_SYSTEM_UI_PAGE_DOT), gap = dr_dpi(6);
    int dw = s->npages * dot + (s->npages - 1) * gap;
    int dy2 = c.y + c.h - DR_HOME_STACK + dr_dpi(4);
    for (int i = 0; i < s->npages; i++) {
        int al = (i == s->page) ? 235 : 80;
        dr_fill_circle(d, s->w / 2 - dw / 2 + i * (dot + gap) + dot / 2, dy2 + dot / 2,
                       dot / 2.f, (DrColor){ 255, 255, 255, (uint8_t)al });
    }
    /* barre de recherche */
    int ph = dr_dpi(DR_SYSTEM_UI_SEARCH_PILL_H);
    DrRect pill = dshell_search_rect(s);
    dr_elevation_shadow(d, pill, 3, ph / 2.f, s->th.dark ? .55f : .3f);
    dr_fill_rrect_aa(d, pill, ph / 2.f, dr_col(0xFFFFFFFFu));
    int is = dr_dpi(20);
    dr_icon_draw_in(d, "search", dr_rect(pill.x + dr_dpi(14), pill.y + (pill.h - is) / 2, is, is), dr_col(0xFF5F6368u));
    dr_text_center(d, dr_rect(pill.x + dr_dpi(46), pill.y, pill.w - dr_dpi(160), pill.h), "Rechercher",
                   (int)dr_sp(DR_TYPE_SCALE_SUBTITLE1), DR_REG, dr_col(0xFF5F6368u), 0);
    dr_icon_draw_in(d, "mic", dr_rect(pill.x + pill.w - dr_dpi(76), pill.y + (pill.h - is) / 2, is, is), dr_col(0xFF4285F4u));
    dr_icon_draw_in(d, "photo_camera", dr_rect(pill.x + pill.w - dr_dpi(46), pill.y + (pill.h - is) / 2, is, is), dr_col(0xFF34A853u));
    /* dock */
    int dh = dr_dpi(56);
    DrRect dock = dshell_dock_rect(s);
    dr_fill_rrect_aa(d, dock, dr_dp(20), (DrColor){ 255, 255, 255, (uint8_t)(s->th.dark ? 24 : 70) });
    int n = dshell_dock_count(), k = 0;
    if (n) for (int i = 0; i < dr_app_n(); i++) {
        if (!dr_app_dock(i)) continue;
        int dw2 = dock.w / n;
        int cx2 = dock.x + k * dw2 + dw2 / 2, cy2 = dock.y + dh / 2, dsz = dr_dpi(40);
        dr_adaptive_icon(d, dr_rect(cx2 - dsz / 2, cy2 - dsz / 2, dsz, dsz), dshell_app_color(i), dr_app_icon(i), 0);
        k++;
    }
    s->home_dirty = 0;
}

/* --------------------------------------------------------------- tiroir --- */

static void render_drawer_layer(DrShell *s) {
    if (s->drawer_layer && !s->drawer_dirty) return;
    DrRect c = dshell_content(s);
    if (s->drawer_layer) dr_surface_free(s->drawer_layer);
    int rowh = dr_dpi(48);
    int listh = dr_app_n() * rowh + dr_dpi(150);
    s->drawer_layer = dr_surface_new(s->w, listh);
    DrSurface *d = s->drawer_layer;
    if (!d) return;
    dr_surface_clear(d, dr_premul(dr_col(s->th.background)));
    int pad = dr_dpi(20);
    /* champs de recherche (barre plate, style Q) */
    int ph = dr_dpi(44);
    DrRect f = dr_rect(pad, pad, d->w - 2 * pad, ph);
    dr_fill_rrect_aa(d, f, dr_dp(DR_SHAPE_CORNER_SHEET) > ph / 2 ? ph / 2 : dr_dp(DR_SHAPE_CORNER_SHEET),
                     dr_col(dr_mix(s->th.surface, 0xFFFFFFu, s->th.dark ? .06f : -.02f)));
    int is = dr_dpi(20);
    dr_icon_draw_in(d, "search", dr_rect(f.x + dr_dpi(14), f.y + (f.h - is) / 2, is, is), dr_col(s->th.text_secondary));
    dr_text_center(d, dr_rect(f.x + dr_dpi(46), f.y, f.w - dr_dpi(120), f.h), "Rechercher des apps",
                   (int)dr_sp(DR_TYPE_SCALE_SUBTITLE1), DR_REG, dr_col(s->th.text_hint), 0);
    dr_icon_draw_in(d, "mic", dr_rect(f.x + f.w - dr_dpi(14) - is, f.y + (f.h - is) / 2, is, is), dr_col(s->th.text_secondary));
    /* en-tete */
    int y = f.y + f.h + dr_dpi(24);
    dr_text_draw(d, pad + dr_dpi(4), y, "Toutes les apps", (int)dr_sp(DR_TYPE_SCALE_H5), DR_MED,
                 dr_col_alpha(dr_col(s->th.text_primary), 240), dr_dp(-.2f));
    char cnt[32];
    snprintf(cnt, sizeof cnt, "%d apps", dr_app_n());
    dr_text_draw(d, pad + dr_dpi(4), y + dr_dpi(20), cnt, (int)dr_sp(DR_TYPE_SCALE_CAPTION), DR_REG,
                 dr_col(s->th.text_hint), dr_dp(.4f));
    y += dr_dpi(40);
    int isz = dr_dpi(36);
    int n = dr_app_n();
    for (int i = 0; i < n; i++) {
        int idx = dr_app_alpha_index(i);
        DrRect r = dr_rect(0, y + i * rowh, d->w, rowh);
        int cx2 = r.x + pad + isz / 2, cy2 = r.y + r.h / 2;
        dr_adaptive_icon(d, dr_rect(cx2 - isz / 2, cy2 - isz / 2, isz, isz), dshell_app_color(idx), dr_app_icon(idx), 1);
        dr_text_center(d, dr_rect(cx2 + isz / 2 + dr_dpi(24), r.y, d->w - (cx2 + isz / 2) - dr_dpi(150), r.h),
                       dr_app_label(idx), (int)dr_sp(DR_TYPE_SCALE_SUBTITLE1), DR_REG, dr_col(s->th.text_primary), 0);
        dr_text_center(d, dr_rect(r.x + r.w - dr_dpi(150), r.y, dr_dpi(120), r.h), dr_app_cat(idx),
                       (int)dr_sp(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col_alpha(dr_col(s->th.text_hint), 230), 0);
    }
    /* index alphabetique a droite */
    char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    int ly = y + dr_dpi(4);
    for (int i = 0; i < 26; i++) {
        char b[2] = { letters[i], 0 };
        dr_text_draw(d, d->w - dr_dpi(20), ly + i * dr_dpi(15), b, (int)dr_sp(DR_TYPE_SCALE_CAPTION2), DR_MED,
                     dr_col_alpha(dr_col(s->th.text_hint), 210), 0);
    }
    dr_scroller_set_bounds(&s->dsc, -(d->h - c.h), 0);
    s->drawer_dirty = 0;
}

/* -------------------------------------------------- barres système --- */

static void draw_statusbar(DrShell *s, DrSurface *d) {
    DrRect b = dshell_status_rect(s);
    /* Quand le volet est ouvert, les icones passent a l'encre du theme : le
     * fond est deja peint par le volet, une bande supplementaire ici ne
     * ferait que couter des pixels. */
    float alpha = fmaxf(s->shade, s->qs);
    int isz = dr_dpi(DR_SYSTEM_UI_STATUS_BAR_ICON);
    int inset = dr_dpi(DR_SYSTEM_UI_STATUS_BAR_EDGE_INSET) + dr_dpi(2);
    int cy = b.y + b.h / 2;
    DrColor tc = dr_col(0xE8FFFFFF);
    if (alpha > .5f) tc = dr_col(s->th.text_primary);
    /* horloge a gauche, comme Android 10 */
    DrRect lb = dr_rect(inset, b.y, dr_dpi(52), b.h);
    dr_text_center(d, lb, s->st.time, (int)dr_sp(DR_SYSTEM_UI_STATUS_BAR_CLOCK_SP), DR_MED, tc, dr_dp(.3f));
    /* icones de notification, apres l'horloge */
    int x = lb.x + lb.w + dr_dpi(6);
    for (int i = 0; i < s->nnotifs && i < 3; i++) {
        dr_icon_draw_in(d, s->notifs[i].app_icon, dr_rect(x, cy - isz / 2 + dr_dpi(1), isz, isz - dr_dpi(2)), tc);
        x += isz + dr_dpi(4);
    }
    /* groupe de droite : batterie, wifi, mobile */
    int rx = b.x + b.w - inset;
    int gap = dr_dpi(3);
    DrColor c1 = dr_col(0xE8FFFFFF);
    if (alpha > .5f) c1 = dr_col(s->th.text_primary);
    {   /* batterie : contour + jauge, eclair si en charge */
        int bw = dr_dpi(22), bh = dr_dpi(13);
        rx -= bw;
        DrRect bat = dr_rect(rx, cy - bh / 2, bw - dr_dpi(3), bh);
        dr_stroke_rrect(d, bat, dr_dp(2.5f), 1.3f * s->density, dr_col_alpha(c1, 180));
        DrColor nb = { c1.r, c1.g, c1.b, 180 };
        dr_blend_px(d, dr_rect(bat.x + bat.w + 1, cy - (int)(s->density), (int)(s->density * 2),
                                    (int)(s->density * 2) + 1), dr_premul(nb));
        int pct = s->st.battery_pct;
        DrRect fill = dr_rect(bat.x + dr_dpi(2), bat.y + dr_dpi(2),
                              (int)((bat.w - dr_dpi(4)) * pct / 100.f), bat.h - dr_dpi(4));
        DrColor fc = c1;
        if (pct <= 15 && !s->st.charging) fc = dr_col(0xFFF28B82u);
        else if (s->st.charging) fc = dr_col(0xFF81C995u);
        dr_fill_rrect_aa(d, fill, dr_dp(1), fc);
        if (s->st.charging) {
            DrRect er = dr_rect(rx + (bw - dr_dpi(2)) / 2 - dr_dpi(5), cy - dr_dpi(7), dr_dpi(11), dr_dpi(15));
            dr_icon_draw_in(d, "bolt", er, dr_col(0xFF81C995u));
        }
        rx -= dr_dpi(3);
    }
    if (!s->st.airplane) {
        rx -= isz + gap;
        int lvl = s->st.wifi_dbm > -55 ? 3 : s->st.wifi_dbm > -67 ? 2 : 1;
        /* les quatre barres Material rendent la force du signal lisiblee      */
        static const char *lvl_ic[4] = { "network_wifi_1_bar", "network_wifi_2_bar",
                                         "network_wifi_3_bar", "network_wifi" };
        const char *ic = s->st.wifi_on ? lvl_ic[lvl - 1 >= 0 ? lvl - 1 : 0] : "wifi_off";
        if (dr_icon_index(ic) < 0) ic = "wifi";
        dr_icon_draw_in(d, ic, dr_rect(rx, cy - isz / 2, isz, isz), c1);
        rx -= isz + gap;
        const char *cc = s->st.cell_bars >= 3 ? "network_cell" : "signal_cellular_null";
        if (dr_icon_index(cc) < 0) cc = "network_cell";
        dr_icon_draw_in(d, cc, dr_rect(rx, cy - isz / 2, isz, isz), c1);
    } else {
        rx -= isz + gap;
        dr_icon_draw_in(d, "flight", dr_rect(rx, cy - isz / 2, isz, isz), c1);
    }
    if (s->st.dnd_on)     { rx -= isz + gap; dr_icon_draw_in(d, "do_not_disturb_on", dr_rect(rx, cy - isz / 2, isz, isz), c1); }
    if (s->st.bt_on)      { rx -= isz + gap; dr_icon_draw_in(d, "bluetooth", dr_rect(rx, cy - isz / 2, isz, isz), c1); }
    if (s->st.hotspot_on) { rx -= isz + gap; dr_icon_draw_in(d, "wifi_tethering", dr_rect(rx, cy - isz / 2, isz, isz), c1); }
}

static void draw_navbar(DrShell *s, DrSurface *d) {
    DrRect b = dshell_nav_rect(s);
    if (s->nav_gestures) {
        int pw = dr_dpi(DR_SYSTEM_UI_GESTURE_PILL_W), ph = dr_dpi(DR_SYSTEM_UI_GESTURE_PILL_H);
        dr_fill_rrect_aa(d, dr_rect(b.x + (b.w - pw) / 2, b.y + (b.h - ph) / 2 + dr_dpi(2), pw, ph),
                         ph / 2.f, dr_col(0xC8FFFFFFu));
        return;
    }
    int sz = dr_dpi(DR_SYSTEM_UI_NAV_BUTTON_SIZE);
    int zone = s->w / 3, cy = b.y + b.h / 2;
    DrColor c = dr_col(0xDEFFFFFF), cd = dr_col(0x8AFFFFFF);
    DrColor press = dr_col_alpha(dr_col(0xFFFFFFu), 26);
    s->b_back.r    = dr_rect(0, b.y, zone, b.h);
    s->b_home.r    = dr_rect(zone, b.y, zone, b.h);
    s->b_recents.r = dr_rect(2 * zone, b.y, zone, b.h);
    dr_icon_draw_in(d, "arrow_back", dr_rect(zone / 2 - sz / 2, cy - sz / 2, sz, sz), s->b_back.down ? cd : c);
    int hsz = dr_dpi(23);
    if (s->b_home.down) dr_fill_circle(d, zone + zone / 2, cy, hsz / 2.f + dr_dp(5), press);
    dr_icon_draw_in(d, "radio_button_unchecked", dr_rect(zone + zone / 2 - hsz / 2, cy - hsz / 2, hsz, hsz),
                    s->b_home.down ? cd : c);
    int rsz = dr_dpi(20);
    if (s->b_recents.down)
        dr_fill_rrect_aa(d, dr_rect(2 * zone + zone / 2 - rsz / 2 - dr_dp(5), cy - rsz / 2 - dr_dp(5),
                                    rsz + dr_dp(10), rsz + dr_dp(10)), dr_dp(9), press);
    dr_icon_draw_in(d, "crop_square", dr_rect(2 * zone + zone / 2 - rsz / 2, cy - rsz / 2, rsz, rsz),
                    s->b_recents.down ? cd : c);
}

/* ------------------------------------------------------- composition --- */

/* un tween jamais demarre (d == 0) n'anime rien : dr_tween_value repond `to`
 * seance tenante ; seul un tween en cours compte comme mouvement. */
static int tw_moving(const DrTween *tw) { return tw->d > 0.f && !tw->done; }
#define DR_MOV(a, b) (fabsf((float)(a) - (float)(b)) > 0.0008f)

/* Tout ce qui peut avoir change depuis la derniere image, et rien de plus :
 * c'est la liste des etats animes du shell.  Un oubli ne fige l'ecran que
 * 0,5 s (battement de securite ci-dessous), pas davantage. */
int dshell_needs_paint(DrShell *s) {
    if (!s->idle_skip) return 1;
    if (s->paint_hold > 0) return 1;
    if (s->now - s->last_paint_ms > 500.f) return 1;
    /* une appli au premier plan anime ce qu'elle veut, sans le signaler */
    if (s->app || s->appdef) return 1;
    if (s->wall_dirty || s->home_dirty || s->drawer_dirty) return 1;
    if (s->power_menu != s->power_paint || s->tasksel != s->tasksel_paint) return 1;
    if (DR_MOV(s->pagef, s->page_target) || DR_MOV(s->drawer, s->drawer_target) ||
        DR_MOV(s->shade, s->shade_target) || DR_MOV(s->qs, s->qs_target) ||
        DR_MOV(s->recents, s->recents_target) || DR_MOV(s->unlock, s->unlock_target) ||
        DR_MOV(s->app_open, s->app_target)) return 1;
    if (s->page_drag || s->shade_drag || s->qs_drag_bright || s->qs_edit ||
        s->recents_drag || s->lock_drag) return 1;
    if (fabsf(s->psc.offset - s->psc_paint) > .01f ||
        fabsf(s->dsc.offset - s->dsc_paint) > .01f ||
        fabsf(s->qsc.offset - s->qsc_paint) > .01f || s->qs_scrolled) return 1;
    if (tw_moving(&s->bright.tw)) return 1;
    for (int i = 0; i < s->ntiles; i++)
        if (tw_moving(&s->tiles[i].sw.tw) || tw_moving(&s->tiles[i].btn.ripple)) return 1;
    for (int i = 0; i < s->ntasks; i++)
        if (s->tasks[i].stale || s->tasks[i].dismiss > 0.001f) return 1;
    DrButton *btns[] = { &s->b_back, &s->b_home, &s->b_recents, &s->b_unlock, &s->b_lockcam,
                         &s->b_lockphone, &s->qs_edit_btn, &s->qs_power, &s->qs_settings,
                         &s->qs_user, &s->qs_close, &s->notif_clear, &s->pw_restart,
                         &s->pw_poweroff, &s->pw_cancel };
    for (unsigned i = 0; i < sizeof btns / sizeof *btns; i++)
        if (tw_moving(&btns[i]->ripple)) return 1;
    return 0;
}
#undef DR_MOV

void dshell_render(DrShell *s, DrSurface *dst, float now) {
    s->now = now;
    s->frames++;
    if (!dshell_needs_paint(s)) { s->skips++; return; }
    s->paints++;
    s->last_paint_ms = now;
    if (s->paint_hold > 0) s->paint_hold--;
    s->psc_paint = s->psc.offset; s->dsc_paint = s->dsc.offset;
    s->qsc_paint = s->qsc.offset;
    s->power_paint = s->power_menu; s->tasksel_paint = s->tasksel;
    render_wallpaper(s);
    render_home_layer(s);
    DrRect c = dshell_content(s);

    /* 1. fond + accueil */
    if (s->scene != SC_APP || s->app_open < 1.f) {
        if (s->wall) {
            int off = (int)(-s->pagef * (float)dr_dpi(20));
            dr_surface_blit(dst, off, 0, s->wall);
            if (off < 0) dr_fill_px(dst, dr_rect(0, 0, -off, s->h), dr_rgb_opaque(s->th.wall_a));
            if (off + s->wall->w < dst->w)
                dr_fill_px(dst, dr_rect(off + s->wall->w, 0, dst->w - off - s->wall->w, s->h), dr_rgb_opaque(s->th.wall_a));
        }
        if (s->home_layer) {
            float dz = s->drawer;
            if (dz > 0.001f) {
                float k = 1.f - .07f * dz;
                dr_surface_blit_scaled(dst, dr_rect((int)(s->w * (1 - k) / 2), (int)(s->h * (1 - k) / 2),
                                                     (int)(s->w * k), (int)(s->h * k)), s->home_layer,
                                       1.f - .6f * dz, 1);
            } else {
                dr_surface_blit(dst, 0, 0, s->home_layer);
            }
        }
    }
    /* 2. tiroir */
    if (s->drawer > 0.001f) {
        int top = c.y + (int)roundf((1.f - s->drawer) * c.h);
        DrRect sheet = dr_rect(0, top, s->w, s->h - top);
        dr_surface_push_clip(dst, sheet);
        dr_fill(dst, sheet, dr_col(s->th.background));
        if (s->drawer_layer)
            dr_surface_blit(dst, 0, top + (int)roundf(s->dsc.offset), s->drawer_layer);
        /* poignee du bas de feuille */
        dr_surface_pop_clip(dst);
        int rad = dr_dpi(DR_SHAPE_CORNER_SHEET);
        if (s->drawer > .5f) {
            for (int y = 0; y < rad && top - y >= 0; y++) {
                float dy = (float)(rad - y);
                int xw = (int)(rad - sqrtf((float)rad * rad - dy * dy));
                if (xw > 0) {
                    dr_fill(dst, dr_rect(0, top - y, xw, 1), dr_col(s->th.background));
                    dr_fill(dst, dr_rect(s->w - xw, top - y, xw, 1), dr_col(s->th.background));
                }
            }
        }
    }
    /* 3. application au premier plan */
    if (s->scene == SC_APP && s->app && s->appdef && s->appdef->draw) {
        float a = s->app_open;
        if (a < .999f) {
            /* ouverture : zoom + fonde (SharedAxis Material) */
            dr_fill(dst, dr_rect(0, 0, s->w, s->h), dr_col(s->appdef->bg | 0xFF000000u));
            float k = .86f + .14f * a;
            DrSurface *tmp = dr_surface_new(c.w, c.h);
            if (tmp) {
                dr_surface_clear(tmp, dr_premul(dr_col(s->appdef->bg | 0xFF000000u)));
                DrRect la = dr_rect(0, 0, c.w, c.h);
                s->app->now = now;
                s->appdef->draw(s->app, tmp, la, now);
                dr_surface_blit_scaled(dst, dr_rect(c.x + (int)(c.w * (1 - k) / 2), c.y + (int)(c.h * (1 - k) / 2),
                                                     (int)(c.w * k), (int)(c.h * k)), tmp, a, 1);
                dr_surface_free(tmp);
            }
        } else {
            dr_surface_push_clip(dst, c);
            DrRect la = dr_rect(c.x, c.y, c.w, c.h);
            s->app->now = now;
            s->appdef->draw(s->app, dst, la, now);
            dr_surface_pop_clip(dst);
        }
    }
    /* 4. superpositions systeme */
    if (s->scene == SC_LOCK) shell_draw_lock(s, dst, now);
    if (s->recents > 0.001f) shell_draw_recents(s, dst, now);
    if (s->shade > 0.001f)   shell_draw_shade(s, dst, now);
    if (s->qs > 0.001f)      shell_draw_qs(s, dst, now);
    if (s->power_menu)       shell_draw_power(s, dst, now);
    /* 5. barres système par-dessus tout */
    if (s->scene != SC_LOCK) draw_navbar(s, dst);
    draw_statusbar(s, dst);
}

/* --------------------------------------------------------- évènements --- */


void dshell_open_app(DrShell *s, const char *pkg) {
    int idx = dr_app_index_of(pkg);
    if (idx < 0) return;
    const DrAppDef *def = dr_app_get(idx);
    if (!def) return;
    DrTask *t = task_ensure(s, idx);
    if (!t) return;
    /* la tache passe en tete des recents */
    int k = (int)(t - s->tasks);
    if (k > 0) {
        DrTask save = *t;
        for (int i = k; i > 0; i--) s->tasks[i] = s->tasks[i - 1];
        s->tasks[0] = save;
    }
    s->app = s->tasks[0].inst;
    s->appdef = def;
    s->app_idx = idx;
    s->scene = SC_APP;
    s->drawer_target = 0; s->drawer = 0;
    s->shade_target = 0; s->qs_target = 0;
    s->recents_target = 0;
    s->app_target = 1;
    s->app_open = s->app_open > .5f ? s->app_open : 0;
    if (s->locked) s->unlock_target = 1;
    s->home_dirty = 1;
}
void dshell_close_app(DrShell *s) {
    s->app_target = 0;
    s->app_dir = -1;
    s->scene = SC_HOME;
    s->home_dirty = 1;
}

int dshell_event(DrShell *s, DrEvent *ev, float now) {
    s->paint_hold = 10;   /* un geste garde l'ecran eveille ~200 ms */
    s->now = now;
    DrRect c = dshell_content(s);
    DrRect sb = dshell_status_rect(s), nb = dshell_nav_rect(s);

    if (s->power_menu) {
        if (ev->type == DR_EV_UP || ev->type == DR_EV_TAP) {
            if (dr_button_release(&s->pw_restart, ev->x, ev->y, now)) s->reboot = 1;
            else if (dr_button_release(&s->pw_poweroff, ev->x, ev->y, now)) s->shutdown = 1;
            else if (dr_button_release(&s->pw_cancel, ev->x, ev->y, now)) s->power_menu = 0;
            else s->power_menu = 0;
            dr_button_release(&s->pw_cancel, -1, -1, now);
            s->pw_restart.down = s->pw_poweroff.down = s->pw_cancel.down = 0;
        } else if (ev->type == DR_EV_DOWN) {
            dr_button_press(&s->pw_restart, ev->x, ev->y, now);
            dr_button_press(&s->pw_poweroff, ev->x, ev->y, now);
            dr_button_press(&s->pw_cancel, ev->x, ev->y, now);
        }
        return 1;
    }
    /* --- panneaux ouverts : ils absorbent tout --- */
    if (s->qs > .5f) {
        switch (ev->type) {
        case DR_EV_DOWN: shell_qs_press(s, ev, now); break;
        case DR_EV_MOVE: case DR_EV_DRAG: shell_qs_drag(s, ev, now); break;
        case DR_EV_LONGPRESS: shell_qs_longpress(s, ev); break;
        case DR_EV_UP: case DR_EV_TAP: shell_qs_release(s, ev, now); break;
        case DR_EV_SWIPE:
            if (ev->dy < -dr_dp(20)) {
                /* un coup vers le haut trouve la grille videe de sa reserve
                 * AVANT de replier le volet : sinon le plus rapide des gestes
                 * est aussi le seul qui fait sauter six rangees d'un coup. */
                if (s->qsc.min < -.5f && s->qsc.offset > s->qsc.min + 1.f)
                    dr_scroller_fling(&s->qsc, -ev->vy);
                else if (s->qs <= .55f || s->qsc.min >= -.5f)
                    { s->qs_target = 0; s->shade_target = 1; }
                /* sinon : le volet n'a pas ete tire assez loin pour meriter sa
                 * fermeture, et la grille est deja au bout — on ne fait rien,
                 * le tween de `qs` reprend la main au relache. */
            }
            break;
        default: break;
        }
        return 1;
    }
    if (s->shade > .02f) {
        switch (ev->type) {
        case DR_EV_DOWN: shell_shade_press(s, ev, now); break;
        case DR_EV_MOVE: case DR_EV_DRAG: shell_shade_drag(s, ev, now); break;
        case DR_EV_UP: case DR_EV_TAP: shell_shade_release(s, ev, now); break;
        case DR_EV_SWIPE:
            /* vers le bas = ouvrir, et basculer sur les reglages rapides quand
             * le volet est deja plein ; vers le haut = replier.  Le test etait
             * a l'envers : le glisser qui vient d'ouvrir le volet le refermait. */
            if (ev->dy > dr_dp(24)) { if (s->shade > .9f) s->qs_target = 1; else s->shade_target = 1; }
            else if (ev->dy < -dr_dp(24)) { s->shade_target = 0; s->qs_target = 0; }
            break;
        default: break;
        }
        return 1;
    }
    if (s->recents > .5f) {
        switch (ev->type) {
        case DR_EV_DOWN: shell_recents_press(s, ev, now); break;
        case DR_EV_MOVE: case DR_EV_DRAG: shell_recents_drag(s, ev, now); break;
        case DR_EV_UP: case DR_EV_TAP: shell_recents_release(s, ev, now); break;
        default: break;
        }
        return 1;
    }
    if (s->scene == SC_LOCK) {
        switch (ev->type) {
        case DR_EV_DOWN:
            s->b_lockcam.r = dr_rect(s->w - dr_dpi(72), s->h - dr_dpi(96), dr_dpi(48), dr_dpi(48));
            s->b_lockphone.r = dr_rect(dr_dpi(24), s->h - dr_dpi(96), dr_dpi(48), dr_dpi(48));
            s->lock_drag = 1;
            break;
        case DR_EV_MOVE: case DR_EV_DRAG: shell_lock_drag(s, ev, now); break;
        case DR_EV_UP: case DR_EV_TAP: case DR_EV_SWIPE: shell_lock_release(s, ev, now); break;
        default: break;
        }
        return 1;
    }
    /* --- barre de navigation --- */
    if (ev->y >= nb.y - dr_dpi(4)) {
        if (ev->type == DR_EV_DOWN) {
            dr_button_press(&s->b_back, ev->x, ev->y, now);
            dr_button_press(&s->b_home, ev->x, ev->y, now);
            dr_button_press(&s->b_recents, ev->x, ev->y, now);
            return 1;
        }
        if (ev->type == DR_EV_TAP || ev->type == DR_EV_UP) {
            int r1 = dr_button_release(&s->b_home, ev->x, ev->y, now);
            int r2 = dr_button_release(&s->b_back, ev->x, ev->y, now);
            int r3 = dr_button_release(&s->b_recents, ev->x, ev->y, now);
            if (r1) {
                if (s->scene == SC_APP) dshell_close_app(s);
                else if (s->drawer_target > 0) s->drawer_target = 0, s->scene = SC_HOME;
                else s->page_target = 0;
            } else if (r2) {
                if (s->drawer > 0) { s->drawer_target = 0; s->scene = SC_HOME; }
                else if (s->scene == SC_APP) dshell_close_app(s);
            } else if (r3) {
                shell_layout_recents(s);
                s->recents_target = 1;
            }
            s->b_back.down = s->b_home.down = s->b_recents.down = 0;
            return 1;
        }
        return 1;
    }
    /* --- tirer depuis la barre d'etat --- */
    if (ev->type == DR_EV_DOWN && ev->y <= sb.y + sb.h + dr_dpi(10)) {
        s->shade_drag = 1;
        s->shade_drag_y0 = ev->y;
        s->shade0 = s->shade;
        return 1;
    }
    if (s->shade_drag) {
        if (ev->type == DR_EV_MOVE || ev->type == DR_EV_DRAG) {
            s->shade = dr_clampf(s->shade0 + (ev->y - s->shade_drag_y0) / (float)c.h * 1.6f, 0, 1);
            return 1;
        }
        s->shade_drag = 0;
        s->shade_target = (s->shade > .28f || ev->vy > 900) ? 1 : 0;
        return 1;
    }
    /* --- tiroir --- */
    if (s->scene == SC_DRAWER) {
        if (ev->type == DR_EV_DOWN) {
            dr_scroller_drag_start(&s->dsc, now); s->drawer_press_y = ev->y; s->dsc_last_dy = 0.f;
        }
        /* l'evenement porte le deplacement CUMULE depuis l'appui : ce qui se
         * donne au scroller est l'increment, sinon chaque image repeint le
         * total et la liste saute d'un coup a ses bornes. */
        else if (ev->type == DR_EV_MOVE || ev->type == DR_EV_DRAG) {
            /* le contenu de la feuille est pose a `top + dsc.offset` (blit) et
             * le hit-test de la rangee i est y0 + i*rowh + offset : le doigt
             * monte, offset baisse.  Le signe etait a l'envers — un glisser
             * vers le haut faisait descendre la liste, et le band caoutchouc
             * se declenchait en haut de la liste au lieu du bas. */
            dr_scroller_drag_to(&s->dsc, ev->dy - s->dsc_last_dy, now);
            s->dsc_last_dy = ev->dy;
        }
        else if (ev->type == DR_EV_UP || ev->type == DR_EV_TAP || ev->type == DR_EV_SWIPE) {
            dr_scroller_fling(&s->dsc, -ev->vy);
            if (fabsf(ev->dy) < dr_dp(10) && ev->type != DR_EV_SWIPE) shell_drawer_tap(s, ev, now);
            /* vers le haut = fermer, mais seulement quand la liste n'a plus de
             * reserve sous le doigt : sinon le geste qui sert a parcourir les
             * applis ferme le tiroir au premier glisser. */
            else if ((ev->dy < -dr_dp(70) || ev->vy < -1400) && s->dsc.offset <= s->dsc.min + 1.f)
                { s->drawer_target = 0; s->scene = SC_HOME; }
            if (ev->type == DR_EV_SWIPE) dr_scroller_anim_to(&s->dsc, s->dsc.offset, 120, DR_EASE_DECELERATE);
        }
        return 1;
    }
    /* --- accueil --- */
    if (s->scene == SC_HOME) {
        if (ev->type == DR_EV_DOWN) {
            s->page_drag = 1;
            s->last_dx = 0;
            dr_scroller_drag_start(&s->psc, now);
            s->press_y = ev->y;
            return 1;
        }
        if (s->page_drag && (ev->type == DR_EV_MOVE || ev->type == DR_EV_DRAG)) {
            float d = ev->dx - s->last_dx;
            s->last_dx = ev->dx;
            if (fabsf(ev->dy) > fabsf(ev->dx)) {          /* intention verticale -> tiroir */
                s->pagef = dr_clampf(s->pagef + 0, 0, s->npages - 1);
            } else {
                dr_scroller_drag_to(&s->psc, -d, now);
                s->pagef = dr_clampf(-s->psc.offset / (float)s->w, -.4f, (float)(s->npages - 1) + .4f);
            }
            return 1;
        }
        if (s->page_drag && (ev->type == DR_EV_UP || ev->type == DR_EV_TAP || ev->type == DR_EV_SWIPE)) {
            s->page_drag = 0;
            float snap = s->pagef;
            if (ev->type == DR_EV_SWIPE || fabsf(ev->vx) > 450)
                snap = (ev->dx < 0 || ev->vx < -450) ? ceilf(s->pagef) : floorf(s->pagef);
            else snap = roundf(s->pagef + (s->pagef > s->npages - 1 ? 0 : 0));
            s->page = dr_clampi((int)(snap + .001f), 0, s->npages - 1);
            s->page_target = (float)s->page;
            dr_scroller_anim_to(&s->psc, -s->page * (float)s->w, DR_MOTION_PAGE_SWAP, DR_EASE_DECELERATE);
            if (ev->type == DR_EV_TAP) shell_home_tap(s, ev, now);
            if (ev->type == DR_EV_SWIPE && ev->dy < -dr_dp(50) && fabsf(ev->dy) > fabsf(ev->dx)) {
                s->scene = SC_DRAWER; s->drawer_target = 1; s->drawer_dirty = 1;
                render_drawer_layer(s);
            }
            return 1;
        }
    }
    /* --- application au premier plan --- */
    if (s->scene == SC_APP && s->appdef && s->appdef->event && s->app) {
        DrEvent loc = *ev;
        loc.x -= c.x; loc.y -= c.y;
        if (s->appdef->event(s->app, &loc, c, now)) {
            DrTask *t = &s->tasks[0];
            if (t->inst == s->app) t->stale = 1;
        }
        if (s->app->quit) dshell_close_app(s);
        if (s->app->launch[0]) {
            char l[128];
            snprintf(l, sizeof l, "%s", s->app->launch);
            s->app->launch[0] = 0;
            dshell_open_app(s, l);
        }
        return 1;
    }
    return 0;
}

const char *dshell_page_app(int pg, int i) {
    if (pg < 0 || pg >= 2 || i < 0 || i > 7) return NULL;
    return g_page_apps[pg][i];
}

void dshell_tick(DrShell *s, float now) {
    float dt = now - s->last_now;
    if (dt < 0) dt = 0;
    if (dt > 200) dt = 200;
    s->last_now = now;
    anim1(&s->app_open, s->app_target, dt, DR_MOTION_APP_OPEN);
    anim1(&s->drawer, s->drawer_target, dt, s->drawer < s->drawer_target ? DR_MOTION_DRAWER_OPEN : DR_MOTION_DRAWER_CLOSE);
    if (s->drawer <= 0.001f && s->scene == SC_DRAWER) s->scene = SC_HOME;
    if (s->drawer >= .999f && s->scene == SC_HOME && s->drawer_target > 0) s->scene = SC_DRAWER;
    anim1(&s->shade, s->shade_target, dt, DR_MOTION_QS_OPEN);
    anim1(&s->qs, s->qs_target, dt, DR_MOTION_QS_OPEN);
    anim1(&s->recents, s->recents_target, dt, DR_MOTION_DURATION_STANDARD);
    anim1(&s->unlock, s->unlock_target, dt, DR_MOTION_DURATION_LONG);
    if (s->unlock >= 1.f && s->scene == SC_LOCK) { s->locked = 0; s->scene = s->appdef && s->app_target ? SC_APP : SC_HOME; }
    anim1(&s->pagef, s->page_target, dt, DR_MOTION_PAGE_SWAP);
    if (!s->page_drag) dr_scroller_update(&s->psc, now);
    if (s->scene == SC_DRAWER) dr_scroller_update(&s->dsc, now);
    if (s->qs > .5f) dr_scroller_update(&s->qsc, now);
    for (int i = 0; i < s->ntiles; i++) dr_tween_value(&s->tiles[i].sw.tw, now);
    if (s->app && s->appdef && s->appdef->tick) s->appdef->tick(s->app, now);
    for (int i = 0; i < s->ntasks; i++) if (s->tasks[i].stale) shell_render_thumb(s, &s->tasks[i]);
    if (now - s->status_t > 3000) {
        s->status_t = now;
        DrStatus old = s->st;
        dr_status_read(&s->st, now);
        if (strcmp(old.time, s->st.time) || old.battery_pct != s->st.battery_pct) s->home_dirty = 1;
    }
}

/* ------------------------------------------------------------ cycle de vie --- */

static void init_tiles(DrShell *s) {
    struct { const char *key, *icon, *label, *off, *on; int dflt; } t[] = {
        { "wifi",      "network_wifi",     "Wi-Fi",            "Désactivé",   "Freebox-5G",     1 },
        { "bt",        "bluetooth",        "Bluetooth",        "Désactivé",   "Pixel Buds",     0 },
        { "dnd",       "do_not_disturb_on","Ne pas déranger",  "Autorisée",   "Prioritaire",    0 },
        { "hotspot",   "wifi_tethering",   "Point d'accès",    "Désactivé",   "1 appareil",     0 },
        { "airplane",  "flight",           "Mode avion",        "Désactivé",   "Activé",         0 },
        { "location",  "gps_fixed",        "Localisation",      "Masquée",     "Precise",        1 },
        { "saver",     "battery_saver",    "Économie batterie","Désactivé",   "Activé",         0 },
        { "rotation",  "screen_rotation",  "Rotation auto",     "Verrouillée", "Libre",          1 },
        { "theme",     "dark_mode",        "Thème sombre",      "Clair",       "Sombre",         1 },
        { "cast",      "cast",             "Cast",              "Inactif",     "Salon",          0 },
        { "torch",     "flashlight_on",    "Lampe torche",      "Éteinte",     "Allumée",        0 },
        { "sleep",     "bedtime",          "Heure du coucher",  "23:30",       "En cours",       0 },
    };
    s->ntiles = (int)(sizeof t / sizeof t[0]);
    if (s->ntiles > 12) s->ntiles = 12;
    for (int i = 0; i < s->ntiles; i++) {
        s->tiles[i].key = t[i].key;
        s->tiles[i].icon = t[i].icon;
        s->tiles[i].label = t[i].label;
        s->tiles[i].sub_off = t[i].off;
        s->tiles[i].sub_on = t[i].on;
        s->tiles[i].on = t[i].dflt;
        s->tiles[i].sw.on = t[i].dflt;
        s->tiles[i].sw.tw.from = t[i].dflt;
        s->tiles[i].sw.tw.to = t[i].dflt;
        s->tiles[i].sw.tw.done = 1;
    }
    static const struct { const char *ic, *app, *title, *text, *time, *action; int prog; } n[] = {
        { "system_update", "Système", "Mise à jour disponible",
          "DroidOS 1.0.2 · 42 Mo · Redémarrage nécessaire", "9:12", "Installer", 68 },
        { "folder", "Fichiers", "Stockage", "48,2 Go utilisés sur 64 Go", "8:40", "Nettoyer", -1 },
        { "network_cell", "Réseau", "Wi-Fi connecté", "Freebox-5G · -47 dBm · 192.168.1.42", "Hier", NULL, -1 },
    };
    s->nnotifs = (int)(sizeof n / sizeof n[0]);
    for (int i = 0; i < s->nnotifs; i++) {
        s->notifs[i].app_icon = n[i].ic;
        s->notifs[i].app = n[i].app;
        s->notifs[i].title = n[i].title;
        s->notifs[i].text = n[i].text;
        s->notifs[i].time = n[i].time;
        s->notifs[i].action = n[i].action;
        s->notifs[i].progress = n[i].prog;
    }
}

DrShell *dshell_new(int w, int h, float density, int dark) {
    DrShell *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->w = w; s->h = h; s->density = density;
    dr_theme_set(&s->th, dark, density);
    dr_theme_install(&s->th);
    dr_status_read(&s->st, 0);
    s->scene = SC_HOME;
    s->npages = 2;
    s->page = 0; s->pagef = 0; s->page_target = 0;
    s->app_target = 0;
    s->shade = s->shade_target = 0;
    s->qs = s->qs_target = 0;
    s->drawer_target = 0;
    s->recents = s->recents_target = 0;
    s->unlock = 1; s->unlock_target = 1; s->locked = 0;
    s->nav_gestures = getenv("DROID_NAV") && !strcmp(getenv("DROID_NAV"), "gesture");
    dr_scroller_init(&s->psc, -(float)(s->npages - 1) * w, 0);
    dr_scroller_init(&s->dsc, 0, 0);
    dr_scroller_init(&s->qsc, 0, 0);   /* bornes recalees a chaque paint */
    init_tiles(s);
    s->bright.value = s->st.brightness_pct / 100.f;
    apply_backlight(s->st.brightness_pct);      /* etat lu ou force a l'entree */
    s->fps = 0;
    return s;
}
void dshell_free(DrShell *s) {
    if (!s) return;
    dr_surface_free(s->wall);
    dr_surface_free(s->home_layer);
    dr_surface_free(s->drawer_layer);
    for (int i = 0; i < s->ntasks; i++) {
        dr_surface_free(s->tasks[i].thumb);
        if (s->tasks[i].inst) {
            if (s->tasks[i].inst->def->destroy) s->tasks[i].inst->def->destroy(s->tasks[i].inst);
            free(s->tasks[i].inst);
        }
    }
    free(s);
}

static int scene_by_kw(const char *n) {
    if (!strncmp(n, "lock", 4)) return -1;
    return 0;
}
void dshell_set_scene(DrShell *s, const char *name) {
    if (!name || !*name) return;
    if (!strncmp(name, "app:", 4)) { dshell_open_app(s, name + 4); return; }
    if (!strcmp(name, "home"))      { s->scene = SC_HOME; s->drawer_target = 0; s->shade_target = 0; s->qs_target = 0; s->recents_target = 0; s->app_target = 0; }
    else if (!strcmp(name, "drawer")){ s->scene = SC_DRAWER; s->drawer = s->drawer_target = 1; render_drawer_layer(s); s->drawer_dirty = 1; render_drawer_layer(s); }
    else if (!strcmp(name, "shade")) { s->shade = s->shade_target = 1; }
    else if (!strcmp(name, "qs"))    { s->qs = s->qs_target = 1; s->shade = s->shade_target = 1; }
    else if (!strcmp(name, "recents")){ shell_layout_recents(s); s->recents = s->recents_target = 1; }
    else if (!strcmp(name, "lock"))  { s->scene = SC_LOCK; s->locked = 1; s->unlock = s->unlock_target = 0; }
    else if (!strcmp(name, "power")) { s->power_menu = 1; }
    /* "boot" n'est pas une scene : le shell demarre deja sur l'accueil.  On
     * garde le mot comme alias pour ne pas casser les scripts de capture. */
    else if (!strcmp(name, "boot"))  { s->scene = SC_HOME; }
    (void)scene_by_kw;
}

/* bouton d'alimentation (touche KEY_POWER ou /dev/input) : verrouille, ou
 * reveille.  Le menu d'alimentation long-clic reste dans le shell.          */
void dshell_power_button(DrShell *s, float now) {
    if (s->scene == SC_LOCK) {
        s->unlock_target = 1.f;
        s->locked = 0;
        s->scene = s->app && s->appdef ? SC_APP : SC_HOME;
    } else {
        dshell_set_scene(s, "lock");
    }
    s->home_dirty = 1;
    (void)now;
}

/* ------------------------------------------------------ pont apps -> shell --- */
/* Declarees faibles dans src/app.c pour que les apps fonctionnent aussi en
 * binaire autonome ; le shell fournit les definitions fortes.               */
void dr_ui_set_theme(void *sh, int dark) { if (sh) dshell_set_theme(sh, dark); }
void dr_ui_set_tile(void *sh, const char *key, int on) { if (sh) dshell_tile_apply(sh, key, on); }
int  dr_ui_tile(void *sh, const char *key) { return sh ? dshell_tile_on(sh, key) : 0; }
void dr_ui_set_brightness(void *sh, int pct) {
    DrShell *s = sh;
    if (!s) return;
    s->st.brightness_pct = dr_clampi(pct, 1, 100);
    s->bright.value = s->st.brightness_pct / 100.f;
    apply_backlight(s->st.brightness_pct);
    state_save(s);
}
float dr_ui_fps(void *sh) { return sh ? ((DrShell *)sh)->fps : 0; }
int   dr_ui_frames(void *sh) { return sh ? ((DrShell *)sh)->frames : 0; }
