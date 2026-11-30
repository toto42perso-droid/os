/* media.c -- Galerie (lecteur PPM reel) et Musique (library Ogg/Wav, sortie
 * audio deleguee au lecteur installe sur l'image).
 *
 * Pas de PNG cote cible : le decodage PPM tient en quarante lignes sans zlib,
 * netpbm est dans Buildroot et drshot ecrit deja en .ppm (docs/02-assets.md).
 */
#include "appkit.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>
#include <math.h>

/* ============================================================== GALERIE === */

typedef struct {
    char   path[384], name[96];
    int    w, h, loaded;
    DrSurface *th;               /* vignette <= 256 px, chargee a la demande  */
} Photo;

typedef struct {
    Photo *p; int n, sel, view;
    DrScroller sc;
    int   cols;
    float zoom, zx, zy, press_x, press_y;
    char  msg[192];
} Gal;

static const char *gal_root(void) {
    const char *e = getenv("DROID_PHOTOS");
    if (e && *e) return e;
    if (access("/root/photos", R_OK) == 0) return "/root/photos";
    return "./assets-test";
}
static int has_ext(const char *n, const char *x) {
    size_t a = strlen(n), b = strlen(x);
    return a > b && !strcasecmp(n + a - b, x);
}
static int cmp_mtime(const void *A, const void *B) {
    const Photo *a = A, *b = B;
    struct stat sa, sb;
    long ma = stat(a->path, &sa) ? 0 : (long)sa.st_mtime;
    long mb = stat(b->path, &sb) ? 0 : (long)sb.st_mtime;
    return mb > ma ? 1 : (mb < ma ? -1 : 0);
}
static void gal_free(Gal *g) {
    for (int i = 0; i < g->n; i++) dr_surface_free(g->p[i].th);
    free(g->p); g->p = NULL; g->n = 0;
}
static void gal_scan(Gal *g) {
    gal_free(g);
    g->view = g->sel = -1;
    DIR *d = opendir(gal_root());
    if (!d) { snprintf(g->msg, sizeof g->msg, "Dossier introuvable : %s", gal_root()); return; }
    int cap = 32;
    g->p = calloc(cap, sizeof *g->p);
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        if (!has_ext(e->d_name, ".ppm") && !has_ext(e->d_name, ".pgm") && !has_ext(e->d_name, ".pnm")) continue;
        if (g->n == cap) {
            Photo *np = calloc(cap * 2, sizeof *np);
            memcpy(np, g->p, (size_t)g->n * sizeof *np);
            free(g->p); g->p = np; cap *= 2;
        }
        Photo *ph = &g->p[g->n++];
        snprintf(ph->path, sizeof ph->path, "%s/%s", gal_root(), e->d_name);
        snprintf(ph->name, sizeof ph->name, "%s", e->d_name);
        FILE *f = fopen(ph->path, "rb");
        if (f) {
            char mg[3] = ""; int w = 0, h = 0, mv = 0;
            if (fscanf(f, "%2c %d %d %d", mg, &w, &h, &mv) == 4 && w > 0 && h > 0) { ph->w = w; ph->h = h; }
            fclose(f);
        }
    }
    closedir(d);
    qsort(g->p, (size_t)g->n, sizeof *g->p, cmp_mtime);
    if (!g->n)
        snprintf(g->msg, sizeof g->msg,
                 "Aucune image dans %s\nDeposer des .ppm/.pgm (netpbm) ou drshot -o sortie.ppm", gal_root());
}
static DrSurface *gal_thumb(Gal *g, int i) {
    Photo *ph = &g->p[i];
    if (!ph->loaded) { ph->loaded = 1; ph->th = dr_ppm_load(ph->path, 288, 288); }
    return ph->th;
}
static int gallery_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s;
    Gal *g = calloc(1, sizeof *g);
    dr_scroller_init(&g->sc, 0, 0);
    g->sel = g->view = -1;
    g->cols = area.w > dr_dpi(520) ? 3 : 2;
    a->ud = g;
    gal_scan(g);
    return 0;
}
static void gallery_destroy(DrAppInst *a) {
    Gal *g = a->ud;
    if (g) { gal_free(g); free(g); }
    a->ud = NULL;
}
static DrRect gal_body(DrRect area) {          /* sous la barre + la legende  */
    return dr_rect(area.x, area.y + dr_dpi(56) + dr_dpi(28), area.w, area.h - dr_dpi(84));
}
static void gallery_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Gal *g = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    DrRect body;
    ak_appbar(&k, "Galerie", NULL, g->n ? 3 : 0, &body);
    DrRect sub = dr_rect(body.x, body.y - dr_dpi(28), body.w, dr_dpi(26));
    char s1[192];
    snprintf(s1, sizeof s1, "%d photo%s · %s", g->n, g->n > 1 ? "s" : "", gal_root());
    ak_label(d, sub, s1, AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col(th->text_hint), DR_ALIGN_LEFT, 0);
    body = gal_body(area);
    body.y += dr_dpi(2);
    body.h -= dr_dpi(2);
    if (!g->n) {
        dr_text_draw_clipped(d, body, g->msg, AK_SP(DR_TYPE_SCALE_BODY1), DR_REG, dr_col(th->text_secondary),
                             DR_ALIGN_CENTER, 1.6f, 4, false);
        return;
    }
    if (g->view >= 0) {                              /* visionneuse plein écran */
        Photo *ph = &g->p[g->view];
        DrSurface *im = ph->th ? ph->th : gal_thumb(g, g->view);
        dr_surface_fill(d, area, dr_col(0xFF000000u));
        if (im) {
            float sc = fminf((area.w * g->zoom) / (float)im->w,
                             ((area.h - dr_dpi(44)) * g->zoom) / (float)im->h);
            int iw = (int)(im->w * sc), ih = (int)(im->h * sc);
            DrRect dst = dr_rect(area.x + (area.w - iw) / 2 + (int)g->zx,
                                 area.y + (area.h - ih) / 2 + (int)g->zy, iw, ih);
            dr_surface_blit_scaled(d, dst, im, 1.f, 1);
        }
        DrRect bar = dr_rect(area.x, area.y + area.h - dr_dpi(44), area.w, dr_dpi(44));
        dr_surface_blend(d, bar, dr_col_alpha(dr_col(0xFF000000u), 155));
        char cap[192];
        struct stat sb;
        long kb = stat(ph->path, &sb) == 0 ? sb.st_size / 1024 : 0;
        snprintf(cap, sizeof cap, "%s · %d×%d · %ld Ko · %.0f %%", ph->name, ph->w, ph->h, kb, g->zoom * 100);
        ak_label_clip(d, dr_rect(bar.x + dr_dpi(12), bar.y, bar.w - dr_dpi(190), bar.h), cap,
                      AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col(0xE8FFFFFFu), DR_ALIGN_LEFT, 0);
        static const char *ic[3] = { "close", "chevron_left", "chevron_right" };
        for (int i = 0; i < 3; i++)
            dr_icon_draw_in(d, ic[i], dr_rect(bar.x + bar.w - dr_dpi(132) + i * dr_dpi(44), bar.y, dr_dpi(44), bar.h),
                            dr_col(0xFFFFFFFFu));
        return;
    }
    int cell = body.w / g->cols, tsz = cell - dr_dpi(3);
    int rows = (g->n + g->cols - 1) / g->cols;
    int content = rows * cell;
    dr_scroller_set_bounds(&g->sc, content > body.h ? body.h - content : 0, 0);
    dr_surface_push_clip(d, body);
    for (int i = 0; i < g->n; i++) {
        int cx = body.x + (i % g->cols) * cell;
        int cy = body.y + (i / g->cols) * cell + dr_dpi(2) + (int)g->sc.offset;
        DrRect r = dr_rect(cx + 2, cy, tsz, tsz);
        if (r.y + r.h < body.y || r.y > body.y + body.h) continue;
        DrSurface *t = gal_thumb(g, i);
        if (t) dr_surface_blit_scaled(d, r, t, 1.f, 0);
        else dr_surface_fill(d, r, dr_col(th->surface_alt));
        if (g->sel == i) dr_stroke_rect(d, r, dr_dpi(3), dr_col(th->primary));
        dr_surface_blend(d, r, dr_col_alpha(dr_col(th->background), 8));
    }
    dr_surface_pop_clip(d);
    dr_scrollbars(d, body, &g->sc, now);
}
static int gallery_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Gal *g = a->ud;
    if (g->view >= 0) {
        DrRect bar = dr_rect(area.x, area.y + area.h - dr_dpi(44), area.w, dr_dpi(44));
        if (e->type == DR_EV_DOWN) { g->press_x = e->x; g->press_y = e->y; return 1; }
        if (e->type == DR_EV_MOVE && g->zoom > 1.01f) { g->zx += e->dx; g->zy += e->dy; return 1; }
        if (e->type == DR_EV_UP) {
            float dx = e->x - g->press_x;
            if (fabsf(dx) > dr_dp(60) && fabsf(dx) > fabsf(e->y - g->press_y)) {
                int step = dx < 0 ? 1 : g->n - 1;
                g->view = (g->view + step) % g->n;
                g->zoom = 1; g->zx = g->zy = 0;
            }
            return 1;
        }
        if (e->type == DR_EV_TAP) {
            int x = (int)e->x, y = (int)e->y;
            if (dr_rect_contains(bar, x, y)) {
                int i = (x - (bar.x + bar.w - dr_dpi(132))) / dr_dpi(44);
                if (i == 0) g->view = -1;
                else if (i == 1) { g->view = (g->view + g->n - 1) % g->n; g->zoom = 1; }
                else if (i == 2) { g->view = (g->view + 1) % g->n; g->zoom = 1; }
                return 1;
            }
            g->zoom = g->zoom > 1.01f ? 1.f : 2.4f;
            if (g->zoom == 1.f) g->zx = g->zy = 0;
            return 1;
        }
        return 1;
    }
    if (e->type == DR_EV_DOWN) { dr_scroller_drag_start(&g->sc, now); g->press_x = e->x; g->press_y = e->y; return 1; }
    if (e->type == DR_EV_MOVE) { dr_scroller_drag_to(&g->sc, e->dy, now); return 1; }
    if (e->type == DR_EV_SWIPE) { dr_scroller_fling(&g->sc, e->vy); return 1; }
    if (e->type == DR_EV_UP) { dr_scroller_fling(&g->sc, e->vy); return 1; }
    if (e->type == DR_EV_LONGPRESS) { gal_scan(g); return 1; }
    if (e->type != DR_EV_TAP) return 0;
    if (e->y < area.y + dr_dpi(56)) {                    /* barre d'app       */
        if (e->x > area.x + area.w - dr_dpi(24)) { g->cols = g->cols == 2 ? 3 : 2; return 1; }
        if (e->x > area.x + area.w - dr_dpi(72)) { gal_scan(g); return 1; }
        return 1;
    }
    DrRect body = gal_body(area);
    if (e->x >= body.x && e->x < body.x + body.w && e->y >= body.y && e->y < body.y + body.h && g->n) {
        int cell = body.w / g->cols;
        int ry = (int)((e->y - body.y - g->sc.offset) / cell), rx = (int)((e->x - body.x) / cell);
        if (ry >= 0 && rx >= 0 && rx < g->cols) {
            int idx = ry * g->cols + rx;
            if (idx < g->n) { g->view = idx; g->zoom = 1; g->zx = g->zy = 0; return 1; }
        }
    }
    return 0;
}
static void gallery_tick(DrAppInst *a, float now) { dr_scroller_update(&((Gal *)a->ud)->sc, now); }

