################################################################################
#
# libretro-a5200
#
################################################################################

# The a5200 core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_A5200_VERSION = 40c6f2f1ad4a3145b328d5baaf010fae6c7e752b
LIBRETRO_A5200_SITE = $(call github,libretro,a5200,$(LIBRETRO_A5200_VERSION))
LIBRETRO_A5200_LICENSE = GPL-2.0
LIBRETRO_A5200_LICENSE_FILES = License.txt

$(eval $(libretro-core-package))
