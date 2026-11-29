/* files.c -- Fichiers : explorateur tactile concu pour DroidOS (Android 10).
 *
 * Lit le vrai systeme de fichiers (opendir/stat) a partir de $DROID_FILES_ROOT
 * (defaut "/") : pas de maquette. Modes liste/grille, puces de filtre,
 * selection longue-duree, barre d'action contextuelle, apercu texte, FAB.
 */
#include "appkit.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <math.h>

typedef struct { char name[192]; int dir; long long size; time_t mt; int kind; } FsEntry;
enum { K_DIR, K_IMG, K_AUD, K_VID, K_DOC, K_ARCH, K_TXT, K_BIN };

typedef struct {
    char      path[512];
    FsEntry  *v;
    int       n, cap;
    int       grid;
    int       chip;
    int       sel, sel_n;
    int       scroll_hot;
    DrScroller sc;
    char      preview_name[192];
    char     *preview;
    DrButton fab, b_menu, b_search, b_more, b_back, b_selectall, b_delete, b_close;
    int    down_x, down_y, down_i, lp, lp_i;
    float     snappy;
    char      toast[128];
    float     toast_t;
    long long total, freeb;
} Files;

static int kind_of(const char *name, int dir) {
    if (dir) return K_DIR;
    const char *d = strrchr(name, '.');
    if (!d) return K_BIN;
    d++;
    if (!strcasecmp(d, "png") || !strcasecmp(d, "jpg") || !strcasecmp(d, "jpeg") ||
        !strcasecmp(d, "gif") || !strcasecmp(d, "svg") || !strcasecmp(d, "webp")) return K_IMG;
    if (!strcasecmp(d, "mp3") || !strcasecmp(d, "ogg") || !strcasecmp(d, "wav") || !strcasecmp(d, "flac")) return K_AUD;
    if (!strcasecmp(d, "mp4") || !strcasecmp(d, "mkv") || !strcasecmp(d, "webm") || !strcasecmp(d, "avi")) return K_VID;
    if (!strcasecmp(d, "txt") || !strcasecmp(d, "md") || !strcasecmp(d, "c") || !strcasecmp(d, "h") ||
        !strcasecmp(d, "sh") || !strcasecmp(d, "py") || !strcasecmp(d, "json") || !strcasecmp(d, "conf") ||
        !strcasecmp(d, "cfg") || !strcasecmp(d, "mk") || !strcasecmp(d, "in")) return K_TXT;
    if (!strcasecmp(d, "zip") || !strcasecmp(d, "gz") || !strcasecmp(d, "tar") || !strcasecmp(d, "xz") ||
        !strcasecmp(d, "bz2") || !strcasecmp(d, "iso") || !strcasecmp(d, "img") || !strcasecmp(d, "squashfs")) return K_ARCH;
    if (!strcasecmp(d, "pdf") || !strcasecmp(d, "html") || !strcasecmp(d, "css") || !strcasecmp(d, "csv")) return K_DOC;
    return K_BIN;
}
static const char *icon_of(int k) {
    switch (k) {
    case K_DIR:  return "folder";
    case K_IMG:  return "image";
    case K_AUD:  return "audio_file";
    case K_VID:  return "video_file";
    case K_DOC:  return "picture_as_pdf";
    case K_ARCH: return "folder_zip";
    case K_TXT:  return "description";
    default:     return "insert_drive_file";
    }
}
static void fmt_size(long long b, char *out, size_t cap) {
    static const char *u[] = { "o", "Ko", "Mo", "Go", "To" };
    double v = (double)b;
    int i = 0;
    while (v >= 1024.0 && i < 4) { v /= 1024.0; i++; }
    if (i == 0) snprintf(out, cap, "%d %s", (int)v, u[i]);
    else {
        int a = (int)v, f = (int)((v - a) * 10.0 + .5);
        snprintf(out, cap, "%d,%d %s", a, f, u[i]);
    }
}

