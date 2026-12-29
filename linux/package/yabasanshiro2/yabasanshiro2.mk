################################################################################
#
# yabasanshiro2
#
################################################################################

# YabaSanshiro 2 at the Android app's version and fork: Thimsy's build 8
# of 1.20.55 (tools/yabasanshiro2/build.sh: YABA_VERSION, THIMSY_BUILD),
# the Saturn default on Linux (CU-YABA2-LINUX-1). The source is the GPL
# distribution devMiyax publishes; the fork's patch series
# (tools/yabasanshiro2/patches) is applied whole, so the core is the
# APK's: square-screen centring, fast-forward as a core state and
# custom shaders included. The Android app's parts of the series edit
# files the Linux build does not compile (build 8's 0012 is one; its
# rule, players follow their device, is the frontend's
# yaba_linux_players.h). Thimsy's Linux frontend
# (tools/yabasanshiro2/linux, an SDL2 port) is copied in as the
# yabause/src/thimsy port. Both arrive in the yabasanshiro2 tarball
# linux/build.sh archives from tools/yabasanshiro2 (the
# retroarch-presets pattern), so there is one copy of the fork. That
# tarball is an extra download (below), not a hook's side file, so
# legal-info saves it with the upstream source: together they are the
# corresponding source of what ships. Its hash varies with the commit,
# so linux/build.sh writes this package's hash file (the fork tarball's
# hash, then extra-downloads.hash's pinned lines), as for thimsy-data.
YABASANSHIRO2_VERSION = 1.20.55
YABASANSHIRO2_SOURCE = yabasanshiro-src-$(YABASANSHIRO2_VERSION).tar.gz
YABASANSHIRO2_SITE = https://d1t36rsydvwkyk.cloudfront.net
# libchdr is linked in (below), with the lzma, zlib and zstd copies it
# vendors under deps/; their licence texts are in the libchdr-src tree
# the hook unpacks, with dr_flac's at the end of its header. The rest is third-party code in the project's own
# yabause/src that this build compiles in, read in the 1.20.55 tarball
# (CU-YABA8-LINUX-4). It has no licence files of its own, so the files
# named are the sources that carry the notices: Musashi's readme,
# crt/README.md (the CRT shaders' three notices), and headers for the
# others. The Roboto fonts are byte arrays whose name table says
# Apache-2.0; the text is the frontend's Roboto-LICENSE.txt. Hashes in
# extra-downloads.hash.
YABASANSHIRO2_LICENSE = GPL-2.0+ (YabaSanshiro 2, the Thimsy fork and Linux frontend), \
	BSD-3-Clause (libchdr), BSD-3-Clause (zstd, in libchdr), Zlib (zlib, in libchdr), public domain (LZMA SDK, in libchdr), \
	public domain or MIT-0 (dr_flac, in libchdr), \
	MIT (Musashi), Zlib (NanoVG, fontstash), public domain (stb_image, stb_truetype, in NanoVG), \
	Apache-2.0 (Roboto fonts), MIT or public domain (JsonCpp), Zlib (base64.h), \
	MIT (crt-hyllian, NewPixie shaders), public domain (crt-lottes shader), BSD-3-Clause (FXAA shader), \
	public domain (SH-2 disassembler and assembler), free to use and redistribute (profile.c)
YABASANSHIRO2_LICENSE_FILES = LICENSE yabause/COPYING.txt \
	libchdr-src/LICENSE.txt libchdr-src/deps/lzma-24.05/LICENSE \
	libchdr-src/deps/zlib-1.3.1/LICENSE libchdr-src/deps/zstd-1.5.6/LICENSE \
	libchdr-src/include/dr_libs/dr_flac.h yabause/src/base64.h \
	yabause/src/musashi/readme.txt yabause/src/nanovg/nanovg.h \
	yabause/src/nanovg/fontstash.h yabause/src/nanovg/stb_image.h \
	yabause/src/nanovg/stb_truetype.h thimsy-tools/linux/Roboto-LICENSE.txt \
	yabause/src/json/json-forwards.h yabause/src/crt/README.md \
	yabause/src/shaders/FXAA_DefaultES.h yabause/src/profile.h
# SDL through its sdl2 pkg-config module: Thimsy's SDL2, or sdl2-compat
# on Thimsy's SDL3 (thimsy-sdl2's choice, decision I43, SDL-PATCH).
# host-python3: ten of the fork's twelve patch scripts run python3 -I
# from the post-patch hook. Dependencies are not guaranteed built
# before the patch step, so the scripts call bare python3: Buildroot
# itself requires a host python3, and its PATH puts $(HOST_DIR)/bin
# first once host-python3 is built. The scripts use only the stdlib.
YABASANSHIRO2_SUBDIR = yabause
YABASANSHIRO2_DEPENDENCIES = host-pkgconf host-python3 thimsy-sdl2 libegl libgles zlib

