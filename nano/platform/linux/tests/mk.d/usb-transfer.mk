# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# USB-TRANSFER's platform test (W40-D8b, CU-W40-D8-2), included by ../platform.mk: the Linux
# UsbTransfer seam, which leaves the gadget to thimsy-session and asks it for usb:transfer:on.
PLAT_TESTS += usb_transfer_test
PLAT_SRCS_usb_transfer_test := UsbTransfer.cpp SysSeams.cpp ControlKeys.cpp
PLAT_NANO_SRCS_usb_transfer_test := NanoPlatform.cpp
