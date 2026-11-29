# 01 — Architecture

## Trois exécutables, une bibliothèque

```
                 +-------------------------------+
  /dev/fb0  <----|  libdroidui.a  (src/*.c)      |---->  /dev/input/event*
                 |  path, text, ui, widgets, app |
                 +---------------+---------------+
                                 |
        +------------------------+------------------------+
        |                        |                        |
   shell/main.c            src/app_main.c           tools/drshot.c
   droid-shell             droidapps                drshot
   (le lanceur complet)    (une appli seule,         (rendu hors-ecran,
                            choix par argv[0])        banc, captures)
```

Les trois liaisonnent **la même** `libdroidui.a` : l'image produite par `drshot`
est calculée par le code exact de la cible, ce qui fait de la capture d'écran un
test et non une approximation. `build/droid<app>` sont de simples liens vers
`droidapps` (fabriqués par `make` et par le paquet Buildroot) — c'est
`argv[0]` qui choisit l'appli, façon busybox.

## Répartition du code

| fichier | lignes | tient |
|---|---|---|
| `src/core.c` | 670 | surfaces, pixel, `bl()`, remplissages, rectangles arrondis AA, dégradés, `dr_surface_blit_scaled`, ombres, flou |
| `src/path.c` | 481 | tracés vectoriels (commandes SVG simplifiées), remplissage par couverture analytique |
| `src/text.c` | 424 | chargement `.drp`, cache de glyphes rastérisés, mesure et rendu, graisses |
| `src/ui.c` | 203 | thème, tween/`DrTween`, `DrScroller`, pointeur (tap / appui long / balayage) |
| `src/widgets.c` | 239 | `dr_switch`, `dr_button`, `dr_slider`, `dr_list_row`, `dr_card`, `dr_appbar`, `dr_snackbar` |
| `src/app.c` | 198 | registre des applications, recherche par paquet, `DrAppDef` |
| `src/app_main.c` | 120 | `droidapps` : une appli, seule, plein écran |
| `src/fbdev.c` | 92 | ouverture `/dev/fb0`, réglage 32 bpp, page-flip `FBIOPAN_DISPLAY`, repli memcpy |
| `shell/shell.c` | 910 | l'empileur : couches, gestes, scènes, politique de peinture |
| `shell/shade.c` | 555 | volet de réglages, notifications, tuiles, écran d'alimentation |
| `shell/ui_home.c` | 134 | grille d'accueil, widgets, dock, tiroir |
| `shell/main.c` | 211 | boucle du shell : entrée, budget d'image, présentation |
| `apps/*.c` | 6 300 | les 23 applications |
| `tools/drshot.c` | 245 | ligne de commande de rendu, banc, `--list-apps`, `--list-icons` |

## Le modèle d'affichage

**Une surface = un buffer 32 bits RGBA8888 pré-multiplié**, avec un `clip`
empilable et une zone de `damage`. Il n'y a pas de graphe de scènes : chaque
`draw()` peint dans la surface qu'on lui donne.

Trois couches sont **mises en cache** parce qu'elles sont chères et rarement
modifiées (`shell/shell.c`) :