const DrAppDef droid_gallery_appdef = {
    .id = "com.droid.gallery", .label = "Galerie", .icon = "photo_library", .bg = 0x000000,
    .create = gallery_create, .destroy = gallery_destroy, .draw = gallery_draw,
    .event = gallery_event, .tick = gallery_tick,
};

/* =============================================================== MUSIQUE == */

#define MU_MAX 64
typedef struct {
    char path[384], title[96], artist[96], album[96];
    float dur;
    long  bytes;
} Track;

typedef struct {
    Track  t[MU_MAX];
    int    n, cur, playing;
    float  pos;
    int    shuffle, repeat;
    int    pid;
    char   player[40];
    char   root[256];
    DrScroller sc;
    DrRect sl_hit, q_top_;
    int    q_top;
    float  press_y, press_x, t0;
    int    seek;
    DrButton b_mode, b_prev, b_play, b_next;
} Mus;

static const char *mu_root(void) {
    const char *e = getenv("DROID_MUSIC");
    if (e && *e) return e;
    if (access("/root/music", R_OK) == 0) return "/root/music";
    return "./assets-music";
}
static int be32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | p[3] << 24; }
/* Duree estimee a partir du debit nominal de l'en-tete d'identification
 * Vorbis (premier paquet Ogg) ou du byte_rate d'un WAV ; ~±5 % en pratique,
 * ce qui suffit pour une barre de progression.                              */
