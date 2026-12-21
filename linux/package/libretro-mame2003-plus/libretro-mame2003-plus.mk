################################################################################
#
# libretro-mame2003-plus
#
################################################################################

# The mame2003_plus core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_MAME2003_PLUS_VERSION = a4df20aee7e101304ee094c75a6fdf0c19782f65
LIBRETRO_MAME2003_PLUS_SITE = $(call github,libretro,mame2003-plus-libretro,$(LIBRETRO_MAME2003_PLUS_VERSION))
LIBRETRO_MAME2003_PLUS_LICENSE = MAME licence (non-commercial)
LIBRETRO_MAME2003_PLUS_LICENSE_FILES = LICENSE.md
LIBRETRO_MAME2003_PLUS_DEPENDENCIES = zlib

$(eval $(libretro-core-package))
