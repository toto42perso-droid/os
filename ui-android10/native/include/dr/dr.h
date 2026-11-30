/* dr/dr.h -- libdroidui : toolkit de rendu natif pour DroidOS (Android 10 UI).
 *
 * Contraintes de conception :
 *   - aucune dependance hors libc/libm (pas de X11, cairo, skia, freetype, SDL)
 *   - rendu logiciel RGBA8888 alpha premultiplie, rasterization vectorielle AA
 *   - deterministe : les memes sources servent au shell embarque ET au rendu
 *     de verification hors-cible (snapshot PNG + bench FPS)
 *
 * Licences des assets : Roboto & Material Icons (Apache-2.0, Google).
 */
#ifndef DR_DR_H
#define DR_DR_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "dr/tokens.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- types --- */

typedef uint32_t DrPixel;          /* 0xAARRGGBB, alpha PREMULTIPLIE        */
typedef struct { float x, y; }     DrPt;
typedef struct { int x, y, w, h; } DrRect;
typedef struct { int x, y; } DrSizeI;
typedef struct { float x, y; } DrSizeF;

/* Courbes Material (tableaux init via tokens.h) */
static const float DR_EASE_STANDARD[]   __attribute__((unused)) = DR_MOTION_EASING_STANDARD_X;
static const float DR_EASE_DECELERATE[] __attribute__((unused)) = DR_MOTION_EASING_DECELERATE_X;
static const float DR_EASE_ACCELERATE[] __attribute__((unused)) = DR_MOTION_EASING_ACCELERATE_X;
static const float DR_EASE_EMPHASIZED[] __attribute__((unused)) = DR_MOTION_EASING_EMPHASIZED_X;
static const float DR_EASE_SHARP[]      __attribute__((unused)) = DR_MOTION_EASING_SHARP_X;

typedef struct { uint8_t r, g, b, a; } DrColor;   /* a = non-premultiplie   */

static inline uint32_t dr_u8(uint32_t v) { return v > 255 ? 255 : v; }

static inline DrColor dr_col(uint32_t argb) {
    DrColor c; c.a = (argb >> 24) & 0xFF; c.r = (argb >> 16) & 0xFF;
    c.g = (argb >> 8) & 0xFF; c.b = argb & 0xFF; return c;
}
static inline DrColor dr_col_alpha(DrColor c, uint8_t a) { c.a = a; return c; }
static inline DrPixel dr_premul(DrColor c) {
    uint32_t a = c.a;
    return (a << 24) | ((c.r * a / 255) << 16) | ((c.g * a / 255) << 8) | (c.b * a / 255);
}
static inline DrPixel dr_rgb_opaque(uint32_t rgb) { return 0xFF000000u | (rgb & 0xFFFFFFu); }
static inline uint32_t dr_mix(uint32_t a, uint32_t b, float t) {   /* 8b, non premult */
    DrColor ca = dr_col(a | 0xFF000000u), cb = dr_col(b | 0xFF000000u);
    DrColor o;
    o.r = (uint8_t)(ca.r + (cb.r - ca.r) * t + 0.5f);
    o.g = (uint8_t)(ca.g + (cb.g - ca.g) * t + 0.5f);
    o.b = (uint8_t)(ca.b + (cb.b - ca.b) * t + 0.5f);
    o.a = (uint8_t)(ca.a + (cb.a - ca.a) * t + 0.5f);
    return ((uint32_t)o.a << 24) | ((uint32_t)o.r << 16) | ((uint32_t)o.g << 8) | o.b;
}
/* src-over, dst non premultiplie suppose opaque (cas des fonds) */
static inline DrPixel dr_over(DrPixel src, DrPixel dst) {
    uint32_t sa = src >> 24;
    if (sa == 255) return src;
    uint32_t ia = 255 - sa;
    return (((sa + ((dst >> 24) * ia) / 255) << 24) |
            ((((src >> 16 & 255) + ((dst >> 16 & 255) * ia) / 255) << 16)) |
            ((((src >> 8 & 255) + ((dst >> 8 & 255) * ia) / 255) << 8)) |
            (((src & 255) + ((dst & 255) * ia) / 255)));
}

