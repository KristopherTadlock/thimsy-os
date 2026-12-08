# deps.d/media.mk (MEDIA-CORE, CU-MEDIA-CORE): Nano's media back end on FFmpeg (OA-24). Video snaps,
# theme videos, the video and music players and the AC-3 decoder use thimsy-ffmpeg's libraries
# (LGPL-2.1+, linked dynamically, OA-44); thimsy-ffmpeg is in every tier's userland fragment, so no
# features fragment selects it. Hardware video decoding (OA-64) needs nothing more here.
THIMSY_NANO_DEPENDENCIES += thimsy-ffmpeg
THIMSY_NANO_CONF_OPTS += -DNANO_WITH_MEDIA=ON
