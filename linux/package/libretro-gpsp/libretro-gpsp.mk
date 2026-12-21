################################################################################
#
# libretro-gpsp
#
################################################################################

# The gpsp core (CU-CORES, Q-20), built by package/libretro/libretro.mk: Game
# Boy Advance with link cable and wireless adapter play over RetroArch netplay,
# as Android ships it beside mgba. platform=arm64 selects the arm64 dynarec
# (CPU_ARCH arm64, HAVE_DYNAREC, MMAP_JIT_CACHE); platform=unix checks only
# for x86 hosts and would build the interpreter (gpsp's Makefile, read
# 2026-12-08).

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_GPSP_VERSION = 5819380c2ffb0900219d700a382ee68c464ebb99
LIBRETRO_GPSP_SITE = $(call github,libretro,gpsp,$(LIBRETRO_GPSP_VERSION))
LIBRETRO_GPSP_LICENSE = GPL-2.0
LIBRETRO_GPSP_LICENSE_FILES = COPYING
LIBRETRO_GPSP_PLATFORM = arm64

$(eval $(libretro-core-package))
