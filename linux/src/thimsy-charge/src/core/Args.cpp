// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Args.h"

#include <errno.h>
#include <stdlib.h>

namespace thimsy {
namespace charge {

namespace {

// A whole decimal number from lo to hi.
bool parseMs(const std::string& s, long long lo, long long hi, long long* out) {
    if (s.empty() || s[0] == '-' || s[0] == '+') return false;
    errno = 0;
    char* end = nullptr;
    const long long v = strtoll(s.c_str(), &end, 10);
    if (errno != 0 || end == s.c_str() || *end != '\0' || v < lo || v > hi) return false;
    *out = v;
    return true;
}

}  // namespace

bool parseArgs(const std::vector<std::string>& argv, Args* out, std::string* err) {
    Args a;
    for (size_t i = 1; i < argv.size(); ++i) {
        const std::string& opt = argv[i];
        if (opt == "--suspend") {
            a.config.suspend = true;
            continue;
        }
        const bool known = opt == "--rotation" || opt == "--power-key" || opt == "--card" || opt == "--screen-ms" ||
                           opt == "--hold-ms" || opt == "--unplug-ms" || opt == "--poll-ms";
        if (!known) {
            *err = "unknown option '" + opt + "'";
            return false;
        }
        if (i + 1 >= argv.size()) {
            *err = opt + " needs a value";
            return false;
        }
        const std::string& val = argv[++i];
        long long n = 0;
        if (opt == "--rotation") {
            if (!parseMs(val, 0, 270, &n) || n % 90 != 0) {
                *err = "--rotation must be 0, 90, 180 or 270, not '" + val + "'";
                return false;
            }
            a.rotation = static_cast<int>(n);
        } else if (opt == "--power-key") {
            a.powerKey = val;
        } else if (opt == "--card") {
            a.card = val;
        } else if (opt == "--screen-ms" || opt == "--hold-ms" || opt == "--unplug-ms" || opt == "--poll-ms") {
            // 100 ms to a day: enough for any test or device, and no overflow in the deadlines.
            if (!parseMs(val, 100, 86400000, &n)) {
                *err = opt + " must be a number of ms from 100 to 86400000, not '" + val + "'";
                return false;
            }
            if (opt == "--screen-ms") a.config.screenOnMs = n;
            if (opt == "--hold-ms") a.config.holdMs = n;
            if (opt == "--unplug-ms") a.config.unplugMs = n;
            if (opt == "--poll-ms") a.config.pollMs = n;
        }
    }
    *out = a;
    return true;
}

}  // namespace charge
}  // namespace thimsy
