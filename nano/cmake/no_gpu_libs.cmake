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

# cmake -DOBJDUMP=<objdump> -DPROGRAM=<file> -P no_gpu_libs.cmake
# Fails when PROGRAM (thimsy-rescue) names a graphics or FFmpeg library among those it loads at its
# start. The CPU Quick Menu must come up while the GPU hangs, and it locks all it loads in memory.
if(NOT OBJDUMP OR NOT PROGRAM)
    message(FATAL_ERROR "no_gpu_libs.cmake: OBJDUMP and PROGRAM are required")
endif()
execute_process(COMMAND "${OBJDUMP}" -p "${PROGRAM}" OUTPUT_VARIABLE _out RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0 OR NOT _out MATCHES "NEEDED +lib")
    message(FATAL_ERROR "no_gpu_libs.cmake: ${OBJDUMP} -p ${PROGRAM} lists no libraries (${_rc})")
endif()
if(_out MATCHES "NEEDED +(lib(EGL|GL|gbm|drm|gallium|mali|av|sw)[^\n]*)")
    message(FATAL_ERROR "nano: ${PROGRAM} loads ${CMAKE_MATCH_1}: a file it links now calls that library. "
                        "Keep such calls out of what the CPU Quick Menu reaches (nano/CMakeLists.txt)")
endif()