static inline bool dr_rect_empty(DrRect r) { return r.w <= 0 || r.h <= 0; }
static inline DrRect dr_rect(int x, int y, int w, int h) { DrRect r = {x,y,w,h}; return r; }
static inline DrRect dr_rect_in(DrRect r, int d) { r.x += d; r.y += d; r.w -= 2*d; r.h -= 2*d; return r; }
DrRect dr_rect_intersect(DrRect a, DrRect b);
bool   dr_rect_contains(DrRect a, int x, int y);

/* ------------------------------------------------------------ surface --- */

typedef struct DrSurface {
    int      w, h;
    int      stride;            /* en pixels */
    DrPixel *px;
    DrRect   clip;              /* pile de clipping geree par dr_push_clip */
    DrRect   clipstack[16];
    int      nclip;
    DrRect   damage;            /* region a recomposer, accumulatee */
    int      owns;              /* 1 = le tampon est alloue par nous */
} DrSurface;

DrSurface *dr_surface_new(int w, int h);
DrSurface *dr_surface_wrap(int w, int h, int stride, DrPixel *px);
void       dr_surface_free(DrSurface *s);
void       dr_surface_clear(DrSurface *s, DrPixel c);
void       dr_surface_fill(DrSurface *s, DrRect r, DrColor c);            /* remplace            */
void       dr_surface_blend(DrSurface *s, DrRect r, DrColor c);           /* src-over            */
void       dr_surface_fill_px(DrSurface *s, DrRect r, DrPixel c);         /* pixel premultiplie  */
void       dr_surface_blend_px(DrSurface *s, DrRect r, DrPixel c);
void       dr_surface_blend_tint(DrSurface *s, DrRect r, uint8_t a, DrColor tint);
void       dr_surface_copy(DrSurface *d, DrRect src, DrSurface *s, int dx, int dy);
void       dr_surface_blit(DrSurface *d, int dx, int dy, DrSurface *s);
/* blit filtre (bilineaire ou proche) vers un rectangle : vignettes de taches,
 * transition du tiroir, zoom de la galerie */
void       dr_surface_blit_scaled(DrSurface *d, DrRect dst, DrSurface *s, float alpha, int filter);
/* copie 1:1 avec un alpha global (premultiplie) */
void       dr_surface_blit_alpha(DrSurface *d, int dx, int dy, DrSurface *s, float alpha);   /* premult src-over */
void       dr_surface_blit_masked(DrSurface *d, int dx, int dy, DrSurface *s, const uint8_t *mask, int mstride);
void       dr_surface_blur_box(DrSurface *s, DrRect r, int radius, int passes);
void       dr_surface_push_clip(DrSurface *s, DrRect r);
void       dr_surface_pop_clip(DrSurface *s);
void       dr_surface_damage(DrSurface *s, DrRect r);
void       dr_surface_damage_all(DrSurface *s);

/* --------------------------------------------------------------- draw --- */

void dr_fill_rrect(DrSurface *s, DrRect r, float radius, DrColor c);
void dr_fill_rrect_aa(DrSurface *s, DrRect r, float radius, DrColor c);  /* bords AA   */
void dr_stroke_rrect(DrSurface *s, DrRect r, float radius, float w, DrColor c);
void dr_stroke_rect(DrSurface *s, DrRect r, int w, DrColor c);
void dr_fill_circle(DrSurface *s, int cx, int cy, float radius, DrColor c);
void dr_fill_oval(DrSurface *s, DrRect r, DrColor c);
void dr_gradient_v(DrSurface *s, DrRect r, uint32_t top, uint32_t bottom);
void dr_gradient_h(DrSurface *s, DrRect r, uint32_t left, uint32_t right);
void dr_gradient_radial(DrSurface *s, DrRect r, int cx, int cy, int radius, uint32_t inner, uint32_t outer);
void dr_line(DrSurface *s, int x0, int y0, int x1, int y1, float w, DrColor c);
/* Ombre d'elevation Material : penombre cle + ambiante, approx. analytique. */
/* orthographes courtes, equivalentes aux dr_surface_* correspondants */
static inline void dr_fill(DrSurface *s, DrRect r, DrColor c)  { dr_surface_fill(s, r, c); }
static inline void dr_blend(DrSurface *s, DrRect r, DrColor c) { dr_surface_blend(s, r, c); }
static inline void dr_fill_px(DrSurface *s, DrRect r, DrPixel c)  { dr_surface_fill_px(s, r, c); }
static inline void dr_blend_px(DrSurface *s, DrRect r, DrPixel c) { dr_surface_blend_px(s, r, c); }

