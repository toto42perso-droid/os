/* pkg.c -- fichiers compresses et telechargement :
 *
 *   com.droid.archive  "Archives"        -> PeaZip (zip/unzip/tar réels)
 *   com.droid.dl       "Telechargements" -> yt-dlp
 *
 * Les deux applis sont de simples frontaux : la liste du contenu d'une
 * archive est la sortie reelle de `unzip -l` / `tar -tzvf`, la compression
 * est un `zip -r` veritable, et la file de telechargement est un fichier
 * texte que l'on peut aussi remplir a la main depuis un terminal.
 */
#include "appkit.h"
#include "procrun.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static const char *e2(const char *k, const char *d) {
    const char *v = getenv(k);
    return (v && *v) ? v : d;
}

/* =====================================================================
 * 1. Archives (PeaZip)
 * ===================================================================== */
#define AR_MAX 16
typedef struct {
    char  dir[512];
    char  name[AR_MAX][180];
    long  sz[AR_MAX];
    int   n, sel;
    int   pick[AR_MAX];
    int   tab;                     /* 0 contenu 1 extraire 2 creer           */
    char  dest[256];
    char  status[140];
    char  toast[96]; float toast_t;
    DrProc list, run;
    DrScroller sc;
    DrRect  rows[AR_MAX], acts[3], tabs;
    int     nrow;
} Arch;

static const char *AR_TABS[3] = { "Contenu", "Extraire", "Creer" };

static int is_arch(const char *n) {
    size_t l = strlen(n);
    static const char *ext[] = { ".zip", ".jar", ".tar", ".tgz", ".gz", ".bz2", ".xz", ".7z", ".lz4", NULL };
    for (int i = 0; ext[i]; i++) {
        size_t e = strlen(ext[i]);
        if (l > e && !strcmp(n + l - e, ext[i])) return 1;
    }
    return 0;
}

static void ar_scan(Arch *ar) {
    DIR *d = opendir(ar->dir);
    ar->n = 0;
    if (!d) { snprintf(ar->status, sizeof ar->status, "dossier absent : %s", ar->dir); return; }
    struct dirent *e;
    while ((e = readdir(d)) && ar->n < AR_MAX) {
        if (e->d_name[0] == '.') continue;
        char p[700];
        snprintf(p, sizeof p, "%s/%s", ar->dir, e->d_name);
        struct stat st;
        if (stat(p, &st) != 0) continue;
        if (is_arch(e->d_name)) {
            snprintf(ar->name[ar->n], sizeof ar->name[0], "%s", e->d_name);
            ar->sz[ar->n] = (long)st.st_size;
            ar->n++;
        }
    }
    closedir(d);
    for (int i = 1; i < ar->n; i++)
        for (int j = i; j > 0 && strcmp(ar->name[j - 1], ar->name[j]) > 0; j--) {
            char t[180]; long z = ar->sz[j - 1];
            snprintf(t, sizeof t, "%s", ar->name[j - 1]);
            snprintf(ar->name[j - 1], sizeof ar->name[0], "%s", ar->name[j]);
            snprintf(ar->name[j], sizeof ar->name[0], "%s", t);
            ar->sz[j - 1] = ar->sz[j]; ar->sz[j] = z;
        }
    snprintf(ar->status, sizeof ar->status, "%d archive(s) dans %s", ar->n, ar->dir);
}

static void ar_listing(Arch *ar) {
    dr_proc_stop(&ar->list);
    if (ar->sel < 0) return;
    char p[700];
    snprintf(p, sizeof p, "%s/%s", ar->dir, ar->name[ar->sel]);
    size_t l = strlen(p);
    if (l > 4 && !strcmp(p + l - 4, ".zip")) dr_proc_start(&ar->list, "unzip", "-l", p, NULL);
    else if (l > 4 && (!strcmp(p + l - 4, ".jar") || !strcmp(p + l - 4, ".tgz") || !strcmp(p + l - 4, ".tar")))
        dr_proc_start(&ar->list, "tar", "-tvf", p, NULL);
    else if (l > 3 && !strcmp(p + l - 3, ".gz")) dr_proc_start(&ar->list, "tar", "-tzvf", p, NULL);
    else dr_proc_start(&ar->list, "tar", "-tvf", p, NULL);
}

