# 03 — Construire, lancer, mesurer

## En trois commandes, sur le poste de développement

```sh
make                      # lib + shell + 23 applis + drshot   (~6 s, -j2)
make check                # chaque .c compile seul + controle des assets
./ui-android10/native/build/drshot --profile phone-1080 --scene home --out /tmp/home.png
```

Aucune dépendance externe : pas de X11, pas de Wayland, pas de GTK/Qt, pas de
cmake/meson, pas de freetype, pas de zlib.  Un `cc` en -O2 suffit (le `Makefile`
utilise `-std=gnu11`, donc `_GNU_SOURCE` est déjà dans les CFLAGS — ne pas le
re-déclarer dans un `.c`).

## `make` à la racine

| cible | fait |
|---|---|
| `all` | build complet dans `ui-android10/native/build/` |
| `check` | régénère les assets, contrôle son propre contenu, compile les 26 unités de traduction isolément |
| `assets` | `gen-tokens.py`, `gen-icons.py`, `gen-font.py`, `check-assets.py` |
| `shots` | `build/shots/` : 5 scènes en 1080p + les 23 applis en 720p (dossier ignoré par git) |
| `sizes` | poids de la bibliothèque, des binaires, des assets (+ leur taille xz) |
| `preview` | serveur d'aperçu interactif |
| `install` | `DESTDIR=$(DESTDIR) PREFIX=$(PREFIX)` — c'est ce qu'appelle le paquet Buildroot |
| `qemu` | image Buildroot + QEMU aarch64 (voir `docs/device-bringup.md`) |

Le même choses en plus verbeux : `ui-android10/native/Makefile` (cibles `all
lib check shots assets sizes install clean help`) et `scripts/build.sh`
(modes `natif cross check assets shots preview install qemu help`).

```sh
./scripts/build.sh                 # natif + rendus de controle
./scripts/build.sh cross aarch64-linux-gnu   # -j$JOBS, binaire statique si possible
JOBS=8 ./scripts/build.sh check
```

## Les trois exécutables

### `droid-shell` — le lanceur, seul propriétaire de l'écran

```
droid-shell [--fb /dev/fb0] [--profile phone-720|phone-1080|tablet|board-800|board-1024]
            [--size WxH] [--density 2.0] [--light] [--fps 60]
```

`--fps 0` laisse la boucle libre (utile pour mesurer le plafond logiciel).
Sans `/dev/fb0` le programme **s'arrête** en disant d'utiliser `drshot` : c'est
volontaire, il n'a pas de mode hors-écran caché.

### `droidapps` — une appli, plein écran, sans shell

```
droidapps --app com.droid.clock [--out frame.png] [--size WxH] [--density D]
          [--light] [--fb /dev/fb0] [--run N] [--bench N] [--list]
```

`build/droidedit`, `build/droidgit`, … sont des liens vers ce binaire : le
choix de l'appli se fait par `argv[0]`, ce qui permet d'en faire un launcher
par icône, un service systemd par appli, ou un kiosque.

### `drshot` — la cible sans la cible

```
--profile P | --size WxH --density D   cadre rendu
--scene lock|home|drawer|shade|qs|recents|power|boot
--app PKG                              ouvre un paquet a la place d'une scene
--tap X,Y  --drag X0,Y0:X1,Y1  --longpress X,Y,DUR
--frames N   frames intercalees entre les etapes (defaut 6)
--settle N   frames apres la derniere etape (defaut 12)
--out F.png  --out -   --ppm F.ppm   --each
--bench N    mesure N frames (rendu complet + rendu inactif)
--list-apps  --list-icons N  --exit-info
```

Un tap est traité par le vrai `DrPointer`, avec les frames intercalaires : les
animations sont donc à leur état réel sur l'image écrite.  `--out -` et
`--ppm -` envoient le flux sur stdout **sans aucun bruit autour** (c'est ce qui
permet `drshot … --ppm - | pnmdiff - ref.ppm`).

Un profil inconnu est une erreur : `--profile tablet-1280` ne « devine » pas
une taille, il refuse la commande (sinon la mesure portait sur 720×1280 sans
le dire).

## Aperçu interactif dans le navigateur

```sh
make preview            # puis l'URL annoncee : http://0.0.0.0:8765
make preview-check      # le meme chemin, verifie sans navigateur (19 controles)
```

