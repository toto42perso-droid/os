# configs/tools — ce qui reste dans le dépôt, pas dans l'image

`fb-reset.sh` vit dans `../buildroot/overlay/usr/bin/` : c'est le rootfs qui
l'embarque, avec le script `S90droid` du paquet.  Ce répertoire ne contient
que des choses que l'on tape à la main pendant le bring-up.

## Vérifier le framebuffer sans lancer l'interface

```sh
drshot --size 800x480 --density 1 --scene home --out /tmp/x.png   # hors-écran
drshot --list-apps                                                 # registre
drshot --profile board-800 --scene qs --out /tmp/qs.png --light    # thème clair
```

`drshot` appelle exactement les mêmes `dshell_*` que le shell embarqué : si sa
sortie est juste, le composeur est juste.  Pour prouver que *la dalle* va bien,
on passe par le shell lui-même, lancé à la main :

```sh
droid-shell --fb /dev/fb0 --fps 60      # Ctrl-C (SIGINT) le fait sortir
```

## Injecter des gestes

Deux chemins, du plus simple au plus proche du matériel :

1. **dans le harnais** : `drshot --tap x,y --drag x0,y0:x1,y1 --longpress x,y`
   injecte au niveau de `DrPointer`, la machine à états qui reoit le doigt.
   C'est le geste complet (slop, dtection de long-press, fling, ressort) qui
   est rejou, pas un clic simul.
2. **sur la cible** : `evtest /dev/input/event3` pour lire le capacitif, puis
   `evemu-play /dev/input/event3 gestes.ev` (paquet `evemu`) pour rejouer un
   enregistrement.  Le shell consomme `event*` directement, sans couche
   intermédiaire : ce qu'`evtest` montre est ce que le shell voit.

## Lire l'état du système

```sh
cat /run/droid/state        # wifi=1 bt=0 dnd=0 brightness=64 dbm=-47
ls /dev/input/event*        # le shell ouvre tout ce qui a un nom lisible
dmesg | grep -i 'fb0\|simplefb\|drm'
```

## Arrêter l'interface

`SIGTERM`/`SIGINT` quittent avec le code 0 : `S90droid` ne relance alors pas
le démon (c'est la sortie « demandée »).  Toute autre sortie (code ≠ 0) est
relancée après une seconde.  Le bouton d'alimentation physique (`KEY_POWER`,
code 116) ouvre le menu d'alimentation au lieu de tuer le shell.
