# 07 — Limites connues et suite

Ce fichier liste ce qui **ne marche pas encore**, avec le fichier à toucher et
la manière de vérifier que c'est réglé.  Rien ici n'est une promesse marketing :
chaque ligne correspond à un manque constaté en lisant le code.

## Entrée de texte dans le shell

La pastille de recherche de l'accueil et le champ du tiroir sont **dessinés sans
tampon de saisie** : ils ne filtrent rien.  Chaque appli qui a besoin d'écrire
embarque son propre pavé (`web.c`, `dev.c`, `pkg.c`, `net.c`), ce qui fonctionne
mais duplique le clavier quatre fois.

* à faire : un `char query[96]` + un focus dans `DrShell`, un `dr_keyboard`
  partagé dans `src/widgets.c`, `DR_EV_KEY` remonté depuis `/dev/input` en plus
  du tactile (`shell/main.c` ouvre déjà les `event*` et ne retient que le
  multi-touch) ;
* vérification : `drshot --profile phone-1080 --scene drawer --type "git" --out
  /tmp/filtre.png` doit montrer deux entrées au lieu de vingt-trois.  Il faudra
  ajouter `--type` à `drshot`.

Le corollaire pour l'aperçu navigateur (`08`) : `drshot --serve` ne sait pas
injecter de touche, pour la même raison — `dshell_event` ne consomme pas
`DR_EV_KEY`.  On peut donc piloter les scènes, les tuiles et les gestes depuis
un onglet, pas encore y écrire du texte.  Ce n'est pas un manque de la page.

## Dalles resistives (simple-touch) refusées

`shell/main.c:touch_open` ne retient un `/dev/input/event*` que s'il déclare
**les deux** `ABS_MT_POSITION_X` et `ABS_MT_POSITION_Y`.  Une dalle resistive
bon marché — et la souris de QEMU, qui est une `virtio-tablet` en `ABS_X`/`ABS_Y`
avec `BTN_LEFT` — est donc refermée, et le shell tourne « rendu seul ».  C'est
écrit dans `docs/device-bringup.md` plutôt que d'être une surprise au branchement.

* à faire : un deuxieme cas dans `touch_open` (`ABS_X` + `BTN_TOUCH`, ou
  `ABS_X` + `BTN_LEFT` ramené a `BTN_TOUCH`), une échelle lue sur `EVIOCGABS`
  des deux axes, et `touch_read` qui remplit le meme `DrEvent` sans slot ;
* vérification : `sudo modprobe uinput` puis un script qui crée un périphérique
  `ABS_X/ABS_Y/BTN_TOUCH`, `droid-shell --fb /dev/fb0` dans QEMU avec
  `-device virtio-tablet-device` : un clic doit ouvrir le tiroir.  Sans
  ce périphérique, le test honnête est `evtest` sur la carte.

## Notifications : pas de tuyau

`dshell_new` pose trois notifications d'amorce ; aucune appli ne peut en pousser.
À faire : un socket datagramme `/run/droid/notify`, un parseur de
`DrNotif` dans `shell/shade.c`, et une commande `droidctl notify TITRE TEXTE`
dans `tools/` (le binaire `drshot` a déjà toute la plomberie de surface).

## Réglages radio simulés

Les tuiles `wifi`, `bt`, `hotspot`, `airplane` maintiennent un état et
changent la barre d'état ; elles ne parlent ni à `iwd`, ni à `rfkill`.
Le point d'entrée existe déjà (`dshell_tile_apply`, `state_save` qui écrit
`/run/droid/state`) : il reste à appeler `wpa_cli`/`rfkill` via `DrProc` et à
relire l'état réel au lieu du persisté.  Vérification : sur la carte, couper le
Wi-Fi matériellement doit éteindre la tuile en moins de 3 s (le shell relit
déjà toutes les 3 s).

## Luminosité et veille

`apply_backlight` écrit dans la première entrée de `/sys/class/backlight`.  Il
manque : la veille après inactivité (`FBIOBLANK` + réveil au premier
mouvement), le verrouillage automatique, et le capteur de luminosité
éventuel.  Le champ `paint_hold` du filtre d'inactivité est l'endroit naturel où
poser le minuteur.

## Audio

`Musique` liste le dossier et affiche une progression ; aucun mixage n'est
cablé.  Deux voies réalistes, par ordre de goût : appeler `mpv --no-video`
(comme le fait déjà `Lecteur`) ou ouvrir ALSA directement et laisser le shell
contrôler `volume_pct` (déjà persisté dans l'état).

## Web réel

La demande initiale citait Firefox avec uBlock Origin.  Un moteur de rendu web
ne tient pas dans 512 Mo sans serveur graphique.  Ce qui **est** faisable sur la
même carte, dans cet ordre de coût :

1. `w3m` ou `links -g` en framebuffer, pilotés comme `mpv` par `DrProc` —
   rendu texte, images en PPM, zéro dépendance graphique ;
2. `dillo` (FLTK, framebuffer direct) — vrai rendu HTML/CSS, quelques Mo ;
3. `surf`/GTK — écarté : tire GTK, GDK, X11 ou Wayland dans l'image.

Le bloc d'extension (uBlock) serait alors une liste de filtres appliquée par un
mandataire local (`dnsmasq` + liste noire), pas un module du moteur.

## Rendu

Ce que le banc de `docs/06-performance.md` désigne, dans l'ordre de gain :

* damage-rects dans la composition (le suivi existe : `dr_surface_damage`) ;
* coins arrondis pré-rastérisés par rayon, partagés entre images ;
* vignettes des récents rendues à la taille de la carte, pas de la dalle ;
* flou de scrim après réduction 2×2 ;
* page-flip réel sur les pilotes qui le refusent aujourd'hui (`FBIOPAN_DISPLAY`
  retombe sur un `memcpy` de 8 Mo par image).

## Ce qui n'est pas prévu

Multi-fenêtres, cloisons d'accès par application, gestionnaire de paquets,
applications tierces signées, accessibilité (lecteur d'écran), thème par appli,
rotation automatique pilotée par un accéléromètre.  Chacun de ces points est un
système en soi ; les simuler dans une interface à 436 Ko serait pire que
l'absence.
