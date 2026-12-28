################################################################################
#
# seedlessds
#
################################################################################

# SeedlessDS's Linux frontend (parity-17, DECISIONS.md CU-SEEDLESS-LINUX-1):
# the owner's app fork, KristopherTadlock/SeedlessDS, whose linux/ folder is
# the SDL2 frontend with the app's own screens, with its core submodule
# pointed at the owner's core fork (KristopherTadlock/SeedlessDS-Core) at the
# commit that carries the core's Linux platform layer
# (SEEDLESS_PLATFORM=linux): core
# 61444507bfbdeccc0cb986027e78332fd2196fa8 (CU-SEEDLESS-LINUX-2).
# thimsy-os keeps no SeedlessDS source: this recipe only builds the pinned
# fork commit (branch linux/controller-menus: the frontend with the app's menus, settings,
# touch controls and RetroAchievements, CU-SEEDLESS-PIN-6).
SEEDLESSDS_VERSION = 7607c9a782a88fc3cfc109c1b7af1dd7f624cc00
SEEDLESSDS_SITE = https://github.com/KristopherTadlock/SeedlessDS.git
SEEDLESSDS_SITE_METHOD = git
# The submodules come with the app: the core (with its own, Lua 5.3.0), Dear
# ImGui (linux/third_party/imgui) and rcheevos (app/src/main/cpp/rcheevos).
# legal-info keeps the git tarball with them, the source offer for all of them.
SEEDLESSDS_GIT_SUBMODULES = YES
SEEDLESSDS_SUBDIR = linux
SEEDLESSDS_LICENSE = GPL-3.0-or-later (SeedlessDS, SeedlessDS-Core, melonDS Wi-Fi and game database), MIT (Lua, ENet, SMAA, rcheevos, Dear ImGui with stb and its built-in fonts), BSD-2-Clause (libarchive, replacement BIOS), BSD-3-Clause (FXAA), OFL-1.1 (Manrope, Space Grotesk), Zlib (MD5 in rcheevos), Apache-2.0 (BLAKE2 in libarchive), LGPL-3.0 (unarr), GPL-2.0-or-later (shaders), Public Domain (LZMA SDK, PPMd, AES in rcheevos, Quilez and Scanline shaders)
# The forks' own texts, then the app's notices for what the Linux build
# compiles in or installs (lua.h, Dear ImGui's stb headers and imgui_draw.cpp,
# for its built-in fonts, carry their licences themselves).
SEEDLESSDS_LICENSE_FILES = \
	LICENSE \
	LICENSING.md \
	core/LICENSE \
	core/third_party/LICENSES.md \
	core/third_party/enet/LICENSE \
	core/third_party/melonds_wifi/LICENSE \
	core/third_party/lua/lua.h \
	linux/third_party/imgui/LICENSE.txt \
	linux/third_party/imgui/imgui_draw.cpp \
	linux/third_party/imgui/imstb_rectpack.h \
	linux/third_party/imgui/imstb_textedit.h \
	linux/third_party/imgui/imstb_truetype.h \
	app/src/main/cpp/rcheevos/LICENSE \
	app/src/main/assets/licenses/00-SeedlessDS-notices.txt \
	app/src/main/assets/licenses/Apache-2.0.txt \
	app/src/main/assets/licenses/BIOS-BSD-2-Clause.txt \
	app/src/main/assets/licenses/FXAA-BSD-3-Clause.txt \
	app/src/main/assets/licenses/GPL-2.0.txt \
	app/src/main/assets/licenses/GPL-3.0.txt \
	app/src/main/assets/licenses/GPL-shader-notices.txt \
	app/src/main/assets/licenses/HQ2X-GPL.txt \
	app/src/main/assets/licenses/Scale2X-GPL.txt \
	app/src/main/assets/licenses/SMAA.txt \
	app/src/main/assets/licenses/Quilez-public-domain.txt \
	app/src/main/assets/licenses/Scanline-public-domain.txt \
	app/src/main/assets/licenses/libarchive-notices.txt \
	app/src/main/assets/licenses/unarr-notices.txt \
	app/src/main/assets/licenses/unarr-authors.txt \
	app/src/main/assets/licenses/LGPL-3.0.txt \
	app/src/main/assets/licenses/LZMA-public-domain.txt \
	app/src/main/assets/licenses/Lua-MIT.txt \
	app/src/main/assets/licenses/Manrope-OFL.txt \
	app/src/main/assets/licenses/SpaceGrotesk-OFL.txt \
	app/src/main/assets/licenses/rcheevos-MIT.txt \
	app/src/main/assets/licenses/rcheevos-extra-notices.txt \
	app/src/main/assets/licenses/melonDS-WiFi.txt \
	app/src/main/assets/licenses/melonDS-game-database.txt
