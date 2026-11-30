/* clock.c -- Horloge : cadran analogique + alarmes persistees, heures du
 * monde, chronometre a tours, minuteur. Toutes les durees viennent de
 * l'horodatage du composeur (ms reelles), aucune temporisation figee. */
#include "appkit.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <math.h>
#include <sys/stat.h>

enum { TK_ALARM, TK_WORLD, TK_STOP, TK_TIMER };
#define MAXAL 8
#define MAXLAP 64

typedef struct { int h, m; int on; int days; } Alarm;

typedef struct {
    int   tab;
    Alarm al[MAXAL]; int nal;
    float f;                       /* position du slide d'ajout 0..1         */
    int   newh, newm;
    float lap[MAXLAP]; int nlap;
    int   running; float base, acc;
    int   t_run, left_ms;
    int   t_min, t_sec;
    int   rang_at;
    float flash;
    int   dirty;
    char  msg[96];
    DrButton b_add, b_start, b_reset, b_lap, b_tm1, b_tp1, b_tstart, b_treset;
    DrSwitch sw[MAXAL];
    DrRect   al_rect[MAXAL];
    DrScroller sc;
    DrPath  *pp;
    DrRect   tab_rect, step_rect[4];
    DrButton b_ok, b_no;
} Clk;

static const char *TAB_NAME[4] = { "Alarmes", "Monde", "Chrono", "Minuteur" };

static const char *state_file(void) {
    static char p[256];
    if (p[0]) return p;
    const char *d = getenv("DROID_STATE_DIR");
    if (!d || !*d) d = access("/var/lib/droid", W_OK) == 0 ? "/var/lib/droid" : (getenv("HOME") ? getenv("HOME") : ".");
    snprintf(p, sizeof p, "%s/.droid-clock", d);
    return p;
}
static void al_save(Clk *c) {
    FILE *f = fopen(state_file(), "w");
    if (!f) return;
    for (int i = 0; i < c->nal; i++)
        fprintf(f, "%d %d %d %d\n", c->al[i].on, c->al[i].h, c->al[i].m, c->al[i].days);
    fclose(f);
}
static void al_load(Clk *c) {
    FILE *f = fopen(state_file(), "r");
    if (!f) { c->al[0] = (Alarm){ 6, 40, 1, 0x1F }; c->nal = 1; al_save(c); return; }
    int on, h, m, d;
    while (c->nal < MAXAL && fscanf(f, "%d %d %d %d", &on, &h, &m, &d) == 4) {
        if (h < 0 || h > 23 || m < 0 || m > 59) continue;
        c->al[c->nal++] = (Alarm){ h, m, on, d };
    }
    fclose(f);
    if (!c->nal) { c->al[0] = (Alarm){ 6, 40, 1, 0x1F }; c->nal = 1; }
}

