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

# NANO_WITH_ARCHIVE: libziparchive and the LZMA SDK, the File Explorer's zip and 7z browsing
# (NanoArchive.cpp). ON needs both installed (the ARCHIVE package's). Android's OTA package check
# (NanoOtaCheck.cpp) is not this switch's since CU-REG-NANO: otacheck.cmake's. ON defines
# NANO_FEATURE_ARCHIVE, which Cap::ArchiveBrowsing's Linux rule reads.
if(NANO_FEATURES_PHASE STREQUAL "declare")
    list(APPEND NANO_FEATURES ARCHIVE)
    set(NANO_FEATURE_FILES_ARCHIVE NanoArchive.cpp)
    if(NANO_WITH_ARCHIVE)
        list(APPEND NANO_FEATURE_DEFINES NANO_FEATURE_ARCHIVE)
    endif()
elseif(NANO_FEATURES_PHASE STREQUAL "link" AND NANO_WITH_ARCHIVE)
    nano_dep(ziparchive REQUIRED LIBS ziparchive HEADER ziparchive/zip_archive.h)
    nano_dep(lzma_sdk REQUIRED LIBS lzma HEADER 7z.h)
    target_link_libraries(${NANO_FEATURES_TARGET} PUBLIC nano::ziparchive nano::lzma_sdk)
endif()
