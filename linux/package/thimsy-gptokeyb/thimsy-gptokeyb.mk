################################################################################
#
# thimsy-gptokeyb
#
################################################################################

# gptokeyb, PortMaster's pad-to-keyboard mapper (W40-D10, CU-W40-D10-3), built
# from its source so the image ships the GPL-2.0 program with its source
# (legal-info) instead of the copy in PortMaster.zip, which thimsy-portmaster
# removes. The commit is the one PortMaster's tree pointed at on 2026-03-01,
# the newest before PortMaster 2026.06.23-0015 (read 2026-12-12). A git site:
# GitHub's archive URLs are not reachable from the build's network here.
THIMSY_GPTOKEYB_VERSION = 5b1284e1502548d476aa38e5979b0a8f48cb7b94
THIMSY_GPTOKEYB_SITE = https://github.com/PortsMaster/gptokeyb.git
THIMSY_GPTOKEYB_SITE_METHOD = git
THIMSY_GPTOKEYB_LICENSE = GPL-2.0
THIMSY_GPTOKEYB_LICENSE_FILES = LICENSE.md
THIMSY_GPTOKEYB_DEPENDENCIES = thimsy-sdl2 libevdev
# X11 output off (the CMakeLists.txt's ENABLE_X11, off by default): Thimsy has
# no X server.
THIMSY_GPTOKEYB_CONF_OPTS = -DCMAKE_BUILD_TYPE=Release -DENABLE_X11=OFF

# The CMakeLists.txt has no install rule. PortMaster's control.txt starts
# $controlfolder/gptokeyb, which thimsy-portmaster's prepare step links here.
define THIMSY_GPTOKEYB_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/buildroot-build/gptokeyb \
		$(TARGET_DIR)/usr/lib/thimsy/portmaster/gptokeyb
endef

$(eval $(cmake-package))
