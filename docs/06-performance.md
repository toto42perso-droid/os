# 06 — Performance mesurée

## Comment ces chiffres sont obtenus

```sh
cd ui-android10/native
DROID_ASSETS=$PWD/assets DROID_TIME=10:42 DROID_DATE="dimanche 29 novembre" \
  ./build/drshot --profile phone-1080 --scene qs --bench 60 --out /dev/null
```

`--bench N` enchaîne N fois `dshell_tick` + `dshell_render` sur une surface
hors-écran et affiche la moyenne, le pire et le meilleur.  La ligne
`sans changement` est le **même** enchaînement avec le filtre d'inactivité
actif : elle dit ce que coûte une image pendant que l'écran est figé.
Aucune optimisation n'est admise dans ce dépôt sans avant/après mesuré ici.

Machine de référence : sandbox x86-64, un cœur, gcc -O2, composition
logicielle, **pas de SIMD, pas de GPU**.  Une carte ARM embarquée typique
(Cortex-A53 à 1 GHz) se situe entre 2 et 4 fois plus lente sur ce genre de
boucle pixel par pixel : les chiffres ci-dessous sont donc à lire comme des
bornes hautes de ce que la machine de référence encaisse à 60 images/s.

## Coût d'une image complète, scène d'accueil

| profil | dalle | densité | rendu complet | écran figé |
|---|---|---|---|---|
| `phone-1080` | 1080×1920 | 3,0 | **5,23 ms** (191 FPS) | 0,19 ms |
| `phone-720` | 720×1280 | 2,0 | 2,26 ms (443 FPS) | 0,08 ms |
| `tablet` | 1280×800 | 2,0 | 2,77 ms (361 FPS) | 0,08 ms |
| `board-1024` | 1024×600 | 1,5 | 1,73 ms (580 FPS) | 0,06 ms |
| `board-800` | 800×480 | 1,0 | **0,97 ms** (1035 FPS) | 0,03 ms |

Le budget de 16,7 ms est donc tenu partout sur la scène de référence, avec une
marge de 3 à 17 fois.  Le plafond réel est le `poll` plus la composition, pas le
matériel : avec `--fps 0` la boucle tourne au maximum de ce que le CPU donne.

## Coût par scène (phone-1080, 30 images)

| scène | ms/image | ce qui paie |
|---|---|---|
| `home` | 5,3 | deux `blit` de couches pleines (7,4 ms pour un plaquage 1080×1920 seul, mesuré) |
| `lock` | 18,1 | horloge géante (glyphes rastérises puis fondus) + fond d'écran + flou du scrim |
| `power` | 21,9 | trois gros arrondis AA + scrim |
| `shade` | 24,8 | cartes de notification, chacune : ombre + fond AA + texte + icônes |
| `drawer` | 36,7 | feuille pleine hauteur + accueil mis à l'échelle pendant l'ouverture |
| `recents` | 49,2 | six vignettes retravaillées à l'échelle + scrim |
| `qs` | 53,4 | douze tuiles (ombrage + fond AA + commutateur + deux textes) + volet |

**Ces chiffres sont le pire cas** : ils recomposent tout à chaque image.  En
usage réel, aucune de ces scènes n'est recomposée au repos (voir le filtre
d'inactivité, `docs/01-architecture.md`), et pendant un geste le shell ne compose
que la scène concernée, pas l'arbre d'applications.

## Coût par application (phone-1080, 30 images)

