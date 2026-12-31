################################################################################
#
# hakux
#
################################################################################

# hakuX's Linux build from Kristopher's fork (CU-HAKUX-LINUX-1): the release tarball the fork attaches to a
# tagged version, pinned by SHA-256, as Joey64's (package joey64, CU-JOEY64-LINUX-1). Nothing is compiled
# here: Buildroot has no offline Gradle path, and the tarball is the fork's checked release. It is built for
# this image: aarch64, armv8-a, against a glibc no newer than the image's; the install's ELF check below
# refuses one that needs a newer GLIBC_ version or a library the image lacks.
HAKUX_VERSION = 1.3.0-3
HAKUX_SOURCE = hakux-$(HAKUX_VERSION)-linux-aarch64.tar.gz
HAKUX_SITE = https://github.com/KristopherTadlock/hakuX/releases/download/linux-v$(HAKUX_VERSION)
# legal-info keeps the fork's source at the tagged commit, which SOURCE.txt names, and
# OpenJDK's for the trimmed runtime in runtime/ (GPL-2.0 with the Classpath exception): Adoptium's own source
# archive of the very Temurin build SOURCE.txt names, the one Joey64's runtime is made from too. The version
# moves with the pin. The fork's source is downloaded with the rest, not only for legal-info, because hakuX's
# icon is in it and not in the release tarball (HAKUX_INSTALL_APP_ICON).
# Not yet the whole source offer: the parts the fork's release job fetches and links in (its submodule FEX, and
# tools/native/fetch-deps.sh's SDL3, volk, glslang, SPIRV-Reflect, VulkanMemoryAllocator, libslirp, stb and
# nv2a_vsh_cpu) are in neither archive. An image with hakuX is not to be published before they are (TODO.md,
# hakuX on Linux, 0c).
HAKUX_JDK_VERSION = 21.0.13.1
HAKUX_JDK_BUILD = 2
HAKUX_EXTRA_DOWNLOADS = \
	https://github.com/adoptium/temurin21-binaries/releases/download/jdk-$(HAKUX_JDK_VERSION)%2B$(HAKUX_JDK_BUILD)/OpenJDK21U-jdk-sources_$(HAKUX_JDK_VERSION)_$(HAKUX_JDK_BUILD).tar.gz \
	$(HAKUX_ACTUAL_SOURCE_SITE)/$(HAKUX_ACTUAL_SOURCE_TARBALL)
HAKUX_ACTUAL_SOURCE_TARBALL = hakux-$(HAKUX_VERSION)-source.tar.gz
HAKUX_ACTUAL_SOURCE_SITE = $(call github,KristopherTadlock,hakuX,linux-v$(HAKUX_VERSION))
HAKUX_LICENSE = GPL-3.0+ (hakuX), GPL-2.0 with Classpath-exception-2.0 (JRE), \
	Apache-2.0 (Compose, Kotlin, Skiko), OFL-1.1 (font), BSD-3-Clause (Skia), Zlib (SDL3), \
	BSD-3-Clause (libslirp), GPL-2.0, LGPL-2.1+, MIT, BSD-2-Clause and others (the game program parts)
HAKUX_LICENSE_FILES = \
	share/hakux/licenses/hakux.txt \
	share/hakux/licenses/gpl-3.0.txt \
	share/hakux/licenses/linux-app.txt \
	share/hakux/licenses/gpl-2.0-classpath.txt \
	share/hakux/licenses/apache-2.0.txt \
	share/hakux/licenses/adpcm-xq.txt \
	share/hakux/licenses/adrenotools.txt \
	share/hakux/licenses/cephes.txt \
	share/hakux/licenses/fex.txt \
	share/hakux/licenses/fmt.txt \
	share/hakux/licenses/glslang.txt \
	share/hakux/licenses/gpl-2.0.txt \
	share/hakux/licenses/lgpl-2.1.txt \
	share/hakux/licenses/libslirp.txt \
	share/hakux/licenses/nv2a_vsh_cpu.txt \
	share/hakux/licenses/range-v3.txt \
	share/hakux/licenses/roboto.txt \
	share/hakux/licenses/rpmalloc.txt \
	share/hakux/licenses/sdl3.txt \
	share/hakux/licenses/skia.txt \
	share/hakux/licenses/snapdragon-gsr.txt \
	share/hakux/licenses/softfloat-3e.txt \
	share/hakux/licenses/spirv-reflect.txt \
	share/hakux/licenses/stb.txt \
	share/hakux/licenses/unordered_dense.txt \
	share/hakux/licenses/volk.txt \
	share/hakux/licenses/vulkanmemoryallocator.txt \
	share/hakux/licenses/xxhash.txt \
	share/hakux/SOURCE.txt
