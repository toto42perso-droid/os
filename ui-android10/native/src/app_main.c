/* app_main.c -- binaire autonome des applications (mode kiosk / verification).
 *
 * Le paquet `droid-apps` n'installe qu'un seul executable, `droidapps`, et des
 * liens `droidfiles`, `droidsettings`, ... Facon busybox : argv[0] designe
 * l'app a lancer.  Utile pour
 *   - verifier une app sans shell (rendu PNG sur poste de developpement) ;
 *   - demarrer une app seule sur la cible (kiosk, `droidapps --fb`), sans
 *     barre d'etat ni barre de navigation ;
 *   - alimenter l'apercu web, qui rend les apps une par une.
 * Les reglages systeme (theme, tuiles) retombent sur les no-op faibles de
 * src/app.c quand le shell n'est pas la : l'app reste dessinee, elle ne peut
 * juste pas modifier le systeme.
 */
#include "dr/dr.h"
#include "dr/registry.h"
#include "dr/fbdev.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>

static volatile sig_atomic_t g_run = 1;
static void on_sig(int s) { (void)s; g_run = 0; }
static float now_ms(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.f + ts.tv_nsec / 1e6f;
}
static const DrAppDef *pick(const char *argv0) {
    const char *base = strrchr(argv0, '/');
    base = base ? base + 1 : argv0;
    if (!strcmp(base, "droidapps")) return NULL;
    for (int i = 0; i < dr_app_count(); i++) {
        const char *ex = dr_app_exec(i);
        if (ex && !strcmp(base, ex)) return dr_app_get(i);
        const char *pk = dr_app_pkg(i);
        if (pk && !strcmp(base, pk)) return dr_app_get(i);
    }
    return NULL;
}
int main(int argc, char **argv) {
    const char *pkg = NULL, *out = NULL, *fbdev = NULL;
    int w = 0, h = 0, dark = 1, bench = 0, secs = 0;
    float dens = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--app") && i + 1 < argc) pkg = argv[++i];
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) { if (sscanf(argv[++i], "%dx%d", &w, &h) != 2) w = h = 0; }
        else if (!strcmp(argv[i], "--density") && i + 1 < argc) dens = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "--light")) dark = 0;
        else if (!strcmp(argv[i], "--fb")) fbdev = i + 1 < argc && argv[i + 1][0] != '-' ? argv[++i] : "/dev/fb0";
        else if (!strcmp(argv[i], "--run") && i + 1 < argc) secs = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--bench") && i + 1 < argc) bench = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--list")) {
            for (int j = 0; j < dr_app_count(); j++)
                printf("%s\t%s\t%s\n", dr_app_pkg(j), dr_app_exec(j), dr_app_label(j));
            return 0;
        }
        else { fprintf(stderr, "%s: option inconnue %s (--app|--out|--size|--density|--light|--fb|--run N|--bench N|--list)\n", argv[0], argv[i]); return 2; }
    }
    const DrAppDef *def = pkg ? dr_app_find(pkg) : pick(argv[0]);
    if (!def) {
        fprintf(stderr, "%s: app inconnue (connues : ", argv[0]);
        for (int i = 0; i < dr_app_count(); i++) fprintf(stderr, "%s ", dr_app_pkg(i));
        fprintf(stderr, ")\n");
        return 1;
    }
    if (dr_assets_init(NULL) != 0)
        fprintf(stderr, "%s: sans roboto.drp/icons.dri le rendu sera vide de texte\n", argv[0]);
    { DrTheme t; dr_theme_set(&t, dark, dens ? dens : 2.f); dr_theme_install(&t); }

    DrSurface *d = NULL;
    DrFb fb; memset(&fb, 0, sizeof fb);
    if (fbdev) {
        if (dr_fb_open(&fb, fbdev, &w, &h) < 0) return 1;
        d = dr_fb_front(&fb);
    } else {
        if (!w) { w = 720; h = 1280; }
        d = dr_surface_new(w, h);
        if (!d) { fprintf(stderr, "surface %dx%d impossible\n", w, h); return 1; }
    }
    DrRect area = dr_rect(0, 0, d->w, d->h);
    DrAppInst a; memset(&a, 0, sizeof a);
    a.def = def; a.area = area; a.now = 1000.f;
    int rc = def->create ? def->create(&a, d, area) : 0;
    if (rc) { fprintf(stderr, "%s: create() a echoue (%d)\n", def->id, rc); return 1; }
    float t0 = now_ms(), now = t0;
    double sum = 0; float worst = 0; int n = 0;
    signal(SIGINT, on_sig); signal(SIGTERM, on_sig);
    for (;;) {
        now = now_ms();
        a.now = now;
        if (def->tick) def->tick(&a, now);
        dr_surface_fill(d, area, dr_col(def->bg | 0xFF000000u));
        if (def->draw) def->draw(&a, d, area, now);
        n++;
        if (bench) {
            float b = now_ms();
            if (def->draw) def->draw(&a, d, area, now + 16.f);
            float dt = now_ms() - b;
            sum += dt; if (dt > worst) worst = dt;
            if (n >= bench) break;
        } else if (fbdev) {
            dr_fb_flip(&fb);
            if (secs && now - t0 > secs * 1000.f) break;
            if (!g_run) break;
            struct timespec rq = { 0, 16000000 }; nanosleep(&rq, NULL);
        } else break;
    }
    if (out) {
        if (dr_png_write(out, d->w, d->h, d->px, d->stride) < 0) { fprintf(stderr, "ecriture %s refusee\n", out); rc = 1; }
        else printf("%s  %dx%d  (%s)\n", out, d->w, d->h, def->label);
    }
    if (bench) printf("bench %s : %.2f ms/app-frame, %.1f FPS (pire %.2f ms), %d frames\n",
                      def->id, sum / n, n * 1000.0 / (sum > 0 ? sum : 1), worst, n);
    if (def->destroy) def->destroy(&a);
    if (!fbdev) dr_surface_free(d); else dr_fb_close(&fb);
    return rc;
}
