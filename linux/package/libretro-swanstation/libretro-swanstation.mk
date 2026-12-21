################################################################################
#
# libretro-swanstation
#
################################################################################

# The swanstation core (CU-CORES, Q-20), built by package/libretro/libretro.mk with
# CMake: SwanStation, the DuckStation-derived PlayStation core Android ships
# beside its default. The library is swanstation_libretro in the build's bin/
# (CMAKE_LIBRARY_OUTPUT_DIRECTORY; its src/libretro sets PREFIX "" and names
# the file swanstation_libretro_android only for Android, read 2026-12-08; the
# path is checked at the first build). Its hardware renderer needs GL 3.1 or
# GLES 3.1; the software renderer is always there.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_SWANSTATION_VERSION = 2446aa936ab8516068c2553336c3cda29f22ac1b
LIBRETRO_SWANSTATION_SITE = https://github.com/libretro/swanstation.git
LIBRETRO_SWANSTATION_SITE_METHOD = git
LIBRETRO_SWANSTATION_GIT_SUBMODULES = YES
LIBRETRO_SWANSTATION_LICENSE = GPL-3.0
LIBRETRO_SWANSTATION_LICENSE_FILES = LICENSE
LIBRETRO_SWANSTATION_DEPENDENCIES = host-pkgconf libegl libgles zlib
LIBRETRO_SWANSTATION_SO = bin/swanstation_libretro.so
LIBRETRO_SWANSTATION_CONF_OPTS = -DCMAKE_BUILD_TYPE=Release

$(eval $(libretro-cmake-core-package))
