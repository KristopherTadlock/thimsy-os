// Android's system properties, for building NanoHotkeys.cpp on the host: none are set, so each read
// gives its default.
#pragma once

#include <cstring>

#define PROPERTY_VALUE_MAX 92

inline int property_get(const char*, char* value, const char* def) {
    strncpy(value, def ? def : "", PROPERTY_VALUE_MAX - 1);
    value[PROPERTY_VALUE_MAX - 1] = '\0';
    return (int)strlen(value);
}

inline bool property_get_bool(const char*, bool def) { return def; }
