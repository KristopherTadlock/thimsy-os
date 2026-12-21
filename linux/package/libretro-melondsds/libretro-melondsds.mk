################################################################################
#
# libretro-melondsds
#
################################################################################

# The melondsds core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.
# TODO(G10): melonDS DS fetches melonDS and its other dependencies with
# CMake's FetchContent at configure time, which a Buildroot build cannot do
# (no network there). They must become _EXTRA_DOWNLOADS, pinned, with
# FETCHCONTENT_SOURCE_DIR_<NAME> pointing at them; the names come from its
# cmake/ directory at the pinned commit. On Panfrost it renders in software
# (its GL renderer asks for desktop GL; plan 6.2). Not in the Android build
# (DS is a standalone app there), so its commit is chosen for Linux alone.

# Pinned to the commit of an upstream release tag, v1.4.0 (2026-09-27, the
# newest release when it was pinned), outside decision I10 (CU-PARITY03-4):
# Android does not build this core, so mods/retroarch-cores.src.lock has no
# line for it (scripts/core_sources.py's LINUX_PINNED). tools/lint_packages.py
# wants a full 40-digit commit here; --sync-cores leaves it alone.
LIBRETRO_MELONDSDS_VERSION = f394adbacb5722ee97c1b37c8064da9a25818310
LIBRETRO_MELONDSDS_SITE = https://github.com/JesseTG/melonds-ds.git
LIBRETRO_MELONDSDS_SITE_METHOD = git
LIBRETRO_MELONDSDS_GIT_SUBMODULES = YES
LIBRETRO_MELONDSDS_LICENSE = GPL-3.0
LIBRETRO_MELONDSDS_LICENSE_FILES = LICENSE
LIBRETRO_MELONDSDS_DEPENDENCIES = host-pkgconf libegl libgles zlib
LIBRETRO_MELONDSDS_SO = src/libretro/melondsds_libretro.so
LIBRETRO_MELONDSDS_CONF_OPTS = \
	-DENABLE_OPENGL=OFF \
	-DENABLE_JIT=ON \
	-DBUILD_TESTING=OFF

$(eval $(libretro-cmake-core-package))
