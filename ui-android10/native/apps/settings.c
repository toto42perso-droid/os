/* settings.c -- Paramètres : page racine + sous-pages (Réseau, Affichage, Son,
 * Stockage, Batterie, Système, Applications, À propos) au style Android 10.
 * Le thème sombre, la luminosité et les interrupteurs Wi-Fi/BT/DND/agricole
 * agissent réellement sur le shell : la barre d'état et les tuiles rapides
 * changent en direct.
 */
#include "appkit.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

enum { PG_ROOT, PG_NET, PG_DISP, PG_SOUND, PG_STORE, PG_BATT, PG_SYS, PG_APPS, PG_ABOUT };
#define MAXR 16
enum { TR_NONE, TR_SWITCH, TR_SLIDER, TR_CHEVRON };

typedef struct { const char *icon, *title, *sub; int trail, page; int sw; } Row;

typedef struct {
    int   page;
    int   dark, wifi, bt, dnd, hotspot, airplane, rotation, saver, nightlight, anim_off;
    int   font_idx;
    float vol, alarm;
    DrScroller sc;
    int   drag_sl, press_i;
    DrRect row_rect[MAXR], sw_rect[MAXR], sl_rect[MAXR];
    char  toast[120];
    float toast_t;
} Set;

static const char *PAGE_TITLE[] = { "Paramètres", "Réseau et connexion", "Affichage", "Son",
                                    "Stockage", "Batterie", "Système", "Applications",
                                    "À propos du téléphone" };

static int settings_create(DrAppInst *a, DrSurface *s, DrRect area) {
    (void)s; (void)area;
    Set *t = calloc(1, sizeof *t);
    t->page = PG_ROOT;
    t->dark = dr_theme()->dark;
    t->vol = .45f; t->alarm = .3f;
    t->drag_sl = t->press_i = -1;
    dr_scroller_init(&t->sc, 0, 0);
    a->ud = t;
    return 0;
}
static void settings_destroy(DrAppInst *a) { free(a->ud); a->ud = NULL; }

