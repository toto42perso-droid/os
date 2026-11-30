/* shell/shell.h -- DroidShell : SystemUI + lanceur + compositeur de DroidOS.
 *
 * Le shell est a la fois :
 *   - le composeur (il possede DRM/fb0 et empile les couches)
 *   - la SystemUI (barre d'etat, barre de navigation, panneau de reglages
 *     rapides, tiroir d'apps, ecran de verrouillage, recents)
 *   - le lanceur (grille, pages, dock, recherche)
 * Les apps rendent dans une surface partagee (src/ipc.c) que le shell recompose ;
 * en mode verification (outils de build), elles sont pilotes en-processus par
 * le MEME code de rendu : les captures PNG de docs/preview sont donc fidcles.
 */
#ifndef DR_SHELL_H
#define DR_SHELL_H
#include "dr/dr.h"
#include "dr/registry.h"

#define DR_HOME_STACK (dr_dpi(40) + dr_dpi(12) + dr_dpi(48) + dr_dpi(16))

typedef enum { SC_LOCK = 0, SC_HOME, SC_DRAWER, SC_APP, SC_RECENTS } DrScene;

typedef struct DrTile {
    const char *icon, *label, *sub_off, *sub_on, *key;
    int   on;
    DrSwitch sw;
    DrButton btn;
} DrTile;

typedef struct DrNotif {
    const char *app_icon, *app, *title, *text, *time, *action;
    int   progress;
} DrNotif;

typedef struct DrTask {
    int        app_idx;
    DrSurface *thumb;
    DrAppInst *inst;
    float      dismiss;            /* 0..1 animation de suppression            */
    int      stale;
} DrTask;

typedef struct DrShell {
    int   w, h;
    float density;
    DrTheme th;
    DrStatus st;
    float now, last_now;
    int   verbose;

    DrScene scene;
    int   locked;
    int   reboot, shutdown, camera, dialer;
    float status_t;

    /* couches cachees */
    DrSurface *wall, *home_layer, *drawer_layer;
    int   home_dirty, drawer_dirty, wall_dirty;

    /* accueil */
    int   page, npages;
    float pagef, page_target, last_dx, press_y;
    int   home_press_idx;
    DrScroller psc;
    int   page_drag;

    /* tiroir */
    float drawer, drawer_target, drawer_press_y;
    DrScroller dsc;
    float dsc_last_dy;           /* le glisser porte un increment, pas un cumul */

    /* notifications + reglages rapides */
    float shade, shade_target, qs, qs_target;
    float shade0, shade_drag_y0, qs0, qs_drag_y0;
    int   qs_press_tile, notif_press;
    DrScroller qsc;              /* defilement de la grille de tuiles            */
    float qsc_paint, qsc_last_dy, qsc_off0;
    int   qs_scrolled;           /* le geste a fait bouger la grille              */
    float shade_scroll0[4], notif_drag_idx, notif_drag_dx;
    int   shade_drag, qs_drag_bright, qs_edit;
    DrTile tiles[12];
    int   ntiles;
    DrSlider bright;
    DrButton qs_edit_btn, qs_power, qs_settings, qs_user, qs_close;
    DrNotif notifs[4];
    int   nnotifs;
    DrButton notif_clear;
    int   shade_scroll_idx;
    float shade_scroll[4];

    /* barre de navigation */
    int   nav_gestures;
    DrButton b_back, b_home, b_recents;
    DrButton b_unlock, b_lockcam, b_lockphone;

    /* recents */
    DrTask tasks[6];
    int   ntasks, tasksel;
    float recents, recents_target, recents_x, recents_x0, recents_press_y;
    int   recents_drag, recents_drag_idx;
    DrButton b_clearall;

    /* verrouillage */
    float unlock, unlock_target, lock_drag_y0, lock0;
    int   lock_drag;

    /* application courante */
    DrAppInst *app;
    const DrAppDef *appdef;
    int   app_idx;
    float app_open, app_target;
    int   app_dir;

    /* menu alimentation */
    int   power_menu;
    DrButton pw_restart, pw_poweroff, pw_cancel;

    /* mesures et inactivite */
    int   frames;
    float fps_t0, fps, frame_ms;
    int   idle_skip;          /* 1 = ne pas recomposer quand rien ne bouge      */
    int   paint_hold;         /* images restant a peindre apres un evenement    */
    int   paints, skips;
    float last_paint_ms;
    float psc_paint, dsc_paint;   /* positions de defilement au dernier rendu   */
    int   power_paint, tasksel_paint;
} DrShell;