# libchdr, which the project's CMake downloads at build time
# (external_libchdr.cmake): pinned here as an extra download and pointed
# at the local copy in the post-patch hook, so the build is offline.
# The fork tarball rides the same way (file:// into build.sh's
# thimsy-src), so legal-info holds it too. The leading "file+" names the
# download method: Buildroot adds it for a package's _SITE only, and hands
# an extra download without one to wget, which knows no file://.
YABASANSHIRO2_LIBCHDR_VERSION = 5a642352731a5abb1322bf0749b0e1822ebb393a
YABASANSHIRO2_LIBCHDR = libchdr-$(YABASANSHIRO2_LIBCHDR_VERSION).tar.gz
YABASANSHIRO2_EXTRA_DOWNLOADS = \
	https://github.com/devmiyax/libchdr/archive/$(YABASANSHIRO2_LIBCHDR_VERSION)/$(YABASANSHIRO2_LIBCHDR) \
	file+file://$(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/yabasanshiro2-$(THIMSY_GIT_SHA).tar.gz

# The Android native build's options (build.sh) with the thimsy port in
# the android port's place: the devMiyax SH-2 dynarec, no C68K, no old
# SH-2 dynarec, GLES through EGL (USE_EGL: async rendering, as Android),
# SDL sound, no Vulkan on Mali (decision D11), no OpenAL/OpenSL, no SSF
# player. Option names read from yabause/src/CMakeLists.txt 2026-12-19;
# configured with them natively 2026-12-21 (CU-YABA8-LINUX-2).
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

# The app is built by clang against bionic; GCC 14 against glibc needs:
# _XOPEN_SOURCE: the project asks for -std=c99 on aarch64, where glibc
# hides ftruncate and fileno (memory.c), an error since GCC 14.
# -Wno-error=incompatible-pointer-types: a warning for clang, an error
# since GCC 14 (vidogl.c, ygles.c and yglshaderes.c).
# -fno-strict-aliasing: those calls write a 32-bit colour through a
# 16-bit pointer.
# BUILD_SHARED_LIBS: Buildroot turns it on, which would make the core a
# libyabause.so that nothing installs.
YABASANSHIRO2_CONF_OPTS += \
	-DBUILD_SHARED_LIBS=OFF \
	-DCMAKE_C_FLAGS="$(TARGET_CFLAGS) -D_XOPEN_SOURCE=700 -fno-strict-aliasing -Wno-error=incompatible-pointer-types" \
	-DCMAKE_CXX_FLAGS="$(TARGET_CXXFLAGS) -fno-strict-aliasing"

