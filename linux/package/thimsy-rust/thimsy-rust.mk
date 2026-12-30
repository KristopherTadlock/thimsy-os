################################################################################
#
# thimsy-rust
#
################################################################################

# Thimsy's Rust for this image, from the git archive of the repository's rust/ at
# HEAD that linux/build.sh writes to $(THIMSY_SRC_DIR) as rust-<sha>.tar.gz, with
# its hash file: the small programs, and the libraries that the programs in C++
# link. A program has one Rust library, so Nano's has libthimsy's code too, and
# nothing links both. Android's build makes its own with rust/nano-ffi.sh.
THIMSY_RUST_VERSION = $(THIMSY_GIT_SHA)
THIMSY_RUST_SITE = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)
THIMSY_RUST_SITE_METHOD = file
THIMSY_RUST_SOURCE = rust-$(THIMSY_RUST_VERSION).tar.gz
# Rust's standard library is in the archive too.
THIMSY_RUST_LICENSE = MIT (the programs and libthimsy_ffi), Apache-2.0 (libnano_ffi, thimsy-sharefs, and what thimsy-start draws with), Apache-2.0 or MIT (nano-rules, in thimsy-session and thimsy-swap; the Rust standard library), LGPL-2.1+ (the DVB subtitle decoder in libnano_ffi)
THIMSY_RUST_LICENSE_FILES = LICENSE crates/thimsy-base/LICENSE crates/nano-core/src/dvb_sub.rs
THIMSY_RUST_DEPENDENCIES = host-rustc host-pkgconf openssl zlib
THIMSY_RUST_INSTALL_STAGING = YES
THIMSY_RUST_INSTALL_IMAGES = YES
# Cargo's packages, and the programs among what they make, each for /usr/bin.
THIMSY_RUST_PACKAGES = nano-ffi-linux thimsy-charge thimsy-ffi thimsy-init thimsy-net \
	thimsy-session thimsy-stage thimsy-swap thimsy-tools thimsy-update
THIMSY_RUST_PROGRAMS = thimsy-prop thimsy-readfile thimsy-readahead thimsy-stage \
	thimsy-charge
# The programs that the session or an init script starts, in /usr/libexec/thimsy,
# and those of them with a link in /usr/bin, for a person at a shell.
THIMSY_RUST_HELPERS = first-boot ssh-gate thimsy-net thimsy-update
THIMSY_RUST_HELPER_LINKS = thimsy-update
# Those whose name in /usr/libexec/thimsy leaves out the "thimsy-": inittab
# respawns the session as /usr/libexec/thimsy/session (G3b), D15swap, rcK and the
# session know thimsy-swap as swap, and D61ports thimsy-program as program.
THIMSY_RUST_SHORT_HELPERS = thimsy-session thimsy-program thimsy-swap
# What thimsy-net is by name, each a link to it in /usr/share/thimsy/net.
THIMSY_RUST_NET_LINKS = wpa-action wired-action udhcpc.script
# Root's own, in /usr/sbin.
THIMSY_RUST_ROOT_PROGRAMS = thimsy-ssh-passwd
# thimsy-start is not in the root: it is /init of the start system that each
# card's boot image carries (linux/docs/update.md), so it goes to images/start/,
# where the hardware packs' 25-boot-img.sh takes it (its texts, *.pack, come from
# thimsy-nano.mk). There is no C library beside it, so it is static, as
# rust/build.sh makes it too.
THIMSY_RUST_STATIC = thimsy-start
# The features whose program is here, as Nano's Linux capabilities ask for them
# (nano/platform/linux/Capabilities.h: /usr/share/thimsy/features/<name>):
# ota-update shows the System Update row. USB Debugging and Wireless Debugging are
# SSH (parity-14), the session's Debug module; their rows still wait for the port
# (sys.thimsy.usb.supported) and for Wi-Fi (sys.thimsy.net.wifi).
THIMSY_RUST_FEATURES = stage ota-update usb-debugging
# Keep Running in Background (parity item 19): Cap::KeepRunning's marker, only with
# the option, which stays off until device checks 1 and 2 pass on the ARC-D.
ifeq ($(BR2_PACKAGE_THIMSY_RUST_KEEPRUN),y)
THIMSY_RUST_FEATURES += keep-running
endif
# The packages that declare a C library's or the kernel's calls themselves
# (THIMSY_RUST_CHECK_ABI).
THIMSY_RUST_C_USERS = nano-sys thimsy-session thimsy-swap