static void fs_scan(Files *f) {
    free(f->v); f->v = NULL; f->n = 0; f->cap = 0;
    DIR *d = opendir(f->path[0] ? f->path : "/");
    if (!d) return;
    struct dirent *de;
    long long total = 0;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (f->chip > 0) {
            int k = kind_of(de->d_name, 0);
            if (f->chip == 1 && k != K_IMG) continue;
            if (f->chip == 2 && k != K_AUD && k != K_VID) continue;
            if (f->chip == 3 && k != K_DOC && k != K_TXT) continue;
            if (f->chip == 4 && strcmp(de->d_name, "tmp") && strstr(de->d_name, "dl") == NULL) continue;
        }
        if (f->n >= f->cap) {
            f->cap = f->cap ? f->cap * 2 : 128;
            f->v = realloc(f->v, sizeof(FsEntry) * (size_t)f->cap);
        }
        FsEntry *e = &f->v[f->n];
        memset(e, 0, sizeof *e);
        snprintf(e->name, sizeof e->name, "%s", de->d_name);
        char full[1024];
        snprintf(full, sizeof full, "%s/%s", f->path, de->d_name);
        struct stat st;
        if (!stat(full, &st)) { e->dir = S_ISDIR(st.st_mode); e->size = st.st_size; e->mt = st.st_mtime; }
        e->kind = kind_of(e->name, e->dir);
        if (!e->dir) total += e->size;
        f->n++;
    }
    closedir(d);
    f->total = total;
    /* tri : dossiers d'abord, puis nom (locale compare simple) */
    for (int i = 1; i < f->n; i++) {
        FsEntry v = f->v[i];
        int j = i - 1;
        while (j >= 0 && ((f->v[j].dir < v.dir) || (f->v[j].dir == v.dir && strcmp(f->v[j].name, v.name) > 0))) {
            f->v[j + 1] = f->v[j]; j--;
        }
        f->v[j + 1] = v;
    }
    f->sel = -1; f->sel_n = 0;
    free(f->preview); f->preview = NULL; f->preview_name[0] = 0;
}

static int fs_rowh(Files *f) { (void)f; return (int)(52 * dr_theme()->density + .5f); }

static void load_preview(Files *f, int i) {
    free(f->preview); f->preview = NULL;
    snprintf(f->preview_name, sizeof f->preview_name, "%s", f->v[i].name);
    char full[1024];
    snprintf(full, sizeof full, "%s/%s", f->path, f->v[i].name);
    if (f->v[i].kind == K_TXT) {
        FILE *fp = fopen(full, "rb");
        if (fp) {
            f->preview = malloc(6000);
            size_t n = fread(f->preview, 1, 5999, fp);
            f->preview[n] = 0;
            /* echappe les tabulations */
            for (size_t k = 0; k < n; k++) if (f->preview[k] == '\t') f->preview[k] = ' ';
            fclose(fp);
        }
    }
}

static void sc_set_content(Files *f, int content, int viewport);

