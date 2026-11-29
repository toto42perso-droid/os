/* calc.c -- Calculatrice : evaluateur recursive-descent reel (pas d'eval()
 * maison limitee), historique persistant, pave 4x5 + rangee scientifique.
 * L'affichage est en haut, aligne a droite, comme Material Calculator. */
#include "appkit.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <ctype.h>
#include <math.h>
#include <unistd.h>
#include <sys/stat.h>

#define MAXH 40
typedef struct { char expr[128]; char res[48]; } HEntry;

typedef struct {
    char   e[256];
    int    n;                    /* longueur de e                              */
    char   out[48];
    int    fresh;               /* 1 = le prochain chiffre remplace le resultat */
    HEntry h[MAXH]; int nh;
    int    sci;                 /* rangee scientifique                        */
    int    err;
    float  press;
    int    hot;
    DrRect key[40], pad, b_tog;
    int    nkey;
    double ans; int ans_flag;
    DrScroller sc;
} Calc;

/* ------------------------------------------------------------ evaluation --- */
typedef struct { const char *p; double ans; int bad; } P;
static double ev(P *z);
static void skip(P *z) { while (*z->p == ' ') z->p++; }
static int csfx(const char *p, const char *k) { size_t l = strlen(k); return !strncasecmp(p, k, l) ? (int)l : 0; }
static double term(P *z);
static double power(P *z) {
    double b;
    skip(z);
    if (*z->p == '-') { z->p++; b = -power(z); return b; }
    if (*z->p == '(') {
        z->p++; b = ev(z); skip(z);
        if (*z->p == ')') z->p++; else z->bad = 1;
    } else {
        int k;
        if ((k = csfx(z->p, "ans"))) { z->p += k; b = z->ans; }
        else if ((k = csfx(z->p, "pi"))) { z->p += k; b = 3.14159265358979; }
        else if ((k = csfx(z->p, "tau"))) { z->p += k; b = 6.28318530717959; }
        else if ((k = csfx(z->p, "e")) && !isdigit((unsigned char)z->p[k]) && z->p[k] != '^') { z->p += k; b = 2.71828182845905; }
        else if ((k = csfx(z->p, "sqrt"))) { z->p += k; skip(z); double v = power(z); b = sqrt(v < 0 ? (z->bad = 1, 0) : v); }
        else if ((k = csfx(z->p, "cbrt"))) { z->p += k; skip(z); b = cbrt(power(z)); }
        else if ((k = csfx(z->p, "ln"))) { z->p += k; skip(z); b = log(power(z)); }
        else if ((k = csfx(z->p, "log"))) { z->p += k; skip(z); b = log10(power(z)); }
        else if ((k = csfx(z->p, "sin"))) { z->p += k; skip(z); b = sin(power(z)); }
        else if ((k = csfx(z->p, "cos"))) { z->p += k; skip(z); b = cos(power(z)); }
        else if ((k = csfx(z->p, "tan"))) { z->p += k; skip(z); b = tan(power(z)); }
        else if ((k = csfx(z->p, "abs"))) { z->p += k; skip(z); b = fabs(power(z)); }
        else {
            char *end;
            b = strtod(z->p, &end);
            if (end == z->p) { z->bad = 1; return 0; }
            z->p = end;
        }
    }
    skip(z);
    if (*z->p == '%') { z->p++; b /= 100.0; skip(z); }
    if (*z->p == '^') { z->p++; double ex = power(z); b = pow(b, ex); }
    return b;
}
static double term(P *z) {
    double v = power(z);
    for (;;) {
        skip(z);
        char op = *z->p;
        if (op == '*') { z->p++; if (z->p[0] == '*') { z->p++; v = pow(v, power(z)); } else v *= power(z); }
        else if (op == '/') { z->p++; double q = power(z); if (q == 0) { z->bad = 1; return 0; } v /= q; }
        else break;
    }
    return v;
}
static double ev(P *z) {
    double v = term(z);
    for (;;) {
        skip(z);
        char op = *z->p;
        if (op == '+') { z->p++; v += term(z); }
        else if (op == '-') { z->p++; v -= term(z); }
        else break;
    }
    return v;
}
static int calc_eval(Calc *c, char *out, int cap, double *val) {
    P z = { c->e, val ? *val : 0, 0 };
    if (c->ans_flag) z.ans = c->ans;
    double v = ev(&z);
    while (*z.p == ' ') z.p++;
    if (z.bad || *z.p || !(v == v)) return -1;
    if (fabs(v) > 1e18 || (fabs(v) < 1e-9 && v != 0)) snprintf(out, cap, "%.6e", v);
    else {
        snprintf(out, cap, "%.10g", v);
        size_t L = strlen(out);
        if (L && out[L - 1] == '.') out[L - 1] = 0;
    }
    if (val) *val = v;
    return 0;
}
static const char *state_file(void) {
    static char p[256];
    if (p[0]) return p;
    const char *d = getenv("DROID_STATE_DIR");
    if (!d || !*d) d = access("/var/lib/droid", W_OK) == 0 ? "/var/lib/droid" : (getenv("HOME") ? getenv("HOME") : ".");
    snprintf(p, sizeof p, "%s/.droid-calc", d);
    return p;
}
static void h_save(Calc *c) {
    FILE *f = fopen(state_file(), "w");
    if (!f) return;
    for (int i = 0; i < c->nh; i++) fprintf(f, "%s\t%s\n", c->h[i].expr, c->h[i].res);
    fclose(f);
}
static void h_load(Calc *c) {
    FILE *f = fopen(state_file(), "r");
    if (!f) return;
    while (c->nh < MAXH && fscanf(f, "%127[^\t]\t%47[^\n]\n", c->h[c->nh].expr, c->h[c->nh].res) == 2) c->nh++;
    fclose(f);
}

