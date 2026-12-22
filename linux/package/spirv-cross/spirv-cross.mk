################################################################################
#
# spirv-cross
#
################################################################################

# SPIRV-Cross for thimsy-shaderc only (docs/linux/slang-global-shaders.md 4.1):
# static, without its command-line tool, the core and GLSL back end only, in
# staging; nothing on the target. With exceptions, and without
# SPIRV_CROSS_EXCEPTIONS_TO_ASSERTIONS (upstream's default): shaderc catches
# every refusal (the ES 3.10 retry, the ES 1.00 attempt, the slang checks),
# where GammaOS's libspirv_cross_ra would abort(). The same flags as Android's
# libthimsy_spirv_cross in phase SA1.
#
# TODO(SL1): the pin, as glslang's (GammaOS's external/spirv-cross commit, read
# at the build window, else RetroArch 1.22.2's deps/). Until then the Vulkan SDK
# tag that matches glslang's.
SPIRV_CROSS_VERSION = vulkan-sdk-1.4.304.0
SPIRV_CROSS_SITE = $(call github,KhronosGroup,SPIRV-Cross,$(SPIRV_CROSS_VERSION))
SPIRV_CROSS_LICENSE = Apache-2.0
SPIRV_CROSS_LICENSE_FILES = LICENSE
SPIRV_CROSS_INSTALL_STAGING = YES
SPIRV_CROSS_INSTALL_TARGET = NO
# Its CMakeLists.txt refuses a build in the source folder, which has a Makefile.
SPIRV_CROSS_SUPPORTS_IN_SOURCE_BUILD = NO
SPIRV_CROSS_CONF_OPTS = \
	-DSPIRV_CROSS_SHARED=OFF \
	-DSPIRV_CROSS_STATIC=ON \
	-DSPIRV_CROSS_CLI=OFF \
	-DSPIRV_CROSS_ENABLE_TESTS=OFF \
	-DSPIRV_CROSS_ENABLE_GLSL=ON \
	-DSPIRV_CROSS_ENABLE_HLSL=OFF \
	-DSPIRV_CROSS_ENABLE_MSL=OFF \
	-DSPIRV_CROSS_ENABLE_CPP=OFF \
	-DSPIRV_CROSS_ENABLE_REFLECT=OFF \
	-DSPIRV_CROSS_ENABLE_C_API=OFF \
	-DSPIRV_CROSS_ENABLE_UTIL=OFF \
	-DSPIRV_CROSS_EXCEPTIONS_TO_ASSERTIONS=OFF \
	-DSPIRV_CROSS_SKIP_INSTALL=OFF

$(eval $(cmake-package))
