// The property calls of libcutils that AudioFlinger's EQ makes, on a table the test fills. Reads are counted.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

#define PROPERTY_VALUE_MAX 92

inline std::map<std::string, std::string>& fakeProps() {
    static std::map<std::string, std::string> props;
    return props;
}

inline int& fakePropReads() {
    static int reads = 0;
    return reads;
}

inline int property_get(const char* key, char* value, const char* def) {
    fakePropReads()++;
    const auto it = fakeProps().find(key);
    const char* from = it != fakeProps().end() && !it->second.empty() ? it->second.c_str() : def;
    snprintf(value, PROPERTY_VALUE_MAX, "%s", from != nullptr ? from : "");
    return static_cast<int>(strlen(value));
}

inline int8_t property_get_bool(const char* key, int8_t def) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    for (const char* yes : {"1", "y", "yes", "on", "true"}) {
        if (strcmp(v, yes) == 0) return 1;
    }
    for (const char* no : {"0", "n", "no", "off", "false"}) {
        if (strcmp(v, no) == 0) return 0;
    }
    return def;
}

inline int32_t property_get_int32(const char* key, int32_t def) {
    char v[PROPERTY_VALUE_MAX] = {};
    if (property_get(key, v, "") <= 0) return def;
    return static_cast<int32_t>(strtol(v, nullptr, 0));
}
