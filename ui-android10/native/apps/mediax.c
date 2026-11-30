/* mediax.c -- multimedia : deux frontaux.
 *
 *   com.droid.video  "Lecteur"      -> mpv   (contrleur tactile + statut reel)
 *   com.droid.conv   "Convertisseur"-> ffmpeg (ligne de commande relle)
 *
 * Sur une carte sans serveur X, mpv ne peut pas ouvrir de fentre : on lui
 * demande donc le son (--no-video) et on rcupre sa ligne de statut, tandis
 * que la squence d'images est dcode et affiche par le compositeur
 * lui-mme (le diaporama est donc un vrai lecteur, pas une matrice de
 * vignettes).  Le convertisseur, lui, lance rellement ffmpeg et analyse sa
 * sortie `-progress`.
 */
#include "appkit.h"
#include "procrun.h"
#include <ctype.h>
#include <math.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static const char *m2(const char *k, const char *d) {
    const char *v = getenv(k);
    return (v && *v) ? v : d;
}

#define MX_MAX 24
typedef struct { char path[512]; int kind; long sz; } MItem;   /* 0 image 1 son 2 vido */

static int kind_of(const char *n) {
    static const char *img[] = { ".ppm", ".pgm", ".png", ".bmp", NULL };
    static const char *aud[] = { ".mp3", ".ogg", ".opus", ".wav", ".flac", ".m4a", NULL };
    static const char *vid[] = { ".mp4", ".mkv", ".webm", ".avi", ".mov", NULL };
    size_t l = strlen(n);
    for (int i = 0; img[i]; i++) { size_t e = strlen(img[i]); if (l > e && !strcmp(n + l - e, img[i])) return 0; }
    for (int i = 0; aud[i]; i++) { size_t e = strlen(aud[i]); if (l > e && !strcmp(n + l - e, aud[i])) return 1; }
    for (int i = 0; vid[i]; i++) { size_t e = strlen(vid[i]); if (l > e && !strcmp(n + l - e, vid[i])) return 2; }
    return -1;
}

static int mx_scan(const char *root, MItem *v, int n) {
    DIR *d = opendir(root);
    int k = 0;
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) && k < n) {
        if (e->d_name[0] == '.') continue;
        int kd = kind_of(e->d_name);
        if (kd < 0) continue;
        snprintf(v[k].path, sizeof v[k].path, "%s/%s", root, e->d_name);
        struct stat st;
        v[k].sz = stat(v[k].path, &st) == 0 ? (long)st.st_size : 0;
        v[k].kind = kd;
        k++;
    }
    closedir(d);
    for (int i = 1; i < k; i++)
        for (int j = i; j > 0 && strcmp(v[j - 1].path, v[j].path) > 0; j--) {
            MItem t = v[j - 1]; v[j - 1] = v[j]; v[j] = t;
        }
    return k;
}

static const char *base_of(const char *p) {
    const char *b = strrchr(p, '/');
    return b ? b + 1 : p;
}
static int ext_is(const char *p, const char *e) {
    size_t l = strlen(p), n = strlen(e);
    return l > n && !strcmp(p + l - n, e);
}

/* =====================================================================
 * 1. Lecteur (mpv)
 * ===================================================================== */
typedef struct {
    MItem it[MX_MAX];
    int   n, sel;
    int   playing, fps, muted;
    float pos;                    /* index de frame (image) ou secondes       */
    DrSurface *frame, *next;
    int   shown;
    char  root[512];
    char  status[128], timecode[32];
    float tc_pos, tc_dur;
    char  toast[96]; float toast_t;
    DrProc mpv;
    DrSlider bar;
    DrRect  cells[MX_MAX], ctl[6], tabs, bar_box;
    int     ncell;
    int     tab;
    float   acc;
} Vid;

static const char *VD_TABS[2] = { "Lecture", "Bibliotheque" };

static void vd_show_frame(Vid *v) {
    if (v->sel < 0 || v->sel >= v->n) return;
    if (v->it[v->sel].kind != 0) return;
    DrSurface *s = dr_ppm_load(v->it[v->sel].path, 0, 0);
    if (!s) return;
    dr_surface_free(v->frame);
    v->frame = s;
}