static void ar_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Arch *ar = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    dr_surface_fill(d, area, dr_col(th->background));
    ak_appbar(&k, "Archives", "folder_zip", 0, NULL);
    ar->tabs = dr_rect(area.x + ak_d(&k, 12), area.y + ak_d(&k, 60), area.w - ak_d(&k, 24), ak_d(&k, 36));
    ak_chips(&k, ar->tabs, AR_TABS, 3, ar->tab);
    DrRect body = dr_rect(area.x, ar->tabs.y + ar->tabs.h + ak_d(&k, 4), area.w,
                          area.y + area.h - (ar->tabs.y + ar->tabs.h + ak_d(&k, 4)) - ak_d(&k, 48));
    dr_surface_push_clip(d, body);
    int lh = ak_d(&k, 46), yy = body.y - (int)ar->sc.offset, content = 0;
    ar->nrow = 0;
    char t[240];
    if (ar->tab == 0) {
        for (int i = 0; i < ar->n; i++) {
            DrRect r = dr_rect(body.x, yy, body.w, lh);
            ar->rows[ar->nrow++] = r;
            snprintf(t, sizeof t, "%ld Ko", ar->sz[i] / 1024);
            dr_list_row(d, r, "folder_zip", ar->name[i], ar->dir, NULL, 1, t, th, ar->sel == i);
            yy += lh;
        }
        if (!ar->n)
            dr_text_center(d, dr_rect(body.x, yy, body.w, ak_d(&k, 40)), "aucune archive ici",
                           AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(th->text_hint), 0);
        yy += ak_d(&k, 12);
        if (ar->sel >= 0) {
            DrRect box = dr_rect(body.x + ak_d(&k, 12), yy, body.w - ak_d(&k, 24),
                                 body.y + body.h - yy + (int)ar->sc.offset);
            dr_fill_rrect_aa(d, box, dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->surface_alt), 255));
            const char *log = ar->list.log[0] ? ar->list.log
                            : ar->list.missing ? "binaire zip/tar absent de l'image" : "(lecture en cours)";
            dr_text_draw_clipped(d, dr_rect(box.x + ak_d(&k, 10), box.y + ak_d(&k, 8), box.w - ak_d(&k, 20),
                                            box.h - ak_d(&k, 16)), log, AK_SP(12), DR_REG,
                                 dr_col(th->text_secondary), DR_ALIGN_LEFT, 1.5f, 60, true);
            content = (ar->n + 2) * lh + (int)(strlen(log) / 34) * ak_d(&k, 16);
        } else content = (ar->n ? ar->n : 1) * lh + ak_d(&k, 60);
    } else if (ar->tab == 1) {
        content = ak_d(&k, 260);
        DrRect r = dr_rect(body.x + ak_d(&k, 16), yy + ak_d(&k, 6), body.w - ak_d(&k, 32), ak_d(&k, 96));
        dr_card(d, r, dr_dp(DR_SHAPE_CORNER_CARD), 1, th);
        snprintf(t, sizeof t, ar->sel >= 0 ? "%s" : "aucune archive selectionnee",
                 ar->sel >= 0 ? ar->name[ar->sel] : "");
        ak_label_clip(d, dr_rect(r.x + ak_d(&k, 14), r.y + ak_d(&k, 12), r.w - ak_d(&k, 28), ak_d(&k, 24)), t,
                      AK_SP(DR_TYPE_SCALE_SUBTITLE1), DR_MED, dr_col(th->text_primary), DR_ALIGN_LEFT, 0);
        dr_text_center(d, dr_rect(r.x + ak_d(&k, 14), r.y + ak_d(&k, 40), r.w - ak_d(&k, 28), ak_d(&k, 20)),
                       "unzip -o -d  (ou tar -xf)", AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col(th->text_secondary), 0);
        DrRect dd = dr_rect(r.x + ak_d(&k, 14), r.y + r.h - ak_d(&k, 38), r.w - ak_d(&k, 28), ak_d(&k, 30));
        dr_fill_rrect_aa(d, dd, dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->surface_alt), 255));
        dr_text_center(d, dd, ar->dest, AK_SP(13), DR_REG, dr_col(th->primary), 0);
        ar->rows[ar->nrow++] = dd;
        yy = r.y + r.h + ak_d(&k, 12);
        const char *log = ar->run.log[0] ? ar->run.log : "(aucune extraction lancee)";
        dr_text_draw_clipped(d, dr_rect(body.x + ak_d(&k, 16), yy, body.w - ak_d(&k, 32), body.h), log,
                             AK_SP(12), DR_REG, dr_col(th->text_secondary), DR_ALIGN_LEFT, 1.5f, 20, true);
    } else {
        content = ar->n * lh + ak_d(&k, 40);
        for (int i = 0; i < ar->n; i++) {
            DrRect r = dr_rect(body.x, yy, body.w, lh);
            ar->rows[ar->nrow++] = r;
            dr_icon_draw_in(d, ar->pick[i] ? "check_circle" : "radio_button_unchecked",
                            dr_rect(r.x + ak_d(&k, 16), r.y + (r.h - ak_d(&k, 22)) / 2, ak_d(&k, 22), ak_d(&k, 22)),
                            dr_col(ar->pick[i] ? th->primary : th->text_hint));
            ak_label_clip(d, dr_rect(r.x + ak_d(&k, 50), r.y, r.w - ak_d(&k, 140), r.h), ar->name[i],
                          AK_SP(DR_TYPE_SCALE_SUBTITLE1), DR_REG, dr_col(th->text_primary), DR_ALIGN_LEFT, 0);
            snprintf(t, sizeof t, "%ld Ko", ar->sz[i] / 1024);
            dr_text_center(d, dr_rect(r.x + r.w - ak_d(&k, 88), r.y, ak_d(&k, 72), r.h), t,
                           AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col(th->text_secondary), 0);
            yy += lh;
        }
        dr_text_center(d, dr_rect(body.x, yy + ak_d(&k, 8), body.w, ak_d(&k, 40)),
                       "zip -r /tmp/droid-archive.zip  sur les elements coches", AK_SP(DR_TYPE_SCALE_CAPTION),
                       DR_REG, dr_col(th->text_hint), 0);
    }
    dr_scroller_set_bounds(&ar->sc, 0, content > body.h ? content - body.h : 0);
    dr_scrollbars(d, body, &ar->sc, now);
    dr_surface_pop_clip(d);
    DrRect bar = dr_rect(area.x, area.y + area.h - ak_d(&k, 48), area.w, ak_d(&k, 48));
    dr_fill(d, bar, dr_col(th->surface));
    static const char *AI[3] = { "refresh", "download", "add" };
    static const char *AL[3] = { "Relire le dossier", "Extraire ici", "Compresser la selection" };
    for (int i = 0; i < 3; i++) {
        DrRect r = dr_rect(bar.x + ak_d(&k, 12) + i * (bar.w - ak_d(&k, 24)) / 3, bar.y,
                           (bar.w - ak_d(&k, 24)) / 3, bar.h);
        ar->acts[i] = r;
        dr_icon_draw_in(d, AI[i], dr_rect(r.x, r.y + (r.h - ak_d(&k, 22)) / 2, ak_d(&k, 22), ak_d(&k, 22)),
                        dr_col(th->primary));
        ak_label_clip(d, dr_rect(r.x + ak_d(&k, 28), r.y, r.w - ak_d(&k, 28), r.h), AL[i],
                      AK_SP(DR_TYPE_SCALE_BUTTON), DR_REG, dr_col(th->text_primary), DR_ALIGN_LEFT, 0);
    }
    if (ar->toast_t > 0) {
        dr_snackbar(d, area, ar->toast, dr_clampf(ar->toast_t / 2.4f, 0, 1), th);
        ar->toast_t -= 1 / 60.f;
    }
}

