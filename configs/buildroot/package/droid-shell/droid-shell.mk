# droid-shell -- paquet Buildroot.
#
# L'interface est un paquet « generic » : pas d'autotools, pas de cmake, un
# seul Makefile.  Le paquet installe :
#   /usr/bin/droid-shell      composeur (barre d'etat, accueil, volet, recents)
#   /usr/bin/droidapps        les applis, a la facon busybox (argv[0])
#   /usr/bin/droid<app>       liens vers droidapps (droidfiles, droidgit, ...)
#   /usr/bin/drshot           rendu hors-ecran + micro-banc (outil de test)
#   /usr/share/droid/*.drp|dri  police et icones vectorielles
#
# La cible est statique par defaut : sur une carte a 512 Mo, un binaire
# autonome sans libc partagee est plus simple a deplier qu'un rootfs complet.

DROID_SHELL_VERSION = 1
DROID_SHELL_SITE_METHOD = local
DROID_SHELL_SITE = $(BR2_EXTERNAL_DROID_PATH)/../ui-android10/native
DROID_SHELL_LICENSE = MIT
DROID_SHELL_LICENSE_FILES = ../../LICENSE
DROID_SHELL_INSTALL_STAGING = NO

# Le Makefile du projet ne veut que CC/AR et des chemins : parfait pour nous.
DROID_SHELL_MAKE_OPTS = \
    CC="$(TARGET_CC)" \
    AR="$(TARGET_AR)" \
    RANLIB="$(TARGET_RANLIB)" \
    OPT="$(TARGET_CFLAGS)" \
    CPPFLAGS="$(TARGET_CPPFLAGS)" \
    LDFLAGS="$(TARGET_LDFLAGS) -static" \
    PREFIX=/usr

define DROID_SHELL_BUILD_CMDS
    $(MAKE) -C $(@D) $(DROID_SHELL_MAKE_OPTS) all
endef

define DROID_SHELL_INSTALL_TARGET_CMDS
    $(MAKE) -C $(@D) $(DROID_SHELL_MAKE_OPTS) DESTDIR=$(TARGET_DIR) install
endef

# Le shell prend tout l'ecran : on ne veut ni getty sur la console, ni logo.
define DROID_SHELL_INSTALL_INIT_SYSV
    install -m 0755 $(BR2_EXTERNAL_DROID_PATH)/package/droid-shell/S90droid \
        $(TARGET_DIR)/etc/init.d/S90droid
endef

define DROID_SHELL_INSTALL_INIT_SYSTEMD
    install -D -m 0644 $(BR2_EXTERNAL_DROID_PATH)/package/droid-shell/droid-shell.service \
        $(TARGET_DIR)/usr/lib/systemd/system/droid-shell.service
    ln -sf ../droid-shell.service $(TARGET_DIR)/etc/systemd/system/multi-user.target.wants/droid-shell.service
endef

$(eval $(generic-package))
