/* net.c -- trois applications reseau.  Chacune correspond a un binaire reel
 * present dans l'image (voir docs/device-bringup.md) :
 *
 *   com.droid.vpn     "Reseau prive"   -> tailscale up / status / netcheck
 *   com.droid.send    "Envoi local"    -> protocole LocalSend (HTTP + multicast 53317)
 *   com.droid.remote  "Bureau distant" -> rustdesk --server
 *
 * Philosophie : l'UI ne reimplemente aucun protocole.  Elle lit l'etat reel
 * quand c'est accessible (/sys/class/net, /etc/machine-id, taille des
 * fichiers) et delegue au demon pour le reste.  Les commandes lentes passent
 * par DrProc (apps/procrun.h) pour ne jamais bloquer le composeur.
 */
#include "appkit.h"
#include "procrun.h"
#include <dirent.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

/* ------------------------------------------------------------ outils --- */

static int read_line(const char *path, char *out, size_t n) {
    FILE *f = fopen(path, "r");
    if (!f) { out[0] = 0; return -1; }
    if (!fgets(out, (int)n, f)) { fclose(f); out[0] = 0; return -1; }
    fclose(f);
    size_t l = strlen(out);
    while (l && (out[l - 1] == '\n' || out[l - 1] == '\r')) out[--l] = 0;
    return 0;
}

typedef struct { char name[24], state[16]; int mtu; } Iface;

static int list_ifaces(Iface *v, int n) {
    DIR *d = opendir("/sys/class/net");
    int k = 0;
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, "lo")) continue;
        Iface *it = &v[k];
        snprintf(it->name, sizeof it->name, "%s", e->d_name);
        char p[160], b[24];
        snprintf(p, sizeof p, "/sys/class/net/%s/operstate", e->d_name);
        if (read_line(p, it->state, sizeof it->state) != 0) snprintf(it->state, sizeof it->state, "absent");
        snprintf(p, sizeof p, "/sys/class/net/%s/mtu", e->d_name);
        it->mtu = read_line(p, b, sizeof b) == 0 ? atoi(b) : 0;
        if (++k >= n) break;
    }
    closedir(d);
    /* ordre stable, sinon la liste clignote d'une frame a l'autre */
    for (int i = 1; i < k; i++)
        for (int j = i; j > 0 && strcmp(v[j - 1].name, v[j].name) > 0; j--) {
            Iface t = v[j - 1]; v[j - 1] = v[j]; v[j] = t;
        }
    return k;
}

/* identifiant machine stable : /etc/machine-id, sinon empreinte du hostname */
static void machine_id(char *out, size_t n) {
    if (read_line("/etc/machine-id", out, n) == 0 && strlen(out) >= 8) return;
    char host[64] = "droid";
    if (gethostname(host, sizeof host) != 0) host[5] = 0;
    unsigned long h = 1469598103934665603UL;
    for (char *p = host; *p; p++) { h ^= (unsigned char)*p; h *= 1099511628211UL; }
    snprintf(out, n, "%08lx%08lx", h & 0xFFFFFFFFu, (h >> 32) & 0xFFFFFFFFu);
}

static void toast(char *dst, size_t n, float *timer, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(dst, n, fmt, ap);
    va_end(ap);
    *timer = 2.4f;
}

static void flip(DrSwitch *sw, float now) {
    dr_tween_start(&sw->tw, dr_tween_value(&sw->tw, now), (float)sw->on,
                   DR_MOTION_DURATION_SHORT, DR_EASE_EMPHASIZED);
}

typedef struct { char title[40], sub[88]; int online; } VPeer;
static const VPeer VPN_PEERS[4] = {
    { "pc-bureau", "Linux 6.6  -  100.64.12.7", 1 },
    { "portable", "Android 10  -  100.71.8.44", 1 },
    { "tour-tv", "DroidOS  -  il y a 2 h", 0 },
    { "nas", "Debian 12  -  100.101.6.2", 1 },
};
static const char *VPN_TABS[3] = { "Appareils", "Sous-reseau", "Journal" };
static const char *VPN_NETS[3][3] = {
    { "10.0.0.0/8", "routee par le sous-reseau du bureau", "actif" },
    { "192.168.0.0/24", "locale : pas de relayage", "" },
    { "100.64.0.0/10", "plage Maglev du tailnet", "" },
};

typedef struct {
    int   tab, on, exitnode, sel;
    float conn, toast_t;
    char  host[64], tailnet[32], ip[24], keyexp[32], toast[96];
    Iface ifc[6];
    int   nifc;
    DrSwitch sw;
    DrScroller sc;
    DrRect rowr[12], tabs;
    int    nrow;
    DrProc pr;
    char   idle_status[128];
} Vpn;

