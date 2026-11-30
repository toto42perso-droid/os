#!/bin/sh
# fb-reset.sh -- prepare /dev/fb0 pour le composeur, puis lui laisse la main.
#
# Trois choses que le noyau ne fait pas tout seul :
#   1. basculer le framebuffer en 32 bits (le composeur ecrit du RGBA8888) ;
#   2. couper la veille du VT et le blanking, sinon l'ecran s'eteint a 10 mn ;
#   3. appliquer la rotation materielle quand la dalle est montee tournee.
#
# Utilisation : fb-reset.sh [rotation] [device]   (rotation 0|1|2|3, defaut 0)
set -eu

FB=${2:-${DROID_FB:-/dev/fb0}}
ROT=${1:-0}
log() { echo "fb-reset: $*" >&2; }

[ -e "$FB" ] || { log "aucun $FB : le noyau doit exporter simplefb/offb/drm-fb"; exit 1; }

if command -v fbset >/dev/null 2>&1; then
    # on ne touche pas au timing : seule la profondeur compte ici
    fbset -dry "$FB" 2>/dev/null | sed -n '1,3p' >&2 || true
    if ! fbset -depth 32 "$FB" 2>/dev/null; then
        log "profondeur deja 32 (ou refusee)"
    fi
else
    log "fbset absent : profondeur laissee au noyau (le composeur accepte 16/32)"
fi

# rotation materielle : evite de payer une rotation par frame (le composeur,
# lui, ne tourne pas les images : la dalle doit etre tournee ici ou par le
# noyau avec `video=offb:vt_globalrotate` / `video=XxD x ROTATION=right`)
if command -v fbset >/dev/null 2>&1 && fbset -rotate "$((ROT * 90))" "$FB" 2>/dev/null; then
    log "rotation materielle = ${ROT}"
else
    [ "$ROT" != 0 ] && log "rotation refusedee : la tourner dans le noyau" || true
fi

# veille / blanking
for f in /sys/class/graphics/fb0/blank /sys/class/graphics/fb0/pan; do
    [ -w "$f" ] || continue
    case $f in *blank) echo 0 > "$f" ;; esac
done
for c in /dev/tty[0-9]*; do
    [ -w "$c" ] && setterm -blank 0 -powerdown 0 -powersave off > "$c" 2>/dev/null || true
done

# le logo du noyau laisse un fond crade sous la premiere frame : on le nettoie
if [ -w /sys/class/vtconsole/vtcon1/bind ]; then
    echo 0 > /sys/class/vtconsole/vtcon1/bind 2>/dev/null && log "VT detache" || true
fi

log "pret : $FB"