static int ar_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Arch *ar = a->ud;
    if (e->type == DR_EV_DOWN) { dr_scroller_drag_start(&ar->sc, now); return 1; }
    if (e->type == DR_EV_MOVE) { dr_scroller_drag_to(&ar->sc, e->dy, now); return 1; }
    if (e->type == DR_EV_UP || e->type == DR_EV_CANCEL) { dr_scroller_fling(&ar->sc, e->vy); return 1; }
    if (e->type != DR_EV_TAP) return 0;
    int x = (int)e->x, y = (int)e->y;
    int t = ak_chips_hit(NULL, ar->tabs, AR_TABS, 3, x, y);
    if (t >= 0) { ar->tab = t; ar->sc.offset = 0; return 1; }
    for (int i = 0; i < 3; i++) {
        if (!dr_rect_contains(ar->acts[i], x, y)) continue;
        if (i == 0) { ar_scan(ar); ar_listing(ar); snprintf(ar->toast, sizeof ar->toast, "%s", ar->status); }
        else if (i == 1) {
            if (ar->sel < 0) { snprintf(ar->toast, sizeof ar->toast, "choisir une archive dans Contenu"); ar->tab = 0; }
            else {
                char p[700];
                snprintf(p, sizeof p, "%s/%s", ar->dir, ar->name[ar->sel]);
                size_t l = strlen(p);
                dr_proc_stop(&ar->run);
                if (l > 4 && (!strcmp(p + l - 4, ".zip") || !strcmp(p + l - 4, ".jar")))
                    dr_proc_start(&ar->run, "unzip", "-o", p, "-d", ar->dest, NULL);
                else dr_proc_start(&ar->run, "tar", "-xf", p, "-C", ar->dest, NULL);
                snprintf(ar->toast, sizeof ar->toast, "extraction vers %s", ar->dest);
                ar->tab = 1;
            }
        } else {
            /* zip -r /tmp/droid-archive.zip <elements>  (4 max ici, assez pour
               une cle USB ; le shell complet reste `tar -czf` en terminal)   */
            char p0[700] = "", p1[700] = "", p2[700] = "", p3[700] = "";
            int n = 0;
            for (int j = 0; j < ar->n && n < 4; j++) {
                if (!ar->pick[j]) continue;
                char *dst = n == 0 ? p0 : n == 1 ? p1 : n == 2 ? p2 : p3;
                snprintf(dst, 700, "%s/%s", ar->dir, ar->name[j]);
                n++;
            }
            if (!n) { snprintf(ar->toast, sizeof ar->toast, "rien de coche"); return 1; }
            dr_proc_stop(&ar->run);
            dr_proc_start(&ar->run, "zip", "-r", "/tmp/droid-archive.zip",
                          n > 0 ? p0 : NULL, n > 1 ? p1 : NULL, n > 2 ? p2 : NULL, n > 3 ? p3 : NULL, NULL);
            snprintf(ar->toast, sizeof ar->toast, "zip -r /tmp/droid-archive.zip (%d element(s))", n);
            ar->tab = 1;
        }
        ar->toast_t = 2.4f;
        return 1;
    }
    for (int i = 0; i < ar->nrow && i < ar->n; i++) {
        if (!dr_rect_contains(ar->rows[i], x, y)) continue;
        if (ar->tab == 2) { ar->pick[i] ^= 1; return 1; }
        if (ar->tab == 1) { snprintf(ar->dest, sizeof ar->dest, "/tmp/droid-extract-%s", ar->name[i]); return 1; }
        ar->sel = i;
        ar_listing(ar);
        return 1;
    }
    (void)area;
    return 0;
}

