################################################################################
#
# thimsy-cog
#
################################################################################

# Buildroot 2026.08.2's cog recipe (GPL-2.0, linux/gpl/README.md), cut to the
# browser (CU-BROWSER): DRM and headless platforms, no libmanette, user-bus
# control, and Thimsy's patches (linux/gpl/patches/thimsy-cog/0.18.5/, MIT:
# keys, Nano's keyboard, process/memory, tabs, input devices that may only be
# read, the pointer, the wheel, frame pacing, memory limits, mobile pages and
# the ad filter, folders and a small page cache, full screen, and the hardware's codecs for YouTube), which Buildroot applies itself:
# BR2_GLOBAL_PATCH_DIR's <package>/<version>/. It installs cog-start, the
# keyboard layout it names (xkb/, Thimsy's own), the list patch 0010 blocks
# (block-ads.json, Thimsy's own too), patch 0013's script (h264-sites.js) and the web-browser feature marker
# Cap::WebBrowser reads.
THIMSY_COG_VERSION = 0.18.5
THIMSY_COG_SITE = https://wpewebkit.org/releases
THIMSY_COG_SOURCE = cog-$(THIMSY_COG_VERSION).tar.xz
THIMSY_COG_INSTALL_STAGING = YES
THIMSY_COG_LICENSE = MIT
THIMSY_COG_LICENSE_FILES = COPYING
THIMSY_COG_DEPENDENCIES = host-python3 thimsy-wpewebkit wpebackend-fdo libdrm libinput \
	libgbm libegl libudev freetype harfbuzz
THIMSY_COG_CONF_OPTS = \
	-Ddocumentation=false \
	-Dmanpages=false \
	-Dprograms=true \
	-Dwpe_api=2.0 \
	-Dcog_home_uri='' \
	-Dplatforms=drm,headless \
	-Dlibmanette=disabled \
	-Dcog_dbus_control=user \
	-Dwayland_weston_direct_display=false

define THIMSY_COG_INSTALL_START_AND_MARKER
	$(INSTALL) -D -m 0755 $(THIMSY_COG_PKGDIR)/cog-start \
		$(TARGET_DIR)/usr/libexec/thimsy/cog-start
	$(foreach f,Compose rules/evdev keycodes/evdev types/basic compat/basic symbols/us, \
		$(INSTALL) -D -m 0644 $(THIMSY_COG_PKGDIR)/xkb/$(f) \
			$(TARGET_DIR)/usr/share/thimsy/xkb/$(f)$(sep))
	$(INSTALL) -D -m 0644 $(THIMSY_COG_PKGDIR)/block-ads.json \
		$(TARGET_DIR)/usr/share/thimsy/browser/block-ads.json
	$(INSTALL) -D -m 0644 $(THIMSY_COG_PKGDIR)/h264-sites.js \
		$(TARGET_DIR)/usr/share/thimsy/browser/h264-sites.js
	$(INSTALL) -D -m 0644 /dev/null \
		$(TARGET_DIR)/usr/share/thimsy/features/web-browser
endef
THIMSY_COG_POST_INSTALL_TARGET_HOOKS += THIMSY_COG_INSTALL_START_AND_MARKER

# Cog's own picture for Nano's Applications list (mods/emulators/cog.json's
# icon; CU-APP-ICONS).
define THIMSY_COG_INSTALL_APP_ICON
	$(HOST_DIR)/bin/python3 -B -I $(BR2_EXTERNAL_THIMSY_PATH)/tools/app_icon.py \
		$(@D)/data/cog.png \
		$(TARGET_DIR)/usr/share/thimsy/app-icons/cog.png
endef
THIMSY_COG_POST_INSTALL_TARGET_HOOKS += THIMSY_COG_INSTALL_APP_ICON

$(eval $(meson-package))