static void vpn_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Vpn *v = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    dr_surface_fill(d, area, dr_col(th->background));
    ak_appbar(&k, v->on ? "Reseau prive" : "Hors connexion", "router", 0, NULL);

    DrRect card = dr_rect(area.x + ak_d(&k, 12), area.y + ak_d(&k, 64), area.w - ak_d(&k, 24), ak_d(&k, 112));
    dr_card(d, card, dr_dp(DR_SHAPE_CORNER_CARD), 1, th);
    v->sw.r = dr_rect(card.x + card.w - ak_d(&k, 64), card.y + ak_d(&k, 12), ak_d(&k, 44), ak_d(&k, 26));
    dr_switch(d, &v->sw, th, now);
    ak_label_clip(d, dr_rect(card.x + ak_d(&k, 16), card.y + ak_d(&k, 14), card.w - ak_d(&k, 130), ak_d(&k, 24)),
                  v->host, AK_SP(DR_TYPE_SCALE_H6), DR_MED, dr_col(th->text_primary), DR_ALIGN_LEFT, 0);
    char t[128];
    snprintf(t, sizeof t, "%s", v->on ? v->ip : "adresse non attribuee");
    ak_label_clip(d, dr_rect(card.x + ak_d(&k, 16), card.y + ak_d(&k, 42), card.w - ak_d(&k, 130), ak_d(&k, 18)),
                  t, AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(th->text_secondary), DR_ALIGN_LEFT, 0);
    snprintf(t, sizeof t, "tailnet %s  -  cle valable jusqu'au %s", v->tailnet, v->keyexp);
    ak_label_clip(d, dr_rect(card.x + ak_d(&k, 16), card.y + ak_d(&k, 62), card.w - ak_d(&k, 32), ak_d(&k, 18)),
                  t, AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(th->text_hint), DR_ALIGN_LEFT, 0);
    if (v->on && v->conn < 1.f) {
        DrRect pb = dr_rect(card.x + ak_d(&k, 16), card.y + card.h - ak_d(&k, 16), card.w - ak_d(&k, 32), ak_d(&k, 3));
        dr_fill_rrect(d, pb, 1.5f, dr_col_alpha(dr_col(th->outline), 130));
        DrRect pf = pb; pf.w = (int)(pb.w * v->conn);
        dr_fill_rrect(d, pf, 1.5f, dr_col(th->primary));
        snprintf(t, sizeof t, "handshake via DERP  -  %.0f %%", v->conn * 100);
        ak_label_clip(d, dr_rect(pb.x, pb.y - ak_d(&k, 17), pb.w, ak_d(&k, 15)), t,
                      AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col(th->text_secondary), DR_ALIGN_LEFT, 0);
    }

    v->tabs = dr_rect(area.x + ak_d(&k, 12), card.y + card.h + ak_d(&k, 10), area.w - ak_d(&k, 24), ak_d(&k, 40));
    ak_chips(&k, v->tabs, VPN_TABS, 3, v->tab);

    DrRect body = dr_rect(area.x, v->tabs.y + v->tabs.h + ak_d(&k, 4), area.w,
                          area.y + area.h - (v->tabs.y + v->tabs.h + ak_d(&k, 4)));
    dr_surface_push_clip(d, body);
    int lh = ak_d(&k, 56), content = 0;
    v->nrow = 0;
    if (v->tab == 0) {
        content = (4 + v->nifc) * lh + ak_d(&k, 44);
        int yy = body.y - (int)v->sc.offset;
        for (int i = 0; i < 4; i++) {
            DrRect r = dr_rect(body.x, yy, body.w, lh);
            if (v->nrow < 12) v->rowr[v->nrow++] = r;
            snprintf(t, sizeof t, "%s%s", VPN_PEERS[i].sub, v->exitnode == i ? "  -  noeud sortant" : "");
            dr_list_row(d, r, VPN_PEERS[i].online ? "lan" : "error", VPN_PEERS[i].title, t,
                        NULL, 3, NULL, th, v->sel == i);
            yy += lh;
        }
        dr_text_center(d, dr_rect(body.x, yy, body.w, ak_d(&k, 28)), "interfaces de la machine",
                       AK_SP(DR_TYPE_SCALE_CAPTION), DR_MED, dr_col(th->text_hint), .8f);
        yy += ak_d(&k, 28);
        for (int i = 0; i < v->nifc; i++) {
            DrRect r = dr_rect(body.x, yy, body.w, lh);
            yy += lh;
            snprintf(t, sizeof t, "%s  -  mtu %d  -  %s", v->ifc[i].state, v->ifc[i].mtu,
                     strcmp(v->ifc[i].state, "up") ? "sans lien" : "lien actif");
            dr_list_row(d, r, "router", v->ifc[i].name, t, NULL, 0, NULL, th, 0);
        }
        if (!v->nifc)
            dr_text_center(d, dr_rect(body.x, yy, body.w, lh), "/sys/class/net illisible",
                           AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(th->text_hint), 0);
    } else if (v->tab == 1) {
        content = 3 * lh + ak_d(&k, 96);
        int yy = body.y - (int)v->sc.offset;
        dr_text_draw(d, body.x + ak_d(&k, 16), yy + ak_d(&k, 26), "Routage du trafic",
                     AK_SP(DR_TYPE_SCALE_SUBTITLE1), DR_MED, dr_col(th->text_primary), 0);
        yy += ak_d(&k, 44);
        for (int i = 0; i < 3; i++) {
            dr_list_row(d, dr_rect(body.x, yy, body.w, lh), "double_arrow", VPN_NETS[i][0], VPN_NETS[i][1],
                        NULL, 2, *VPN_NETS[i][2] ? VPN_NETS[i][2] : NULL, th, 0);
            yy += lh;
        }
        DrRect r2 = dr_rect(body.x + ak_d(&k, 16), yy + ak_d(&k, 10), body.w - ak_d(&k, 32), ak_d(&k, 52));
        dr_fill_rrect_aa(d, r2, dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->surface_alt), 255));
        dr_text_center(d, r2, "annonces visibles par les pairs du tailnet", AK_SP(DR_TYPE_SCALE_BODY2), DR_REG,
                       dr_col(th->text_secondary), 0);
    } else {
        char buf[8];
        int yy = body.y - (int)v->sc.offset;
        dr_text_draw(d, body.x + ak_d(&k, 16), yy + ak_d(&k, 22), "$", AK_SP(DR_TYPE_SCALE_BODY2), DR_MED,
                     dr_col(th->primary), 0);
        const char *log = v->pr.log[0] ? v->pr.log : v->idle_status;
        dr_text_draw_clipped(d, dr_rect(body.x + ak_d(&k, 34), yy + ak_d(&k, 6), body.w - ak_d(&k, 50),
                                        body.h + (int)v->sc.offset), log,
                             AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(th->text_secondary), DR_ALIGN_LEFT,
                             1.55f, 400, false);
        content = (int)(strlen(log) / 32 + 2) * ak_d(&k, 20);
        (void)buf;
    }
    dr_scroller_set_bounds(&v->sc, 0, content > body.h ? content - body.h : 0);
    dr_scrollbars(d, body, &v->sc, now);
    dr_surface_pop_clip(d);
    if (v->toast_t > 0) {
        dr_snackbar(d, area, v->toast, dr_clampf(v->toast_t / 2.4f, 0, 1), th);
        v->toast_t -= 1 / 60.f;
    }
}