static void ar_tick(DrAppInst *a, float now) {
    Arch *ar = a->ud;
    dr_scroller_update(&ar->sc, now);
    dr_proc_pump(&ar->list);
    dr_proc_pump(&ar->run);
}

static int ar_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Arch *ar = calloc(1, sizeof *ar);
    a->ud = ar;
    snprintf(ar->dir, sizeof ar->dir, "%s", e2("DROID_FILES_ROOT", "."));
    snprintf(ar->dest, sizeof ar->dest, "/tmp/droid-extract");
    ar->sel = -1;
    dr_scroller_init(&ar->sc, 0, 0);
    ar_scan(ar);
    if (ar->n) { ar->sel = 0; ar_listing(ar); }
    return 0;
}
static void ar_destroy(DrAppInst *a) {
    Arch *ar = a->ud;
    if (!ar) return;
    dr_proc_stop(&ar->list);
    dr_proc_stop(&ar->run);
    free(ar);
    a->ud = NULL;
}

/* =====================================================================
 * 2. Telechargements (yt-dlp)
 * ===================================================================== */
#define DL_MAX 12
typedef struct {
    char  file[512];
    char  q[DL_MAX][180];
    int   n, sel, tab;
    int   state[DL_MAX];          /* 0 en attente 1 en cours 2 fini 3 echec   */
    int   fmt;                      /* 0 meilleur 1 video 720 2 son seul       */
    char  toast[96]; float toast_t;
    DrProc run;
    DrScroller sc;
    DrRect  rows[DL_MAX], acts[3], tabs;
    int     nrow;
    int     busy;
} Dl;