| couche | recalculée quand |
|---|---|
| `wall` (fond d'écran, dégradé + horloge) | `wall_dirty` (thème, taille, minute) |
| `home_layer` (grille + widgets + dock) | `home_dirty` (icônes, thème, minute, batterie) |
| `drawer_layer` (les 23 entrées du tiroir) | `drawer_dirty` |
| `tasks[i].thumb` (aperçu d'une appli) | `tasks[i].stale` (à la fermeture, ou quand l'appli le demande) |

Le reste est composé à chaque image : les couches sont plaquées, l'appli est
ajustée-et-fondue si une transition est en cours, le scrim et les barres système
par-dessus.

## La boucle d'image

```c
poll(evdev, idle ? 40 : 8 ms);          /* rien a lire = on dort plus longtemps */
if (now - last >= 1000/max_fps) {
    dshell_tick(s, now);                /* animations, gestes, etat systeme    */
    dshell_render(s, dr_fb_front(&fb), now);
    dr_fb_flip(&fb);                    /* FBIOPAN_DISPLAY, sinon memcpy        */
}
```

`dshell_render` peut **décider de ne rien peindre** — voir ci-dessous. La
cadence est plafonnée à 60 images/s (`--fps`), et `max_fps 0` la laisse libre.

## Ne pas peindre quand rien ne bouge

Un écran figé ne doit rien coûter. `dshell_needs_paint()` (dans `shell/shell.c`)
liste l'état animé du shell ; si tout est reposé, la composition est sautée.

```c
int dshell_needs_paint(DrShell *s) {
    if (!s->idle_skip) return 1;                       /* hors cible : toujours  */
    if (s->paint_hold > 0) return 1;                   /* 10 images apres un geste */
    if (s->now - s->last_paint_ms > 500.f) return 1;   /* battement de securite  */
    if (s->app || s->appdef) return 1;                 /* une appli anime seule   */
    if (s->wall_dirty || s->home_dirty || s->drawer_dirty) return 1;
    ... positions vs cibles, drapeaux de glissement, tweens des tuilles,
    ... ondulations des boutons, vignettes des recents ...
    return 0;
}
```

Trois garde-fous rendent l'optimisation supportable :

1. **un événement vaut dix images** : `dshell_event()` pose `paint_hold = 10`, un
   glissement le maintient à chaque `MOVE` ;
2. **un battement de 500 ms** : au pire, un état oublié dans la liste se
   rattrape en un demi-secondes, jamais davantage ;
3. **une appli au premier plan peint toujours** : le shell ne peut pas savoir
   ce qui s'anime dans une appli, il ne filtre donc jamais à sa place.

Mesure (`build/drshot --profile phone-1080 --scene qs --bench 60`) :

```
rendu complet    : 53,6 ms/frame
sans changement  :  1,8 ms/frame   [peintures 2/60]
```

Sur `home`, un passage inactif tombe à 0,18 ms. **Ajouter un état animé au shell
impose de le déclarer ici** (ou de poser un `*_dirty`) : c'est la seule
contrepartie du mécanisme.

## Coordonnées : dp et sp, jamais le pixel

`dr_dpi(x)` convertit des dp en pixels entiers (arrondi au plus proche),
`dr_sp(x)` fait de même pour la typo en respectant l'échelle du thème,
`dr_dp()` retourne le float. Les zones tactiles minimales (48 dp) et les gouttières
(16 dp) viennent de `design/tokens.json` ; aucun code d'appli n'écrit de
constante en pixels, ce qui fait que la même appli tient sur `board-800`
(densité 1) et `phone-1080` (densité 3).

## Modèle d'événements

Le shell possède `DrPointer` (`src/ui.c`) : il distingue pose, glissement au-delà
du `slop`, relâchement, tap, appui long, balayage, et produit un `DrEvent`
complet (`x, y, dx, dy, vx, vy, phase, t`). L'appli reçoit cet événement **dans
ses coordonnées à elle** (le shell soustrait l'origine de la zone de contenu) et
renvoie 1 si elle l'a consommé — sinon le shell continue (geste de navigation,
ouverture du volet…). Les deux scènes de verrouillage et de récents interceptent
avant l'appli.

## Contrat d'une application

```c
typedef struct DrAppDef {
    const char *id, *label, *icon;
    uint32_t bg;
    int  (*create)(DrAppInst *, DrSurface *s, DrRect area);
    void (*destroy)(DrAppInst *);
    void (*draw)(DrAppInst *, DrSurface *s, DrRect area, float now);
    int  (*event)(DrAppInst *, DrEvent *e, DrRect area, float now);
    void (*tick)(DrAppInst *, float now);
} DrAppDef;
```

`DrAppInst` porte `ud` (les données de l'appli), `area`, `quit`, `needs_redraw`,
`fps` et `launch` (demander au shell d'ouvrir un autre paquet). `draw()` est
**sans effet de bord** : elle relit l'état, elle ne le modifie pas ; ce qui
s'anime se calcule dans `tick()`. C'est ce qui permet de rendre une image hors
écran à la demande (captures, bancs) sans fausser l'état.

## Thème

`DrTheme` est un bloc de couleurs + espacements généré depuis les jetons
(`include/dr/tokens.h`), installé globalement par `dr_theme_install()`. Le shell
le change en direct (mode sombre, luminosité, changement de densité), pose
`*_dirty`, et les applis repaintent. Une appli ne conserve **jamais** une couleur
copiée du thème entre deux images : elle relit `dr_theme()` à chaque dessin.
