# Amener l'interface sur une carte

Ce document est le pendant matériel de `configs/` : ce que le noyau doit exposer,
comment l'image est fabriquée, ce que l'init lance, et comment diagnostiquer un
écran noir sans deviner.

## Ce que le shell exige du système

| besoin | comment le shell le consomme | si absent |
|---|---|---|
| un framebuffer 32 bits RGBA `0:8:8:8:8` | `dr_fb_open` force `FBIOPUT_VSCREENINFO` ; `fb-reset.sh` le prépare avant | le shell refuse de démarrer et le dit |
| page-flip | `FBIOPAN_DISPLAY` ; repli `memcpy` + `FBIOPAN` sur `yres_virtual` | un plaquage de 8 Mo par image à 1080p (mesuré) |
| événements tactiles | `poll` sur chaque `/dev/input/event*` déclarant **les deux** `ABS_MT_POSITION_X` **et** `ABS_MT_POSITION_Y` (`touch_open`) | message sur stderr, rendu seul |
| clavier | `EVIOCGKEY` pour l'état des touches (utilisé par les applis de saisie) | silencieux |
| batterie | `/sys/class/power_supply/*/capacity` (+ `status`) | l'état vient de `DROID_BRIGHT`/valeurs par défaut |
| luminosité | première entrée de `/sys/class/backlight`, `max_brightness` mis à l'échelle | rien n'est écrit (développement) — `DROID_BACKLIGHT=0` force ce silence |
| état persistant | `/run/droid/state` en écriture (`wifi=`, `bt=`, `dnd=`, `brightness=`, `dbm=`) | cache mémoire seulement |
| horloge | `CLOCK_MONOTONIC` pour les animations, heure locale pour la barre d'état | — |

Le fragment `configs/kernel/droid.fragment` est exactement cette liste vue du
côté noyau : `FB`, `FB_SIMPLE`, `FB_DEVICE`, evdev, `INPUT_TOUCHSCREEN`,
`TOUCHSCREEN_EDT_FT5X06` (capacitif très courant), `VT_CONSOLE`, `ZRAM`.  **Un
détail à retenir** : `CONFIG_FRAMEBUFFER_CONSOLE=n`.  La console qui écrit par-dessus le
framebuffer produit des artefacts de texte dans l'angle — c'est le premier signe
d'un bring-up incomplet, et `fb-reset.sh` détache `vtcon1` en dépannage.

## Image Buildroot

L'arbre `external` fourni est autonome : `configs/buildroot/` contient la
description (`external.desc`), un `Config.in`, deux defconfigs, le paquet
`droid-shell` (Makefile + init sysv + unit systemd) et l'overlay `usr/bin`.

```sh
git clone --depth 1 https://git.buildroot.net/buildroot ~/br
make -C ~/br O=~/br/out BR2_EXTERNAL=$PWD/configs/buildroot droid_shell_qemu_defconfig
make -C ~/br O=~/br/out -j"$(nproc)"
```

