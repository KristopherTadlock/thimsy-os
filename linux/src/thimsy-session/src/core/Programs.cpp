// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Programs.h"

#include <algorithm>
#include <set>

#include "thimsy/json.h"

namespace thimsy {
namespace session {
namespace programs {
namespace {

constexpr const char* kRetroarch = "retroarch";
constexpr size_t kHashInName = 12;
constexpr const char* kSuffix = ".img";
constexpr const char* kPartSuffix = ".part";
constexpr uint64_t kBlock = 4096;

bool fail(std::string* err, const std::string& why) {
    if (err) *err = why;
    return false;
}

bool isHex(std::string_view s, size_t length) {
    return s.size() == length && std::all_of(s.begin(), s.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

bool isWord(std::string_view s, size_t most) {
    auto plain = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    return !s.empty() && s.size() <= most && plain(s[0]) &&
           std::all_of(s.begin(), s.end(), [&](char c) { return plain(c) || c == '_' || c == '-'; });
}

bool isFolder(const std::string& s) {
    const size_t slash = s.find('/');
    if (slash == std::string::npos) return isWord(s, 64);
    return isWord(std::string_view(s).substr(0, slash), 64) && isWord(std::string_view(s).substr(slash + 1), 64);
}

std::vector<std::string> strings(const json::Value& v) {
    std::vector<std::string> out;
    for (const json::Value& e : v.elements()) {
        if (e.isString()) out.push_back(e.asString());
    }
    return out;
}

}  // namespace

bool parseList(std::string_view text, List* out, std::string* err) {
    out->clear();
    json::Value doc;
    std::string why;
    if (!json::parse(text, &doc, &why)) return fail(err, why);
    if (doc["format"].asInt(0) != 1) return fail(err, "its format is not 1");
    List list;
    std::set<std::string> ids;
    for (const json::Value& v : doc["programs"].elements()) {
        Program p;
        p.id = v["id"].asString();
        p.kind = v["kind"].asString();
        p.group = v["group"].asString();
        p.name = v["name"].asString();
        p.folder = v["folder"].asString();
        p.file = v["file"].asString();
        p.root = v["root"].asString();
        p.provides = strings(v["provides"]);
        p.with = strings(v["with"]);
        const int64_t size = v["size"].asInt(0), blocks = v["data_blocks"].asInt(0);
        // The folder and the file name are opened as they stand here, and the rest goes to the kernel.
        if (!isWord(p.id, 48) || !ids.insert(p.id).second) return fail(err, "a bad or second id: " + p.id);
        if (p.kind != "program" && p.kind != "core" && p.kind != "data") return fail(err, p.id + ": its kind");
        if (!isWord(p.group, 48)) return fail(err, p.id + ": its group");
        if (!isFolder(p.folder) || !isFileOf(p.id, p.file)) return fail(err, p.id + ": its file");
        if (blocks <= 0 || size <= 0 || static_cast<uint64_t>(size) / kBlock <= static_cast<uint64_t>(blocks)) {
            return fail(err, p.id + ": its size");
        }
        if (!isHex(p.root, 64)) return fail(err, p.id + ": its root");
        p.size = static_cast<uint64_t>(size);
        p.dataBlocks = static_cast<uint64_t>(blocks);
        list.push_back(p);
    }
    if (list.empty()) return fail(err, "it names no program");
    *out = std::move(list);
    return true;
}

const Program* byId(const List& list, const std::string& id) {
    for (const Program& p : list) {
        if (p.id == id) return &p;
    }
    return nullptr;
}

bool isFileOf(const std::string& id, std::string_view name, bool part) {
    const std::string_view partSuffix = kPartSuffix, suffix = kSuffix;
    if (part && name.size() > partSuffix.size() && name.substr(name.size() - partSuffix.size()) == partSuffix) {
        name.remove_suffix(partSuffix.size());
    }
    return name.size() == id.size() + 1 + kHashInName + suffix.size() && name.substr(0, id.size()) == id &&
           name[id.size()] == '-' && isHex(name.substr(id.size() + 1, kHashInName), kHashInName) &&
           name.substr(name.size() - suffix.size()) == suffix;
}

DmTarget verityTarget(const Program& p, const std::string& dev) {
    const std::string blocks = std::to_string(p.dataBlocks);
    DmTarget t;
    t.length = p.dataBlocks * (kBlock / 512);
    t.type = "verity";
    t.params = "1 " + dev + " " + dev + " 4096 4096 " + blocks + " " + blocks + " sha256 " + p.root + " -";
    return t;
}

std::vector<Need> needed(const List& list, const std::vector<std::string>& argv,
                         const std::function<bool(const std::string& id)>& there) {
    std::vector<Need> out;
    auto add = [&out](const Program& p, bool required) {
        const bool known =
            std::any_of(out.begin(), out.end(), [&p](const Need& n) { return n.program == &p; });
        if (!known) out.push_back(Need{&p, required});
    };
    for (const std::string& word : argv) {
        for (const Program& p : list) {
            if (std::find(p.provides.begin(), p.provides.end(), word) != p.provides.end()) add(p, true);
        }
    }
    if (out.empty()) return out;
    const size_t named = out.size();
    bool retroarch = false, core = false;
    for (size_t i = 0; i < named; ++i) {
        retroarch = retroarch || out[i].program->id == kRetroarch;
        core = core || out[i].program->kind == "core";
        for (const std::string& id : out[i].program->with) {
            const Program* p = byId(list, id);
            if (p && there(id)) add(*p, false);
        }
    }
    for (const Program& p : list) {
        const bool wanted = p.kind == "data" || (retroarch && !core && p.kind == "core");
        if (wanted && there(p.id)) add(p, false);
    }
    return out;
}

const char* toString(DriveState s) {
    switch (s) {
        case DriveState::Preparing: return "preparing";
        case DriveState::NoDrive: return "nodrive";
        case DriveState::None: return "none";
        case DriveState::Ready: return "ready";
    }
    return "?";
}

const char* toString(FileState s) {
    switch (s) {
        case FileState::Ok: return "ok";
        case FileState::Missing: return "missing";
        case FileState::Other: return "other";
        case FileState::Damaged: return "damaged";
    }
    return "?";
}

DriveState stateOf(const std::map<std::string, FileState>& programs) {
    for (const auto& kv : programs) {
        if (kv.second == FileState::Ok || kv.second == FileState::Damaged) return DriveState::Ready;
    }
    return DriveState::None;
}

std::string lookJson(const Look& look) {
    json::Value doc = json::Value::object();
    doc.set("format", json::Value(1));
    doc.set("state", json::Value(toString(look.state)));
    doc.set("drive", json::Value(look.drive));
    json::Value all = json::Value::object();
    if (look.state == DriveState::Ready) {
        for (const auto& kv : look.programs) all.set(kv.first, json::Value(toString(kv.second)));
    }
    doc.set("programs", all);
    return json::write(doc) + "\n";
}

GamesDrive gamesDriveOf(std::string_view volumesJson) {
    GamesDrive out;
    json::Value doc;
    if (!json::parse(volumesJson, &doc)) return out;
    for (const json::Value& v : doc["volumes"].elements()) {
        if (!v["boot_disk"].asBool(false)) continue;
        const std::string& state = v["state"].asString();
        const std::string& path = v["path"].asString();
        if (state == "mounted" && !path.empty() && path[0] == '/') {
            out.id = v["id"].asString();
            out.path = path;
            out.writable = !v["read_only"].asBool(false);
            out.checking = false;
            return out;
        }
        out.checking = out.checking || state == "checking";
    }
    return out;
}

std::string trouble(const std::string& why, const std::string& id) { return kTrouble + why + ":" + id; }

bool isTrouble(const std::string& text) { return text.compare(0, std::string_view(kTrouble).size(), kTrouble) == 0; }

std::string troubleOf(const Look& look, const std::vector<Need>& needs) {
    for (const Need& n : needs) {
        if (!n.required) continue;
        if (look.state == DriveState::Preparing || look.state == DriveState::NoDrive) {
            return trouble(toString(look.state), n.program->id);
        }
        const auto it = look.programs.find(n.program->id);
        const FileState s = it == look.programs.end() ? FileState::Missing : it->second;
        if (s != FileState::Ok) return trouble(toString(s), n.program->id);
    }
    return "";
}

}  // namespace programs
}  // namespace session
}  // namespace thimsy