void dr_elevation_shadow(DrSurface *s, DrRect card, float elevation, float radius, float opacity);
/* Surface elevee = fond + overlay blanc (sombre) selon la table d'elevation */
uint32_t dr_elevated_color(uint32_t base, float elevation, bool dark);
void dr_ripple(DrSurface *s, DrRect bounds, float radius, float cx, float cy, float maxr, float progress, DrColor color);

/* --------------------------------------------------------------- path --- */

typedef struct DrPath DrPath;
DrPath *dr_path_new(void);
void    dr_path_free(DrPath *p);
void    dr_path_reset(DrPath *p);
/* Parse du pathData SVG (M L H V C S Q T A Z, absolu + relatif).
 * `sc` = facteur d'echelle applique aux coordonnees, (dx,dy) translation. */
int     dr_path_parse(DrPath *p, const char *d, float sc, float dx, float dy);
void    dr_path_fill(DrSurface *s, DrPath *p, DrColor c);
void    dr_path_bounds(DrPath *p, DrRect *out);
int     dr_path_count(DrPath *p);          /* nb de sous-traces */

/* Jeu d'icones vectorielles (fichier .dri genere depuis material-design-icons) */
int         dr_icons_load(const char *path);          /* -1 si absente */
int         dr_icons_count(void);
const char *dr_icons_name(int i);
/* Dessine l'icone `name` dans le carre (cx-size/2 ...) centre, couleur c. */
bool        dr_icon_draw(DrSurface *s, const char *name, int cx, int cy, int size, DrColor c);
bool        dr_icon_draw_in(DrSurface *s, const char *name, DrRect box, DrColor c);
int         dr_icon_index(const char *name);
bool        dr_icon_draw_idx(DrSurface *s, int idx, DrRect box, DrColor c);

/* --------------------------------------------------------------- text --- */

typedef enum { DR_REG = 0, DR_MED = 1, DR_BOLD = 2, DR_NSTYLES } DrStyle;
typedef enum { DR_ALIGN_LEFT = 0, DR_ALIGN_CENTER, DR_ALIGN_RIGHT } DrAlign;

int  dr_font_load(const char *path);       /* .drp ; -1 si absent */
int  dr_font_ready(void);
int  dr_font_glyphs(int style);        /* glyphes charges (style<0 : total) */
float dr_font_ascent(int px, DrStyle st);
float dr_font_descent(int px, DrStyle st);
float dr_font_capheight(int px, DrStyle st);
float dr_font_lineheight(int px, DrStyle st);
float dr_text_width(const char *utf8, int px, DrStyle st, float tracking);
/* Renvoie la largeur utile (peut etre plus courte si `maxw` + ellipsize). */
void  dr_text_draw(DrSurface *s, int x, int y_baseline, const char *utf8,
                   int px, DrStyle st, DrColor c, float tracking);
void  dr_text_draw_clipped(DrSurface *s, DrRect box, const char *utf8, int px, DrStyle st,
                           DrColor c, DrAlign al, float line_mult, int maxlines, bool ellipsize);
/* Centre optiquement dans `box` (cap-height) */
void  dr_text_center(DrSurface *s, DrRect box, const char *utf8, int px, DrStyle st, DrColor c, float tracking);
int   dr_utf8_next(const char *s, int *len);   /* decodage -> codepoint */

/* --------------------------------------------------------------- anim --- */

