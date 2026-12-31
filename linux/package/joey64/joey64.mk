################################################################################
#
# joey64
#
################################################################################

# Joey64's Linux build from Kristopher's fork (CU-JOEY64-LINUX-1): the release tarball the fork attaches to
# every tagged version (its item 14 section 11, decided "from the start"), pinned by SHA-256 as Android pins
# the APK (OWNER_DECISIONS_45 joey64-3; the design's open question 3). Nothing is compiled here: Buildroot has
# no offline Gradle path, and the tarball's contents are the fork's checked release (checkLinuxBundledFiles).
# The tarball is built for this image: aarch64, armv8-a (every tier's baseline, the RK3566's thimsy_v8_0
# included), against a glibc no newer than the image's (the fork's REQUIREMENTS); the install's ELF check
# below refuses one that needs a newer GLIBC_ version or a library the image lacks.
# Version: the fork's Linux release tag without its v: main's versionName (0.2.18) and the Linux release's own
# number (-linux4), v0.2.18-linux4 on e0178b4eb70c274923bfdf82fe8e8746a276c45c. joey64.hash pins the release's
# files; the pin moves with the fork's releases.
JOEY64_VERSION = 0.2.18-linux4
JOEY64_SOURCE = joey64-$(JOEY64_VERSION)-linux-aarch64.tar.gz
JOEY64_SITE = https://github.com/KristopherTadlock/Joey64/releases/download/v$(JOEY64_VERSION)
# legal-info keeps the corresponding source: the fork at the tagged commit (the tarball's SOURCE.txt names
# it), the core's source archive, which the release attaches beside the tarball, and OpenJDK's, for the
# trimmed runtime in jre/ (GPL-2.0 with the Classpath exception): Adoptium's own source archive of the very
# Temurin build the fork's jlink trims (gradle/libs.versions.toml's temurin-aarch64 at the tag, which
# SOURCE.txt names; the fork's release attaches no JDK source). An extra download comes from JOEY64_SITE
# unless it is a whole URL, and legal-info saves each beside the actual source (pkg-generic.mk). Both move
# with the pin. The fork's own source is named there too: it is downloaded with the rest, not only for
# legal-info, because Joey64's icon is in it and not in the release tarball (JOEY64_INSTALL_APP_ICON).
JOEY64_CORE_VERSION = 34020b5bdd3d10b38b9e09dcd436cf66ea8c92b3
JOEY64_JDK_VERSION = 21.0.13.1
JOEY64_JDK_BUILD = 2
JOEY64_EXTRA_DOWNLOADS = \
	joey64-core-$(JOEY64_CORE_VERSION)-source.tar.gz \
	https://github.com/adoptium/temurin21-binaries/releases/download/jdk-$(JOEY64_JDK_VERSION)%2B$(JOEY64_JDK_BUILD)/OpenJDK21U-jdk-sources_$(JOEY64_JDK_VERSION)_$(JOEY64_JDK_BUILD).tar.gz \
	$(JOEY64_ACTUAL_SOURCE_SITE)/$(JOEY64_ACTUAL_SOURCE_TARBALL)
JOEY64_ACTUAL_SOURCE_TARBALL = joey64-$(JOEY64_VERSION)-source.tar.gz
JOEY64_ACTUAL_SOURCE_SITE = $(call github,KristopherTadlock,Joey64,v$(JOEY64_VERSION))
JOEY64_LICENSE = GPL-3.0+ (Joey64), GPL-3.0 (the RMG voice word list), GPL-2.0+ (mupen64plus core, RSP HLE), \
	GPL-2.0 (GLideN64), GPL-2.0+ (Glide64), GPL-2.0 with Classpath-exception-2.0 (JRE), \
	LGPL-3.0+ (GNU lightning), MIT or LGPL-3.0 (parallel-RSP), MPL-2.0 (librashader), \
	Apache-2.0 (Compose, Kotlin, AndroidX, Skiko, vosk, sqlite-jdbc, Okio, Commons Compress), \
	BSD-3-Clause (Skia, protobuf, zstd, miniupnpc, libnatpmp), BSD-2-Clause (LZ4, xxHash), \
	0BSD (XZ for Java), ISC (the ares save-type list), OFL-1.1 (Rubik, Noto Sans CJK), \
	CC-BY-SA-4.0 (the libretro-database names), CC0-1.0 (cxd4 RSP), Libpng, \
	MIT (parallel-RDP, rcheevos, SLF4J, Tabler icons and others), Zlib, Public Domain (LZMA SDK, org.json)