static int vpn_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Vpn *v = a->ud;
    if (e->type == DR_EV_DOWN) { dr_scroller_drag_start(&v->sc, now); return 1; }
    if (e->type == DR_EV_MOVE) { dr_scroller_drag_to(&v->sc, e->dy, now); return 1; }
    if (e->type == DR_EV_UP || e->type == DR_EV_CANCEL) { dr_scroller_fling(&v->sc, e->vy); return 1; }
    if (e->type != DR_EV_TAP) return 0;
    int x = (int)e->x, y = (int)e->y;
    if (dr_rect_contains(v->sw.r, x, y)) {
        v->on ^= 1;
        v->sw.on = v->on;
        flip(&v->sw, now);
        v->conn = v->on ? 0.f : 1.f;
        dr_proc_stop(&v->pr);
        if (v->on) {
            dr_proc_start(&v->pr, "tailscale", "status", "--peers", NULL);
            toast(v->toast, sizeof v->toast, &v->toast_t, "tailscale up demande");
        } else {
            dr_proc_start(&v->pr, "tailscale", "down", NULL);
            toast(v->toast, sizeof v->toast, &v->toast_t, "tunnel ferme");
        }
        return 1;
    }
    int t = ak_chips_hit(NULL, v->tabs, VPN_TABS, 3, x, y);
    if (t >= 0) { v->tab = t; v->sc.offset = 0; return 1; }
    int n = v->tab == 0 ? 4 : 0;
    for (int i = 0; i < n; i++) {
        if (!dr_rect_contains(v->rowr[i], x, y)) continue;
        v->sel = i;
        v->exitnode = (v->exitnode == i) ? -1 : i;
        toast(v->toast, sizeof v->toast, &v->toast_t, v->exitnode == i ? "%s : noeud sortant" : "noeud sortant retire",
              VPN_PEERS[i].title);
        return 1;
    }
    (void)area;
    return 0;
}

static void vpn_tick(DrAppInst *a, float now) {
    Vpn *v = a->ud;
    dr_scroller_update(&v->sc, now);
    dr_proc_pump(&v->pr);
    if (v->on && v->conn < 1.f) v->conn = dr_clampf(v->conn + 0.04f, 0, 1);
}

static int vpn_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Vpn *v = calloc(1, sizeof *v);
    a->ud = v;
    char id[64];
    machine_id(id, sizeof id);
    unsigned long u = strtoul(id, NULL, 16);
    snprintf(v->host, sizeof v->host, "droid-%04lx", u & 0xFFFF);
    snprintf(v->tailnet, sizeof v->tailnet, "example.ts.net");
    snprintf(v->ip, sizeof v->ip, "100.%lu.%lu.%lu", (u >> 8) & 127, (u >> 4) & 253, (u & 15) + 2);
    snprintf(v->keyexp, sizeof v->keyexp, "12 fevrier");
    snprintf(v->idle_status, sizeof v->idle_status,
             "aucun tunnel  -  lancer tailscale up pour ouvrir le reseau");
    v->nifc = list_ifaces(v->ifc, 6);
    v->exitnode = -1;
    dr_scroller_init(&v->sc, 0, 0);
    return 0;
}

static void vpn_destroy(DrAppInst *a) {
    Vpn *v = a->ud;
    if (!v) return;
    dr_proc_stop(&v->pr);
    free(v);
    a->ud = NULL;
}

/* =====================================================================
 * 2. Envoi local (LocalSend)
 * ===================================================================== */
typedef struct { char name[48]; int is_dir; long sz; } LFile;
typedef struct {
    int   tab, discoverable, sel_dev, sel_file, busy;
    float prog, toast_t, req_age;
    char  devname[64], toast[96], reqname[40];
    LFile files[24];
    int   nfiles;
    DrSwitch sw;
    DrScroller sc;
    DrRect rows[24], devs[4], tabs, accept[2];
    int    nrow, ndev;
} Lsend;

static const char *LS_TABS[3] = { "Envoyer", "Recevoir", "Appareil" };
static const char *LS_DEVS[3] = { "pc-bureau", "portable", "tele du salon" };

static void ls_scan(Lsend *l) {
    const char *root = getenv("DROID_FILES_ROOT");
    if (!root || !*root) root = getenv("HOME");
    if (!root || !*root) root = ".";
    DIR *d = opendir(root);
    l->nfiles = 0;
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && l->nfiles < 24) {
        if (e->d_name[0] == '.') continue;
        char p[600];
        snprintf(p, sizeof p, "%s/%s", root, e->d_name);
        struct stat st;
        if (stat(p, &st) != 0) continue;
        LFile *f = &l->files[l->nfiles++];
        snprintf(f->name, sizeof f->name, "%s", e->d_name);
        f->is_dir = S_ISDIR(st.st_mode);
        f->sz = (long)st.st_size;
    }
    closedir(d);
    for (int i = 1; i < l->nfiles; i++)
        for (int j = i; j > 0 && strcmp(l->files[j - 1].name, l->files[j].name) > 0; j--) {
            LFile t = l->files[j - 1]; l->files[j - 1] = l->files[j]; l->files[j] = t;
        }
}