static const char *DL_TABS[3] = { "File", "Format", "Sortie" };
static const char *DL_FMT[3][2] = {
    { "meilleure qualite", "-f bestvideo+bestaudio" },
    { "video 720p", "-f bv*[height<=720]+ba" },
    { "son seul (mp3)", "-x --audio-format mp3" },
};

static void dl_load(Dl *dl) {
    FILE *f = fopen(dl->file, "r");
    dl->n = 0;
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f) && dl->n < DL_MAX) {
        size_t l = strlen(line);
        while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
        if (!l || line[0] == '#') continue;
        snprintf(dl->q[dl->n], sizeof dl->q[0], "%s", line);
        dl->state[dl->n] = 0;
        dl->n++;
    }
    fclose(f);
}

static void dl_save(Dl *dl) {
    FILE *f = fopen(dl->file, "w");
    if (!f) { snprintf(dl->toast, sizeof dl->toast, "file non enregistree (%s)", dl->file); dl->toast_t = 2.4f; return; }
    for (int i = 0; i < dl->n; i++) fprintf(f, "%s\n", dl->q[i]);
    fclose(f);
}

static void dl_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Dl *dl = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    dr_surface_fill(d, area, dr_col(th->background));
    char t[200];
    snprintf(t, sizeof t, "Telechargements  -  %d en file", dl->n);
    ak_appbar(&k, t, "download", 0, NULL);
    dl->tabs = dr_rect(area.x + ak_d(&k, 12), area.y + ak_d(&k, 60), area.w - ak_d(&k, 24), ak_d(&k, 36));
    ak_chips(&k, dl->tabs, DL_TABS, 3, dl->tab);
    DrRect body = dr_rect(area.x, dl->tabs.y + dl->tabs.h + ak_d(&k, 4), area.w,
                          area.y + area.h - (dl->tabs.y + dl->tabs.h + ak_d(&k, 4)) - ak_d(&k, 48));
    dr_surface_push_clip(d, body);
    int lh = ak_d(&k, 56), yy = body.y - (int)dl->sc.offset, content = 0;
    dl->nrow = 0;
    if (dl->tab == 0) {
        content = (dl->n ? dl->n : 1) * lh + ak_d(&k, 60);
        for (int i = 0; i < dl->n; i++) {
            DrRect r = dr_rect(body.x, yy, body.w, lh);
            dl->rows[dl->nrow++] = r;
            static const char *S[4] = { "en attente", "en cours", "termine", "echec" };
            char sub[220];
            snprintf(sub, sizeof sub, "%s", dl->q[i]);
            dr_list_row(d, r, dl->state[i] == 2 ? "done" : dl->state[i] == 3 ? "error" :
                        dl->state[i] == 1 ? "download" : "timer", sub, S[dl->state[i]], NULL, 0, NULL,
                        th, dl->sel == i);
            if (dl->state[i] == 1) dr_blend(d, r, dr_col_alpha(dr_col(th->primary), 24));
            yy += lh;
        }
        if (!dl->n) {
            snprintf(t, sizeof t, "file vide : remplir %s", dl->file);
            dr_text_center(d, dr_rect(body.x, yy, body.w, ak_d(&k, 44)), t, AK_SP(DR_TYPE_SCALE_BODY2), DR_REG,
                           dr_col(th->text_hint), 0);
            yy += ak_d(&k, 44);
        }
        snprintf(t, sizeof t, "sortie : /sdcard/Download  -  %s", DL_FMT[dl->fmt][1]);
        dr_text_center(d, dr_rect(body.x, yy + ak_d(&k, 8), body.w, ak_d(&k, 24)), t, AK_SP(DR_TYPE_SCALE_CAPTION),
                       DR_REG, dr_col(th->text_hint), 0);
    } else if (dl->tab == 1) {
        content = 3 * lh + ak_d(&k, 40);
        for (int i = 0; i < 3; i++) {
            DrRect r = dr_rect(body.x, yy, body.w, lh);
            dl->rows[dl->nrow++] = r;
            dr_list_row(d, r, i == dl->fmt ? "radio_button_checked" : "radio_button_unchecked", DL_FMT[i][0],
                        DL_FMT[i][1], NULL, 0, NULL, th, 0);
            yy += lh;
        }
    } else {
        const char *log = dl->run.log[0] ? dl->run.log
                        : dl->run.missing ? "yt-dlp absent de l'image (voir configs/buildroot)"
                        : "(rien lance)";
        content = (int)(strlen(log) / 30 + 3) * ak_d(&k, 18);
        dr_text_draw_clipped(d, dr_rect(body.x + ak_d(&k, 14), yy, body.w - ak_d(&k, 28), body.h), log,
                             AK_SP(12), DR_REG, dr_col(th->text_secondary), DR_ALIGN_LEFT, 1.5f, 300, true);
    }
    dr_scroller_set_bounds(&dl->sc, 0, content > body.h ? content - body.h : 0);
    dr_scrollbars(d, body, &dl->sc, now);
    dr_surface_pop_clip(d);
    DrRect bar = dr_rect(area.x, area.y + area.h - ak_d(&k, 48), area.w, ak_d(&k, 48));
    dr_fill(d, bar, dr_col(th->surface));
    static const char *DI[3] = { "add", "play_arrow", "delete" };
    static const char *DL_3[3] = { "Ajouter un lien", "Lancer le suivant", "Vider la file" };
    for (int i = 0; i < 3; i++) {
        DrRect r = dr_rect(bar.x + ak_d(&k, 12) + i * (bar.w - ak_d(&k, 24)) / 3, bar.y,
                           (bar.w - ak_d(&k, 24)) / 3, bar.h);
        dl->acts[i] = r;
        dr_icon_draw_in(d, DI[i], dr_rect(r.x, r.y + (r.h - ak_d(&k, 22)) / 2, ak_d(&k, 22), ak_d(&k, 22)),
                        dr_col(th->primary));
        ak_label_clip(d, dr_rect(r.x + ak_d(&k, 28), r.y, r.w - ak_d(&k, 28), r.h), DL_3[i],
                      AK_SP(DR_TYPE_SCALE_BUTTON), DR_REG, dr_col(th->text_primary), DR_ALIGN_LEFT, 0);
    }
    if (dl->toast_t > 0) {
        dr_snackbar(d, area, dl->toast, dr_clampf(dl->toast_t / 2.4f, 0, 1), th);
        dl->toast_t -= 1 / 60.f;
    }
}

