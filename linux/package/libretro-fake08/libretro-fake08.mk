################################################################################
#
# libretro-fake08
#
################################################################################

# The fake08 core (IMPLEMENTATION.md E.3), built by package/libretro/libretro.mk.
# Its libraries are git submodules (guess).

# The commit of mods/retroarch-cores.src.lock (decision I10). Android's fake08
# is the base image's bundled core, so no binary names a commit: it was chosen
# by hand as the head of the default branch at the hour of the 2026-12-05
# nightlies, the rule BUILD-2 uses for the other cores (the lock's
# "@bundled~at:" source; core_sources.py keeps it while the bundle stays).
# tools/lint_packages.py checks it against the lock (--sync-cores writes it).
LIBRETRO_FAKE08_VERSION = 814991a2571ad3970e386cef48f3b148aa1c27b9
LIBRETRO_FAKE08_SITE = https://github.com/jtothebell/fake-08.git
LIBRETRO_FAKE08_SITE_METHOD = git
LIBRETRO_FAKE08_GIT_SUBMODULES = YES
LIBRETRO_FAKE08_LICENSE = MIT
LIBRETRO_FAKE08_LICENSE_FILES = LICENSE.MD
LIBRETRO_FAKE08_SUBDIR = platform/libretro

$(eval $(libretro-core-package))
