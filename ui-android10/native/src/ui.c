/* ui.c -- theme, animations (courbes Material), machine de gestes, scroller a inertie.
 *
 * Les interpolateurs sont les courbes reelles de Material Design 2 :
 * standard cubic-bezier(.4,0,.2,1), decelerate (0,0,.2,1), accelerate (.4,0,1,1).
 * Le scroller reproduit le modele Android OverScroller : deceleration exponentielle
 * du fling + ressort (overscroll) de 0.42 d'amortissement aux bornes.
 */
#include "dr/dr.h"
#include "dr_internal.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

/* ------------------------------------------------------------- bezier --- */

static float bez1(const float *p, float u) {           /* axe X ou Y d'un bezier */
    float v = 1 - u;
    return 3 * v * v * u * p[0] + 3 * v * u * u * p[2] + u * u * u;
}
static float bez1d(const float *p, float u) {
    float v = 1 - u;
    return 3 * v * v * p[0] + 6 * v * u * (p[2] - p[0]) + 3 * u * u * (1 - p[2]);
}
/* t = temps normalise [0..1] -> progression normalisee */
float dr_bezier(const float *p, float t) {
    if (t <= 0) return 0;
    if (t >= 1) return 1;
    float u = t;
    for (int i = 0; i < 6; i++) {                     /* Newton-Raphson        */
        float x = bez1(p, u) - t;
        float d = bez1d(p, u);
        if (fabsf(d) < 1e-5f) break;
        u -= x / d;
        if (u < 0) { u = 0; }
        if (u > 1) { u = 1; }
    }
    for (int i = 0; i < 4; i++) {                     /* refinement            */
        float x = bez1(p, u);
        if (fabsf(x - t) < 1e-4f) break;
        if (x < t) u += (1 - u) * .5f; else u -= u * .5f;
    }
    return bez1(p + 1, u);
}
void dr_tween_start(DrTween *t, float from, float to, float dur_ms, const float *ease) {
    t->t0 = 0; t->d = dur_ms > 0 ? dur_ms : 1; t->from = from; t->to = to;
    t->done = 0; t->ease = ease;
}
float dr_tween_value(DrTween *t, float now_ms) {
    if (t->d <= 0 || t->done) return t->to;
    float e = (now_ms - t->t0) / t->d;
    if (e <= 0) return t->from;
    if (e >= 1) { t->done = 1; return t->to; }
    float p = t->ease ? dr_bezier(t->ease, e) : e;
    return t->from + (t->to - t->from) * p;
}

/* -------------------------------------------------------------- theme --- */

static DrTheme g_theme;
void dr_theme_set(DrTheme *t, bool dark, float density) {
    memset(t, 0, sizeof *t);
    t->dark = dark; t->density = density > 0 ? density : 1.f;
#define KF(UP, lo) t->lo = dark ? DR_C_DARK_##UP : DR_C_LIGHT_##UP
    KF(BACKGROUND, background); KF(SURFACE, surface); KF(SURFACE_ALT, surface_alt);
    KF(SURFACE_RAISED, surface_raised); KF(OUTLINE, outline);
    KF(TEXT_PRIMARY, text_primary); KF(TEXT_SECONDARY, text_secondary);
    KF(TEXT_HINT, text_hint); KF(DIVIDER, divider);
    KF(PRIMARY, primary); KF(ON_PRIMARY, on_primary); KF(ACCENT_SWITCH_ON, accent_switch_on);
    KF(RIPPLE, ripple); KF(SCRIM, scrim);
    KF(QS_BG, qs_bg); KF(QS_TILE_OFF, qs_tile_off); KF(QS_TILE_ON, qs_tile_on);
    KF(SUCCESS, success); KF(ERROR, error); KF(WARNING, warning);
    KF(WALL_A, wall_a); KF(WALL_B, wall_b); KF(WALL_C, wall_c);
#undef KF
    t->ripple &= 0x00FFFFFF;
}
const DrTheme *dr_theme(void) { return &g_theme; }
void dr_theme_install(const DrTheme *t) { g_theme = *t; }
float dr_dp(float dp) { return dp * g_theme.density; }
int   dr_dpi(float dp) { return (int)(dp * g_theme.density + 0.5f); }
float dr_sp(float sp) { return sp * g_theme.density; }

/* ------------------------------------------------------------ pointer --- */

