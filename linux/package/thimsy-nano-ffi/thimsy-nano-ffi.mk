################################################################################
#
# thimsy-nano-ffi
#
################################################################################

# All of Nano's Rust (rust/crates/nano-ffi) as libnano_ffi.a, which thimsy-nano
# links (nano/NanoFfi.h), from the git archive of the repository's rust/ at HEAD
# that linux/build.sh writes to $(THIMSY_SRC_DIR) as rust-<sha>.tar.gz, with its
# hash file. Android's build makes the same library with rust/nano-ffi.sh.
THIMSY_NANO_FFI_VERSION = $(THIMSY_GIT_SHA)
THIMSY_NANO_FFI_SITE = $(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)
THIMSY_NANO_FFI_SITE_METHOD = file
THIMSY_NANO_FFI_SOURCE = rust-$(THIMSY_NANO_FFI_VERSION).tar.gz
# Rust's standard library is in the archive too.
THIMSY_NANO_FFI_LICENSE = Apache-2.0, Apache-2.0 or MIT (the Rust standard library)
THIMSY_NANO_FFI_LICENSE_FILES = LICENSE
THIMSY_NANO_FFI_DEPENDENCIES = host-rustc
THIMSY_NANO_FFI_INSTALL_STAGING = YES
THIMSY_NANO_FFI_INSTALL_TARGET = NO

define THIMSY_NANO_FFI_CHECK_SOURCE
	@test -n "$(THIMSY_GIT_SHA)" || { \
		echo "thimsy-nano-ffi: THIMSY_GIT_SHA is not set; build through linux/build.sh," \
			"which writes the source tarball"; exit 1; }
endef
THIMSY_NANO_FFI_PRE_DOWNLOAD_HOOKS += THIMSY_NANO_FFI_CHECK_SOURCE

# Both images get one compiler version: Buildroot's here, rust/toolchain.sh's for
# Android and the tests. An update of Buildroot that moves one stops here.
define THIMSY_NANO_FFI_CHECK_COMPILER
	@want="rustc $$(sed -n 's/^VERSION=//p' $(@D)/toolchain.sh)"; \
	have="$$($(HOST_DIR)/bin/rustc --version)"; \
	case "$$have" in "$$want "*) ;; *) \
		echo "thimsy-nano-ffi: Buildroot has $$have, but rust/toolchain.sh $$want: one version for both images"; \
		exit 1 ;; esac
endef
THIMSY_NANO_FFI_PRE_BUILD_HOOKS += THIMSY_NANO_FFI_CHECK_COMPILER

# generic-package, not cargo-package: that one downloads crates into its own
# archive, whose hash build.sh could not write, and rust/ has no outside crates
# (tests/unit/test_rust.py). PKG_CARGO_ENV sets the target and the optimisation
# from the .config; it also turns overflow checks off, which rust/Cargo.toml
# wants on, so they are set again after it. --release always, for its panic
# setting: a panic must not unwind into C++.
define THIMSY_NANO_FFI_BUILD_CMDS
	cd $(@D) && \
	$(TARGET_MAKE_ENV) \
		$(TARGET_CONFIGURE_OPTS) \
		$(PKG_CARGO_ENV) \
		CARGO_PROFILE_RELEASE_OVERFLOW_CHECKS=true \
		CARGO_PROFILE_RELEASE_CODEGEN_UNITS=1 \
		CARGO_TARGET_DIR=$(@D)/target \
		RUSTFLAGS="--remap-path-prefix=$(@D)=/rust" \
		cargo build --offline --locked --release --package nano-ffi
endef

define THIMSY_NANO_FFI_INSTALL_STAGING_CMDS
	$(INSTALL) -D -m 0644 $(@D)/target/$(RUSTC_TARGET_NAME)/release/libnano_ffi.a \
		$(STAGING_DIR)/usr/lib/libnano_ffi.a
endef

$(eval $(generic-package))
