################################################################################
#
# libretro-mednafen-saturn
#
################################################################################

# The mednafen_saturn core (CU-CORES, Q-20), built by package/libretro/libretro.mk:
# Beetle Saturn, the accurate Saturn core Android ships beside yabasanshiro.
# Software rendering, 64-bit only. It needs a fast CPU: mods/emulators/
# mednafen-saturn.json shows it only on the strong families (OA-22).

# The commit of mods/retroarch-cores.src.lock (decision I10): pending until
# scripts/core_sources.py has read the Android build's core from the build
# cache. tools/lint_packages.py reports it as pending until then, and checks
# it against the lock afterwards (--sync-cores writes it).
LIBRETRO_MEDNAFEN_SATURN_VERSION = TODO
LIBRETRO_MEDNAFEN_SATURN_SITE = $(call github,libretro,beetle-saturn-libretro,$(LIBRETRO_MEDNAFEN_SATURN_VERSION))
LIBRETRO_MEDNAFEN_SATURN_LICENSE = GPL-2.0
LIBRETRO_MEDNAFEN_SATURN_LICENSE_FILES = COPYING

$(eval $(libretro-core-package))
