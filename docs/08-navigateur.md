# Utiliser DroidOS depuis un navigateur

Une commande, un onglet, et le shell est pilotable : gestes, applis, volet de
réglages, thème.  Ce n'est pas une maquette cliquable ni une vidéo — le
processus qui calcule les images est `build/drshot`, c'est-à-dire les mêmes
fichiers `.c` que ceux compilés dans l'image Buildroot, à l'exception du
front-end : framebuffer côté cible, PNGHTTP côté navigateur.

## Démarrer

```sh
make preview                      # construit si besoin, puis sert l'apercu
#   ->  apercu droid-shell : http://0.0.0.0:8765  (session + captures)
```

Équivalents explicites, si vous voulez contrôler un point précis :

| commande | ce qu'elle fait |
|---|---|
| `make -C ui-android10/native all` | seul prérequis : produit `build/drshot` |
| `python3 scripts/preview-server.py 8765` | sert la page, sans reconstruire |
| `./scripts/build.sh preview` | même chose via le script de build |
| `DROID_PREVIEW_HOST=127.0.0.1` | n'écouter que la boucle locale |
| `DROID_SESSION_TTL=60` | coupe le processus de session après 60 s d'inactivité |

La page écoute sur `0.0.0.0` par défaut (convenu de l'environnement de test).
**Une session ouverte expose les données réelles de la machine** : `Files`,
`Éditeur`, `Dépôts`, `Top` tapent sur `/`, sur le dépôt et sur `/proc` de
l'hôte, comme le ferait la carte.  Ne pas publier le port.

## Ce que la page permet

Dans l'ordre où ils apparaissent :

* **l'écran lui-même** — un clic est un `tap`, un maintien de 520 ms un
  `longpress`, un glissement un `down` puis des `dragto` puis un `up`.  Les
  coordonnées sont divisées par la taille réelle du profil, donc la page reste
  correcte quel que soit le zoom du navigateur ;
* **barre de navigation** — `back`, `home`, `recents`, `power`, `lock`, et les
  six scènes (`accueil`, `tiroir`, `notifications`, `réglages rapides`,
  `récents`, `verrouillé`), plus quatre glissements d'bord préréglés ;
* **les 23 applis** — un bouton par entrée du registre, exactement l'ordre et
  les paquets de `drshot --list-apps` ;
* **réglages rapides** — les douze tuiles (`tile wifi`, `tile bt`, …), le
  curseur de luminosité, le curseur de batterie avec sa case « en charge », le
  thème sombre/clair ;
* **la console** — n'importe quelle ligne du protocole, tapée telle quelle.
  `help` renvoie la liste.  C'est le chemin le plus court pour un geste que la
  page ne propose pas (`drag 540 40 540 700 12`, `notif`, `env DROID_X=1`) ;
* **le bouton « continu »** — envoie `frame` toutes les 120 ms : les animations
  en cours se déroulent et l'horloge avance.  Sans lui, une image est rendue
  par commande, ce qui suffit à voir le résultat de chaque geste ;
* **la case « animer les gestes »** — bascule la session en `animate 1` et
  branche l'image sur `/stream` : un geste produit alors seize frames, que le
  serveur cadence à la vitesse réelle du shell.  Un sélecteur donne 1×, 0,5×,
  0,25× (ralenti) ou 2×.

Trois compteurs rendent le trajet mesurable : l'aller-retour HTTP (ms), le temps
de composition annoncé par `drshot` (`X-Render-Ms`) et le temps d'encodage PNG
du serveur.  La ligne d'état de la page ajoute « file » : le nombre d'images
d'animation encore à tirer.

## Latence et fluidité, mesurées

Médiane de quarante mesures sur une connexion gardée en vie, session 640×400
@1, même machine, avant/après avoir corrigé le serveur.  Tout est mesuré dans
un seul processus avec une seule connexion gardée en vie : lancer `curl` par
mesure ajoute 4 à 6 ms de fork+exec, ce qui efface le signal autant que le
50 ms qu'on cherche :

| chemin | avant | après |
|---|---|---|
| `GET /` (la page seule) | 44,00 ms | **0,15 ms** |
| `POST /cmd state` (aucune image) | 44,00 ms | **0,35 ms** |
| `POST /cmd tap` | 49,98 ms | **5,90 ms** |
| `POST /cmd tap` + `GET /frame` | 51,60 ms | **5,99 ms** |

Les 44 ms ne venaient pas du rendu — le serveur mettait 0,18 ms à répondre à
`GET /` une fois corrigé.  Elles venaient de **Nagle** : `BaseHTTPRequestHandler`
écrit l'en-tête dans un `write()` et le corps dans un autre, sur une connexion
qu'il garde ouverte, et l'algorithme attend l'acquittement retardé du client
avant d'émettre le second segment.  D'où les deux lignes dans `class H` :
`disable_nagle_algorithm = True` et un `_send` qui envoie en-tête et corps
d'un seul `write`.  Cinq cents requêtes plus tard, le plancher n'est jamais
réapparu.

Ce qui reste est du travail réel : 1,0 ms de composition pour une image qui ne
change rien, 7 à 13 ms quand le geste redessine les couches (volet, tiroir), et
2 ms d'encodage PNG pour 640×400 — `X-Render-Ms` et `png_ms` les donnent l'un
et l'autre, que le mode capture paie aussi.
Le protocole ne renvoie pas l'image dans la réponse de `/cmd` — deux requêtes
sont nécessaires, et c'est précisément ce que supprime `/stream`.

**Fluidité.** Un geste ne doit pas être une image mais seize, sinon le volet
parait *sauter* : `animate 1` rend une frame par image d'animation, la file du
serveur les garde dans l'ordre (une seule variable « dernière image » faisait
que la deuxième écrasait la première avant que le navigateur l'ait vue), et
`/stream` attend le delta de temps virtuel entre deux images avant d'écrire la
suivante.  Mesuré sur un `scene qs` : seize frames espacées de 16,7 ms de temps
virtuel arrivent à 16,8 ms d'intervalle réel — 217 ms de geste vues en 216 ms,
et 647 ms en `speed=0.25`.

## Les deux modes du serveur

| | session | capture |
|---|---|---|
| processus | un seul `drshot --serve`, vivant | un `drshot` par demande |
| état | persiste (scène, applis ouvertes, tuiles, animations) | reconstruit à chaque fois |
| latence mesurée, 640x400 | 6,0 ms par geste (74 ms en `animate 1`), 0,35 ms pour `state` | 116-128 ms par rendu complet |
| commande | « Démarrer » | onglet « mode capture » |

Un geste rend **une** image à l'état reposé : la session démarre avec
`animate 0` et `settle 16`, soit seize frames de temps virtuel (~267 ms, la
durée des animations Material) puis une seule image.  Taper `animate 1` dans la
console donne au contraire seize frames par geste — 74 ms mesurées contre
6,0 ms, pour 1,7 Mo de PNG par geste — et c'est ce qu'on veut seulement pour
regarder une animation se dérouler : c'est exactement ce que fait la case
« animer les gestes ».

Le mode capture garde la sémantique historique (`GET /shot?scene=qs&tap=…`) :
les gestes sont **empilés** dans la requête puisque rien n'est retenu entre
deux.  Le mode session, lui, n'a pas besoin de cette pile — c'est tout l'intérêt.

## Point d'entrée HTTP

| route | méthode | corps / paramètres | réponse |
|---|---|---|---|
| `/` | GET | — | la page (`ui-android10/preview/index.html`) |
| `/session` | GET | — | `{alive, profile, w, h, density, seq, scene, app}` |
| `/session` | POST | `{"action":"start","profile":"tablet","scale":0.5}` ou `{"action":"stop"}` | l'état ci-dessus |
| `/cmd` | POST | `{"line":"tap 400 300"}` ou `{"lines":["scene qs","tile wifi"]}` | `{"reponses":[{line,answer,ms}], seq, state}` — si la dernière commande n'était pas `state`, le serveur en envoie un (0,3 ms) pour que les tuiles soient à jour |
| `/frame` | GET | `[?drain=0]` | le PNG d'une image rendue (`X-Scene`, `X-App`, `X-Render-Ms`, `X-Queue`, `X-Vnow`) ; `drain=1` par défaut tire la **plus ancienne** image encore en file, `drain=0` rend la dernière |
| `/stream` | GET | `[?speed=1]` | `multipart/x-mixed-replace`, un PNG par rendu, cadencé sur le temps virtuel ; `speed=0.25` = ralenti |
| `/queue` | GET | — | `{queued, alive}` : images d'animation encore à tirer |
| `/shot` | GET | `profile scene app light tap drag settle size density` | un PNG |
| `/bench` | GET | `frames profile scene` | les mesures `drshot --bench` |
| `/apps`, `/tokens`, `/tokens.css` | GET | — | registre, jetons de design |

`scale` ne change pas la scène rendue : il divise la taille du framebuffer *et*
la densité (`1280x800 @2` devient `640x400 @1`), donc les proportions Material
restent exactes et les images à transporter sont quatre fois plus petites.  Le
choix par défaut est 50 %.  `size` prend le pas sur le profil
(`"size":"900x1600@2"`).

## Protocole `drshot --serve`

Une ligne par commande sur stdin, sur stdout des images puis **toujours** une
ligne de réponse.  Le découpage est trivial à relire :

```
FR <largeur> <hauteur> <octets> <ms> <ms virtuel> <scene> <appli>\n<rgb24 brut>
OK <message>\n                     (ou ERR <message>\n)
```

`<rgb24>` fait exactement `largeur*hauteur*3` octets, **sans saut de ligne
final** — c'est `<octets>` qui borne la lecture, pas un délimiteur.
`<ms virtuel>` est l'horloge de la scène au moment du rendu : c'est lui que
`/stream` utilise pour cadencer les images, et sans lui seize frames émises en
30 ms se liraient neuf fois trop vite.  Les
lignes `OK`/`ERR` portent l'état, jamais l'image : un client qui n'affiche que
la dernière image ignore les `FR` sans rien casser.

| commande | effet |
|---|---|
| `tap X Y` | appui franc (l'évènement `TAP` est forcé, pas déduit d'un fling) |
| `longpress X Y [ms]` | appui long, durée par défaut 520 ms |
| `down X Y` / `move X Y` / `up X Y` / `cancel X Y` | un seul évènement pointeur, sans image pour `down`/`move` |
| `dragto X Y` | `move` **avec** rendu : ce qu'il faut pendant un glisser |
| `drag X0 Y0 X1 Y1 [pas]` | glisser complet, 8 pas par défaut, une image par pas si `animate 1` |
| `home` `back` `recents` `power` `close` `lock` | les actions système ; `back` ferme l'appli sinon va à l'accueil |
| `scene home\|drawer\|shade\|qs\|recents\|lock\|power\|boot` | scène demandée directement (nom inconnu = `ERR`) |
| `app PKG` | ouvre un paquet du registre ; inconnu = `ERR` (le shell, lui, se tait) |
| `apps` | une ligne `AP <idx> <paquet> <libellé> <icône>` par appli |
| `tile CLE [0\|1]` | bascule une tuile (sans valeur : inversion), applique ses effets |
| `theme dark\|light`, `bright 0..100`, `bat PCT [0\|1]` | thème, luminosité (curseur du volet compris), batterie simulée |
| `env NOM=valeur` | `setenv` puis force la relecture de la barre d'état ; la valeur prend tout le reste de la ligne |
| `frame [N]` | avance de N images (1 par défaut) et rend |
| `tick N` | avance de N images de temps, **sans** rendre |
| `settle N` | images d'animation rendues après un geste (0 à 60, défaut 8) |
| `animate 0\|1` | 1 = une image par image d'animation, 0 = la seule image finale |
| `state` | scène, appli, taille, verrou, `drawer/shade/qs/recents` en centièmes, `tiles=` en bits, `grid=`/`gridpx=` (défilement de la grille de tuiles) et `listpx=` (celui du tiroir), `open=` — le volet réellement posé au-dessus de la scène (`shade`, `qs`, `drawer`, `recents`, `lock`, `power`, ou `-`) |

`scene home` avec le volet ouvert est une phrase vraie et inutilisable : c'est
`open=` qui dit ce que l'on voit, et la page l'affiche à côté de la scène.  Le
compteur « rendu » de la page vient du même coup de `X-Render-Ms`, et non plus
d'un tiret permanent.
| `shot F.png`, `ppm F.ppm` | écrivent la dernière image rendue |
| `help`, `quit` | liste des commandes, fin de session |

Le temps est **virtuel** : chaque image avance l'horloge du shell de
16,667 ms.  Une scène laissée sans commande est figée, `tick 60` la fait
avancer d'une seconde.  C'est voulu — c'est ce qui permet à `make shots` et à
la session de produire des images comparables.

## Vérifier le chemin sans ouvrir d'onglet

```sh
make preview-check      # 19 controles : routes, gestes, tuiles, erreurs, identite de rendu
```

`scripts/preview-check.py` lance le serveur sur un port libre, joue une session
par HTTP (`/session`, `/cmd`, `/frame`) et attend les mêmes résultats que la
page : un glisser depuis la barre d'état qui ouvre le volet, un second qui
donne les réglages rapides, un `tile wifi` qui change le bit correspondant, une
`ERR` sur une scène inconnue.  La dernière vérification compare le PNG de la
session à celui du mode capture : **les deux empreintes doivent être
identiques** — c'est ce qui autorise « ce que je vois dans l'onglet est le
rendu de la cible ».

## Vérifier à la main que ce que vous voyez est le rendu de la cible

La comparaison se fait sans rien installer, en figeant l'heure et la date :

```sh
# terminal 1 : la session
curl -d '{"action":"start","size":"640x400@1","frame":false}' :8765/session
for l in 'env DROID_TIME=10:42' 'env DROID_DATE=dimanche 29 novembre' \
         'settle 40' 'scene home' 'frame' 'shot /tmp/v_home.png'; do
  curl -s -d "{\"line\":\"$l\"}" :8765/cmd > /dev/null
done

# terminal 2 : le chemin de capture, meme cadre
cd ui-android10/native
DROID_ASSETS=$PWD/assets DROID_TIME=10:42 DROID_DATE='dimanche 29 novembre' \
  ./build/drshot --size 640x400 --density 1 --scene home --settle 40 --out /tmp/v_cli_home.png

md5sum /tmp/v_home.png /tmp/v_cli_home.png
```

Les deux empreintes doivent être identiques (ici `e2f1624a…`, vérifié dans le
dépôt).  Une image de session et une image de `make shots` sont donc le même
calcul, pixel par pixel.  Les scènes à donnée vivante (Horloge, `Top`, `Files`,
`Bascule`) ne le seront jamais : elles lisent l'hôte, et c'est ce qu'on leur
demande.

## Limites, et où les toucher

* **une seule session à la fois** — `Session.send` sérialise les commandes, et
  deux onglets ouverts se répondent l'un à l'autre.  Le protocole n'a pas
  d'identifiant de client ; `ui-android10/native/tools/drshot.c`, fonction
  `serve`.
* **pas de clavier** — `DrEvent` connaît `DR_EV_KEY` mais le shell ne le
  consomme pas : le protocole n'a donc pas de commande `key`, et la console ne
  peut pas taper dans un champ.  Saisir du texte dans l'aperçu passe par les
  pavés dessinés par les applis qui en ont un (`web.c`, `dev.c`, `pkg.c`,
  `net.c`), comme sur une tablette sans clavier physique.  Voir `07`, §
  « Entrée de texte dans le shell ».
* **pas de multi-touch** — `DrPointer` est un pointeur unique
  (`src/ui.c`), et le navigateur non plus n'envoie qu'un `pointerdown`.
* **le PNG est fait côté Python** — `png_from_rgb()` dans
  `scripts/preview-server.py`, zlib du stdlib, filtre 0, niveau 1 : mesuré
  **2,8 ms et 52 Ko** pour 640x400, **6,8 ms et 81 Ko** pour 1280x800 (les
  niveaux 2 à 4 ne gagnent que 2 à 4 Ko pour un temps comparable).  Le C, lui,
  écrit des PNG non compressés (`dr_png_write`, 4 Mo en 1280x800) parce qu'il
  n'a pas de zlib : c'est pour cela que l'encodage transportable est du côté du
  serveur d'aperçu.
* **les frames intermédiaires sont perdues si l'onglet est lent** — le flux
  ne garde que la dernière image (`Session.latest`) : un aperçu doit être à
  jour, pas complet.  `/frame` et `/cmd` restent disponibles pour reprendre la
  main.
* **le shell ne peut pas s'éteindre ici** — `reboot(2)` est sous `DROID_POWER_OK`
  et root (`shell/main.c`) ; dans l'aperçu, le bouton d'alimentation ouvre le
  menu et le verrouille, rien de plus.
