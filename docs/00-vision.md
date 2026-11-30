# 00 — Vision, cible, principes

## Le projet

Partir d'un dépôt vide (un seul ligne de `README.md`) et obtenir la **partie
visiblement Android** d'un système embarqué : ce que l'on voit, ce que l'on
touche, ce que l'on lance — sans embarquer un AOSP ni un serveur graphique.

Le contrat de départ, et il n'a pas changé :

1. ça doit tourner sur une tablette ou un écran connecté Linux, avec très peu de
   RAM et pas de pilote graphique exploitable ;
2. ça doit être **compréhensible en lisant le code** : une personne doit pouvoir
   suivre un tap du doigt depuis `/dev/input/eventN` jusqu'au pixel posé dans
   `/dev/fb0` ;
3. rien de faux à l'écran : si une donnée n'est pas accessible, l'interface le
   dit, elle ne la simule pas.

## Cible matérielle supposée

| contrainte | valeur retenue | conséquence dans le code |
|---|---|---|
| RAM | 512 Mo (1 Go sur les tablettes) | un seul processus, pas de JVM, pas de GTK |
| GPU | absent ou sans pilote libre | composition logicielle 32 bits, `dr_surface_*` |
| écran | 800×480 à 1080×1920, tactile multi-points | densité variable (`--density`), dp/sp partout |
| stockage | rootfs squashfs/ext4 Read-only pour le système | écritures dans `$DROID_STATE_DIR`, `/tmp`, ou à côté du fichier ouvert |
| Linux | ≥ 4.9, `fbdev` + `evdev` | aucun appel à DRM/KMS, aucun lien vers libinput |

## Principes de conception

**Un seul binaire par fonction, zéro dépendance.** La bibliothèque de rendu
(`src/*.c`) ne lie que libc et libm. Les assets (police, icônes) sont des
fichiers binaires générés, relus en 3 ms au démarrage, jamais parseés en XML.

**Les jetons de design sont la source unique.** `ui-android10/design/tokens.json`
produit à la fois l'en-tête C (`tokens.h`), la feuille CSS de l'aperçu et le
contrôle d'assets. Modifier une couleur Material sans repasser par là est un
bug : `make check` le signale.

**Le dp avant le pixel.** Tout ce qui est taille d'usage passe par `dr_dpi()` /
`dr_sp()` : la même appli tient sur une dalle 800×480 à densité 1 et sur du
1080×1920 à densité 3 sans changer une ligne.

**Une appli = une table de fonctions.** `DrAppDef` (create/draw/event/tick/
destroy) et rien d'autre. Le shell n'a aucune connaissance du contenu des
applis ; les applis n'écrivent jamais au framebuffer directement.

**Jamais bloquer le compositeur.** Toute opération lente (un `git status`, un
`unzip -l`, une file de téléchargement) passe par `DrProc`
(`apps/procrun.h`) : un fils, un tube non bloquant, une pompe appelée à chaque
image. Le shell reste à 60 images/s pendant qu'un `ffmpeg` travaille.

**Vérifiable sans matériel.** `drshot` rend exactement la même scène avec le même
code que la cible ; `make check` compile chaque unité isolément et vérifie que
chaque nom d'icône cité dans le code existe dans `icons.dri` et que chaque
caractère non ASCII cité existe dans le sous-ensemble de police. Un rendu qui
change est visible par `md5sum`.

## Non-buts, assumés

* **Pas de navigateur web réel.** Un moteur web (Gecko, Chromium) est un projet
  de 10 Go de build et des centaines de Mo de RAM. `com.droid.web` est donc une
  liseuse de documents locaux qui *ressemble* à l'expérience demandée (onglets,
  barre d'adresse servant à la recherche, rendu du Markdown) et le dit.
* **Pas de suite bureautique.** OnlyOffice/LibreOffice exigent Qt/GTK. La
  demande est couverte côté *usage* par `Documents` (Markdown -> texte, export
  écrit sur le disque) et `Pages` (rotation, ordre, retrait de pages).
* **Pas de gestion de fenêtres, de sessions, d'utilisateurs multiples.**
* **Pas de sons système, pas de cloisons (namespaces), pas de politique de
  sécurité applicative** : le shell tourne en tant que root sur sa VT, comme
  le ferait n'importe quel `weston` ou `cage`
  minimal.
* **Pas de thème dynamique par appli** : le thème est global, installé par le
  shell (`dr_theme_install`), les applis ne font que le lire.

## Correspondance avec la liste d'applis demandée

L'arbitrage imposé était « *sauf si déjà alternative présente ou l'app
elle-même* ». Ce qui a donné, pour les 14 demandes :

| demandé | décision | ce qui existe |
|---|---|---|
| Firefox + uBlock | **doublon écarté** : `com.droid.web` est déjà le navigateur tactile de l'image | liseuse locale, aucun réseau simulé |
| Tailscale | **à créer** (UI native + CLI réel) | `com.droid.vpn` |
| RustDesk | **à créer** | `com.droid.remote` |
| LocalSend | **à créer** | `com.droid.send` |
| OnlyOffice | **écarté comme app lourde**, remplacé par l'usage | `com.droid.docs` |
| PDF Arranger | **écarté comme app lourde**, rendu par l'usage | `com.droid.pages` |
| PeaZip | **écarté (GUI Qt), mais l'app elle-même n'existait pas** -> frontal natif | `com.droid.archive` |
| mpv + contrôleur tactile | **à créer** | `com.droid.video` |
| yt-dlp | **à créer** | `com.droid.dl` |
| Geany | **à créer** (et préféré à OnlyOffice pour 512 Mo) | `com.droid.edit` |
| Git / dépôts GitHub | **à créer** | `com.droid.git` |
| FFmpeg | **à créer** | `com.droid.conv` |
| htop | **à créer** | `com.droid.top` |
| Transfert de fichiers / gestion de fichiers | **déjà couvert** | `com.droid.files` |

Les applis X11/GTK/Qt (Firefox, LibreOffice, PeaZip en sa version graphique) ne
sont pas mises dans l'image et ne le seront pas : `configs/README.md` explique
pourquoi en une section, et `docs/device-bringup.md` dit ce qu'il faudrait pour
le faire malgré tout.
