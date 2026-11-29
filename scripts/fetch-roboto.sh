#!/bin/sh
# fetch-roboto.sh -- recupere la police variable Roboto (amont) pour gen-font.py.
# Ne fait PAS partie de l'image : l'image installe les TTF statiques sous third_party/roboto.
set -e
DEST=${DEST:-/tmp/gf}
if [ ! -f "$DEST/ofl/roboto/Roboto[wdth,wght].ttf" ]; then
    echo "clone sparse de google/fonts (Roboto variable) -> $DEST"
    git clone --depth 1 --filter=blob:none --sparse https://github.com/google/fonts "$DEST"
    ( cd "$DEST" && git sparse-checkout set ofl/roboto && git checkout -q HEAD )
fi
ls -l "$DEST/ofl/roboto/"