# The fork and the frontend, from linux/build.sh's archive of
# tools/yabasanshiro2 (an extra download, above). The series runs in
# its own order, each script with the source top as its argument, as
# build.sh runs it; the source top here is $(@D) (the tarball's
# yabasanshiro-<version> stripped).
#
# Offline, checked against the 1.20.55 tarball's CMake (2026-12-20):
# src/CMakeLists.txt includes external_libchdr.cmake (redirected to
# the pinned archive below) and external_zlib.cmake unconditionally.
# An ExternalProject target is in `all` by default, so the zlib one
# would git-clone madler/zlib at build time even though only the
# Windows build depends on it; EXCLUDE_FROM_ALL TRUE keeps it out of
# this build (the system zlib above is the one linked; the TRUE is
# load-bearing -- a bare EXCLUDE_FROM_ALL in ExternalProject_Add
# takes the next token as its value and is false). external_libpng
# and external_curl are included only by the android, glfw, nx,
# retro_arena and vulkan ports, none of which this build compiles
# (YAB_PORTS=thimsy, Vulkan off), so libpng is not downloaded; the
# grep below fails the build if that stops being true, instead of
# letting a version bump download at build time.
#
# scsp.cpp: the sound thread's wait between frames has a branch for
# Android and one for Linux that does not compile (it passes a timespec
# to time() and ctime()); Linux takes the app's.
#
# thr-linux.cpp: the handler of the signal that wakes a core thread is
# commented out of its sigaction, so the signal's default action ends the
# emulator when the sound stops at exit.
#
# src/CMakeLists.txt builds the GLES core (USE_EGL) only when it finds
# desktop OpenGL, which the image does not have. external_libchdr.cmake
# hands libchdr's own CMake no toolchain on Linux, so a cross build would
# compile it for the host.
define YABASANSHIRO2_APPLY_THIMSY_FORK
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "yabasanshiro2: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the source tarball"; exit 1; }
	mkdir -p $(@D)/thimsy-tools
	tar -xzf $(YABASANSHIRO2_DL_DIR)/yabasanshiro2-$(THIMSY_GIT_SHA).tar.gz \
		-C $(@D)/thimsy-tools --strip-components=1
	while read -r file _rest || [ -n "$$file" ]; do \
		case "$$file" in ''|'#'*) continue ;; esac; \
		case "$$file" in \
			[0-9][0-9][0-9][0-9]-[a-z0-9]*.sh) ;; \
			*) echo "yabasanshiro2: series entry '$$file' is not a patch script name"; exit 1 ;; \
		esac; \
		slug=$${file#????-}; slug=$${slug%.sh}; \
		case "$$slug" in ''|*[!a-z0-9_-]*) \
			echo "yabasanshiro2: series entry '$$file' is not a patch script name"; exit 1 ;; \
		esac; \
		test -f $(@D)/thimsy-tools/patches/$$file && test ! -L $(@D)/thimsy-tools/patches/$$file || { \
			echo "yabasanshiro2: series entry '$$file' is missing or not a regular file"; exit 1; }; \
		bash $(@D)/thimsy-tools/patches/$$file $(@D) || exit 1; \
	done < $(@D)/thimsy-tools/patches/series
	cp -R $(@D)/thimsy-tools/linux $(@D)/yabause/src/thimsy
	$(SED) 's/^#if defined(ANDROID)/#if defined(ANDROID) || defined(ARCH_IS_LINUX)/' \
		$(@D)/yabause/src/scsp.cpp
	@grep -q '^#if defined(ANDROID) || defined(ARCH_IS_LINUX)' $(@D)/yabause/src/scsp.cpp || { \
		echo "yabasanshiro2: scsp.cpp changed shape; the sound thread's wait is not the app's"; exit 1; }
	$(SED) 's/^   static struct sigaction sa;/& sa.sa_handler = dummy_sighandler;/' \
		$(@D)/yabause/src/thr-linux.cpp
	@grep -q '^   static struct sigaction sa; sa.sa_handler = dummy_sighandler;' $(@D)/yabause/src/thr-linux.cpp || { \
		echo "yabasanshiro2: thr-linux.cpp changed shape; the wake signal has no handler"; exit 1; }
	$(SED) 's/if (OPENGL_FOUND )/if (OPENGL_FOUND OR USE_EGL)/' $(@D)/yabause/src/CMakeLists.txt
	@grep -q 'if (OPENGL_FOUND OR USE_EGL)' $(@D)/yabause/src/CMakeLists.txt || { \
		echo "yabasanshiro2: src/CMakeLists.txt changed shape; the GLES core needs desktop OpenGL"; exit 1; }
	mkdir -p $(@D)/libchdr-src
	tar -xzf $(YABASANSHIRO2_DL_DIR)/$(YABASANSHIRO2_LIBCHDR) -C $(@D)/libchdr-src --strip-components=1
	$(SED) 's|GIT_REPOSITORY.*|SOURCE_DIR "$(@D)/libchdr-src"|' \
		$(@D)/yabause/CMake/Packages/external_libchdr.cmake
	$(SED) '/GIT_TAG/d' $(@D)/yabause/CMake/Packages/external_libchdr.cmake
	$(SED) 's|set(ADDITIONAL_CMAKE_ARGS "")|set(ADDITIONAL_CMAKE_ARGS -DCMAKE_TOOLCHAIN_FILE=$${CMAKE_TOOLCHAIN_FILE})|' \
		$(@D)/yabause/CMake/Packages/external_libchdr.cmake
	@grep -q 'ARGS -DCMAKE_TOOLCHAIN_FILE=' $(@D)/yabause/CMake/Packages/external_libchdr.cmake || { \
		echo "yabasanshiro2: external_libchdr.cmake changed shape; libchdr would be built for the host"; exit 1; }
	@! grep -q 'GIT_REPOSITORY' $(@D)/yabause/CMake/Packages/external_libchdr.cmake || { \
		echo "yabasanshiro2: external_libchdr.cmake still downloads libchdr"; exit 1; }
	$(SED) 's|^\(    zlib\)[[:space:]]*$$|\1\n    EXCLUDE_FROM_ALL TRUE|' \
		$(@D)/yabause/CMake/Packages/external_zlib.cmake
	@grep -Eq 'EXCLUDE_FROM_ALL[[:space:]]+TRUE' $(@D)/yabause/CMake/Packages/external_zlib.cmake || { \
		echo "yabasanshiro2: external_zlib.cmake changed shape; it would download zlib"; \
		exit 1; }
	@if grep -Eq '^[[:space:]]*include\(.*external_(libpng|curl)' \
			$(@D)/yabause/src/CMakeLists.txt \
			$(@D)/yabause/src/thimsy/CMakeLists.txt; then \
		echo "yabasanshiro2: this build now includes external_libpng/external_curl," \
			"which download at build time; pin and redirect them first"; exit 1; \
	fi
endef
YABASANSHIRO2_POST_PATCH_HOOKS += YABASANSHIRO2_APPLY_THIMSY_FORK

# The frontend installs /usr/bin/yabasanshiro2 (its CMakeLists),
# mods/emulators/yabasanshiro2.json's argv[0]. Settings, states and the
# BIOS folder follow HOME (/storage): .config/yabasanshiro2.

$(eval $(cmake-package))
