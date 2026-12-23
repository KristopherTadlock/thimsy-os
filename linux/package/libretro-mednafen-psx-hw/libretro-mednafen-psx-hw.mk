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
# 2026-12-08); its unix platform still links desktop GL, so GL_LIB names
# GLESv2. On Panfrost it runs its software renderer: the definition
# (mods/emulators/mednafen-psx-hw.json) carries beetle_psx_hw_renderer =
# software for the Panfrost families, which PROVISION writes ifUnset. Hidden
# on the weakest families (OA-22). Lightrec, its dynarec, is on by default.

# The commit of mods/retroarch-cores.src.lock (decision I10): the head of the
# branch libretro's buildbot built Android's 2026-12-05 nightly of this core
# from, at the hour it was built (scripts/core_sources.py --at, BUILD-2).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_MEDNAFEN_PSX_HW_VERSION = 8c4fb5057758f47d1940a83bae7722874c4e5ced
LIBRETRO_MEDNAFEN_PSX_HW_SITE = $(call github,libretro,beetle-psx-libretro,$(LIBRETRO_MEDNAFEN_PSX_HW_VERSION))
LIBRETRO_MEDNAFEN_PSX_HW_LICENSE = GPL-2.0
LIBRETRO_MEDNAFEN_PSX_HW_LICENSE_FILES = COPYING
LIBRETRO_MEDNAFEN_PSX_HW_DEPENDENCIES = libegl libgles zlib
LIBRETRO_MEDNAFEN_PSX_HW_MAKE_OPTS = HAVE_HW=1 HAVE_VULKAN=0 HAVE_OPENGL=1 GLES=1 GLES3=1 GL_LIB=-lGLESv2

$(eval $(libretro-core-package))