static int rows_for(Set *s, Row *out, int cap) {
    int n = 0;
#define R(...) if (n < cap) out[n++] = (Row){ __VA_ARGS__ };
    switch (s->page) {
    case PG_ROOT:
        R("network_wifi", "Réseau et connexion", s->wifi ? "Freebox-5G · -47 dBm" : "Hors ligne", TR_CHEVRON, PG_NET, -1)
        R("bluetooth", "Appareils", s->bt ? "Pixel Buds · connecté" : "Aucun appareil", TR_CHEVRON, -1, -1)
        R("sports_esports", "Applications", "11 apps · 11,4 Go", TR_CHEVRON, PG_APPS, -1)
        R("notifications", "Notifications", s->dnd ? "Non déranger actif" : "Toutes activées", TR_SWITCH, -1, s->dnd)
        R("battery_saver", "Batterie", s->saver ? "Économie d'énergie · 2 h 14 min" : "87 % · environ 6 h", TR_CHEVRON, PG_BATT, -1)
        R("storage", "Stockage", "48,2 Go sur 64 Go", TR_CHEVRON, PG_STORE, -1)
        R("volume_up", "Son", "Média 45 % · Réveil 30 %", TR_CHEVRON, PG_SOUND, -1)
        R("dark_mode", "Affichage", s->dark ? "Thème sombre · confort visuel" : "Thème clair", TR_CHEVRON, PG_DISP, -1)
        R("wallpaper", "Fond d'écran et style", "Material sombre", TR_CHEVRON, -1, -1)
        R("security", "Sécurité et emplacement", "Reconnaissance faciale activée", TR_CHEVRON, -1, -1)
        R("system_update", "Système", "DroidOS 1.0.2 · à jour", TR_CHEVRON, PG_SYS, -1)
        R("info", "À propos du téléphone", "Droid One · 512 Mo", TR_CHEVRON, PG_ABOUT, -1)
        break;
    case PG_NET:
        R("wifi", "Wi-Fi", s->wifi ? "Connecté · Freebox-5G" : "Désactivé", TR_SWITCH, -1, s->wifi)
        R("bluetooth", "Bluetooth", s->bt ? "Visible : Droid One" : "Désactivé", TR_SWITCH, -1, s->bt)
        R("wifi_tethering", "Point d'accès mobile", s->hotspot ? "DroidOS-AP · 1 appareil" : "Désactivé", TR_SWITCH, -1, s->hotspot)
        R("flight", "Mode avion", s->airplane ? "Activé" : "Désactivé", TR_SWITCH, -1, s->airplane)
        R("network_cell", "Données mobiles", "Free · 1,2 Go ce mois", TR_CHEVRON, -1, -1)
        R("dns", "DNS privé", "DNS sur demande (TLS)", TR_CHEVRON, -1, -1)
        R("vpn_lock", "VPN", "Aucun", TR_CHEVRON, -1, -1)
        break;
    case PG_DISP:
        R("dark_mode", "Thème sombre", "Écran OLED économique · appliqué au système", TR_SWITCH, -1, s->dark)
        R("brightness_high", "Luminosité adaptée", "Utilise le capteur", TR_SWITCH, -1, 1)
        R("text_fields", "Taille de texte", (const char *[]){ "Petite", "Normale", "Grande" }[s->font_idx % 3], TR_CHEVRON, -1, -1)
        R("schedule", "Confort visuel", s->nightlight ? "Programmé · coucher de soleil" : "Désactivé", TR_SWITCH, -1, s->nightlight)
        R("timer", "Mise en veille", "30 secondes", TR_CHEVRON, -1, -1)
        R("animation", "Animations système", s->anim_off ? "Désactivées" : "Échelle 1,0", TR_SWITCH, -1, !s->anim_off)
        R("screen_rotation", "Rotation automatique", s->rotation ? "Activée" : "Verrouillée", TR_SWITCH, -1, s->rotation)
        break;
    case PG_SOUND:
        R("volume_up", "Volume média", NULL, TR_SLIDER, -1, -1)
        R("alarm", "Volume réveil", NULL, TR_SLIDER, -1, -1)
        R("ring_volume", "Volume sonnerie", "70 %", TR_SLIDER, -1, -1)
        R("graphic_eq", "Égaliseur", "Plat · 60 Hz +0 dB", TR_CHEVRON, -1, -1)
        break;
    case PG_STORE:
        R("storage", "Stockage interne", "48,2 Go utilisés sur 64 Go", TR_NONE, -1, -1)
        R("android", "Applications", "11,4 Go", TR_NONE, PG_APPS, -1)
        R("photo_library", "Photos et vidéos", "18,6 Go", TR_NONE, -1, -1)
        R("movie", "Films et séries", "3,4 Go", TR_NONE, -1, -1)
        R("audio_file", "Musique", "6,1 Go", TR_NONE, -1, -1)
        R("description", "Documents", "2,9 Go", TR_NONE, -1, -1)
        R("memory", "Système et cache", "9,2 Go", TR_NONE, -1, -1)
        R("delete", "Fichiers indésirables", "2,1 Go récupérables", TR_CHEVRON, -1, -1)
        break;
    case PG_BATT:
        R("battery_full", "Batterie", "87 % · 5 h 40 min restantes", TR_NONE, -1, -1)
        R("battery_saver", "Économie d'énergie", s->saver ? "Activée" : "Désactivée", TR_SWITCH, -1, s->saver)
        R("graphic_eq", "Utilisation depuis la dernière charge", "Écran 42 % · Système 28 % · Apps 30 %", TR_NONE, -1, -1)
        R("bolt", "Chargement adaptatif", "Activé", TR_SWITCH, -1, 1)
        R("schedule", "Historique", "7 derniers jours", TR_CHEVRON, -1, -1)
        break;
    case PG_SYS:
        R("language", "Langue et saisie", "Français (France) · clavier droid", TR_CHEVRON, -1, -1)
        R("access_time", "Date et heure", "Automatique (réseau) · Europe/Paris", TR_CHEVRON, -1, -1)
        R("sd_card", "Mémoire et fichiers", "48,2/64 Go", TR_CHEVRON, PG_STORE, -1)
        R("security", "Sécurité", "Verrouillage par code · chiffrement", TR_CHEVRON, -1, -1)
        R("system_update", "Mise à jour système", "DroidOS 1.0.2 · vérifier", TR_CHEVRON, -1, -1)
        R("restart_alt", "Redémarrer", "Le shell relance la session", TR_CHEVRON, -1, -1)
        R("power_settings_new", "Éteindre", "Ouvre le menu d'alimentation", TR_CHEVRON, -1, -1)
        break;
    case PG_APPS:
        for (int i = 0; i < dr_app_n() && n < cap; i++) {
            static char sub[MAXR][64];
            snprintf(sub[n], sizeof sub[0], "Android 10 · %.1f Mo", 0.4 + 0.3 * i);
            R(dr_app_icon(i), dr_app_label(i), sub[n], TR_NONE, -1, -1)
        }
        break;
    case PG_ABOUT: default:
        R("phone_android", "Nom de l'appareil", "Droid One", TR_NONE, -1, -1)
        R("memory", "Modèle", "droid-os-generic", TR_NONE, -1, -1)
        R("android", "Version d'Android", "10 (API 29)", TR_NONE, -1, -1)
        R("build", "Numéro de build", "DROID.20261129.001", TR_NONE, -1, -1)
        R("developer_mode", "Noyau", "Linux 6.6.30-lts", TR_NONE, -1, -1)
        R("speed", "Rendu", "libdroidui · compositeur logiciel", TR_NONE, -1, -1)
        R("storage", "Image système", "Buildroot · squashfs-xz 27 Mo", TR_NONE, -1, -1)
        R("security", "Confidentialité", "Aucune télémétrie · image reproductible", TR_NONE, -1, -1)
        break;
    }
#undef R
    return n;
}