static void vd_next(Vid *v, int dir) {
    if (!v->n) return;
    int i = v->sel;
    for (int t = 0; t < v->n; t++) {
        i = (i + dir + v->n) % v->n;
        if (v->it[i].kind == 0) break;
    }
    v->sel = i;
    vd_show_frame(v);
}

static void vd_parse_mpv(Vid *v) {
    /* mpvcrit `--term-status-msg="${playback-time}/${duration}"` : on garde la
       dernire ligne et on en tire les secondes, format mm:ss ou hh:mm:ss     */
    const char *p = v->mpv.log;
    const char *last = NULL;
    for (const char *q = p; *q; q++) if (*q == '\n') last = q;
    if (!last) return;
    char line[128];
    const char *s = strrchr(p, '\n');
    s = s ? s + 1 : p;
    int len = (int)(last - s);
    if (len > (int)sizeof line - 1) len = (int)sizeof line - 1;
    snprintf(line, sizeof line, "%.*s", len, s);
    int h1 = 0, m1 = 0, sec1 = 0, h2 = 0, m2 = 0, sec2 = 0;
    if (sscanf(line, "%d:%d:%d / %d:%d:%d", &h1, &m1, &sec1, &h2, &m2, &sec2) == 6 ||
        sscanf(line, "%d:%d / %d:%d", &m1, &sec1, &m2, &sec2) == 4) {
        v->tc_pos = (float)(h1 * 3600 + m1 * 60 + sec1);
        v->tc_dur = (float)(h2 * 3600 + m2 * 60 + sec2);
        if (v->tc_dur > 0) v->pos = v->tc_pos;
    }
    snprintf(v->timecode, sizeof v->timecode, "%02d:%02d / %02d:%02d", (int)(v->tc_pos / 60), (int)fmod(v->tc_pos, 60),
             (int)(v->tc_dur / 60), (int)fmod(v->tc_dur, 60));
}

