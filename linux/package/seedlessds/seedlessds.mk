################################################################################
#
# seedlessds
#
################################################################################

# SeedlessDS's Linux frontend (parity-17, DECISIONS.md CU-SEEDLESS-LINUX-1):
# the owner's app fork, KristopherTadlock/SeedlessDS, whose linux/ folder is
# the SDL2 frontend, with its core submodule pointed at the owner's core fork
# (KristopherTadlock/SeedlessDS-Core) at the commit that carries the core's
# Linux platform layer (SEEDLESS_PLATFORM=linux), based on core e5cd9c1
# (CU-SEEDLESS-LINUX-2). thimsy-os keeps no SeedlessDS source: this recipe
# only builds the pinned fork commit.
#
# TODO(parity-17 fork work): the version is the app fork's commit that holds
# linux/ and the repointed core submodule. Neither fork has that commit yet
# (app fork main is 437c7f8, 1.0.4 without linux/; core fork mainSub is
# e5cd9c1 with the Android platform only), and the fork work needs the
# owner's clearance to clone and push. Until it is pinned, lint_packages.py
# reports the package as pending and an image build refuses it.
SEEDLESSDS_VERSION = TODO
SEEDLESSDS_SITE = https://github.com/KristopherTadlock/SeedlessDS.git
SEEDLESSDS_SITE_METHOD = git
# The core (and its Lua 5.3.0 submodule) come with the app: legal-info keeps
# the git tarball with its submodules, the source offer for all of them.
SEEDLESSDS_GIT_SUBMODULES = YES
SEEDLESSDS_SUBDIR = linux
SEEDLESSDS_LICENSE = GPL-3.0-or-later (SeedlessDS, SeedlessDS-Core), MIT (Lua), BSD-2-Clause (libarchive), LGPL-3.0 (unarr), Public Domain (LZMA SDK)
SEEDLESSDS_LICENSE_FILES = LICENSE LICENSING.md core/LICENSE core/third_party/LICENSES.md
SEEDLESSDS_DEPENDENCIES = host-pkgconf thimsy-sdl2 libegl libgles zlib

# The core's third-party archives, which its CMake would fetch at configure
# time (core/third_party/CMakeLists.txt, read at e5cd9c1 on 2026-12-21: the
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
# GCC 14 with no PGO profile (the profile is the NDK clang's).
SEEDLESSDS_CONF_OPTS = \
	-DCMAKE_BUILD_TYPE=Release \
	-DSEEDLESS_PLATFORM=linux \
	-DSEEDLESS_THIRD_PARTY_DIR=$(@D)/third-party-dl \
	-DSEEDLESS_PGO=OFF

# The frontend installs /usr/bin/seedlessds (mods/emulators/seedlessds.json's
# argv[0]) and /usr/share/seedlessds: the app's assets it copies into the
# system folder at the first start (game_database.xml, config/LC_default.dat,
# the replacement BIOS files, shaders/) and prefs-version, the settings model
# it follows: 111, SeedlessDS 1.0.1's versionCode, which Nano's DS layout step
# reads (EmulatorPaths.h dsLayoutPlaces; NanoDsLayout.h kSeedlessVersionCode).
define SEEDLESSDS_CHECK_PREFS_VERSION
	test "$$(cat $(TARGET_DIR)/usr/share/seedlessds/prefs-version)" = 111 || { \
		echo "seedlessds: prefs-version is not 111 (SeedlessDS 1.0.1's settings model)"; exit 1; }
endef
SEEDLESSDS_POST_INSTALL_TARGET_HOOKS += SEEDLESSDS_CHECK_PREFS_VERSION

$(eval $(cmake-package))