static void toast(Set *s, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vsnprintf(s->toast, sizeof s->toast, fmt, ap); va_end(ap);
    s->toast_t = 2.2f;
}

/* quand le shell est la, l'etat reel des reglages radio est le sien : on le
 * relit a chaque frame pour que la page suive les tuiles rapides.            */
static void sync_from_shell(Set *s, DrAppInst *a) {
    if (!a->shell) return;
    s->wifi     = dr_ui_tile(a->shell, "wifi");
    s->bt       = dr_ui_tile(a->shell, "bt");
    s->dnd      = dr_ui_tile(a->shell, "dnd");
    s->hotspot  = dr_ui_tile(a->shell, "hotspot");
    s->airplane = dr_ui_tile(a->shell, "airplane");
    s->saver    = dr_ui_tile(a->shell, "saver");
    s->dark     = dr_ui_tile(a->shell, "theme");
    DrStatus st; dr_status_read(&st, 0);
    s->vol = st.volume_pct / 100.f;
}

static void settings_draw(DrAppInst *a, DrSurface *d, DrRect area, float now) {
    Set *s = a->ud;
    sync_from_shell(s, a);
    const DrTheme *th = dr_theme();
    Ak k; ak_init(&k, d, area, th, now);
    DrRect body;
    ak_appbar(&k, PAGE_TITLE[s->page], s->page == PG_ROOT ? "apps" : "arrow_back",
              s->page == PG_ROOT ? 0 : 1, &body);
    Row rows[MAXR];
    int n = rows_for(s, rows, MAXR);
    int rowh = (int)(56 * th->density);
    DrRect list = body;
    int used = 0;
    dr_surface_push_clip(d, list);
    float y = (float)list.y + (int)(8 * th->density) + s->sc.offset;
    for (int i = 0; i < n; i++) {
        int h = rowh + (rows[i].trail == TR_SLIDER ? (int)(26 * th->density) : 0);
        DrRect r = dr_rect(list.x, (int)y, list.w, h);
        s->row_rect[i] = r;
        if (r.y + r.h >= list.y && r.y <= list.y + list.h) {
            if (s->press_i == i)
                dr_surface_blend(d, r, dr_col_alpha(dr_col(th->text_primary), th->dark ? 14 : 10));
            int isz = (int)(24 * th->density);
            int padx = (int)(20 * th->density);
            if (rows[i].icon)
                dr_icon_draw_in(d, rows[i].icon,
                                dr_rect(r.x + padx, r.y + (h - isz) / 2, isz, isz),
                                dr_col(th->text_secondary));
            int tx = r.x + padx + isz + (int)(26 * th->density);
            int sw_w = rows[i].trail == TR_SWITCH ? (int)(56 * th->density) : 0;
            int right = r.x + r.w - padx - sw_w;
            DrRect tb = dr_rect(tx, r.y + (rows[i].sub ? (int)(4 * th->density) : (h - (int)(24 * th->density)) / 2),
                                right - tx, (int)(22 * th->density));
            dr_text_center(d, tb, rows[i].title, (int)(16 * th->density), DR_REG, dr_col(th->text_primary), 0);
            if (rows[i].sub)
                dr_text_center(d, dr_rect(tx, tb.y + (int)(21 * th->density), right - tx, (int)(18 * th->density)),
                               rows[i].sub, (int)(13 * th->density), DR_REG, dr_col(th->text_hint), 0);
            if (rows[i].trail == TR_SWITCH) {
                DrSwitch sw = {0};
                sw.r = dr_rect(r.x + r.w - padx - (int)(52 * th->density),
                               r.y + (h - (int)(26 * th->density)) / 2,
                               (int)(52 * th->density), (int)(26 * th->density));
                sw.on = rows[i].sw;
                sw.tw.from = sw.tw.to = (float)rows[i].sw;
                sw.tw.done = 1.f;
                dr_switch(d, &sw, th, now);
                s->sw_rect[i] = sw.r;
            } else if (rows[i].trail == TR_SLIDER) {
                DrSlider sl = {0};
                sl.r = dr_rect(tx - isz - (int)(14 * th->density), r.y + rowh - (int)(6 * th->density),
                               r.x + r.w - padx - (tx - isz - (int)(14 * th->density)), (int)(26 * th->density));
                sl.value = i == 0 ? s->vol : (i == 1 ? s->alarm : .7f);
                dr_slider(d, &sl, i == 0 ? "volume_down" : (i == 1 ? "notifications" : "ring_volume"), th);
                s->sl_rect[i] = sl.r;
            } else if (rows[i].trail == TR_CHEVRON) {
                dr_icon_draw_in(d, "chevron_right",
                                dr_rect(r.x + r.w - padx - isz, r.y + (h - isz) / 2, isz, isz),
                                dr_col(th->text_hint));
            }
            DrRect sep = dr_rect(tx, r.y + h - 1, r.x + r.w - tx - padx, 1);
            dr_surface_blend(d, sep, dr_col_alpha(dr_col(th->divider), 160));
        }
        y += h;
        used += h;
    }
    dr_surface_pop_clip(d);
    float maxs = (float)(list.h - used);
    if (maxs < 0) dr_scroller_set_bounds(&s->sc, maxs, 0); else dr_scroller_set_bounds(&s->sc, 0, 0);
    dr_scrollbars(d, list, &s->sc, now);
    if (s->toast_t > 0) {
        dr_snackbar(d, area, s->toast, dr_clampf(s->toast_t / 2.2f, 0, 1), th);
        s->toast_t -= 1 / 60.f;
    }
}