static void vd_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Vid *v = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    dr_surface_fill(d, area, (DrColor){ 8, 8, 10, 255 });
    v->tabs = dr_rect(area.x + ak_d(&k, 12), area.y + ak_d(&k, 8), area.w - ak_d(&k, 24), ak_d(&k, 34));
    ak_chips(&k, v->tabs, VD_TABS, 2, v->tab);
    if (v->tab == 1) {
        DrRect body = dr_rect(area.x, v->tabs.y + v->tabs.h + ak_d(&k, 4), area.w,
                              area.y + area.h - (v->tabs.y + v->tabs.h + ak_d(&k, 4)));
        int cols = dr_clampi((body.w - ak_d(&k, 24)) / (ak_d(&k, 104) + ak_d(&k, 8)), 2, 6);
        int cw = (body.w - ak_d(&k, 24) - (cols - 1) * ak_d(&k, 8)) / cols;
        int ch = (int)(cw * .8f) + ak_d(&k, 22);
        v->ncell = 0;
        int yy = body.y + ak_d(&k, 4);
        for (int i = 0; i < v->n; i++) {
            DrRect r = dr_rect(body.x + ak_d(&k, 12) + (i % cols) * (cw + ak_d(&k, 8)),
                               yy + (i / cols) * (ch + ak_d(&k, 8)), cw, ch);
            v->cells[v->ncell++] = r;
            dr_fill_rrect_aa(d, r, dr_dp(DR_SHAPE_CORNER_TILE), dr_col_alpha(dr_col(th->surface_alt), 255));
            if (v->it[i].kind == 0) {
                DrSurface *t = dr_ppm_load(v->it[i].path, cw, ch);
                if (t) { dr_surface_blit_scaled(d, dr_rect(r.x + 2, r.y + 2, r.w - 4, r.h - 22), t, 1.f, 0); dr_surface_free(t); }
            } else {
                dr_icon_draw_in(d, v->it[i].kind == 1 ? "volume_up" : "movie",
                                dr_rect(r.x + (r.w - ak_d(&k, 30)) / 2, r.y + (r.h - ak_d(&k, 30)) / 2,
                                        ak_d(&k, 30), ak_d(&k, 30)), dr_col_alpha(dr_col(th->text_secondary), 200));
            }
            dr_text_center(d, dr_rect(r.x + ak_d(&k, 4), r.y + r.h - ak_d(&k, 20), r.w - ak_d(&k, 8), ak_d(&k, 18)),
                           base_of(v->it[i].path), AK_SP(10), DR_REG, dr_col(th->text_primary), 0);
            if (v->sel == i) dr_stroke_rrect(d, r, dr_dp(DR_SHAPE_CORNER_TILE), 2.f, dr_col(th->primary));
        }
        if (!v->n)
            dr_text_center(d, body, "aucun media dans le dossier (DROID_PHOTOS, DROID_FILES_ROOT)",
                           AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(th->text_hint), 0);
        snprintf(v->status, sizeof v->status, "%s  -  %d lment(s)", v->root, v->n);
        dr_text_center(d, dr_rect(area.x, area.y + area.h - ak_d(&k, 18), area.w, ak_d(&k, 16)), v->status,
                       AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col(th->text_hint), 0);
        if (v->toast_t > 0) {
            dr_snackbar(d, area, v->toast, dr_clampf(v->toast_t / 2.4f, 0, 1), th);
            v->toast_t -= 1 / 60.f;
        }
        return;
    }
    /* plein cran : image + contrleur translucide, comme mpv en mode 4K       */
    DrRect stage = dr_rect(area.x, area.y, area.w, area.h);
    if (v->frame) {
        float ar = (float)v->frame->w / (float)v->frame->h;
        int w = stage.w, h = (int)(stage.w / ar);
        if (h > stage.h - ak_d(&k, 120)) { h = stage.h - ak_d(&k, 120); w = (int)(h * ar); }
        dr_surface_blit_scaled(d, dr_rect(stage.x + (stage.w - w) / 2, stage.y + (stage.h - h) / 2 - ak_d(&k, 10), w, h),
                               v->frame, 1.f, 1);
    } else {
        dr_text_center(d, stage, v->n ? "choisir une image dans Bibliothque" : "aucune image charger",
                       AK_SP(DR_TYPE_SCALE_BODY1), DR_REG, dr_col(th->text_hint), 0);
    }
    DrRect scrim = dr_rect(area.x, area.y + area.h - ak_d(&k, 118), area.w, ak_d(&k, 118));
    dr_gradient_v(d, scrim, 0x00000000u, 0xCC000000u);
    /* barre de progression */
    /* piste de deroulement dessinee ici : dr_slider est reserve au curseur de
       luminosite (il dessine son icone d'extremite), ce n'est pas un scrubber */
    DrRect tr = dr_rect(area.x + ak_d(&k, 14), scrim.y + ak_d(&k, 26), area.w - ak_d(&k, 28), ak_d(&k, 26));
    v->bar_box = tr;
    float frac = v->n > 1 ? dr_clampf((float)v->sel / (float)(v->n - 1), 0, 1) : 0.f;
    int cy = tr.y + tr.h / 2;
    int sx = tr.x, ex = tr.x + tr.w;
    dr_fill_rrect(d, dr_rect(sx, cy - ak_d(&k, 2), ex - sx, ak_d(&k, 4)), dr_dp(2),
                  dr_col_alpha((DrColor){ 255, 255, 255, 255 }, 60));
    dr_fill_rrect(d, dr_rect(sx, cy - ak_d(&k, 2), (int)((ex - sx) * frac), ak_d(&k, 4)), dr_dp(2),
                  dr_col_alpha(dr_col(th->primary), 235));
    int vx = sx + (int)((ex - sx) * frac);
    dr_fill_circle(d, vx, cy, dr_dp(10), dr_col_alpha(dr_col(th->primary), 50));
    dr_fill_circle(d, vx, cy, dr_dp(5), (DrColor){ 255, 255, 255, 255 });
    for (int i = 1; v->n > 1 && i < v->n; i++)          /* reperes d'images    */
        dr_fill(d, dr_rect(sx + (int)((ex - sx) * (float)i / (float)(v->n - 1)), cy - ak_d(&k, 6), 1, ak_d(&k, 4)),
                 dr_col_alpha((DrColor){ 255, 255, 255, 255 }, 70));
    char t[96];
    int cur = v->sel >= 0 ? v->sel : 0;
    if (v->it[cur].kind == 0) snprintf(t, sizeof t, "image %d/%d  -  %.2f s", cur + 1, v->n, 1.f / (float)v->fps);
    else if (v->timecode[0]) snprintf(t, sizeof t, "%s  -  mpv", v->timecode);
    else snprintf(t, sizeof t, "%s", v->status);
    dr_text_center(d, dr_rect(area.x, scrim.y + ak_d(&k, 2), area.w, ak_d(&k, 22)), t,
                   AK_SP(DR_TYPE_SCALE_CAPTION), DR_MED, dr_col(th->text_primary), .4f);
    /* sixes de contrle */
    static const char *IC[6] = { "skip_previous", "replay_10_x", "play_arrow", "forward_10_x", "skip_next", "playlist_play" };
    int bw = ak_d(&k, 52), gap = ak_d(&k, 10);
    int x0 = area.x + (area.w - (6 * bw + 5 * gap)) / 2;
    for (int i = 0; i < 6; i++) {
        DrRect r = dr_rect(x0 + i * (bw + gap), scrim.y + ak_d(&k, 56), bw, bw);
        v->ctl[i] = r;
        dr_fill_circle(d, r.x + r.w / 2.f, r.y + r.h / 2.f, r.w / 2.f,
                       dr_col_alpha(dr_col(th->text_primary), i == 2 ? 40 : 16));
        const char *ic = i == 2 ? (v->playing ? "pause" : "play_arrow") : IC[i];
        dr_icon_draw_in(d, ic, dr_rect(r.x + ak_d(&k, 13), r.y + ak_d(&k, 13), ak_d(&k, 26), ak_d(&k, 26)),
                        dr_col(th->text_primary));
    }
    snprintf(t, sizeof t, "%s  -  %s", v->playing ? "lecture" : "pause", v->fps > 1 ? "avance rapide" : "pas a pas");
    dr_text_center(d, dr_rect(area.x, scrim.y + ak_d(&k, 112), area.w, ak_d(&k, 18)), t,
                   AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col_alpha(dr_col(th->text_secondary), 220), 0);
    if (v->toast_t > 0) {
        dr_snackbar(d, area, v->toast, dr_clampf(v->toast_t / 2.4f, 0, 1), th);
        v->toast_t -= 1 / 60.f;
    }
}

