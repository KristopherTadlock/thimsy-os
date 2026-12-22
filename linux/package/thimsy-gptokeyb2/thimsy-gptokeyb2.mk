################################################################################
#
# thimsy-gptokeyb2
#
################################################################################

# gptokeyb2 and its libinterpose (W40-D10, CU-W40-D10-3), built from source so
# the image ships the GPL-2.0 programs with their source instead of the copies
# in PortMaster.zip, which thimsy-portmaster removes. The tag is the newest
# before PortMaster 2026.06.23-0015; its GPTK2_VERSION is "2.00.03", the
# version the zip's copy reports (read 2026-12-12). Pinned to the
# 2026.02.28-2309 tag's commit (read 2026-12-20), not the movable tag. A git site: GitHub's archive
# URLs are not reachable from the build's network here.
THIMSY_GPTOKEYB2_VERSION = 7100d030fe10a7cd5f3053cd9922249498ab3a8d
THIMSY_GPTOKEYB2_SITE = https://github.com/PortsMaster/gptokeyb2.git
THIMSY_GPTOKEYB2_SITE_METHOD = git
THIMSY_GPTOKEYB2_LICENSE = GPL-2.0, BSD-3-Clause (inih)
THIMSY_GPTOKEYB2_LICENSE_FILES = LICENSE.txt LICENSE-inih.txt
THIMSY_GPTOKEYB2_DEPENDENCIES = thimsy-sdl2 libevdev
# Its own LIBEVDEVConfig.cmake is named outright: the CMakeLists.txt adds the
# folder to CMAKE_PREFIX_PATH, which Buildroot's toolchain file looks up under
# the staging folder only.
# libinterpose defines open and open64 both, which Buildroot's
# _FILE_OFFSET_BITS=64 makes one name (the same function on a 64-bit system).
# gptokeyb2 needs libinterpose.so and has no install rule, so it would carry the
# build folder as its run path: the installed folder instead.
THIMSY_GPTOKEYB2_CONF_OPTS = -DCMAKE_BUILD_TYPE=Release \
	-DCMAKE_C_FLAGS="$(TARGET_CFLAGS) -U_FILE_OFFSET_BITS" \
	-DCMAKE_BUILD_WITH_INSTALL_RPATH=ON \
	-DCMAKE_INSTALL_RPATH=/usr/lib/thimsy/portmaster \
	-DLIBEVDEV_DIR=$(@D)/cmake/modules

# Its CMakeLists.txt adds -Werror, and glibc's fortified write() fails it on
# two unread return values (warn_unused_result; built on 2026-12-12 with
# GCC 13). The warnings stay; they no longer stop the build.
define THIMSY_GPTOKEYB2_NO_WERROR
	$(SED) 's/ -Werror)/)/' $(@D)/CMakeLists.txt
endef
THIMSY_GPTOKEYB2_POST_PATCH_HOOKS += THIMSY_GPTOKEYB2_NO_WERROR

# Built out of the source folder, as the native build that checked this tag
# was (cmake -B): Buildroot's cmake-package builds in $(@D) itself unless told
# otherwise, and $(@D)/buildroot-build exists only then.
THIMSY_GPTOKEYB2_SUPPORTS_IN_SOURCE_BUILD = NO

# No install rule upstream. PortMaster's control.txt starts $controlfolder/
# gptokeyb2 with LD_PRELOAD=$controlfolder/libinterpose.<arch>.so, which
# thimsy-portmaster's prepare step links here. $(THIMSY_GPTOKEYB2_BUILDDIR) is
# where cmake-package built, wherever that is.
define THIMSY_GPTOKEYB2_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(THIMSY_GPTOKEYB2_BUILDDIR)/gptokeyb2 \
		$(TARGET_DIR)/usr/lib/thimsy/portmaster/gptokeyb2
	$(INSTALL) -D -m 0755 $(THIMSY_GPTOKEYB2_BUILDDIR)/lib/libinterpose.so \
		$(TARGET_DIR)/usr/lib/thimsy/portmaster/libinterpose.so
endef

$(eval $(cmake-package))
