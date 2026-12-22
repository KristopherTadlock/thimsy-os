################################################################################
#
# libretro-sameboy
#
################################################################################

# The sameboy core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.
# Upstream SameBoy builds its boot ROMs with rgbds; its libretro branch, which
# the buildbot builds Android's core from (BUILD-3), carries them prebuilt in
# BootROMs/prebuilt. Its Makefile finds them only through BOOTROMS_DIR, as
# libretro's CI sets it, and turns them into C with the build machine's hexdump
# (bsdextrautils in build.sh).

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_SAMEBOY_VERSION = 90e2899574b7b63c59dce8a7276783426d52a068
LIBRETRO_SAMEBOY_SITE = $(call github,LIJI32,SameBoy,$(LIBRETRO_SAMEBOY_VERSION))
LIBRETRO_SAMEBOY_LICENSE = MIT
LIBRETRO_SAMEBOY_LICENSE_FILES = LICENSE
LIBRETRO_SAMEBOY_SUBDIR = libretro
LIBRETRO_SAMEBOY_MAKE_OPTS = BOOTROMS_DIR="$(@D)/BootROMs/prebuilt"
# The Makefile links into the folder above its own.
LIBRETRO_SAMEBOY_SO = ../sameboy_libretro.so

$(eval $(libretro-core-package))
