################################################################################
#
# libretro-mednafen-ngp
#
################################################################################

# The mednafen_ngp core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_MEDNAFEN_NGP_VERSION = a50d5ac288a81f2104ddf43195a4efdd15c72227
LIBRETRO_MEDNAFEN_NGP_SITE = $(call github,libretro,beetle-ngp-libretro,$(LIBRETRO_MEDNAFEN_NGP_VERSION))
LIBRETRO_MEDNAFEN_NGP_LICENSE = GPL-2.0
LIBRETRO_MEDNAFEN_NGP_LICENSE_FILES = COPYING

$(eval $(libretro-core-package))
