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

# The commit of mods/retroarch-cores.src.lock (decision I10): pending until
# scripts/core_sources.py has read the Android build's core from the build
# cache. tools/lint_packages.py reports it as pending until then, and checks
# it against the lock afterwards (--sync-cores writes it).
LIBRETRO_GPSP_VERSION = TODO
LIBRETRO_GPSP_SITE = $(call github,libretro,gpsp,$(LIBRETRO_GPSP_VERSION))
LIBRETRO_GPSP_LICENSE = GPL-2.0
LIBRETRO_GPSP_LICENSE_FILES = COPYING
LIBRETRO_GPSP_PLATFORM = arm64

$(eval $(libretro-core-package))
