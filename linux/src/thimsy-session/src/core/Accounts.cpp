// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Accounts.h"

#include <fstream>
#include <sstream>

namespace thimsy {
namespace session {
namespace {

bool parseId(const std::string& s, unsigned long* out) {
    if (s.empty() || s.size() > 9 || s.find_first_not_of("0123456789") != std::string::npos) return false;
    *out = std::stoul(s);
    return true;
}

// name:x:<id>:... -> name -> id (the third field of both files).
std::map<std::string, unsigned long> parseIdFile(std::string_view text) {
    std::map<std::string, unsigned long> out;
    std::istringstream in{std::string(text)};
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        const size_t a = line.find(':');
        const size_t b = a == std::string::npos ? a : line.find(':', a + 1);
        const size_t c = b == std::string::npos ? b : line.find(':', b + 1);
        if (c == std::string::npos || a == 0) continue;
        unsigned long id = 0;
        if (!parseId(line.substr(b + 1, c - b - 1), &id)) continue;
        out.emplace(line.substr(0, a), id);
    }
    return out;
}

std::string slurp(const std::string& path) {
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

}  // namespace

std::map<std::string, gid_t> parseGroupFile(std::string_view text) {
    std::map<std::string, gid_t> out;
    for (const auto& [name, id] : parseIdFile(text)) out.emplace(name, static_cast<gid_t>(id));
    return out;
}

std::map<std::string, uid_t> parsePasswdFile(std::string_view text) {
    std::map<std::string, uid_t> out;
    for (const auto& [name, id] : parseIdFile(text)) out.emplace(name, static_cast<uid_t>(id));
    return out;
}

bool Accounts::uid(const std::string& nameOrId, uid_t* out) const {
    unsigned long id = 0;
    if (parseId(nameOrId, &id)) {
        *out = static_cast<uid_t>(id);
        return true;
    }
    auto it = users.find(nameOrId);
    if (it == users.end()) return false;
    *out = it->second;
    return true;
}

bool Accounts::gid(const std::string& nameOrId, gid_t* out) const {
    unsigned long id = 0;
    if (parseId(nameOrId, &id)) {
        *out = static_cast<gid_t>(id);
        return true;
    }
    auto it = groups.find(nameOrId);
    if (it == groups.end()) return false;
    *out = it->second;
    return true;
}

Accounts readAccounts(const std::string& root) {
    Accounts a;
    a.users = parsePasswdFile(slurp(root + kPasswdFile));
    a.groups = parseGroupFile(slurp(root + kGroupFile));
    return a;
}

}  // namespace session
}  // namespace thimsy