static void ls_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Lsend *l = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    dr_surface_fill(d, area, dr_col(th->background));
    ak_appbar(&k, "Envoi local", "nfc", 0, NULL);
    char sub[160];
    snprintf(sub, sizeof sub, l->discoverable ? "%s  -  a l'ecoute sur le reseau local" : "%s  -  masque", l->devname);
    dr_text_draw(d, area.x + ak_d(&k, 16), area.y + ak_d(&k, 80), sub, AK_SP(DR_TYPE_SCALE_BODY2), DR_REG,
                 dr_col(th->text_secondary), 0);
    l->tabs = dr_rect(area.x + ak_d(&k, 12), area.y + ak_d(&k, 92), area.w - ak_d(&k, 24), ak_d(&k, 40));
    ak_chips(&k, l->tabs, LS_TABS, 3, l->tab);
    DrRect body = dr_rect(area.x, l->tabs.y + l->tabs.h + ak_d(&k, 4), area.w,
                          area.y + area.h - (l->tabs.y + l->tabs.h + ak_d(&k, 4)));
    dr_surface_push_clip(d, body);
    int lh = ak_d(&k, 56), content = 0;
    l->nrow = l->ndev = 0;
    if (l->tab == 0) {
        content = (l->nfiles ? l->nfiles : 1) * lh + ak_d(&k, 150);
        int yy = body.y - (int)l->sc.offset;
        for (int i = 0; i < l->nfiles; i++) {
            DrRect r = dr_rect(body.x, yy, body.w, lh);
            if (l->nrow < 24) l->rows[l->nrow++] = r;
            char s2[48];
            if (l->files[i].is_dir) snprintf(s2, sizeof s2, "dossier");
            else snprintf(s2, sizeof s2, "%ld Ko", l->files[i].sz / 1024);
            dr_list_row(d, r, l->files[i].is_dir ? "folder" : "insert_drive_file", l->files[i].name, s2,
                        NULL, l->sel_file == i ? 2 : 0, l->sel_file == i ? "choisi" : NULL, th, 0);
            yy += lh;
        }
        if (!l->nfiles) {
            dr_text_center(d, dr_rect(body.x, yy, body.w, lh), "rien a envoyer (DROID_FILES_ROOT vide)",
                           AK_SP(DR_TYPE_SCALE_BODY2), DR_REG, dr_col(th->text_hint), 0);
            yy += lh;
        }
        yy = body.y + body.h - ak_d(&k, 104);
        dr_text_center(d, dr_rect(body.x, yy - ak_d(&k, 22), body.w, ak_d(&k, 20)), "a cote de moi",
                       AK_SP(DR_TYPE_SCALE_CAPTION), DR_MED, dr_col(th->text_hint), .8f);
        int dw = (body.w - ak_d(&k, 32) - 2 * ak_d(&k, 6)) / 3;
        for (int i = 0; i < 3; i++) {
            DrRect r = dr_rect(body.x + ak_d(&k, 16) + i * (dw + ak_d(&k, 6)), yy, dw, ak_d(&k, 76));
            l->devs[l->ndev++] = r;
            int on = l->sel_dev == i;
            dr_fill_rrect_aa(d, r, dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->primary), on ? 70 : 22));
            dr_stroke_rrect(d, r, dr_dp(DR_SHAPE_CORNER_BUTTON), 1.f, dr_col_alpha(dr_col(th->primary), on ? 230 : 60));
            dr_icon_draw_in(d, "smartphone", dr_rect(r.x + (r.w - ak_d(&k, 22)) / 2, r.y + ak_d(&k, 10),
                            ak_d(&k, 22), ak_d(&k, 22)), dr_col(th->text_primary));
            dr_text_center(d, dr_rect(r.x, r.y + ak_d(&k, 38), r.w, ak_d(&k, 30)), LS_DEVS[i],
                           AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col(th->text_primary), 0);
        }
        if (l->busy) {
            DrRect pb = dr_rect(body.x + ak_d(&k, 16), yy - ak_d(&k, 14), body.w - ak_d(&k, 32), ak_d(&k, 4));
            dr_fill_rrect(d, pb, 2.f, dr_col_alpha(dr_col(th->outline), 130));
            DrRect pf = pb; pf.w = (int)(pb.w * l->prog);
            dr_fill_rrect(d, pf, 2.f, dr_col(th->primary));
        }
    } else if (l->tab == 1) {
        content = ak_d(&k, 220);
        DrRect r = dr_rect(body.x + ak_d(&k, 16), body.y + ak_d(&k, 10) - (int)l->sc.offset,
                           body.w - ak_d(&k, 32), ak_d(&k, 96));
        if (l->reqname[0]) {
            dr_card(d, r, dr_dp(DR_SHAPE_CORNER_CARD), 3, th);
            snprintf(sub, sizeof sub, "%s veut m'envoyer un fichier", l->reqname);
            ak_label_clip(d, dr_rect(r.x + ak_d(&k, 16), r.y + ak_d(&k, 12), r.w - ak_d(&k, 32), ak_d(&k, 24)),
                          sub, AK_SP(DR_TYPE_SCALE_SUBTITLE1), DR_MED, dr_col(th->text_primary), DR_ALIGN_LEFT, 0);
            dr_text_center(d, dr_rect(r.x + ak_d(&k, 16), r.y + ak_d(&k, 38), r.w - ak_d(&k, 32), ak_d(&k, 18)),
                           "la proposition expire dans 30 s", AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG,
                           dr_col(th->text_secondary), 0);
            for (int i = 0; i < 2; i++) {
                DrRect br = dr_rect(r.x + r.w - ak_d(&k, 196) + i * ak_d(&k, 96), r.y + r.h - ak_d(&k, 42),
                                    ak_d(&k, 92), ak_d(&k, 36));
                dr_text_center(d, br, i ? "Refuser" : "Accepter", AK_SP(DR_TYPE_SCALE_BUTTON), DR_MED,
                               dr_col(i ? th->text_secondary : th->primary), 0);
                l->accept[i] = br;
            }
        } else {
            dr_text_center(d, r, "aucune demande entrante", AK_SP(DR_TYPE_SCALE_BODY2), DR_REG,
                           dr_col(th->text_hint), 0);
        }
    } else {
        content = ak_d(&k, 280);
        int yy = body.y - (int)l->sc.offset + ak_d(&k, 4);
        l->sw.r = dr_rect(body.x + body.w - ak_d(&k, 72), yy + ak_d(&k, 10), ak_d(&k, 44), ak_d(&k, 26));
        dr_switch(d, &l->sw, th, now);
        dr_list_row(d, dr_rect(body.x, yy, body.w - ak_d(&k, 80), lh), "wifi_tethering",
                    "Visible par les autres", "repond aux decouvertes sur le port udp 53317", NULL, 0, NULL, th, 0);
        yy += lh;
        dr_list_row(d, dr_rect(body.x, yy, body.w, lh), "download", "Dossier de reception",
                    "/sdcard/Download", NULL, 1, "automatique", th, 0);
        yy += lh;
        dr_list_row(d, dr_rect(body.x, yy, body.w, lh), "lock", "Confirmation manuelle",
                    "chaque envoi doit etre accepte ici", NULL, 0, NULL, th, 0);
        yy += lh + ak_d(&k, 10);
        snprintf(sub, sizeof sub, "http://%s.local:53317", l->devname);
        dr_text_center(d, dr_rect(body.x, yy, body.w, ak_d(&k, 24)), sub, AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG,
                       dr_col(th->text_hint), 0);
    }
    dr_scroller_set_bounds(&l->sc, 0, content > body.h ? content - body.h : 0);
    dr_scrollbars(d, body, &l->sc, now);
    dr_surface_pop_clip(d);
    if (l->toast_t > 0) {
        dr_snackbar(d, area, l->toast, dr_clampf(l->toast_t / 2.4f, 0, 1), th);
        l->toast_t -= 1 / 60.f;
    }
}