# host-python3: the build makes the string table and the three fonts with the
# standard library only. libcurl: RetroAchievements, over HTTPS with the
# image's certificates (ca-certificates, a run-time need: Config.in).
SEEDLESSDS_DEPENDENCIES = host-pkgconf host-python3 thimsy-sdl2 libegl libgles libcurl zlib

# The core's third-party archives, which its CMake would fetch at configure
# time (core/third_party/CMakeLists.txt, read at 0a951ef2 on 2026-12-22, unchanged at 61444507: the
# same URLs and SHA-256 pins). Buildroot builds offline, so they are
# downloads of this package, hashed in seedlessds.hash, and copied into the
# build folder, where the core's CMake checks their SHA-256 again and unpacks
# them (never into the download folder).
SEEDLESSDS_EXTRA_DOWNLOADS = \
	https://www.libarchive.org/downloads/libarchive-3.8.9.tar.xz \
	https://github.com/selmf/unarr/releases/download/v1.1.1/unarr-1.1.1.tar.xz \
	https://www.7-zip.org/a/lzma920.tar.bz2

define SEEDLESSDS_THIRD_PARTY_COPY
	mkdir -p $(@D)/third-party-dl
	$(foreach f,$(notdir $(SEEDLESSDS_EXTRA_DOWNLOADS)),
		cp $(SEEDLESSDS_DL_DIR)/$(f) $(@D)/third-party-dl/$(f)$(sep))
endef
SEEDLESSDS_PRE_CONFIGURE_HOOKS += SEEDLESSDS_THIRD_PARTY_COPY

# The frontend's CMake (linux/CMakeLists.txt in the fork): the core built for
# the Linux platform layer, its third-party archives from the build folder,
# GCC 14 with no PGO profile (the profile is the NDK clang's). The font for
# Chinese and Japanese is thimsy-fonts' (a run-time need: Config.in).
SEEDLESSDS_CONF_OPTS = \
	-DCMAKE_BUILD_TYPE=Release \
	-DSEEDLESS_PLATFORM=linux \
	-DSEEDLESS_THIRD_PARTY_DIR=$(@D)/third-party-dl \
	-DSEEDLESS_PGO=OFF \
	-DSEEDLESS_CJK_FONT=/usr/share/fonts/thimsy/NotoSansCJK-Regular.ttc

# The frontend installs /usr/bin/seedlessds (mods/emulators/seedlessds.json's
# argv[0]) and /usr/share/seedlessds: the app's assets it copies into the
# system folder at the first start (game_database.xml, config/LC_default.dat,
# the replacement BIOS files, shaders/), the screens' fonts/ and licenses/ (the
# texts Help shows) and prefs-version, the settings model
# it follows: 111, SeedlessDS 1.0.1's versionCode, which Nano's DS layout step
# reads (EmulatorPaths.h dsLayoutPlaces; NanoDsLayout.h kSeedlessVersionCode).
define SEEDLESSDS_CHECK_PREFS_VERSION
	test "$$(cat $(TARGET_DIR)/usr/share/seedlessds/prefs-version)" = 111 || { \
		echo "seedlessds: prefs-version is not 111 (SeedlessDS 1.0.1's settings model)"; exit 1; }
endef
SEEDLESSDS_POST_INSTALL_TARGET_HOOKS += SEEDLESSDS_CHECK_PREFS_VERSION

$(eval $(cmake-package))
