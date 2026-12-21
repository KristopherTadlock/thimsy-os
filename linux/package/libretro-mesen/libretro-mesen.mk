################################################################################
#
# libretro-mesen
#
################################################################################

# The mesen core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_MESEN_VERSION = db07fcfce64cb09e95b4c61bff39d94c457eeddb
LIBRETRO_MESEN_SITE = $(call github,libretro,Mesen,$(LIBRETRO_MESEN_VERSION))
LIBRETRO_MESEN_LICENSE = GPL-3.0
LIBRETRO_MESEN_LICENSE_FILES = LICENSE
LIBRETRO_MESEN_SUBDIR = Libretro

$(eval $(libretro-core-package))