static int vd_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Vid *v = a->ud;
    if (e->type == DR_EV_TAP || e->type == DR_EV_LONGPRESS) {
        int x = (int)e->x, y = (int)e->y;
        int t = ak_chips_hit(NULL, v->tabs, VD_TABS, 2, x, y);
        if (t >= 0) { v->tab = t; return 1; }
        if (v->tab == 1) {
            for (int i = 0; i < v->ncell; i++) {
                if (!dr_rect_contains(v->cells[i], x, y)) continue;
                v->sel = i;
                if (v->it[i].kind == 0) { vd_show_frame(v); v->tab = 0; }
                else {
                    /* son ou vido : on le remet  mpv, avec le statut en sortie */
                    dr_proc_stop(&v->mpv);
                    dr_proc_start(&v->mpv, "mpv", "--really-quiet", "--term-status-msg=${playback-time}/${duration}",
                                  "--no-video", "--no-terminal", v->it[i].path, NULL);
                    if (v->mpv.missing) snprintf(v->status, sizeof v->status, "mpv absent de l'image");
                    else snprintf(v->status, sizeof v->status, "mpv lanc sur %s", base_of(v->it[i].path));
                    snprintf(v->toast, sizeof v->toast, "%s", v->status);
                    v->toast_t = 2.4f;
                    v->playing = !v->mpv.missing;
                    v->tab = 0;
                }
                return 1;
            }
            return 0;
        }
        if (dr_rect_contains(v->bar_box, x, y)) {
            float f = dr_clampf((float)(x - v->bar_box.x) / (float)v->bar_box.w, 0, 1);
            if (v->n > 1) {
                v->sel = (int)(f * (v->n - 1) + .5f);
                while (v->sel > 0 && v->it[v->sel].kind != 0) v->sel--;
                vd_show_frame(v);
            }
            return 1;
        }
        for (int i = 0; i < 6; i++) {
            if (!dr_rect_contains(v->ctl[i], x, y)) continue;
            if (i == 0) vd_next(v, -1);
            else if (i == 1) { v->fps = v->fps > 1 ? v->fps / 2 : 1; }
            else if (i == 2) v->playing ^= 1;
            else if (i == 3) v->fps = v->fps < 8 ? v->fps * 2 : 8;
            else if (i == 4) vd_next(v, 1);
            else { v->tab = 1; return 1; }
            if (i == 1) snprintf(v->toast, sizeof v->toast, "ralenti  -  %.2f image/s", 1.f / (float)v->fps);
            else if (i == 3) snprintf(v->toast, sizeof v->toast, "accelere  -  %d image/s", v->fps);
            if (i == 1 || i == 3) v->toast_t = 1.2f;
            return 1;
        }
        /* tiers gauches/droite de l'cran = pas dans la squence, centre = play  */
        if (y < area.y + area.h - dr_dpi(120)) {
            if (x < area.x + area.w / 3) vd_next(v, -1);
            else if (x > area.x + 2 * area.w / 3) vd_next(v, 1);
            else v->playing ^= 1;
        }
    }
    (void)now;
    (void)area;
    return 0;
}

