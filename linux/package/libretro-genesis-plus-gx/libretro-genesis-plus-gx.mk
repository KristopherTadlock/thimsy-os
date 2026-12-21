################################################################################
#
# libretro-genesis-plus-gx
#
################################################################################

# The genesis_plus_gx core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_GENESIS_PLUS_GX_VERSION = 51348f65738b0c75f4b8b4488fbc67645e3769af
LIBRETRO_GENESIS_PLUS_GX_SITE = $(call github,libretro,Genesis-Plus-GX,$(LIBRETRO_GENESIS_PLUS_GX_VERSION))
LIBRETRO_GENESIS_PLUS_GX_LICENSE = Genesis Plus GX licence (non-commercial)
LIBRETRO_GENESIS_PLUS_GX_LICENSE_FILES = LICENSE.txt
LIBRETRO_GENESIS_PLUS_GX_MAKEFILE = Makefile.libretro

$(eval $(libretro-core-package))
