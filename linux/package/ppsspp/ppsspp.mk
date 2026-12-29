################################################################################
#
# ppsspp
#
################################################################################

# PPSSPP at the Android app's version: mods/10-update-emulators.sh ships
# PPSSPP 2.0 (IMPLEMENTATION.md E.3; SYNC54 slice 4, CU-SYNC54-9). Pinned
# to the v2.0 tag's peeled commit (checked 2026-12-18, re-read
# 2026-12-20), not the movable tag, so a re-pointed tag cannot change
# what is built; the tarball hash stays pending until the first
# download (ppsspp.hash, G10).
# A git site, because the release tarballs GitHub makes leave out PPSSPP's submodules (FFmpeg, glslang,
# SPIRV-Cross and others).
PPSSPP_VERSION = 30ac244e064748164c2ea4a135a597761aa1ab63
# The tag of that commit, which PPSSPP calls itself by (PPSSPP_SET_VERSION).
PPSSPP_GIT_TAG = v2.0
PPSSPP_SITE = https://github.com/hrydgard/ppsspp.git
PPSSPP_SITE_METHOD = git
PPSSPP_GIT_SUBMODULES = YES
PPSSPP_LICENSE = GPL-2.0+
PPSSPP_LICENSE_FILES = LICENSE.TXT
# PPSSPP 2.0 left SDL2 for SDL3 and SDL3_ttf, and does not configure without
# them: Thimsy's SDL3, with the same hook and rotation patches as its SDL2
# (CU-FIRST-IMAGE-10). libcurl is for its HTTPS (the store, achievements): the
# headers here, the library opened at run time. fontconfig finds the fonts for
# what its own two lack (Japanese, Chinese, Korean, Thai, Hebrew, emoji), and
# FriBidi orders text that mixes both directions (CU-IMAGE-APPS-3).
PPSSPP_DEPENDENCIES = host-pkgconf host-python3 thimsy-sdl3 thimsy-sdl3-ttf libegl libgles zlib libpng libcurl \
	fontconfig libfribidi
# GLES, no Vulkan on Mali (decision D11), the bundled FFmpeg, no X11 or
# Wayland, its own parts linked in (Buildroot turns BUILD_SHARED_LIBS on).
# USING_EGL off: PPSSPP's own EGL display, surface and swap know X11 and Wayland
# windows only; without it the context and the swap are SDL's, which Thimsy's
# rotation and hook patches need. USING_FBDEV on: always full screen, and no X11
# in the EGL headers.
PPSSPP_CONF_OPTS = \
	-DARM64=ON \
	-DBUILD_SHARED_LIBS=OFF \
	-DUSING_EGL=OFF \
	-DUSING_FBDEV=ON \
	-DUSING_GLES2=ON \
	-DUSING_X11_VULKAN=OFF \
	-DUSE_WAYLAND_WSI=OFF \
	-DVULKAN=OFF \
	-DUSE_DISCORD=OFF \
	-DUSE_FFMPEG=ON \
	-DUSE_SYSTEM_FFMPEG=OFF \
	-DUSE_SYSTEM_LIBPNG=ON \
	-DUSE_SYSTEM_ZLIB=ON \
	-DHEADLESS=OFF \
	-DUNITTEST=OFF \
	-DSIMULATOR=OFF

# PPSSPP takes its version from git, and the tarball has no .git: it called
# itself "unknown" on its screens, in saved states and to RetroAchievements
# ("PPSSPP/unknown"). git-version.cmake leaves a git-version.cpp alone that says
# NO_UPDATE 1 (CU-IMAGE-APPS-4).
define PPSSPP_SET_VERSION
	printf '%s\n' '// Written by ppsspp.mk (CU-IMAGE-APPS-4).' \
		'const char *PPSSPP_GIT_VERSION = "$(PPSSPP_GIT_TAG)";' \
		'#define PPSSPP_GIT_VERSION_NO_UPDATE 1' > $(PPSSPP_BUILDDIR)/git-version.cpp
endef
PPSSPP_PRE_CONFIGURE_HOOKS += PPSSPP_SET_VERSION

define PPSSPP_CHECK_VERSION
	grep -qF 'PPSSPP_GIT_VERSION = "$(PPSSPP_GIT_TAG)"' $(PPSSPP_BUILDDIR)/git-version.cpp || { \
		echo "ppsspp: the build wrote another version than $(PPSSPP_GIT_TAG) (CU-IMAGE-APPS-4)"; exit 1; }