# WebDAV and FTP network shares (linux/src/thimsy-sharefs/README.md): Nano offers
# them where the marker is, and the family's network-shares one with it.
ifeq ($(BR2_PACKAGE_THIMSY_RUST_SHAREFS),y)
THIMSY_RUST_DEPENDENCIES += libcurl libfuse3
THIMSY_RUST_PACKAGES += thimsy-sharefs
THIMSY_RUST_HELPERS += thimsy-sharefs
THIMSY_RUST_FEATURES += network-shares-fuse
THIMSY_RUST_C_USERS += thimsy-sharefs

# Buildroot's libfuse3 installs fusermount3 setuid root (LIBFUSE3_PERMISSIONS).
# Nothing here needs it: the session mounts as root and hands the client an opened
# /dev/fuse. This line comes after libfuse3's in the permissions table (external
# packages are read after Buildroot's own), so makedevs leaves it 0755, and no
# setuid program is added to the image. TODO(WEBDAV, Phase 0): check the built
# image with "find / -perm -4000" (linux/docs/session.md, "Network shares").
define THIMSY_RUST_PERMISSIONS
	/usr/bin/fusermount3 f 0755 0 0 - - - - -
endef
endif

# The Bluetooth pairing agent (linux/src/thimsy-btagent/README.md), which
# D35bluetooth starts after bluetoothd. Selected by configs/fragments/
# bluetooth.fragment, the Bluetooth pack's fragment (OA-15): it needs libdbus,
# which only the pack has, so post-build.d/40-bt-pack.sh (tools/bt_pack.py,
# EXTRA) moves it into bluetooth.erofs with BlueZ.
ifeq ($(BR2_PACKAGE_THIMSY_RUST_BTAGENT),y)
THIMSY_RUST_DEPENDENCIES += dbus
THIMSY_RUST_PACKAGES += thimsy-btagent
THIMSY_RUST_PROGRAMS += thimsy-btagent
THIMSY_RUST_C_USERS += thimsy-btagent
endif

define THIMSY_RUST_CHECK_SOURCE
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "thimsy-rust: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the source tarball"; exit 1; }
endef
THIMSY_RUST_PRE_DOWNLOAD_HOOKS += THIMSY_RUST_CHECK_SOURCE

# Both images get one compiler version: Buildroot's here, rust/toolchain.sh's for
# Android and the tests. An update of Buildroot that moves one stops here.
define THIMSY_RUST_CHECK_COMPILER
	@want="rustc $$(sed -n 's/^VERSION=//p' $(@D)/toolchain.sh)"; \
	have="$$($(HOST_DIR)/bin/rustc --version)"; \
	case "$$have" in "$$want "*) ;; *) \
		echo "thimsy-rust: Buildroot has $$have, but rust/toolchain.sh $$want: one version for both images"; \
		exit 1 ;; esac
endef
THIMSY_RUST_PRE_BUILD_HOOKS += THIMSY_RUST_CHECK_COMPILER

# What the programs declare of the image's C libraries and of the kernel, against
# the headers that the image has: another version of a library, or 64-bit Arm, may
# differ from the PC's, which tests/run.sh rust reads.
define THIMSY_RUST_CHECK_ABI
	$(TARGET_MAKE_ENV) CC="$(TARGET_CC)" PKG_CONFIG="$(PKG_CONFIG_HOST_BINARY)" \
		bash $(@D)/abi.sh $(THIMSY_RUST_C_USERS)
endef
THIMSY_RUST_PRE_BUILD_HOOKS += THIMSY_RUST_CHECK_ABI

# generic-package, not cargo-package: that one downloads crates into its own
# archive, whose hash build.sh could not write, and rust/ has no outside crates
# (tests/unit/test_rust.py). PKG_CARGO_ENV sets the target and the optimisation
# from the .config; it also turns overflow checks off, which rust/Cargo.toml
# wants on, so they are set again after it. --release always, for its panic
# setting: a panic must not unwind into C++. Only the session is built with a
# profile of its own (rust/Cargo.toml), which is release's, these settings too,
# with panics that unwind: a module's must not end it. Its package makes
# thimsy-program too.
THIMSY_RUST_SESSION = thimsy-session
THIMSY_RUST_SESSION_PROGRAMS = thimsy-session thimsy-program
THIMSY_RUST_CARGO = cd $(@D) && \
	$(TARGET_MAKE_ENV) \
		$(TARGET_CONFIGURE_OPTS) \
		$(PKG_CARGO_ENV) \
		CARGO_PROFILE_RELEASE_OVERFLOW_CHECKS=true \
		CARGO_PROFILE_RELEASE_CODEGEN_UNITS=1 \
		CARGO_TARGET_DIR=$(@D)/target \
		RUSTFLAGS="--remap-path-prefix=$(@D)=/rust" \
		cargo

