/* app.c -- registre des applications + lecture d'etat systeme (batterie/reseau).
 *
 * Le registre est partagé par :
 *   - droidshell (grille d'accueil, tiroir, recents)
 *   - les binaires autonomes droidapps (mode kiosk mono-app)
 *   - tools/snap.c (rendu de verification hors-cible)
 * Une entree = un executable lance par le shell via le chargeur (shell/proc.c)
 * et, en mode verification, une instance dessinee en-processus.
 */
#include "dr/dr.h"
#include "dr_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

extern const DrAppDef droid_files_appdef, droid_settings_appdef, droid_web_appdef;
extern const DrAppDef droid_mine_appdef, droid_tetris_appdef, droid_2048_appdef, droid_pairs_appdef;
extern const DrAppDef droid_gallery_appdef, droid_clock_appdef, droid_music_appdef, droid_calc_appdef;
extern const DrAppDef droid_vpn_appdef, droid_send_appdef, droid_remote_appdef;
extern const DrAppDef droid_edit_appdef, droid_git_appdef, droid_top_appdef;
extern const DrAppDef droid_docs_appdef, droid_pages_appdef;
extern const DrAppDef droid_archive_appdef, droid_dl_appdef;
extern const DrAppDef droid_video_appdef, droid_conv_appdef;

typedef struct { const char *pkg, *label, *icon, *exec, *cat; int removable, dock; const DrAppDef *def; } Entry;

static const Entry g_apps[] = {
    { "com.droid.files",    "Fichiers",    "folder",            "droidfiles",    "Outils",   0, 1, &droid_files_appdef },
    { "com.droid.web",      "Navigateur",  "language",          "droidweb",      "Outils",   0, 1, &droid_web_appdef },
    { "com.droid.settings", "Paramètres",  "settings",          "droidsettings", "Système",  0, 1, &droid_settings_appdef },
    { "com.droid.mine",     "Démineur",    "grid_on",           "droidmine",     "Jeux",     1, 1, &droid_mine_appdef },
    { "com.droid.tetris",   "Blocs",       "extension",         "droidtetris",   "Jeux",     1, 0, &droid_tetris_appdef },
    { "com.droid.g2048",    "2048",        "calculate",         "droid2048",     "Jeux",     1, 0, &droid_2048_appdef },
    { "com.droid.pairs",    "Paires",      "style",             "droidpairs",    "Jeux",     1, 0, &droid_pairs_appdef },
    { "com.droid.gallery",  "Galerie",     "photo_library",     "droidgallery",  "Médias",   1, 0, &droid_gallery_appdef },
    { "com.droid.clock",    "Horloge",     "schedule",          "droidclock",    "Outils",   1, 0, &droid_clock_appdef },
    { "com.droid.music",    "Musique",     "library_music",     "droidmusic",    "Médias",   1, 0, &droid_music_appdef },
    { "com.droid.calc",     "Calcul",      "calculate",         "droidcalc",     "Outils",   1, 0, &droid_calc_appdef },
    /* frontaux des binaires de l'image : ces applis dessinent et pilotent,
       le metier reste dans le programme appele (git, ffmpeg, mpv, unzip...) */
    { "com.droid.edit",     "Éditeur",       "code",            "droidedit",     "Code",     1, 0, &droid_edit_appdef },
    { "com.droid.git",      "Dépôts",        "layers",          "droidgit",      "Code",     1, 0, &droid_git_appdef },
    { "com.droid.top",      "Moniteur",      "speed",           "droidtop",      "Système",  1, 0, &droid_top_appdef },
    { "com.droid.vpn",      "Réseau privé",  "lan",             "droidvpn",      "Réseau",   1, 0, &droid_vpn_appdef },
    { "com.droid.send",     "Envoi local",   "send",            "droidsends",    "Réseau",   1, 0, &droid_send_appdef },
    { "com.droid.remote",   "Bureau distant", "screen_share",   "droidremote",   "Réseau",   1, 0, &droid_remote_appdef },
    { "com.droid.dl",       "Téléchargements", "arrow_downward","droiddl",       "Réseau",   1, 0, &droid_dl_appdef },
    { "com.droid.docs",     "Documents",     "description",     "droiddocs",     "Bureautique", 1, 0, &droid_docs_appdef },
    { "com.droid.pages",    "Pages",         "picture_as_pdf",  "droidpages",    "Bureautique", 1, 0, &droid_pages_appdef },
    { "com.droid.archive",  "Archives",      "folder_zip",      "droidarchive",  "Outils",   1, 0, &droid_archive_appdef },
    { "com.droid.video",    "Lecteur",       "movie",           "droidvideo",    "Médias",   1, 0, &droid_video_appdef },
    { "com.droid.conv",     "Convertisseur", "high_quality",    "droidconv",     "Médias",   1, 0, &droid_conv_appdef },
};
#define NAPPS ((int)(sizeof g_apps / sizeof g_apps[0]))