static void apply_switch(Set *s, DrAppInst *a, Row *r) {
    int on = r->sw ^ 1;
    r->sw = on;
    if (!strcmp(r->title, "Thème sombre")) {
        s->dark = on;
        dr_ui_set_theme(a->shell, on);
        toast(s, "Thème %s appliqué à tout le système", on ? "sombre" : "clair");
    } else if (!strcmp(r->title, "Wi-Fi")) {
        s->wifi = on; dr_ui_set_tile(a->shell, "wifi", on);
        toast(s, "Wi-Fi %s", on ? "activé · recherche de réseaux…" : "désactivé");
    } else if (!strcmp(r->title, "Bluetooth")) {
        s->bt = on; dr_ui_set_tile(a->shell, "bt", on);
        toast(s, "Bluetooth %s", on ? "activé" : "désactivé");
    } else if (!strcmp(r->title, "Point d'accès mobile")) {
        s->hotspot = on; dr_ui_set_tile(a->shell, "hotspot", on);
        toast(s, "Point d'accès %s", on ? "activé · DroidOS-AP" : "désactivé");
    } else if (!strcmp(r->title, "Mode avion")) {
        s->airplane = on; dr_ui_set_tile(a->shell, "airplane", on);
        if (on) { s->wifi = s->bt = 0; dr_ui_set_tile(a->shell, "wifi", 0); dr_ui_set_tile(a->shell, "bt", 0); }
        toast(s, "Mode avion %s", on ? "activé" : "désactivé");
    } else if (!strcmp(r->title, "Notifications") || !strcmp(r->title, "Ne pas déranger")) {
        s->dnd = on; dr_ui_set_tile(a->shell, "dnd", on);
        toast(s, "Ne pas déranger %s", on ? "activé jusqu'à 7:00" : "désactivé");
    } else if (!strcmp(r->title, "Économie d'énergie")) {
        s->saver = on; dr_ui_set_tile(a->shell, "saver", on);
        if (on) dr_ui_set_brightness(a->shell, 40);
        toast(s, "Économie d'énergie %s", on ? "activée · luminosité réduite" : "désactivée");
    } else if (!strcmp(r->title, "Confort visuel")) {
        s->nightlight = on;
        toast(s, "Filtre de lumière bleue %s", on ? "activé" : "désactivé");
    } else if (!strcmp(r->title, "Animations système")) {
        s->anim_off = !on;
        toast(s, "Animations %s", on ? "rétablies" : "désactivées (réactivité +)");
    } else if (!strcmp(r->title, "Rotation automatique")) {
        s->rotation = on;
        toast(s, "Rotation automatique %s", on ? "activée" : "verrouillée");
    }
}

