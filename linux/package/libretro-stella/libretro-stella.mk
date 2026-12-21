################################################################################
#
# libretro-stella
#
################################################################################

# The stella core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_STELLA_VERSION = 81d362f371bbb3300bf546e0013ba844b54a8492
LIBRETRO_STELLA_SITE = $(call github,stella-emu,stella,$(LIBRETRO_STELLA_VERSION))
LIBRETRO_STELLA_LICENSE = GPL-2.0
LIBRETRO_STELLA_LICENSE_FILES = License.txt
LIBRETRO_STELLA_SUBDIR = src/os/libretro

$(eval $(libretro-core-package))
