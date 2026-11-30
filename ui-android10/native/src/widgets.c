/* widgets.c -- composants Material 2 / Android 10 : bouton, switch, slider, carte,
 * barre d'app, ligne de liste, FAB, snackbar, barre de defilement, ondulation.
 *
 * Pas de framework oriente objet : chaque widget est une petite structure d'etat
 * + une fonction de rendu. C'est ce qui garde libdroidui sous la centaine de Ko.
 */
#include "dr/dr.h"
#include "dr_internal.h"
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>

#define RIPPLE_ALPHA 150                        /* @ 12% sur fond sombre       */

int dr_button_press(DrButton *b, float x, float y, float now) {
    if (b->disabled || !dr_rect_contains(b->r, (int)x, (int)y)) return 0;
    b->down = 1; b->r_t = now;
    dr_tween_start(&b->ripple, 0, 1, DR_MOTION_RIPPLE, DR_EASE_DECELERATE);
    b->ripple.t0 = now;
    return 1;
}
int dr_button_release(DrButton *b, float x, float y, float now) {
    if (!b->down) return 0;
    b->down = 0; b->hot = 0;
    if (b->disabled) return 0;
    int inside = dr_rect_contains(b->r, (int)x, (int)y);
    if (inside) {
        dr_tween_start(&b->ripple, dr_tween_value(&b->ripple, now), 1.f, 180, DR_EASE_STANDARD);
        b->ripple.t0 = now; b->ripple.fade = 1;
    }
    return inside;
}

static void ink(DrSurface *s, DrRect r, float radius, DrButton *b, const DrTheme *t, float now) {
    (void)radius;
    if (!b->down && b->ripple.fade != 1) return;
    float p = dr_tween_value(&b->ripple, now);
    if (p <= 0) return;
    float maxr = 2.f * (float)(hypotf(r.w, r.h)) / 2.f;
    DrColor col = dr_col(t->ripple | 0xFF000000u);
    col.a = (uint8_t)(RIPPLE_ALPHA * (b->down ? 1.f : (1.f - p)));
    DrRect old = s->clip;
    dr_surface_push_clip(s, r);
    dr_fill_circle(s, r.x + r.w / 2, r.y + r.h / 2, maxr * (b->down ? dr_clampf(p * 1.6f, .2f, 1.f) : 1.f), col);
    dr_surface_push_clip(s, old);
    dr_surface_pop_clip(s);
    dr_surface_pop_clip(s);
}

/* Bouton "contained" / "text" Material */
void dr_button(DrSurface *s, DrButton *b, const char *label, const DrTheme *t, bool text_btn, float now) {
    DrRect r = b->r;
    float rad = dr_dp(DR_SHAPE_CORNER_BUTTON);
    uint8_t a = b->disabled ? 38 : 255;
    if (!text_btn) {
        DrColor bg = dr_col((b->disabled ? dr_mix(t->primary, t->divider, .55f) : t->primary) | (a << 24));
        if (b->down) bg = dr_col(dr_mix(t->primary, 0x000000u, .08f) | (a << 24));
        dr_fill_rrect_aa(s, r, rad, bg);
        dr_elevation_shadow(s, r, b->down ? 4 : 2, rad, t->dark ? .5f : .28f);
    } else {
        dr_fill_rrect_aa(s, r, rad, (DrColor){ 0, 0, 0, 0 });
    }
    if (text_btn && b->hot && !b->disabled)
        dr_fill_rrect_aa(s, r, rad, dr_col_alpha(dr_col(t->primary), 10));
    DrColor fg = dr_col(text_btn ? t->primary : t->on_primary);
    if (b->disabled) fg = dr_col_alpha(fg, 130);
    dr_text_center(s, r, label, (int)dr_sp(DR_TYPE_SCALE_BUTTON), DR_MED, fg, dr_dp(0.6f));
    ink(s, r, rad, b, t, now);
}

