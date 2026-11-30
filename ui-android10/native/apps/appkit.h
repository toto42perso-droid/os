/* appkit.h -- helpers communs aux applications DroidOS (barre d'app, puces,
 * dialogues Material, snackbars, zones tactiles minimum 48dp). */
#ifndef DR_APPKIT_H
#define DR_APPKIT_H
#include "dr/dr.h"
#include "dr/registry.h"
#include <string.h>
#include <stdio.h>

#define AK_DP(v)   dr_dpi(v)
#define AK_SP(v)   ((int)dr_sp(v))
#define AK_AREA(a) (a)
#define AK_X(a)    ((a).x)
#define AK_Y(a)    ((a).y)

typedef struct {
    DrSurface *s;
    DrRect     a;                 /* zone de la fenetre (absolue)             */
    const DrTheme *th;
    float      now;
} Ak;

static inline void ak_init(Ak *k, DrSurface *s, DrRect a, const DrTheme *th, float now) {
    k->s = s; k->a = a; k->th = th; k->now = now;
}
static inline DrRect ak_r(Ak *k, float x, float y, float w, float h) {
    return dr_rect(k->a.x + (int)(x * k->th->density + .5f), k->a.y + (int)(y * k->th->density + .5f),
                   (int)(w * k->th->density + .5f), (int)(h * k->th->density + .5f));
}
static inline int ak_d(Ak *k, float dp) { return (int)(dp * k->th->density + .5f); }


/* label aligne (gauche/centre/droite) et centre optiquement dans la boite */
static inline void ak_label(DrSurface *s, DrRect b, const char *t, int px, DrStyle st,
                            DrColor c, DrAlign al, float tracking) {
    if (!t) return;
    float cap = dr_font_capheight(px, st);
    int base = b.y + (int)(b.h / 2.f + cap / 2.f + .5f);
    int w = (int)(dr_text_width(t, px, st, tracking) + .5f);
    int x = b.x;
    if (al == DR_ALIGN_CENTER) x = b.x + (b.w - w) / 2;
    else if (al == DR_ALIGN_RIGHT) x = b.x + b.w - w;
    dr_text_draw(s, x, base, t, px, st, c, tracking);
}
/* meme chose mais en tronquant avec points de suspension si ca depasse */
static inline void ak_label_clip(DrSurface *s, DrRect b, const char *t, int px, DrStyle st,
                                 DrColor c, DrAlign al, float tracking) {
    if (!t) return;
    float cap = dr_font_capheight(px, st);
    int base = b.y + (int)(b.h / 2.f + cap / 2.f + .5f);
    float w = dr_text_width(t, px, st, tracking);
    if (w <= (float)b.w) {
        int x = b.x;
        if (al == DR_ALIGN_CENTER) x = b.x + (int)((b.w - w) / 2);
        else if (al == DR_ALIGN_RIGHT) x = b.x + b.w - (int)w;
        dr_text_draw(s, x, base, t, px, st, c, tracking);
        return;
    }
    dr_text_draw_clipped(s, b, t, px, st, c, al, 1.f, 1, true);
}

/* barre d'application : 56dp, titre 20sp medium, icons 24dp */
static inline void ak_appbar(Ak *k, const char *title, const char *nav_icon, int actions, DrRect *out_body) {
    int h = ak_d(k, 56);
    DrRect bar = dr_rect(k->a.x, k->a.y, k->a.w, h);
    dr_surface_fill(k->s, bar, dr_col(k->th->surface));
    int isz = ak_d(k, 24), pad = ak_d(k, 16);
    if (nav_icon && *nav_icon)
        dr_icon_draw_in(k->s, nav_icon, dr_rect(bar.x + pad, bar.y + (h - isz) / 2, isz, isz), dr_col(k->th->text_primary));
    int tx = bar.x + (nav_icon && *nav_icon ? pad + isz + ak_d(k, 24) : pad);
    ak_label(k->s, dr_rect(tx, bar.y, bar.w - (tx - bar.x) - ak_d(k, actions ? 96 : 16), h),
             title, AK_SP(DR_TYPE_SCALE_H6), DR_MED, dr_col(k->th->text_primary), DR_ALIGN_LEFT, 0);
    if (actions & 1) dr_icon_draw_in(k->s, "search", dr_rect(bar.x + bar.w - pad - isz - ak_d(k, 48), bar.y + (h - isz) / 2, isz, isz), dr_col(k->th->text_primary));
    if (actions & 2) dr_icon_draw_in(k->s, "more_vert", dr_rect(bar.x + bar.w - pad - isz, bar.y + (h - isz) / 2, isz, isz), dr_col(k->th->text_primary));
    if (out_body) *out_body = dr_rect(k->a.x, k->a.y + h, k->a.w, k->a.h - h);
    dr_surface_blend(k->s, dr_rect(bar.x, bar.y + h, bar.w, 1), dr_col_alpha(dr_col(k->th->divider), 255));
}

