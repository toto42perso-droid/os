# Makefile -- libdroidui, le composeur (droid-shell), les apps et les outils.
#
# Volontairement make + un seul Makefile : pas de cmake, pas de meson, pas de
# pkg-config.  La croisation se fait par CC, comme Buildroot le fait :
#   make CC=/usr/bin/aarch64-linux-gnu-gcc
# ou depuis l'arbre Buildroot (paquet droid-shell, voir configs/).
#
# Cibles :
#   all       droid-shell + drshot + droidapps            (defaut)
#   lib       build/libdroidui.a seule
#   check     syntaxe de chaque .c + cohérence des assets (check-assets.py)
#   shots     rend build/shots : scènes 1080p + les 23 applis en 720p
#   assets    relance les générateurs (tokens, icones, police)
#   install   dans $(DESTDIR)$(PREFIX) (utilisé par le paquet Buildroot)
#   clean

CC       ?= cc
AR       ?= ar
CSTD     ?= -std=gnu11
OPT      ?= -O2
WARN     ?= -Wall -Wextra -Wno-unused-parameter
CPPFLAGS ?=
CFLAGS   ?= $(OPT) -g0
LDFLAGS  ?=
LDLIBS   ?= -lm

ALL_CFLAGS = $(CSTD) $(CFLAGS) $(WARN) $(CPPFLAGS) -D_GNU_SOURCE -fno-strict-aliasing \
             -Iinclude -Isrc -Ishell -Iapps

BUILD    = build
PREFIX  ?= /usr
DATADIR ?= $(PREFIX)/share/droid
DESTDIR  ?=