/* ------------------------------------------------------------------ clavier */
typedef struct { const char *lbl; const char *ins; int kind; } Key;
enum { KY_DIG, KY_OP, KY_FN, KY_CLR, KY_DEL, KY_EQ, KY_TOG };

static int calc_layout(Calc *c, DrRect area, Key *out, int cap) {
    int n = 0;
    static const Key K_MAIN[26] = {
        { "C", "C", KY_CLR }, { "( ", "(", KY_OP }, { " )", ")", KY_OP }, { "%", "%", KY_OP },
        { "7", "7", KY_DIG }, { "8", "8", KY_DIG }, { "9", "9", KY_DIG }, { "÷", "/", KY_OP },
        { "4", "4", KY_DIG }, { "5", "5", KY_DIG }, { "6", "6", KY_DIG }, { "×", "*", KY_OP },
        { "1", "1", KY_DIG }, { "2", "2", KY_DIG }, { "3", "3", KY_DIG }, { "−", "-", KY_OP },
        { "0", "0", KY_DIG }, { ",", ".", KY_DIG }, { "ans", "ans", KY_FN }, { "+", "+", KY_OP },
    };
    static const Key K_SCI[24] = {
        { "C", "C", KY_CLR }, { "π", "pi", KY_FN }, { "e", "e", KY_FN }, { "^", "^", KY_OP },
        { "sin", "sin(", KY_FN }, { "cos", "cos(", KY_FN }, { "tan", "tan(", KY_FN }, { "÷", "/", KY_OP },
        { "√", "sqrt(", KY_FN }, { "ln", "ln(", KY_FN }, { "log", "log(", KY_FN }, { "×", "*", KY_OP },
        { "abs", "abs(", KY_FN }, { "7", "7", KY_DIG }, { "8", "8", KY_DIG }, { "−", "-", KY_OP },
        { "9", "9", KY_DIG }, { ",", ".", KY_DIG }, { "ans", "ans", KY_FN }, { "+", "+", KY_OP },
        { "4", "4", KY_DIG }, { "5", "5", KY_DIG }, { "6", "6", KY_DIG }, { "=", "=", KY_EQ },
    };
    const Key *K = c->sci ? K_SCI : K_MAIN;
    int nk = c->sci ? 24 : 20;
    DrRect pad = dr_rect(area.x + dr_dpi(10), area.y + area.h - dr_dpi(10) - nk / 4 * dr_dpi(56),
                         area.w - dr_dpi(20), nk / 4 * dr_dpi(56));
    int cw = pad.w / 4, ch = pad.h / (nk / 4);
    for (int i = 0; i < nk && n < cap; i++) {
        out[n] = K[i];
        c->key[n] = dr_rect(pad.x + (i % 4) * cw + 2, pad.y + (i / 4) * ch + 2, cw - 4, ch - 4);
        n++;
    }
    c->nkey = n;
    c->pad = pad;
    return n;
}

