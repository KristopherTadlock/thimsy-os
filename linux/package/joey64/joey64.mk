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
# Version: the fork's versionName (main's app/build.gradle.kts, 0.2.18 at 456d4f38) and its release tag
# v<version>. The tarball's and the source archive's hashes wait for the first download (TODO(G10),
# pin_hashes.py), as every pinned download of this tree did; the pin moves with the fork's releases.
JOEY64_VERSION = 0.2.18
JOEY64_SOURCE = joey64-$(JOEY64_VERSION)-linux-aarch64.tar.gz
JOEY64_SITE = https://github.com/KristopherTadlock/Joey64/releases/download/v$(JOEY64_VERSION)
# legal-info keeps the corresponding source: the fork at the tagged commit (the tarball's SOURCE.txt names
# it, and the core's source archive the release attaches beside it).
JOEY64_ACTUAL_SOURCE_TARBALL = joey64-$(JOEY64_VERSION)-source.tar.gz
JOEY64_ACTUAL_SOURCE_SITE = $(call github,KristopherTadlock,Joey64,v$(JOEY64_VERSION))
JOEY64_LICENSE = GPL-3.0+ (Joey64), GPL-2.0+ (mupen64plus core, GLideN64, parallel-RDP), \
	GPL-2.0 with Classpath-exception-2.0 (JRE), Apache-2.0 (Compose, Kotlin, Skiko, vosk, sqlite-jdbc), \
	MPL-2.0 (librashader), BSD-3-Clause (Skia, miniupnpc, libnatpmp), MIT, Zlib
JOEY64_LICENSE_FILES = \
	share/joey64/licenses/joey64.txt \
	share/joey64/licenses/gpl-3.0.txt \
	share/joey64/licenses/gpl-2.0.txt \
	share/joey64/licenses/mupen64plus.txt \
	share/joey64/licenses/gliden64.txt \
	share/joey64/licenses/parallel-rdp.txt \
	share/joey64/licenses/apache-2.0.txt \
	share/joey64/licenses/mpl-2.0.txt \
	share/joey64/licenses/librashader.txt \
	share/joey64/licenses/vosk.txt \
	share/joey64/licenses/miniupnpc.txt \
	share/joey64/licenses/libnatpmp.txt \
	share/joey64/licenses/zlib.txt \
	share/joey64/SOURCE.txt
JOEY64_STRIP_COMPONENTS = 1
# Run-time libraries the tarball takes from the image (its REQUIREMENTS): SDL2 (Thimsy's, the plane hook
# linked in), EGL, GLES and GBM (Mesa), ALSA through SDL, zlib. The Vulkan loader is optional: Joey64's
# probe turns parallel-RDP off without it (T3 adds it to the Panfrost tier, CU-JOEY64-LINUX-9).
JOEY64_DEPENDENCIES = host-python3 thimsy-sdl2 alsa-lib zlib mesa3d

# Thimsy's files: the launch wrapper, its Linux first-run seed and the seed writers Android's setup shares
# (mods/joey64/seed.sh), which linux/build.sh packs from HEAD as joey64-seed-<sha>.tar.gz.
JOEY64_SEED_TARBALL = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/joey64-seed-$(THIMSY_GIT_SHA).tar.gz

# /usr/lib/joey64/                       the tarball as it is (bin/joey64, jre/, lib/, share/joey64/)
# /usr/bin/joey64                        a link to its launch script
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

$(eval $(generic-package))
