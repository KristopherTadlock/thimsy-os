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

# NANO_WITH_AC3: liba52 (GPL-2.0, vendored), the AC-3 decoder for .ts, MKV and VOB audio. OFF on
# Linux, so no GPL code is linked (plan 3.3, the recipe's licence). ON builds liba52/liba52/*.c from
# Android.bp's liba52_nano. (features.cmake says how this file is read; MEDIA-CORE replaces the
# decoder with FFmpeg's on Linux.)
if(NANO_FEATURES_PHASE STREQUAL "declare")
    list(APPEND NANO_FEATURES AC3)
    set(NANO_FEATURE_FILES_AC3 NanoAc3.cpp)
    if(NANO_WITH_AC3)
        list(APPEND NANO_FEATURE_DEFINES NANO_FEATURE_AC3)
    endif()
elseif(NANO_FEATURES_PHASE STREQUAL "link" AND NANO_WITH_AC3)
    nano_bp_list("${NANO_DIR}/Android.bp" liba52_nano srcs NANO_BP_A52_SRCS)
    nano_bp_list("${NANO_DIR}/Android.bp" liba52_nano cflags NANO_BP_A52_CFLAGS)
    nano_bp_list("${NANO_DIR}/Android.bp" liba52_nano local_include_dirs NANO_BP_A52_INCLUDES)
    list(TRANSFORM NANO_BP_A52_SRCS PREPEND "${NANO_DIR}/")
    list(TRANSFORM NANO_BP_A52_INCLUDES PREPEND "${NANO_DIR}/")
    add_library(nano_a52 STATIC ${NANO_BP_A52_SRCS})
    target_include_directories(nano_a52 PRIVATE ${NANO_BP_A52_INCLUDES} PUBLIC "${NANO_DIR}/liba52/include")
    target_compile_options(nano_a52 PRIVATE ${NANO_BP_A52_CFLAGS} -w)
    target_link_libraries(${NANO_FEATURES_TARGET} PUBLIC nano_a52)
    message(STATUS "nano: NANO_WITH_AC3=ON links liba52 (GPL-2.0)")
endif()
