################################################################################
#
# syncthing
#
################################################################################

# Syncthing for Nano's client (FEATURE-GAPS N-7; docs/linux/DECISIONS.md
# CU-SYNCTHING). Buildroot 2026.08.2 has no syncthing package of its own.
#
# TODO(SYNCTHING): the version. Android ships external/gammaos-syncthing,
# whose version is not recorded in this repository; NanoSyncthing.cpp's
# comments name 2.x ("v2.1.5" as the example the Status row shows). Pin the
# same tag as Android's at the build window so both clients talk to the same
# REST API; until then the tag named there.
SYNCTHING_VERSION = 2.1.5
SYNCTHING_SITE = $(call github,syncthing,syncthing,v$(SYNCTHING_VERSION))
SYNCTHING_LICENSE = MPL-2.0
SYNCTHING_LICENSE_FILES = LICENSE
SYNCTHING_GOMOD = github.com/syncthing/syncthing
SYNCTHING_BUILD_TARGETS = cmd/syncthing
SYNCTHING_DEPENDENCIES = host-erofs-utils
# noupgrade: the daemon never replaces itself (the pack is read-only, and
# Thimsy's updates bring a new one). cgo stays on (Buildroot's default with a
# threads toolchain), so the database is mattn/go-sqlite3, the faster one;
# the binary then needs only glibc from the root, whose old symbol versions a
# newer root keeps.
SYNCTHING_TAGS = noupgrade
SYNCTHING_LDFLAGS = \
	-X github.com/syncthing/syncthing/lib/build.Version=v$(SYNCTHING_VERSION) \
	-X github.com/syncthing/syncthing/lib/build.Stamp=$(SOURCE_DATE_EPOCH) \
	-X github.com/syncthing/syncthing/lib/build.User=thimsy \
	-X github.com/syncthing/syncthing/lib/build.Host=buildroot

# The web GUI's files are embedded from a generated Go file that the release
# tarball does not carry (lib/api/auto/doc.go's go:generate line). It runs on
# the build machine, from the vendored tree, so nothing is downloaded.
# (Guess at genassets.go's arguments from that line; checked at the first
# build.)
define SYNCTHING_GENERATE_ASSETS
	cd $(@D) && $(HOST_GO_HOST_ENV) GOFLAGS=-mod=vendor \
		$(GO_BIN) run script/genassets.go -o lib/api/auto/gui.files.go gui
endef
SYNCTHING_PRE_BUILD_HOOKS += SYNCTHING_GENERATE_ASSETS

# Not into the root: the binary and its licence go into a tree of their own,
# made into syncthing.erofs in the images directory (lz4hc in 16 KiB clusters
# and every file root's, as the root and the Bluetooth pack are made), which
# post-image.d/20-data.sh copies onto each card's data partition. The root
# gets the marker that shows Nano's Syncthing row (Cap::Syncthing; Nano's
# platform/linux/Capabilities.h: /usr/share/thimsy/features/<name>).
SYNCTHING_PACK_TREE = $(BUILD_DIR)/syncthing-pack

define SYNCTHING_INSTALL_TARGET_CMDS
	rm -rf $(SYNCTHING_PACK_TREE)
	$(INSTALL) -D -m 0755 $(@D)/bin/syncthing $(SYNCTHING_PACK_TREE)/usr/bin/syncthing
	$(INSTALL) -D -m 0644 $(@D)/LICENSE \
		$(SYNCTHING_PACK_TREE)/usr/share/licenses/syncthing/LICENSE
	mkdir -p $(BINARIES_DIR)
	rm -f $(BINARIES_DIR)/syncthing.erofs
	$(HOST_DIR)/bin/mkfs.erofs -zlz4hc -C16384 --all-root \
		$(if $(SOURCE_DATE_EPOCH),-T$(SOURCE_DATE_EPOCH)) \
		$(BINARIES_DIR)/syncthing.erofs $(SYNCTHING_PACK_TREE)
	mkdir -p $(TARGET_DIR)/usr/share/thimsy/features
	touch $(TARGET_DIR)/usr/share/thimsy/features/syncthing
endef

$(eval $(golang-package))
