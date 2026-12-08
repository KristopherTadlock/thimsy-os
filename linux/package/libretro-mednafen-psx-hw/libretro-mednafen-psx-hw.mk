################################################################################
#
# libretro-mednafen-psx-hw
#
################################################################################

# The mednafen_psx_hw core (CU-CORES, Q-20), built by package/libretro/libretro.mk:
# Beetle PSX HW, Android's PlayStation default. HAVE_HW=1 names it
# mednafen_psx_hw (Android's picks name that core) and turns on both hardware
# renderers; this RetroArch has no Vulkan (decision D11), so HAVE_VULKAN=0 on
# the command line, which beats the Makefile's own assignment, and GLES=1
# GLES3=1 build its GL renderer for OpenGL ES 3 (beetle-psx's Makefile, read
# 2026-12-08). On Panfrost it runs its software renderer: the definition
# (mods/emulators/mednafen-psx-hw.json) carries beetle_psx_hw_renderer =
# software for the Panfrost families, which PROVISION writes ifUnset. Hidden
# on the weakest families (OA-22). Lightrec, its dynarec, is on by default.

# The commit of mods/retroarch-cores.src.lock (decision I10): pending until
# scripts/core_sources.py has read the Android build's core from the build
# cache. tools/lint_packages.py reports it as pending until then, and checks
# it against the lock afterwards (--sync-cores writes it).
LIBRETRO_MEDNAFEN_PSX_HW_VERSION = TODO
LIBRETRO_MEDNAFEN_PSX_HW_SITE = $(call github,libretro,beetle-psx-libretro,$(LIBRETRO_MEDNAFEN_PSX_HW_VERSION))
LIBRETRO_MEDNAFEN_PSX_HW_LICENSE = GPL-2.0
LIBRETRO_MEDNAFEN_PSX_HW_LICENSE_FILES = COPYING
LIBRETRO_MEDNAFEN_PSX_HW_DEPENDENCIES = libegl libgles zlib
LIBRETRO_MEDNAFEN_PSX_HW_MAKE_OPTS = HAVE_HW=1 HAVE_VULKAN=0 HAVE_OPENGL=1 GLES=1 GLES3=1

$(eval $(libretro-core-package))