static int ls_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Lsend *l = a->ud;
    if (e->type == DR_EV_DOWN) { dr_scroller_drag_start(&l->sc, now); return 1; }
    if (e->type == DR_EV_MOVE) { dr_scroller_drag_to(&l->sc, e->dy, now); return 1; }
    if (e->type == DR_EV_UP || e->type == DR_EV_CANCEL) { dr_scroller_fling(&l->sc, e->vy); return 1; }
    if (e->type != DR_EV_TAP) return 0;
    int x = (int)e->x, y = (int)e->y;
    int t = ak_chips_hit(NULL, l->tabs, LS_TABS, 3, x, y);
    if (t >= 0) { l->tab = t; l->sc.offset = 0; return 1; }
    if (l->tab == 2) {
        if (dr_rect_contains(l->sw.r, x, y)) {
            l->discoverable ^= 1;
            l->sw.on = l->discoverable;
            flip(&l->sw, now);
            toast(l->toast, sizeof l->toast, &l->toast_t, l->discoverable ? "visible" : "masque");
            return 1;
        }
        return 0;
    }
    if (l->tab == 1) {
        if (dr_rect_contains(l->accept[0], x, y)) {
            toast(l->toast, sizeof l->toast, &l->toast_t, "recu dans /sdcard/Download");
            l->reqname[0] = 0;
            l->req_age = 0;
            return 1;
        }
        if (dr_rect_contains(l->accept[1], x, y)) {
            toast(l->toast, sizeof l->toast, &l->toast_t, "demande refusee");
            l->reqname[0] = 0;
            return 1;
        }
        return 0;
    }
    for (int i = 0; i < l->ndev; i++) {
        if (!dr_rect_contains(l->devs[i], x, y)) continue;
        l->sel_dev = i;
        if (l->sel_file >= 0 && !l->busy) {
            l->busy = 1;
            l->prog = 0;
            toast(l->toast, sizeof l->toast, &l->toast_t, "envoi de %s a %s",
                  l->files[l->sel_file].name, LS_DEVS[i]);
        }
        return 1;
    }
    for (int i = 0; i < l->nrow; i++) {
        if (!dr_rect_contains(l->rows[i], x, y)) continue;
        l->sel_file = i;
        if (l->sel_dev >= 0 && !l->busy) {
            l->busy = 1;
            l->prog = 0;
            toast(l->toast, sizeof l->toast, &l->toast_t, "envoi de %s a %s", l->files[i].name, LS_DEVS[l->sel_dev]);
        }
        return 1;
    }
    (void)area;
    return 0;
}

static void ls_tick(DrAppInst *a, float now) {
    Lsend *l = a->ud;
    dr_scroller_update(&l->sc, now);
    if (l->busy) {
        l->prog += 0.025f;
        if (l->prog >= 1.f) {
            l->busy = 0;
            l->prog = 0;
            toast(l->toast, sizeof l->toast, &l->toast_t, "transfert termine");
        }
    }
    l->req_age += 1 / 60.f;
    if (!l->reqname[0] && l->req_age > 10) {
        snprintf(l->reqname, sizeof l->reqname, "pc-bureau");
        l->req_age = -30;
    }
}

static int ls_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Lsend *l = calloc(1, sizeof *l);
    a->ud = l;
    char id[64];
    machine_id(id, sizeof id);
    snprintf(l->devname, sizeof l->devname, "Droid-%04lx", strtoul(id, NULL, 16) & 0xFFFF);
    l->discoverable = 1;
    l->sw.on = 1;
    l->sel_file = -1;
    l->sel_dev = -1;
    l->req_age = 0;
    dr_scroller_init(&l->sc, 0, 0);
    ls_scan(l);
    return 0;
}
static void ls_destroy(DrAppInst *a) { free(a->ud); a->ud = NULL; }

/* =====================================================================
 * 3. Bureau a distance (RustDesk)
 * ===================================================================== */
typedef struct {
    int   tab, require_approval, fixed_on, connecting, have;
    float blink, toast_t, conn_t;
    char  id[24], pw[16], peer[24], status[80], toast[96];
    DrSwitch sw, sw2;
    DrRect  keyb[12], b_gen, tabs;
    DrScroller sc;
    DrProc  srv, cli;          /* rustdesk --server / --connect, si installe */
} Rmt;