static int dl_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Dl *dl = a->ud;
    if (e->type == DR_EV_DOWN) { dr_scroller_drag_start(&dl->sc, now); return 1; }
    if (e->type == DR_EV_MOVE) { dr_scroller_drag_to(&dl->sc, e->dy, now); return 1; }
    if (e->type == DR_EV_UP || e->type == DR_EV_CANCEL) { dr_scroller_fling(&dl->sc, e->vy); return 1; }
    if (e->type != DR_EV_TAP) return 0;
    int x = (int)e->x, y = (int)e->y;
    int t = ak_chips_hit(NULL, dl->tabs, DL_TABS, 3, x, y);
    if (t >= 0) { dl->tab = t; dl->sc.offset = 0; return 1; }
    if (dl->tab == 1) {
        for (int i = 0; i < 3; i++)
            if (dr_rect_contains(dl->rows[i], x, y)) { dl->fmt = i; return 1; }
        return 0;
    }
    for (int i = 0; i < 3; i++) {
        if (!dr_rect_contains(dl->acts[i], x, y)) continue;
        if (i == 0) {
            static const char *SAMPLE[3] = {
                "https://media.w3.org/2010/05/sintel/trailer.mp4",
                "https://download.blender.org/peach/bigbuckbunny_movies/BigBuckBunny_320x180.mp4",
                "https://filesamples.com/samples/document/pdf/sample1.pdf",
            };
            if (dl->n < DL_MAX) {
                snprintf(dl->q[dl->n], sizeof dl->q[0], "%s", SAMPLE[dl->n % 3]);
                dl->state[dl->n] = 0;
                dl->n++;
                dl_save(dl);
                snprintf(dl->toast, sizeof dl->toast, "ajoute a %s", dl->file);
            } else snprintf(dl->toast, sizeof dl->toast, "file pleine (%d)", DL_MAX);
            dl->toast_t = 2.4f;
        } else if (i == 1) {
            int at = -1;
            for (int j = 0; j < dl->n; j++) if (dl->state[j] == 0) { at = j; break; }
            if (at < 0) snprintf(dl->toast, sizeof dl->toast, "rien a telecharger");
            else {
                dl->sel = at;
                dl->state[at] = 1;
                dl->busy = 1;
                dr_proc_stop(&dl->run);
                dr_proc_start(&dl->run, "yt-dlp", "--newline", "--no-playlist",
                              "-o", "/sdcard/Download/%(title)s.%(ext)s", dl->q[at], NULL);
                if (dl->run.missing) { dl->state[at] = 3; dl->busy = 0; snprintf(dl->toast, sizeof dl->toast, "yt-dlp absent"); }
                else snprintf(dl->toast, sizeof dl->toast, "yt-dlp lance");
                dl->tab = 2;
            }
            dl->toast_t = 2.4f;
        } else {
            dl->n = 0;
            dl_save(dl);
            snprintf(dl->toast, sizeof dl->toast, "file videe");
            dl->toast_t = 2.4f;
        }
        return 1;
    }
    for (int i = 0; i < dl->nrow; i++)
        if (dr_rect_contains(dl->rows[i], x, y)) { dl->sel = i; return 1; }
    (void)area;
    return 0;
}