# Every text the tarball ships (test_packages.py holds this list and joey64.hash to the same files).
JOEY64_LICENSE_FILES = \
	share/joey64/licenses/joey64.txt \
	share/joey64/licenses/androidx.txt \
	share/joey64/licenses/apache-2.0.txt \
	share/joey64/licenses/apache-commons.txt \
	share/joey64/licenses/ares.txt \
	share/joey64/licenses/compose-multiplatform.txt \
	share/joey64/licenses/cxd4.txt \
	share/joey64/licenses/glide64.txt \
	share/joey64/licenses/gliden64.txt \
	share/joey64/licenses/gpl-2.0.txt \
	share/joey64/licenses/gpl-3.0.txt \
	share/joey64/licenses/lgpl-3.0.txt \
	share/joey64/licenses/libnatpmp.txt \
	share/joey64/licenses/libpng.txt \
	share/joey64/licenses/librashader.txt \
	share/joey64/licenses/libretro-common.txt \
	share/joey64/licenses/libretro-database.txt \
	share/joey64/licenses/lightning.txt \
	share/joey64/licenses/lz4.txt \
	share/joey64/licenses/lzma-sdk.txt \
	share/joey64/licenses/miniupnpc.txt \
	share/joey64/licenses/mpl-2.0.txt \
	share/joey64/licenses/mupen64plus.txt \
	share/joey64/licenses/noto-cjk.txt \
	share/joey64/licenses/okio.txt \
	share/joey64/licenses/openjdk.txt \
	share/joey64/licenses/org-json.txt \
	share/joey64/licenses/parallel-rdp.txt \
	share/joey64/licenses/parallel-rsp.txt \
	share/joey64/licenses/protobuf.txt \
	share/joey64/licenses/rcheevos.txt \
	share/joey64/licenses/retroarch-autoconfig.txt \
	share/joey64/licenses/rmg.txt \
	share/joey64/licenses/rsp-hle.txt \
	share/joey64/licenses/rubik-ofl.txt \
	share/joey64/licenses/sdl-gamecontrollerdb.txt \
	share/joey64/licenses/sdl2.txt \
	share/joey64/licenses/skiko.txt \
	share/joey64/licenses/slf4j.txt \
	share/joey64/licenses/sqlite-jdbc.txt \
	share/joey64/licenses/tabler-icons.txt \
	share/joey64/licenses/vosk.txt \
	share/joey64/licenses/xxhash.txt \
	share/joey64/licenses/xz-java.txt \
	share/joey64/licenses/zlib.txt \
	share/joey64/licenses/zstd.txt \
	share/joey64/SOURCE.txt
JOEY64_STRIP_COMPONENTS = 1
# Run-time libraries the tarball takes from the image (its REQUIREMENTS): SDL2 (Thimsy's, the plane hook
# linked in, 2.26 or newer), EGL, GLES 3.0 and GBM (Mesa), ALSA and udev through SDL, zlib, and libstdc++ and
# libatomic from the toolchain (libvosk; Config.in). The Vulkan loader is optional: Joey64's
# probe turns parallel-RDP off without it (T3 adds it to the Panfrost tier, CU-JOEY64-LINUX-9).
JOEY64_DEPENDENCIES = host-python3 thimsy-sdl2 alsa-lib zlib mesa3d

