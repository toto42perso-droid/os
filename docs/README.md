# Documentation

Huit documents, un par sujet.  Ils sont installés dans l'image
(`/usr/share/droid/docs`) et se lisent donc aussi dans l'application `Documents`
de la carte — c'est pour cela qu'`make check` vérifie que chaque caractère qu'ils
contiennent bien dans le sous-ensemble de police.

| document | répond à |
|---|---|
| [00-vision.md](00-vision.md) | pourquoi ce dépôt existe, sur quel matériel, avec quels principes — et pourquoi Firefox/OnlyOffice/PeaZip ne sont pas dedans |
| [01-architecture.md](01-architecture.md) | trois exécutables, une bibliothèque ; couches, boucle d'image, politique de peinture, contrat d'une appli |
| [02-assets.md](02-assets.md) | `tokens.json` -> en-tête C + CSS ; SVG -> `icons.dri` ; TTF -> `roboto.drp` ; ce que contrôle `check-assets.py` |
| [03-build-run.md](03-build-run.md) | `make`, `scripts/build.sh`, les options des trois binaires, les variables d'environnement, comment vérifier un rendu |
| [04-applications.md](04-applications.md) | les 23 applis, ce qu'elles lisent de réel, le modèle `DrProc`, ajouter une 24e appli |
| [05-shell-scenes.md](05-shell-scenes.md) | ordre d'empilement, barre d'état, navigation, accueil, tiroir, volet, récents, verrouillage, alimentation |
| [06-performance.md](06-performance.md) | méthode de mesure, coût par profil/scène/appli, les trois optimisations qui ont compté, mémoire, ce qui reste cher |
| [07-roadmap.md](07-roadmap.md) | limites assumées, chacune avec le fichier à toucher et la façon de vérifier que c'est réglé |
| [08-navigateur.md](08-navigateur.md) | `make preview` : la session pilotable dans le navigateur, le protocole `drshot --serve`, les routes HTTP, ce que l'aperçu ne peut pas faire |
| [device-bringup.md](device-bringup.md) | noyau, image Buildroot, QEMU, init, permissions, diagnostic système, et les `md5sum` à comparer |

## Par où commencer selon ce que vous voulez faire

**Voir l'interface en 1 minute, sans matériel**

```sh
make && make preview        # puis http://0.0.0.0:8765 dans un onglet
make preview-check          # le verifier sans ouvrir d'onglet
```

L'aperçu est une **session** : le shell tourne dans un processus vivant, la
page envoie les gestes et reçoit les images (`08`).  `03` suffit pour les
options en ligne de commande, `05` pour savoir ce que chaque geste doit faire.

**Comprendre un pixel affiché** — lire dans l'ordre `01`, `02`, `05`, puis le
code : `src/core.c` (remplissages), `src/text.c` (police), `shell/shell.c`
(empilement), `apps/appkit.h` (ce que réutilisent les applis).

**Ajouter une application** — `04` en entier, puis `ui-android10/native/apps/pkg.c`
comme le plus court modèle complet, puis la checklist du § « Ajouter une 24e
application ».

**Rendre l'interface plus rapide** — `06` (mesurer d'abord), `01` (le filtre
d'inactivité), et seulement ensuite `src/core.c`.

**Booter une carte** — `device-bringup.md`, puis `configs/README.md` pour les
defconfigs et les paquets.

## Conventions de ces documents

* Les commandes sont copiables telles quelles depuis la racine du dépôt, sauf
  mention contraire (`cd ui-android10/native`).
* Les chiffres de performance viennent d'une machine de référence unique
  (sandbox x86-64, un cœur, `-O2`, composition logicielle) et sont reproductibles
  avec la commande donnée en tête de `06`.
* Un comportement absent du code est écrit comme absent.  Ce qui n'existe pas
  (notifications poussées, recherche du tiroir, multi-fenêtres) est dans `07`,
  pas dans une phrase qui le laisse entendre.
