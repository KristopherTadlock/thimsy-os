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
THIMSY_RUST_LICENSE = MIT (the programs and libthimsy_ffi), Apache-2.0 (libnano_ffi, and what thimsy-start draws with), Apache-2.0 or MIT (the Rust standard library)
THIMSY_RUST_LICENSE_FILES = LICENSE crates/thimsy-base/LICENSE
THIMSY_RUST_DEPENDENCIES = host-rustc
THIMSY_RUST_INSTALL_STAGING = YES
THIMSY_RUST_INSTALL_IMAGES = YES
# Cargo's packages, and the programs among what they make, each for /usr/bin.
THIMSY_RUST_PACKAGES = nano-ffi-linux thimsy-charge thimsy-ffi thimsy-stage thimsy-tools \
	thimsy-update
THIMSY_RUST_PROGRAMS = thimsy-prop thimsy-readfile thimsy-readahead thimsy-stage \
	thimsy-charge
# A program that the session starts, in /usr/libexec/thimsy; its link in /usr/bin
# is for a person at a shell.
THIMSY_RUST_HELPERS = thimsy-update
# thimsy-start is not in the root: it is /init of the start system that each
# card's boot image carries (linux/docs/update.md), so it goes to images/start/,
# where the hardware packs' 25-boot-img.sh takes it (its texts, *.pack, come from
# thimsy-nano.mk). There is no C library beside it, so it is static, as
# rust/build.sh makes it too.
THIMSY_RUST_STATIC = thimsy-start
# The features whose program is here, as Nano's Linux capabilities ask for them
# (nano/platform/linux/Capabilities.h: /usr/share/thimsy/features/<name>):
# ota-update shows the System Update row.
THIMSY_RUST_FEATURES = stage ota-update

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

# generic-package, not cargo-package: that one downloads crates into its own
# archive, whose hash build.sh could not write, and rust/ has no outside crates
# (tests/unit/test_rust.py). PKG_CARGO_ENV sets the target and the optimisation
# from the .config; it also turns overflow checks off, which rust/Cargo.toml
# wants on, so they are set again after it. --release always, for its panic
# setting: a panic must not unwind into C++.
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
	$(THIMSY_RUST_CARGO) build --offline --locked --release $(addprefix --package ,$(THIMSY_RUST_PACKAGES))
	$(THIMSY_RUST_CARGO) rustc --offline --locked --release --package $(THIMSY_RUST_STATIC) -- \
		-C target-feature=+crt-static -C relocation-model=static
endef

THIMSY_RUST_OUT = $(@D)/target/$(RUSTC_TARGET_NAME)/release

define THIMSY_RUST_INSTALL_STAGING_CMDS
	$(INSTALL) -D -m 0644 $(THIMSY_RUST_OUT)/libthimsy_ffi.a \
		$(STAGING_DIR)/usr/lib/libthimsy_ffi.a
	$(INSTALL) -D -m 0644 $(THIMSY_RUST_OUT)/libnano_ffi_linux.a \
		$(STAGING_DIR)/usr/lib/libnano_ffi.a
endef

define THIMSY_RUST_INSTALL_TARGET_CMDS
	$(foreach p,$(THIMSY_RUST_PROGRAMS),$(INSTALL) -D -m 0755 \
		$(THIMSY_RUST_OUT)/$(p) $(TARGET_DIR)/usr/bin/$(p)$(sep))
	$(foreach p,$(THIMSY_RUST_HELPERS),$(INSTALL) -D -m 0755 \
		$(THIMSY_RUST_OUT)/$(p) $(TARGET_DIR)/usr/libexec/thimsy/$(p)$(sep))
	$(foreach p,$(THIMSY_RUST_HELPERS),ln -sf ../libexec/thimsy/$(p) \
		$(TARGET_DIR)/usr/bin/$(p)$(sep))
	$(INSTALL) -d -m 0755 $(TARGET_DIR)/usr/share/thimsy/features
	touch $(addprefix $(TARGET_DIR)/usr/share/thimsy/features/,$(THIMSY_RUST_FEATURES))
endef

define THIMSY_RUST_INSTALL_IMAGES_CMDS
	$(INSTALL) -D -m 0755 $(THIMSY_RUST_OUT)/$(THIMSY_RUST_STATIC) \
		$(BINARIES_DIR)/start/init
	$(TARGET_STRIP) $(BINARIES_DIR)/start/init
endef

$(eval $(generic-package))
