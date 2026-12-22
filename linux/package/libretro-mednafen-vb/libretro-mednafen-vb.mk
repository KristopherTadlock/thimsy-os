################################################################################
#
# libretro-mednafen-vb
#
################################################################################

# The mednafen_vb core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_MEDNAFEN_VB_VERSION = 3d8052cfee21bf3987545edc684c37f150155d4f
LIBRETRO_MEDNAFEN_VB_SITE = $(call github,libretro,beetle-vb-libretro,$(LIBRETRO_MEDNAFEN_VB_VERSION))
LIBRETRO_MEDNAFEN_VB_LICENSE = GPL-2.0
LIBRETRO_MEDNAFEN_VB_LICENSE_FILES = COPYING

$(eval $(libretro-core-package))
