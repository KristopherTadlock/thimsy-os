# Copyright (C) 2026 The Thimsy OS Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

# NANO_WITH_RESET_RADIOS: Reset Options > Reset Wi-Fi & Bluetooth (SEAM-SYS; nano/platform/seams/
# Radios.h, platform/linux/Radios.cpp). Nano's own code, no library: the switch only says the image
# offers it. ON defines NANO_FEATURE_RESET_RADIOS, which Cap::ResetRadios' Linux rule reads, so the
# row shows. thimsy-nano's deps.d/sys.mk turns it on. It drops no file.
if(NANO_FEATURES_PHASE STREQUAL "declare")
    list(APPEND NANO_FEATURES RESET_RADIOS)
    set(NANO_FEATURE_FILES_RESET_RADIOS "")
    option(NANO_WITH_RESET_RADIOS "Offer Reset Wi-Fi & Bluetooth (the Radios seam)" OFF)
    if(NANO_WITH_RESET_RADIOS)
        list(APPEND NANO_FEATURE_DEFINES NANO_FEATURE_RESET_RADIOS)
    endif()
endif()
