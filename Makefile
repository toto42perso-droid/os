# Makefile racine -- DroidOS.
#
#   make            build complet (bibliothèque, shell, 23 applis)
#   make check      generateurs + controle des assets + syntaxe de chaque .c
#                   + controle du chemin navigateur (preview-check)
#   make assets     relance les generateurs (tokens, icones, police)
#   make shots      rend les captures dans ui-android10/native/build/shots/
#   make sizes      poids des binaires et des assets
#   make preview    serveur d'apercu : une session vivante, pilotee depuis l'onglet
#   make preview-check  le meme chemin, verifie sans navigateur (19 controles via /cmd)
#   make install    installe dans DESTDIR (defaut: /usr/local)
#   make clean
#
# Tout delegue a ui-android10/native/Makefile ; `scripts/build.sh` est la meme
# chose avec en plus les modes croise et QEMU.  Aucun X11, aucun cmake.

NAT := ui-android10/native
SCR := scripts
PY  ?= python3

.PHONY: all lib check assets shots sizes install preview preview-check qemu clean help

all:     ; @$(MAKE) --no-print-directory -C $(NAT) all
lib:     ; @$(MAKE) --no-print-directory -C $(NAT) lib
sizes:   ; @$(MAKE) --no-print-directory -C $(NAT) sizes
install: ; @$(MAKE) --no-print-directory -C $(NAT) install
clean:   ; @$(MAKE) --no-print-directory -C $(NAT) clean
qemu:    ; @$(SCR)/build.sh qemu

# gen-font.py a besoin de fontTools (pip install fonttools) : c'est un outil de
# poste, pas une dependance de l'image -- roboto.drp est versionne.  Sans lui,
# on le dit et on garde le fichier existant.
assets:
	@$(PY) $(SCR)/gen-tokens.py
	@$(PY) $(SCR)/gen-icons.py
	@if $(PY) -c "import fontTools" 2>/dev/null; then \
	  $(PY) $(SCR)/gen-font.py; \
	else \
	  echo "assets : gen-font.py ignore (fontTools absent) -- roboto.drp existant conserve" ; \
	fi
	@$(PY) $(SCR)/check-assets.py

# Le controle de l'apercu fait partie de `check` : c'est le seul chemin qui
# verifie qu'un geste de la page change reellement l'etat du shell (et que le
# PNG de la session est bien celui que la cible composerait).
check: assets preview-check
	@$(MAKE) --no-print-directory -C $(NAT) check

shots:
	@$(MAKE) --no-print-directory -C $(NAT) shots

preview: $(NAT)/build/drshot
	@$(PY) $(SCR)/preview-server.py

preview-check: $(NAT)/build/drshot
	@$(PY) $(SCR)/preview-check.py

$(NAT)/build/drshot:
	@$(MAKE) --no-print-directory -C $(NAT) all

# Le bloc de commentaires d'en-tete est la documentation des cibles : il est
# affiche tel quel, sans le repeter ailleurs.
help:
	@awk '/^#/{sub(/^# ?/,""); print; next} NR>1{exit}' Makefile
