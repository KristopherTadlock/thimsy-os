# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# thimsy-session on this machine. The program is Rust (rust/crates/thimsy-session), and so are its unit tests
# (tests/run.sh rust).
#
#   make            the program, as rust/build.sh builds it for the image
#   make check      also the end-to-end tests, and runs them (tests/e2e: the program on a folder that stands in for the
#                   device, with fake hardware and fake programs, then its launches with a fake stage; Python 3.8+)
#
# Builds out of tree (O, default ~/.cache/thimsy/thimsy-session).

O ?= $(HOME)/.cache/thimsy/thimsy-session
# For each script of the end-to-end tests: test_e2e.py alone takes about 7 minutes on a busy PC.
E2E_TIMEOUT ?= 900
PYTHON ?= python3

SRC := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
include $(SRC)/../../../rust/libthimsy.mk

# test_e2e.py, then each launch*_e2e.py (SESSION-LAUNCH's launches with a fake stage).
E2E_SCRIPTS := $(SRC)/tests/e2e/test_e2e.py $(sort $(wildcard $(SRC)/tests/e2e/launch*_e2e.py))

.PHONY: all check check-programs clean

all:
	@THIMSY_RUST_TARGET_DIR=$(THIMSY_RUST_O)/target nice -n 19 \
		bash $(THIMSY_RUST_DIR)/build.sh $(THIMSY_RUST_TARGET) $(O)/rel thimsy-session

# Built and not run, for tests/run.sh cxx, which builds first and then has check run the tests.
check-programs: all

check: all
	@for t in $(E2E_SCRIPTS); do \
		echo "== $$(basename $$t)"; \
		THIMSY_SESSION_BIN=$(O)/rel/thimsy-session timeout $(E2E_TIMEOUT) $(PYTHON) -B $$t || { \
			if [ $$? = 124 ]; then late=" (timed out after $(E2E_TIMEOUT) s)"; else late=; fi; \
			echo "thimsy-session: FAILED: $$(basename $$t)$$late" >&2; exit 1; }; \
	done

clean:
	@test -n "$(O)" && test "$(O)" != "/"
	rm -rf -- "$(O)/rel"
