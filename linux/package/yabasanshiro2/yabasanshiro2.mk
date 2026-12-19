################################################################################
#
# yabasanshiro2
#
################################################################################

# YabaSanshiro 2 at the Android app's version and fork: Thimsy's build 7
# of 1.20.55 (tools/yabasanshiro2/build.sh: YABA_VERSION, THIMSY_BUILD),
# the Saturn default on Linux (CU-YABA2-LINUX-1). The source is the GPL
# distribution devMiyax publishes; the fork's patch series
# (tools/yabasanshiro2/patches) is applied whole, so the core is the
# APK's: square-screen centring, fast-forward as a core state and
# custom shaders included. The Android app's parts of the series edit
# files the Linux build does not compile. Thimsy's Linux frontend
# (tools/yabasanshiro2/linux, an SDL2 port) is copied in as the
# yabause/src/thimsy port. Both arrive in the yabasanshiro2 tarball
# linux/build.sh archives from tools/yabasanshiro2 (the
# retroarch-presets pattern), so there is one copy of the fork.
YABASANSHIRO2_VERSION = 1.20.55
YABASANSHIRO2_SOURCE = yabasanshiro-src-$(YABASANSHIRO2_VERSION).tar.gz
YABASANSHIRO2_SITE = https://d1t36rsydvwkyk.cloudfront.net
YABASANSHIRO2_LICENSE = GPL-2.0+
YABASANSHIRO2_LICENSE_FILES = LICENSE yabause/COPYING.txt
# SDL through its sdl2 pkg-config module: Thimsy's SDL2, or sdl2-compat
# on Thimsy's SDL3 (thimsy-sdl2's choice, decision I43, SDL-PATCH).
YABASANSHIRO2_SUBDIR = yabause
YABASANSHIRO2_DEPENDENCIES = host-pkgconf thimsy-sdl2 libegl libgles zlib

# libchdr, which the project's CMake downloads at build time
# (external_libchdr.cmake): pinned here as an extra download and pointed
# at the local copy in the post-patch hook, so the build is offline.
YABASANSHIRO2_LIBCHDR_VERSION = 5a642352731a5abb1322bf0749b0e1822ebb393a
YABASANSHIRO2_LIBCHDR = libchdr-$(YABASANSHIRO2_LIBCHDR_VERSION).tar.gz
YABASANSHIRO2_EXTRA_DOWNLOADS = \
	https://github.com/devmiyax/libchdr/archive/$(YABASANSHIRO2_LIBCHDR_VERSION)/$(YABASANSHIRO2_LIBCHDR)

# The Android native build's options (build.sh) with the thimsy port in
# the android port's place: the devMiyax SH-2 dynarec, no C68K, no old
# SH-2 dynarec, GLES through EGL (USE_EGL: async rendering, as Android),
# SDL sound, no Vulkan on Mali (decision D11), no OpenAL/OpenSL, no SSF
# player. Option names read from yabause/src/CMakeLists.txt 2026-12-19;
# checked at the first build (TODO.md YABA2-LINUX).
YABASANSHIRO2_CONF_OPTS = \
	-DCMAKE_BUILD_TYPE=Release \
	-DYAB_PORTS=thimsy \
	-DUSE_EGL=ON \
	-DYAB_WANT_DYNAREC_DEVMIYAX=TRUE \
	-DSH2_DYNAREC=OFF \
	-DYAB_WANT_C68K=FALSE \
	-DYAB_WANT_Q68=FALSE \
	-DYAB_WANT_ARM7=TRUE \
	-DYAB_WANT_VULKAN=OFF \
	-DYAB_WANT_OPENAL=OFF \
	-DYAB_WANT_OPENSL=OFF \
	-DYAB_USE_SSF=OFF

# The fork and the frontend, from linux/build.sh's archive of
# tools/yabasanshiro2. The series runs in its own order, each script
# with the source top as its argument, as build.sh runs it; the source
# top here is $(@D) (the tarball's yabasanshiro-<version> stripped).
define YABASANSHIRO2_APPLY_THIMSY_FORK
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "yabasanshiro2: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the source tarball"; exit 1; }
	mkdir -p $(@D)/thimsy-tools
	tar -xzf $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/yabasanshiro2-$(THIMSY_GIT_SHA).tar.gz \
		-C $(@D)/thimsy-tools --strip-components=1
	while read -r file _rest; do \
		case "$$file" in ''|'#'*) continue ;; esac; \
		bash $(@D)/thimsy-tools/patches/$$file $(@D) || exit 1; \
	done < $(@D)/thimsy-tools/patches/series
	cp -R $(@D)/thimsy-tools/linux $(@D)/yabause/src/thimsy
	mkdir -p $(@D)/libchdr-src
	tar -xzf $(DL_DIR)/$(YABASANSHIRO2_LIBCHDR) -C $(@D)/libchdr-src --strip-components=1
	$(SED) 's|GIT_REPOSITORY.*|SOURCE_DIR "$(@D)/libchdr-src"|' \
		$(@D)/yabause/CMake/Packages/external_libchdr.cmake
	$(SED) '/GIT_TAG/d' $(@D)/yabause/CMake/Packages/external_libchdr.cmake
endef
YABASANSHIRO2_POST_PATCH_HOOKS += YABASANSHIRO2_APPLY_THIMSY_FORK

# The frontend installs /usr/bin/yabasanshiro2 (its CMakeLists),
# mods/emulators/yabasanshiro2.json's argv[0]. Settings, states and the
# BIOS folder follow HOME (/storage): .config/yabasanshiro2.

$(eval $(cmake-package))
