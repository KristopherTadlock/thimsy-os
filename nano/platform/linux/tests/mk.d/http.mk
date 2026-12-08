# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# HTTP-SEAM's platform tests (CU-HTTP-SEAM), included by ../platform.mk: Linux's Http over libcurl
# against a loopback server (http_test.cpp, nano/test/host/fixtures/http/mini_server.h) and Linux's
# FileOps on a scratch folder (fileops_test.cpp). http_test links the system's libcurl
# (libcurl4-openssl-dev, nano/test/host/DEPS.md).
PLAT_TESTS += http_test fileops_test
PLAT_SRCS_http_test := Http.cpp
PLAT_SRCS_fileops_test := FileOps.cpp
$(PLAT_O)/test/http_test: NANOCOMPAT_ASAN_LIBS += -lcurl
