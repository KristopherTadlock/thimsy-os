// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Accounts.h"

#include <algorithm>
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

long long nanoCoreBytes(std::string_view corePattern, long long room) {
    while (!corePattern.empty() && corePattern.back() == '\n') corePattern.remove_suffix(1);
    const long long each = (room - kNanoCoreKeeps) / 2;
    if (corePattern != kNanoCorePattern || each < kNanoCoreLeast) return -1;
    return std::min(kNanoCoreBytes, each);
}

std::string nanoCoreFile(std::string programPath) {
    std::replace(programPath.begin(), programPath.end(), '/', '!');
    return std::string(kNanoCoreDir) + "/core." + programPath;
}

std::vector<std::string> nanoGroupNames() { return {"video", "render", "input", "audio", kLibraryName}; }

std::vector<std::string> launchGroupNames(const std::string& kind) {
    std::vector<std::string> g = nanoGroupNames();
    if (kind == "port") g.push_back("uinput");
    return g;
}

namespace {

UserCreds credsOf(const Accounts& a, uid_t uid, gid_t gid, const std::vector<std::string>& groupNames,
                  const UserLimits& limits, std::vector<std::string>* missing) {
    UserCreds c;
    c.uid = uid;
    c.gid = gid;
    c.limits = limits;
    for (const std::string& name : groupNames) {
        auto it = a.groups.find(name);
        if (it == a.groups.end()) {
            if (missing) missing->push_back(name);
            continue;
        }
        bool seen = it->second == c.gid;
        for (gid_t g : c.groups) seen = seen || g == it->second;
        if (!seen) c.groups.push_back(it->second);
    }
    c.groups.push_back(c.gid);   // its own group too, as login(1) would give it
    return c;
}

}  // namespace

UserCreds nanoCreds(const Accounts& a, const std::vector<std::string>& groupNames, const UserLimits& limits,
                    std::vector<std::string>* missing) {
    return credsOf(a, kNanoUid, kNanoGid, groupNames, limits, missing);
}

bool launchIdentity(const std::string& kind, uid_t* uid, gid_t* gid) {
    if (kind == "retroarch" || kind == "standalone" || kind == "port") {
        *uid = kGameUid;
        *gid = kGameGid;
        return true;
    }
    if (kind == "app") {
        *uid = kAppUid;
        *gid = kAppGid;
        return true;
    }
    return false;
}

bool launchCreds(const Accounts& a, const std::string& kind, UserCreds* out, std::vector<std::string>* missing) {
    uid_t uid = 0;
    gid_t gid = 0;
    if (!launchIdentity(kind, &uid, &gid)) return false;
    *out = credsOf(a, uid, gid, launchGroupNames(kind), UserLimits{}, missing);
    // Never the group that may write the store, or root's, whatever /etc/group says a name is.
    std::vector<gid_t> safe;
    for (gid_t g : out->groups) {
        if (g != kNanoGid && g != 0) safe.push_back(g);
    }
    out->groups = safe;
    return true;
}

}  // namespace session
}  // namespace thimsy