static float mu_duration(const char *path, long bytes) {
    unsigned char buf[64];
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    if (n < 32 || bytes <= 0) return 0;
    if (!memcmp(buf + 1, "vorbis", 6)) {
        int nominal = be32(buf + 22);
        if (nominal > 4000) return (float)bytes * 8 / (float)nominal;
    }
    if (!memcmp(buf, "RIFF", 4) && !memcmp(buf + 8, "WAVE", 4)) {
        int byte_rate = be32(buf + 32);
        if (byte_rate > 1000) return (float)bytes / (float)byte_rate;
    }
    return (float)bytes * 8 / 192000.f;
}
static void mu_scan(Mus *m) {
    m->n = 0;
    snprintf(m->root, sizeof m->root, "%s", mu_root());
    DIR *d = opendir(m->root);
    if (!d) { m->cur = -1; return; }
    struct dirent *e;
    while ((e = readdir(d)) && m->n < MU_MAX) {
        if (e->d_name[0] == '.') continue;
        if (!has_ext(e->d_name, ".ogg") && !has_ext(e->d_name, ".opus") &&
            !has_ext(e->d_name, ".wav") && !has_ext(e->d_name, ".mp3")) continue;
        Track *t = &m->t[m->n];
        memset(t, 0, sizeof *t);
        snprintf(t->path, sizeof t->path, "%s/%s", m->root, e->d_name);
        struct stat sb;
        t->bytes = stat(t->path, &sb) == 0 ? sb.st_size : 0;
        snprintf(t->title, sizeof t->title, "%s", e->d_name);
        char *dot = strrchr(t->title, '.');
        if (dot) *dot = 0;
        snprintf(t->artist, sizeof t->artist, "Artiste inconnu");
        snprintf(t->album, sizeof t->album, "Dossier local");
        t->dur = mu_duration(t->path, t->bytes);
        char meta[420];
        snprintf(meta, sizeof meta, "%s.txt", t->path);
        FILE *f = fopen(meta, "r");
        if (f) {                                   /* cote- fichier de tags    */
            char ln[192];
            while (fgets(ln, sizeof ln, f)) {
                char *eq = strchr(ln, '=');
                if (!eq) continue;
                *eq = 0;
                char *v = eq + 1;
                v[strcspn(v, "\r\n")] = 0;
                if (!strcasecmp(ln, "title")) snprintf(t->title, sizeof t->title, "%s", v);
                else if (!strcasecmp(ln, "artist")) snprintf(t->artist, sizeof t->artist, "%s", v);
                else if (!strcasecmp(ln, "album")) snprintf(t->album, sizeof t->album, "%s", v);
                else if (!strcasecmp(ln, "duration")) { int s = atoi(v); if (s > 0) t->dur = s; }
            }
            fclose(f);
        }
        m->n++;
    }
    closedir(d);
    m->cur = m->n ? 0 : -1;
    m->pos = 0;
}
static void mu_stop(Mus *m) {
    if (m->pid > 0) { kill(m->pid, SIGKILL); waitpid(m->pid, NULL, 0); }
    m->pid = 0;
    m->playing = 0;
}
static void mu_play_file(Mus *m) {
    int was = m->playing;
    mu_stop(m);
    m->playing = was;
    if (m->cur < 0 || !m->player[0]) return;
    char cmd[512];
    snprintf(cmd, sizeof cmd, "exec %s \"%s\" >/dev/null 2>&1", m->player, m->t[m->cur].path);
    pid_t p = fork();
    if (p == 0) { execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); }
    if (p > 0) { m->pid = p; m->playing = 1; }
}
static void mu_find_player(Mus *m) {
    static const char *cand[] = { "mpg123", "ogg123", "madplay", "ffplay -nodisp -autoexit -loglevel quiet", "aplay", NULL };
    m->player[0] = 0;
    for (int i = 0; cand[i]; i++) {
        const char *base = cand[i];
        const char *sp = strchr(base, ' ');
        char p[128];
        snprintf(p, sizeof p, "/usr/bin/%.*s", (int)(sp ? sp - base : (int)strlen(base)), base);
        if (access(p, X_OK) == 0) { snprintf(m->player, sizeof m->player, "%s", cand[i]); return; }
    }
}
static int music_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Mus *m = calloc(1, sizeof *m);
    dr_scroller_init(&m->sc, 0, 0);
    mu_find_player(m);
    mu_scan(m);
    a->ud = m;
    return 0;
}
static void music_destroy(DrAppInst *a) { Mus *m = a->ud; if (m) mu_stop(m); free(m); a->ud = NULL; }
static void mu_fmt(char *o, int cap, float s) {
    if (!(s > 0)) s = 0;
    snprintf(o, cap, "%d:%02d", (int)(s / 60), (int)s % 60);
}
static uint32_t mu_cover_color(const char *s, int k) {
    uint32_t h = 2166136261u;
    for (const char *p = s; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
    h ^= (uint32_t)k * 0x9E3779B9u;
    static const uint32_t pal[6] = { 0x37474F, 0x1A237E, 0x4A148C, 0x004D40, 0xBF360C, 0x263238 };
    return pal[h % 6] | ((h >> 8) & 0x1F) << 16 | ((h >> 5) & 0x1F) << 8;
}
static void music_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Mus *m = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    DrRect body;
    ak_appbar(&k, "Musique", NULL, 2, &body);
    Track *t = m->cur >= 0 ? &m->t[m->cur] : NULL;
    int csz = (int)fminf((float)(body.w - dr_dpi(64)), (float)(body.h - dr_dpi(300)));
    if (csz < dr_dpi(96)) csz = (int)(body.w - dr_dpi(48));
    if (csz > (int)(body.h - dr_dpi(280))) csz = (int)(body.h - dr_dpi(280));
    DrRect cov = dr_rect(body.x + (body.w - csz) / 2, body.y + dr_dpi(10), csz, csz);
    uint32_t ca = mu_cover_color(t ? t->title : "vide", 0);
    uint32_t cb = mu_cover_color(t ? t->title : "vide", 1);
    dr_elevation_shadow(d, cov, 6, dr_dp(DR_SHAPE_CORNER_CARD), .55f);
    dr_gradient_v(d, cov, 0xFF000000u | ca, 0xFF000000u | cb);
    dr_stroke_rrect(d, cov, dr_dp(DR_SHAPE_CORNER_CARD), 1.f, dr_col_alpha(dr_col(0xFFFFFFFFu), 26));
    if (cov.w > dr_dpi(60))
        dr_icon_draw_in(d, "music_note", dr_rect(cov.x + cov.w / 2 - dr_dpi(26), cov.y + cov.h / 2 - dr_dpi(26),
                                                 dr_dpi(52), dr_dpi(52)), dr_col_alpha(dr_col(0xFFFFFFFFu), 210));
    int y = cov.y + cov.h + dr_dpi(16);
    ak_label_clip(d, dr_rect(body.x + dr_dpi(24), y, body.w - dr_dpi(48), dr_dpi(26)),
                  t ? t->title : "Aucun morceau", AK_SP(DR_TYPE_SCALE_H5), DR_MED,
                  dr_col(th->text_primary), DR_ALIGN_CENTER, 0);
    ak_label_clip(d, dr_rect(body.x + dr_dpi(24), y + dr_dpi(26), body.w - dr_dpi(48), dr_dpi(20)),
                  t ? t->artist : (m->n ? " " : "Ajouter des .ogg ou .wav a " ),
                  AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(th->text_secondary), DR_ALIGN_CENTER, 0);
    /* progression */
    DrSlider sl = {0};
    sl.r = dr_rect(body.x + dr_dpi(14), y + dr_dpi(58), body.w - dr_dpi(28), dr_dpi(24));
    sl.value = t && t->dur > 0 ? dr_clampf(m->pos / t->dur, 0, 1) : 0;
    sl.drag = m->seek;
    dr_slider(d, &sl, NULL, th);
    m->sl_hit = sl.r;
    m->b_mode.r = dr_rect(sl.r.x - dr_dpi(2), y + dr_dpi(84), dr_dpi(48), dr_dpi(48));
    m->b_prev.r = dr_rect(body.x + body.w / 2 - dr_dpi(78), y + dr_dpi(84), dr_dpi(48), dr_dpi(48));
    m->b_play.r = dr_rect(body.x + body.w / 2 - dr_dpi(30), y + dr_dpi(78), dr_dpi(60), dr_dpi(60));
    m->b_next.r = dr_rect(body.x + body.w / 2 + dr_dpi(30), y + dr_dpi(84), dr_dpi(48), dr_dpi(48));
    char t1[16], t2[16];
    mu_fmt(t1, sizeof t1, m->pos); mu_fmt(t2, sizeof t2, t ? t->dur : 0);
    ak_label(d, dr_rect(sl.r.x, y + dr_dpi(44), dr_dpi(60), dr_dpi(16)), t1, AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG,
             dr_col(th->text_hint), DR_ALIGN_LEFT, 0);
    ak_label(d, dr_rect(sl.r.x + sl.r.w - dr_dpi(60), y + dr_dpi(44), dr_dpi(60), dr_dpi(16)), t2,
             AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col(th->text_hint), DR_ALIGN_RIGHT, 0);
    dr_icon_button(d, &m->b_mode, m->repeat ? "repeat_one" : (m->shuffle ? "shuffle" : "repeat"), th, now);
    dr_icon_button(d, &m->b_prev, "skip_previous", th, now);
    dr_icon_button(d, &m->b_next, "skip_next", th, now);
    dr_fill_circle(d, m->b_play.r.x + m->b_play.r.w / 2, m->b_play.r.y + m->b_play.r.h / 2,
                   m->b_play.r.w / 2.f, dr_col(th->primary));
    dr_ripple(d, m->b_play.r, m->b_play.r.w / 2.f, m->b_play.r.x + m->b_play.r.w / 2,
              m->b_play.r.y + m->b_play.r.h / 2, m->b_play.r.w * .7f,
              dr_tween_value(&m->b_play.ripple, now), dr_col_alpha(dr_col(th->on_primary), 80));
    dr_icon_draw_in(d, m->playing ? "pause" : "play_arrow", m->b_play.r, dr_col(th->on_primary));
    int iy = y + dr_dpi(146);
    m->q_top = iy + dr_dpi(24);
    char inf[192];
    snprintf(inf, sizeof inf, "%s · %ld Ko · %s", t ? t->album : "—", t ? t->bytes / 1024 : 0,
             m->player[0] ? m->player : "audio: aucun lecteur dans l'image");
    ak_label_clip(d, dr_rect(body.x, iy, body.w, dr_dpi(18)), inf, AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG,
                  dr_col(th->text_hint), DR_ALIGN_CENTER, 0);
    /* file d'attente */
    DrRect q = dr_rect(body.x, iy + dr_dpi(24), body.w, area.y + area.h - (iy + dr_dpi(24)) - dr_dpi(6));
    int rh = dr_dpi(44), cnt = q.h / rh;
    if (cnt > 1) {
        dr_scroller_set_bounds(&m->sc, q.h - m->n * rh > 0 ? 0 : (float)(q.h - m->n * rh), 0);
        dr_surface_push_clip(d, q);
        for (int i = 0; i < m->n; i++) {
            int yy = q.y + i * rh + (int)m->sc.offset;
            if (yy + rh < q.y || yy > q.y + q.h) continue;
            DrRect r = dr_rect(q.x + dr_dpi(8), yy, q.w - dr_dpi(16), rh - 2);
            if (i == m->cur) dr_fill_rrect_aa(d, r, dr_dp(DR_SHAPE_CORNER_CARD), dr_col_alpha(dr_col(th->primary), 46));
            char num[8]; snprintf(num, sizeof num, "%d", i + 1);
            ak_label(d, dr_rect(r.x + dr_dpi(10), r.y, dr_dpi(24), r.h), num, AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG,
                     dr_col(th->text_hint), DR_ALIGN_LEFT, 0);
            ak_label_clip(d, dr_rect(r.x + dr_dpi(42), r.y, r.w - dr_dpi(118), r.h), m->t[i].title,
                          AK_SP(DR_TYPE_SCALE_BODY2), i == m->cur ? DR_MED : DR_REG,
                          dr_col(i == m->cur ? th->primary : th->text_primary), DR_ALIGN_LEFT, 0);
            char du[16]; mu_fmt(du, sizeof du, m->t[i].dur);
            ak_label(d, dr_rect(r.x + r.w - dr_dpi(74), r.y, dr_dpi(64), r.h), du, AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG,
                     dr_col(th->text_hint), DR_ALIGN_RIGHT, 0);
        }
        dr_surface_pop_clip(d);
    }
}
static void mu_seek(Mus *m, DrRect sl, float x) {
    Track *t = m->cur >= 0 ? &m->t[m->cur] : NULL;
    if (!t || t->dur <= 0) return;
    float icon = dr_dp(40);
    float v = dr_clampf((x - (sl.x + icon)) / (sl.w - icon), 0, 1);
    m->pos = v * t->dur;
}
static int music_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Mus *m = a->ud;
    (void)area; (void)now;
    DrButton *all[4] = { &m->b_mode, &m->b_prev, &m->b_play, &m->b_next };
    if (e->type == DR_EV_DOWN) {
        dr_scroller_drag_start(&m->sc, now);
        m->press_x = e->x; m->press_y = e->y;
        for (int i = 0; i < 4; i++) dr_button_press(all[i], e->x, e->y, now);
        if (m->sl_hit.w > 0 && dr_rect_contains(m->sl_hit, (int)e->x, (int)e->y)) { m->seek = 1; mu_seek(m, m->sl_hit, e->x); }
        return 1;
    }
    if (e->type == DR_EV_MOVE) {
        if (m->seek) { mu_seek(m, m->sl_hit, e->x); return 1; }
        dr_scroller_drag_to(&m->sc, e->dy, now);
        return 1;
    }
    if (e->type == DR_EV_SWIPE) { dr_scroller_fling(&m->sc, e->vy); return 1; }
    if (e->type == DR_EV_UP) {
        m->seek = 0;
        for (int i = 0; i < 4; i++) dr_button_release(all[i], e->x, e->y, now);
        dr_scroller_fling(&m->sc, e->vy);
        return 1;
    }
    if (e->type != DR_EV_TAP || !m->n) return 0;
    int x = (int)e->x, y = (int)e->y;
    if (dr_rect_contains(m->b_play.r, x, y)) {
        if (m->playing) mu_stop(m); else { m->playing = 1; mu_play_file(m); }
        return 1;
    }
    if (dr_rect_contains(m->b_next.r, x, y)) { m->cur = (m->cur + 1) % m->n; m->pos = 0; mu_play_file(m); return 1; }
    if (dr_rect_contains(m->b_prev.r, x, y)) { m->cur = (m->cur + m->n - 1) % m->n; m->pos = 0; mu_play_file(m); return 1; }
    if (dr_rect_contains(m->b_mode.r, x, y)) {
        if (m->shuffle) { m->shuffle = 0; m->repeat = 0; }
        else if (!m->repeat) m->shuffle = 1;
        else m->repeat = 0;
        return 1;
    }
    if (m->sl_hit.w > 0 && dr_rect_contains(m->sl_hit, x, y)) { mu_seek(m, m->sl_hit, e->x); return 1; }
    /* tap sur une ligne de la file : la liste commence sous la ligne d'info */
    if (m->n && y > m->q_top && y < m->q_top + m->n * dr_dpi(44)) {
        int i = (y - m->q_top - (int)m->sc.offset) / dr_dpi(44);
        if (i >= 0 && i < m->n) { m->cur = i; m->pos = 0; mu_play_file(m); }
        return 1;
    }
    return 1;
}
static void music_tick(DrAppInst *a, float now) {
    Mus *m = a->ud;
    dr_scroller_update(&m->sc, now);
    if (!m->playing || m->cur < 0) { m->t0 = now; return; }
    if (m->t0 == 0) m->t0 = now;
    float dt = (now - m->t0) / 1000.f;
    m->t0 = now;
    if (!(dt > 0) || dt > 2) return;
    m->pos += dt;
    Track *t = &m->t[m->cur];
    int done = t->dur > 0 && m->pos >= t->dur;
    if (m->pid > 0) { int st; if (waitpid(m->pid, &st, WNOHANG) == m->pid) { m->pid = 0; done = 1; } }
    if (done) {
        m->pos = 0;
        if (m->shuffle && m->n > 1) { int c; do { c = rand() % m->n; } while (c == m->cur); m->cur = c; }
        else m->cur = m->repeat ? m->cur : (m->cur + 1) % m->n;
        if (!m->repeat) mu_play_file(m); else mu_play_file(m);
    }
}
const DrAppDef droid_music_appdef = {
    .id = "com.droid.music", .label = "Musique", .icon = "library_music", .bg = 0x121212,
    .create = music_create, .destroy = music_destroy, .draw = music_draw,
    .event = music_event, .tick = music_tick,
};