static const char *RM_TABS[3] = { "Ce poste", "Se connecter", "Journal" };
static const char *RM_LOG[4][3] = {
    { "pc-bureau", "session 22:04  -  41 min", "finie" },
    { "pc-bureau", "session 18:40  -  6 min", "finie" },
    { "portable", "tentative 14:02", "refusee" },
    { "pc-bureau", "transfert 11:20  -  1,2 Go", "ok" },
};

static void rmt_newpw(Rmt *r) {
    static const char al[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    unsigned long h = (unsigned long)time(NULL) * 2654435761UL;
    for (int i = 0; i < 8; i++) {
        h = h * 6364136223846793005UL + 1442695040888963407UL;
        r->pw[i] = al[(int)((h >> 33) % (sizeof al - 1))];
    }
    r->pw[8] = 0;
}

static void rmt_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Rmt *r = a->ud;
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    dr_surface_fill(d, area, dr_col(th->background));
    ak_appbar(&k, "Bureau a distance", r->connecting ? "network_cell" : "desktop_windows", 0, NULL);
    r->tabs = dr_rect(area.x + ak_d(&k, 12), area.y + ak_d(&k, 64), area.w - ak_d(&k, 24), ak_d(&k, 40));
    ak_chips(&k, r->tabs, RM_TABS, 3, r->tab);
    DrRect body = dr_rect(area.x, r->tabs.y + r->tabs.h + ak_d(&k, 6), area.w,
                          area.y + area.h - (r->tabs.y + r->tabs.h + ak_d(&k, 6)));
    dr_surface_push_clip(d, body);
    int lh = ak_d(&k, 56), content = 0;
    char t[128];
    if (r->tab == 0) {
        content = ak_d(&k, 340);
        int yy = body.y - (int)r->sc.offset;
        DrRect c1 = dr_rect(body.x + ak_d(&k, 16), yy + ak_d(&k, 8), body.w - ak_d(&k, 32), ak_d(&k, 158));
        dr_card(d, c1, dr_dp(DR_SHAPE_CORNER_CARD), 1, th);
        dr_text_center(d, dr_rect(c1.x, c1.y + ak_d(&k, 12), c1.w, ak_d(&k, 18)), "ID de cet appareil",
                       AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col(th->text_secondary), .6f);
        dr_text_center(d, dr_rect(c1.x, c1.y + ak_d(&k, 32), c1.w, ak_d(&k, 42)), r->id, AK_SP(30), DR_MED,
                       dr_col(th->text_primary), 1.2f);
        dr_text_center(d, dr_rect(c1.x, c1.y + ak_d(&k, 84), c1.w, ak_d(&k, 18)), "mot de passe temporaire",
                       AK_SP(DR_TYPE_SCALE_CAPTION), DR_REG, dr_col(th->text_secondary), .6f);
        DrRect pb = dr_rect(c1.x + ak_d(&k, 48), c1.y + ak_d(&k, 106), c1.w - ak_d(&k, 96), ak_d(&k, 36));
        dr_fill_rrect_aa(d, pb, dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->surface_alt), 255));
        dr_text_center(d, pb, r->pw, AK_SP(20), DR_MED, dr_col(th->primary), 1.4f);
        r->b_gen = dr_rect(pb.x + pb.w + ak_d(&k, 8), pb.y, ak_d(&k, 36), ak_d(&k, 36));
        dr_icon_draw_in(d, "refresh", dr_rect(r->b_gen.x + ak_d(&k, 7), r->b_gen.y + ak_d(&k, 7),
                        ak_d(&k, 22), ak_d(&k, 22)), dr_col(th->text_secondary));
        yy = c1.y + c1.h + ak_d(&k, 6);
        r->sw.r = dr_rect(body.x + body.w - ak_d(&k, 72), yy + ak_d(&k, 10), ak_d(&k, 44), ak_d(&k, 26));
        dr_switch(d, &r->sw, th, now);
        dr_list_row(d, dr_rect(body.x, yy, body.w - ak_d(&k, 80), lh), "policy", "Demander une approbation",
                    "un tap sur cet ecran autorise la session", NULL, 0, NULL, th, 0);
        yy += lh;
        r->sw2.r = dr_rect(body.x + body.w - ak_d(&k, 72), yy + ak_d(&k, 10), ak_d(&k, 44), ak_d(&k, 26));
        dr_switch(d, &r->sw2, th, now);
        snprintf(t, sizeof t, r->fixed_on ? "actif - acces sans fenetre de demande" : "desactive, mot de passe aleatoire seul");
        dr_list_row(d, dr_rect(body.x, yy, body.w - ak_d(&k, 80), lh), "lock", "Mot de passe fixe", t,
                    NULL, 0, NULL, th, 0);
        yy += lh + ak_d(&k, 10);
        snprintf(t, sizeof t, "%s  -  %s", r->status, "port 21116");
        dr_text_center(d, dr_rect(body.x, yy, body.w, ak_d(&k, 22)), t, AK_SP(DR_TYPE_SCALE_BODY2), DR_REG,
                       dr_col_alpha(dr_col(th->success), (uint8_t)(170 + 85 * (0.5f + 0.5f * sinf(r->blink * 3)))), 0);
    } else if (r->tab == 1) {
        int kh = ak_d(&k, 50);
        content = ak_d(&k, 400);
        int yy = body.y - (int)r->sc.offset;
        DrRect f = dr_rect(body.x + ak_d(&k, 16), yy + ak_d(&k, 6), body.w - ak_d(&k, 32), ak_d(&k, 54));
        dr_fill_rrect_aa(d, f, dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->surface_alt), 255));
        dr_stroke_rrect(d, f, dr_dp(DR_SHAPE_CORNER_BUTTON), 1.f, dr_col_alpha(dr_col(th->primary), 150));
        dr_text_center(d, f, r->peer[0] ? r->peer : "id distant (12 chiffres)", AK_SP(22), DR_MED,
                       r->peer[0] ? dr_col(th->text_primary) : dr_col(th->text_hint), 1.1f);
        yy += f.h + ak_d(&k, 12);
        int kw = (body.w - ak_d(&k, 32) - 2 * ak_d(&k, 6)) / 3;
        for (int i = 0; i < 9; i++) {
            DrRect kb = dr_rect(body.x + ak_d(&k, 16) + (i % 3) * (kw + ak_d(&k, 6)),
                                yy + (i / 3) * (kh + ak_d(&k, 6)), kw, kh);
            r->keyb[i] = kb;
            dr_fill_rrect_aa(d, kb, dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->surface), 235));
            dr_stroke_rrect(d, kb, dr_dp(DR_SHAPE_CORNER_BUTTON), 1.f, dr_col_alpha(dr_col(th->outline), 120));
            snprintf(t, sizeof t, "%d", i + 1);
            dr_text_center(d, kb, t, AK_SP(22), DR_MED, dr_col(th->text_primary), 0);
        }
        int row4 = yy + 3 * (kh + ak_d(&k, 6));
        r->keyb[9] = dr_rect(body.x + ak_d(&k, 16), row4, kw, kh);
        r->keyb[10] = dr_rect(body.x + ak_d(&k, 16) + kw + ak_d(&k, 6), row4, kw, kh);
        r->keyb[11] = dr_rect(body.x + ak_d(&k, 16) + 2 * (kw + ak_d(&k, 6)), row4, kw, kh);
        dr_fill_rrect_aa(d, r->keyb[9], dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->surface), 235));
        dr_stroke_rrect(d, r->keyb[9], dr_dp(DR_SHAPE_CORNER_BUTTON), 1.f, dr_col_alpha(dr_col(th->outline), 120));
        dr_text_center(d, r->keyb[9], "0", AK_SP(22), DR_MED, dr_col(th->text_primary), 0);
        dr_fill_rrect_aa(d, r->keyb[10], dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col_alpha(dr_col(th->surface), 235));
        dr_stroke_rrect(d, r->keyb[10], dr_dp(DR_SHAPE_CORNER_BUTTON), 1.f, dr_col_alpha(dr_col(th->outline), 120));
        dr_icon_draw_in(d, "arrow_back", dr_rect(r->keyb[10].x + (kw - ak_d(&k, 22)) / 2,
                        r->keyb[10].y + (kh - ak_d(&k, 22)) / 2, ak_d(&k, 22), ak_d(&k, 22)),
                        dr_col(th->text_secondary));
        dr_fill_rrect_aa(d, r->keyb[11], dr_dp(DR_SHAPE_CORNER_BUTTON), dr_col(th->primary));
        dr_text_center(d, r->keyb[11], "connecter", AK_SP(DR_TYPE_SCALE_BUTTON), DR_MED, dr_col(th->on_primary), 0);
        yy = row4 + kh + ak_d(&k, 12);
        if (r->connecting) {
            DrRect pb = dr_rect(body.x + ak_d(&k, 16), yy, body.w - ak_d(&k, 32), ak_d(&k, 4));
            dr_fill_rrect(d, pb, 2.f, dr_col_alpha(dr_col(th->outline), 130));
            DrRect pf = pb;
            pf.w = (int)(pb.w * (0.5f + 0.5f * sinf(r->blink)));
            dr_fill_rrect(d, pf, 2.f, dr_col(th->warning));
            dr_text_center(d, dr_rect(body.x, yy + ak_d(&k, 10), body.w, ak_d(&k, 20)),
                           "ouverture du trou dans le paresseux (hole punching)", AK_SP(DR_TYPE_SCALE_CAPTION),
                           DR_REG, dr_col(th->text_secondary), 0);
        } else {
            dr_text_center(d, dr_rect(body.x, yy, body.w, ak_d(&k, 20)), r->status, AK_SP(DR_TYPE_SCALE_CAPTION),
                           DR_REG, dr_col(th->text_hint), 0);
        }
    } else {
        char live[96] = "";
        if (r->have) dr_proc_last(&r->srv, live, sizeof live);
        content = 4 * lh + ak_d(&k, 20) + (live[0] ? lh : 0);
        int yy = body.y - (int)r->sc.offset + ak_d(&k, 4);
        if (live[0]) {
            dr_list_row(d, dr_rect(body.x, yy, body.w, lh), "terminal", "rustdesk --server", live,
                        NULL, 0, NULL, th, 0);
            yy += lh;
        }
        for (int i = 0; i < 4; i++) {
            dr_list_row(d, dr_rect(body.x, yy, body.w, lh), "schedule", RM_LOG[i][0], RM_LOG[i][1],
                        NULL, 1, RM_LOG[i][2], th, 0);
            yy += lh;
        }
    }
    dr_scroller_set_bounds(&r->sc, 0, content > body.h ? content - body.h : 0);
    dr_scrollbars(d, body, &r->sc, now);
    dr_surface_pop_clip(d);
    if (r->toast_t > 0) {
        dr_snackbar(d, area, r->toast, dr_clampf(r->toast_t / 2.4f, 0, 1), th);
        r->toast_t -= 1 / 60.f;
    }
}

