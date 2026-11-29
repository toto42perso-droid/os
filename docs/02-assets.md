# 02 — Les assets : un seul sens de circulation

## Principe

Le code C ne connaît **aucune** valeur de design en dur et **aucun** SVG. Tout
part d'une description JSON unique, est généré en fichiers binaires compacts,
puis est **vérifié** à chaque build. Le chemin ne se parcourt jamais à
l'envers : on ne « corrige pas » un `tokens.h` à la main.

```
  ui-android10/design/tokens.json
        |
        +-- scripts/gen-tokens.py --+--> ui-android10/native/include/dr/tokens.h   (#define, enums)
        |                           +--> ui-android10/preview/tokens.css           (apercu navigateur)
        |
  ui-android10/icons/svg/*.svg  (235 tracés Material Design Icons)
        |
        +-- scripts/gen-icons.py ----> ui-android10/native/assets/icons.dri
        |
  third_party/roboto/Roboto-{Regular,Medium,Bold}.ttf
        |
        +-- scripts/gen-font.py -----> ui-android10/native/assets/roboto.drp
        |
  scripts/check-assets.py  <---------- lit AUSSI tout le code C
        |
        +--> échoue si un nom d'icône cité n'existe pas dans icons.dri,
             échoue si un caractère non ASCII cité n'est pas dans le
             sous-ensemble de police, échoue si tokens.h et tokens.css
             divergent de tokens.json.
```

`scripts/fetch-roboto.sh` (ré)écrit `third_party/roboto/` depuis le dépôt
`google/fonts` quand on veut changer d'instance de Roboto.

## `icons.dri` — 235 icônes en 54 Ko

Format texte, chargé par un `fread` + `sscanf`, sans allocation intermédiaire :

```
DRI1 235 24
access_alarms\tM22 5.7 l-4.6 -3.9 -1.3 1.5 4.6 3.9 L22 5.7 z M7.9 3.4 L6.6 1.9 ...
account_box\tM...
```

`DRI1`, le nombre d'entrées, puis la grille d'origine (24 = viewBox Material).
Chaque ligne = `nom TAB commandes`, les commandes étant le sous-ensemble SVG que
sait tracer `src/path.c` (`M L H V C Q Z`, relatifs et absolus). Le nom est un
index : `dr_icon_index("wifi")` renvoie l'entrée, et `dr_icon_draw_in(surface,
"wifi", rect, couleur)` trace dans le rectangle.

**Conséquence de ce format** : `head -2 assets/icons.dri` se lit à l'œil, et
`grep -c '^\S\+	t'` compte les icônes. Pas de zlib, pas de XML, pas de
dépendance.

## `roboto.drp` — 752 Ko (107 Ko compressés), 1 029 tracés

Le fichier contient **343 codepoints × 3 graisses** : `make check` annonce les
343, `grep -c '^G '` les 1 029. Ce sont les mêmes nombres vus de deux côtés.

```
DRP1 1000
F Regular 1000
<codepoint> <avancee> <boite> <commandes...>
```

Le générateur **sous-ensemble** la police : il n'embarque que les 343
codepoints réellement utilisés par les libellés du shell, des 23 applis et des
documents lus par `Documents`/`Navigateur`. C'est ce qui fait tenir une police
complète (65 000 glyphes, 17 Mo de tracés) dans moins d'un mégaoctet.

Corollaire, et c'est la règle la plus souvent ignorée par qui ajoute un texte :

* un accent, une cédille, un € ou un -> **déjà utilisé ailleurs** passe ;
* un caractère **nouveau** doit entrer dans le sous-ensemble : relancer
  `make assets`, sinon le glyphe est rendu par une boîte vide ;
* les **emoji ne sont pas** dans Roboto : tracer une forme avec les primitives
  (`dr_fill_circle`, `dr_icon_draw_in`) plutôt que d'écrire un pictogramme en
  caractère.

`scripts/check-assets.py` compare les caractères non ASCII cités dans le code
aux codepoints présents dans `.drp` et fait échouer `make check` si un manque.

## Les jetons

`design/tokens.json` porte les couleurs Material (palette 200/500/700, rôles
`surface`, `on_surface`, `primary`, `scrim`…), l'échelle typographique
(caption -> display), les formes de coins, les durées et les interpolateurs.
`gen-tokens.py` en tire un en-tête C sans dépendance et une feuille CSS pour
l'aperçu navigateur : les deux sont **régénérés**, jamais édités, et leur
cohérence avec le JSON est une des vérifications de `make check`.

## Ajouter / retirer

| je veux… | je touche à | puis |
|---|---|---|
| une icône de plus | déposer le SVG dans `ui-android10/icons/svg/` | `make assets` |
| changer un bleu, une durée, un rayon | `design/tokens.json` | `make assets` |
| un texte avec un caractère neuf | le code, directement | `make assets && make check` |
| une graisse / une taille supplémentaire | `scripts/gen-font.py` (liste d'instances) | `make assets` |
| robuster la chaîne | `scripts/check-assets.py` | `make check` |

## Contrôler sans rien générer

```sh
build/drshot --list-icons            # les 235 noms, un par ligne
build/drshot --exit-info             # glyphes charges par graisse, assets trouves
python3 scripts/check-assets.py      # ce que fait `make check`
```

La recherche d'assets suit un ordre unique, documenté dans `src/app.c` :
`$DROID_ASSETS`, `/usr/share/droid`, `./assets`, `../assets`. Un shell qui ne
trouve ni police ni icônes le dit sur stderr et rend des rectangles à la place
des glyphes — jamais un plantage.
