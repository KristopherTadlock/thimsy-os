################################################################################
#
# mupen64plus
#
################################################################################

# Mupen64Plus as a standalone (CU-CORES, Q-14): Android starts M64Plus FZ, a
# fork of this project, for N64; since parity-03 this standalone is the light
# default and the mupen64plus_next core is not shipped. One package builds the parts a game
# needs, each from its own upstream repository at the same release:
#
#   core        libmupen64plus.so.2 and its data files (mupen64plus.ini,
#               mupencheat.txt) in /usr/share/mupen64plus
#   ui-console  /usr/bin/mupen64plus, the front end the definition starts
#   input-sdl   mupen64plus-input-sdl.so       } in /usr/lib/mupen64plus
#   audio-sdl   mupen64plus-audio-sdl.so       }
#   rsp-hle     mupen64plus-rsp-hle.so         } (no game runs without an RSP
#               plugin, so it comes with the others)
#   video-rice  mupen64plus-video-rice.so      } the fallback video plugin
#   GLideN64    mupen64plus-video-GLideN64.so  } the video plugin, with
#               GLideN64.custom.ini in /usr/share/mupen64plus
#
# mods/emulators/mupen64plus.json has an entry for each video plugin.
MUPEN64PLUS_VERSION = 2.6.0
MUPEN64PLUS_SITE = $(call github,mupen64plus,mupen64plus-core,$(MUPEN64PLUS_VERSION))
MUPEN64PLUS_LICENSE = GPL-2.0+
# The core's licence summary; each part's own file is copied too: the
# ui-console's is LICENSES too (it has no COPYING; read at the 2.6.0 tag
# 2026-12-20), GLideN64's is LICENSE (read at its pin). legal-info stops on a
# missing one.
MUPEN64PLUS_LICENSE_FILES = LICENSES ui-console/LICENSES GLideN64/LICENSE
MUPEN64PLUS_DEPENDENCIES = host-pkgconf $(BR2_CMAKE_HOST_DEPENDENCY) thimsy-sdl2 zlib libpng libegl libgles

# The plugins and the front end come from their own repositories at the same
# tag; GLideN64 has made no release since 4.0 (2020), so it is pinned to an
# upstream commit: the head of its master on 2026-12-05, the day of the
# Android build's core nightlies (BUILD-2; master's commit of 2026-10-11).
MUPEN64PLUS_PARTS = ui-console input-sdl audio-sdl rsp-hle video-rice
MUPEN64PLUS_GLIDEN64_VERSION = a04081ad6a966a9413bea63a55f502e0dc98bb18
MUPEN64PLUS_GLIDEN64_SOURCE = GLideN64-$(MUPEN64PLUS_GLIDEN64_VERSION).tar.gz
MUPEN64PLUS_EXTRA_DOWNLOADS = \
	$(foreach p,$(MUPEN64PLUS_PARTS),https://github.com/mupen64plus/mupen64plus-$(p)/archive/$(MUPEN64PLUS_VERSION)/mupen64plus-$(p)-$(MUPEN64PLUS_VERSION).tar.gz) \
	https://github.com/gonetz/GLideN64/archive/$(MUPEN64PLUS_GLIDEN64_VERSION)/$(MUPEN64PLUS_GLIDEN64_SOURCE)

# Each part into its own folder under the core's: $(@D)/<part>, $(@D)/GLideN64.
define MUPEN64PLUS_EXTRACT_PARTS
	$(foreach p,$(MUPEN64PLUS_PARTS),
		mkdir -p $(@D)/$(p)
		$(call suitable-extractor,mupen64plus-$(p)-$(MUPEN64PLUS_VERSION).tar.gz) \
			$(MUPEN64PLUS_DL_DIR)/mupen64plus-$(p)-$(MUPEN64PLUS_VERSION).tar.gz | \
			$(TAR) --strip-components=1 -C $(@D)/$(p) $(TAR_OPTIONS) -$(sep))
	mkdir -p $(@D)/GLideN64
	$(call suitable-extractor,$(MUPEN64PLUS_GLIDEN64_SOURCE)) \
		$(MUPEN64PLUS_DL_DIR)/$(MUPEN64PLUS_GLIDEN64_SOURCE) | \
		$(TAR) --strip-components=1 -C $(@D)/GLideN64 $(TAR_OPTIONS) -
endef
MUPEN64PLUS_POST_EXTRACT_HOOKS += MUPEN64PLUS_EXTRACT_PARTS

# Mupen64Plus' own make files (projects/unix), read at 2.6.0 on 2026-12-08:
# HOST_CPU is uname -m's unless given, so a cross build names aarch64 (the
# arm64 new dynarec, PIC, no nasm); USE_GLES=1 builds for OpenGL ES and turns
# the OSD off (it needs desktop GL and GLU); VULKAN=0 drops the video
# extension's Vulkan surface; no netplay. The SDL found is thimsy-sdl2's
# sdl2-config (SDL-PATCH; wave 3 merge). The plugins take the core's API headers (APIDIR).
# INSTALL_STRIP_FLAG empty: "install -s" runs the build machine's strip, which
# cannot read an aarch64 file; Buildroot strips the target itself.
MUPEN64PLUS_MAKE_OPTS = \
	CROSS_COMPILE="$(TARGET_CROSS)" \
	CC="$(TARGET_CC)" \
	CXX="$(TARGET_CXX)" \
	HOST_CPU=aarch64 \
	PIC=1 \
	PREFIX=/usr \
	LIBDIR=/usr/lib \
	PLUGINDIR=/usr/lib/mupen64plus \
	SHAREDIR=/usr/share/mupen64plus \
	COREDIR=/usr/lib/ \
	APIDIR=$(@D)/src/api \
	INSTALL_STRIP_FLAG= \
	OPTFLAGS="$(TARGET_CFLAGS)" \
	SDL_CONFIG="$(STAGING_DIR)/usr/bin/sdl2-config" \
	PKG_CONFIG="$(PKG_CONFIG_HOST_BINARY)" \
	V=1
MUPEN64PLUS_CORE_OPTS = USE_GLES=1 VULKAN=0 NEW_DYNAREC=1 OSD=0 NETPLAY=0
# Per part: the SDL audio plugin without libsamplerate or speexdsp (its
# trivial resampler); Rice for OpenGL ES.
MUPEN64PLUS_OPTS_audio-sdl = NO_SRC=1 NO_SPEEX=1
MUPEN64PLUS_OPTS_video-rice = USE_GLES=1

# GLideN64 is CMake in its src/ (MUPENPLUSAPI is required on Unix); EGL with
# Mesa (no Raspberry Pi detection), NEON and the ARMv8 CRC, no texture packs
# (NOHQ) and no OSD text (NO_OSD, which needs FreeType); option names from
# its src/CMakeLists.txt, read 2026-12-08. Its Revision.h comes from
# getRevision.sh --nogit, which CMake runs when no .git is there.
MUPEN64PLUS_GLIDEN64_CONF_OPTS = \
	-DCMAKE_TOOLCHAIN_FILE=$(HOST_DIR)/share/buildroot/toolchainfile.cmake \
	-DCMAKE_BUILD_TYPE=Release \
	-DMUPENPLUSAPI=ON \
	-DEGL=ON \
	-DMESA=ON \
	-DNEON_OPT=ON \
	-DCRC_ARMV8=ON \
	-DNOHQ=ON \
	-DNO_OSD=ON \
	-DUSE_IPO=OFF

define MUPEN64PLUS_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D)/projects/unix all \
		$(MUPEN64PLUS_MAKE_OPTS) $(MUPEN64PLUS_CORE_OPTS)
	$(foreach p,$(MUPEN64PLUS_PARTS),
		$(TARGET_MAKE_ENV) $(MAKE) -C $(@D)/$(p)/projects/unix all \
			$(MUPEN64PLUS_MAKE_OPTS) $(MUPEN64PLUS_OPTS_$(p))$(sep))
	$(TARGET_MAKE_ENV) $(BR2_CMAKE) -S $(@D)/GLideN64/src -B $(@D)/GLideN64/build \
		$(MUPEN64PLUS_GLIDEN64_CONF_OPTS)
	$(TARGET_MAKE_ENV) $(BR2_CMAKE) --build $(@D)/GLideN64/build -j$(PARALLEL_JOBS)
