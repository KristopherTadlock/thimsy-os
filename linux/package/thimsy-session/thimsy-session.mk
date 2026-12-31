################################################################################
#
# thimsy-session
#
################################################################################

# thimsy-session (IMPLEMENTATION.md F.1): starts and supervises Nano, drives,
# hotplug, power, sleep and the deferred services. inittab respawns it as
# /usr/libexec/thimsy/session, so its CMake install puts it there (G3b).
#
# Its source is in this external tree (linux/src/thimsy-session/, MIT), which a
# public release publishes with the rest of linux/ at the tag, so a local site
# is enough here (IMPLEMENTATION.md E.3): legal-info saves no source for it.
# The version is the commit (build.sh passes THIMSY_GIT_SHA), so every commit
# gets its own build directory and the sources are synced again: Buildroot
# rsyncs a local site only once per build directory (build-integration-3).
#
# Session modules (src/modules/<Name>.cpp, linux/docs/session.md "Modules") are
# found by CMakeLists.txt's glob, so a package that adds a module edits nothing
# here. A module that needs another Buildroot package selects it from its own
# feature fragment (linux/configs/fragments/features/), not from this recipe.
THIMSY_SESSION_VERSION = $(or $(THIMSY_GIT_SHA),dev)
THIMSY_SESSION_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/thimsy-session
THIMSY_SESSION_SITE_METHOD = local
# The ShaderCompile module compiles nano/shade's ShadeCompile.h, the
# WriteBuffer module nano/NanoWriteBufferCap.h and the session nano/NanoProxyKey.h
# (below), all dual-licensed
# Apache-2.0 OR MIT (decision I5), so legal-info saves nano/LICENSE beside the
# session's own.
THIMSY_SESSION_LICENSE = MIT, Apache-2.0 or MIT (nano/shade: the shader compile contract; nano/NanoWriteBufferCap.h: the rules of the write buffer; nano/NanoProxyKey.h: the rules of the Wi-Fi proxy; nano/NanoLowMem.h: the low-memory rule; nano/NanoKeepRule.h: the list of apps kept running and what a launch means for a parked one; nano/NanoAutoState.h: when Quick Resume saves and what it records; nano/NanoSwapPlan.h: the sizes and times of compressed memory and the swap file; nano/NanoDpadAxis.h: the names and the notice of D-pad Direction; nano/NanoBrowserPad.h: the layouts and the hint of the browser controls), Apache-2.0 (nano/NanoHotkeyCombo.h, which NanoDpadAxis.h includes)
THIMSY_SESSION_LICENSE_FILES = LICENSE nano-shared/LICENSE
THIMSY_SESSION_DEPENDENCIES = libthimsy
THIMSY_SESSION_CONF_OPTS = -DTHIMSY_BUILD_TESTS=OFF -DTHIMSY_NANO_DIR=$(@D)/nano-shared

# nano/shade's compile contract (ShadeCompile.h and the headers it includes:
# GlobalShaderModel.h, GlobalShaderParams.inc, ShadeBundle.h; SHADER-CUSTOM,
# W40-D6b), header only, from the nano tarball linux/build.sh writes, as
# thimsy-padd takes Nano's rule headers, so nothing untracked reaches the image;
# the write buffer's rules (NanoWriteBufferCap.h; W40-D8f, CU-W40-D8-6) and the
# Wi-Fi proxy's (NanoProxyKey.h; W40-D15a, CU-W40-D15-1), and the low-memory
# rule Keep Running follows, its list and what a launch means for a parked app (NanoLowMem.h,
# NanoKeepRule.h; parity item 19), and Quick Resume's save and record (NanoAutoState.h;
# CU-AUTOSAVE-OFF-1). NanoSwapPlan.h has the sizes and times of compressed
# memory and the swap file, for the Swap module and thimsy-swap (CU-MEMORY).
THIMSY_SESSION_NANO_HEADERS = shade/ShadeCompile.h shade/GlobalShaderModel.h \
	shade/GlobalShaderParams.inc shade/ShadeBundle.h NanoWriteBufferCap.h NanoProxyKey.h \
	NanoLowMem.h NanoKeepRule.h NanoAutoState.h NanoSwapPlan.h \
	NanoDpadAxis.h NanoHotkeyCombo.h NanoBrowserPad.h
define THIMSY_SESSION_NANO_HEADERS_UNPACK
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "thimsy-session: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the nano tarball"; exit 1; }
	rm -rf $(@D)/nano-shared
	mkdir -p $(@D)/nano-shared
	$(TAR) -xzf $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/nano-$(THIMSY_GIT_SHA).tar.gz \
		-C $(@D)/nano-shared --strip-components=1 \
		$(addprefix nano-$(THIMSY_GIT_SHA)/,$(THIMSY_SESSION_NANO_HEADERS) LICENSE)
endef
THIMSY_SESSION_POST_RSYNC_HOOKS += THIMSY_SESSION_NANO_HEADERS_UNPACK

# USB Debugging and Wireless Debugging are SSH (parity-14): the Debug module
# ships in the session, so the usb-debugging feature marker ships with it.
# The rows still gate on the port (sys.thimsy.usb.supported) and on Wi-Fi
# existing (sys.thimsy.net.wifi).
define THIMSY_SESSION_USB_DEBUGGING_MARKER
	mkdir -p $(TARGET_DIR)/usr/share/thimsy/features
	touch $(TARGET_DIR)/usr/share/thimsy/features/usb-debugging
endef
THIMSY_SESSION_POST_INSTALL_TARGET_HOOKS += THIMSY_SESSION_USB_DEBUGGING_MARKER

# Keep Running in Background (parity item 19): Cap::KeepRunning's marker, only
# with the option, which stays off until device checks 1 and 2 pass on the ARC-D.
ifeq ($(BR2_PACKAGE_THIMSY_SESSION_KEEPRUN),y)
define THIMSY_SESSION_KEEPRUN_MARKER
	mkdir -p $(TARGET_DIR)/usr/share/thimsy/features
	touch $(TARGET_DIR)/usr/share/thimsy/features/keep-running
endef
THIMSY_SESSION_POST_INSTALL_TARGET_HOOKS += THIMSY_SESSION_KEEPRUN_MARKER
endif

$(eval $(cmake-package))