static void disp(const char *e, char *o, int cap) {
    /* l'evaluateur travaille sur de l'ASCII ; l'affichage remplace les
     * operateurs par leurs glyphes typographiques. */
    int j = 0;
    for (const char *p = e; *p && j < cap - 4; p++) {
        const char *rep = NULL;
        if (*p == '*') { if (p[1] == '*') continue; rep = "×"; }
        else if (*p == '/') rep = "÷";
        else if (*p == '-') rep = "−";
        if (rep) { int l = (int)strlen(rep); memcpy(o + j, rep, (size_t)l); j += l; }
        else o[j++] = *p;
    }
    o[j] = 0;
}
static void calc_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Calc *c = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    DrRect body;
    ak_appbar(&k, "Calculatrice", "functions", 2, &body);
    int top = body.y + dr_dpi(6);
    int hmax = (int)(area.h * .30f);
    DrRect show = dr_rect(body.x + dr_dpi(16), top, body.w - dr_dpi(32), hmax);
    char e1[300];
    disp(c->e, e1, sizeof e1);
    int elen = (int)strlen(e1);
    /* l'expression peut deborder : on la montre alignee a droite, en petit   */
    ak_label_clip(d, dr_rect(show.x, show.y + show.h - dr_dpi(64), show.w, dr_dpi(26)),
                  elen > 34 ? e1 + (elen - 34) : e1, AK_SP(DR_TYPE_SCALE_BODY1), DR_REG,
                  dr_col(th->text_secondary), DR_ALIGN_RIGHT, 0);
    ak_label_clip(d, dr_rect(show.x, show.y + show.h - dr_dpi(36), show.w, dr_dpi(36)),
                  c->out, c->err ? (int)dr_sp(20) : (int)dr_sp(34), DR_MED,
                  dr_col(c->err ? th->error : th->text_primary), DR_ALIGN_RIGHT, 0);
    double v; char probe[48];
    if (!c->err && !c->fresh && calc_eval(c, probe, sizeof probe, &v) == 0 && strcmp(probe, c->out)) {
        /* apercu du resultat en cours de frappe                              */
        ak_label(d, dr_rect(show.x, show.y + show.h - dr_dpi(88), show.w, dr_dpi(18)),
                 probe, AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col(th->text_hint), DR_ALIGN_RIGHT, 0);
    }
    dr_surface_blend(d, dr_rect(show.x, show.y + show.h + dr_dpi(4), show.w, 1), dr_col_alpha(dr_col(th->divider), 150));
    Key keys[26];
    calc_layout(c, area, keys, 26);
    for (int i = 0; i < c->nkey; i++) {
        DrRect r = c->key[i];
        int big = keys[i].kind == KY_EQ;
        DrColor bg = dr_col_alpha(dr_col(th->surface_alt), big ? 255 : 190);
        if (keys[i].kind == KY_OP) bg = dr_col_alpha(dr_col(th->surface_raised ? th->surface_raised : th->surface_alt), 230);
        if (c->sci && keys[i].kind == KY_FN) bg = dr_col_alpha(dr_col(th->surface_alt), 255);
        dr_fill_rrect_aa(d, r, dr_dp(DR_SHAPE_CORNER_BUTTON), bg);
        if (c->hot == i) dr_surface_blend(d, r, dr_col_alpha(dr_col(th->text_primary), 22));
        DrColor fg = dr_col(th->text_primary);
        if (keys[i].kind == KY_EQ) fg = dr_col(th->on_primary);
        else if (keys[i].kind == KY_CLR) fg = dr_col(th->primary);
        else if (keys[i].kind == KY_OP) fg = dr_col(th->text_primary);
        ak_label(d, r, keys[i].lbl, (int)dr_sp(keys[i].kind == KY_FN ? 14 : 20), keys[i].kind == KY_FN ? DR_REG : DR_MED,
                 fg, DR_ALIGN_CENTER, 0);
    }
    /* bascule scientific / effacer l'historique                              */
    DrRect tg = dr_rect(body.x + dr_dpi(4), body.y + dr_dpi(14), dr_dpi(44), dr_dpi(28));
    dr_icon_draw_in(d, c->sci ? "calculate" : "functions", dr_rect(tg.x + dr_dpi(10), tg.y, dr_dpi(24), dr_dpi(24)),
                    dr_col(th->text_primary));
    c->b_tog = tg;
    /* historique : sous l'affichage, au-dessus du pave                       */
    DrRect hl = dr_rect(body.x, show.y + show.h + dr_dpi(8), body.w, c->pad.y - (show.y + show.h + dr_dpi(8)) - dr_dpi(6));
    if (hl.h > dr_dpi(30) && c->nh) {
        int rh = dr_dpi(38);
        dr_scroller_set_bounds(&c->sc, hl.h - c->nh * rh > 0 ? 0 : hl.h - c->nh * rh, 0);
        dr_surface_push_clip(d, hl);
        for (int i = 0; i < c->nh; i++) {
            int y = hl.y + i * rh + (int)c->sc.offset;
            if (y + rh < hl.y || y > hl.y + hl.h) continue;
            char one[256];
            snprintf(one, sizeof one, "%s = %s", c->h[i].expr, c->h[i].res);
            dr_text_draw_clipped(d, dr_rect(hl.x + dr_dpi(16), y, hl.w - dr_dpi(32), rh), one,
                                 AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(th->text_hint), DR_ALIGN_RIGHT, 1.f, 1, true);
        }
        dr_surface_pop_clip(d);
        dr_scrollbars(d, hl, &c->sc, now);
    }
}
static void push(Calc *c, const char *s) {
    size_t l = strlen(s);
    if (c->n + (int)l >= (int)sizeof c->e - 1) return;
    memcpy(c->e + c->n, s, l); c->n += (int)l; c->e[c->n] = 0;
}
static int calc_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Calc *c = a->ud;
    const DrTheme *th = dr_theme();
    (void)th;
    if (e->type == DR_EV_DOWN) { dr_scroller_drag_start(&c->sc, now); c->hot = -1; return 1; }
    if (e->type == DR_EV_MOVE) { dr_scroller_drag_to(&c->sc, e->dy, now); return 1; }
    if (e->type == DR_EV_UP) { dr_scroller_fling(&c->sc, e->vy); c->hot = -1; return 1; }
    if (e->type != DR_EV_TAP) return 0;
    int x = (int)e->x, y = (int)e->y;
    if (dr_rect_contains(c->b_tog, x, y)) { c->sci ^= 1; return 1; }
    for (int i = 0; i < c->nkey; i++) {
        if (!dr_rect_contains(c->key[i], x, y)) continue;
        Key *k = NULL;
        Key keys[26];
        int n = calc_layout(c, area, keys, 26);
        if (i < n) k = &keys[i];
        if (!k) return 1;
        c->hot = -1;
        if (!strcmp(k->ins, "C")) { c->e[0] = 0; c->n = 0; c->out[0] = 0; c->err = 0; c->fresh = 0; }
        else if (k->kind == KY_EQ) {
            double v = 0; char o[48];
            if (calc_eval(c, o, sizeof o, &v) == 0) {
                snprintf(c->out, sizeof c->out, "%s", o);
                if (c->nh < MAXH) {
                    /* copie explicite : l'expression peut depasser expr[], la
                     * troncature est assumee (snprintf sur deux membres de `c`
                     * serait signale -Wrestrict). */
                    size_t el = strlen(c->e);
                    if (el >= sizeof c->h[c->nh].expr) el = sizeof c->h[c->nh].expr - 1;
                    memcpy(c->h[c->nh].expr, c->e, el);
                    c->h[c->nh].expr[el] = 0;
                    snprintf(c->h[c->nh].res, sizeof c->h[0].res, "%s", o);
                    c->nh++;
                    h_save(c);
                }
                c->ans = v;
                c->ans_flag = 1;
                c->fresh = 1;
                c->err = 0;
            } else { c->err = 1; snprintf(c->out, sizeof c->out, "Erreur"); }
        } else if (k->kind == KY_DEL || !strcmp(k->ins, "<")) { if (c->n) c->e[--c->n] = 0; }
        else {
            if (c->fresh && (k->kind == KY_DIG)) { c->e[0] = 0; c->n = 0; c->fresh = 0; }
            push(c, k->ins);
            double v; char o[48];
            if (!c->err && calc_eval(c, o, sizeof o, &v) == 0) snprintf(c->out, sizeof c->out, "%s", o);
        }
        return 1;
    }
    /* backspace sur le bord droit de l'affichage                             */
    DrRect bs = dr_rect(area.x + area.w - dr_dpi(56), area.y + dr_dpi(56), dr_dpi(44), dr_dpi(40));
    if (dr_rect_contains(bs, x, y)) { if (c->n) c->e[--c->n] = 0; return 1; }
    return 0;
}
static void calc_tick(DrAppInst *a, float now) { dr_scroller_update(&((Calc *)a->ud)->sc, now); }
static int calc_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Calc *c = calloc(1, sizeof *c);
    snprintf(c->out, sizeof c->out, "0");
    dr_scroller_init(&c->sc, 0, 0);
    h_load(c);
    a->ud = c;
    return 0;
}
static void calc_destroy(DrAppInst *a) { free(a->ud); a->ud = NULL; }

const DrAppDef droid_calc_appdef = {
    .id = "com.droid.calc", .label = "Calcul", .icon = "calculate", .bg = 0x121212,
    .create = calc_create, .destroy = calc_destroy, .draw = calc_draw,
    .event = calc_event, .tick = calc_tick,
};