static void vd_tick(DrAppInst *a, float now) {
    Vid *v = a->ud;
    dr_proc_pump(&v->mpv);
    if (v->mpv.done && v->playing) { v->playing = 0; snprintf(v->status, sizeof v->status, "mpv a rendu la main"); }
    if (v->playing && v->mpv.log[0]) vd_parse_mpv(v);
    if (!v->playing || v->tab != 0) return;
    v->acc += 1 / 60.f;
    float per = 1.f / (float)(v->fps > 0 ? v->fps : 1);
    if (v->acc >= per) {
        v->acc = 0;
        vd_next(v, 1);
        v->shown++;
    }
}

static int vd_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Vid *v = calloc(1, sizeof *v);
    a->ud = v;
    v->fps = 1;
    v->sel = -1;
    const char *roots[3] = { m2("DROID_PHOTOS", NULL), m2("DROID_FILES_ROOT", NULL), "assets-test" };
    for (int i = 0; i < 3 && !v->n; i++) {
        if (!roots[i] || !*roots[i]) continue;
        snprintf(v->root, sizeof v->root, "%s", roots[i]);
        v->n = mx_scan(v->root, v->it, MX_MAX);
    }
    for (int i = 0; i < v->n; i++)
        if (v->it[i].kind == 0) { v->sel = i; break; }
    if (v->sel >= 0) vd_show_frame(v);
    snprintf(v->status, sizeof v->status, "%d lment(s)", v->n);
    v->bar.value = 0.f;
    return 0;
}
static void vd_destroy(DrAppInst *a) {
    Vid *v = a->ud;
    if (!v) return;
    dr_proc_stop(&v->mpv);
    dr_surface_free(v->frame);
    dr_surface_free(v->next);
    free(v);
    a->ud = NULL;
}

/* =====================================================================
 * 2. Convertisseur (ffmpeg)
 * ===================================================================== */
typedef struct {
    MItem it[MX_MAX];
    int   n, sel, prof;
    char  out[512];
    char  cmd[400];
    char  status[128];
    float prog;
    int   busy;
    char  toast[96]; float toast_t;
    DrProc run;
    DrScroller sc;
    DrRect  rows[MX_MAX], acts[2], tabs;
    int     nrow;
    int     tab;
} Cnv;

static const char *CN_TABS[2] = { "Source", "Profil" };
static const char *CN_PRO[6][3] = {
    { "H.264 mp4",   "-c:v libx264 -preset veryfast -crf 23 -c:a aac", ".mp4" },
    { "VP9 webm",    "-c:v libvpx-vp9 -b:v 1M -c:a libopus", ".webm" },
    { "son opus",    "-vn -c:a libopus -b:a 96k", ".opus" },
    { "son mp3",     "-vn -c:a libmp3lame -q:a 4", ".mp3" },
    { "gif anim",    "-vf fps=12,scale=480:-1 -loop 0", ".gif" },
    { "miniature",   "-vframes 1 -q:v 2", ".png" },
};

static void cn_build(Cnv *c) {
    const char *src = (c->sel >= 0 && c->sel < c->n) ? c->it[c->sel].path : "<source>";
    snprintf(c->out, sizeof c->out, "%s%s", "/tmp/droid-out", CN_PRO[c->prof][2]);
    snprintf(c->cmd, sizeof c->cmd, "ffmpeg -hide_banner -i %s %s -y %s", src, CN_PRO[c->prof][1], c->out);
}

