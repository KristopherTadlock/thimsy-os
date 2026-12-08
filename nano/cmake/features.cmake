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

# The feature switches of docs/linux/IMPLEMENTATION.md C.2, and the [core] files each one leaves out
# of nano_core when it is OFF. A file left out is not moved out of [core] (sources.txt partitions
# Android.bp, and Android builds it): the Linux and host links get generated inert stubs for what it
# defines, exactly as for [dropped-linux] (stubgen.cmake), so the menu entries behind it fail at
# run time and nothing else changes. tools/nano-tree/tests/test_nano_cmake.py checks, from
# tools/nano-tree/include-census.json, that every [core] or [drm] file reaching a library the
# CMake build has no package for is listed by a switch, and that every file listed is in [core].
#
# Each switch is a file of its own, cmake/features.d/<name>.cmake (CU-REG-NANO; IMPLEMENTATION.md
# "Catch-up registries"), so work packages that run side by side never edit the same file. This
# file reads every fragment twice, in name order:
#
#   declare  when CMakeLists.txt includes this file (before the targets): the fragment appends its
#            switch to NANO_FEATURES, sets NANO_FEATURE_FILES_<F> (the [core] files it leaves out
#            when OFF), may declare option(NANO_WITH_<F> ... OFF), refuses an ON it cannot build,
#            and when ON appends NANO_FEATURE_<F> to NANO_FEATURE_DEFINES (the define
#            platform/linux/Capabilities.cpp's rules read);
#   link     from nano_features_link(<target>), once nano_core exists: when ON, the fragment finds
#            its libraries and links them to ${NANO_FEATURES_TARGET}.
#
# NANO_FEATURES_PHASE says which. A fragment does nothing outside its two phases.
#
#   ac3.cmake          NANO_WITH_AC3: liba52, the AC-3 decoder (GPL-2.0; OFF on Linux)
#   airplane.cmake     NANO_WITH_AIRPLANE: airplane mode (the Radios seam; Cap::AirplaneMode)
#   archive.cmake      NANO_WITH_ARCHIVE: zip and 7z browsing (libziparchive, the LZMA SDK)
#   media.cmake        NANO_WITH_MEDIA: the Linux media back end on FFmpeg (ON in the image; CU-MEDIA-CORE)
#   otacheck.cmake     NANO_WITH_OTACHECK: Android's OTA package check (never on Linux)
#   pdf.cmake          NANO_WITH_PDF: the manual viewer's Linux back ends (thimsy-pdf-render, libarchive's RAR; CU-PDF)
#   reset_radios.cmake NANO_WITH_RESET_RADIOS: Reset Wi-Fi & Bluetooth (Cap::ResetRadios)

set(NANO_FEATURES "")
set(NANO_FEATURE_DEFINES "")
set(NANO_FEATURES_PHASE "declare")
set(NANO_FEATURES_TARGET "")
file(GLOB NANO_FEATURE_FRAGMENTS "${CMAKE_CURRENT_LIST_DIR}/features.d/*.cmake")
list(SORT NANO_FEATURE_FRAGMENTS)
foreach(_nano_feature_fragment IN LISTS NANO_FEATURE_FRAGMENTS)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_nano_feature_fragment}")
    include("${_nano_feature_fragment}")
endforeach()
# The defines of the switches that are ON, for every target defined after this (Capabilities.cpp
# is in nano_platform_linux).
if(NANO_FEATURE_DEFINES)
    add_compile_definitions(${NANO_FEATURE_DEFINES})
endif()

# The link phase: each fragment links what its switch needs to <target> (nano_core).
macro(nano_features_link target)
    set(NANO_FEATURES_PHASE "link")
    set(NANO_FEATURES_TARGET "${target}")
    foreach(_nano_feature_fragment IN LISTS NANO_FEATURE_FRAGMENTS)
        include("${_nano_feature_fragment}")
    endforeach()
    set(NANO_FEATURES_PHASE "declare")
    set(NANO_FEATURES_TARGET "")
endmacro()
