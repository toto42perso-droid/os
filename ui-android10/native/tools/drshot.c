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
#include <stdarg.h>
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
"  --exit-info       affiche l'etat des assets et sort (verif d'install)\n"
"  --serve           session interactive : commandes sur stdin, frames sur stdout\n"
"                    tap|longpress|down|move|up|drag|dragto|home|back|recents|power|\n"
"                    close|scene|app|apps|tile|theme|bright|bat|env|frame|tick|state|quit\n",
    "phone-720|phone-1080|tablet|board-800|board-1024");
}
static float ms_now(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.f + ts.tv_nsec / 1e6f;
}
static int parse_pair(const char *s, float *a, float *b) {
    return sscanf(s, "%f,%f", a, b) == 2 ? 0 : -1;
}
/* RGB24 brut de la surface : 3 octets par pixel, une ligne par parcours.
 * Le mode session n'a pas besoin de l'entete P6 (la taille est annoncee). */
static int emit_rgb(DrSurface *d, FILE *f) {
    uint8_t *row = malloc((size_t)d->w * 3);
    if (!row) return -1;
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
    return 0;
}
static int write_ppm(const char *path, DrSurface *d) {
    int to_stdout = (!strcmp(path, "-"));   /* flux brut pour un pipeline / l'apercu */
    FILE *f = to_stdout ? stdout : fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", d->w, d->h);
    emit_rgb(d, f);
    if (!to_stdout) fclose(f);
    fflush(stdout);
    return 0;
}

/* ------------------------------------------------------------ session --- */
static const char *sc_name(DrShell *s) {
    switch (s->scene) {
        case SC_LOCK: return "lock";
        case SC_HOME: return "home";
        case SC_DRAWER: return "drawer";
        case SC_APP: return "app";
        default: return "recents";
    }
}
/* Les noms que le shell connait (dshell_set_scene les traite en silence) : on
 * les reenumere ici pour pouvoir repondre ERR au lieu d'ignorer la commande. */
static int sc_valid(const char *n) {
    static const char *k[] = { "home", "drawer", "shade", "qs", "recents",
                               "lock", "power", "boot" };
    if (!strncmp(n, "app:", 4)) return 1;
    for (unsigned i = 0; i < sizeof k / sizeof *k; i++) if (!strcmp(n, k[i])) return 1;
    return 0;
}
static const char *ap_name(DrShell *s) {
    return (s->scene == SC_APP && s->appdef && s->appdef->id) ? s->appdef->id : "-";
}
/* Un changement d'etat qui ne vient pas d'un pointeur (batterie, luminosite,
 * theme, tuile) doit invalider le filtre d'inactivite du shell : sans ca, la frame
 * demandee juste apres est la copie de la precedente et le client ne voit rien. */
static void sv_touch(DrShell *s) { s->paint_hold = 10; s->home_dirty = 1; s->drawer_dirty = 1; }

/* Session interactive : le shell tourne en continu, une ligne de commande sur
 * stdin, une ou plusieurs frames sur stdout, puis la reponse (OK/ERR).  C'est
 * ce qui permet d'"utiliser" DroidOS depuis un navigateur : l'etat persiste
 * entre les gestes, les animations avancent quand on le leur demande, et rien
 * n'est relance entre deux interactions.
 *
 *   ->  tap X Y | longpress X Y [ms] | down|move|up|cancel X Y
 *       drag X0 Y0 X1 Y1 [pas] | dragto X Y | home | back | recents | power
 *       scene lock|home|drawer|shade|qs|recents | app <pkg> | tile CLE [0|1]
 *       theme dark|light | bright 0..100 | bat PCT [0|1] | env VAR=valeur
 *       frame [N] | tick N | settle N | animate 0|1 | state | help | quit
 *   <-  FR <l> <h> <octets> <ms> <scene> <app>\n<rgb24>   (0..n fois)
 *       OK <message> | ERR <message>                      (toujours une fois)
 *
 * Le decodage cote client est trivial : une ligne qui commence par "FR" est
 * suivie de <octets> bruts, toute autre ligne est la reponse. */
typedef struct {
    DrShell *s;
    DrSurface *d;
    DrPointer *ptr;
    float *now;
    int settle;               /* frames d'animation emises apres un geste  */
    int animate;              /* 0 = une seule image (le geste est fini)   */
} Serve;

