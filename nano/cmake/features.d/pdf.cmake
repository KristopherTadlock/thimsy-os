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

# NANO_WITH_PDF: the game manual viewer (NanoMenuPdf.cpp) and its Linux back ends (CU-PDF;
# linux/docs/manuals.md). The viewer reaches no library itself since the Pdf seam
# (platform/seams/Pdf.h) holds the renderer: PDF pages come from thimsy-pdf-render, a separate program
# Nano starts (platform/linux/Pdf.cpp; without it a PDF manual says its format is not supported), and
# comic book manuals are read through nanoarc (the ARCHIVE switch). OFF leaves the viewer out, as
# before (its entry points link as inert stubs). ON says the image has the helper and libarchive
# (linux/package/thimsy-nano/deps.d/pdf.mk turns it on with them):
#   - it builds the viewer and defines NANO_FEATURE_PDF, which Cap::ManualViewer's Linux rule reads;
#   - with NANO_PLATFORM=linux (the default, Buildroot's) it also defines NANO_FEATURE_ARCHIVE_RAR and
#     links libarchive, for .cbr manuals (platform/linux/ArchiveRar.cpp; OA-42: Android has no RAR
#     reader and never defines it). The reader is in nano_platform_linux, which the host's program
#     does not link, so a build with the host's program (host, all) reads no RAR; the host draws
#     PDF pages with its fake (platform/host/Pdf.cpp).
if(NANO_FEATURES_PHASE STREQUAL "declare")
    list(APPEND NANO_FEATURES PDF)
    set(NANO_FEATURE_FILES_PDF NanoMenuPdf.cpp)
    if(NANO_WITH_PDF)
        list(APPEND NANO_FEATURE_DEFINES NANO_FEATURE_PDF)
        if(NOT NANO_PLATFORM OR NANO_PLATFORM STREQUAL "linux")
            list(APPEND NANO_FEATURE_DEFINES NANO_FEATURE_ARCHIVE_RAR)
        endif()
    endif()
elseif(NANO_FEATURES_PHASE STREQUAL "link" AND NANO_WITH_PDF)
    if("NANO_FEATURE_ARCHIVE_RAR" IN_LIST NANO_FEATURE_DEFINES)
        nano_dep(libarchive REQUIRED PKG libarchive LIBS archive HEADER archive.h)
        target_link_libraries(${NANO_FEATURES_TARGET} PUBLIC nano::libarchive)
        message(STATUS "nano: NANO_WITH_PDF=ON: PDF manuals through thimsy-pdf-render, .cbr manuals through libarchive")
    endif()
endif()
