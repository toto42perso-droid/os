# 04 — Les 23 applications

## Table

Le registre est dans `src/app.c` (`g_apps[]`) : paquet, libellé vu par le
lanceur, icône (nom dans `icons.dri`), binaire de lancement, catégorie, favoris
de l'accueil, place dans le dock.  `make check` vérifie que chaque icône citée
existe.

| # | paquet | libellé | cat. | fichier | ce qu'il lit de réel | binaire appelé |
|---|---|---|---|---|---|---|
| 0 | `com.droid.files` | Fichiers | Outils | `files.c` | `opendir`/`stat` sous `$DROID_FILES_ROOT` (défaut `/`) | — |
| 1 | `com.droid.web` | Navigateur | Outils | `web.c` | corpus Markdown de `$DROID_DOCS` | — |
| 2 | `com.droid.settings` | Paramètres | Système | `settings.c` | thème, luminosité, tuiles, batterie, stockage réels | — |
| 3 | `com.droid.mine` | Démineur | Jeux | `games.c` | — (grille générée, drapeau par appui long) | — |
| 4 | `com.droid.tetris` | Blocs | Jeux | `games.c` | — | — |
| 5 | `com.droid.g2048` | 2048 | Jeux | `games.c` | meilleur score persisté | — |
| 6 | `com.droid.pairs` | Paires | Jeux | `games.c` | — | — |
| 7 | `com.droid.gallery` | Galerie | Médias | `media.c` | PPM décodés par `dr_ppm_load` sous `$DROID_PHOTOS` | — |
| 8 | `com.droid.clock` | Horloge | Outils | `clock.c` | horodatage du compositeur, alarmes dans `$DROID_STATE_DIR` | — |
| 9 | `com.droid.music` | Musique | Médias | `media.c` | playlist du dossier `$DROID_MUSIC` | lecteur audio de l'image |
| 10 | `com.droid.calc` | Calcul | Outils | `calc.c` | historique persisté dans `$DROID_STATE_DIR` | — |
| 11 | `com.droid.edit` | Éditeur | Code | `dev.c` | `$DROID_EDIT_FILE`, sinon premier source sous `$DROID_FILES_ROOT` | — (écriture réelle) |
| 12 | `com.droid.git` | Dépôts | Code | `dev.c` | `git -C $DROID_GIT_REPO status/log/diff --stat` | `git` |
| 13 | `com.droid.top` | Moniteur | Système | `dev.c` | `/proc/stat`, `/proc/meminfo`, `/proc/loadavg`, `/proc/<pid>/stat` | — + `kill()` réel |
| 14 | `com.droid.vpn` | Réseau privé | Réseau | `net.c` | `/sys/class/net`, sortie de `tailscale status --peers` | `tailscale up/down/status` |
| 15 | `com.droid.send` | Envoi local | Réseau | `net.c` | fichiers réels sous `$DROID_FILES_ROOT`/`$HOME` | — (proto LocalSend, progression réelle du fichier) |
| 16 | `com.droid.remote` | Bureau distant | Réseau | `net.c` | `/etc/machine-id` (id), sortie du démon | `rustdesk --server`, `rustdesk --connect` |
| 17 | `com.droid.dl` | Téléchargements | Réseau | `pkg.c` | file persistée dans `$DROID_STATE_DIR/droid-dl.txt` | `yt-dlp --newline --no-playlist` |
| 18 | `com.droid.docs` | Documents | Bureautique | `office.c` | `.md` de `$DROID_DOCS` | — (export `.txt` écrit sur le disque) |
| 19 | `com.droid.pages` | Pages | Bureautique | `office.c` | images de `$DROID_PAGES` | — (rotation = transposition de pixels + `dr_png_write`) |
| 20 | `com.droid.archive` | Archives | Outils | `pkg.c` | `unzip -l` / `tar -tzvf` | `unzip`, `tar`, `zip -r` |
| 21 | `com.droid.video` | Lecteur | Médias | `mediax.c` | séquence d'images, statut `mpv` | `mpv --really-quiet --no-video` |
| 22 | `com.droid.conv` | Convertisseur | Médias | `mediax.c` | `out_time_us=` de ffmpeg | `ffmpeg` |

## Le modèle de délégation : `DrProc`

Une appli **ne lance jamais** un programme de façon bloquante — le compositeur
n'a pas de thread de secours.  `apps/procrun.h` fournit le seul pattern admis :