void dr_icon_button(DrSurface *s, DrButton *b, const char *icon, const DrTheme *t, float now) {
    DrRect r = b->r;
    float rad = r.w / 2.f;
    if (b->hot && !b->disabled)
        dr_fill_circle(s, r.x + r.w / 2, r.y + r.h / 2, rad, dr_col_alpha(dr_col(t->text_primary), t->dark ? 16 : 12));
    DrColor c = dr_col(t->text_primary);
    if (b->disabled) c = dr_col_alpha(c, 96);
    int isz = dr_dpi(DR_SYSTEM_UI_STATUS_BAR_ICON + 6);
    dr_icon_draw_in(s, icon, dr_rect(r.x + (r.w - isz) / 2, r.y + (r.h - isz) / 2, isz, isz), c);
    ink(s, r, rad, b, t, now);
}

void dr_fab(DrSurface *s, DrButton *b, const char *icon, const DrTheme *t, float now) {
    DrRect r = b->r;
    dr_elevation_shadow(s, r, b->down ? 12 : 6, r.w / 2.f, t->dark ? .55f : .35f);
    dr_fill_circle(s, r.x + r.w / 2, r.y + r.h / 2, r.w / 2.f, dr_col(t->primary));
    DrRect old = s->clip;
    dr_surface_push_clip(s, r);
    if (b->down)
        dr_fill_circle(s, r.x + r.w / 2, r.y + r.h / 2, r.w / 2.f, dr_col_alpha(dr_col(0xFFFFFFu), 18));
    dr_surface_pop_clip(s);
    s->clip = old;
    int isz = dr_dpi(24);
    dr_icon_draw_in(s, icon, dr_rect(r.x + (r.w - isz) / 2, r.y + (r.h - isz) / 2, isz, isz),
                    dr_col(t->on_primary));
    (void)now;
}

void dr_card(DrSurface *s, DrRect r, float radius, float elevation, const DrTheme *t) {
    if (elevation > 0) dr_elevation_shadow(s, r, elevation, radius, t->dark ? .5f : .22f);
    uint32_t bg = dr_elevated_color(t->surface, elevation, t->dark);
    dr_fill_rrect_aa(s, r, radius, dr_col(bg));
    if (!t->dark && elevation > 0)
        dr_stroke_rrect(s, dr_rect(r.x, r.y, r.w, r.h), radius, 1.f, dr_col_alpha(dr_col(t->outline), 90));
}

void dr_switch(DrSurface *s, DrSwitch *w, const DrTheme *t, float now) {
    float p = dr_tween_value(&w->tw, now);
    float tw = dr_dp(34), th = dr_dp(14), thumb = dr_dp(20), pad = dr_dp(3);
    DrRect r = w->r;
    float cx0 = r.x + thumb / 2 + pad, cx1 = r.x + r.w - thumb / 2 - pad;
    float cy = r.y + r.h / 2.f;
    float tx = dr_lerpf(cx0, cx1, p);
    DrRect track = dr_rect((int)(r.x + (r.w - tw) / 2), (int)(cy - th / 2), (int)tw, (int)th);
    uint32_t on = t->accent_switch_on;
    DrColor tc = dr_col_alpha(dr_col(p > .5f ? on : t->text_primary), (uint8_t)(p > .5f ? 110 : 70));
    dr_fill_rrect_aa(s, track, th / 2.f, tc);
    /* halo de contact (overlay) pendant l'animation */
    if (w->tw.d > 0 && !w->tw.done)
        dr_fill_circle(s, (int)tx, (int)cy, dr_dp(15), dr_col_alpha(dr_col(p > .5f ? on : t->text_primary), 26));
    dr_elevation_shadow(s, dr_rect((int)tx - (int)(thumb / 2), (int)cy - (int)(thumb / 2), (int)thumb, (int)thumb),
                        1.5f, thumb / 2, t->dark ? .4f : .3f);
    DrColor thumbc = dr_col(p > .5f ? on : (t->dark ? 0xBDC1C6u : 0xFAFAFAu));
    dr_fill_circle(s, (int)tx, (int)cy, thumb / 2.f, thumbc);
    if (!t->dark)
        dr_stroke_rect(s, dr_rect(0, 0, 0, 0), 0, (DrColor){ 0, 0, 0, 0 });
}