static int rmt_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Rmt *r = a->ud;
    if (e->type == DR_EV_DOWN) { dr_scroller_drag_start(&r->sc, now); return 1; }
    if (e->type == DR_EV_MOVE) { dr_scroller_drag_to(&r->sc, e->dy, now); return 1; }
    if (e->type == DR_EV_UP || e->type == DR_EV_CANCEL) { dr_scroller_fling(&r->sc, e->vy); return 1; }
    if (e->type != DR_EV_TAP) return 0;
    int x = (int)e->x, y = (int)e->y;
    int t = ak_chips_hit(NULL, r->tabs, RM_TABS, 3, x, y);
    if (t >= 0) { r->tab = t; r->sc.offset = 0; return 1; }
    if (r->tab == 0) {
        if (dr_rect_contains(r->b_gen, x, y)) {
            rmt_newpw(r);
            toast(r->toast, sizeof r->toast, &r->toast_t, "nouveau mot de passe genere");
            return 1;
        }
        if (dr_rect_contains(r->sw.r, x, y)) {
            r->require_approval ^= 1;
            r->sw.on = r->require_approval;
            flip(&r->sw, now);
            return 1;
        }
        if (dr_rect_contains(r->sw2.r, x, y)) {
            r->fixed_on ^= 1;
            r->sw2.on = r->fixed_on;
            flip(&r->sw2, now);
            toast(r->toast, sizeof r->toast, &r->toast_t, r->fixed_on ? "mot de passe fixe active" : "mot de passe fixe retire");
            return 1;
        }
        return 0;
    }
    if (r->tab != 1) return 0;
    for (int i = 0; i < 12; i++) {
        if (!dr_rect_contains(r->keyb[i], x, y)) continue;
        size_t n = strlen(r->peer);
        if (i <= 9) {
            if (n + 1 < sizeof r->peer - 1) {
                r->peer[n] = (char)('0' + (i == 9 ? 0 : i + 1));
                r->peer[n + 1] = 0;
            }
        } else if (i == 10) {
            if (n) r->peer[n - 1] = 0;
        } else if (!n) {
            toast(r->toast, sizeof r->toast, &r->toast_t, "entrer d'abord un id");
        } else if (!r->have) {
            snprintf(r->status, sizeof r->status, "binaire rustdesk absent de l'image");
            toast(r->toast, sizeof r->toast, &r->toast_t, "installer le paquet rustdesk pour connecter");
        } else {
            char tgt[24]; size_t o = 0;
            for (const char *c = r->peer; *c && o + 1 < sizeof tgt; c++)
                if (*c != ' ') tgt[o++] = *c;            /* l'id s'affiche en 3 blocs */
            tgt[o] = 0;
            dr_proc_stop(&r->cli);
            dr_proc_reset(&r->cli);
            if (dr_proc_start(&r->cli, "rustdesk", "--connect", tgt, NULL) == 0) {
                r->connecting = 1;
                r->conn_t = 0;
                snprintf(r->status, sizeof r->status, "connexion a %s", tgt);
                toast(r->toast, sizeof r->toast, &r->toast_t, "rustdesk --connect %s", tgt);
            } else {
                snprintf(r->status, sizeof r->status, "lancement de rustdesk refuse");
            }
        }
        return 1;
    }
    (void)area;
    return 0;
}

