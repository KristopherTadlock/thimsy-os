################################################################################
#
# libretro-swanstation
#
################################################################################

# The swanstation core (CU-CORES, Q-20), built by package/libretro/libretro.mk with
# CMake: SwanStation, the DuckStation-derived PlayStation core Android ships
# beside its default. The library is swanstation_libretro.so at the top of the
# build (its src/libretro/CMakeLists.txt sets the target's output folder to
# CMAKE_BINARY_DIR, not the project's bin/). Its hardware renderer needs GL 3.1
# or GLES 3.1; the software renderer is always there.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_SWANSTATION_VERSION = 631f0fb31b809e0f889d7c551fe695788e39c1d3
LIBRETRO_SWANSTATION_SITE = https://github.com/libretro/swanstation.git
LIBRETRO_SWANSTATION_SITE_METHOD = git
LIBRETRO_SWANSTATION_GIT_SUBMODULES = YES
LIBRETRO_SWANSTATION_LICENSE = GPL-3.0
LIBRETRO_SWANSTATION_LICENSE_FILES = LICENSE
LIBRETRO_SWANSTATION_DEPENDENCIES = host-pkgconf libegl libgles zlib
LIBRETRO_SWANSTATION_CONF_OPTS = -DCMAKE_BUILD_TYPE=Release

$(eval $(libretro-cmake-core-package))
