/* main.c -- droid-shell : le composeur.  Un seul processus possede l'ecran
 * (/dev/fb0) et les peripheriques d'entree (/dev/input/event*), rend le shell
 * et les applications dans sa surface, et fait le page-flip.
 *
 * Pas de serveur d'affichage : fbdev + ioctl, ~250 lignes.  Sans /dev/fb0
 * (poste de developpement) l'outil dit d'utiliser drshot, qui rend les memes
 * scenes en PNG.
 */
#include "shell.h"
#include "dr/fbdev.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <dirent.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <sys/reboot.h>

static volatile sig_atomic_t g_run = 1;
static void on_sig(int s) { (void)s; g_run = 0; }

/* -------------------------------------------------------------- input --- */
typedef struct {
    int   fd;
    int   down, have_mt;
    int   x, y, slot;
    int   min_x, max_x, min_y, max_y;
    char  name[64];
} Touch;

static int touch_axis(int v, int a, int b, int span) {
    if (b <= a) return v;
    return (int)((v - a) / (float)(b - a) * (span - 1) + .5f);
}
static int bit_on(const unsigned long *set, int n) { return (int)((set[n >> 5] >> (n & 31)) & 1UL); }
static int touch_open(Touch *t, const char *dev) {
    memset(t, 0, sizeof *t);
    t->fd = open(dev, O_RDONLY | O_NONBLOCK);
    if (t->fd < 0) return -1;
    unsigned long abs[(ABS_CNT + 31) / 32 + 1] = {0}, key[(KEY_CNT + 31) / 32 + 1] = {0};
    if (ioctl(t->fd, EVIOCGBIT(EV_ABS, sizeof abs), abs) > 0)
        t->have_mt = bit_on(abs, ABS_MT_POSITION_X) && bit_on(abs, ABS_MT_POSITION_Y);
    if (ioctl(t->fd, EVIOCGKEY(sizeof key), key) < 0) { /* optionnel */ }
    struct input_absinfo ai;
    if (t->have_mt && ioctl(t->fd, EVIOCGABS(ABS_MT_POSITION_X), &ai) == 0) { t->min_x = ai.minimum; t->max_x = ai.maximum; }
    if (t->have_mt && ioctl(t->fd, EVIOCGABS(ABS_MT_POSITION_Y), &ai) == 0) { t->min_y = ai.minimum; t->max_y = ai.maximum; }
    if (ioctl(t->fd, EVIOCGNAME(sizeof t->name), t->name) < 0) snprintf(t->name, sizeof t->name, "%.63s", dev);
    return 0;
}
/* lit un paquet d'evenements ; renvoie 1 quand un cycle complet (SYN) est pr  */
static int touch_read(Touch *t, DrShell *s, float now, DrPointer *p) {
    struct input_event ev[16];
    ssize_t n;
    int syn = 0;
    while ((n = read(t->fd, ev, sizeof ev)) > 0) {
        for (ssize_t i = 0; i < n / (ssize_t)sizeof(struct input_event); i++) {
            struct input_event *e = &ev[i];
            if (e->type == EV_SYN && e->code == SYN_REPORT) { syn = 1; continue; }
            if (e->type == EV_KEY && (e->code == BTN_TOUCH || e->code == BTN_LEFT)) {
                t->down = e->value;
                continue;
            }
            if (e->type == EV_KEY && e->code == KEY_POWER && e->value == 1) { dshell_power_button(s, now); syn = 1; continue; }
            if (e->type != EV_ABS) continue;
            switch (e->code) {
            case ABS_MT_SLOT: t->slot = e->value; break;
            case ABS_MT_TRACKING_ID: t->down = e->value >= 0; break;
            case ABS_MT_POSITION_X:
                t->x = touch_axis(e->value, t->min_x, t->max_x, s->w); break;
            case ABS_MT_POSITION_Y:
                t->y = touch_axis(e->value, t->min_y, t->max_y, s->h); break;
            case ABS_X: t->x = touch_axis(e->value, t->min_x, t->max_x, s->w); break;
            case ABS_Y: t->y = touch_axis(e->value, t->min_y, t->max_y, s->h); break;
            default: break;
            }
        }
    }
    if (syn) {
        DrEvent de;
        dr_pointer_feed(p, t->down, (float)t->x, (float)t->y, now, &de);
        if (de.type) dshell_event(s, &de, now);
    }
    return syn;
}

static float now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.f + ts.tv_nsec / 1e6f;
}

typedef struct { const char *name; int w, h; float d; } Profile;
/* repris de ui-android10/design/tokens.json (memes valeurs, generer ici serait
 * une dependance de trop a l'execution)                                      */
static const Profile PROFILES[] = {
    { "phone-720",   720, 1280, 2.0f },
    { "phone-1080", 1080, 1920, 3.0f },
    { "tablet",      1280,  800, 2.0f },
    { "board-800",    800,  480, 1.0f },
    { "board-1024",  1024,  600, 1.5f },
};