# Thimsy's files: the launch wrapper, its Linux first-run seed and the seed writers Android's setup shares
# (mods/joey64/seed.sh), which linux/build.sh packs from HEAD as joey64-seed-<sha>.tar.gz.
JOEY64_SEED_TARBALL = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/joey64-seed-$(THIMSY_GIT_SHA).tar.gz

# /usr/lib/joey64/                       the tarball as it is (bin/joey64, jre/, lib/, share/joey64/), without
#                                        what Buildroot and the lines below keep in its build directory
# /usr/bin/joey64                        a link to its supervisor, bin/joey64
# /usr/share/thimsy/joey64/joey64-run    the definitions' argv[0]
# /usr/share/thimsy/joey64/first-run.sh  Linux's first-run answers (MIT), sourced by joey64-run
# /usr/share/thimsy/joey64/seed.sh       mods/joey64/seed.sh (Apache-2.0), the writers both builds use
# Joey64 writes nothing under /usr/lib/joey64 (item 14), and nothing here turns its update check off: a newer
# fork release shows its notify-only pop-up, and the image keeps this version until the pin moves.
define JOEY64_INSTALL_TARGET_CMDS
	test -x $(@D)/bin/joey64 || { echo "joey64: no bin/joey64 in $(JOEY64_SOURCE)"; exit 1; }
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "joey64: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the seed tarball"; exit 1; }
	rm -rf $(TARGET_DIR)/usr/lib/joey64
	mkdir -p $(TARGET_DIR)/usr/lib/joey64
	cp -a $(@D)/. $(TARGET_DIR)/usr/lib/joey64/
	rm -rf $(addprefix $(TARGET_DIR)/usr/lib/joey64/,.stamp_* .files-list* .applied_patches_list thimsy-seed)
	ln -sfn ../lib/joey64/bin/joey64 $(TARGET_DIR)/usr/bin/joey64
	rm -rf $(@D)/thimsy-seed
	mkdir -p $(@D)/thimsy-seed
	$(TAR) -xzf $(JOEY64_SEED_TARBALL) -C $(@D)/thimsy-seed --strip-components=1
	$(INSTALL) -D -m 0644 $(@D)/thimsy-seed/seed.sh $(TARGET_DIR)/usr/share/thimsy/joey64/seed.sh
	$(INSTALL) -D -m 0644 $(JOEY64_PKGDIR)/first-run.sh $(TARGET_DIR)/usr/share/thimsy/joey64/first-run.sh
	$(INSTALL) -D -m 0755 $(JOEY64_PKGDIR)/joey64-run $(TARGET_DIR)/usr/share/thimsy/joey64/joey64-run
	$(HOST_DIR)/bin/python3 $(BR2_EXTERNAL_THIMSY_PATH)/tools/elf_deps.py \
		--tree $(TARGET_DIR)/usr/lib/joey64 --target $(TARGET_DIR)
endef

# Joey64's own icon for Nano's Applications list (mods/emulators/joey64.json's icon; CU-APP-ICONS), from the
# fork's source at the same tag. It is unpacked in thimsy-seed, which stays out of /usr/lib/joey64.
define JOEY64_INSTALL_APP_ICON
	$(TAR) -xzOf $(JOEY64_DL_DIR)/$(JOEY64_ACTUAL_SOURCE_TARBALL) \
		Joey64-$(JOEY64_VERSION)/branding/joey64/out/joey64-icon-512.png > $(@D)/thimsy-seed/icon.png
	$(HOST_DIR)/bin/python3 -B -I $(BR2_EXTERNAL_THIMSY_PATH)/tools/app_icon.py \
		$(@D)/thimsy-seed/icon.png \
		$(TARGET_DIR)/usr/share/thimsy/app-icons/joey64.png
endef
JOEY64_POST_INSTALL_TARGET_HOOKS += JOEY64_INSTALL_APP_ICON

$(eval $(generic-package))
