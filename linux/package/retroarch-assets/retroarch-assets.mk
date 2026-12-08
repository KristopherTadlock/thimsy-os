################################################################################
#
# retroarch-assets
#
################################################################################

# RetroArch's menu assets (FEATURE-GAPS Q-13; DECISIONS.md CU-RA-PATCH-8).
# retroarch-assets is tagged with RetroArch's releases; v1.22.0 is the newest
# tag at or before RetroArch 1.22.2 (2025-11-10, commit 76cc6cf0). RetroArch
# finds them in its ASSETS_DIR, /usr/share/retroarch/assets, with no setting.
RETROARCH_ASSETS_VERSION = 1.22.0
RETROARCH_ASSETS_SITE = $(call github,libretro,retroarch-assets,v$(RETROARCH_ASSETS_VERSION))
RETROARCH_ASSETS_LICENSE = CC-BY-4.0
RETROARCH_ASSETS_LICENSE_FILES = COPYING

# Only the folders RetroArch's menus, widgets and OSD read on this build (no
# 3DS, Switch, branding sources, wallpapers or the other XMB themes): the
# image's size counts (docs/linux/firmware-sizes.md 12). A folder the release
# lacks stops the build, so a wrong name is found there.
RETROARCH_ASSETS_DIRS = fonts glui ozone pkg rgui xmb/monochrome

define RETROARCH_ASSETS_INSTALL_TARGET_CMDS
	rm -rf $(TARGET_DIR)/usr/share/retroarch/assets
	for d in $(RETROARCH_ASSETS_DIRS); do \
		test -d $(@D)/$$d || { \
			echo "retroarch-assets: no $$d in v$(RETROARCH_ASSETS_VERSION)"; exit 1; }; \
		mkdir -p $(TARGET_DIR)/usr/share/retroarch/assets/$$d && \
		cp -dR --no-preserve=ownership $(@D)/$$d/. \
			$(TARGET_DIR)/usr/share/retroarch/assets/$$d/ || exit 1; \
	done
endef

$(eval $(generic-package))