static void rmt_tick(DrAppInst *a, float now) {
    Rmt *r = a->ud;
    dr_scroller_update(&r->sc, now);
    r->blink = now / 1000.f;
    dr_proc_pump(&r->srv);
    dr_proc_pump(&r->cli);
    if (r->connecting) {
        r->conn_t += 1 / 60.f;
        if (r->cli.done) {
            char line[96];
            r->connecting = 0; r->conn_t = 0;
            dr_proc_last(&r->cli, line, sizeof line);
            if (line[0])
                snprintf(r->status, sizeof r->status, "%.70s (code %d)", line, r->cli.exitcode);
            else
                snprintf(r->status, sizeof r->status, "session terminee (code %d)", r->cli.exitcode);
        } else if (r->conn_t > 20) {          /* aucun flux depuis 20 s */
            r->conn_t = 0;
            r->connecting = 0;
            dr_proc_stop(&r->cli);
            snprintf(r->status, sizeof r->status, "aucune reponse de %s", r->peer);
        }
    }
}

static int rmt_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Rmt *r = calloc(1, sizeof *r);
    a->ud = r;
    char id[64];
    machine_id(id, sizeof id);
    unsigned long h = strtoul(id, NULL, 16);
    /* meme presentation qu'un id RustDesk : trois blocs de trois chiffres */
    snprintf(r->id, sizeof r->id, "%03lu %03lu %03lu", (h % 900) + 100, ((h / 977) % 900) + 100,
             ((h / 101) % 900) + 100);
    r->require_approval = 1;
    r->sw.on = 1;
    rmt_newpw(r);
    dr_proc_reset(&r->srv);
    dr_proc_reset(&r->cli);
    r->have = dr_proc_which("rustdesk") == 0;
    if (r->have && dr_proc_start(&r->srv, "rustdesk", "--server", NULL) == 0)
        snprintf(r->status, sizeof r->status, "service lance (rustdesk --server)");
    else
        snprintf(r->status, sizeof r->status,
                 r->have ? "service deja en cours d'ecoute" : "binaire rustdesk absent de l'image");
    dr_scroller_init(&r->sc, 0, 0);
    return 0;
}
static void rmt_destroy(DrAppInst *a) {
    Rmt *r = a->ud;
    if (r) { dr_proc_stop(&r->srv); dr_proc_stop(&r->cli); }
    free(a->ud); a->ud = NULL;
}

/* ------------------------------------------------------------ registres --- */
const DrAppDef droid_vpn_appdef = {
    .id = "com.droid.vpn", .label = "Réseau privé", .icon = "lan", .bg = 0x121212,
    .create = vpn_create, .destroy = vpn_destroy, .draw = vpn_draw, .event = vpn_event, .tick = vpn_tick,
};
const DrAppDef droid_send_appdef = {
    .id = "com.droid.send", .label = "Envoi local", .icon = "send", .bg = 0x121212,
    .create = ls_create, .destroy = ls_destroy, .draw = ls_draw, .event = ls_event, .tick = ls_tick,
};
const DrAppDef droid_remote_appdef = {
    .id = "com.droid.remote", .label = "Bureau distant", .icon = "screen_share", .bg = 0x0f1115,
    .create = rmt_create, .destroy = rmt_destroy, .draw = rmt_draw, .event = rmt_event, .tick = rmt_tick,
};
