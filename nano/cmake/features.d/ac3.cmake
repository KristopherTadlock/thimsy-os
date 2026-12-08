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

# NANO_WITH_AC3: liba52 (GPL-2.0, vendored), Android's AC-3 decoder for .ts, MKV and VOB audio
# (NanoAc3.cpp). OFF on Linux, so no GPL code is linked (plan 3.3, the recipe's licence). ON builds
# liba52/liba52/*.c from Android.bp's liba52_nano. (features.cmake says how this file is read.)
#
# On Linux the AC-3 decoder is FFmpeg's (LGPL): with NANO_WITH_MEDIA, platform/linux/media/
# NanoAc3Ffmpeg.cpp defines NanoAc3 on libavcodec's AC-3 and E-AC-3 decoder, so NanoAc3.cpp stays
# left out and its symbols are no longer stubbed (CU-MEDIA-CORE). Both at once would define NanoAc3
# twice, so NANO_WITH_AC3 with NANO_WITH_MEDIA is refused. NANO_FEATURE_AC3 means a real AC-3
# decoder is built, either way.
if(NANO_FEATURES_PHASE STREQUAL "declare")
    list(APPEND NANO_FEATURES AC3)
    set(NANO_FEATURE_FILES_AC3 NanoAc3.cpp)
    if(NANO_WITH_AC3 AND NANO_WITH_MEDIA)
        message(FATAL_ERROR "nano: NANO_WITH_AC3=ON (liba52) and NANO_WITH_MEDIA=ON (FFmpeg's AC-3 decoder, "
                            "NanoAc3Ffmpeg.cpp) both define NanoAc3; Linux uses FFmpeg's: leave NANO_WITH_AC3 OFF")
    endif()
    if(NANO_WITH_AC3 OR NANO_WITH_MEDIA)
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
