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

# NANO_WITH_MEDIA: the Linux media back end on FFmpeg's libraries (OA-24; CU-MEDIA-CORE): the NDK
# media calls (compat/src/ndk_media_ffmpeg.cpp, imagereader_linux.cpp), NanoVideo's GL consumer
# (platform/linux/media/GlConsumerLinux.cpp), hardware decoding (HwDecode*, PrimeImport, OA-64)
# and the Linux NanoAc3 (NanoAc3Ffmpeg.cpp). It leaves no [core] file out. ON defines
# NANO_FEATURE_MEDIA (Cap::MediaPlayback's Linux rule) and NANO_MEDIA_FFMPEG (which empties the
# inert stubs of compat/stubs/src/ndk_media.cpp and builds the FFmpeg files), and links
# thimsy-ffmpeg's libavformat, libavcodec, libavutil, libswresample and libswscale (LGPL-2.1+,
# dynamically, OA-44). ON builds the Linux platform only (nano/CMakeLists.txt refuses it with the
# host's): the host program has no GL consumer.
if(NANO_FEATURES_PHASE STREQUAL "declare")
    list(APPEND NANO_FEATURES MEDIA)
    set(NANO_FEATURE_FILES_MEDIA "")
    if(NANO_WITH_MEDIA)
        list(APPEND NANO_FEATURE_DEFINES NANO_FEATURE_MEDIA NANO_MEDIA_FFMPEG)
    endif()
elseif(NANO_FEATURES_PHASE STREQUAL "link" AND NANO_WITH_MEDIA)
    nano_dep(avformat REQUIRED PKG libavformat LIBS avformat HEADER libavformat/avformat.h)
    nano_dep(avcodec REQUIRED PKG libavcodec LIBS avcodec HEADER libavcodec/avcodec.h)
    nano_dep(swresample REQUIRED PKG libswresample LIBS swresample HEADER libswresample/swresample.h)
    nano_dep(swscale REQUIRED PKG libswscale LIBS swscale HEADER libswscale/swscale.h)
    nano_dep(avutil REQUIRED PKG libavutil LIBS avutil HEADER libavutil/avutil.h)
    target_link_libraries(${NANO_FEATURES_TARGET} PUBLIC nano::avformat nano::avcodec nano::swresample
                                                         nano::swscale nano::avutil)
    message(STATUS "nano: NANO_WITH_MEDIA=ON links FFmpeg's libraries (the media back end, OA-24)")
endif()