static void sv_answer(Serve *v, const char *fmt, ...) {
    va_list ap;
    (void)v;
    printf("OK ");
    va_start(ap, fmt); vfprintf(stdout, fmt, ap); va_end(ap);
    putchar('\n');
    fflush(stdout);
}
static void sv_error(Serve *v, const char *fmt, ...) {
    va_list ap;
    (void)v;
    printf("ERR ");
    va_start(ap, fmt); vfprintf(stdout, fmt, ap); va_end(ap);
    putchar('\n');
    fflush(stdout);
}
/* Une image de l'etat courant. ms_now() est mesure autour du rendu seul. */
static void sv_frame(Serve *v) {
    float t = ms_now();
    dshell_render(v->s, v->d, *v->now);
    long len = (long)v->d->w * v->d->h * 3;
    /* <temps virtuel> est la 6e champ : le client qui veut defiler les images
     * a leur vitesse reelle (un volet qui se deploie en 267 ms) en a besoin --
     * sans lui, 16 frames arrivees en 70 ms se lisent 4 fois trop vite. */
    printf("FR %d %d %ld %.1f %.1f %s %s\n", v->d->w, v->d->h, len, ms_now() - t,
           *v->now, sc_name(v->s), ap_name(v->s));
    fflush(stdout);
    emit_rgb(v->d, stdout);
    fflush(stdout);
}
/* le temps passe, sans rien peindre : la session n'a pas d'attente active */
static void sv_time(Serve *v, int n) {
    for (int i = 0; i < n; i++) { *v->now += 16.667f; dshell_tick(v->s, *v->now); }
}
/* n frames de temps, une image par frame si animate, sinon la derniere. */
static void sv_run(Serve *v, int n) {
    for (int i = 0; i < n; i++) {
        sv_time(v, 1);
        if (v->animate) sv_frame(v);
    }
    if (n && !v->animate) sv_frame(v);
}
/* Le geste lui-meme, puis l'animation qu'il declenche. */
static void sv_gesture(Serve *v) { sv_run(v, v->settle); }