/* rangée de "chips" filtrantes (Material 2 choice chips) */
static inline void ak_chips(Ak *k, DrRect r, const char **labels, int n, int sel) {
    int x = r.x;
    int h = ak_d(k, 32);
    for (int i = 0; i < n; i++) {
        int w = (int)dr_text_width(labels[i], AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, 0) + ak_d(k, 28);
        DrRect cr = dr_rect(x, r.y + (r.h - h) / 2, w, h);
        DrColor bg = dr_col_alpha(dr_col(k->th->surface_alt), i == sel ? 255 : 180);
        DrColor bd = dr_col_alpha(dr_col(k->th->outline), i == sel ? 0 : 200);
        dr_fill_rrect_aa(k->s, cr, h / 2.f, bg);
        if (i == sel) dr_stroke_rrect(k->s, cr, h / 2.f, 1.f, dr_col_alpha(dr_col(k->th->primary), 160));
        else dr_stroke_rrect(k->s, cr, h / 2.f, 1.f, bd);
        if (i == sel) dr_icon_draw_in(k->s, "check", dr_rect(cr.x + ak_d(k, 8), cr.y + (h - ak_d(k, 16)) / 2,
                                                              ak_d(k, 16), ak_d(k, 16)), dr_col(k->th->primary));
        DrColor fg = dr_col(i == sel ? k->th->primary : k->th->text_primary);
        DrRect tb = dr_rect(cr.x + (i == sel ? ak_d(k, 28) : ak_d(k, 14)), cr.y, cr.w - ak_d(k, 28), cr.h);
        ak_label(k->s, tb, labels[i], AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, fg, DR_ALIGN_LEFT, 0);
        x += w + ak_d(k, 8);
        if (x > r.x + r.w - ak_d(k, 8)) break;
    }
}
static inline int ak_chips_hit(DrSurface *s, DrRect r, const char **labels, int n, int x, int y) {
    (void)s;
    int px = r.x, h = (int)(32 * dr_theme()->density + .5f);
    for (int i = 0; i < n; i++) {
        int w = (int)dr_text_width(labels[i], (int)(14 * dr_theme()->density), DR_REG, 0) + (int)(28 * dr_theme()->density);
        DrRect cr = dr_rect(px, r.y + (r.h - h) / 2, w, h);
        if (dr_rect_contains(cr, x, y)) return i;
        px += w + (int)(8 * dr_theme()->density);
        if (px > r.x + r.w - (int)(8 * dr_theme()->density)) break;
    }
    return -1;
}

/* dialogue Material (alert) : titre 20sp, corps 16sp, boutons alignés à droite */
static inline void ak_dialog(Ak *k, const char *title, const char *body, const char **btns, int nbtn, DrRect *out_btns) {
    DrColor scrim = { 0, 0, 0, 150 };
    dr_surface_blend(k->s, k->a, scrim);
    int w = ak_d(k, 312), h = ak_d(k, 132 + (body ? (int)(strlen(body) / 42) * 20 : 0));
    if (w > k->a.w - ak_d(k, 32)) w = k->a.w - ak_d(k, 32);
    DrRect d = dr_rect(k->a.x + (k->a.w - w) / 2, k->a.y + (k->a.h - h) / 2 - ak_d(k, 12), w, h);
    dr_elevation_shadow(k->s, d, 24, ak_d(k, DR_SHAPE_CORNER_DIALOG), .55f);
    dr_fill_rrect_aa(k->s, d, dr_dp(DR_SHAPE_CORNER_DIALOG),
                     dr_col(dr_elevated_color(k->th->surface, 8, k->th->dark)));
    dr_text_draw(k->s, d.x + ak_d(k, 24), d.y + ak_d(k, 40), title, AK_SP(DR_TYPE_SCALE_H6), DR_MED,
                 dr_col(k->th->text_primary), 0);
    if (body && *body)
        dr_text_draw_clipped(k->s, dr_rect(d.x + ak_d(k, 24), d.y + ak_d(k, 52), d.w - ak_d(k, 48), ak_d(k, 60)),
                             body, AK_SP(DR_TYPE_SCALE_BODY1), DR_REG, dr_col(k->th->text_secondary),
                             DR_ALIGN_LEFT, 1.5f, 3, false);
    int bw = ak_d(k, 64), bh = ak_d(k, 36);
    int bx = d.x + d.w - ak_d(k, 8) - nbtn * bw;
    for (int i = 0; i < nbtn; i++) {
        DrRect r = dr_rect(bx + i * bw, d.y + d.h - bh - ak_d(k, 8), bw, bh);
        if (out_btns) out_btns[i] = r;
        dr_text_center(k->s, r, btns[i], AK_SP(DR_TYPE_SCALE_BUTTON), DR_MED, dr_col(k->th->primary), dr_dp(.4f));
    }
}

/* carte + ondulation : fond élévé de Mat' */
static inline void ak_card(Ak *k, DrRect r, float elev, const char *icon, const char *title, const char *sub) {
    dr_card(k->s, r, dr_dp(DR_SHAPE_CORNER_CARD), elev, k->th);
    if (icon && *icon) {
        int isz = ak_d(k, 24);
        dr_icon_draw_in(k->s, icon, dr_rect(r.x + ak_d(k, 16), r.y + (r.h - isz) / 2, isz, isz), dr_col(k->th->primary));
    }
    int th_ = sub ? ak_d(k, 22) : r.h;
    int ty  = sub ? r.y + r.h / 2 - th_ + ak_d(k, 2) : r.y;
    if (title)
        ak_label_clip(k->s, dr_rect(r.x + ak_d(k, 56), ty, r.w - ak_d(k, 72), th_),
                      title, AK_SP(DR_TYPE_SCALE_SUBTITLE1), DR_MED, dr_col(k->th->text_primary), DR_ALIGN_LEFT, 0);
    if (sub)
        ak_label_clip(k->s, dr_rect(r.x + ak_d(k, 56), r.y + r.h / 2 + ak_d(k, 2), r.w - ak_d(k, 72), th_),
                      sub, AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(k->th->text_secondary), DR_ALIGN_LEFT, 0);
}
#endif /* DR_APPKIT_H */