```c
DrProc pr;  dr_proc_reset(&pr);
dr_proc_start(&pr, "git", "-C", repo, "status", "--short", NULL);  /* fork + tube non bloquant */
...
dr_proc_pump(&pr);        /* a chaque image : lit le tube, complete pr.log */
if (pr.done) printf("code %d\n", pr.exitcode);
```

`DrProc` porte `pid`, `fd`, un `log[6144]` (circulaire, les derniers octets
seulement), `done`, `exitcode`, le `cmd[]` lisible affiché à l'écran, et
`missing` — posé par `dr_proc_start*` quand `dr_proc_which()` n'a pas trouvé le
binaire dans le `PATH`.  Une variante `dr_proc_startv(p, argv)` accepte une
`argv` déjà construite (c'est ce qu'utilisent `git` à trois processus et le
constructeur de ligne de commande de `ffmpeg`).

Conséquences pratiques, toutes volontaires :

* **jamais de donnée inventée** : le texte affiché est la sortie du programme.
  `top` affiche les pourcentages issus du delta de deux lectures de `/proc/stat`,
  l'onglet « Dépôts » les lignes exactes de `git status --short`, `Pages` le nom
  réel des fichiers ;
* **binaire absent -> l'appli le dit** : « binaire absent de l'image », avec le
  nom du paquet à activer dans la defconfig (`BR2_PACKAGE_DROID_APP_*`, voir
  `configs/README.md`).  Aucun faux listing, aucun faux débit ;
* **le fils ne bloque pas l'UI** : `--bench` sur `com.droid.git` (trois pipes
  ouvertes) descend à 7,3 ms/image, et `com.droid.remote` à 13,5 ms ;
* **pas de shell** : `dr_proc_startv` passe un `argv` à `execvp`, donc ni
  injection par point-virgule, ni dépendance à `/bin/sh` dans l'image.

## Ce que les applis s'autorisent à écrire

| écriture | où | déclenchement |
|---|---|---|
| état de préférence (historique, file, alarmes) | `$DROID_STATE_DIR/.droid-<app>` | à chaque changement, sans demander |
| export texte d'un document | à côté du `.md`, extension `.txt` (repli `/tmp` siRead-only) | tap sur « Exporter » |
| page tournée / retirée | réécrit le fichier image, ou `<src>-rot.png` | tap sur Pivoter / Retirer |
| dépôt git | `git add`, `git commit`, `git push` | bouton « Stager », « Commiter », « Pousser » (avec confirmation) |
| archive | extrait dans `/tmp/droid-extract-<nom>`, crée par `zip -r` | onglet Extraire / Créer |
| fichier de code | le fichier ouvert lui-même | bouton « Enregistrer » |

## Ajouter une 24e application

1. `ui-android10/native/apps/monfichier.c`, en copiant la charpente d'un
   voisin (`apps/pkg.c` est le plus court des deux-tiers) : `struct`, `draw`,
   `event`, `tick`, `create`, `destroy`, puis la table
   `const DrAppDef droid_monapp_appdef = { .id = "com.droid.monapp", .label = …
   , .icon = …, .bg = 0x121212, … };`
2. `src/app.c` : un `extern const DrAppDef droid_monapp_appdef;` et une entrée
   dans `g_apps[]` (paquet, libellé, **icône existante**, binaire, catégorie,
   favori, dock, adresse de la table).  Libellé et icône doivent être identiques
   dans les deux endroits — `make check` contrôle l'icône, la parité des
   libellés est une convention de ce dépôt.
3. `Makefile` : ajouter `droidmonapp` à `APP_LINKS` (le lien sera créé dans
   `build/` et installé par le paquet).
4. Textes en français, caractères déjà dans le sous-ensemble de police ; sinon
   `make assets`.
5. Vérifier : `make check`, puis

```sh
DROID_ASSETS=$PWD/assets ./build/drshot --profile phone-1080 --app com.droid.monapp \
    --tap 540,700 --settle 8 --out /tmp/monapp.png
```

6. Facultatif : l'option Buildroot qui installe le binaire réel
   (`configs/buildroot/package/droid-shell/Config.in`) et la ligne dans le
   tableau de `configs/README.md`.

Le contrat à respecter : tout dessiner dans `area`, relire `dr_theme()` à
chaque image, ne rien muter dans `draw()` (les animations se calculent dans
`tick()`), ne jamais bloquer dans `event()`, et libérer dans `destroy()`.
