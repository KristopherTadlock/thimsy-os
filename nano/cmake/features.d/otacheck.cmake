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

# NANO_WITH_OTACHECK: Android's OTA package check (NanoOtaCheck.cpp: libziparchive over Android's
# update zips, for the firmware's update flow). Linux's system update is the UPDATER package's own
# (thimsy-update), so this switch stays OFF there whatever NANO_WITH_ARCHIVE is (CU-REG-NANO); ON is
# refused.
if(NANO_FEATURES_PHASE STREQUAL "declare")
    list(APPEND NANO_FEATURES OTACHECK)
    set(NANO_FEATURE_FILES_OTACHECK NanoOtaCheck.cpp)
    option(NANO_WITH_OTACHECK "Build Android's OTA package check (refused: Linux updates are thimsy-update's)" OFF)
    if(NANO_WITH_OTACHECK)
        message(FATAL_ERROR "nano: NANO_WITH_OTACHECK=ON: Android's OTA package check is not built on Linux")
    endif()
endif()
