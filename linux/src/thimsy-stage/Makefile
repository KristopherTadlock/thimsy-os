# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# thimsy-stage on this machine. The program is Rust (rust/crates/thimsy-stage), and so are its unit tests
# (tests/run.sh rust).
#
#   make            the program, as rust/build.sh builds it for the image
#   make check      also the shell E2E, and runs it (tests/e2e: a fake session on the launch channel, a fake game
#                   and overlay, a fake cgroup tree of plain files; Python 3.9+ for os.pidfd_open)
#
# Builds out of tree (O, default ~/.cache/thimsy/thimsy-stage).

O ?= $(HOME)/.cache/thimsy/thimsy-stage
TEST_TIMEOUT ?= 300
PYTHON ?= python3

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
include $(SRC)/../../../rust/libthimsy.mk

.PHONY: all check check-programs clean

all:
	@THIMSY_RUST_TARGET_DIR=$(THIMSY_RUST_O)/target nice -n 19 \
		bash $(THIMSY_RUST_DIR)/build.sh $(THIMSY_RUST_TARGET) $(O)/rel thimsy-stage

# Built and not run, for tests/run.sh cxx, which builds first and then has check run the tests.
check-programs: all

check: all
	THIMSY_STAGE_BIN=$(O)/rel/thimsy-stage timeout $(TEST_TIMEOUT) $(PYTHON) -B $(SRC)/tests/e2e/test_e2e.py

clean:
	@test -n "$(O)" && test "$(O)" != "/"
	rm -rf -- "$(O)/rel"
