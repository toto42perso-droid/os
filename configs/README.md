# configs/ — bring-up sur matériel réel

Le dépôt ne contient que l'interface.  Ce répertoire dit comment elle entre
dans une image amorçable : un seul arbre `external` Buildroot, un fragment de
noyau, un script de remise à zéro du framebuffer.

```
configs/
  buildroot/            arbre external (paquet droid-shell + defconfigs)
  buildroot/board/      linux.fragment et overlay : symlinks vers kernel/ et
                        overlay/, pour que les defconfigs n'aient qu'un seul
                        préfixe $(BR2_EXTERNAL_DROID_PATH)/board
  kernel/droid.fragment fragment de configuration du noyau (fbdev + input)
  buildroot/overlay/usr/bin/fb-reset.sh
                        prépare /dev/fb0 (bpp, rotation, veille) avant le shell
  tools/README.md       vérifier la chaîne vidéo sans le shell
```

## Principe

`droid-shell` ouvre `/dev/fb0`, prend les évènements `evdev` et n'utilise ni
X11, ni Wayland, ni GPU.  Il n'y a donc **rien à intégrer** côté serveur
graphique : le paquet installe un binaire statique et un script init.  Tout le
reste de l'image (busybox, ALSA, réseau, `mpv`, `git`, `ffmpeg`, …) est
choisi par la defconfig.

## Les applis « métier » sont des frontaux

Les applications `git`, `ffmpeg`, `mpv`, `yt-dlp`, `unzip`, `tailscale`,
`rustdesk`, `htop` de cette interface ne réimplémentent pas ces outils : elles
les lancent et affichent leur sortie (voir
[`ui-android10/apps/procrun.h`](../ui-android10/apps/procrun.h)).  Pour
qu'elles soient utiles sur la carte, il faut donc que les binaires soient dans
l'image — les options `BR2_PACKAGE_DROID_APP_*` du paquet sélectionnent
exactement ce qu'il faut :

| appli de l'interface | binaire attendu | paquet Buildroot |
|---|---|---|
| Dépôts (`com.droid.git`) | `git` | `BR2_PACKAGE_GIT` |
| Moniteur (`com.droid.top`) | `/proc` seulement | — (aucun) |
| Éditeur (`com.droid.edit`) | fichiers seulement | — (Geany est trop gros pour 512 Mo) |
| Lecteur (`com.droid.video`) | `mpv` | `BR2_PACKAGE_MPV` + `BR2_PACKAGE_FFMPEG` |
| Convertisseur (`com.droid.conv`) | `ffmpeg` | `BR2_PACKAGE_FFMPEG` |
| Téléchargements (`com.droid.dl`) | `yt-dlp` | `BR2_PACKAGE_PYTHON3` + pip |
| Archives (`com.droid.archive`) | `unzip`, `zip`, `tar` | busybox + `BR2_PACKAGE_ZIP` |
| Réseau privé (`com.droid.vpn`) | `tailscaled` | à typer (binaire statique Go) |
| Bureau distant (`com.droid.remote`) | `rustdesk` | à typer (idem) |
| Envoi local (`com.droid.send`) | découvertes 53317/udp | à typer (LocalSend est du Dart/Flutter) |
| Navigateur (`com.droid.web`) | aucun (lise `/usr/share/droid/docs`) | — |

Firefox, OnlyOffice, LibreOffice, PeaZip (Qt), PDF Arranger et Geany sont des
programmes X11/GTK de 200 Mo et plus : ils ne rentrent pas dans le budget
mémoire d'une carte à 512 Mo **et** ils exigent un serveur graphique.  Les
lignes `à typer` ci-dessus sont les seuls candidats à embarquer comme binaires
amont, et elles restent des démons : l'interface ne dessine que leur état.

## Construire

```sh
git clone --depth 1 https://git.buildroot.net/buildroot ~/br
OS=$PWD                                   # la racine de ce depot
make -C ~/br O=~/br/out BR2_EXTERNAL=$OS/configs/buildroot droid_shell_qemu_defconfig
make -C ~/br O=~/br/out -j"$(nproc)"

qemu-system-aarch64 -M virt -cpu cortex-a53 -m 512 -smp 2 \
  -display gtk -serial mon:stdio \
  -kernel ~/br/out/images/Image \
  -append 'rootwait root=/dev/vda console=ttyAMA0' \
  -drive file=~/br/out/images/rootfs.ext4,format=raw,id=hd0 \
  -device virtio-blk-device,drive=hd0 -device ramfb
```

**`BR2_EXTERNAL` pointe sur `configs/buildroot` en place, on ne le copie pas.**
Le paquet `droid-shell` lit ses sources dans `$(BR2_EXTERNAL_DROID_PATH)/../ui-android10/native` :
copier l'arbre external seul dans l'arbre Buildroot casserait ce chemin (et
Buildroot moderne l'interdit de toute façon : l'external doit être *hors* de
son arbre).  `./scripts/build.sh qemu` imprime exactement ces commandes.

Il faut **une fenêtre** pour voir l'interface : `-display gtk` (ou `sdl`).
Avec `-nographic`, le guest a bien un `/dev/fb0` (ramfb), le shell démarre,
mais rien n'est visible — le cas du serveur sans X est traité plus bas.

`ramfb` est ce qui donne un `/dev/fb0` exploitable dans le guest : sans lui,
QEMU n'expose aucun framebuffer et le shell refuse de démarrer (c'est le
comportement attendu, pas une régression).  Le même enchaînement est résumé par
`./scripts/build.sh qemu`, qui prépare l'arbre external et affiche ces
commandes.

Sur une carte vendor (R408, T113, RK3128, …) : même defconfig, on remplace
`BR2_LINUX_KERNEL_DEFCONFIG` par celle du fabricant et on ajoute le fragment.

## Avant de lancer le shell sur du matériel

```sh
modprobe uinput 2>/dev/null || true
/usr/share/droid/fb-reset.sh                # bpp 32, pas de veille, rotation
echo 0 > /sys/class/vtconsole/vtcon1/bind   # rendre le VT, éviter le logo
exec /usr/bin/droid-shell --fb /dev/fb0
```

`fb-reset.sh` est copié dans `/usr/share/droid/` par le paquet ?  Non : il
vit dans `configs/tools/` et s'installe avec la defconfig (`BR2_ROOTFS_OVERLAY`
pointe sur `configs/buildroot/overlay`, qui contient le même script sous
`usr/bin`).  L'arborescence est explicite, pas de magic.