typedef struct { float t0, d, from, to; int done, fade; const float *ease; } DrTween;
void  dr_tween_start(DrTween *t, float from, float to, float dur_ms, const float *ease);
float dr_tween_value(DrTween *t, float now_ms);
float dr_bezier(const float *p, float t);       /* cubic-bezier(0,0,1,1) -> t */
float dr_clampf(float v, float a, float b);
float dr_lerpf(float a, float b, float t);
int   dr_clampi(int v, int a, int b);

/* ------------------------------------------------------------- gesture --- */

typedef enum {
    DR_EV_NONE = 0, DR_EV_DOWN, DR_EV_MOVE, DR_EV_UP, DR_EV_CANCEL,
    DR_EV_TAP, DR_EV_LONGPRESS, DR_EV_SWIPE, DR_EV_DRAG, DR_EV_KEY
} DrEvType;

typedef struct {
    DrEvType type;
    float x, y;             /* position courante (px)                        */
    float dx, dy;           /* delta cumule depuis la pose du doigt          */
    float vx, vy;           /* velocity px/s (fling)                         */
    int   key;
    float t;                /* horodatage ms                                 */
    int   phase;            /* 0 press 1 drag 2 release                      */
} DrEvent;

typedef struct {
    float sx, sy, lx, ly, px, py;
    float t0, tl, tp, tprev;
    float vx, vy;
    int   down, moved, longpress_fired, consumed;
    float slop, longpress_ms, min_fling;
    DrRect hit;
    int   hot;
} DrPointer;

void dr_pointer_init(DrPointer *p);
/* Alimente la machine et remplit `ev`. Retourne 1 si un evenement est emis. */
int  dr_pointer_feed(DrPointer *p, int down, float x, float y, float t_ms, DrEvent *ev);

/* ----------------------------------------------------------- scroller --- */

typedef struct {
    float  offset, min, max, vel;
    int    dragging, overscroll, anim;
    float  fling_decay;             /* decelération du fling, 1/s (expo)      */
    float  last_t, t0;
    DrTween tw;
} DrScroller;

void  dr_scroller_init(DrScroller *s, float min, float max);
void  dr_scroller_set_bounds(DrScroller *s, float min, float max);
void  dr_scroller_drag_start(DrScroller *s, float t_ms);
void  dr_scroller_drag_to(DrScroller *s, float dy, float t_ms);
void  dr_scroller_fling(DrScroller *s, float vel);
void  dr_scroller_anim_to(DrScroller *s, float target, float dur, const float *ease);
void  dr_scroller_update(DrScroller *s, float t_ms);   /* physics + ressort   */
bool  dr_scroller_busy(DrScroller *s);
void  dr_scroller_tick_bounce(DrScroller *s);

/* -------------------------------------------------------------- theme --- */

typedef struct {
    uint32_t background, surface, surface_alt, surface_raised, outline;
    uint32_t text_primary, text_secondary, text_hint, divider;
    uint32_t primary, on_primary, accent_switch_on, ripple, scrim;
    uint32_t qs_bg, qs_tile_off, qs_tile_on, success, error, warning;
    uint32_t wall_a, wall_b, wall_c;
    bool     dark;
    float    density;
} DrTheme;

void     dr_theme_set(DrTheme *t, bool dark, float density);
const DrTheme *dr_theme(void);
void     dr_theme_install(const DrTheme *t);
float    dr_dp(float dp);                 /* dp -> px  (densite courante)    */
int      dr_dpi(float dp);                /* dp -> px arrondi                */
float    dr_sp(float sp);                 /* sp -> px                        */
DrRect   dr_clip_of(const DrSurface *s);

/* ----------------------------------------------------------- widgets --- */

typedef struct { DrRect r; int hot, down, disabled; DrTween ripple; float r_t; } DrButton;
typedef struct { DrRect r; int on; DrTween tw; } DrSwitch;
typedef struct { DrRect r; float value; int drag; DrTween tw; } DrSlider;
typedef struct { DrRect r; int sel, hot; } DrItem;
typedef struct { DrRect r; int on; } DrCheck;