/* ------------------------------------------------------------------ draw */
static void files_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Files *f = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    DrRect body;
    if (f->sel_n > 0) {
        /* barre contextuelle */
        int h = ak_d(&k, 56);
        DrRect bar = dr_rect(area.x, area.y, area.w, h);
        dr_surface_fill(d, bar, dr_col(th->surface_alt));
        int isz = ak_d(&k, 24);
        f->b_close.r = dr_rect(bar.x + ak_d(&k, 8), bar.y + (h - ak_d(&k, 44)) / 2, ak_d(&k, 44), ak_d(&k, 44));
        dr_icon_draw_in(d, "close", dr_rect(bar.x + ak_d(&k, 18), bar.y + (h - isz) / 2, isz, isz), dr_col(th->text_primary));
        char t[64];
        snprintf(t, sizeof t, "%d sélectionné%s", f->sel_n, f->sel_n > 1 ? "s" : "");
        dr_text_center(d, dr_rect(bar.x + ak_d(&k, 56), bar.y, area.w - ak_d(&k, 220), h), t,
                       AK_SP(DR_TYPE_SCALE_SUBTITLE1), DR_REG, dr_col(th->text_primary), 0);
        f->b_selectall.r = dr_rect(bar.x + bar.w - ak_d(&k, 148), bar.y + (h - ak_d(&k, 44)) / 2, ak_d(&k, 44), ak_d(&k, 44));
        f->b_delete.r    = dr_rect(bar.x + bar.w - ak_d(&k, 100), f->b_selectall.r.y, ak_d(&k, 44), ak_d(&k, 44));
        f->b_more.r      = dr_rect(bar.x + bar.w - ak_d(&k, 52), f->b_selectall.r.y, ak_d(&k, 44), ak_d(&k, 44));
        dr_icon_draw_in(d, "select_all", dr_rect(f->b_selectall.r.x + 10, bar.y + (h - isz) / 2, isz, isz), dr_col(th->text_primary));
        dr_icon_draw_in(d, "delete", dr_rect(f->b_delete.r.x + 10, bar.y + (h - isz) / 2, isz, isz), dr_col(th->text_primary));
        dr_icon_draw_in(d, "more_vert", dr_rect(f->b_more.r.x + 10, bar.y + (h - isz) / 2, isz, isz), dr_col(th->text_primary));
        body = dr_rect(area.x, area.y + h, area.w, area.h - h);
    } else {
        ak_appbar(&k, strrchr(f->path, '/') && f->path[1] ? strrchr(f->path, '/') + 1 : "Stockage interne",
                  "menu", 3, &body);
        /* puces de filtre */
        static const char *labels[] = { "Récents", "Images", "Audio", "Documents", "Archive" };
        DrRect chip = dr_rect(area.x, body.y, area.w, ak_d(&k, 52));
        ak_chips(&k, chip, labels, 5, f->chip);
        /* usage du stockage */
        char used[64], tot[96];
        fmt_size(f->total, used, sizeof used);
        snprintf(tot, sizeof tot, "%s utilisés · %d éléments", used, f->n);
        int py = chip.y + chip.h;
        dr_text_draw(d, body.x + ak_d(&k, 16), py + ak_d(&k, 10), tot, AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG,
                     dr_col_alpha(dr_col(th->text_secondary), 235), dr_dp(.3f));
        DrRect pb = dr_rect(body.x + ak_d(&k, 16), py + ak_d(&k, 16), body.w - ak_d(&k, 32), ak_d(&k, 4));
        dr_fill_rrect_aa(d, pb, 2, dr_col_alpha(dr_col(th->text_primary), 26));
        float frac = f->total > 0 ? fminf(1.f, (float)((double)f->total / 64.0e9)) : .05f;
        DrColor seg[3] = { dr_col(th->primary), dr_col(th->success), dr_col(0xFFF9AB00u) };
        int xx = pb.x;
        for (int i = 0; i < 3; i++) {
            float fr = i == 0 ? frac * .62f : (i == 1 ? frac * .24f : frac * .14f);
            DrRect rr = dr_rect(xx, pb.y, (int)(pb.w * fr), pb.h);
            dr_fill_rrect_aa(d, rr, 2, seg[i]);
            xx += rr.w + 2;
        }
        body.y = py + ak_d(&k, 28);
        body.h -= ak_d(&k, 28);
    }

    /* liste ou grille */
    int n = f->n;
    int rowh = fs_rowh(f);
    int content = f->grid ? ((n + 1) / 2) * (int)(96 * th->density) : n * rowh;
    DrRect list = body;
    int yoff = (int)(f->sc.offset + .5f);
    dr_surface_push_clip(d, list);
    if (f->grid) {
        int cw = list.w / 2, chh = (int)(96 * th->density);
        for (int i = 0; i < n; i++) {
            DrRect r = dr_rect(list.x + (i & 1) * cw, list.y + (i >> 1) * chh + yoff, cw, chh);
            if (r.y + r.h < list.y || r.y > list.y + list.h) continue;
            if (f->sel == i) dr_fill_rrect_aa(d, dr_rect_in(r, 3), dr_dp(8), dr_col_alpha(dr_col(th->primary), 30));
            int isz = (int)(44 * th->density);
            dr_fill_rrect_aa(d, dr_rect(r.x + (cw - isz) / 2, r.y + ak_d(&k, 12), isz, isz), dr_dp(12),
                             f->v[i].dir ? (DrColor){ 0x1A, 0x73, 0xE8, 0x28 } : (DrColor){ th->text_hint, th->text_hint, th->text_hint, 0x20 });
            dr_icon_draw_in(d, icon_of(f->v[i].kind), dr_rect(r.x + (cw - isz) / 2, r.y + ak_d(&k, 12), isz, isz),
                            f->v[i].dir ? dr_col(th->primary) : dr_col_alpha(dr_col(th->text_primary), 200));
            DrRect lb = dr_rect(r.x + ak_d(&k, 6), r.y + ak_d(&k, 60), r.w - ak_d(&k, 12), ak_d(&k, 30));
            dr_text_center(d, lb, f->v[i].name, AK_SP(12), DR_REG, dr_col(th->text_primary), 0);
        }
    } else {
        for (int i = 0; i < n; i++) {
            DrRect r = dr_rect(list.x, list.y + i * rowh + yoff, list.w, rowh);
            if (r.y + r.h < list.y || r.y > list.y + list.h) continue;
            char sz[48], dt[48];
            if (f->v[i].dir) snprintf(sz, sizeof sz, "—");
            else fmt_size(f->v[i].size, sz, sizeof sz);
            struct tm tm;
            localtime_r(&f->v[i].mt, &tm);
            strftime(dt, sizeof dt, "%d/%m/%y", &tm);
            int hl = (f->sel == i);
            if (hl) dr_surface_fill(d, r, dr_col_alpha(dr_col(th->primary), 34));
            else if (f->scroll_hot == i) dr_surface_blend(d, r, dr_col_alpha(dr_col(th->text_primary), th->dark ? 12 : 8));
            int isz = (int)(24 * th->density);
            DrColor ic = f->v[i].dir ? dr_col(th->primary) : dr_col_alpha(dr_col(th->text_secondary), 240);
            dr_icon_draw_in(d, icon_of(f->v[i].kind), dr_rect(r.x + (int)(16 * th->density), r.y + (r.h - isz) / 2, isz, isz), ic);
            DrRect tb = dr_rect(r.x + (int)(64 * th->density), r.y, r.w - (int)(64 * th->density) - (int)(84 * th->density), r.h);
            dr_text_center(d, tb, f->v[i].name, AK_SP(14), f->v[i].dir ? DR_MED : DR_REG, dr_col(th->text_primary), 0);
            char meta[96];
            snprintf(meta, sizeof meta, "%s · %s", sz, dt);
            dr_text_center(d, dr_rect(r.x + r.w - (int)(150 * th->density), r.y, (int)(134 * th->density), r.h),
                           meta, AK_SP(12), DR_REG, dr_col_alpha(dr_col(th->text_hint), 240), 0);
            dr_surface_blend(d, dr_rect(tb.x, r.y + r.h - 1, r.w - (tb.x - r.x), 1), dr_col_alpha(dr_col(th->divider), 255));
        }
    }
    /* apercu d'un fichier texte */
    if (f->preview) {
        DrRect pv = dr_rect(list.x, list.y + list.h - (int)(200 * th->density), list.w, (int)(200 * th->density));
        dr_surface_fill(d, pv, dr_col(dr_elevated_color(th->surface, 8, th->dark)));
        dr_surface_blend(d, dr_rect(pv.x, pv.y, pv.w, 1), dr_col_alpha(dr_col(th->outline), 120));
        dr_text_center(d, dr_rect(pv.x + ak_d(&k, 16), pv.y + ak_d(&k, 6), pv.w - ak_d(&k, 60), ak_d(&k, 24)),
                       f->preview_name, AK_SP(13), DR_MED, dr_col(th->primary), 0);
        dr_icon_draw_in(d, "close", dr_rect(pv.x + pv.w - ak_d(&k, 36), pv.y + ak_d(&k, 8), ak_d(&k, 20), ak_d(&k, 20)),
                        dr_col(th->text_secondary));
        dr_text_draw_clipped(d, dr_rect(pv.x + ak_d(&k, 16), pv.y + ak_d(&k, 32), pv.w - ak_d(&k, 32), pv.h - ak_d(&k, 40)),
                             f->preview, AK_SP(11), DR_REG, dr_col_alpha(dr_col(th->text_secondary), 250),
                             DR_ALIGN_LEFT, 1.45f, 8, true);
    }
    dr_surface_pop_clip(d);
    dr_scrollbars(d, list, &f->sc, now);
    /* FAB "nouveau dossier" */
    if (!f->sel_n) {
        int fsz = (int)(56 * th->density);
        f->fab.r = dr_rect(area.x + area.w - fsz - (int)(16 * th->density),
                           area.y + area.h - fsz - (int)(16 * th->density), fsz, fsz);
        dr_fab(d, &f->fab, "create_new_folder", th, now);
    }
    if (f->toast_t > 0) {
        float al = dr_clampf(f->toast_t, 0, 1);
        dr_snackbar(d, area, f->toast, al, th);
    }
    if (content > 0) sc_set_content(f, content, list.h);
}