void dr_slider(DrSurface *s, DrSlider *w, const char *icon_left, const DrTheme *t) {
    DrRect r = w->r;
    int pad = dr_dpi(4);
    int icon = dr_dpi(18);
    int x0 = r.x + icon + pad * 2, x1 = r.x + r.w - icon - pad * 2;
    if (icon_left)
        dr_icon_draw_in(s, icon_left, dr_rect(r.x + pad, r.y + (r.h - icon) / 2, icon, icon),
                        dr_col_alpha(dr_col(t->text_primary), 178));
    dr_icon_draw_in(s, "brightness_high", dr_rect(r.x + r.w - pad - icon, r.y + (r.h - icon) / 2, icon, icon),
                    dr_col_alpha(dr_col(t->text_primary), 178));
    float cy = r.y + r.h / 2.f;
    float vx = dr_lerpf((float)x0, (float)x1, dr_clampf(w->value, 0, 1));
    dr_fill_rrect_aa(s, dr_rect(x0, (int)cy - dr_dpi(1.5f), (int)(vx - x0), dr_dpi(3)), dr_dp(1.5f),
                     dr_col_alpha(dr_col(t->text_primary), 230));
    dr_fill_rrect_aa(s, dr_rect((int)vx, (int)cy - dr_dpi(1.5f), x1 - (int)vx, dr_dpi(3)), dr_dp(1.5f),
                     dr_col_alpha(dr_col(t->text_primary), 70));
    dr_fill_circle(s, (int)vx, (int)cy, dr_dp(w->drag ? 8 : 6), dr_col_alpha(dr_col(t->text_primary), w->drag ? 40 : 0));
    dr_fill_circle(s, (int)vx, (int)cy, dr_dp(6), dr_col(t->text_primary));
    if (w->drag)
        dr_fill_circle(s, (int)vx, (int)cy, dr_dp(10), dr_col(t->text_primary));
}

