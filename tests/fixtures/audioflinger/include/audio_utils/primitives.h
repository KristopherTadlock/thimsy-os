// The sample conversions of libaudioutils that AudioFlinger's EQ calls: full scale is 1.0, and what is
// louder is cut off.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

inline int32_t fakeSample(float v, double scale) {
    double x = std::nearbyint(static_cast<double>(v) * scale);
    if (x > scale - 1.0) x = scale - 1.0;
    if (x < -scale) x = -scale;
    return static_cast<int32_t>(x);
}

inline void memcpy_to_float_from_i16(float* dst, const int16_t* src, size_t count) {
    for (size_t i = 0; i < count; i++) dst[i] = static_cast<float>(src[i]) / 32768.f;
}

inline void memcpy_to_i16_from_float(int16_t* dst, const float* src, size_t count) {
    for (size_t i = 0; i < count; i++) dst[i] = static_cast<int16_t>(fakeSample(src[i], 32768.0));
}

inline void memcpy_to_float_from_p24(float* dst, const uint8_t* src, size_t count) {
    for (size_t i = 0; i < count; i++) {
        int32_t v = src[3 * i] | (src[3 * i + 1] << 8) | (src[3 * i + 2] << 16);
        if (v >= 0x800000) v -= 0x1000000;
        dst[i] = static_cast<float>(v) / 8388608.f;
    }
}

inline void memcpy_to_p24_from_float(uint8_t* dst, const float* src, size_t count) {
    for (size_t i = 0; i < count; i++) {
        const uint32_t v = static_cast<uint32_t>(fakeSample(src[i], 8388608.0));
        dst[3 * i] = static_cast<uint8_t>(v & 0xff);
        dst[3 * i + 1] = static_cast<uint8_t>((v >> 8) & 0xff);
        dst[3 * i + 2] = static_cast<uint8_t>((v >> 16) & 0xff);
    }
}

inline void memcpy_to_float_from_i32(float* dst, const int32_t* src, size_t count) {
    for (size_t i = 0; i < count; i++) dst[i] = static_cast<float>(src[i]) / 2147483648.f;
}

inline void memcpy_to_i32_from_float(int32_t* dst, const float* src, size_t count) {
    for (size_t i = 0; i < count; i++) dst[i] = fakeSample(src[i], 2147483648.0);
}
