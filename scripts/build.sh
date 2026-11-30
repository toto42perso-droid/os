#!/bin/sh
# build.sh -- construire l'interface de DroidOS, de la poste au vrai matériel.
#
#   ./scripts/build.sh                 # build natif (poste de dev) + tests de rendu
#   ./scripts/build.sh cross [triplet] # build croisé (aarch64-linux-gnu par défaut)
#   ./scripts/build.sh check           # make check : syntaxe + cohérence des assets
#   ./scripts/build.sh shots           # rend preview/shots/*.png (3 profils)
#   ./scripts/build.sh qemu            # image Buildroot + QEMU aarch64 (virtio/ramfb)
#   ./scripts/build.sh install [DEST]  # installe shell+apps+assets dans un sysroot
#
# Aucune dépendance externe n'est nécessaire pour `natif` : la bibliothèque de
# rendu, la police et les icônes sont dans le dépôt.  Pas de X11, pas de
# Wayland, pas de GTK, pas de cmake.  `qemu` nécessite Buildroot (cloné à la
# main) et un toolchain ; c'est le seul chemin qui parle à /dev/fb0.
set -eu

RACINE=$(cd "$(dirname "$0")/.." && pwd)
NAT=$RACINE/ui-android10/native
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}
MODE=${1:-natif}

cas() {
    case "$1" in
        natif|native|dev)   echo "== build natif ($JOBS tâches)"
                            make -C "$NAT" -j"$JOBS" ;;
        cross)              TRIP=${2:-aarch64-linux-gnu}
                            CC=${TRIP}-gcc AR=${TRIP}-ar RANLIB=${TRIP}-ranlib \
                            make -C "$NAT" -j"$JOBS" \
                            LDFLAGS="-static" || {
                                echo "!! toolchain $TRIP absent : sudo apt-get install -y gcc-$TRIP"
                                echo "   (ou passe par Buildroot : voir docs/device-bringup.md)"
                                exit 3
                            }
                            echo "== binaires $TRIP :"
                            file "$NAT"/build/droid-shell 2>/dev/null || ls -l "$NAT"/build ;;
        check)              make -C "$NAT" check ;;
        assets)             python3 "$RACINE/scripts/gen-tokens.py"
                            python3 "$RACINE/scripts/gen-icons.py"
                            if python3 -c "import fontTools" 2>/dev/null; then
                              python3 "$RACINE/scripts/gen-font.py"
                            else
                              echo "assets : fontTools absent, roboto.drp existant conserve (pip install fonttools)"
                            fi
                            python3 "$RACINE/scripts/check-assets.py" ;;
        shots)              make -C "$NAT" shots ;;
        preview)            test -x "$NAT/build/drshot" || make -C "$NAT" -j"$JOBS"
                            echo "http://127.0.0.1:${PORT:-8765}  (Ctrl-C pour quitter)"
                            exec python3 "$RACINE/scripts/preview-server.py" "${PORT:-8765}" ;;
        install)            DEST=${2:-$RACINE/_install}
                            make -C "$NAT" install DESTDIR="$DEST" PREFIX=/usr
                            echo "== installé dans $DEST/usr" ;;
        qemu)               [ -d "$BR" ] || {
                                  echo "Buildroot non trouve.  Renseigne BR=/chemin/buildroot"
                                  echo "ou : git clone --depth 1 https://git.buildroot.net/buildroot /tmp/buildroot"
                                  exit 4
                              }
                              EXT=$RACINE/configs/buildroot      # l'arbre external reste EN PLACE :
                              OUT=${OUT:-$BR/output-droid}       # son paquet droid-shell pointe sur le depot
                              [ -f "$BR/Makefile" ] || { echo "BR=$BR ne ressemble pas a un arbre Buildroot" >&2; exit 4; }
                              mkdir -p "$OUT"
                              cat <<EOF
# L'arbre external n'est PAS copie : le paquet droid-shell lit les sources a
# \$BR2_EXTERNAL_DROID_PATH/../ui-android10/native, donc copier configs/buildroot
# seul casserait le chemin.  On le pointe en place, dans le depot.
make -C $BR O=$OUT BR2_EXTERNAL=$EXT droid_shell_qemu_defconfig
make -C $BR O=$OUT -j$JOBS

# Affichage du guest : ramfb => /dev/fb0, et il faut une fenetre (-display),
# sinon le shell demarre sur un framebuffer que personne ne voit.
# Sans serveur X sur l'hote : remplacer -display gtk par -display none, et
# partager un dossier pour recuperer les captures de drshot (voir docs).
qemu-system-aarch64 -M virt -cpu cortex-a53 -m 512 -smp 2 \\
  -display gtk -serial mon:stdio \\
  -kernel $OUT/images/Image \\
  -append 'rootwait root=/dev/vda console=ttyAMA0' \\
  -drive file=$OUT/images/rootfs.ext4,format=raw,id=hd0 \\
  -device virtio-blk-device,drive=hd0 -device ramfb

# Re-essayer l'interface seule, sans refaire toute l'image :
#   make -C $BR O=$OUT droid-shell-rebuild       (puis relancer QEMU)
EOF
                              ;;
        help|--help|-h)     sed -n '2,20p' "$0"; ;;
        *)                  echo "mode inconnu : $1  (voir ./scripts/build.sh help)" >&2; exit 2 ;;
    esac
}

BR=${BR:-/tmp/buildroot}
cas "$MODE" "${2:-}"
