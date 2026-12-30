# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# For the host Makefiles of the programs in C++ that have libthimsy: $(THIMSY_RUST) is libthimsy's code (rust/), which
# goes after the objects of libthimsy/src on every link line, and is a prerequisite of what is linked. One build of it
# for a checkout, however many Makefiles ask: rust/build.sh finds out whether anything changed.
#
# THIMSY_RUST_LIBRARY=libnano_ffi.a, for Nano's tests: the library that has Nano's Rust too, as a program has one Rust
# library (rust/README.md). What links it links with --gc-sections (nano/NanoFfi.h).
THIMSY_RUST_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
THIMSY_RUST_O ?= $(HOME)/.cache/thimsy/rust-$(shell printf '%s' '$(patsubst %/,%,$(dir $(THIMSY_RUST_DIR)))' | cksum | cut -d' ' -f1)
THIMSY_RUST_LIBRARY ?= libthimsy_ffi.a
THIMSY_RUST := $(THIMSY_RUST_O)/lib/$(THIMSY_RUST_LIBRARY)
# aarch64-unknown-linux-gnu, with CXX and AR of that machine, builds for the devices.
THIMSY_RUST_TARGET ?= $(shell uname -m)-unknown-linux-gnu

thimsy_rust_goal := $(.DEFAULT_GOAL)
.PHONY: thimsy-rust
thimsy-rust:
	@THIMSY_RUST_TARGET_DIR=$(THIMSY_RUST_O)/target nice -n 19 \
		bash $(THIMSY_RUST_DIR)/build.sh $(THIMSY_RUST_TARGET) $(THIMSY_RUST_O)/lib $(THIMSY_RUST_LIBRARY)
# An empty recipe, so that make looks at the file again: with none it takes it for new every time.
$(THIMSY_RUST): thimsy-rust
	@:
.DEFAULT_GOAL := $(thimsy_rust_goal)