/* Evenement pointeur injecte au shell, dans le meme ordre que le mode capture. */
static void sv_pt(Serve *v, int down, float x, float y) {
    DrEvent ev;
    dr_pointer_feed(v->ptr, down, x, y, *v->now, &ev);
    dshell_event(v->s, &ev, *v->now);
}
static int serve(DrShell *s, DrSurface *d, float *now) {
    DrPointer ptr;
    dr_pointer_init(&ptr);
    Serve v = { s, d, &ptr, now, 8, 0 };
    char line[256];
    printf("OK drshot %d %d d%.1f settle %d\n", d->w, d->h, s->density, v.settle);
    fflush(stdout);
    for (;;) {
        if (!fgets(line, sizeof line, stdin)) break;
        line[strcspn(line, "\r\n")] = 0;
        char cmd[32] = "";
        const char *p = line;
        if (sscanf(p, "%31s", cmd) != 1 || !cmd[0]) { sv_error(&v, "ligne vide"); continue; }
        p += strcspn(p, " \t");                      /* fin du mot-cle        */
        p += strspn(p, " \t");                       /* debut des arguments   */
        int a[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
        int na = sscanf(p, "%d %d %d %d %d %d %d %d",
                        &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &a[6], &a[7]);
        if (na < 0) na = 0;
        int gest = 1;                                /* le geste provoque un rendu */
        if (!strcmp(cmd, "quit") || !strcmp(cmd, "exit")) break;
        else if (!strcmp(cmd, "help")) {
            gest = 0;
            sv_answer(&v, "tap|longpress|down|move|up|dragto|drag|home|back|recents|power|close|"
                          "scene|app|apps|tile|theme|bright|bat|env|frame|tick|settle|animate|state|quit");
        }
        else if (!strcmp(cmd, "state")) {
            /* l'etat des 12 tuiles en bits, dans l'ordre du shell : le client
             * n'a pas besoin de le deviner pour allumer ses interrupteurs. */
            gest = 0;
            char bits[16];
            for (int i = 0; i < s->ntiles && i < 15; i++) bits[i] = (char)('0' + (s->tiles[i].on ? 1 : 0));
            bits[s->ntiles < 15 ? s->ntiles : 15] = 0;
            /* grid = pourcentage de deroulement de la grille de tuiles (0 = en
             * haut, 100 = derniere rangee visible) : sans lui, un client ne
             * peut pas savoir si son glisser a deroule ou replie. */
            /* listpx = meme chose pour la liste du tiroir : sans ces deux
             * chiffres, un glisser qui saute a sa borne et un glisser qui suit
             * le doigt se ressemblent sur une seule capture finale. */
            int grid = s->qsc.min < -.5f ? (int)(-s->qsc.offset * 100.f / -s->qsc.min + .5f) : 0;
            grid = dr_clampi(grid, 0, 100);
            /* open = ce qui est pose au-dessus de la scene : `scene home` avec
             * le volet ouvert est une phrase vraie mais inutilisable, et c'est
             * ce que la page affichait. */
            const char *op = s->power_menu ? "power" : s->locked ? "lock"
                         : s->qs > .5f ? "qs" : s->recents > .5f ? "recents"
                         : s->drawer > .5f ? "drawer" : s->shade > .5f ? "shade" : "-";
            sv_answer(&v, "%s %s w=%d h=%d locked=%d drawer=%d shade=%d qs=%d recents=%d anim=%d settle=%d tiles=%s grid=%d gridpx=%.0f/%.0f gridbusy=%d listpx=%.0f/%.0f open=%s",
                      sc_name(s), ap_name(s), d->w, d->h, s->locked,
                      (int)(s->drawer * 100), (int)(s->shade * 100), (int)(s->qs * 100),
                      (int)(s->recents * 100), v.animate, v.settle, bits, grid,
                      s->qsc.offset, s->qsc.min, dr_scroller_busy(&s->qsc),
                      s->dsc.offset, s->dsc.min, op);
        }
        else if (!strcmp(cmd, "animate") || !strcmp(cmd, "settle")) {
            gest = 0;
            if (na >= 1) {
                if (!strcmp(cmd, "animate")) v.animate = !!a[0];
                else v.settle = a[0] < 0 ? 0 : (a[0] > 60 ? 60 : a[0]);
            }
            sv_answer(&v, "animate=%d settle=%d", v.animate, v.settle);
        }
        else if (!strcmp(cmd, "env") && *p) {
            gest = 0;
            /* la valeur prend tout le reste de la ligne : les variables comme
             * DROID_DATE contiennent des espaces, %95s les aurait tronquees. */
            char key[48] = "", val[160] = "";
            const char *eq = strchr(p, '=');
            size_t kl = eq ? (size_t)(eq - p) : 0;
            int got = 0;
            if (eq && kl && kl < sizeof key) {
                memcpy(key, p, kl); key[kl] = 0;
                const char *v = eq + 1;
                v += strspn(v, " \t");
                size_t vl = strcspn(v, "\r\n");
                if (vl >= sizeof val) vl = sizeof val - 1;
                memcpy(val, v, vl); val[vl] = 0;
                got = 2;
            }
            if (got == 2 && *key) {
                setenv(key, val, 1);
                sv_touch(s);
                s->status_t = -1e9f;                 /* force la relecture    */
                sv_answer(&v, "%s=%s", key, val);
            } else sv_error(&v, "env NOM=valeur");
        }
        else if (!strcmp(cmd, "tap") && na >= 2) {
            sv_pt(&v, 1, (float)a[0], (float)a[1]);
            *now += 60.f;
            sv_pt(&v, 0, (float)a[0], (float)a[1]);
            DrEvent ev;
            dr_pointer_feed(&ptr, 0, (float)a[0], (float)a[1], *now, &ev);
            ev.type = DR_EV_TAP;                     /* tap franc, sans fling */
            dshell_event(s, &ev, *now);
            sv_gesture(&v);
        }
        else if (!strcmp(cmd, "longpress") && na >= 2) {
            float ms = na >= 3 ? (float)a[2] : 520.f;
            sv_pt(&v, 1, (float)a[0], (float)a[1]);
            *now += ms;
            sv_pt(&v, 1, (float)a[0], (float)a[1]);  /* declenche LONGPRESS    */
            sv_pt(&v, 0, (float)a[0], (float)a[1]);
            sv_gesture(&v);
        }
        else if(na >= 2 && (!strcmp(cmd, "down") || !strcmp(cmd, "move") ||
                            !strcmp(cmd, "up") || !strcmp(cmd, "cancel"))) {
            sv_pt(&v, !strcmp(cmd, "down") || !strcmp(cmd, "move"), (float)a[0], (float)a[1]);
            if (!strcmp(cmd, "up")) { sv_run(&v, v.settle); gest = 0; sv_answer(&v, "up %d %d", a[0], a[1]); }
            else { gest = 0; sv_answer(&v, "%s %d %d", cmd, a[0], a[1]); }
        }
        else if (!strcmp(cmd, "dragto") && na >= 2) {
            /* comme "move", mais rend : c'est ce qu'il faut au navigateur pour
             * qu'un glisser-suive-le-doigt reste fluide sans doubler les requetes. */
            sv_pt(&v, 1, (float)a[0], (float)a[1]);
            sv_run(&v, 1);
            gest = 0;
            sv_answer(&v, "dragto %d %d", a[0], a[1]);
        }
        else if (!strcmp(cmd, "drag") && na >= 4) {
            int steps = na >= 5 && a[4] > 1 ? a[4] : 8;
            sv_pt(&v, 1, (float)a[0], (float)a[1]);
            for (int k = 1; k <= steps; k++) {
                float t = k / (float)steps;
                *now += 20.f;
                sv_pt(&v, 1, a[0] + (a[2] - a[0]) * t, a[1] + (a[3] - a[1]) * t);
                if (v.animate) sv_frame(&v);
            }
            *now += 30.f;
            sv_pt(&v, 0, (float)a[2], (float)a[3]);
            sv_run(&v, v.settle);
        }
        else if (!strcmp(cmd, "scene") || !strcmp(cmd, "app")) {
            gest = 0;
            char arg[64] = "";
            if (sscanf(p, "%63s", arg) != 1 || !arg[0]) sv_error(&v, "%s <nom>", cmd);
            else if (!strcmp(cmd, "app")) {
                /* le shell ignore les paquets inconnus en silence : on refuse
                 * ici, sinon le client croit que l'appli s'est ouverte.        */
                int idx = dr_app_index_of(arg);
                if (idx < 0 && !strncmp(arg, "com.droid.", 10)) idx = dr_app_index_of(arg + 10);
                if (idx < 0) sv_error(&v, "appli inconnue : %s (\"apps\" pour la liste)", arg);
                else { dshell_open_app(s, arg); sv_run(&v, v.settle);
                       sv_answer(&v, "app %s", dr_app_pkg(idx)); }
            }
            else if (sc_valid(arg))                 { dshell_set_scene(s, arg); sv_run(&v, v.settle); sv_answer(&v, "scene %s", arg); }
            else sv_error(&v, "scene inconnue : %s (home|drawer|shade|qs|recents|lock|power)", arg);
        }
        else if (!strcmp(cmd, "tile") && *p) {
            gest = 0;
            char key[32] = "";
            int on = -1;
            int got = sscanf(p, "%31s %d", key, &on);
            if (got >= 1 && *key) {
                if (got == 1) on = dshell_tile_on(s, key) ? 0 : 1;
                dshell_tile_apply(s, key, on);
                sv_touch(s);
                sv_run(&v, v.settle);
                sv_answer(&v, "tile %s=%d", key, on);
            } else sv_error(&v, "tile CLE [0|1]");
        }
        else if (!strcmp(cmd, "theme") && *p) {
            gest = 0;
            char arg[16] = "";
            if (sscanf(p, "%15s", arg) == 1) {
                dshell_set_theme(s, !strcmp(arg, "dark") || !strcmp(arg, "sombre") ? 1 : 0);
                sv_touch(s);
                sv_run(&v, v.settle);
                sv_answer(&v, "theme %s", arg);
            } else sv_error(&v, "theme dark|light");
        }
        else if (!strcmp(cmd, "bright") && na >= 1) {
            gest = 0;
            char b[8];
            snprintf(b, sizeof b, "%d", a[0] < 1 ? 1 : (a[0] > 100 ? 100 : a[0]));
            setenv("DROID_BRIGHT", b, 1);
            dr_ui_set_brightness(s, a[0]);          /* curseur + retroeclairage */
            s->status_t = -1e9f;
            sv_touch(s);
            sv_run(&v, v.settle);
            sv_answer(&v, "bright %s", b);
        }
        else if (!strcmp(cmd, "bat") && na >= 1) {
            gest = 0;
            char b[8];
            snprintf(b, sizeof b, "%d", a[0] < 0 ? 0 : (a[0] > 100 ? 100 : a[0]));
            setenv("DROID_BATTERY", b, 1);
            setenv("DROID_CHARGING", na >= 2 && a[1] ? "1" : "0", 1);
            s->status_t = -1e9f;
            sv_touch(s);
            sv_run(&v, v.settle);
            sv_answer(&v, "batterie %s%%", b);
        }
        else if (!strcmp(cmd, "apps")) {
            gest = 0;
            printf("OK apps %d\n", dr_app_count());
            fflush(stdout);
            for (int i = 0; i < dr_app_count(); i++) {
                printf("AP %d %s %s %s\n", i, dr_app_pkg(i), dr_app_label(i), dr_app_icon(i));
                fflush(stdout);
            }
            continue;
        }
        else if (!strcmp(cmd, "frame")) {
            gest = 0;
            sv_run(&v, na >= 1 && a[0] > 0 ? a[0] : 1);
            sv_answer(&v, "frame");
        }
        else if (!strcmp(cmd, "tick") && na >= 1) {
            gest = 0;
            sv_time(&v, a[0] < 0 ? 0 : (a[0] > 600 ? 600 : a[0]));
            sv_answer(&v, "tick %d", a[0]);
        }
        else {
            /* ces commandes-la n'ont pas d'argument : reponse a la fin du bloc,
             * jamais avant l'image (le client attend FR puis la ligne OK). */
            gest = 0;
            if (!strcmp(cmd, "home"))        { dshell_set_scene(s, "home"); sv_gesture(&v); sv_answer(&v, "home"); }
            else if (!strcmp(cmd, "back"))   { int inapp = s->app != NULL;
                                             if (inapp) dshell_close_app(s); else dshell_set_scene(s, "home");
                                             sv_gesture(&v); sv_answer(&v, "%s", inapp ? "close" : "home"); }
            else if (!strcmp(cmd, "close"))  { dshell_close_app(s); sv_gesture(&v); sv_answer(&v, "close"); }
            else if (!strcmp(cmd, "recents")) { dshell_set_scene(s, "recents"); sv_gesture(&v); sv_answer(&v, "recents"); }
            else if (!strcmp(cmd, "power"))  { dshell_power_button(s, *now); sv_gesture(&v); sv_answer(&v, "power"); }
            else if (!strcmp(cmd, "lock"))   { dshell_set_scene(s, "lock"); sv_gesture(&v); sv_answer(&v, "lock"); }
            else if (!strcmp(cmd, "ppm") && *p) {
                char path[200] = "";
                if (sscanf(p, "%199s", path) == 1 && !write_ppm(path, d)) sv_answer(&v, "%s", path);
                else sv_error(&v, "ecriture %s refusee", path);
            }
            else if (!strcmp(cmd, "shot") && *p) {
                char path[200] = "";
                if (sscanf(p, "%199s", path) == 1 && !dr_png_write(path, d->w, d->h, d->px, d->stride))
                    sv_answer(&v, "%s", path);
                else sv_error(&v, "ecriture refusee (%%s)", path);
            }
            else sv_error(&v, "commande inconnue : %s", cmd);
        }
        if (gest) sv_answer(&v, "%s", cmd);
    }
    return 0;
}

int main(int argc, char **argv) {
    const char *pname = "phone-720", *scene = NULL, *pkg = NULL;
    const char *out = NULL, *ppm = NULL;
    int w = 0, h = 0, dark = 1, frames_between = 6, settle = 12, each = 0;
    int bench = 0, list_apps = 0, list_icons = -1, exit_info = 0, serve_mode = 0;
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
        else if (!strcmp(a, "--serve")) serve_mode = 1;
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

    if (serve_mode) return serve(s, d, &now);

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
