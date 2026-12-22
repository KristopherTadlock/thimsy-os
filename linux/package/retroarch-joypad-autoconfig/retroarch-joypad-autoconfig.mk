################################################################################
#
# retroarch-joypad-autoconfig
#
################################################################################

# RetroArch's joypad profiles (P-56, CU-LAUNCH-NANO). The repository is tagged
# with RetroArch's releases; v1.22.0 is the last tag at or below RetroArch's
# 1.22.2 (read 2026-12-08). Only the udev driver's profiles are installed: the
# image's RetroArch reads pads through udev (package/retroarch, OA-64), and
# Nano's launcher links each file into /run/thimsy/ra-autoconfig/udev at the
# first RetroArch launch of a boot (nano/platform/linux/Launcher.cpp).
RETROARCH_JOYPAD_AUTOCONFIG_VERSION = 1.22.0
RETROARCH_JOYPAD_AUTOCONFIG_SITE = \
	$(call github,libretro,retroarch-joypad-autoconfig,v$(RETROARCH_JOYPAD_AUTOCONFIG_VERSION))
RETROARCH_JOYPAD_AUTOCONFIG_LICENSE = MIT, Zlib
RETROARCH_JOYPAD_AUTOCONFIG_LICENSE_FILES = COPYING

RETROARCH_JOYPAD_AUTOCONFIG_INSTALL_DIR = /usr/share/retroarch/autoconfig/udev

define RETROARCH_JOYPAD_AUTOCONFIG_INSTALL_TARGET_CMDS
	mkdir -p $(TARGET_DIR)$(RETROARCH_JOYPAD_AUTOCONFIG_INSTALL_DIR)
	$(INSTALL) -m 0644 $(@D)/udev/*.cfg $(TARGET_DIR)$(RETROARCH_JOYPAD_AUTOCONFIG_INSTALL_DIR)/
endef

$(eval $(generic-package))