endef

define MUPEN64PLUS_INSTALL_TARGET_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D)/projects/unix install \
		$(MUPEN64PLUS_MAKE_OPTS) $(MUPEN64PLUS_CORE_OPTS) DESTDIR=$(TARGET_DIR)
	$(foreach p,$(MUPEN64PLUS_PARTS),
		$(TARGET_MAKE_ENV) $(MAKE) -C $(@D)/$(p)/projects/unix install \
			$(MUPEN64PLUS_MAKE_OPTS) $(MUPEN64PLUS_OPTS_$(p)) DESTDIR=$(TARGET_DIR)$(sep))
	# padd's players' section ahead of upstream's InputAutoCfg.ini (installed
	# by input-sdl above), so each named controller finds its buttons
	# (CU-PARITY-11, CU-PLAYERS57-6). A missing upstream file stops the build here.
	test -f $(TARGET_DIR)/usr/share/mupen64plus/InputAutoCfg.ini || \
		{ echo "mupen64plus: input-sdl installed no InputAutoCfg.ini"; exit 1; }
	cat $(MUPEN64PLUS_PKGDIR)/InputAutoCfg-thimsy.ini \
		$(TARGET_DIR)/usr/share/mupen64plus/InputAutoCfg.ini \
		> $(TARGET_DIR)/usr/share/mupen64plus/InputAutoCfg.ini.thimsy
	mv $(TARGET_DIR)/usr/share/mupen64plus/InputAutoCfg.ini.thimsy \
		$(TARGET_DIR)/usr/share/mupen64plus/InputAutoCfg.ini
	so="$$(find $(@D)/GLideN64/build -name mupen64plus-video-GLideN64.so | head -n 1)"; \
	test -n "$$so" || { echo "mupen64plus: GLideN64 built no mupen64plus-video-GLideN64.so"; exit 1; }; \
	$(INSTALL) -D -m 0644 "$$so" $(TARGET_DIR)/usr/lib/mupen64plus/mupen64plus-video-GLideN64.so
	$(INSTALL) -D -m 0644 $(@D)/GLideN64/ini/GLideN64.custom.ini \
		$(TARGET_DIR)/usr/share/mupen64plus/GLideN64.custom.ini
endef

$(eval $(generic-package))
