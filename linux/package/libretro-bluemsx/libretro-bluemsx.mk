################################################################################
#
# libretro-bluemsx
#
################################################################################

# The bluemsx core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_BLUEMSX_VERSION = 75de53a3c851e1e951f09add6b59314cdf06b46b
LIBRETRO_BLUEMSX_SITE = $(call github,libretro,blueMSX-libretro,$(LIBRETRO_BLUEMSX_VERSION))
LIBRETRO_BLUEMSX_LICENSE = GPL-2.0
LIBRETRO_BLUEMSX_LICENSE_FILES = license.txt
LIBRETRO_BLUEMSX_MAKEFILE = Makefile.libretro
# Read at run time only (CU-IMAGE-APPS-2): with no machine the core starts nothing.
LIBRETRO_BLUEMSX_DEPENDENCIES = cbios

$(eval $(libretro-core-package))