HAKUX_STRIP_COMPONENTS = 1
# libslirp is linked into lib/hakux-game, and the 1.3.0-3 tarball has no licence text for it. libslirp.txt is
# libslirp's own COPYRIGHT, the file Buildroot's package slirp (4.9.1) pins by the same hash. It goes once the
# fork's release brings its own.
define HAKUX_ADD_LIBSLIRP_LICENSE
	$(INSTALL) -D -m 0644 $(HAKUX_PKGDIR)/libslirp.txt $(@D)/share/hakux/licenses/libslirp.txt
endef
HAKUX_POST_EXTRACT_HOOKS += HAKUX_ADD_LIBSLIRP_LICENSE

# Run-time libraries the tarball takes from the image: SDL2 (Thimsy's, the plane hook linked in) for the
# app's window; the game program has its own SDL3 for pads and sound. The Vulkan driver is the GPU pack's.
HAKUX_DEPENDENCIES = host-python3 alsa-lib libdrm mesa3d thimsy-sdl2 vulkan-loader zlib

# /usr/lib/hakux/                     the tarball as it is (bin/hakux, lib/hakux-game, runtime/, share/hakux/),
#                                     without what Buildroot and the lines below keep in its build directory
# /usr/bin/hakux                      a link to its supervisor
# /usr/share/thimsy/hakux/hakux-run   the definition's argv[0]
# hakuX writes nothing under /usr/lib/hakux, and has no update check on Linux.
# A release with lib/classes brings Java's class archives. They are good for this folder and for jars of the
# release's own size and time: tools/program_pack.py gives hakuX's file that time and checks both (CU-HAKUX-LINUX-9).
define HAKUX_INSTALL_TARGET_CMDS
	test -x $(@D)/bin/hakux && test -x $(@D)/lib/hakux-game || { \
		echo "hakux: no bin/hakux or lib/hakux-game in $(HAKUX_SOURCE)"; exit 1; }
	rm -rf $(TARGET_DIR)/usr/lib/hakux
	mkdir -p $(TARGET_DIR)/usr/lib/hakux $(TARGET_DIR)/usr/bin
	cp -a $(@D)/. $(TARGET_DIR)/usr/lib/hakux/
	rm -rf $(addprefix $(TARGET_DIR)/usr/lib/hakux/,.stamp_* .files-list* .applied_patches_list thimsy-icon.png)
	ln -sfn ../lib/hakux/bin/hakux $(TARGET_DIR)/usr/bin/hakux
	$(INSTALL) -D -m 0755 $(HAKUX_PKGDIR)/hakux-run $(TARGET_DIR)/usr/share/thimsy/hakux/hakux-run
	$(HOST_DIR)/bin/python3 $(BR2_EXTERNAL_THIMSY_PATH)/tools/elf_deps.py \
		--tree $(TARGET_DIR)/usr/lib/hakux --target $(TARGET_DIR)
endef

# hakuX's own icon for Nano's Applications list (mods/emulators/hakux.json's icon; CU-APP-ICONS), from the
# fork's source at the same tag.
define HAKUX_INSTALL_APP_ICON
	$(TAR) -xzOf $(HAKUX_DL_DIR)/$(HAKUX_ACTUAL_SOURCE_TARBALL) \
		hakuX-linux-v$(HAKUX_VERSION)/android/app/src/main/ic_launcher-playstore.png > $(@D)/thimsy-icon.png
	$(HOST_DIR)/bin/python3 -B -I $(BR2_EXTERNAL_THIMSY_PATH)/tools/app_icon.py \
		$(@D)/thimsy-icon.png \
		$(TARGET_DIR)/usr/share/thimsy/app-icons/hakux.png
endef
HAKUX_POST_INSTALL_TARGET_HOOKS += HAKUX_INSTALL_APP_ICON

$(eval $(generic-package))