int dr_app_count(void) { return NAPPS; }
const DrAppDef *dr_app_get(int i) { return (i >= 0 && i < NAPPS) ? g_apps[i].def : NULL; }
const DrAppDef *dr_app_find(const char *id) {
    for (int i = 0; i < NAPPS; i++)
        if (!strcmp(g_apps[i].pkg, id) || !strcmp(g_apps[i].def->id, id)) return g_apps[i].def;
    return NULL;
}
const char *dr_app_label(int i)     { return g_apps[i].label; }
const char *dr_app_icon(int i)      { return g_apps[i].icon; }
const char *dr_app_exec(int i)      { return g_apps[i].exec; }
const char *dr_app_cat(int i)       { return g_apps[i].cat; }
int         dr_app_dock(int i)     { return g_apps[i].dock; }
const char *dr_app_pkg(int i)      { return i >= 0 && i < NAPPS ? g_apps[i].pkg : NULL; }
int         dr_app_n(void)         { return NAPPS; }
int         dr_app_index_of(const char *pkg) {
    for (int i = 0; i < NAPPS; i++) if (!strcmp(g_apps[i].pkg, pkg)) return i;
    return -1;
}
/* ordre alpha du tiroir (comme le tiroir Pixel : tout, ordre lexical UTF-8) */
int dr_app_alpha_index(int slot) {
    static int order[NAPPS], init;
    if (!init) {
        for (int i = 0; i < NAPPS; i++) order[i] = i;
        for (int a = 1; a < NAPPS; a++) {
            int v = order[a], b = a - 1;
            while (b >= 0 && strcmp(g_apps[order[b]].label, g_apps[v].label) > 0) { order[b + 1] = order[b]; b--; }
            order[b + 1] = v;
        }
        init = 1;
    }
    return (slot >= 0 && slot < NAPPS) ? order[slot] : -1;
}

/* ------------------------------------------------------------- status --- */

static int read_int_file(const char *p, int *out) {
    FILE *f = fopen(p, "r");
    if (!f) return -1;
    int v = 0;
    int ok = fscanf(f, "%d", &v) == 1;
    fclose(f);
    if (ok) *out = v;
    return ok ? 0 : -1;
}
static int read_str_file(const char *p, char *out, int cap) {
    FILE *f = fopen(p, "r");
    if (!f) return -1;
    if (!fgets(out, cap, f)) { fclose(f); return -1; }
    fclose(f);
    int n = (int)strlen(out);
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = 0;
    return 0;
}

/* Les assets vectoriels (police + icones) sont installes par le paquet
 * `droid-assets` dans /usr/share/droid.  En dev, DROID_ASSETS designe le
 * dossier native/assets du depot.  Renvoie 0 si les deux sont charges.      */
int dr_assets_init(const char *dir) {
    static const char *cand[] = { NULL, "/usr/share/droid", "./assets", "../assets", NULL };
    cand[0] = dir;
    const char *env = getenv("DROID_ASSETS");
    char path[512];
    int ok_font = dr_font_ready(), ok_icon = dr_icons_count() > 0;
    for (int i = 0; i < 5 && (!ok_font || !ok_icon); i++) {
        const char *d = i == 0 ? (env && *env ? env : NULL) : cand[i];
        if (!d || !*d) continue;
        if (!ok_font) {
            snprintf(path, sizeof path, "%s/roboto.drp", d);
            dr_font_load(path);                    /* 0 ou 1 selon l'etat    */
            ok_font = dr_font_ready();
        }
        if (!ok_icon) {
            snprintf(path, sizeof path, "%s/icons.dri", d);
            dr_icons_load(path);
            ok_icon = dr_icons_count() > 0;
        }
    }
    return ok_font && ok_icon ? 0 : -1;
}

__attribute__((weak)) void dr_ui_set_theme(void *sh, int dark) { (void)sh; (void)dark; }
__attribute__((weak)) void dr_ui_set_tile(void *sh, const char *k, int on) { (void)sh; (void)k; (void)on; }
__attribute__((weak)) int  dr_ui_tile(void *sh, const char *k) { (void)sh; (void)k; return 0; }
__attribute__((weak)) void dr_ui_set_brightness(void *sh, int pct) { (void)sh; (void)pct; }
__attribute__((weak)) float dr_ui_fps(void *sh) { (void)sh; return 0; }
__attribute__((weak)) int   dr_ui_frames(void *sh) { (void)sh; return 0; }