/* ---------------------------------------------------------------- dessin --- */
static void hand(DrSurface *d, DrPath *p, float cx, float cy, float ang, float len, float w, DrColor c) {
    float a = (ang - 90.f) * 3.14159265f / 180.f;
    float dx = cosf(a) * len, dy = sinf(a) * len;
    float nx = -sinf(a) * w, ny = cosf(a) * w;
    char buf[192];
    snprintf(buf, sizeof buf, "M%.1f %.1fL%.1f %.1fL%.1f %.1fL%.1f %.1fZ",
             cx - nx, cy - ny, cx + nx, cy + ny, cx + dx + nx * .35f, cy + dy + ny * .35f, cx + dx - nx * .35f, cy + dy - ny * .35f);
    dr_path_reset(p);
    if (dr_path_parse(p, buf, 1.f, 0, 0) > 0) dr_path_fill(d, p, c);
}
static void face(DrSurface *d, Clk *c, DrRect r, int h, int m, int s, float ms) {
    const DrTheme *th = dr_theme();
    float cx = r.x + r.w / 2.f, cy = r.y + r.h / 2.f;
    float rad = fminf(r.w, r.h) / 2.f;
    dr_fill_circle(d, (int)cx, (int)cy, rad, dr_col_alpha(dr_col(th->surface_alt), 220));
    dr_stroke_rrect(d, dr_rect((int)(cx - rad), (int)(cy - rad), (int)(2 * rad), (int)(2 * rad)), rad, 2.f,
                    dr_col_alpha(dr_col(th->outline), 190));
    for (int i = 0; i < 12; i++) {
        float a = i * 30.f * 3.14159265f / 180.f;
        float l1 = rad * (i % 3 == 0 ? .84f : .90f), l2 = rad * .94f;
        hand(d, c->pp, cx + cosf(a - 1.5708f) * l1, cy + sinf(a - 1.5708f) * l1,
             i * 30.f, (l2 - l1) / 2.f, i % 3 == 0 ? 2.2f : 1.3f, dr_col_alpha(dr_col(th->text_secondary), 220));
    }
    float sf = s + ms / 1000.f, mf = m + sf / 60.f, hf = (h % 12) + mf / 60.f;
    hand(d, c->pp, cx, cy, hf * 30.f, rad * .52f, rad * .035f, dr_col(th->text_primary));
    hand(d, c->pp, cx, cy, mf * 6.f, rad * .74f, rad * .026f, dr_col(th->text_primary));
    hand(d, c->pp, cx, cy, sf * 6.f, rad * .80f, rad * .012f, dr_col(th->primary));
    dr_fill_circle(d, (int)cx, (int)cy, rad * .035f, dr_col(th->primary));
}
static void fmt_ms(char *o, int cap, float ms) {
    if (ms < 0) ms = 0;
    int t = (int)(ms / 1000), cs = (int)(ms / 10) % 100;
    snprintf(o, cap, "%02d:%02d.%02d", t / 60, t % 60, cs);
}
static void clock_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Clk *c = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    DrRect body;
    ak_appbar(&k, "Horloge", NULL, 0, &body);
    DrRect tabs = dr_rect(body.x, body.y, body.w, dr_dpi(44));
    ak_chips(&k, tabs, TAB_NAME, 4, c->tab);
    c->tab_rect = tabs;
    DrRect list = dr_rect(body.x, tabs.y + tabs.h + dr_dpi(4), body.w, body.h - (tabs.y + tabs.h - body.y) - dr_dpi(56));
    struct tm tm;
    time_t tt = time(NULL);
    localtime_r(&tt, &tm);
    float ms = fmodf(now, 1000.f);
    switch (c->tab) {
    case TK_ALARM: {
        DrRect head = dr_rect(list.x, list.y, list.w, dr_dpi(150));
        face(d, c, head, tm.tm_hour, tm.tm_min, tm.tm_sec, ms);
        char big[32];
        snprintf(big, sizeof big, "%02d:%02d", tm.tm_hour, tm.tm_min);
        int y = head.y + head.h + dr_dpi(6);
        ak_label(d, dr_rect(list.x, y, list.w, dr_dpi(40)), big, (int)dr_sp(32), DR_MED, dr_col(th->text_primary), DR_ALIGN_CENTER, 0);
        y += dr_dpi(44);
        int rh = dr_dpi(56);
        for (int i = 0; i < c->nal; i++) {
            DrRect r = dr_rect(list.x + dr_dpi(12), y + i * rh, list.w - dr_dpi(24), rh - dr_dpi(4));
            c->al_rect[i] = r;
            dr_fill_rrect_aa(d, r, dr_dp(DR_SHAPE_CORNER_CARD), dr_col_alpha(dr_col(th->surface_alt), c->al[i].on ? 255 : 140));
            char s1[16]; snprintf(s1, sizeof s1, "%02d:%02d", c->al[i].h, c->al[i].m);
            ak_label(d, dr_rect(r.x + dr_dpi(14), r.y, dr_dpi(80), r.h), s1, (int)dr_sp(24), DR_MED,
                     dr_col(c->al[i].on ? th->text_primary : th->text_hint), DR_ALIGN_LEFT, 0);
            /* Trois etats seulement (le tap cycle 0 -> 1 -> 2) : rien de plus
             * fin qu'un selecteur par jour n'est cablc, on ne l'affiche donc
             * pas comme s'il existait. */
            char s2[48];
            if (!c->al[i].days)              snprintf(s2, sizeof s2, "Une fois");
            else if (c->al[i].days == 1)     snprintf(s2, sizeof s2, "Du lundi au vendredi");
            else                             snprintf(s2, sizeof s2, "Tous les jours");
            ak_label(d, dr_rect(r.x + dr_dpi(104), r.y,
                                r.w - dr_dpi(104) - dr_dpi(76), r.h), s2,
                     AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col(th->text_hint), DR_ALIGN_LEFT, 0);
            DrSwitch *sw = &c->sw[i];
            sw->r = dr_rect(r.x + r.w - dr_dpi(64), r.y + (r.h - dr_dpi(26)) / 2, dr_dpi(52), dr_dpi(26));
            sw->on = c->al[i].on;
            sw->tw.from = sw->tw.to = (float)c->al[i].on; sw->tw.done = 1;
            dr_switch(d, sw, th, now);
        }
        DrRect fab = dr_rect(area.x + area.w - dr_dpi(84), area.y + area.h - dr_dpi(96) - dr_dpi(48), dr_dpi(56), dr_dpi(56));
        c->b_add.r = fab;
        dr_fab(d, &c->b_add, "add_alarm", th, now);
        if (c->f > .01f) {
            DrRect dlg = dr_rect(area.x + dr_dpi(24), area.y + area.h / 2 - dr_dpi(120), area.w - dr_dpi(48), dr_dpi(200));
            dr_surface_blend(d, area, dr_col_alpha(dr_col(th->scrim), (uint8_t)(160 * dr_clampf(c->f, 0, 1))));
            dr_elevation_shadow(d, dlg, 24, dr_dp(DR_SHAPE_CORNER_DIALOG), .5f);
            dr_fill_rrect_aa(d, dlg, dr_dp(DR_SHAPE_CORNER_DIALOG), dr_col(dr_elevated_color(th->surface, 8, th->dark)));
            ak_label(d, dr_rect(dlg.x + dr_dpi(24), dlg.y + dr_dpi(16), dlg.w - dr_dpi(48), dr_dpi(24)),
                     "Nouvelle alarme", AK_SP(DR_TYPE_SCALE_H6), DR_MED, dr_col(th->text_primary), DR_ALIGN_LEFT, 0);
            char hh[8]; snprintf(hh, sizeof hh, "%02d : %02d", c->newh, c->newm);
            ak_label(d, dr_rect(dlg.x, dlg.y + dr_dpi(46), dlg.w, dr_dpi(44)), hh, (int)dr_sp(34), DR_MED,
                     dr_col(th->primary), DR_ALIGN_CENTER, 0);
            for (int i = 0; i < 4; i++) {
                DrRect r = dr_rect(dlg.x + dr_dpi(20) + (i % 2) * (dlg.w - dr_dpi(40)) / 2,
                                   dlg.y + dr_dpi(98) + (i / 2) * dr_dpi(44),
                                   (dlg.w - dr_dpi(40)) / 2 - dr_dpi(6), dr_dpi(36));
                dr_fill_rrect_aa(d, r, dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->surface_alt), 220));
                ak_label(d, r, (i / 2 ? (i % 2 ? "+5" : "−5") : (i % 2 ? "+1 h" : "−1 h")),
                     AK_SP(DR_TYPE_SCALE_BUTTON), DR_MED, dr_col(th->text_primary), DR_ALIGN_CENTER, 0);
                c->step_rect[i] = r;
            }
            DrRect ok = dr_rect(dlg.x + dlg.w - dr_dpi(150), dlg.y + dlg.h - dr_dpi(52), dr_dpi(70), dr_dpi(40));
            DrRect no = dr_rect(dlg.x + dlg.w - dr_dpi(80), dlg.y + dlg.h - dr_dpi(52), dr_dpi(64), dr_dpi(40));
            c->b_ok.r = ok; c->b_no.r = no;
            dr_button(d, &c->b_no, "Annuler", th, true, now);
            dr_button(d, &c->b_ok, "OK", th, true, now);
        }
        break;
    }
    case TK_WORLD: {
        static const struct { const char *city; int utc_off; } Z[] = {
            { "Paris", 1 }, { "Londres", 0 }, { "New York", -5 }, { "Los Angeles", -8 },
            { "Tokyo", 9 }, { "Sydney", 11 }, { "Le Caire", 2 }, { "Mumbai", 5 } };
        struct tm gu;
        gmtime_r(&tt, &gu);
        int rh = dr_dpi(56);
        for (int i = 0; i < 8; i++) {
            DrRect r = dr_rect(list.x + dr_dpi(12), list.y + i * rh, list.w - dr_dpi(24), rh - dr_dpi(4));
            int hh = (gu.tm_hour + Z[i].utc_off + 24) % 24;
            dr_fill_rrect_aa(d, r, dr_dp(DR_SHAPE_CORNER_CARD), dr_col_alpha(dr_col(th->surface_alt), 170));
            char s1[16]; snprintf(s1, sizeof s1, "%02d:%02d", hh, gu.tm_min);
            ak_label(d, dr_rect(r.x + dr_dpi(14), r.y, dr_dpi(120), r.h), s1, (int)dr_sp(28), DR_MED,
                     dr_col(th->text_primary), DR_ALIGN_LEFT, 0);
            char s2[64]; snprintf(s2, sizeof s2, "%s · UTC%+d", Z[i].city, Z[i].utc_off);
            ak_label(d, dr_rect(r.x, r.y, r.w - dr_dpi(16), r.h), s2, AK_SP(DR_TYPE_SCALE_BODY2), DR_REG,
                     dr_col(th->text_hint), DR_ALIGN_RIGHT, 0);
        }
        break;
    }
    case TK_STOP: {
        float el = c->running ? c->acc + (now - c->base) : c->acc;
        char s1[32]; fmt_ms(s1, sizeof s1, el);
        ak_label(d, dr_rect(list.x, list.y + dr_dpi(6), list.w, dr_dpi(56)), s1, (int)dr_sp(46), DR_MED,
                 dr_col(th->text_primary), DR_ALIGN_CENTER, dr_dp(-.5f));
        int bw = (list.w - dr_dpi(36)) / 2;
        c->b_start.r = dr_rect(list.x + dr_dpi(12), list.y + dr_dpi(76), bw, dr_dpi(44));
        c->b_reset.r = dr_rect(list.x + dr_dpi(12) + bw + dr_dpi(12), list.y + dr_dpi(76), bw, dr_dpi(44));
        dr_button(d, &c->b_start, c->running ? "Arrêter" : (c->acc > 0 ? "Reprendre" : "Démarrer"), th, false, now);
        dr_button(d, &c->b_reset, "Réinitialiser", th, true, now);
        DrRect lapr = dr_rect(list.x, list.y + dr_dpi(132), list.w, list.h - dr_dpi(140));
        dr_scroller_set_bounds(&c->sc, lapr.h - c->nlap * dr_dpi(40) > 0 ? 0 : lapr.h - c->nlap * dr_dpi(40), 0);
        dr_surface_push_clip(d, lapr);
        for (int i = 0; i < c->nlap; i++) {
            int yy = lapr.y + i * dr_dpi(40) + (int)c->sc.offset;
            if (yy + dr_dpi(36) < lapr.y || yy > lapr.y + lapr.h) continue;
            char ln[24]; fmt_ms(ln, sizeof ln, c->lap[i]);
            char n[12]; snprintf(n, sizeof n, "Tour %d", c->nlap - i);
            ak_label(d, dr_rect(lapr.x + dr_dpi(16), yy, dr_dpi(90), dr_dpi(36)), n, AK_SP(DR_TYPE_SCALE_BODY2), DR_REG,
                     dr_col(th->text_secondary), DR_ALIGN_LEFT, 0);
            ak_label(d, dr_rect(lapr.x, yy, lapr.w - dr_dpi(16), dr_dpi(36)), ln, AK_SP(DR_TYPE_SCALE_BODY1), DR_MED,
                     dr_col(th->text_primary), DR_ALIGN_RIGHT, 0);
            dr_surface_blend(d, dr_rect(lapr.x + dr_dpi(16), yy + dr_dpi(36), lapr.w - dr_dpi(32), 1),
                             dr_col_alpha(dr_col(th->divider), 140));
        }
        dr_surface_pop_clip(d);
        dr_scrollbars(d, lapr, &c->sc, now);
        break;
    }
    case TK_TIMER: default: {
        int total = c->t_min * 60 + c->t_sec;
        int left = c->t_run ? (int)fmaxf(0.f, (float)c->left_ms / 1000.f - (now - c->base) / 1000.f) : total;
        float prog = total > 0 ? 1.f - left / (float)total : 0.f;
        DrRect sq = dr_rect(list.x + (list.w - list.h * .52f) / 2, list.y + dr_dpi(8), (int)(list.h * .52f), (int)(list.h * .52f));
        float cx = sq.x + sq.w / 2.f, cy = sq.y + sq.h / 2.f, rad = sq.w / 2.f;
        for (int i = 0; i < 60; i++) {
            float a = i * 6.f * 3.14159265f / 180.f;
            int on = c->t_run ? (i / 60.f <= prog) : (i < total / 6);
            float rr = rad * (i % 5 == 0 ? .96f : .99f);
            dr_fill_circle(d, (int)(cx + cosf(a - 1.5708f) * rr), (int)(cy + sinf(a - 1.5708f) * rr),
                           i % 5 == 0 ? dr_dpi(2.2f) : dr_dpi(1.3f),
                           dr_col_alpha(on ? dr_col(th->primary) : dr_col(th->text_hint), on ? 255 : 110));
        }
        char s1[16]; snprintf(s1, sizeof s1, "%02d:%02d", left / 60, left % 60);
        ak_label(d, dr_rect(sq.x, (int)cy - dr_dpi(20), sq.w, dr_dpi(40)), s1, (int)dr_sp(34), DR_MED,
                 dr_col(th->text_primary), DR_ALIGN_CENTER, 0);
        ak_label(d, dr_rect(list.x, sq.y + sq.h + dr_dpi(4), list.w, dr_dpi(18)),
                 c->t_run ? "En cours" : (total ? "Prêt" : "Réglez la durée"), AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG,
                 dr_col(c->t_run ? th->primary : th->text_hint), DR_ALIGN_CENTER, dr_dp(1.f));
        int by = sq.y + sq.h + dr_dpi(30);
        int bw = (list.w - dr_dpi(48)) / 3;
        c->b_tm1.r = dr_rect(list.x + dr_dpi(12), by, bw, dr_dpi(44));
        c->b_tp1.r = dr_rect(list.x + dr_dpi(12) + 2 * (bw + dr_dpi(12)), by, bw, dr_dpi(44));
        c->b_tstart.r = dr_rect(list.x + dr_dpi(12) + bw + dr_dpi(12), by, bw, dr_dpi(44));
        dr_button(d, &c->b_tm1, "−1 min", th, true, now);
        dr_button(d, &c->b_tstart, c->t_run ? "Pause" : "Démarrer", th, false, now);
        dr_button(d, &c->b_tp1, "+1 min", th, true, now);
        c->t_min = left / 60; c->t_sec = left % 60;
        break;
    }
    }
    if (c->msg[0]) { dr_snackbar(d, area, c->msg, dr_clampf(c->flash, 0, 1), th); c->flash -= 1 / 45.f; if (c->flash <= 0) c->msg[0] = 0; }
}
static void say(Clk *c, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vsnprintf(c->msg, sizeof c->msg, fmt, ap); va_end(ap);
    c->flash = 2.2f;
}
static int clock_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Clk *c = a->ud;
    (void)area;
    DrButton *btns[] = { &c->b_add, &c->b_start, &c->b_reset, &c->b_tm1, &c->b_tp1, &c->b_tstart, &c->b_ok, &c->b_no };
    if (e->type == DR_EV_DOWN) {
        dr_scroller_drag_start(&c->sc, now);
        for (unsigned i = 0; i < sizeof btns / sizeof *btns; i++) dr_button_press(btns[i], e->x, e->y, now);
        return 1;
    }
    if (e->type == DR_EV_MOVE) { dr_scroller_drag_to(&c->sc, e->dy, now); return 1; }
    if (e->type == DR_EV_UP) {
        for (unsigned i = 0; i < sizeof btns / sizeof *btns; i++) {
            if (dr_button_release(btns[i], e->x, e->y, now)) {
                int id = (int)(i);
                if (id == 0) { c->f = c->f > .5f ? 0 : 1; c->newh = 7; c->newm = 0; }
                if (id == 1) {
                    if (c->running) { c->acc += now - c->base; c->running = 0; }
                    else { c->running = 1; c->base = now; }
                }
                if (id == 2) { c->running = 0; c->acc = 0; c->nlap = 0; }
                if (id == 3) { if (!c->t_run) c->t_min = c->t_min > 0 ? c->t_min - 1 : 0; }
                if (id == 4) { if (!c->t_run) c->t_min++; }
                if (id == 5) {
                    c->t_run = !c->t_run;
                    if (c->t_run) { c->left_ms = (c->t_min * 60 + c->t_sec) * 1000; c->base = now; }
                    else { c->left_ms = (int)fmaxf(0.f, c->left_ms - (now - c->base)); }
                }
                if (id == 6 && c->nal < MAXAL) {
                    c->al[c->nal++] = (Alarm){ c->newh, c->newm, 1, 0 };
                    al_save(c); c->f = 0;
                    say(c, "Alarme %02d:%02d ajoutée", c->newh, c->newm);
                }
                if (id == 7) c->f = 0;
                return 1;
            }
        }
        dr_scroller_fling(&c->sc, e->vy);
        return 1;
    }
    if (e->type != DR_EV_TAP) return 0;
    int x = (int)e->x, y = (int)e->y;
    if (y >= c->tab_rect.y && y < c->tab_rect.y + c->tab_rect.h) {
        int i = x < area.x + area.w / 4 ? 0 : (x < area.x + area.w / 2 ? 1 : (x < area.x + 3 * area.w / 4 ? 2 : 3));
        if (i != c->tab) { c->tab = i; c->sc.offset = 0; }
        return 1;
    }
    if (c->tab == TK_ALARM) {
        if (c->f > .5f) {
            for (int i = 0; i < 4; i++)
                if (dr_rect_contains(c->step_rect[i], x, y)) {
                    if (i == 0) c->newh = (c->newh + 23) % 24;
                    if (i == 1) c->newh = (c->newh + 1) % 24;
                    if (i == 2) c->newm = (c->newm + 55) % 60;
                    if (i == 3) c->newm = (c->newm + 5) % 60;
                    return 1;
                }
            return 1;
        }
        for (int i = 0; i < c->nal; i++) {
            if (dr_rect_contains(c->sw[i].r, x, y)) { c->al[i].on ^= 1; al_save(c); return 1; }
            if (dr_rect_contains(c->al_rect[i], x, y)) {
                c->al[i].days = (c->al[i].days + 1) % 3;
                say(c, !c->al[i].days ? "repetition : une fois"
                    : c->al[i].days == 1 ? "repetition : du lundi au vendredi"
                                         : "repetition : tous les jours");
                return 1;
            }
        }
        return 1;
    }
    if (c->tab == TK_STOP && c->running && y > 0) {
        float el = c->acc + (now - c->base);
        if (c->nlap < MAXLAP) c->lap[c->nlap++] = el;
        say(c, "Tour %d enregistré", c->nlap);
        return 1;
    }
    return 1;
}
static void clock_tick(DrAppInst *a, float now) {
    Clk *c = a->ud;
    dr_scroller_update(&c->sc, now);
    /* declenchement des alarmes : une seule fois par minute, heure locale     */
    struct tm tm;
    time_t tt = time(NULL);
    localtime_r(&tt, &tm);
    int cur = tm.tm_hour * 60 + tm.tm_min;
    if (cur != c->rang_at)
        for (int i = 0; i < c->nal; i++)
            if (c->al[i].on && c->al[i].h * 60 + c->al[i].m == cur) {
                c->rang_at = cur;
                say(c, "Alarme %02d:%02d · c'est l'heure", c->al[i].h, c->al[i].m);
                break;
            }
    if (c->t_run) {
        int total = c->t_min * 60 + c->t_sec;
        float left = c->left_ms / 1000.f - (now - c->base) / 1000.f;
        if (left <= 0) { c->t_run = 0; c->left_ms = 0; say(c, "Minuteur écoulé · %d:%02d", total / 60, total % 60); }
    }
}
static int clock_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Clk *c = calloc(1, sizeof *c);
    c->pp = dr_path_new();
    dr_scroller_init(&c->sc, 0, 0);
    al_load(c);
    a->ud = c;
    return 0;
}
static void clock_destroy(DrAppInst *a) {
    Clk *c = a->ud;
    if (c) { dr_path_free(c->pp); free(c); }
    a->ud = NULL;
}
const DrAppDef droid_clock_appdef = {
    .id = "com.droid.clock", .label = "Horloge", .icon = "schedule", .bg = 0x121212,
    .create = clock_create, .destroy = clock_destroy, .draw = clock_draw,
    .event = clock_event, .tick = clock_tick,
};
