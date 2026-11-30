# DroidOS

Une base **type Android 10 pour tablettes et écrans embarqués sous Linux** : un
compositeur framebuffer écrit à la main, un shell Material (accueil, tiroir,
volet de réglages, récents, verrouillage), 23 applications natives, un kit UI
complet et la chaîne d'outils qui va avec — le tout **sans X11, sans Wayland,
sans GPU, sans cmake, sans dépendance externe**.

```
make          # bibliothèque + shell + 23 applis + outil de rendu
make check    # 26 unités compilées sans diagnostic, cohérence des assets, 27 contrôles de l'aperçu
make preview  # le shell piloté depuis le navigateur (vrai compositeur, pas une maquette)
```

Trois chiffres pour situer la bête : `libdroidui.a` **138 Ko**, `droid-shell`
**436 Ko**, `droidapps` (les 23 applis en un seul binaire) **373 Ko** —
`make sizes` les redonne après chaque compilation. La police et les icônes
pèsent **107 Ko** et **16 Ko** une fois compressés. Accueil 1080×1920 rendu en
**5,1 ms** par image en composition logicielle.

## Ce qui est dedans

| répertoire | rôle |
|---|---|
| `ui-android10/design/` | `tokens.json` : source unique des couleurs, typos, formes, durées Material |
| `ui-android10/icons/svg/` | 235 tracés vectoriels (Material Design Icons, Apache-2.0) |
| `ui-android10/native/` | **tout le code** : `include/`, `src/` (kit UI), `shell/` (lanceur), `apps/`, `tools/`, `assets/` |
| `ui-android10/preview/` | page de pilotage servie par `scripts/preview-server.py` (`make preview`) |
| `scripts/` | générateurs d'assets, contrôle d'assets, `build.sh`, serveur d'aperçu |
| `configs/` | arbre `external` Buildroot, fragment de noyau, scripts de bring-up |
| `third_party/roboto/` | les trois TTF Roboto dont est tiré le sous-ensemble de glyphs |
| `docs/` | l'architecture, le build, les applis, la perf, le bring-up matériel |

## Documentation

| fichier | contient |
|---|---|
| [docs/00-vision.md](docs/00-vision.md) | objectif, cible matérielle, principes, non-buts, arbitrage des applis demandées |
| [docs/01-architecture.md](docs/01-architecture.md) | couches, boucle du compositeur, thème, contrat d'une appli |
| [docs/02-assets.md](docs/02-assets.md) | pipeline `tokens.json` -> en-têtes/CSS, SVG -> `.dri`, TTF -> `.drp`, et son contrôle automatique |
| [docs/03-build-run.md](docs/03-build-run.md) | cibles `make`, `scripts/build.sh`, options de ligne de commande, variables d'environnement |
| [docs/04-applications.md](docs/04-applications.md) | les 23 applis, le modèle de délégation `DrProc`, comment en ajouter une |
| [docs/05-shell-scenes.md](docs/05-shell-scenes.md) | accueil, tiroir, volet, récents, verrouillage, barre d'état, gestes |
| [docs/06-performance.md](docs/06-performance.md) | méthode de mesure, tableaux, deux optimisations et ce qui reste cher |
| [docs/device-bringup.md](docs/device-bringup.md) | `/dev/fb0`, noyau, image Buildroot, init, débogage sur carte |

## Les 23 applications

`Fichiers`, `Navigateur`, `Paramètres`, `Démineur`, `Blocs`, `2048`, `Paires`,
`Galerie`, `Horloge`, `Musique`, `Calcul`, `Éditeur`, `Dépôts`, `Moniteur`,
`Réseau privé`, `Envoi local`, `Bureau distant`, `Téléchargements`,
`Documents`, `Pages`, `Archives`, `Lecteur`, `Convertisseur`.

Chacune lit de **vraies données** (`/proc`, `/sys/class/net`, le système de
fichiers, images PPM réelles) et délègue aux **vrais binaires** quand ils sont
présents dans l'image (`git`, `tailscale`, `rustdesk`, `mpv`, `ffmpeg`,
`yt-dlp`, `zip`, `unzip`, `tar`). Absents, l'appli le dit à l'écran au lieu
d'inventer un état. Détails et correspondance avec la liste demandée :
[docs/04-applications.md](docs/04-applications.md).

## Ce que ce dépôt ne fait pas

* pas de moteur de rendu matériel : tout est calculé sur CPU (choisi et
  assumé — c'est ce qui tient sur une carte à 512 Mo sans pilote ouvert) ;
* `Navigateur` est une **liseuse de documents locaux**, pas un moteur web :
  afficher du vrai Firefox demanderait GTK/Cairo et 300 Mo de RSS ;
* pas de décodage PDF : `Pages` manipule des **images de pages** (rotation,
  ordre, export), car un moteur PDF n'a rien à voir avec un shell Material ;
* pas de multi-fenêtres, pas de cloisons de sécurité, pas de `PackageManager` :
  le shell est un *launcher* mono-utilisateur, lancé par init sur le VT.

## Licence

MIT pour le code de ce dépôt ([LICENSE](LICENSE)). Roboto et les tracés
Material Design Icons restent sous Apache-2.0 ; le fichier `LICENSE` détaille
ce que cela change pour les assets générés.