On **pointe** l'arbre `external` là où il est, on ne le copie pas : le paquet
`droid-shell` lit ses sources dans `$(BR2_EXTERNAL_DROID_PATH)/../ui-android10/native`,
donc une copie isolée de `configs/buildroot` dans l'arbre Buildroot casse ce
chemin (et Buildroot moderne veut justement que l'external soit hors du sien).

Sur une carte, partir de `droid_shell_board_defconfig` et remplacer la
`BR2_LINUX_KERNEL_DEFCONFIG` par celle du fabricant — le fragment, lui, reste.

Le paquet `droid-shell` installe `droid-shell`, `droidapps`, `drshot`, les liens
`droid<app>` et les deux assets dans `/usr/share/droid`.  Les applis qui
délèguent ne servent à rien sans leur binaire : `BR2_PACKAGE_DROID_APP_GIT`,
`_MPV`, `_FFMPEG`, `_YTDLP`, `_ARCHIVE`, `_TAILSCALE`, `_RUSTDESK`,
`_LOCALSEND`, `_HTOP` les sélectionnent (les trois derniers doivent être
typés — `tailscaled` et `rustdesk` sont des binaires Go/Rust statiques, pas des
paquets Buildroot ; le paquet `droid-shell` les attend simplement dans le
`PATH`).  Correspondance complète : `configs/README.md`.

## QEMU, sans matériel sous la main

```sh
git clone --depth 1 https://git.buildroot.net/buildroot ~/br
OS=$PWD                                        # racine de ce depot
make -C ~/br O=~/br/out BR2_EXTERNAL=$OS/configs/buildroot droid_shell_qemu_defconfig
make -C ~/br O=~/br/out -j"$(nproc)"           # 20 a 60 min la premiere fois
```

L'arbre external **se pointe en place, il ne se copie pas** : le paquet
`droid-shell` prend ses sources dans
`$(BR2_EXTERNAL_DROID_PATH)/../ui-android10/native`, donc une copie isolée de
`configs/buildroot` casserait ce chemin (et Buildroot moderne exige que
l'external soit hors de son arbre).  `./scripts/build.sh qemu` imprime ces
commandes avec les chemins déjà remplis.  Après un changement dans
`ui-android10/native`, une cible suffit, sans refaire le noyau :

```sh
make -C ~/br O=~/br/out droid-shell-rebuild && make -C ~/br O=~/br/out
```

Puis la machine virtuelle :

```sh
qemu-system-aarch64 -M virt -cpu cortex-a53 -m 512 -smp 2 \
  -display gtk -serial mon:stdio \
  -kernel ~/br/out/images/Image \
  -append 'rootwait root=/dev/vda console=ttyAMA0' \
  -drive file=~/br/out/images/rootfs.ext4,format=raw,id=hd0 \
  -device virtio-blk-device,drive=hd0 -device ramfb
```

Trois morceaux de cette ligne, et chacun manque à une panne précise :

* `-device ramfb` donne le framebuffer.  QEMU le présente comme un *bochs
  dispi* : sans `CONFIG_DRM_BOCHS=y` (posé par `configs/kernel/droid.fragment`),
  aucun `/dev/fb0` n'apparait et le shell refuse de démarrer — comportement
  correct, pas une régression ;
* `-display gtk` (ou `sdl`) **ouvre la fenêtre**.  Avec `-nographic` seul, le
  shell tourne sur un framebuffer que personne ne voit : la console répond,
  l'écran reste noir, et on accuse le compositeur ;
* `-serial mon:stdio` garde la console dans le terminal : c'est là que le shell
  écrit ses messages d'erreur, puis le décompte `N frames, X compositions, Y
  sautées` à la sortie (Ctrl-C).

Dans le guest : `ls /dev/fb0`, `fbset`, `size /usr/bin/droid-shell`, et la
commande de contrôle :

```sh
drshot --profile phone-1080 --scene home --out /tmp/guest.png
md5sum /tmp/guest.png
```

Sur un hôte **sans serveur X**, pas de fenêtre : `-display none`, et un dossier
partagé pour faire sortir les images :

```sh
qemu-system-aarch64 -M virt -cpu cortex-a53 -m 512 -display none -serial mon:stdio \
  -fsdev local,id=fs,path=$PWD/shares,security_model=none \
  -device virtio-9p-device,fsdev=fs,mnt_tag=share \
  -kernel ~/br/out/images/Image -append 'rootwait root=/dev/vda console=ttyAMA0' \
  -drive file=~/br/out/images/rootfs.ext4,format=raw,id=hd0 \
  -device virtio-blk-device,drive=hd0 -device ramfb
# guest : mkdir -p /mnt && mount -t 9p -o trans=virtio share /mnt
#         drshot --profile phone-1080 --scene home --out /mnt/guest.png
# hote  : md5sum shares/guest.png
```

Un `md5sum` identique entre l'hôte x86-64 et le guest ARM prouve que le
compositeur est **déterministe et porteur** — c'est le test de non-régression le
plus fort du dépôt, et il ne demande aucun écran.


## Ce que lance l'init

Les deux surveillants fournis implémentent le même contrat :

1. `fb-reset.sh <rotation> <dev>` — profondeur 32 bits, rotation matérielle
   (`/sys/class/graphics/fbcon/rotate` ou `fbset -rotate`), veille coupée
   (`echo 0 > /sys/class/graphics/fb0/blank`) ;
2. le getty est écarté du VT (`S01getty stop` en sysv,
   `systemctl stop getty@tty1.service` + `TTYVTDisallocate=yes` en systemd), sinon
   la console peint par-dessus ;
3. `droid-shell --fb /dev/fb0` tourne ;
4. **code de sortie 0 = arrêt assumé, non nul = relancer.**  C'est exactement ce
   que produit le menu d'alimentation : `redémarrer` sort en code 1 (relancé),
   `éteindre` sort en code 0 après `sync()` (pas relancé).  Si `DROID_POWER_OK`
   est dans l'environnement et que le shell est root, il appelle directement
   `reboot(2)` (`RB_AUTOBOOT` / `RB_POWER_OFF`) — l'unit systemd et `S90droid`
   posent cette variable, c'est pour cela qu'il faut la retirer à la main sur un
   poste de développement.

Permissions d'entrée : sous systemd, ajouter une règle udev qui donne le
framebuffer et le tactile à l'utilisateur du shell, ou laisser le service root
(c'est le cas ici, plus simple sur une carte mono-utilisateur) :

```
# /etc/udev/rules.d/90-droid.rules
KERNEL=="fb0",   MODE="0666"
KERNEL=="event*",GROUP="input",MODE="0660"
```

## Diagnostic, dans l'ordre

| symptôme | premier réflexe | ensuite |
|---|---|---|
| écran noir, aucun message | `echo ok > /dev/ttyS0` — le shell tourne-t-il ? | `dmesg \| grep -i fb` ; `fbset` ; lancer `droid-shell --fb /dev/fb0` à la main et lire stderr |
| « assets introuvables » | `ls /usr/share/droid` | `export DROID_ASSETS=/chemin/ui-android10/native/assets` |
| écran à l'envers / de travers | `cat /sys/class/graphics/fb0/virtual_size` | `fb-reset.sh 1 /dev/fb0` (rotation 0..3) — ou `DROID_ROTATE=1` dans l'init |
| texte en carrés | le caractère n'est pas dans le sous-ensemble | `python3 scripts/check-assets.py` le nomme ; relancer `make assets` |
| icônes absentes (zones vides) | `drshot --list-icons 0` doit annoncer 235 | le nom cité dans le code est inexistant : `make check` le dit |
| tactile qui ne fait rien | `evtest /dev/input/event1` montre des `ABS_MT_*` ? | un écran resistif qui ne déclare que `ABS_X`+`BTN_TOUCH` est **refermé** (`touch_open` n'accepte que le multi-touch) : voir `docs/07-roadmap.md` ; sinon c'est le pilote (`CONFIG_INPUT_TOUCHSCREEN`) |
| clavier USB muet dans les champs | l'appli a-t-elle un pavé ? (Navigateur, Éditeur, Téléchargements, Bureau distant oui) | le shell ne route pas encore `DR_EV_KEY` vers une saisie partagée — `docs/07-roadmap.md` |
| scintillement / bandes | `yres_virtual` vaut-il `2*yres` ? | sinon le shell fait un `memcpy` plein : c'est normal mais lent, voir le fragment (`CONFIG_FB_SIMPLE`) |
| lenteur à l'animation | `drshot --profile <dalle> --scene qs --bench 30` sur la carte | comparer au tableau de `docs/06-performance.md` ; un facteur > 4 = CPU, pas rendu |
| empreinte de build suspecte | `drshot --size 800x480 --density 1 --scene home --out /tmp/a.png` sur la carte, puis sur l'hôte avec la même commande | les `md5sum` doivent être égaux ; sinon la chaîne de compilation diverge (libc, `-O`, arrondis) |

## Tailles à vérifier avant de valider une image

```sh
size /usr/bin/droid-shell /usr/bin/droidapps      # ~436 Ko et ~373 Ko non stripé
du -sh /usr/share/droid                            # ~810 Ko (police + icones + docs)
cat /proc/meminfo | head -3                        # 512 Mo ?
drshot --profile phone-1080 --scene home --bench 30 --out /dev/null
```

Avec les surfaces du shell (≈ 40 Mo à 1080p, ≈ 10 Mo à 720p, voir
`docs/06-performance.md`), une image complète tient l'écran d'accueil dans moins
de 80 Mo de RSS et rend une image en 5 ms sur un cœur x86-64 récent — soit, sur
un Cortex-A53 à 1 GHz, entre 12 et 20 ms : le 60 images/s n'y tient que sur les
scènes légères, le 30 images/s y est confortable partout.
