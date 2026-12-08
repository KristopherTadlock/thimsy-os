################################################################################
#
# libretro-bsnes
#
################################################################################

# The bsnes core (CU-CORES, Q-20), built by package/libretro/libretro.mk: the
# cycle-accurate SNES core Android ships beside snes9x. Its make files are
# bsnes's own (nall): target=libretro binary=library in bsnes/, out/ for the
# library; nall reads platform as an OS name, so linux, not unix (guess from
# libretro-super's recipe as remembered, checked at the first build). Hidden
# on the weakest families by mods/emulators/bsnes.json (OA-22).

# The commit of mods/retroarch-cores.src.lock (decision I10): pending until
# scripts/core_sources.py has read the Android build's core from the build
# cache. tools/lint_packages.py reports it as pending until then, and checks
# it against the lock afterwards (--sync-cores writes it).
LIBRETRO_BSNES_VERSION = TODO
LIBRETRO_BSNES_SITE = $(call github,libretro,bsnes,$(LIBRETRO_BSNES_VERSION))
LIBRETRO_BSNES_LICENSE = GPL-3.0
LIBRETRO_BSNES_LICENSE_FILES = LICENSE.txt
LIBRETRO_BSNES_SUBDIR = bsnes
LIBRETRO_BSNES_PLATFORM = linux
LIBRETRO_BSNES_MAKE_OPTS = target=libretro binary=library local=false
LIBRETRO_BSNES_SO = out/bsnes_libretro.so

$(eval $(libretro-core-package))
