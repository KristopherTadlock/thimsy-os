// The audio formats AudioFlinger's EQ knows, and two it leaves alone, with Android's values.
#pragma once

typedef enum {
    AUDIO_FORMAT_PCM_16_BIT = 0x1,
    AUDIO_FORMAT_PCM_8_BIT = 0x2,
    AUDIO_FORMAT_PCM_32_BIT = 0x3,
    AUDIO_FORMAT_PCM_8_24_BIT = 0x4,
    AUDIO_FORMAT_PCM_FLOAT = 0x5,
    AUDIO_FORMAT_PCM_24_BIT_PACKED = 0x6,
    AUDIO_FORMAT_AAC = 0x04000000,
} audio_format_t;