static void dl_tick(DrAppInst *a, float now) {
    Dl *dl = a->ud;
    dr_scroller_update(&dl->sc, now);
    if (!dl->busy) return;
    dr_proc_pump(&dl->run);
    if (dl->run.done) {
        dl->busy = 0;
        if (dl->sel >= 0 && dl->sel < dl->n) dl->state[dl->sel] = dl->run.exitcode == 0 ? 2 : 3;
        snprintf(dl->toast, sizeof dl->toast, dl->run.exitcode == 0 ? "telechargement termine" : "echec (code %d)",
                 dl->run.exitcode);
        dl->toast_t = 2.4f;
    }
}

static int dl_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Dl *dl = calloc(1, sizeof *dl);
    a->ud = dl;
    const char *st = e2("DROID_STATE_DIR", "/run/droid");
    snprintf(dl->file, sizeof dl->file, "%s/droid-dl.txt", st);
    dl->sel = -1;
    dr_scroller_init(&dl->sc, 0, 0);
    dl_load(dl);
    return 0;
}
static void dl_destroy(DrAppInst *a) {
    Dl *dl = a->ud;
    if (!dl) return;
    dr_proc_stop(&dl->run);
    free(dl);
    a->ud = NULL;
}

const DrAppDef droid_archive_appdef = {
    .id = "com.droid.archive", .label = "Archives", .icon = "folder_zip", .bg = 0x121212,
    .create = ar_create, .destroy = ar_destroy, .draw = ar_draw, .event = ar_event, .tick = ar_tick,
};
const DrAppDef droid_dl_appdef = {
    .id = "com.droid.dl", .label = "Téléchargements", .icon = "arrow_downward", .bg = 0x101317,
    .create = dl_create, .destroy = dl_destroy, .draw = dl_draw, .event = dl_event, .tick = dl_tick,
};
