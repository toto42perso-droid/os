# 05 — Le shell : couches, scènes, gestes

Le shell (`ui-android10/native/shell/`) est le seul à posséder l'écran.  Sept
scènes se reproduisent hors cible, ce qui sert de test visuel :

```sh
build/drshot --profile phone-1080 --scene home     --out /tmp/home.png
build/drshot --profile phone-1080 --scene qs       --out /tmp/qs.png
build/drshot --profile phone-1080 --scene recents  --out /tmp/recents.png
build/drshot --profile phone-1080 --drag 540,1780:540,900 --out /tmp/tiroir.png
```

## Ordre d'empilement

`dshell_render()` est le seul endroit qui décide de ce qui recouvre quoi :

```
1  fond d'ecran (cache) + page d'accueil (cachee), decalees par le glissement de page
2  tiroir d'applications (feuille, cachee) : accueil reduit et fondu pendant l'ouverture
3  appli au premier plan : mise a l'echelle + opacite pendant l'ouverture et la fermeture
4  superpositions : lock, recents, volet de notifications, reglages rapides, menu d'alimentation
5  barres systeme : navigation (sauf sur lock), puis barre d'etat par-dessus tout
```

Les scènes ne s'excluent pas : le volet peut être à moitié ouvert sur l'accueil,
les récents peuvent couvrir une appli.  Chaque superposition est un float 0..1
(`s->drawer`, `s->shade`, `s->qs`, `s->recents`, `s->app_open`, `s->unlock`) que
`dshell_tick` fait glisser vers sa cible avec les durées et les courbes du
fichier de jetons — un seul code pour l'animation, le suivi du doigt et
l'inertie.

## Barre d'état

À gauche l'heure, à droite le réseau (wifi ou données selon l'état), la
batterie, et un point si le volet a du contenu.  Elle est alimentée par `dr_status_update`
(`src/app.c`) : lecture de `/sys/class/power_supply` (avec repli d'état simulé
quand la carte n'a pas de batterie), `DROID_BRIGHT` pour la luminosité,
`DROID_TIME`/`DROID_DATE` pour forcer l'horodatage.  Un changement de minute ou
de batterie pose `home_dirty` : l'accueil est recalculé, les barres sont
simplement redessinées.

## Barre de navigation

Trois boutons — retour, accueil, récents — ou, avec `DROID_NAV=gesture`, une
pilule unique et des gestes de bord : bas = accueil, haut maintenu = récents,
côtés = retour.  L'aire de touche fait toujours 48 dp, dessinée plus grande que
le glyphe visible.

## Accueil

Grille de `DR_SYSTEM_UI_HOME_GRID_COLS` colonnes sur deux rangées
(`dshell_home_grid`), barre de recherche en tête, dock de quatre raccourcis en
pied, pages multiples avec ressort latéral (`pagef`/`page_target`).  Une tuile
d'application est un fond coloré **déterministe** (`dshell_app_color`, dérivé du
paquet) plus le tracé vectoriel de son icône — c'est ce que fait Android sans
pack d'icônes dédié.  L'appui long propose le menu de l'icône.

## Tiroir

Feuille pleine hauteur : pastille de recherche en tête, liste groupée par
catégorie (Outils, Jeux, Médias, Code, Réseau, Bureautique, Système), les 23
entrées dans l'ordre du registre avec les favoris en tête.

**La pastille de recherche est dessinée mais ne filtre rien** : le shell n'a pas
de tampon de saisite et aucun clavier physique n'est cablé vers la liste (voir
`docs/07-roadmap.md`).  Ce que l'on peut faire aujourd'hui depuis l'interface,
c'est la recherche plein texte du corpus local dans `Navigateur` et `Documents`,
qui tapent sur de vraies données.

Le défilement de la liste suit le doigt : l'évènement pointeur porte le
déplacement **cumulé** depuis l'appui, c'est l'incrément qui est donné au
scroller (`dsc_last_dy`) — le cumul rejette la liste à sa borne dès la deuxième
image.  Un glissement vers le haut ne ferme la feuille qu'une fois la liste à
son bout (`dsc.offset <= dsc.min`), sinon parcourir vingt-trois applis serait
impossible sans un deuxième geste.
## Volet de notifications, réglages rapides

Un glissement **vers le bas** depuis la barre d'état ouvre le volet ; un
glissement vers le bas alors qu'il est plein bascule sur les réglages rapides, un
glissement vers le haut replie l'ensemble (`shell_shade_release`, puis
`shell_qs_release` pour le panneau étendu).  Ces trois seuils sont mesurables
sans doigt : `docs/08-navigateur.md` donne la suite de `drag` qui les déclenche
et le `state` qui confirme lequel est ouvert.  Trois notifications d'amorce sont posées par
`dshell_new` (système, stockage, réseau) avec pour chacune une icône, deux
lignes, un horodatage, une action et une progression éventuelle : **le shell
n'expose pas de tuyau de notifications aux applis**, c'est un état de
démonstration, et il le dit dans le code plutôt que de faire semblant d'un
service.  Une carte s'étend par appui long, se ferme par balayage latéral, et
« Tout effacer » les retire une à une avec l'animation de disparition.