| paquet | ms/image | paquet | ms/image |
|---|---|---|---|
| `web` | 2,6 | `dl` | 5,1 |
| `settings` | 3,9 | `top` | 4,0 |
| `docs` | 5,8 | `edit` | 5,1 |
| `archive` | 5,4 | `conv` | 5,9 |
| `git` (trois pipes ouvertes) | 7,3 | `send` | 10,3 |
| `pages` (décode des images) | 11,3 | `vpn` | 12,1 |
| `remote` (pavé + démon) | 13,5 | `video` (image plein écran mise à l'échelle) | 20,3 |

Les applis qui **lancent un processus** ne paient pas ce processus dans l'image :
`git` à 7,3 ms, `top` à 4 ms, `conv` à 5,9 ms.  La plus chère (`video`) est
dominée par la mise à l'échelle bilinéaire d'une image vers le plein écran.

## Les quatre optimisations qui ont compté

Mesures brutes avant/après, même harnais (`/tmp` d'un côté, le même `blit` de
l'autre) :

| changement | avant | après | effet système |
|---|---|---|---|
| `dr_elevation_shadow` : neuf rectangles arrondis concentriques -> deux couches arrondies (la seconde portée vers le bas) | 4,44 ms la tuile · 39,0 ms pour douze | **1,56 ms** · **13,6 ms** | `qs` 64,0 -> 53,4 ms ; `drawer` 71,3 -> 39,7 |
| `dr_surface_blit_scaled` (filtre bilinéaire) : tables de colonnes pré-calculées + interpolation 8 bits par canal au lieu de quatre flottants par pixel | 57,6 ms le plein écran | **26,0 ms** | `recents` 106,9 -> 49,2 ; `video` 44,7 -> 20,3 |
| filtre d'inactivité dans `dshell_render` | toute image recomposée | 0,03 à 1,8 ms | écran figé ≈ 0 % d'un cœur |
| serveur d'aperçu : `disable_nagle_algorithm` + en-tête et corps écrits d'un seul `write` (`scripts/preview-server.py`) | 44,00 ms par requête, quel que soit le travail | **0,15 ms** | aller-retour d'un geste 51,6 -> 6,0 ms ; un geste animé (32 images) 100 -> 74 ms |

Deux règles en sont sorties, écrites dans le code :

* **une ombre ne se peint pas sous la carte** : seule la bande extérieure sert,
  et deux couches suffisent pour les élévations 1 à 24 dp ;
* **un `blit_scaled` ne doit pas refaire le calcul de mapping par pixel** : la
  colonne source ne dépend pas de la ligne.  Le chemin sans filtre (`filter = 0`)
  reste le moins cher pour un simple plaquage.

## Mémoire

À 1080×1920, une surface fait 1080·1920·4 = **7,9 Mo**.  Le shell en possède :

```
front + back du fb     15,8 Mo   deux pages, si le pilote expose yres_virtual >= 2*yres
wall                  ~15,8 Mo   fond d'ecran + accueil, caches a la pleine taille
drawer_layer          ~7,9 Mo    hauteur de la liste, pas de la dalle
vignettes des recents  ~1 Mo     une surface de la taille de la carte, a la demande
cache de glyphes      ~0,2 Mo    pool de 4096 tuiles, bitmaps de couverture a la demande
```

soit **un peu plus de 40 Mo** de surfaces résidentes, plus les données propres à
l'appli ouverte (liste de fichiers, pages décodées, archive en cours).  Sur une
carte à 512 Mo, l'enveloppe complète — noyau, shell, une appli — reste sous les
80 Mo.  À 720×1280 les mêmes couches tiennent dans 10 Mo, et à 800×480 dans
5 Mo.  Le sous-ensemble de police (752 Ko) et les icônes (54 Ko) sont lus en
entier au démarrage, une lecture chacun.

Les quelques `DrProc` des applis qui délèguent (`git`, `vpn`, `remote`,
`archive`, `dl`, `video`, `conv`) coûtent 6 Ko de tampon de log chacun.

## Ce qui reste cher, et par quoi ce remplacerait

* **le remplissage arrondi anti-aliasé** (`dr_fill_rrect_aa`, ~10 ns par pixel à
  1080p) : il évalue une couverture par ligne et quatre sous-lignes dans les
  angles.  La voie royale est une **masque de coins pré-rastérisé** par rayon,
  réutilisé d'une image à l'autre, et un `memset`-style pour les lignes
  centrales ;
* **le plaquage de couches pleines** : deux `blit` de 2 M pixels = 15 ms d'un
  budget de 16,7.  Un composition par **rectangles de damage** (déjà suivis par
  `dr_surface_damage`) permettrait de ne copier que la zone sale ;
* **le flou des scrims** est fait par moyenne de boîte à pleine
  résolution avant réduction : un pré-filtrage 2×2 avant le flou diviserait son
  coût par quatre sans différence visible à ce rayon ;
* **les vignettes des récents** sont rendues en pleine taille de la scène puis
  réduites : les rendre directement dans la surface de la vignette supprimerait
  un aller-retour de 8 Mo par tâche ;
* à l'échelle du système, **un `memcpy` par ligne** dans `dr_fb_flip` (quand le
  pilote refuse `FBIOPAN_DISPLAY`) est le vrai goulot sur les dalles 1080p :
  un pilote avec page-flip divise le coût de présentation par deux.
