# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# FIRST-BOOT's platform tests (CU-FIRST-BOOT), included by ../platform.mk: the EGL wraps
# (display/EglWraps.cpp) with Nano's own config choices, and the GBM back end's scanout targets
# (display/DrmBuffersGbm.cpp). They need the EGL, GLES and GBM headers (libegl-dev, libgles-dev,
# libgbm-dev), and no library of them: the tests stand in for EGL, GLES, GBM and the card.
# eglwraps_test also loads Mesa's libEGL.so.1 at run time, where there is one.
PLAT_TESTS += eglwraps_test drmbuffers_test
PLAT_SRCS_eglwraps_test := display/EglWraps.cpp
PLAT_SRCS_drmbuffers_test := display/DrmBuffersGbm.cpp
PLAT_LDLIBS_eglwraps_test := -Wl,--wrap=ioctl,--wrap=readlinkat -ldl
PLAT_LDLIBS_drmbuffers_test := -Wl,--wrap=ioctl
$(PLAT_O)/test/drmbuffers_test: PLAT_CPPFLAGS += -I$(PLAT_NANO_DIR)/compat/stubs/include

# getEglConfig and nanoContextConfig as Nano has them, cut out of files that link all of Nano, in an
# object of their own so that their EGL calls go through the wraps.
$(PLAT_O)/test/eglwraps_test: $(PLAT_O)/gen/nano_egl_configs.o
$(PLAT_O)/gen/nano_egl_configs.cpp: $(PLAT_NANO_DIR)/NanoMenuDrm.cpp $(PLAT_NANO_DIR)/NanoMenuRender.cpp
	@mkdir -p $(@D)
	{ echo '#include <EGL/egl.h>'; echo 'namespace android {'; \
	  sed -n '/^EGLConfig getEglConfig(/,/^}/p' $(PLAT_NANO_DIR)/NanoMenuDrm.cpp; \
	  sed -n '/^static EGLConfig nanoContextConfig(/,/^}/p' $(PLAT_NANO_DIR)/NanoMenuRender.cpp | sed '1s/^static //'; \
	  echo '}'; } > $@
$(PLAT_O)/gen/nano_egl_configs.o: $(PLAT_O)/gen/nano_egl_configs.cpp | compat-guard
	$(COMPAT_CC_RUN) $(CXX) $(COMPAT_STD) $(COMPAT_WARN) $(COMPAT_ASAN_FLAGS) $(PLAT_CPPFLAGS) -c $< -o $@
