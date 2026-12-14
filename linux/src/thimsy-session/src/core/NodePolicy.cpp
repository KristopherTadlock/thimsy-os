// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/NodePolicy.h"

#include <dirent.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <sstream>

namespace thimsy {
namespace session {
namespace {

std::vector<std::string> fields(const std::string& line) {
    std::vector<std::string> out;
    std::istringstream in(line);
    std::string f;
    while (in >> f) out.push_back(f);
    return out;
}

bool parseMode(const std::string& s, mode_t* out) {
    if (s.empty() || s.size() > 4 || s.find_first_not_of("01234567") != std::string::npos) return false;
    *out = static_cast<mode_t>(std::stoul(s, nullptr, 8));
    return true;
}

std::vector<std::string> sortedEntries(const std::string& dir) {
    std::vector<std::string> out;
    DIR* d = opendir(dir.c_str());
    if (!d) return out;
    while (struct dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n != "." && n != "..") out.push_back(n);
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

int realLstat(const char* p, struct stat* st) { return lstat(p, st); }
int realLchown(const char* p, uid_t u, gid_t g) { return lchown(p, u, g); }
int realChmod(const char* p, mode_t m) { return chmod(p, m); }

NodeResult setOwnerMode(const std::string& path, const struct stat& st, uid_t uid, gid_t gid, mode_t mode,
                        std::string* err, const NodeOps& ops) {
    bool changed = false;
    if (st.st_uid != uid || st.st_gid != gid) {
        if (ops.lchownPath(path.c_str(), uid, gid) != 0) {
            *err = "chown " + path + ": " + strerror(errno);
            return NodeResult::Failed;
        }
        changed = true;
    }
    if ((st.st_mode & 07777) != mode) {
        if (ops.chmodPath(path.c_str(), mode) != 0) {
            *err = "chmod " + path + ": " + strerror(errno);
            return NodeResult::Failed;
        }
        changed = true;
    }
    return changed ? NodeResult::Set : NodeResult::Unchanged;
}

}  // namespace

std::vector<NodeRule> parseNodeRules(std::string_view text, const std::string& source,
                                     std::vector<std::string>* notes) {
    std::vector<NodeRule> out;
    std::istringstream in{std::string(text)};
    std::string line;
    int n = 0;
    while (std::getline(in, line)) {
        ++n;
        const std::string where = source + ":" + std::to_string(n);
        const std::vector<std::string> f = fields(line);
        if (f.empty() || f[0][0] == '#') continue;
        const char lead = f[0][0];
        if (lead == '@' || lead == '$' || lead == '-') {
            notes->push_back(where + ": mdev's " + std::string(1, lead) + " form is not read: skipped");
            continue;
        }
        if (f.size() != 3) {
            notes->push_back(where + ": not \"<regex> <user>:<group> <mode>\" (commands and >/= paths are"
                                     " not read): skipped");
            continue;
        }
        const size_t colon = f[1].find(':');
        NodeRule r;
        if (colon == std::string::npos || colon == 0 || colon + 1 == f[1].size() ||
            f[1].find(':', colon + 1) != std::string::npos) {
            notes->push_back(where + ": owner \"" + f[1] + "\" is not <user>:<group>: skipped");
            continue;
        }
        if (!parseMode(f[2], &r.mode)) {
            notes->push_back(where + ": mode \"" + f[2] + "\" is not octal: skipped");
            continue;
        }
        if (r.mode & 06000) {
            notes->push_back(where + ": a setuid or setgid mode on a node: skipped");
            continue;
        }
        try {
            r.re = std::regex(f[0], std::regex::extended);
        } catch (const std::regex_error&) {
            notes->push_back(where + ": \"" + f[0] + "\" is not a regular expression: skipped");
            continue;
        }
        r.pattern = f[0];
        r.wholePath = f[0].find('/') != std::string::npos;
        r.user = f[1].substr(0, colon);
        r.group = f[1].substr(colon + 1);
        r.where = where;
        out.push_back(std::move(r));
    }
    return out;
}

std::vector<NodeRule> loadNodeRules(const std::string& dir, std::vector<std::string>* notes) {
    std::vector<NodeRule> out;
    for (const std::string& name : sortedEntries(dir)) {
        if (name.size() <= 5 || name.compare(name.size() - 5, 5, ".conf") != 0) continue;
        std::ifstream f(dir + "/" + name);
        if (!f) {
            notes->push_back(dir + "/" + name + ": not readable");
            continue;
        }
        std::stringstream ss;
        ss << f.rdbuf();
        std::vector<NodeRule> rules = parseNodeRules(ss.str(), name, notes);
        for (NodeRule& r : rules) out.push_back(std::move(r));
    }
    return out;
}

std::optional<NodeAction> planNode(const std::vector<NodeRule>& rules, const std::string& name,
                                   const Accounts& accounts, std::string* why) {
    const size_t slash = name.rfind('/');
    const std::string last = slash == std::string::npos ? name : name.substr(slash + 1);
    for (const NodeRule& r : rules) {
        if (!std::regex_match(r.wholePath ? name : last, r.re)) continue;
        NodeAction a;
        a.name = name;
        a.mode = r.mode;
        if (!accounts.uid(r.user, &a.uid)) {
            *why = r.where + ": no user " + r.user + " for " + name;
            return std::nullopt;
        }
        if (!accounts.gid(r.group, &a.gid)) {
            *why = r.where + ": no group " + r.group + " for " + name;
            return std::nullopt;
        }
        return a;
    }
    return std::nullopt;
}

const std::vector<std::string>& nodeSubsystems() {
    // drm: card*, renderD*; input: event*; sound: snd/*; video4linux and media: the V4L2 decoders
    // (video.conf); misc: uinput, when its module is loaded after the session starts.
    static const std::vector<std::string> kSubsystems = {"drm", "input", "media", "misc", "sound", "video4linux"};
    return kSubsystems;
}

const NodeOps& realNodeOps() {
    static const NodeOps kOps = {realLstat, realLchown, realChmod};
    return kOps;
}

NodeResult applyNode(const std::string& devDir, const NodeAction& action, std::string* err, const NodeOps& ops) {
    const std::string path = devDir + "/" + action.name;
    struct stat st;
    if (ops.lstatPath(path.c_str(), &st) != 0) return NodeResult::NotThere;
    if (!S_ISCHR(st.st_mode)) return NodeResult::WrongType;
    return setOwnerMode(path, st, action.uid, action.gid, action.mode, err, ops);
}

NodeResult applyFile(const std::string& path, uid_t uid, gid_t gid, mode_t mode, std::string* err,
                     const NodeOps& ops) {
    struct stat st;
    if (ops.lstatPath(path.c_str(), &st) != 0) return NodeResult::NotThere;
    if (!S_ISREG(st.st_mode)) return NodeResult::WrongType;
    return setOwnerMode(path, st, uid, gid, mode, err, ops);
}

NodeResult applyDir(const std::string& path, uid_t uid, gid_t gid, mode_t mode, std::string* err,
                    const NodeOps& ops) {
    struct stat st;
    if (ops.lstatPath(path.c_str(), &st) != 0) return NodeResult::NotThere;
    if (!S_ISDIR(st.st_mode)) return NodeResult::WrongType;
    return setOwnerMode(path, st, uid, gid, mode, err, ops);
}

std::vector<std::string> listDevNodes(const std::string& devDir) {
    std::vector<std::string> out;
    struct stat top;
    if (lstat(devDir.c_str(), &top) != 0) return out;
    for (const std::string& n : sortedEntries(devDir)) {
        struct stat st;
        const std::string p = devDir + "/" + n;
        if (lstat(p.c_str(), &st) != 0 || S_ISLNK(st.st_mode)) continue;
        if (!S_ISDIR(st.st_mode)) {
            out.push_back(n);
            continue;
        }
        if (st.st_dev != top.st_dev) continue;   // a mount below /dev (pts, shm ...)
        for (const std::string& m : sortedEntries(p)) {
            struct stat sub;
            if (lstat((p + "/" + m).c_str(), &sub) != 0 || S_ISLNK(sub.st_mode) || S_ISDIR(sub.st_mode)) continue;
            out.push_back(n + "/" + m);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace session
}  // namespace thimsy