/* ligne de liste Material : icon | titre/sous-titre | trailing (aucun|texte|chevron|switch|check) */
void dr_list_row(DrSurface *s, DrRect r, const char *icon, const char *title,
                 const char *sub1, const char *sub2, int trailing_mode, const void *trailing,
                 const DrTheme *t, int hot) {
    (void)sub2;
    if (hot) dr_blend_px(s, r, dr_premul(dr_col_alpha(dr_col(t->text_primary), t->dark ? 14 : 10)));
    int icon_sz = dr_dpi(24);
    int left = r.x + dr_dpi(16);
    if (icon && *icon) {
        dr_icon_draw_in(s, icon, dr_rect(left, r.y + (r.h - icon_sz) / 2 - (sub1 ? dr_dpi(4) : 0), icon_sz, icon_sz),
                        dr_col_alpha(dr_col(t->text_secondary), 235));
        left += icon_sz + dr_dpi(24);
    }
    int right = r.x + r.w - dr_dpi(16);
    int ttlsz = (int)dr_sp(sub1 ? DR_TYPE_SCALE_SUBTITLE1 : DR_TYPE_SCALE_SUBTITLE1);
    DrRect tb = dr_rect(left, r.y, right - left - (trailing_mode ? dr_dpi(40) : 0), r.h);
    int sub = (int)dr_sp(DR_TYPE_SCALE_BODY2);
    if (sub1 && *sub1) {
        /* Deux lignes : chacune dans sa propre boite, avec un interlignage qui
         * garde les jambages (p, g) du titre au-dessus du sous-titre. */
        int th1 = (int)(ttlsz * 1.30f), gap = dr_dpi(2);
        tb.y = r.y + (r.h - (th1 + sub + gap)) / 2;
        tb.h = th1 + sub + gap;
        dr_text_center(s, dr_rect(tb.x, tb.y, tb.w, th1), title, ttlsz, DR_MED,
                       dr_col(t->text_primary), 0);
        dr_text_center(s, dr_rect(tb.x, tb.y + th1 + gap, tb.w, sub + 2), sub1, sub, DR_REG,
                       dr_col_alpha(dr_col(t->text_secondary), 200), 0);
    } else {
        dr_text_center(s, tb, title, ttlsz, DR_REG, dr_col(t->text_primary), 0);
    }
    if (trailing_mode == 1 && trailing)
        dr_text_center(s, dr_rect(r.x + r.w - dr_dpi(140), r.y, dr_dpi(124), r.h), (const char *)trailing,
                       (int)dr_sp(DR_TYPE_SCALE_BODY2), DR_MED, dr_col_alpha(dr_col(t->text_secondary), 220), 0);
    else if (trailing_mode == 2 && trailing)
        dr_text_center(s, dr_rect(r.x + r.w - dr_dpi(160), r.y, dr_dpi(144), r.h), (const char *)trailing,
                       (int)dr_sp(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(t->primary), 0);
    else if (trailing_mode == 3)
        dr_icon_draw_in(s, "chevron_right", dr_rect(r.x + r.w - dr_dpi(40), r.y + (r.h - icon_sz) / 2, icon_sz, icon_sz),
                        dr_col_alpha(dr_col(t->text_hint), 220));
}

void dr_appbar(DrSurface *s, DrRect r, const char *title, const char *nav_icon,
               const DrTheme *t, int menu_mode) {
    dr_fill(s, r, dr_col(t->surface));
    int sz = dr_dpi(24);
    int cy = r.y + r.h / 2;
    if (nav_icon && *nav_icon)
        dr_icon_draw_in(s, nav_icon, dr_rect(r.x + dr_dpi(16), cy - sz / 2, sz, sz), dr_col(t->text_primary));
    int tx = r.x + (nav_icon && *nav_icon ? dr_dpi(16 + 24 + 24) : dr_dpi(16));
    DrRect tb = dr_rect(tx, r.y, r.w - (tx - r.x) - dr_dpi(menu_mode ? 96 : 16), r.h);
    dr_text_center(s, tb, title, (int)dr_sp(DR_TYPE_SCALE_H6), DR_MED, dr_col(t->text_primary), 0);
    if (menu_mode & 1)
        dr_icon_draw_in(s, "more_vert", dr_rect(r.x + r.w - dr_dpi(16) - sz, cy - sz / 2, sz, sz), dr_col(t->text_primary));
    if (menu_mode & 2)
        dr_icon_draw_in(s, "close", dr_rect(r.x + r.w - dr_dpi(16) - sz - (menu_mode & 1 ? dr_dpi(48) : 0),
                                            cy - sz / 2, sz, sz), dr_col(t->text_primary));
}

void dr_snackbar(DrSurface *s, DrRect box, const char *text, float alpha, const DrTheme *t) {
    if (alpha <= 0) return;
    int h = dr_dpi(48);
    DrRect r = dr_rect(box.x + dr_dpi(8), box.y + box.h - h - dr_dpi(8), box.w - dr_dpi(16), h);
    r.y += (int)((1.f - alpha) * dr_dp(12));
    DrColor bg = dr_col(t->dark ? 0xFF4A4B4Du : 0xFF323232u);
    bg.a = (uint8_t)(255 * dr_clampf(alpha, 0, 1));
    dr_fill_rrect_aa(s, r, dr_dp(DR_SHAPE_CORNER_CARD), bg);
    DrColor fg = dr_col_alpha(dr_col(0xFFFFFFFFu), (uint8_t)(230 * alpha));
    dr_text_center(s, dr_rect(r.x + dr_dpi(16), r.y, r.w - dr_dpi(150), r.h), text,
                   (int)dr_sp(DR_TYPE_SCALE_BODY2), DR_REG, fg, 0);
    DrColor ac = dr_col_alpha(dr_col(t->dark ? 0xFF8AB4F8u : 0xFFBB86FCu), (uint8_t)(255 * alpha));
    dr_text_center(s, dr_rect(r.x + r.w - dr_dpi(120), r.y, dr_dpi(104), r.h), "ANNULER",
                   (int)dr_sp(DR_TYPE_SCALE_BUTTON), DR_MED, ac, 0);
}

void dr_scrollbars(DrSurface *s, DrRect track, DrScroller *sc, float now) {
    float range = sc->max - sc->min;
    if (range <= 0.5f) return;
    float vis = (float)track.h / (range + track.h);
    if (vis >= 1.f) return;
    int th = dr_dpi(3);
    int t = (int)((-sc->offset) / range * (track.h - th) + .5f);
    int len = (int)(vis * (track.h - th)) + th;
    if (len < th * 3) len = th * 3;
    uint8_t a = (uint8_t)((dr_scroller_busy(sc) ? 120 : 40) + 40);
    dr_fill_rrect_aa(s, dr_rect(track.x + track.w - th * 2, track.y + t, th, len), th / 2.f,
                     dr_col_alpha(dr_col(s->w ? 0x000000u : 0u), a));
    (void)now;
}