LIB_SRCS  = $(sort $(wildcard src/*.c))
SHL_SRCS  = shell/shell.c shell/shade.c shell/ui_home.c
APP_SRCS  = $(sort $(wildcard apps/*.c))
TOOL_SRCS = tools/drshot.c
KIOSK_SRC = src/app_main.c
ALL_SRCS  = $(LIB_SRCS) $(SHL_SRCS) $(APP_SRCS) $(TOOL_SRCS) shell/main.c $(KIOSK_SRC)
ALL_OBJS  = $(ALL_SRCS:%.c=$(BUILD)/%.o)
LIB_OBJS  = $(LIB_SRCS:%.c=$(BUILD)/%.o)
SHELL_OBJS = $(SHL_SRCS:%.c=$(BUILD)/%.o) $(APP_SRCS:%.c=$(BUILD)/%.o) $(BUILD)/shell/main.o
TOOLS_OBJS = $(BUILD)/tools/drshot.o $(BUILD)/src/app_main.o

LIB       = $(BUILD)/libdroidui.a
SHELL_BIN = $(BUILD)/droid-shell
DRSHOT    = $(BUILD)/drshot
KIOSK     = $(BUILD)/droidapps
ASSETS    = assets/roboto.drp assets/icons.dri

APP_LINKS = droidfiles droidsettings droidweb droidgallery droidclock droidmusic \
            droidcalc droidmine droidtetris droid2048 droidpairs droidedit droidgit \
            droidtop droidvpn droidsends droidremote droiddl droiddocs droidpages \
            droidarchive droidvideo droidconv

.PHONY: all lib check shots assets install clean sizes help
all: $(SHELL_BIN) $(DRSHOT) $(KIOSK)

lib: $(LIB)

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) -MMD -MP -c $< -o $@

$(LIB): $(LIB_OBJS)
	@mkdir -p $(dir $@)
	$(AR) rcs $@ $^

$(SHELL_BIN): $(SHELL_OBJS) $(LIB)
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(SHELL_OBJS) $(LIB) $(LDLIBS)

SNAP_OBJS = $(BUILD)/shell/shell.o $(BUILD)/shell/shade.o $(BUILD)/shell/ui_home.o \
            $(APP_SRCS:%.c=$(BUILD)/%.o)
$(DRSHOT): $(BUILD)/tools/drshot.o $(SNAP_OBJS) $(LIB)
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(BUILD)/tools/drshot.o $(SNAP_OBJS) \
	      $(LIB) $(LDLIBS)

# les liens faconn busybox : un binaire, un nom par app (voir src/app_main.c)
$(KIOSK): $(BUILD)/src/app_main.o $(APP_SRCS:%.c=$(BUILD)/%.o) $(LIB)
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(LDFLAGS) -o $@ $(BUILD)/src/app_main.o \
	      $(APP_SRCS:%.c=$(BUILD)/%.o) $(LIB) $(LDLIBS)
	@for l in $(APP_LINKS); do ln -sf droidapps $(BUILD)/$$l; done

# ------------------------------------------------------------------- check ---
# Syntaxe stricte, fichier par fichier : chaque unite doit se verifier seule,
# sans dependre de l'ordre d'inclusion (c'est ce qui a permis de deboguer le
# portage ; on la garde comme garde-fou).
check: $(ALL_SRCS)
	@fail=0; \
	for f in $(ALL_SRCS) ; do \
	  out=$$($(CC) $(ALL_CFLAGS) -fsyntax-only $$f 2>&1) || fail=1 ; \
	  [ -n "$$out" ] && { printf '%s\n' "$$out" | sed "s|^|  |"; echo "  ^^ $$f"; } ; \
	done; \
	python3 ../../scripts/check-assets.py || fail=1 ; \
	if [ $$fail -eq 0 ]; then echo "check: $(words $(ALL_SRCS)) unites de traduction, 0 diagnostic"; fi; \
	exit $$fail

# ------------------------------------------------------------------- shots ---
shots: $(DRSHOT)
	@mkdir -p $(BUILD)/shots
	$(DRSHOT) --profile phone-1080 --scene home  --out $(BUILD)/shots/1080-home.png
	$(DRSHOT) --profile phone-720  --scene home  --out $(BUILD)/shots/720-home.png
	$(DRSHOT) --profile board-800  --scene home  --out $(BUILD)/shots/800-home.png
	$(DRSHOT) --profile phone-1080 --scene qs    --out $(BUILD)/shots/1080-qs.png
	$(DRSHOT) --profile phone-1080 --scene lock  --out $(BUILD)/shots/1080-lock.png
	@for p in files settings web gallery clock calc music; do \
	  $(DRSHOT) --profile phone-1080 --app com.droid.$$p --out $(BUILD)/shots/1080-$$p.png ; \
	done
	@for a in $$($(DRSHOT) --list-apps | awk '{print $$2}'); do \
	  $(DRSHOT) --profile phone-720 --app $$a --out $(BUILD)/shots/720-$${a#com.droid.}.png ; \
	done

assets:
	cd ../.. && $(MAKE) --no-print-directory assets

sizes: $(DRSHOT) $(LIB)
	@printf "libdroidui : %.0f Ko\n" $$(stat -c%s $(LIB) | awk '{print $$1/1024}')
	@printf "droid-shell: %.0f Ko   drshot: %.0f Ko   droidapps: %.0f Ko\n" \
	  $$(stat -c%s $(SHELL_BIN) | awk '{print $$1/1024}') \
	  $$(stat -c%s $(DRSHOT) | awk '{print $$1/1024}') \
	  $$(stat -c%s $(KIOSK) | awk '{print $$1/1024}')
	@printf "roboto.drp : %.0f Ko (%.0f Ko xz)   icons.dri : %.0f Ko (%.0f Ko xz)\n" \
	  $$(stat -c%s assets/roboto.drp | awk '{print $$1/1024}') \
	  $$(xz -c < assets/roboto.drp | wc -c | awk '{print $$1/1024}') \
	  $$(stat -c%s assets/icons.dri | awk '{print $$1/1024}') \
	  $$(xz -c < assets/icons.dri | wc -c | awk '{print $$1/1024}')

install: all
	install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(DATADIR)
	install -m 0755 $(SHELL_BIN) $(DESTDIR)$(PREFIX)/bin/droid-shell
	install -m 0755 $(KIOSK) $(DESTDIR)$(PREFIX)/bin/droidapps
	install -m 0755 $(DRSHOT) $(DESTDIR)$(PREFIX)/bin/drshot
	for l in $(APP_LINKS); do ln -sf droidapps $(DESTDIR)$(PREFIX)/bin/$$l; done
	install -m 0644 assets/roboto.drp assets/icons.dri $(DESTDIR)$(DATADIR)/
	install -d $(DESTDIR)$(DATADIR)/docs
	install -m 0644 ../../README.md ../../docs/*.md $(DESTDIR)$(DATADIR)/docs/ 2>/dev/null || true

clean:
	rm -rf $(BUILD)

-include $(ALL_OBJS:.o=.d)