static int settings_event(DrAppInst *a, DrEvent *e, DrRect area, float now) {
    Set *s = a->ud;
    const DrTheme *th = dr_theme();
    Row rows[MAXR];
    int n = rows_for(s, rows, MAXR);
    if (e->type == DR_EV_DOWN) {
        dr_scroller_drag_start(&s->sc, now);
        s->press_i = -1;
        for (int i = 0; i < n; i++) {
            if (rows[i].trail == TR_SLIDER && dr_rect_contains(s->sl_rect[i], (int)e->x, (int)e->y)) { s->drag_sl = i; return 1; }
            if (dr_rect_contains(s->row_rect[i], (int)e->x, (int)e->y)) s->press_i = i;
        }
        return 1;
    }
    if (e->type == DR_EV_MOVE) {
        if (s->drag_sl >= 0) {
            DrRect r = s->sl_rect[s->drag_sl];
            float v = dr_clampf((e->x - r.x - (int)(40 * th->density)) / (float)(r.w - (int)(40 * th->density)), 0, 1);
            if (s->drag_sl == 0) s->vol = v; else if (s->drag_sl == 1) s->alarm = v;
            return 1;
        }
        dr_scroller_drag_to(&s->sc, e->dy, now);
        return 1;
    }
    if (e->type == DR_EV_SWIPE) { dr_scroller_fling(&s->sc, e->vy); return 1; }
    if (e->type == DR_EV_UP) {
        if (s->drag_sl < 0) dr_scroller_fling(&s->sc, e->vy);
        s->drag_sl = -1;
        return 1;
    }
    if (e->type != DR_EV_TAP) return 0;
    s->press_i = -1;
    for (int i = 0; i < n; i++) {
        if (rows[i].trail == TR_SWITCH && dr_rect_contains(s->sw_rect[i], (int)e->x, (int)e->y)) {
            apply_switch(s, a, &rows[i]);
            return 1;
        }
        if (dr_rect_contains(s->row_rect[i], (int)e->x, (int)e->y)) {
            if (rows[i].trail == TR_SWITCH) apply_switch(s, a, &rows[i]);
            else if (rows[i].page >= 0) { s->page = rows[i].page; s->sc.offset = 0; }
            else if (rows[i].trail == TR_SLIDER) { s->drag_sl = i; }
            else if (rows[i].page == -1) {
                if (!strcmp(rows[i].title, "Redémarrer")) { s->sc.offset = 0; toast(s, "Redémarrage du shell ignoré (démo)"); }
                else if (!strcmp(rows[i].title, "Éteindre")) toast(s, "Menu d'alimentation : maintenir le bouton latéral");
                else toast(s, "%s — non disponible dans cette image", rows[i].title);
            }
            return 1;
        }
    }
    /* flèche retour de la barre d'app */
    if (s->page != PG_ROOT && e->x < area.x + (int)(64 * th->density) && e->y < area.y + (int)(56 * th->density)) {
        s->page = PG_ROOT; s->sc.offset = 0;
        return 1;
    }
    return 0;
}
static void settings_tick(DrAppInst *a, float now) { dr_scroller_update(&((Set *)a->ud)->sc, now); }

const DrAppDef droid_settings_appdef = {
    .id = "com.droid.settings", .label = "Paramètres", .icon = "settings", .bg = 0x121212,
    .create = settings_create, .destroy = settings_destroy, .draw = settings_draw,
    .event = settings_event, .tick = settings_tick,
};