void dr_pointer_init(DrPointer *p) {
    memset(p, 0, sizeof *p);
    p->slop = dr_dp(8);
    p->longpress_ms = 400;
    p->min_fling = 900;
}
int dr_pointer_feed(DrPointer *p, int down, float x, float y, float t, DrEvent *ev) {
    memset(ev, 0, sizeof *ev);
    ev->x = x; ev->y = y; ev->t = t;
    if (down && !p->down) {
        p->down = 1; p->moved = 0; p->longpress_fired = 0;
        p->sx = p->lx = x; p->sy = p->ly = y; p->px = x; p->py = y;
        p->t0 = p->tp = t; p->tl = t; p->vx = p->vy = 0;
        ev->type = DR_EV_DOWN; ev->phase = 0;
        return 1;
    }
    if (!down && p->down) {
        float dx = x - p->sx, dy = y - p->sy;
        int moved = p->moved;
        float dur = t - p->t0;
        p->down = 0;
        ev->dx = dx; ev->dy = dy; ev->vx = p->vx; ev->vy = p->vy; ev->phase = 2;
        if (moved && (fabsf(dx) > dr_dp(24) || fabsf(dy) > dr_dp(24)) &&
            (fabsf(p->vx) > 60 || fabsf(p->vy) > 60 || fabsf(dx) > dr_dp(64) || fabsf(dy) > dr_dp(64))) {
            ev->type = DR_EV_SWIPE;
        } else if (!moved && dur < 350 && !p->longpress_fired) {
            ev->type = DR_EV_TAP;
        } else if (!moved && p->longpress_fired) {
            ev->type = DR_EV_UP;
        } else {
            ev->type = DR_EV_UP;
        }
        p->moved = 0; p->hot = 0;
        return 1;
    }
    if (down && p->down) {
        float dtx = x - p->px, dty = y - p->py;
        float dt = t - p->tp;
        if (dt > 0.001f) {
            p->vx = p->vx * .6f + (dtx / dt * 1000.f) * .4f;
            p->vy = p->vy * .6f + (dty / dt * 1000.f) * .4f;
        }
        p->px = x; p->py = y; p->tp = t;
        float dx = x - p->sx, dy = y - p->sy;
        ev->dx = dx; ev->dy = dy; ev->vx = p->vx; ev->vy = p->vy; ev->phase = 1;
        if (!p->moved && hypotf(dx, dy) > p->slop) {
            p->moved = 1;
            ev->type = DR_EV_DRAG;
            return 1;
        }
        p->lx = x; p->ly = y;
        if (!p->moved && !p->longpress_fired && t - p->t0 >= p->longpress_ms) {
            p->longpress_fired = 1;
            ev->type = DR_EV_LONGPRESS;
            return 1;
        }
        if (p->moved) { ev->type = DR_EV_MOVE; return 1; }
        return 0;
    }
    return 0;
}

/* ---------------------------------------------------------- scroller --- */

void dr_scroller_init(DrScroller *s, float min, float max) {
    memset(s, 0, sizeof *s);
    s->min = min; s->max = max; s->fling_decay = 3.2f;
}
void dr_scroller_set_bounds(DrScroller *s, float min, float max) {
    s->min = min; s->max = max;
    if (s->offset < min) s->offset = min;
    if (s->offset > max) s->offset = max;
    if (s->min > s->max) s->max = s->min;
}
void dr_scroller_drag_start(DrScroller *s, float t_ms) { s->dragging = 1; s->vel = 0; s->last_t = t_ms; s->t0 = 0; }
void dr_scroller_drag_to(DrScroller *s, float dy, float t_ms) {
    float d = dy;
    if ((s->offset < s->min && d < 0) || (s->offset > s->max && d > 0)) d *= DR_MOTION_OVERSCROLL_DAMPING;
    s->offset += d;
    s->overscroll = (s->offset < s->min || s->offset > s->max);
    s->last_t = t_ms;
}
void dr_scroller_fling(DrScroller *s, float vel) { s->vel = vel; s->dragging = 0; }
void dr_scroller_anim_to(DrScroller *s, float target, float dur, const float *ease) {
    dr_tween_start(&s->tw, s->offset, target, dur, ease);
    s->tw.t0 = s->last_t;
    s->anim = 1; s->vel = 0; s->dragging = 0;
}
void dr_scroller_update(DrScroller *s, float t_ms) {
    float dt = (t_ms - s->last_t) / 1000.f;
    s->last_t = t_ms;
    if (dt <= 0) dt = 1 / 60.f;
    if (dt > 0.05f) dt = 0.05f;
    if (s->dragging) return;
    if (s->anim) {
        float v = dr_tween_value(&s->tw, t_ms);
        s->offset = v;
        if (s->tw.done) { s->anim = 0; s->overscroll = 0; }
        return;
    }
    if (fabsf(s->vel) > 1.f) {
        s->offset -= s->vel * dt;                       /* sens: dy negatif = avance */
        float k = expf(-s->fling_decay * dt);
        s->vel *= k;
        if (s->offset < s->min) { s->offset = s->min; s->vel = 0; s->overscroll = 0; }
        if (s->offset > s->max) { s->offset = s->max; s->vel = 0; s->overscroll = 0; }
    } else if (s->offset < s->min || s->offset > s->max) {
        float target = s->offset < s->min ? s->min : s->max;
        dr_scroller_anim_to(s, target, DR_MOTION_DURATION_STANDARD, DR_EASE_DECELERATE);
    }
}
bool dr_scroller_busy(DrScroller *s) {
    return s->dragging || s->anim || fabsf(s->vel) > 1.f;
}
void dr_scroller_tick_bounce(DrScroller *s) {
    if (!s->dragging && (s->offset < s->min || s->offset > s->max))
        dr_scroller_anim_to(s, s->offset < s->min ? s->min : s->max,
                            DR_MOTION_DURATION_STANDARD, DR_EASE_DECELERATE);
}
