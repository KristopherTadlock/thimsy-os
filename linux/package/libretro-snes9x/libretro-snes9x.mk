################################################################################
#
# libretro-snes9x
#
################################################################################

# The snes9x core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_SNES9X_VERSION = 204ea1c0b851f960cbf223075eb1c25641cb483c
LIBRETRO_SNES9X_SITE = $(call github,libretro,snes9x,$(LIBRETRO_SNES9X_VERSION))
LIBRETRO_SNES9X_LICENSE = Snes9x licence (non-commercial)
LIBRETRO_SNES9X_LICENSE_FILES = LICENSE
LIBRETRO_SNES9X_SUBDIR = libretro

$(eval $(libretro-core-package))
