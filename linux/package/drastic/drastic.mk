################################################################################
#
# drastic
#
################################################################################

# DraStic's Linux aarch64 build (OA-67; CU-EMU-DEFS), the archive ROCKNIX
# packages (drastic-sa, PKG_VERSION 1.0): the binary and its data files in
# drastic_aarch64/ (ROCKNIX copies that folder's contents to its config
# folder). A closed binary, free to use: no source, nothing redistributed by
# legal-info. The archive's layout is ROCKNIX's install as read on
# 2026-12-08 (guess, checked at the first build: the install below finds the
# drastic_aarch64 folder wherever the archive puts it). Its licence text, if
# the archive has one, is named in DRASTIC_LICENSE_FILES at the first download
# (TODO, G10). Until then the variable is left out: legal-info copies each
# file it names from the build folder and stops --publish on a missing one;
# left out, it records the licence files as not given.
DRASTIC_VERSION = 1.0
DRASTIC_SOURCE = drastic.tar.gz
DRASTIC_SITE = https://github.com/ROCKNIX/packages/raw/main
DRASTIC_LICENSE = Proprietary
DRASTIC_REDISTRIBUTE = NO
DRASTIC_STRIP_COMPONENTS = 0
DRASTIC_DEPENDENCIES = thimsy-sdl2 zlib

# /usr/share/drastic/drastic             the program
# /usr/share/drastic/defaults/           the archive's data files, copied into
#                                        /storage/.config/drastic where missing
# /usr/share/drastic/thimsy-drastic.cfg  Thimsy's settings, applied to
#                                        config/drastic.cfg at the first start
# /usr/share/drastic/drastic-run         the launch: mods/emulators/drastic.json's argv[0]
define DRASTIC_INSTALL_TARGET_CMDS
	src="$$(find $(@D) -type d -name drastic_aarch64 | head -n 1)"; \
	test -n "$$src" -a -f "$$src/drastic" || { \
		echo "drastic: no drastic_aarch64/drastic in $(DRASTIC_SOURCE)"; exit 1; }; \
	$(INSTALL) -D -m 0755 "$$src/drastic" $(TARGET_DIR)/usr/share/drastic/drastic; \
	mkdir -p $(TARGET_DIR)/usr/share/drastic/defaults; \
	(cd "$$src" && find . -type d) | while IFS= read -r d; do \
		mkdir -p "$(TARGET_DIR)/usr/share/drastic/defaults/$$d" || exit 1; \
	done; \
	(cd "$$src" && find . -type f ! -path ./drastic) | while IFS= read -r f; do \
		$(INSTALL) -m 0644 "$$src/$$f" "$(TARGET_DIR)/usr/share/drastic/defaults/$$f" || exit 1; \
	done
	$(INSTALL) -D -m 0644 $(DRASTIC_PKGDIR)/drastic.cfg \
		$(TARGET_DIR)/usr/share/drastic/thimsy-drastic.cfg
	$(INSTALL) -D -m 0755 $(DRASTIC_PKGDIR)/drastic-run \
		$(TARGET_DIR)/usr/share/drastic/drastic-run
endef

$(eval $(generic-package))
