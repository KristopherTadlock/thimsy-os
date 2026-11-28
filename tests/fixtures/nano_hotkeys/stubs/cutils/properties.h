// Android's system properties, for building NanoHotkeys.cpp on the host: a map in the test
// program. Unset keys give their default, so a test that sets none sees every default.
#pragma once

#include <cstring>
#include <map>
#include <string>

#define PROPERTY_VALUE_MAX 92

inline std::map<std::string, std::string>& testProperties() {
    static std::map<std::string, std::string> props;
    return props;
}

inline int property_get(const char* key, char* value, const char* def) {
    const auto it = testProperties().find(key);
    const char* v = it != testProperties().end() ? it->second.c_str() : (def ? def : "");
    strncpy(value, v, PROPERTY_VALUE_MAX - 1);
    value[PROPERTY_VALUE_MAX - 1] = '\0';
    return (int)strlen(value);
}

inline bool property_get_bool(const char* key, bool def) {
    const auto it = testProperties().find(key);
    if (it == testProperties().end()) return def;
    const std::string& v = it->second;
    if (v == "1" || v == "y" || v == "yes" || v == "on" || v == "true") return true;
    if (v == "0" || v == "n" || v == "no" || v == "off" || v == "false") return false;
    return def;
}

inline int property_set(const char* key, const char* value) {
    testProperties()[key] = value ? value : "";
    return 0;
}