define THIMSY_RUST_BUILD_CMDS
	$(THIMSY_RUST_CARGO) build --offline --locked --release \
		$(addprefix --package ,$(filter-out $(THIMSY_RUST_SESSION),$(THIMSY_RUST_PACKAGES)))
	$(if $(filter $(THIMSY_RUST_SESSION),$(THIMSY_RUST_PACKAGES)), \
		$(THIMSY_RUST_CARGO) build --offline --locked --profile session --package $(THIMSY_RUST_SESSION))
	$(THIMSY_RUST_CARGO) rustc --offline --locked --release --package $(THIMSY_RUST_STATIC) -- \
		-C target-feature=+crt-static -C relocation-model=static
	$(THIMSY_RUST_BUILD_HOST)
endef

# Nano's own library once more, for the build machine: thimsy-nano draws the boot
# screen's picture there with Nano's code (nano/bootscreen/pack.mk).
THIMSY_RUST_BUILD_HOST = cd $(@D) && \
	$(HOST_MAKE_ENV) $(HOST_CONFIGURE_OPTS) $(HOST_PKG_CARGO_ENV) \
		CARGO_TARGET_DIR=$(@D)/target-host \
		cargo build --offline --locked --release --package nano-ffi --target $(RUSTC_HOST_NAME)

# Where the program $(p) of the loops below, or a library, is.
THIMSY_RUST_OUT = $(@D)/target/$(RUSTC_TARGET_NAME)/$(if $(filter $(THIMSY_RUST_SESSION_PROGRAMS),$(p)),session,release)

define THIMSY_RUST_INSTALL_STAGING_CMDS
	$(INSTALL) -D -m 0644 $(THIMSY_RUST_OUT)/libthimsy_ffi.a \
		$(STAGING_DIR)/usr/lib/libthimsy_ffi.a
	$(INSTALL) -D -m 0644 $(THIMSY_RUST_OUT)/libnano_ffi_linux.a \
		$(STAGING_DIR)/usr/lib/libnano_ffi.a
	$(INSTALL) -D -m 0644 $(@D)/target-host/$(RUSTC_HOST_NAME)/release/libnano_ffi.a \
		$(HOST_DIR)/lib/libnano_ffi.a
endef

define THIMSY_RUST_INSTALL_TARGET_CMDS
	$(foreach p,$(THIMSY_RUST_PROGRAMS),$(INSTALL) -D -m 0755 \
		$(THIMSY_RUST_OUT)/$(p) $(TARGET_DIR)/usr/bin/$(p)$(sep))
	$(foreach p,$(THIMSY_RUST_HELPERS),$(INSTALL) -D -m 0755 \
		$(THIMSY_RUST_OUT)/$(p) $(TARGET_DIR)/usr/libexec/thimsy/$(p)$(sep))
	$(foreach p,$(THIMSY_RUST_SHORT_HELPERS),$(INSTALL) -D -m 0755 \
		$(THIMSY_RUST_OUT)/$(p) $(TARGET_DIR)/usr/libexec/thimsy/$(p:thimsy-%=%)$(sep))
	$(foreach p,$(THIMSY_RUST_ROOT_PROGRAMS),$(INSTALL) -D -m 0755 \
		$(THIMSY_RUST_OUT)/$(p) $(TARGET_DIR)/usr/sbin/$(p)$(sep))
	$(foreach p,$(THIMSY_RUST_HELPER_LINKS),ln -sf ../libexec/thimsy/$(p) \
		$(TARGET_DIR)/usr/bin/$(p)$(sep))
	$(INSTALL) -d -m 0755 $(TARGET_DIR)/usr/share/thimsy/net
	$(foreach p,$(THIMSY_RUST_NET_LINKS),ln -sf ../../../libexec/thimsy/thimsy-net \
		$(TARGET_DIR)/usr/share/thimsy/net/$(p)$(sep))
	$(INSTALL) -d -m 0755 $(TARGET_DIR)/usr/share/thimsy/features
	touch $(addprefix $(TARGET_DIR)/usr/share/thimsy/features/,$(THIMSY_RUST_FEATURES))
endef

define THIMSY_RUST_INSTALL_IMAGES_CMDS
	$(INSTALL) -D -m 0755 $(THIMSY_RUST_OUT)/$(THIMSY_RUST_STATIC) \
		$(BINARIES_DIR)/start/init
	$(TARGET_STRIP) $(BINARIES_DIR)/start/init
endef

$(eval $(generic-package))