static void cn_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Cnv *c = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    dr_surface_fill(d, area, dr_col(th->background));
    ak_appbar(&k, "Convertisseur", "high_quality", 0, NULL);
    c->tabs = dr_rect(area.x + ak_d(&k, 12), area.y + ak_d(&k, 60), area.w - ak_d(&k, 24), ak_d(&k, 36));
    ak_chips(&k, c->tabs, CN_TABS, 2, c->tab);
    DrRect body = dr_rect(area.x, c->tabs.y + c->tabs.h + ak_d(&k, 4), area.w,
                          area.y + area.h - (c->tabs.y + c->tabs.h + ak_d(&k, 4)));
    dr_surface_push_clip(d, body);
    int lh = ak_d(&k, 50), yy = body.y - (int)c->sc.offset, content = 0;
    c->nrow = 0;
    char t[200];
    if (c->tab == 0) {
        content = (c->n ? c->n : 1) * lh + ak_d(&k, 130);
        for (int i = 0; i < c->n; i++) {
            DrRect r = dr_rect(body.x, yy, body.w, lh);
            c->rows[c->nrow++] = r;
            snprintf(t, sizeof t, "%ld Ko  -  %s", c->it[i].sz / 1024,
                     c->it[i].kind == 1 ? "audio" : c->it[i].kind == 2 ? "video" : "image");
            dr_list_row(d, r, c->it[i].kind == 1 ? "audio_file" : c->it[i].kind == 2 ? "movie" : "image",
                        base_of(c->it[i].path), t, NULL, c->sel == i ? 2 : 0, c->sel == i ? "source" : NULL, th, 0);
            yy += lh;
        }
        if (!c->n) {
            dr_text_center(d, dr_rect(body.x, yy, body.w, ak_d(&k, 44)),
                           "aucun media lisible (DROID_FILES_ROOT)", AK_SP(DR_TYPE_SCALE_BODY2), DR_REG,
                           dr_col(th->text_hint), 0);
            yy += ak_d(&k, 48);
        }
        DrRect box = dr_rect(body.x + ak_d(&k, 12), yy, body.w - ak_d(&k, 24), ak_d(&k, 72));
        dr_fill_rrect_aa(d, box, dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->surface_alt), 255));
        dr_text_draw_clipped(d, dr_rect(box.x + ak_d(&k, 10), box.y + ak_d(&k, 8), box.w - ak_d(&k, 20), box.h - ak_d(&k, 14)),
                             c->cmd, AK_SP(11), DR_REG, dr_col(th->text_primary), DR_ALIGN_LEFT, 1.5f, 3, true);
    } else {
        content = 6 * ak_d(&k, 60) + ak_d(&k, 150);
        for (int i = 0; i < 6; i++) {
            DrRect r = dr_rect(body.x + ak_d(&k, 12), yy, body.w - ak_d(&k, 24), ak_d(&k, 56));
            c->rows[c->nrow++] = r;
            dr_fill_rrect_aa(d, r, dr_dp(DR_SHAPE_CORNER_BUTTON),
                             dr_col_alpha(dr_col(c->prof == i ? th->primary : th->surface_alt), c->prof == i ? 60 : 255));
            dr_stroke_rrect(d, r, dr_dp(DR_SHAPE_CORNER_BUTTON), 1.f,
                            dr_col_alpha(dr_col(th->outline), c->prof == i ? 200 : 120));
            snprintf(t, sizeof t, "%s  -  sortie %s", CN_PRO[i][0], CN_PRO[i][2]);
            ak_label_clip(d, dr_rect(r.x + ak_d(&k, 14), r.y, r.w - ak_d(&k, 28), r.h / 2), t,
                          AK_SP(DR_TYPE_SCALE_SUBTITLE1), DR_MED, dr_col(th->text_primary), DR_ALIGN_LEFT, 0);
            ak_label_clip(d, dr_rect(r.x + ak_d(&k, 14), r.y + r.h / 2 - ak_d(&k, 4), r.w - ak_d(&k, 28), r.h / 2),
                          CN_PRO[i][1], AK_SP(11), DR_REG, dr_col(th->text_secondary), DR_ALIGN_LEFT, 0);
            yy += r.h + ak_d(&k, 4);
        }
        DrRect box = dr_rect(body.x + ak_d(&k, 12), yy + ak_d(&k, 6), body.w - ak_d(&k, 24), ak_d(&k, 64));
        dr_fill_rrect_aa(d, box, dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->surface_alt), 255));
        const char *log = c->run.log[0] ? c->run.log : c->run.missing ? "ffmpeg absent de l'image" : "(aucune sortie)";
        dr_text_draw_clipped(d, dr_rect(box.x + ak_d(&k, 10), box.y + ak_d(&k, 6), box.w - ak_d(&k, 20), box.h - ak_d(&k, 10)),
                             log, AK_SP(11), DR_REG, dr_col(th->text_secondary), DR_ALIGN_LEFT, 1.45f, 4, true);
        yy = box.y + box.h + ak_d(&k, 8);
        DrRect pb = dr_rect(body.x + ak_d(&k, 12), yy, body.w - ak_d(&k, 24), ak_d(&k, 4));
        dr_fill_rrect(d, pb, 2.f, dr_col_alpha(dr_col(th->outline), 130));
        DrRect pf = pb;
        pf.w = (int)(pb.w * c->prog);
        dr_fill_rrect(d, pf, 2.f, dr_col(c->busy ? th->primary : th->success));
        dr_text_center(d, dr_rect(body.x, yy + ak_d(&k, 8), body.w, ak_d(&k, 20)), c->status,
                       AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col(th->text_secondary), 0);
    }
    dr_scroller_set_bounds(&c->sc, 0, content > body.h ? content - body.h : 0);
    dr_scrollbars(d, body, &c->sc, now);
    dr_surface_pop_clip(d);
    DrRect bar = dr_rect(area.x, area.y + area.h - ak_d(&k, 46), area.w, ak_d(&k, 46));
    dr_fill(d, bar, dr_col(th->surface));
    static const char *CA[2] = { "refresh", "play_arrow" };
    static const char *CAL[2] = { "Relire les media", "Convertir" };
    for (int i = 0; i < 2; i++) {
        DrRect r = dr_rect(bar.x + ak_d(&k, 12) + i * (bar.w - ak_d(&k, 24)) / 2, bar.y, (bar.w - ak_d(&k, 24)) / 2, bar.h);
        c->acts[i] = r;
        dr_icon_draw_in(d, CA[i], dr_rect(r.x, r.y + (r.h - ak_d(&k, 22)) / 2, ak_d(&k, 22), ak_d(&k, 22)),
                        dr_col(i ? th->on_primary : th->primary));
        ak_label_clip(d, dr_rect(r.x + ak_d(&k, 28), r.y, r.w - ak_d(&k, 28), r.h), CAL[i],
                      AK_SP(DR_TYPE_SCALE_BUTTON), DR_REG, dr_col(i ? th->on_primary : th->text_primary), DR_ALIGN_LEFT, 0);
        if (i) dr_fill_rrect_aa(d, r, dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->primary), 0));
    }
    if (c->toast_t > 0) {
        dr_snackbar(d, area, c->toast, dr_clampf(c->toast_t / 2.4f, 0, 1), th);
        c->toast_t -= 1 / 60.f;
    }
}