int   dr_button_press(DrButton *b, float x, float y, float now);
int   dr_button_release(DrButton *b, float x, float y, float now);
void  dr_button(DrSurface *s, DrButton *b, const char *label, const DrTheme *t, bool text_btn, float now);
void dr_icon_button(DrSurface *s, DrButton *b, const char *icon, const DrTheme *t, float now);
void dr_card(DrSurface *s, DrRect r, float radius, float elevation, const DrTheme *t);
void dr_appbar(DrSurface *s, DrRect r, const char *title, const char *nav_icon,
               const DrTheme *t, int menu_mode);
void dr_switch(DrSurface *s, DrSwitch *w, const DrTheme *t, float now);
void dr_slider(DrSurface *s, DrSlider *w, const char *icon_left, const DrTheme *t);
void dr_list_row(DrSurface *s, DrRect r, const char *icon, const char *title,
                 const char *sub1, const char *sub2, int trailing_mode, const void *trailing,
                 const DrTheme *t, int hot);
void dr_fab(DrSurface *s, DrButton *b, const char *icon, const DrTheme *t, float now);
void dr_snackbar(DrSurface *s, DrRect box, const char *text, float alpha, const DrTheme *t);
void dr_scrollbars(DrSurface *s, DrRect track, DrScroller *sc, float now);

/* ------------------------------------------------------------- png out --- */

int dr_png_write(const char *path, int w, int h, const DrPixel *px, int stride);
/* charge un PPM (P5 gris / P6 couleur, 8 bits). maxw/maxh > 0 : reduit en
 * plus proche voisin pour tenir dans la memoire (0 = taille native).        */
DrSurface *dr_ppm_load(const char *path, int maxw, int maxh);

/* ---------------------------------------------------------- app model --- */

typedef struct DrAppInst DrAppInst;
typedef struct DrAppDef {
    const char *id, *label, *icon;
    uint32_t bg;                 /* couleur de fond de la fenetre (barres systeme) */
    int  (*create)(DrAppInst *a, DrSurface *s, DrRect area);
    void (*destroy)(DrAppInst *a);
    void (*draw)(DrAppInst *a, DrSurface *s, DrRect area, float now);
    int  (*event)(DrAppInst *a, DrEvent *e, DrRect area, float now);
    void (*tick)(DrAppInst *a, float now);
} DrAppDef;

struct DrAppInst {
    const DrAppDef *def;
    void  *ud;
    DrRect area;
    int   quit;
    float now;
    /* requetes de la part de l'app vers le shell */
    int   needs_redraw;
    void *shell;                 /* DrShell* ou NULL en mode autonome          */
    float fps;                   /* mesure fournee par le composeur            */
    char  launch[128];        /* lancer une autre app / un script            */
};

/* registre partage par le shell (mode snapshot) et par les binaires autonomes */
int  dr_app_count(void);
const DrAppDef *dr_app_get(int i);
const DrAppDef *dr_app_find(const char *id);

/* ------------------------------------------------- pont vers le shell --- */
/* Les apps n'ont aucun lien avec le shell : ces entrees sont fournies par le
 * shell (def. fortes) et retombeent sur des no-op faibles en mode autonome.  */
void  dr_ui_set_theme(void *shell, int dark);
void  dr_ui_set_tile(void *shell, const char *key, int on);
int   dr_ui_tile(void *shell, const char *key);
void  dr_ui_set_brightness(void *shell, int pct);
float dr_ui_fps(void *shell);
int   dr_ui_frames(void *shell);

/* ------------------------------------------------------------- status --- */
/* Lectures systeme (batterie/reseau/heure) avec repli simule hors-cible     */
typedef struct {
    int   battery_pct, charging;
    int   wifi_dbm, wifi_on, cell_bars, cell_on, bt_on, dnd_on, hotspot_on,
          airplane, brightness_pct, volume_pct, fps, frame_ms, rotation, torch, muted;
    char  time[8], date[64], carrier[32], user[32];
} DrStatus;
void dr_status_read(DrStatus *st, float now);

/* charge roboto.drp + icons.dri depuis `dir`, DROID_ASSETS, /usr/share/droid
 * ou ./assets (le premier trouve gagne). 0 = les deux sont en place.         */
int dr_assets_init(const char *dir);

#ifdef __cplusplus
}
#endif
#endif /* DR_DR_H */