void dr_status_read(DrStatus *st, float now) {
    memset(st, 0, sizeof *st);
    st->battery_pct = 87; st->charging = 0;
    st->wifi_on = 1; st->wifi_dbm = -47; st->cell_on = 1; st->cell_bars = 3;
    st->brightness_pct = 70; st->volume_pct = 45; st->fps = 60; st->frame_ms = 6.0f;
    const char *be = getenv("DROID_BRIGHT");
    if (be) st->brightness_pct = atoi(be);
    /* Simulation : les outils de rendu et la session du navigateur n'ont pas de
     * batterie physique, ils pilotent l'affichage par ces variables.  C'est le
     * meme canal que DROID_BRIGHT, et dr_status_read() les relit a chaque fois
     * que le shell rafraichit la barre d'etat (1 s).                        */
    const char *bb = getenv("DROID_BATTERY");
    if (bb) {
        int pct = atoi(bb);
        st->battery_pct = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
        const char *bc = getenv("DROID_CHARGING");
        st->charging = bc && *bc && strcmp(bc, "0") != 0;
    }
    const char *bv = getenv("DROID_VOLUME");
    if (bv) st->volume_pct = atoi(bv) < 0 ? 0 : (atoi(bv) > 100 ? 100 : atoi(bv));

    int v;
    static const char *cap_paths[] = {
        "/sys/class/power_supply/BAT0/capacity", "/sys/class/power_supply/battery/capacity",
        "/sys/class/power_supply/ADP1/capacity", NULL };
    for (int i = 0; cap_paths[i]; i++) if (!read_int_file(cap_paths[i], &v)) { st->battery_pct = v; break; }
    char buf[64] = "";
    if (!read_str_file("/sys/class/power_supply/BAT0/status", buf, sizeof buf) ||
        !read_str_file("/sys/class/power_supply/battery/status", buf, sizeof buf))
        st->charging = (strstr(buf, "Charg") || strstr(buf, "charg") || strstr(buf, "Full")) ? 1 : 0;
    if (read_int_file("/sys/class/power_supply/BAT0/voltage_now", &v)) v = 0;
    st->rotation = 0;

    /* reseau : ConnectivityManager expose un fichier d'etat ecrit par le widget
     * de statut du shell (evite de lire /sys depuis chaque client)            */
    FILE *f = fopen("/run/droid/state", "r");
    if (f) {
        char ln[128];
        while (fgets(ln, sizeof ln, f)) {
            if (!strncmp(ln, "wifi=", 5)) st->wifi_on = atoi(ln + 5);
            else if (!strncmp(ln, "bt=", 3)) st->bt_on = atoi(ln + 3);
            else if (!strncmp(ln, "dnd=", 4)) st->dnd_on = atoi(ln + 4);
            else if (!strncmp(ln, "hotspot=", 8)) st->hotspot_on = atoi(ln + 8);
            else if (!strncmp(ln, "airplane=", 9)) st->airplane = atoi(ln + 9);
            else if (!strncmp(ln, "dbm=", 4)) st->wifi_dbm = atoi(ln + 4);
        }
        fclose(f);
    }
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);
    const char *ft = getenv("DROID_TIME");           /* scenes deterministes    */
    if (ft && *ft) snprintf(st->time, sizeof st->time, "%s", ft);
    else snprintf(st->time, sizeof st->time, "%d:%02d", tm.tm_hour, tm.tm_min);
    static const char *jours[] = { "dimanche", "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi" };
    static const char *mois[]  = { "janvier", "février", "mars", "avril", "mai", "juin", "juillet",
                                   "août", "septembre", "octobre", "novembre", "décembre" };
    const char *fd = getenv("DROID_DATE");
    if (fd && *fd) snprintf(st->date, sizeof st->date, "%s", fd);
    else snprintf(st->date, sizeof st->date, "%s %d %s", jours[tm.tm_wday], tm.tm_mday, mois[tm.tm_mon]);
    if (read_str_file("/var/lib/droid/carrier", st->carrier, sizeof st->carrier) || !*st->carrier)
        snprintf(st->carrier, sizeof st->carrier, "Free");
    if (read_str_file("/var/lib/droid/user", st->user, sizeof st->user) || !*st->user)
        snprintf(st->user, sizeof st->user, "Droid");
    (void)now;
}