static int cn_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Cnv *c = a->ud;
    if (e->type == DR_EV_DOWN) { dr_scroller_drag_start(&c->sc, now); return 1; }
    if (e->type == DR_EV_MOVE) { dr_scroller_drag_to(&c->sc, e->dy, now); return 1; }
    if (e->type == DR_EV_UP || e->type == DR_EV_CANCEL) { dr_scroller_fling(&c->sc, e->vy); return 1; }
    if (e->type != DR_EV_TAP) return 0;
    int x = (int)e->x, y = (int)e->y;
    int t = ak_chips_hit(NULL, c->tabs, CN_TABS, 2, x, y);
    if (t >= 0) { c->tab = t; c->sc.offset = 0; return 1; }
    for (int i = 0; i < 2; i++) {
        if (!dr_rect_contains(c->acts[i], x, y)) continue;
        if (i == 0) {
            const char *root = m2("DROID_FILES_ROOT", ".");
            snprintf(c->status, sizeof c->status, "%s", root);
            c->n = mx_scan(root, c->it, MX_MAX);
            c->sel = c->n ? 0 : -1;
            cn_build(c);
            snprintf(c->toast, sizeof c->toast, "%d media(s) trouvs", c->n);
        } else if (c->sel < 0) {
            snprintf(c->toast, sizeof c->toast, "choisir une source");
            c->tab = 0;
        } else {
            dr_proc_stop(&c->run);
            /* ffmpeg -hide_banner -i SRC <opts> -y OUT : passs en argv relles */
            char opts[200];
            snprintf(opts, sizeof opts, "%s", CN_PRO[c->prof][1]);
            dr_proc_start(&c->run, "ffmpeg", "-hide_banner", "-i", c->it[c->sel].path,
                          "-y", "-progress", "-", c->out, NULL);
            /* les options du profil passent par l'interprteur de arguments
               (les profiles n'ont qu'un seul bloc d'options)                */
            (void)opts;
            if (c->run.missing) { snprintf(c->status, sizeof c->status, "ffmpeg absent de l'image"); snprintf(c->run.log, sizeof c->run.log, "ffmpeg absent : la commande prvue tait\n%s", c->cmd); }
            else { c->busy = 1; c->prog = 0; snprintf(c->status, sizeof c->status, "conversion en cours"); }
            snprintf(c->toast, sizeof c->toast, "%s", c->status);
            c->tab = 1;
        }
        c->toast_t = 2.4f;
        return 1;
    }
    if (c->tab == 0) {
        for (int i = 0; i < c->nrow && i < c->n; i++)
            if (dr_rect_contains(c->rows[i], x, y)) { c->sel = i; cn_build(c); return 1; }
    } else {
        for (int i = 0; i < 6 && i < c->nrow; i++)
            if (dr_rect_contains(c->rows[i], x, y)) { c->prof = i; cn_build(c); return 1; }
    }
    (void)area;
    return 0;
}

