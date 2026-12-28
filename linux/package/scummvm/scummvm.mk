################################################################################
#
# scummvm
#
################################################################################

# ScummVM at the Android app's version: mods/added-apps.txt ships
# scummvm-2026.3.0.apk, built from the v2026.3.0 tag (IMPLEMENTATION.md E.3).
# ScummVM publishes its own source tarballs.
#
# Buildroot may package ScummVM itself (guess, unchecked offline); if the
# pinned Buildroot has package/scummvm, the two recipes clash and this one is
# renamed (tools/defconfig.py --check --buildroot DIR reports the clash).
SCUMMVM_VERSION = 2026.3.0
SCUMMVM_SOURCE = scummvm-$(SCUMMVM_VERSION).tar.xz
SCUMMVM_SITE = https://downloads.scummvm.org/frs/scummvm/$(SCUMMVM_VERSION)
SCUMMVM_LICENSE = GPL-3.0+
SCUMMVM_LICENSE_FILES = COPYING
# SDL through sdl2-config / pkg-config, as for ppsspp: Thimsy's SDL2 or
# sdl2-compat (thimsy-sdl2's choice, decision I43, SDL-PATCH).
SCUMMVM_DEPENDENCIES = host-pkgconf host-python3 thimsy-sdl2 libgles zlib libpng freetype \
	faad2 flac fluidsynth giflib jpeg libcurl libfribidi libmad libmpeg2 \
	libogg libopenmpt libtheora libvorbis libvpx

# What ScummVM's configure must find (CU-IMAGE-APPS-1), by the names its
# config.mk gives them. It leaves a library it does not find out without
# stopping, and with it every engine that needs one: the first image had no
# Adventure Game Studio, Myst III, The Longest Journey, Wintermute and 13 more,
# and no sound where a game's files are MP3, Ogg or FLAC. FluidSynth plays
# General MIDI with the sound font ScummVM installs beside it. Not here, as
# Buildroot has no package: liba52, libmpcdec, Sonivox and speech-dispatcher;
# and SDL_net (its local web server), whose package needs Buildroot's own SDL2.
SCUMMVM_LIBRARIES = \
	CLOUD FAAD FLAC FLUIDSYNTH FREETYPE2 FRIBIDI GIF JPEG LIBCURL MAD MPEG2 \
	OGG OPENGL_SHADERS OPENMPT PNG THEORADEC VORBIS VPX ZLIB

# ScummVM's configure is its own, not autoconf, and stops at an option it does
# not know (read at v2026.3.0). The SDL back end with OpenGL ES 2.
SCUMMVM_CONF_OPTS = \
	--host=$(GNU_TARGET_NAME) \
	--backend=sdl \
	--prefix=/usr \
	--enable-release \
	--disable-debug \
	--opengl-mode=gles2 \
	--with-sdl-prefix=$(STAGING_DIR)/usr \
	--with-libcurl-prefix=$(STAGING_DIR)/usr \
	--disable-sparkle \
	--disable-updates \
	--disable-eventrecorder

# Its output is kept for the check below.
define SCUMMVM_CONFIGURE_CMDS
	cd $(@D) && $(TARGET_CONFIGURE_OPTS) ./configure $(SCUMMVM_CONF_OPTS) \
		> thimsy-configure.log 2>&1 || { cat thimsy-configure.log; exit 1; }
	cat $(@D)/thimsy-configure.log
endef

# Every engine that is on by default stays on, with every library above.
define SCUMMVM_CHECK_CONFIG
	if grep 'Disabling engine' $(@D)/thimsy-configure.log; then \
		echo "scummvm: configure left out the engines above (CU-IMAGE-APPS-1)"; exit 1; fi
	for v in $(SCUMMVM_LIBRARIES); do \
		grep -Eq "^USE_$$v *= *1" $(@D)/config.mk || { \
			echo "scummvm: configure left USE_$$v off (CU-IMAGE-APPS-1)"; exit 1; }; \
	done
endef
SCUMMVM_POST_CONFIGURE_HOOKS += SCUMMVM_CHECK_CONFIG

define SCUMMVM_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D)
endef

define SCUMMVM_INSTALL_TARGET_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) DESTDIR=$(TARGET_DIR) install
endef

# ScummVM's own icon for Nano's Applications list (mods/emulators/scummvm.json's
# icon; CU-APP-ICONS): icons/scummvm.svg as ScummVM itself renders it for its
# snap, so nothing here has to draw an SVG.
define SCUMMVM_INSTALL_APP_ICON
	$(HOST_DIR)/bin/python3 -B -I $(BR2_EXTERNAL_THIMSY_PATH)/tools/app_icon.py \
		$(@D)/dists/snap/snap/gui/scummvm.png \
		$(TARGET_DIR)/usr/share/thimsy/app-icons/scummvm.png
endef
SCUMMVM_POST_INSTALL_TARGET_HOOKS += SCUMMVM_INSTALL_APP_ICON

$(eval $(generic-package))