endef
PPSSPP_POST_BUILD_HOOKS += PPSSPP_CHECK_VERSION

# Its CMake only warns when either library is not found (CU-IMAGE-APPS-3).
define PPSSPP_CHECK_TEXT_LIBRARIES
	for v in Fontconfig_INCLUDE_DIR:PATH=/ Fontconfig_LIBRARY:FILEPATH=/ FRIBIDI_FOUND:INTERNAL=1; do \
		grep -q "^$$v" $(PPSSPP_BUILDDIR)/CMakeCache.txt || { \
			echo "ppsspp: configure did not find $${v%%[_:]*} (CU-IMAGE-APPS-3)"; exit 1; }; \
	done
endef
PPSSPP_POST_CONFIGURE_HOOKS += PPSSPP_CHECK_TEXT_LIBRARIES

# PPSSPP's CMake has no install rule for the SDL build: the binary and its
# assets go to /usr/share/ppsspp, where it looks for assets/ beside itself.
# The debugger's web page there is a git submodule: its .git and the source
# maps (2 MB, for whoever works on that page) stay out.
define PPSSPP_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(PPSSPP_BUILDDIR)/PPSSPPSDL $(TARGET_DIR)/usr/share/ppsspp/PPSSPPSDL
	mkdir -p $(TARGET_DIR)/usr/share/ppsspp/assets
	cp -R $(PPSSPP_BUILDDIR)/assets/. $(TARGET_DIR)/usr/share/ppsspp/assets/
	rm -rf $(TARGET_DIR)/usr/share/ppsspp/assets/debugger/.git
	find $(TARGET_DIR)/usr/share/ppsspp/assets/ -name '*.map' -type f -delete
	ln -sf ../share/ppsspp/PPSSPPSDL $(TARGET_DIR)/usr/bin/ppsspp
endef

# Thimsy's border shader in PPSSPP's form (mods/shaders/ppsspp), packed by linux/build.sh as
# ppsspp-shaders-<sha>.tar.gz. PPSSPP lists every .ini in its shaders folder; the
# hotkey profile's Linux rule selects it once as the first post-shader
# (mods/hotkeys/linux/ppsspp.json; CU-BORDER-DEFAULT).
PPSSPP_SHADERS_TARBALL = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/ppsspp-shaders-$(THIMSY_GIT_SHA).tar.gz
define PPSSPP_INSTALL_BORDER_SHADER
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "ppsspp: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the PPSSPP shaders tarball"; exit 1; }
	rm -rf $(@D)/thimsy-shaders
	mkdir -p $(@D)/thimsy-shaders
	$(TAR) -xzf $(PPSSPP_SHADERS_TARBALL) -C $(@D)/thimsy-shaders --strip-components=1
	for f in thimsy_border.ini thimsy_border.fsh thimsy_border.vsh; do \
		$(INSTALL) -D -m 0644 $(@D)/thimsy-shaders/$$f \
			$(TARGET_DIR)/usr/share/ppsspp/assets/shaders/$$f || exit 1; \
	done
endef
PPSSPP_POST_INSTALL_TARGET_HOOKS += PPSSPP_INSTALL_BORDER_SHADER

# PPSSPP's own Sharp Bilinear upscaler, the default before (owner54-6;
# CU-SYNC56-7): the setting of a player who goes back to it, and of a device the
# rule has not run on yet, names it.
define PPSSPP_CHECK_SHARP_BILINEAR
	grep -q '^\[UpscaleSharpBilinear\]' $(TARGET_DIR)/usr/share/ppsspp/assets/shaders/defaultshaders.ini || { \
		echo "ppsspp: assets/shaders/defaultshaders.ini has no [UpscaleSharpBilinear] (CU-SYNC56-7)"; exit 1; }
endef
PPSSPP_POST_INSTALL_TARGET_HOOKS += PPSSPP_CHECK_SHARP_BILINEAR

# PPSSPP's own icon for Nano's Applications list (mods/emulators/ppsspp.json's
# icon; CU-APP-ICONS).
define PPSSPP_INSTALL_APP_ICON
	$(HOST_DIR)/bin/python3 -B -I $(BR2_EXTERNAL_THIMSY_PATH)/tools/app_icon.py \
		$(@D)/icons/hicolor/256x256/apps/ppsspp.png \
		$(TARGET_DIR)/usr/share/thimsy/app-icons/ppsspp.png
endef
PPSSPP_POST_INSTALL_TARGET_HOOKS += PPSSPP_INSTALL_APP_ICON

$(eval $(cmake-package))