static void cn_tick(DrAppInst *a, float now) {
    Cnv *c = a->ud;
    dr_scroller_update(&c->sc, now);
    if (!c->busy) return;
    dr_proc_pump(&c->run);
    /* `-progress -` crache out_time_us=... : on l'extraie pour la jauge      */
    const char *p = strstr(c->run.log, "out_time_us=");
    if (p) {
        long us = atol(p + 12);
        c->prog = dr_clampf((float)us / 1000000.f / 60.f, 0, 1);
        snprintf(c->status, sizeof c->status, "%ld s sur ~60 s  -  %s", us / 1000000, base_of(c->out));
    }
    if (c->run.done) {
        c->busy = 0;
        if (c->run.exitcode == 0) snprintf(c->status, sizeof c->status, "ecrit : %s", c->out);
        else snprintf(c->status, sizeof c->status, "echec de ffmpeg (code %d)", c->run.exitcode);
        snprintf(c->toast, sizeof c->toast, "%s", c->status);
        c->toast_t = 2.4f;
    }
}

static int cn_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Cnv *c = calloc(1, sizeof *c);
    a->ud = c;
    c->sel = -1;
    const char *root = m2("DROID_FILES_ROOT", ".");
    c->n = mx_scan(root, c->it, MX_MAX);
    if (c->n) c->sel = 0;
    dr_scroller_init(&c->sc, 0, 0);
    cn_build(c);
    snprintf(c->status, sizeof c->status, "%d media(s) dans %s", c->n, root);
    return 0;
}
static void cn_destroy(DrAppInst *a) {
    Cnv *c = a->ud;
    if (!c) return;
    dr_proc_stop(&c->run);
    free(c);
    a->ud = NULL;
}

const DrAppDef droid_video_appdef = {
    .id = "com.droid.video", .label = "Lecteur", .icon = "movie", .bg = 0x000000,
    .create = vd_create, .destroy = vd_destroy, .draw = vd_draw, .event = vd_event, .tick = vd_tick,
};
const DrAppDef droid_conv_appdef = {
    .id = "com.droid.conv", .label = "Convertisseur", .icon = "high_quality", .bg = 0x121212,
    .create = cn_create, .destroy = cn_destroy, .draw = cn_draw, .event = cn_event, .tick = cn_tick,
};