int main(int argc, char **argv) {
    const char *fbdev = getenv("DROID_FB");
    const char *prof = "phone-720";
    int   dark = 1, want_w = 0, want_h = 0, max_fps = 60;
    float dens = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--fb") && i + 1 < argc) fbdev = argv[++i];
        else if (!strcmp(argv[i], "--profile") && i + 1 < argc) prof = argv[++i];
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) {
            if (sscanf(argv[++i], "%dx%d", &want_w, &want_h) != 2) want_w = want_h = 0;
        }
        else if (!strcmp(argv[i], "--density") && i + 1 < argc) dens = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "--light")) dark = 0;
        else if (!strcmp(argv[i], "--fps") && i + 1 < argc) max_fps = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("droid-shell [--fb /dev/fb0] [--profile %s] [--size WxH] [--density 2.0]\n"
                   "            [--light] [--fps 60]\n", "phone-720|phone-1080|tablet|board-800|board-1024");
            return 0;
        }
        else { fprintf(stderr, "droid-shell: argument inconnu %s (voir --help)\n", argv[i]); return 2; }
    }
    int w = want_w, h = want_h;
    float d = dens;
    int known = 0;
    for (unsigned i = 0; i < sizeof PROFILES / sizeof *PROFILES; i++)
        if (!strcmp(prof, PROFILES[i].name)) { known = 1; if (!w) { w = PROFILES[i].w; h = PROFILES[i].h; } if (!d) d = PROFILES[i].d; }
    if (!known && !w) {          /* --size fournit la taille : rien a connaitre */
        fprintf(stderr, "droid-shell: profil inconnu '%s' (attendu %s, ou --size WxH --density D)\n",
                prof, "phone-720|phone-1080|tablet|board-800|board-1024");
        return 2;
    }
    if (!d) d = 2.f;

    if (dr_assets_init(NULL) != 0)
        fprintf(stderr, "droid-shell: assets introuvables (roboto.drp/icons.dri) :\n"
                        "  soit DROID_ASSETS=<depot>/ui-android10/native/assets,\n"
                        "  soit installer le paquet droid-assets dans /usr/share/droid.\n");

    DrFb fb;
    int fw = w, fh = h;
    if (dr_fb_open(&fb, fbdev, w ? &fw : NULL, w ? &fh : NULL) < 0) return 1;
    w = fw; h = fh;
    if (!w) { w = fb.w; h = fb.h; }
    DrShell *s = dshell_new(w, h, d, dark);
    s->idle_skip = 1;      /* ecran fige = aucune composition (eco sur carte) */
    if (!s) { dr_fb_close(&fb); return 1; }

    /* entree : tous les event* qui declarent du multitouch ou ABS_X/Y        */
    Touch ts[4];
    int nts = 0;
    DIR *dir = opendir("/dev/input");
    if (dir) {
        struct dirent *e;
        while ((e = readdir(dir)) && nts < 4) {
            if (strncmp(e->d_name, "event", 5)) continue;
            char p[256];
            snprintf(p, sizeof p, "/dev/input/%.240s", e->d_name);
            Touch t;
            if (touch_open(&t, p) == 0 && (t.have_mt || access(p, R_OK) == 0)) {
                if (t.have_mt) ts[nts++] = t;
                else close(t.fd);
            } else if (t.fd >= 0) close(t.fd);
        }
        closedir(dir);
    }
    if (!nts) fprintf(stderr, "droid-shell: aucun tactile sur /dev/input : rendu seul (clavier inactif)\n");
    DrPointer ptr;
    dr_pointer_init(&ptr);

    struct pollfd pfd[4];
    for (int i = 0; i < nts; i++) { pfd[i].fd = ts[i].fd; pfd[i].events = POLLIN; pfd[i].revents = 0; }
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    float t0 = now_ms(), last = t0, budget = 1000.f / (max_fps > 0 ? max_fps : 60);
    int   frames = 0, slept_frames = 0, rc_exit = 0;
    float fps = 0, fps_t = t0;
    while (g_run) {
        float now = now_ms();
        /* le menu d'alimentation a tranche : le shell est le seul a parler a
         * la machine.  exit(0) = arret assume (le superviseur ne relance pas),
         * exit(1) = redemarrage demande (S90droid et systemd relancent). */
        if (s->reboot || s->shutdown) {
            int off = s->shutdown;
            sync();
            if (getenv("DROID_POWER_OK") && geteuid() == 0)
                reboot(off ? RB_POWER_OFF : RB_AUTOBOOT);
            fprintf(stderr, "droid-shell: %s demande (DROID_POWER_OK=1 et root pour l'executer ici)\n",
                    off ? "extinction" : "redemarrage");
            rc_exit = off ? 0 : 1;
            g_run = 0;
            break;
        }
        /* endormi : on reveille moins souvent, l'entree reste reactive */
        poll(pfd, (nfds_t)nts, (!s->app && !dshell_needs_paint(s)) ? 40 : 8);
        for (int i = 0; i < nts; i++)
            if (pfd[i].revents) touch_read(&ts[i], s, now, &ptr);
        if (now - last >= budget - .5f) {
            last = now;
            dshell_tick(s, now);
            DrSurface *front = dr_fb_front(&fb);
            dshell_render(s, front, now);
            dr_fb_flip(&fb);
            frames++;
            if (now - fps_t >= 1000.f) {
                fps = (frames - slept_frames) * 1000.f / (now - fps_t);
                s->fps = fps; s->frame_ms = fps > 0 ? 1000.f / fps : 0;
                slept_frames = frames; fps_t = now;
                if (getenv("DROID_VERBOSE")) printf("[shell] %.1f FPS  t=%.1fs\n", fps, (now - t0) / 1000.f);
            }
        } else if (now - last < budget - .5f) {
            struct timespec rq = { 0, (long)(budget - (now - last)) * 1000000L };
            if (rq.tv_nsec > 0) nanosleep(&rq, NULL);
        }
    }
    printf("droid-shell: %d frames en %.1f s (%.1f FPS), %d compositions, %d sautees\n",
           frames, (now_ms() - t0) / 1000.f, fps, s->paints, s->skips);
    for (int i = 0; i < nts; i++) close(ts[i].fd);
    dshell_free(s);
    dr_fb_close(&fb);
    return rc_exit;
}
