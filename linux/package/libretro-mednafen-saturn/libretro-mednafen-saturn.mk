################################################################################
#
# libretro-mednafen-saturn
#
################################################################################

# The mednafen_saturn core (CU-CORES, Q-20), built by package/libretro/libretro.mk:
# Beetle Saturn, the accurate Saturn core Android ships beside yabasanshiro.
# Software rendering, 64-bit only. It needs a fast CPU: mods/emulators/
# mednafen-saturn.json shows it only on the strong families (OA-22).

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_MEDNAFEN_SATURN_VERSION = 7126d65b83b65b4316736434ecca2f5ff4f1a3dd
LIBRETRO_MEDNAFEN_SATURN_SITE = $(call github,libretro,beetle-saturn-libretro,$(LIBRETRO_MEDNAFEN_SATURN_VERSION))
LIBRETRO_MEDNAFEN_SATURN_LICENSE = GPL-2.0
LIBRETRO_MEDNAFEN_SATURN_LICENSE_FILES = COPYING

$(eval $(libretro-core-package))
