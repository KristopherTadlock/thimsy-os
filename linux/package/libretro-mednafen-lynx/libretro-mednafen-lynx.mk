################################################################################
#
# libretro-mednafen-lynx
#
################################################################################

# The mednafen_lynx core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_MEDNAFEN_LYNX_VERSION = fcdefcfb3c11d6d2e71be076a5d3df2e88ab73ed
LIBRETRO_MEDNAFEN_LYNX_SITE = $(call github,libretro,beetle-lynx-libretro,$(LIBRETRO_MEDNAFEN_LYNX_VERSION))
LIBRETRO_MEDNAFEN_LYNX_LICENSE = GPL-2.0
LIBRETRO_MEDNAFEN_LYNX_LICENSE_FILES = COPYING

$(eval $(libretro-core-package))
