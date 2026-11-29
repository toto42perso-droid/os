/* drshot -- rend une scene du shell en PNG/PPM et mesure le cout reel du
 * rendu, sans framebuffer ni tactile : c'est l'outil de verification sur poste
 * de developpement (et le backend de l'apercu web preview/).
 *
 *   build/drshot --profile phone-1080 --scene home --out home.png --bench 120
 *   build/drshot --size 720x1280 --density 2 --app com.droid.clock --tap 200,300
 */
#include "shell.h"
#include "dr/fbdev.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include <unistd.h>

typedef struct { const char *name; int w, h; float d; } Profile;
static const Profile PROFILES[] = {
    { "phone-720",  720, 1280, 2.0f },
    { "phone-1080", 1080, 1920, 3.0f },
    { "tablet",     1280,  800, 2.0f },
    { "board-800",   800,  480, 1.0f },
    { "board-1024", 1024,  600, 1.5f },
};
#define MAXEV 64
typedef struct { float x0, y0, x1, y1; int kind; } Step;   /* 0 tap 1 drag 2 longpress 3 scene */

static void usage(void) {
    printf(
"drshot -- rendu hors cible de droid-shell (logiciel, sans GPU)\n"
"  --profile %s\n"
"  --size WxH        ecrase le profil\n"
"  --density D       dp->px (defaut: celui du profil)\n"
"  --light           theme clair\n"
"  --scene S         lock|home|drawer|shade|qs|recents|power\n"
"  --app PKG         ouvre un paquet (ex. com.droid.clock)\n"
"  --tap X,Y         tape au point (replicable, une frame d'intervalle)\n"
"  --drag X0,Y0:X1,Y1\n"
"  --frames N        frames intercalees entre les etapes (defaut 6)\n"
"  --settle N        frames apres la derniere etape (defaut 12)\n"
"  --out F.png       ecrit la derniere frame en PNG\n"
"  --ppm F.ppm       ecrit aussi en PPM (pour pnmdiff/pnmcut)\n"
"  --each            ecrit une image par etape (suffixe -01, -02...)\n"
"  --bench N         mesure N frames de rendu et affiche ms + FPS\n"
"  --list-apps       liste le registre\n"
"  --list-icons N    liste N icones (0 = compte seulement)\n"
"  --exit-info       affiche l'etat des assets et sort (verif d'install)\n",
    "phone-720|phone-1080|tablet|board-800|board-1024");
}
static float ms_now(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.f + ts.tv_nsec / 1e6f;
}
static int parse_pair(const char *s, float *a, float *b) {
    return sscanf(s, "%f,%f", a, b) == 2 ? 0 : -1;
}
static int write_ppm(const char *path, DrSurface *d) {
    int to_stdout = (!strcmp(path, "-"));   /* flux brut pour un pipeline / l'apercu */
    FILE *f = to_stdout ? stdout : fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", d->w, d->h);
    uint8_t *row = malloc((size_t)d->w * 3);
    for (int y = 0; y < d->h; y++) {
        const DrPixel *px = d->px + (size_t)y * d->stride;
        for (int x = 0; x < d->w; x++) {
            DrPixel p = px[x], a = p >> 24;
            row[x * 3 + 0] = a ? (uint8_t)dr_u8((p >> 16 & 255) * 255 / a) : 0;
            row[x * 3 + 1] = a ? (uint8_t)dr_u8((p >> 8 & 255) * 255 / a) : 0;
            row[x * 3 + 2] = a ? (uint8_t)dr_u8((p & 255) * 255 / a) : 0;
        }
        fwrite(row, 3, (size_t)d->w, f);
    }
    free(row);
    if (!to_stdout) fclose(f);
    fflush(stdout);
    return 0;
}
int main(int argc, char **argv) {
    const char *pname = "phone-720", *scene = NULL, *pkg = NULL;
    const char *out = NULL, *ppm = NULL;
    int w = 0, h = 0, dark = 1, frames_between = 6, settle = 12, each = 0;
    int bench = 0, list_apps = 0, list_icons = -1, exit_info = 0;
    float dens = 0;
    Step steps[MAXEV]; int nst = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--profile") && i + 1 < argc) pname = argv[++i];
        else if (!strcmp(a, "--size") && i + 1 < argc) { if (sscanf(argv[++i], "%dx%d", &w, &h) != 2) { usage(); return 2; } }
        else if (!strcmp(a, "--density") && i + 1 < argc) dens = (float)atof(argv[++i]);
        else if (!strcmp(a, "--light")) dark = 0;
        else if (!strcmp(a, "--scene") && i + 1 < argc) scene = argv[++i];
        else if (!strcmp(a, "--app") && i + 1 < argc) pkg = argv[++i];
        else if (!strcmp(a, "--tap") && i + 1 < argc) {
            i++;
            if (nst < MAXEV && !parse_pair(argv[i], &steps[nst].x0, &steps[nst].y0)) steps[nst++].kind = 0;
        }
        else if (!strcmp(a, "--longpress") && i + 1 < argc) {
            i++;
            if (nst < MAXEV && !parse_pair(argv[i], &steps[nst].x0, &steps[nst].y0)) steps[nst++].kind = 2;
        }
        else if (!strcmp(a, "--drag") && i + 1 < argc) {
            float x0, y0, x1, y1;
            i++;
            if (nst < MAXEV && sscanf(argv[i], "%f,%f:%f,%f", &x0, &y0, &x1, &y1) == 4) {
                steps[nst] = (Step){ x0, y0, x1, y1, 1 }; nst++;
            }
        }
        else if (!strcmp(a, "--frames") && i + 1 < argc) frames_between = atoi(argv[++i]);
        else if (!strcmp(a, "--settle") && i + 1 < argc) settle = atoi(argv[++i]);
        else if (!strcmp(a, "--out") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(a, "--ppm") && i + 1 < argc) ppm = argv[++i];
        else if (!strcmp(a, "--each")) each = 1;
        else if (!strcmp(a, "--bench") && i + 1 < argc) bench = atoi(argv[++i]);
        else if (!strcmp(a, "--list-apps")) list_apps = 1;
        else if (!strcmp(a, "--list-icons") && i + 1 < argc) list_icons = atoi(argv[++i]);
        else if (!strcmp(a, "--exit-info")) exit_info = 1;
        else if (!strcmp(a, "--help") || !strcmp(a, "-h")) { usage(); return 0; }
        else { fprintf(stderr, "drshot: option inconnue %s\n", a); usage(); return 2; }
    }
    if (dr_assets_init(NULL) != 0)
        fprintf(stderr, "drshot: assets introuvables — DROID_ASSETS=<depot>/ui-android10/native/assets\n");
    if (exit_info) {
        printf("roboto.drp : %s (%d styles)\n", dr_font_ready() ? "charge" : "ABSENT", DR_NSTYLES);
        printf("icons.dri  : %d icones\n", dr_icons_count());
        printf("registre   : %d apps\n", dr_app_count());
        return dr_font_ready() && dr_icons_count() > 0 ? 0 : 1;
    }
    if (list_apps) {
        for (int i = 0; i < dr_app_count(); i++)
            printf("%2d  %-20s %-14s %-16s %s\n", i, dr_app_pkg(i), dr_app_label(i),
                   dr_app_icon(i), dr_app_cat(i));
        return 0;
    }
    if (list_icons >= 0) {
        printf("%d icones\n", dr_icons_count());
        for (int i = 0; i < (list_icons ? list_icons : 0) && i < dr_icons_count(); i++)
            printf("  %s\n", dr_icons_name(i));
        return 0;
    }
    int known = 0;
    for (unsigned i = 0; i < sizeof PROFILES / sizeof *PROFILES; i++)
        if (!strcmp(pname, PROFILES[i].name)) { known = 1; if (!w) { w = PROFILES[i].w; h = PROFILES[i].h; } if (!dens) dens = PROFILES[i].d; }
    /* un profil inconnu ne doit pas passer pour une taille : c'est la taille
     * par defaut qui repondrait, et la mesure qui en resulte est fausse. */
    if (!known && !w) {          /* --size fournit la taille : rien a connaitre */
        fprintf(stderr, "drshot: profil inconnu '%s' (attendu %s, ou --size WxH --density D)\n",
                pname, "phone-720|phone-1080|tablet|board-800|board-1024");
        return 2;
    }
    if (!w || !h) { w = 720; h = 1280; }
    if (!dens) dens = 2.f;

    DrSurface *d = dr_surface_new(w, h);
    if (!d) { fprintf(stderr, "drshot: %dx%d trop grand\n", w, h); return 1; }
    DrShell *s = dshell_new(w, h, dens, dark);
    if (!s) return 1;
    float now = 1000.f;
    if (pkg) dshell_open_app(s, pkg);
    if (scene) dshell_set_scene(s, scene);

    DrPointer ptr; dr_pointer_init(&ptr);
    char buf[512];
    int shot = 0;
    for (int i = 0; i <= nst; i++) {
        if (i < nst) {
            Step *p = &steps[i];
            if (p->kind == 0 || p->kind == 2) {
                DrEvent ev;
                dr_pointer_feed(&ptr, 1, p->x0, p->y0, now, &ev); dshell_event(s, &ev, now);
                now += p->kind == 2 ? 520.f : 60.f;
                if (p->kind == 2) {
                    /* la machine a etat emet LONGPRESS d'elle-meme au bout de
                     * sa temporisation : on lui donne une frame pour ca.     */
                    dr_pointer_feed(&ptr, 1, p->x0, p->y0, now, &ev); dshell_event(s, &ev, now);
                }
                dr_pointer_feed(&ptr, 0, p->x0, p->y0, now, &ev);
                if (p->kind == 0) ev.type = DR_EV_TAP;      /* tap franc, sans dependre du fling */
                dshell_event(s, &ev, now);
            } else {
                DrEvent ev;
                dr_pointer_feed(&ptr, 1, p->x0, p->y0, now, &ev); dshell_event(s, &ev, now);
                for (int k = 1; k <= 8; k++) {
                    float t = k / 8.f;
                    float x = p->x0 + (p->x1 - p->x0) * t, y = p->y0 + (p->y1 - p->y0) * t;
                    now += 20.f;
                    dr_pointer_feed(&ptr, 1, x, y, now, &ev); dshell_event(s, &ev, now);
                }
                now += 30.f;
                dr_pointer_feed(&ptr, 0, p->x1, p->y1, now, &ev); dshell_event(s, &ev, now);
            }
        }
        int nf = i < nst ? frames_between : settle;
        for (int f = 0; f < nf; f++) { now += 16.667f; dshell_tick(s, now); }
        dshell_render(s, d, now);
        if (each && out && (i < nst || i == 0)) {
            snprintf(buf, sizeof buf, "%s", out);
            char *dot = strstr(buf, ".png");
            if (dot) *dot = 0;
            snprintf(buf + strlen(buf), sizeof buf - strlen(buf), "-%02d.png", ++shot);
            if (dr_png_write(buf, d->w, d->h, d->px, d->stride) == 0) printf("ecrit %s\n", buf);
            else { fprintf(stderr, "drshot: ecriture %s refusee\n", buf); return 1; }
        }
    }
    /* stdout est reserve au flux image (--out - / --ppm -) : aucun bruit dessus */
    if (out && !each) {
        if (dr_png_write(out, d->w, d->h, d->px, d->stride) != 0) {
            fprintf(stderr, "drshot: ecriture %s refusee\n", out);
            return 1;
        }
        if (strcmp(out, "-")) printf("%s  %dx%d\n", out, w, h);
    }
    if (ppm) {
        if (!write_ppm(ppm, d) && strcmp(ppm, "-")) printf("%s  %dx%d\n", ppm, w, h);
    }

    if (bench > 0) {
        float *t = malloc(sizeof *t * (size_t)bench);
        double sum = 0; float worst = 0, best = 1e9f;
        /* 1) frame pleine (recomposition de toutes les couches)              */
        for (int i = 0; i < bench; i++) {
            float a = ms_now();
            now += 16.667f;
            dshell_tick(s, now);
            dshell_render(s, d, now);
            float dt = ms_now() - a;
            t[i] = dt; sum += dt;
            if (dt > worst) worst = dt;
            if (dt < best) best = dt;
        }
        /* 2) frame sans changement : avec le filtre d'inactivite du shell, ce
         * chemin ne doit plus rien composer du tout quand rien ne bouge.      */
        int saved_skip = s->idle_skip;
        int p0 = s->paints;
        s->idle_skip = 1;
        float a = ms_now();
        for (int i = 0; i < bench; i++) { now += 16.667f; dshell_tick(s, now); dshell_render(s, d, now); }
        float idle = (ms_now() - a) / bench;
        int painted = s->paints - p0;
        s->idle_skip = saved_skip;
        printf("bench %s %dx%d d%.1f  %d frames\n", pname, w, h, dens, bench);
        printf("  rendu complet : %.2f ms/frame  (%.1f FPS moy, %.1f min, %.1f max)\n",
               sum / bench, bench * 1000.0 / sum, 1000.f / worst, 1000.f / best);
        printf("  sans changement : %.3f ms/frame  (%.0f FPS)  [peintures %d/%d]\n",
               idle, idle > 0 ? 1000.f / idle : 0.f, painted, bench);
        printf("  memoire surface : %.1f Mo (%d x %d)\n", (double)d->w * d->h * 4 / 1048576.0, d->w, d->h);
        free(t);
    }
    dshell_free(s);
    dr_surface_free(d);
    (void)buf;
    return 0;
}
