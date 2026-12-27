################################################################################
#
# thimsy-emulators
#
################################################################################

# The shipped emulator definitions (CU-EMU-DEFS): mods/emulators/ at HEAD,
# which linux/build.sh packs as emulators-<sha>.tar.gz with its hash file, as
# for libthimsy and Nano (IMPLEMENTATION.md E.1). Every definition is
# installed, whatever the image's emulators: Nano counts an emulator as there
# only when its program is (NanoEmuDefs installed()), so a definition whose
# emulator is missing shows nothing. No card is made then: post-image.d/
# 10-erofs.sh checks each root (lib/emulators_check.py).
THIMSY_EMULATORS_VERSION = $(THIMSY_GIT_SHA)
THIMSY_EMULATORS_SITE = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)
THIMSY_EMULATORS_SITE_METHOD = file
THIMSY_EMULATORS_SOURCE = emulators-$(THIMSY_EMULATORS_VERSION).tar.gz
THIMSY_EMULATORS_LICENSE = Apache-2.0
THIMSY_EMULATORS_LICENSE_FILES = README.md
# For the check of the apps' icons below.
THIMSY_EMULATORS_DEPENDENCIES = host-python3

define THIMSY_EMULATORS_CHECK_SOURCE
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "thimsy-emulators: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the source tarball"; exit 1; }
endef
THIMSY_EMULATORS_PRE_DOWNLOAD_HOOKS += THIMSY_EMULATORS_CHECK_SOURCE

define THIMSY_EMULATORS_INSTALL_TARGET_CMDS
	mkdir -p $(TARGET_DIR)/usr/share/thimsy/emulators
	for f in $(@D)/*.json; do \
		$(INSTALL) -m 0644 "$$f" $(TARGET_DIR)/usr/share/thimsy/emulators/ || exit 1; \
	done
endef

# Every app Nano's Applications list shows has its own icon in the image
# (CU-APP-ICONS): each program's package installs it, so this waits for the whole
# target and stops the build for a listed program without one.
define THIMSY_EMULATORS_CHECK_APP_ICONS
	$(HOST_DIR)/bin/python3 -B -I $(BR2_EXTERNAL_THIMSY_PATH)/tools/app_icon.py --check $(TARGET_DIR)
endef
THIMSY_EMULATORS_TARGET_FINALIZE_HOOKS += THIMSY_EMULATORS_CHECK_APP_ICONS

$(eval $(generic-package))
