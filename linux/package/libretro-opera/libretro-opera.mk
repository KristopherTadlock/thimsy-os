################################################################################
#
# libretro-opera
#
################################################################################

# The opera core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.
# Medium profile (2 GB images).

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_OPERA_VERSION = 973f5dd1b9a85b9631c837c3de91bfac976487c7
LIBRETRO_OPERA_SITE = $(call github,libretro,opera-libretro,$(LIBRETRO_OPERA_VERSION))
LIBRETRO_OPERA_LICENSE = LGPL-2.1, non-commercial (parts)
LIBRETRO_OPERA_LICENSE_FILES = LICENSE

$(eval $(libretro-core-package))
