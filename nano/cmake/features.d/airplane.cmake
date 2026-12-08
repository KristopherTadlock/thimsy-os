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

# NANO_WITH_AIRPLANE: airplane mode (SEAM-SYS; nano/platform/seams/Radios.h, platform/linux/Radios.cpp).
# Nano's own code, no library: the switch only says the image offers it. ON defines
# NANO_FEATURE_AIRPLANE, which Cap::AirplaneMode's Linux rule reads, so the Airplane Mode rows show
# (settings.d/sys.inc). thimsy-nano's deps.d/sys.mk turns it on. It drops no file.
if(NANO_FEATURES_PHASE STREQUAL "declare")
    list(APPEND NANO_FEATURES AIRPLANE)
    set(NANO_FEATURE_FILES_AIRPLANE "")
    option(NANO_WITH_AIRPLANE "Offer airplane mode (the Radios seam; persist.thimsy.airplane)" OFF)
    if(NANO_WITH_AIRPLANE)
        list(APPEND NANO_FEATURE_DEFINES NANO_FEATURE_AIRPLANE)
    endif()
endif()
