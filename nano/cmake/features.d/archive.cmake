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
# (NanoArchive.cpp). ON needs both installed (the ARCHIVE package's thimsy-ziparchive and lzma-sdk;
# linux/package/thimsy-nano/deps.d/archive.mk turns it on when the image has them). Android's OTA
# package check (NanoOtaCheck.cpp) is not this switch's since CU-REG-NANO: otacheck.cmake's. ON
# defines NANO_FEATURE_ARCHIVE, which Cap::ArchiveBrowsing's Linux rule reads.
#
# The link phase finds both through pkg-config first (CU-ARCHIVE-2, CU-ARCHIVE-3): ziparchive.pc
# carries libziparchive's headers and the folder of the three libbase and GoogleTest stand-ins they
# include (thimsy-ziparchive); lzma-sdk.pc names liblzmasdk, so xz's liblzma, a different library
# with a different API, is never taken for the SDK. Without pkg-config the stand-ins' folder is
# looked for beside the headers. The 7z memory caps are NanoArchive's own (k7zBlockCap, the
# decoder's cap above it), the same on both builds.
if(NANO_FEATURES_PHASE STREQUAL "declare")
    list(APPEND NANO_FEATURES ARCHIVE)
    set(NANO_FEATURE_FILES_ARCHIVE NanoArchive.cpp)
    if(NANO_WITH_ARCHIVE)
        list(APPEND NANO_FEATURE_DEFINES NANO_FEATURE_ARCHIVE)
    endif()
elseif(NANO_FEATURES_PHASE STREQUAL "link" AND NANO_WITH_ARCHIVE)
    nano_dep(ziparchive REQUIRED PKG ziparchive LIBS ziparchive HEADER ziparchive/zip_archive.h)
    nano_dep(lzma_sdk REQUIRED PKG lzma-sdk LIBS lzmasdk HEADER 7z.h PATH_SUFFIXES lzma-sdk)
    if(NOT NANO_PC_ziparchive_FOUND)
        find_path(NANO_INC_ziparchive_shims NAMES android-base/off64_t.h PATH_SUFFIXES thimsy-ziparchive)
        if(NOT NANO_INC_ziparchive_shims)
            message(FATAL_ERROR "nano: NANO_WITH_ARCHIVE=ON: libziparchive found without its libbase stand-ins "
                                "(thimsy-ziparchive installs them under include/thimsy-ziparchive)")
        endif()
        set_property(TARGET nano::ziparchive APPEND PROPERTY INTERFACE_INCLUDE_DIRECTORIES
                     "${NANO_INC_ziparchive_shims}")
    endif()
    target_link_libraries(${NANO_FEATURES_TARGET} PUBLIC nano::ziparchive nano::lzma_sdk)
endif()