Les douze tuiles rapides, dans l'ordre : `wifi`, `bt`, `dnd`, `hotspot`,
`airplane`, `location`, `saver`, `rotation`, `theme`, `cast`, `torch`, `sleep`.
Chacune a un libellé, un sous-titre état-éteint et un sous-titre état-allumé
(« Wi-Fi · Freebox-5G », « Bluetooth · Désactivé »…), un commutateur tweené et
son ondulation.  La **grille de tuiles s'auto-ajuste** : hauteur calculée pour
remplir la largeur sans coupure, plafonnée à `DR_SYSTEM_UI_QS_TILE_H`, plancher
de 44 dp — donc douze tuiles lisibles en 800×480 comme en 1080×1920.

Six rangées de 44 dp ne rentrent pas entre l'en-tête du volet et son pied sur un
cadre court : la grille est **bornée à sa bande** (`qs_tiles_top` …
`qs_band_bottom`) et **déroule** ce qui déborde (`s->qsc`, un `DrScroller`
ordinaire).  Le défilement est **imbriqué** : le glisser donne d'abord à la
grille ce qu'elle peut prendre, le reste remonte au volet (`qs`) — dérouler six
rangées puis replier le panneau se fait dans le même geste, comme dans
SystemUI.  Une tuile sortie de la bande n'est pas peinte et son rectangle chaud
est vidé (sinon l'en-tête commanderoit le Wi-Fi sans qu'on la voie).  Avant
cela, la sixième rangée était dessinée **par-dessus** le pied de volet et la
barre de navigation, et restait donc inatteignable.  `dshell_tile_apply` agit pour de vrai sur ce que le shell contrôle :
`theme` installe un autre `DrTheme`, `wifi`/`bt`/`dnd` modifient les icônes de
la barre d'état et le mode « ne pas déranger » du volet, les autres sont des
états que l'interface maintient (aucun démon radio n'est piloté ici).

Le curseur de luminosité du volet écrit dans `s->st.brightness_pct`, applique
le panneau (`apply_backlight` : la première entrée de `/sys/class/backlight`,
`max_brightness` mis à l'échelle — `DROID_BACKLIGHT=0` pour s'en abstenir sur un
poste de développement) et persiste l'état dans `/run/droid/state`, que
`dr_status_read()` relit : un redémarrage du shell retrouve la valeur, et un
processus hors shell (détection de veille, LED) peut la lire.

## Récents

Une vignette par tâche (`DrTask`), générée depuis la **surface réelle** de
l'appli (`shell_render_thumb`) et marquée `stale` à la fermeture ; jamais deux
rendus par image.  Balayage horizontal pour changer de tâche, tap pour la
reprendre, croix pour la fermer, « Tout effacer » en pied.

## Verrouillage

`lock` : horloge géante, date, deux raccourcis (appareil photo, téléphone) et
glissement vers le haut pour déverrouiller, avec élastique en fin de course.  La
barre de navigation n'est pas dessinée sur cette scène — c'est le seul endroit
où le shell la retire.  Aucun bouton physique n'étant lu, le shell expose
`dshell_power_button(s, now)` : le banc l'appelle, un gestionnaire de touches
(launcher d'un clavier USB) la rappellera.

## Menu d'alimentation

Ouvert par le bouton d'alimentation du volet de réglages rapides : redémarrer,
éteindre, annuler.  Le shell ne fait pas semblant : il pose
`s->reboot`/`s->shutdown`, `shell/main.c` appelle `sync()` puis, **si et
seulement si** `DROID_POWER_OK` est posé dans l'environnement et qu'il est root,
`reboot(2)` (`RB_POWER_OFF` ou `RB_AUTOBOOT`).  Sinon il sort avec le code 1
(redémarrage demandé) ou 0 (arrêt assumé), ce qui correspond exactement au
contrat des deux surveillants fournis : la boucle de `S90droid` relance sur code
non nul, `Restart=on-failure` de `droid-shell.service` aussi.

## Ce que le shell ne fait pas

Pas de multi-fenêtres, pas de split-screen, pas de cloison d'accès : une appli
ouverte tourne avec les droits du shell.  Pas de service de notifications, pas
de receiver d'intents, pas de politique de verrouillage à distance — un shell
embarqué de ce gabarit s'assume mono-utilisateur, et `docs/00-vision.md` inscrit
ces absences au nombre des non-buts plutôt que de les simuler.
