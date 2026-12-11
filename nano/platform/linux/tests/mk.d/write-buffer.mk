# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# WRITE-BUFFER's platform test (W40-D8f, CU-W40-D8-6), included by ../platform.mk: the Linux
# WriteBuffer seam, which asks the session (root) for the write buffer's size.
PLAT_TESTS += write_buffer_test
PLAT_SRCS_write_buffer_test := WriteBuffer.cpp
