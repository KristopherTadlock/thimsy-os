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

# NANO_WITH_MEDIA: a real media back end for AMediaCodec, AMediaExtractor and AAudio. None exists
# yet: the media, music, video and radio files compile against the layer-2 stubs (B.4), which fail
# at run time. It drops no file; ON is refused until MEDIA-CORE's FFmpeg back end lands (OA-24),
# which turns it on here, defines NANO_FEATURE_MEDIA (Cap::MediaPlayback's Linux rule) and links
# its libraries in the link phase.
if(NANO_FEATURES_PHASE STREQUAL "declare")
    list(APPEND NANO_FEATURES MEDIA)
    set(NANO_FEATURE_FILES_MEDIA "")
    if(NANO_WITH_MEDIA)
        message(FATAL_ERROR "nano: NANO_WITH_MEDIA=ON: there is no Linux media back end yet; the media files "
                            "compile against the layer-2 stubs (docs/linux/IMPLEMENTATION.md B.4)")
    endif()
endif()
