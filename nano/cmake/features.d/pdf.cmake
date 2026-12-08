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

# NANO_WITH_PDF: pdfium, for game manuals (NanoMenuPdf.cpp). No package yet; ON needs an installed
# pdfium (the PDF package's). ON defines NANO_FEATURE_PDF, which Cap::ManualViewer's Linux rule reads.
if(NANO_FEATURES_PHASE STREQUAL "declare")
    list(APPEND NANO_FEATURES PDF)
    set(NANO_FEATURE_FILES_PDF NanoMenuPdf.cpp)
    if(NANO_WITH_PDF)
        list(APPEND NANO_FEATURE_DEFINES NANO_FEATURE_PDF)
    endif()
elseif(NANO_FEATURES_PHASE STREQUAL "link" AND NANO_WITH_PDF)
    nano_dep(pdfium REQUIRED PKG pdfium LIBS pdfium HEADER fpdfview.h)
    target_link_libraries(${NANO_FEATURES_TARGET} PUBLIC nano::pdfium)
endif()