`scripts/preview-server.py` n'est **pas** un émulateur, et il y a deux façons de
le pousser, toutes deux exécutées par `build/drshot` — les mêmes fichiers `.c`
que dans l'image, sans X11 ni Wayland :

| | ce qui est rendu | coût mesuré |
|---|---|---|
| **session** (défaut de la page) | un `drshot --serve` reste vivant ; la page envoie des lignes de contrôle, lit les PNG, garde l'état (scène, appli ouverte, tuiles, thème) | 13-30 ms par geste en 640x400 |
| **capture** (`GET /shot?…`) | un `drshot` par demande, gestes empilés dans l'URL (`?scene=qs&tap=…`), rien n'est retenu entre deux | 116-128 ms par rendu complet |

Le mode session est celui qui permet d'**utiliser** l'OS : un clic y est un vrai
`DrEvent` traité par `dshell_event`, un glissement y ouvre réellement le volet.
Le protocole de contrôle, les routes HTTP, les options `--profile`/`--size`
equivalentes et la vérification « ce que je vois est le rendu de la cible »
tiennent dans **`docs/08-navigateur.md`**.  Le mode capture garde la sémantique
des options de `drshot` décrite plus haut (§ « `drshot` — la cible sans la
cible ») : un aller-retour vaut une frame mesurée, affichée avec le temps réel
du rendu.

## Variables d'environnement

| variable | effet | défaut |
|---|---|---|
| `DROID_ASSETS` | dossier contenant `roboto.drp` et `icons.dri` | `/usr/share/droid`, puis `./assets`, `../assets` |
| `DROID_FB` | périphérique framebuffer (équivalent de `--fb`) | `/dev/fb0` |
| `DROID_NAV` | `gesture` : barre de navigation masquée, gestes d'bord | boutons |
| `DROID_BRIGHT` | luminosité initiale en % | 70 |
| `DROID_FILES_ROOT` | racine vue par Files, Éditeur, Dépôts, Archives, Envoi local, Lecteur | `/` (et `.` pour les applis de code) |
| `DROID_EDIT_FILE` | fichier ouvert au démarrage par l'Éditeur | premier source trouvé |
| `DROID_GIT_REPO` | dépôt que Déôts affiche | `DROID_FILES_ROOT` |
| `DROID_DOCS` | corpus lu par Documents et Navigateur | `/usr/share/droid/docs`, puis `.` |
| `DROID_PAGES` | dossier d'images manipulées par Pages | `assets-test` |
| `DROID_PHOTOS` | source d'images du Lecteur et de Galerie | `DROID_FILES_ROOT`, puis `assets-test` |
| `DROID_MUSIC` | dossier musical de Musique | `/root/music` si lisible, sinon `./assets-music` |
| `DROID_STATE_DIR` | où les applis écrivent ce qui doit survivre (historique, file, alarmes) | `/var/lib/droid` si inscriptible, sinon `$HOME`, sinon `.` |
| `DROID_TIME`, `DROID_DATE` | **forcent** l'heure et la date affichées : rendus reproductibles | heure système |
| `DROID_VERBOSE` | trace les changements d'état, le FPS du shell, les pipes des applis | muet |
| `DROID_FONT_DEBUG` | journalise le chargement du sous-ensemble | muet |
| `DROID_ROTATE` | (init) rotation appliquée à `/dev/fb0` par `fb-reset.sh` | `0` |

Deux d'entre elles méritent un mot :

* `DROID_TIME`/`DROID_DATE` existent pour que `make shots` soit **comparable** :
  deux rendus d'une même scène doivent avoir le même `md5sum`.  Les applis qui
  affichent l'heure *réelle* (Horloge, Chronomètre) ne la lisent pas, elles —
  c'est ce qui fait qu'un rendu de l'Horloge change d'une minute à l'autre.
* `DROID_STATE_DIR` est le seul endroit où une appli écrit sans y être invitée.
  Ailleurs, une écriture nécessite une action explicite de l'utilisateur
  (export `.txt` à côté de la source, rotation d'une page, `git commit`).

## Vérifier un rendu

```sh
md5sum a.png b.png                      # comparaison stricte, PNG non compresses
python3 -c "import PIL" 2>/dev/null || pip install --break-system-packages pillow
```

Les PNG écrits par `dr_png_write` sont **non compressés** (pas de zlib dans
l'image) : environ 3,7 Mo en 1080×1920.  On les compare donc par empreinte, et
on les regarde en JPEG converti (`PIL`) quand il faut un visuel léger.
