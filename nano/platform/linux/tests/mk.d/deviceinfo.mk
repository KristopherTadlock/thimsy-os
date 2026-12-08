# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# DEVINFO's platform test (CU-DEVINFO), included by ../platform.mk: the Linux DeviceInfo over a fake
# sysfs tree and a scratch device.json (deviceinfo_test.cpp). DeviceInfo.cpp reads the battery through
# Power.cpp's readBattery (which links the control keys), and its seam function storagePlaces() asks
# nanoplat::get() for the Volumes, so NanoPlatform.cpp is linked too (the test never calls it).
PLAT_TESTS += deviceinfo_test
PLAT_SRCS_deviceinfo_test := DeviceInfo.cpp Power.cpp ControlKeys.cpp
PLAT_NANO_SRCS_deviceinfo_test := NanoPlatform.cpp
