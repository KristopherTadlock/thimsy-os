################################################################################
#
# pocket-native
#
################################################################################

# Pocket Native from Kristopher's fork (CU-POCKET-NATIVE-1): the release tarball the fork built on GitHub
# Actions, pinned by SHA-256. Nothing is compiled here. It is built for aarch64 against glibc 2.35 or
# newer; the install's ELF check refuses one the image cannot load. Version: upstream's (0.7.5) and the
# fork's own number, release v0.7.5-1 on 68607d6b09b894efa5a763beaaa22544dd6e96d7.
POCKET_NATIVE_VERSION = 0.7.5-1
POCKET_NATIVE_SOURCE = pocket-native-$(POCKET_NATIVE_VERSION)-linux-aarch64.tar.gz
POCKET_NATIVE_SITE = https://github.com/KristopherTadlock/pocket-native/releases/download/v$(POCKET_NATIVE_VERSION)
# The corresponding source with its crates and the font's sources, attached to the same release;
# legal-info keeps it.
POCKET_NATIVE_ACTUAL_SOURCE_TARBALL = pocket-native-$(POCKET_NATIVE_VERSION)-source.tar.gz
POCKET_NATIVE_ACTUAL_SOURCE_SITE = $(POCKET_NATIVE_SITE)
POCKET_NATIVE_EXTRA_DOWNLOADS = \
	$(POCKET_NATIVE_ACTUAL_SOURCE_SITE)/$(POCKET_NATIVE_ACTUAL_SOURCE_TARBALL)
POCKET_NATIVE_LICENSE = GPL-3.0+ (Pocket Native as a whole: its multiplayer code GPL-3.0+, the rest MIT), \
	GPL-2.0 (the system font and Mii placeholder), OFL-1.1 (Montserrat), \
	the licences of its Rust crates (THIRD_PARTY_LICENSES.txt)
POCKET_NATIVE_LICENSE_FILES = \
	engine/LICENSE \
	engine/GPL-2.0.txt \
	engine/OFL.txt \
	engine/THIRD_PARTY_LICENSES.txt \
	engine/tools/LICENSES.txt \
	engine/SOURCE.txt
POCKET_NATIVE_STRIP_COMPONENTS = 1
# EGL, GLES, GBM, libdrm and ALSA are loaded at run time.
POCKET_NATIVE_DEPENDENCIES = host-python3 mesa3d libdrm alsa-lib

# /usr/lib/pocket-native/engine/         the program, its translator (tools/), the per-game profiles
#                                        (titles/) and the licence texts
# /usr/share/thimsy/pocket-native/pocket-native-run   the definition's argv[0]
# Upstream's run, 3ds, migrate and power scripts are for other systems and are not installed.
define POCKET_NATIVE_INSTALL_TARGET_CMDS
	test -x $(@D)/engine/pocket-native || { echo "pocket-native: no engine in $(POCKET_NATIVE_SOURCE)"; exit 1; }
	rm -rf $(TARGET_DIR)/usr/lib/pocket-native
	mkdir -p $(TARGET_DIR)/usr/lib/pocket-native
	cp -a $(@D)/engine $(TARGET_DIR)/usr/lib/pocket-native/engine
	rm -f $(addprefix $(TARGET_DIR)/usr/lib/pocket-native/engine/,run 3ds migrate power)
	$(INSTALL) -D -m 0755 $(POCKET_NATIVE_PKGDIR)/pocket-native-run \
		$(TARGET_DIR)/usr/share/thimsy/pocket-native/pocket-native-run
	$(HOST_DIR)/bin/python3 $(BR2_EXTERNAL_THIMSY_PATH)/tools/elf_deps.py \
		--tree $(TARGET_DIR)/usr/lib/pocket-native --target $(TARGET_DIR)
endef

# The fork's own plain icon for Nano's Applications list (CU-APP-ICONS).
define POCKET_NATIVE_INSTALL_APP_ICON
	$(HOST_DIR)/bin/python3 -B -I $(BR2_EXTERNAL_THIMSY_PATH)/tools/app_icon.py \
		$(@D)/engine/icon.png \
		$(TARGET_DIR)/usr/share/thimsy/app-icons/pocket-native.png
endef
POCKET_NATIVE_POST_INSTALL_TARGET_HOOKS += POCKET_NATIVE_INSTALL_APP_ICON

$(eval $(generic-package))
