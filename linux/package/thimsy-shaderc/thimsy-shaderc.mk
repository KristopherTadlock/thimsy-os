################################################################################
#
# thimsy-shaderc
#
################################################################################

# thimsy-shaderc (docs/linux/slang-global-shaders.md 4.1, SL1): a RetroArch
# preset to a cached global-shader bundle, installed as /usr/bin/thimsy-shaderc.
# Its source is shared with Android (nano/shaderc/, Apache-2.0 OR MIT) and uses
# nano/shade/ShadeBundle.h and GlobalShaderModel.h and nano/stb_image.h. As
# thimsy-padd takes Nano's shared headers, those files come from the nano
# tarball linux/build.sh writes (the git archive thimsy-nano builds from), so
# nothing untracked reaches the image; the local site is this folder, and the
# version is the commit, so each commit builds again.
#
# Nano's launch policy (nano/shade/ShadeCompile.h) asks thimsy-session for each
# compile, and the session's ShaderCompile module runs it under the limits
# (SHADER-CUSTOM, docs/linux/DECISIONS.md CU-W40-D6-1 to 3).
THIMSY_SHADERC_VERSION = $(or $(THIMSY_GIT_SHA),dev)
THIMSY_SHADERC_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/package/thimsy-shaderc
THIMSY_SHADERC_SITE_METHOD = local
THIMSY_SHADERC_LICENSE = Apache-2.0 or MIT; Public Domain or MIT (stb_image.h)
THIMSY_SHADERC_LICENSE_FILES = nano/LICENSE nano/shaderc/LICENSE.MIT nano/stb_image.h
THIMSY_SHADERC_DEPENDENCIES = glslang spirv-cross
THIMSY_SHADERC_SUBDIR = nano/shaderc
THIMSY_SHADERC_CONF_OPTS = \
	-DTHIMSY_SHADERC_BUILD_TOOL=ON \
	-DTHIMSY_SHADERC_BUILD_TESTS=OFF \
	-DTHIMSY_GLSLANG_VERSION=$(GLSLANG_VERSION) \
	-DTHIMSY_SPIRV_CROSS_VERSION=$(SPIRV_CROSS_VERSION)

# The shared sources, from the nano tarball, into $(@D)/nano.
THIMSY_SHADERC_NANO_FILES = shaderc shade stb_image.h LICENSE
define THIMSY_SHADERC_NANO_UNPACK
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "thimsy-shaderc: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the nano source tarball"; exit 1; }
	rm -rf $(@D)/nano
	mkdir -p $(@D)/nano
	$(TAR) -xzf $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/nano-$(THIMSY_GIT_SHA).tar.gz \
		-C $(@D)/nano --strip-components=1 \
		$(addprefix nano-$(THIMSY_GIT_SHA)/,$(THIMSY_SHADERC_NANO_FILES))
endef
THIMSY_SHADERC_POST_RSYNC_HOOKS += THIMSY_SHADERC_NANO_UNPACK

# The feature marker Nano's Linux capabilities read (nano/platform/linux/
# Capabilities.h: /usr/share/thimsy/features/<name>): Cap::CustomShaders, with
# the shader runner, offers the Custom shader types and their rows (W40-D6c).
define THIMSY_SHADERC_INSTALL_MARKER
	$(INSTALL) -d -m 0755 $(TARGET_DIR)/usr/share/thimsy/features
	touch $(TARGET_DIR)/usr/share/thimsy/features/custom-shaders
endef
THIMSY_SHADERC_POST_INSTALL_TARGET_HOOKS += THIMSY_SHADERC_INSTALL_MARKER

$(eval $(cmake-package))
