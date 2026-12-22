################################################################################
#
# libretro-bsnes
#
################################################################################

# The bsnes core (CU-CORES, Q-20), built by package/libretro/libretro.mk: the
# cycle-accurate SNES core Android ships beside snes9x. Its make files are
# bsnes's own (nall): bsnes/GNUmakefile with target=libretro binary=library,
# out/ for the library. nall reads platform as an OS name, so linux, not unix,
# and takes its compiler from a variable of its own, without which it is the
# build machine's g++. openmp=false as in Android's core, whose Android.mk has
# no OpenMP; gpl/patches/libretro-bsnes takes the library off the link. Hidden
# on the weakest families by mods/emulators/bsnes.json (OA-22). The source is
# libretro/bsnes-libretro, the fork libretro-super's Android recipe builds
# Android's core from, not libretro/bsnes (BUILD-3).

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_BSNES_VERSION = f9344df74b3a6de49996cd4841038443ef595502
LIBRETRO_BSNES_SITE = $(call github,libretro,bsnes-libretro,$(LIBRETRO_BSNES_VERSION))
LIBRETRO_BSNES_LICENSE = GPL-3.0
LIBRETRO_BSNES_LICENSE_FILES = LICENSE.txt
LIBRETRO_BSNES_SUBDIR = bsnes
LIBRETRO_BSNES_MAKEFILE = GNUmakefile
LIBRETRO_BSNES_PLATFORM = linux
LIBRETRO_BSNES_MAKE_OPTS = \
	target=libretro \
	binary=library \
	local=false \
	openmp=false \
	compiler="$(TARGET_CXX)"
LIBRETRO_BSNES_SO = out/bsnes_libretro.so

$(eval $(libretro-core-package))