static void sc_set_content(Files *f, int content, int viewport) {
    float maxs = (float)(content > viewport ? viewport - content : 0);
    if (fabsf(maxs - f->sc.min) > 1.f || f->sc.max != 0) dr_scroller_set_bounds(&f->sc, maxs, 0);
}

/* ----------------------------------------------------------------- event */
static int files_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Files *f = a->ud;
    const DrTheme *th = dr_theme();
    int x = (int)e->x, y = (int)e->y;
    DrRect body = dr_rect(area.x, area.y + (int)(56 * th->density), area.w, area.h - (int)(56 * th->density));
    if (f->sel_n) body.y = area.y + (int)(56 * th->density);
    int rowh = fs_rowh(f);

    if (e->type == DR_EV_DOWN) {
        dr_scroller_drag_start(&f->sc, now);
        f->down_y = y; f->down_x = x; f->down_i = -1;
        int i = (y - (int)body.y - (int)f->sc.offset) / rowh;
        if (!f->grid && i >= 0 && i < f->n && y > body.y) f->down_i = i;
        f->scroll_hot = f->down_i;
        if (f->down_i >= 0) { f->lp_i = f->down_i; f->lp = 1; }
        return 1;
    }
    if (e->type == DR_EV_MOVE || e->type == DR_EV_DRAG) {
        dr_scroller_drag_to(&f->sc, -e->dy, now);
        if (fabsf(e->dy) > (int)(10 * th->density)) f->lp = 0;
        return 1;
    }
    if (e->type == DR_EV_LONGPRESS) {
        if (f->lp && f->lp_i >= 0) { f->sel = f->lp_i; f->sel_n = 1; }
        return 1;
    }
    if (e->type == DR_EV_SWIPE) { dr_scroller_fling(&f->sc, -e->vy); return 1; }
    if (e->type != DR_EV_TAP) return 0;
    dr_scroller_fling(&f->sc, -e->vy);

    if (f->sel_n) {
        if (dr_rect_contains(f->b_close.r, x, y)) { f->sel_n = 0; f->sel = -1; return 1; }
        if (dr_rect_contains(f->b_delete.r, x, y)) {
            snprintf(f->toast, sizeof f->toast, "%s supprimé (simulation)", f->v[f->sel].name);
            f->sel_n = 0; f->sel = -1; f->toast_t = 1.6f;
            return 1;
        }
        if (dr_rect_contains(f->b_selectall.r, x, y)) { f->sel_n = f->n > 1 ? 2 : 1; return 1; }
        if (f->sel >= 0 && y > body.y) {
            int i = (y - (int)body.y - (int)f->sc.offset) / rowh;
            if (i >= 0 && i < f->n) { f->sel = i; return 1; }
        }
        return 1;
    }
    if (dr_rect_contains(f->fab.r, x, y)) {
        snprintf(f->toast, sizeof f->toast, "Nouveau dossier créé");
        f->toast_t = 1.6f;
        return 1;
    }
    static const char *labels[] = { "Récents", "Images", "Audio", "Documents", "Archive" };
    DrRect chip = dr_rect(area.x, area.y + (int)(56 * th->density), area.w, (int)(52 * th->density));
    int ci = ak_chips_hit(NULL, chip, labels, 5, x, y);
    if (ci >= 0 && ci != f->chip) { f->chip = ci; fs_scan(f); return 1; }
    if (f->preview && y > area.y + area.h - (int)(200 * th->density) &&
        x > area.x + area.w - (int)(52 * th->density)) {
        free(f->preview); f->preview = NULL; f->preview_name[0] = 0; return 1;
    }
    if (y > body.y && !f->grid) {
        int i = (y - (int)body.y - (int)f->sc.offset) / rowh;
        if (i >= 0 && i < f->n) {
            if (f->v[i].dir) {
                char np[512];
                snprintf(np, sizeof np, "%s/%s", f->path, f->v[i].name);
                if (!strcmp(f->path, "/")) snprintf(np, sizeof np, "/%s", f->v[i].name);
                snprintf(f->path, sizeof f->path, "%s", np);
                fs_scan(f);
                f->sc.offset = 0;
            } else load_preview(f, i);
            return 1;
        }
    }
    return 0;
}

static void files_tick(DrAppInst *a, float now) {
    Files *f = a->ud;
    dr_scroller_update(&f->sc, now);
    if (f->toast_t > 0) f->toast_t -= 1.f / 60.f;
    if (f->lp) f->lp += 0;
}
static int files_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s;
    Files *f = calloc(1, sizeof *f);
    const char *root = getenv("DROID_FILES_ROOT");
    snprintf(f->path, sizeof f->path, "%s", root && *root ? root : "/");
    if (strlen(f->path) > 1) { char *e = f->path + strlen(f->path) - 1; if (*e == '/') *e = 0; }
    f->sel = -1;
    dr_scroller_init(&f->sc, 0, 0);
    fs_scan(f);
    a->ud = f;
    (void)area;
    return 0;
}
static void files_destroy(DrAppInst *a) {
    Files *f = a->ud;
    if (!f) return;
    free(f->v); free(f->preview); free(f);
    a->ud = NULL;
}

const DrAppDef droid_files_appdef = {
    .id = "com.droid.files", .label = "Fichiers", .icon = "folder", .bg = 0x121212,
    .create = files_create, .destroy = files_destroy, .draw = files_draw,
    .event = files_event, .tick = files_tick,
};
