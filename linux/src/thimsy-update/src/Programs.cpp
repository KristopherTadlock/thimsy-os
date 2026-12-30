// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "Programs.h"

#include <algorithm>
#include <memory>

#include "Folder.h"
#include "Hash.h"
#include "thimsy/json.h"

namespace thimsy {
namespace update {
namespace {

constexpr size_t kChunk = 1u << 20;
constexpr size_t kHexInName = 12;

bool fail(std::string* err, const std::string& why) {
    if (err) *err = why;
    return false;
}

bool isWord(const std::string& s) {
    if (s.empty() || s.size() > 48) return false;
    return std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

bool isId(const std::string& s) { return isWord(s) && s[0] != '_' && s[0] != '-'; }

std::string folderPath(const std::string& folder) { return std::string(kProgramsFolder) + "/" + folder; }

}  // namespace

const Program* ProgramList::find(const std::string& id) const {
    for (const Program& p : programs) {
        if (p.id == id) return &p;
    }
    return nullptr;
}

std::set<std::string> ProgramList::folders() const {
    std::set<std::string> out;
    for (const Program& p : programs) out.insert(p.folder);
    return out;
}

bool isProgramFolder(const std::string& s) {
    const size_t slash = s.find('/');
    return slash == std::string::npos ? isWord(s) : isWord(s.substr(0, slash)) && isWord(s.substr(slash + 1));
}

bool isProgramFile(const std::string& name) {
    std::string s = name;
    for (const std::string& end : {std::string(".part"), std::string(".img")}) {
        const bool has = s.size() > end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0;
        if (has) s.resize(s.size() - end.size());
        else if (end == ".img") return false;
    }
    if (s.size() < kHexInName + 2 || s[s.size() - kHexInName - 1] != '-') return false;
    const std::string hex = s.substr(s.size() - kHexInName);
    return isId(s.substr(0, s.size() - kHexInName - 1)) && hex.find_first_not_of("0123456789abcdef") == std::string::npos;
}

bool parseProgramList(const std::string& text, ProgramList* out, std::string* err) {
    json::Value v;
    std::string why;
    if (!json::parse(text, &v, &why)) return fail(err, "the programs' list: " + why);
    if (v["format"].asInt() != 1 || !v["programs"].isArray()) return fail(err, "the programs' list has another format");
    ProgramList list;
    std::set<std::string> ids;
    for (const json::Value& e : v["programs"].elements()) {
        Program p;
        p.id = e["id"].asString();
        p.group = e["group"].asString();
        p.folder = e["folder"].asString();
        p.file = e["file"].asString();
        p.sha = e["sha256"].asString();
        const int64_t size = e["size"].asInt();
        // The file's name follows from the id and the hash, so what is written and deleted is a program's.
        if (!isId(p.id) || !isId(p.group) || !isProgramFolder(p.folder) || !isSha256Hex(p.sha) || size <= 0 ||
            p.file != p.id + "-" + p.sha.substr(0, kHexInName) + ".img" || !ids.insert(p.id).second) {
            return fail(err, "the programs' list: entry " + p.id);
        }
        p.size = (uint64_t)size;
        list.programs.push_back(p);
    }
    *out = std::move(list);
    return true;
}

bool programSize(const std::string& games, const Program& p, uint64_t* size) {
    Folder f;
    return f.open(games, folderPath(p.folder), false, nullptr) && f.sizeOf(p.file, size);
}

bool programWhole(const std::string& games, const Program& p) {
    Disk f;
    std::string sha;
    return programThere(games, p) && f.open(games + "/" + folderPath(p.folder) + "/" + p.file, false, nullptr) &&
           f.flush(nullptr) &&   // what the card has, not what is in memory
           hashRange(f, 0, p.size, &sha, nullptr, nullptr) && sha == p.sha;
}

bool copyProgram(const std::string& games, const Program& p, const Disk& from, uint64_t at, const Moved& writing,
                 const Moved& reading, std::string* err) {
    Folder folder;
    std::string why;
    const auto failed = [&](const char* reason) { return fail(err, std::string(reason) + ": " + p.path() + ": " + why); };
    if (!folder.open(games, folderPath(p.folder), true, &why)) return failed("io");
    const std::string part = p.file + ".part";
    const auto copy = [&]() {
        const std::unique_ptr<Disk> f = folder.make(part, &why, 0644);
        if (!f) return failed("io");
        std::vector<uint8_t> buf(kChunk);
        Sha256 sha;
        for (uint64_t done = 0; done < p.size;) {
            const size_t n = (size_t)std::min<uint64_t>(kChunk, p.size - done);
            if (!from.read(at + done, buf.data(), n, &why)) return failed("damaged");
            if (!f->write(done, buf.data(), n, &why)) return failed("io");
            sha.update(buf.data(), n);
            done += n;
            writing(n);
        }
        why = "it is not what the list names";
        if (sha.hex() != p.sha) return failed("damaged");
        std::string back;
        if (!f->flush(&why) || !hashRange(*f, 0, p.size, &back, reading, &why)) return failed("io");
        why = "it reads back different";
        return back == p.sha || failed("readback");
    };
    if (copy() && (folder.rename(part, p.file, &why) || failed("io"))) return true;
    folder.remove(part);
    return false;
}

void cleanPrograms(const std::string& games, const std::vector<const ProgramList*>& inUse, std::set<std::string> folders) {
    if (inUse.empty()) return;
    std::set<std::string> named, listed;
    for (const ProgramList* list : inUse) {
        for (const Program& p : list->programs) named.insert(p.path());
        const std::set<std::string> more = list->folders();
        listed.insert(more.begin(), more.end());
    }
    folders.insert(listed.begin(), listed.end());
    for (const std::string& name : folders) {
        Folder f;
        if (!isProgramFolder(name) || !f.open(games, folderPath(name), false, nullptr)) continue;
        bool gone = false;
        for (const std::string& file : f.names()) {
            if (isProgramFile(file) && !named.count(name + "/" + file)) gone = f.remove(file) || gone;
        }
        if (!gone) continue;
        f.sync(nullptr);
        const std::string path = folderPath(name);
        const size_t slash = path.rfind('/');
        if (!listed.count(name) && f.open(games, path.substr(0, slash), false, nullptr)) f.remove(path.substr(slash + 1));   // when it is empty
    }
}

}  // namespace update
}  // namespace thimsy
