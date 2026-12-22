################################################################################
#
# libretro-fbneo
#
################################################################################

# The fbneo core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_FBNEO_VERSION = 72481e64b826396a776c7afb0e0f98202a7a2351
LIBRETRO_FBNEO_SITE = $(call github,libretro,FBNeo,$(LIBRETRO_FBNEO_VERSION))
LIBRETRO_FBNEO_LICENSE = FBNeo licence (non-commercial)
LIBRETRO_FBNEO_LICENSE_FILES = src/license.txt
LIBRETRO_FBNEO_DEPENDENCIES = zlib
LIBRETRO_FBNEO_SUBDIR = src/burner/libretro

$(eval $(libretro-core-package))