DrShell *dshell_new(int w, int h, float density, int dark);
void     dshell_free(DrShell *s);
/* Icone d'app "adaptive" : pastille coloree + glyphe (def. dans shell.c).  */
void     dr_adaptive_icon(DrSurface *d, DrRect box, uint32_t bg, const char *glyph, int shape);
uint32_t dshell_app_color(int app_idx);

void     dshell_render(DrShell *s, DrSurface *dst, float now);
/* l'etat a-t-il besoin d'une image ?  0 = rien n'a bouge depuis la derniere. */
int      dshell_needs_paint(DrShell *s);
int      dshell_event(DrShell *s, DrEvent *ev, float now);
void     dshell_tick(DrShell *s, float now);
void     dshell_open_app(DrShell *s, const char *pkg);
void     dshell_close_app(DrShell *s);
void     dshell_set_scene(DrShell *s, const char *name);
void     dshell_power_button(DrShell *s, float now);
DrRect   dshell_status_rect(DrShell *s);
DrRect   dshell_nav_rect(DrShell *s);
DrRect   dshell_content(DrShell *s);
uint32_t dshell_app_color(int idx);
void     dshell_set_tile(DrShell *s, const char *key, int on);
/* reglage complet : tuile + barre d'etat + /run/droid/state                */
void     dshell_tile_apply(DrShell *s, const char *key, int on);
int      dshell_tile_on(DrShell *s, const char *key);
void     dshell_set_theme(DrShell *s, int dark);
int      dshell_tile_on(DrShell *s, const char *key);

/* implemente dans shell/shade.c */
void shell_draw_lock(DrShell *s, DrSurface *d, float now);
void shell_draw_recents(DrShell *s, DrSurface *d, float now);
void shell_draw_shade(DrShell *s, DrSurface *d, float now);
void shell_draw_qs(DrShell *s, DrSurface *d, float now);
void shell_draw_power(DrShell *s, DrSurface *d, float now);
void shell_layout_recents(DrShell *s);
void shell_render_thumb(DrShell *s, DrTask *t);
void shell_home_tap(DrShell *s, DrEvent *ev, float now);
void shell_drawer_tap(DrShell *s, DrEvent *ev, float now);
void shell_qs_press(DrShell *s, DrEvent *ev, float now);
void shell_qs_release(DrShell *s, DrEvent *ev, float now);
void shell_shade_press(DrShell *s, DrEvent *ev, float now);
void shell_shade_release(DrShell *s, DrEvent *ev, float now);
void shell_recents_press(DrShell *s, DrEvent *ev, float now);
void shell_recents_release(DrShell *s, DrEvent *ev, float now);
void shell_lock_release(DrShell *s, DrEvent *ev, float now);
int  shell_qs_tap(DrShell *s, DrEvent *ev, float now);
void shell_qs_longpress(DrShell *s, DrEvent *ev);
void shell_qs_drag(DrShell *s, DrEvent *ev, float now);
void shell_qs_up(DrShell *s, DrEvent *ev, float now);
void shell_shade_tap(DrShell *s, DrEvent *ev, float now);
void shell_shade_drag(DrShell *s, DrEvent *ev, float now);
void shell_shade_up(DrShell *s, DrEvent *ev, float now);
void shell_recents_tap(DrShell *s, DrEvent *ev, float now);
void shell_recents_drag(DrShell *s, DrEvent *ev, float now);
void shell_recents_up(DrShell *s, DrEvent *ev, float now);
void shell_lock_drag(DrShell *s, DrEvent *ev, float now);
void shell_lock_up(DrShell *s, DrEvent *ev, float now);
DrRect shell_tile_rect(DrShell *s, int i);
DrRect dshell_home_grid(DrShell *s, int *cols, int *rows);
DrRect dshell_home_cell(DrShell *s, int pg, int i, int *idx);
DrRect dshell_search_rect(DrShell *s);
DrRect dshell_dock_rect(DrShell *s);
int    dshell_dock_count(void);
DrTask *task_ensure(DrShell *s, int app_idx);

#endif /* DR_SHELL_H */
