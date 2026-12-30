// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "UpdateFile.h"

#include <string.h>

#include <map>
#include <sstream>
#include <utility>

#include "Hash.h"
#include "Programs.h"

namespace thimsy {
namespace update {
namespace {

constexpr size_t kBlock = 512;
constexpr size_t kMaxManifest = 64 * 1024;
constexpr uint64_t kMaxMap = 4u << 20;

// An octal field (NUL or space terminated, leading spaces allowed). False when malformed.
bool octal(const uint8_t* p, size_t len, uint64_t* out) {
    size_t i = 0;
    while (i < len && p[i] == ' ') i++;
    uint64_t v = 0;
    bool any = false;
    for (; i < len && p[i] >= '0' && p[i] <= '7'; i++) {
        if (v > (UINT64_MAX >> 3)) return false;
        v = v << 3 | (uint64_t)(p[i] - '0');
        any = true;
    }
    if (i < len && p[i] != '\0' && p[i] != ' ') return false;
    *out = v;
    return any;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) b--;
    return s.substr(a, b - a);
}

bool parseSize(const std::string& s, uint64_t* out) {
    if (s.empty() || s.size() > 19) return false;
    uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (uint64_t)(c - '0');
    }
    *out = v;
    return true;
}

bool fail(std::string* err, const std::string& why) {
    if (err) *err = why;
    return false;
}

}  // namespace

bool readTar(const Disk& file, std::vector<TarMember>* out, std::string* err) {
    out->clear();
    const uint64_t fileSize = file.size();
    uint64_t off = 0;
    uint8_t h[kBlock];
    for (;;) {
        if (off + kBlock > fileSize) return fail(err, "damaged: the archive ends without its end block");
        if (!file.read(off, h, kBlock, nullptr)) return fail(err, "damaged: cannot read the archive");
        bool zero = true;
        for (uint8_t b : h) {
            if (b) {
                zero = false;
                break;
            }
        }
        if (zero) return !out->empty() || fail(err, "damaged: an empty archive");
        uint64_t sum = 0, want = 0;
        for (size_t i = 0; i < kBlock; i++) sum += (i >= 148 && i < 156) ? (uint64_t)' ' : h[i];
        if (!octal(h + 148, 8, &want) || want != sum) return fail(err, "damaged: a header fails its checksum");
        if (memcmp(h + 257, "ustar", 5) != 0) return fail(err, "format: not a ustar archive");
        const char type = (char)h[156];
        uint64_t size = 0;
        if (!octal(h + 124, 12, &size)) return fail(err, "damaged: a member's size");
        std::string name((const char*)h, strnlen((const char*)h, 100));
        const std::string prefix((const char*)h + 345, strnlen((const char*)h + 345, 155));
        if (!prefix.empty()) name = prefix + "/" + name;
        if (type != '0' && type != '\0') return fail(err, "format: member " + name + " is not a plain file");
        TarMember m;
        m.name = name;
        m.offset = off + kBlock;
        m.size = size;
        if (m.offset > fileSize || size > fileSize - m.offset) return fail(err, "damaged: the archive is cut short");
        for (const TarMember& o : *out) {
            if (o.name == name) return fail(err, "format: member " + name + " is there twice");
        }
        out->push_back(m);
        off = m.offset + (size + kBlock - 1) / kBlock * kBlock;
    }
}

bool parseManifest(const std::string& text, Manifest* out, std::string* err) {
    std::map<std::string, std::string> kv;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        const std::string line = trim(text.substr(pos, nl - pos));
        pos = nl + 1;
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos || eq == 0) return fail(err, "format: a manifest line without key=value");
        const std::string key = trim(line.substr(0, eq));
        if (kv.count(key)) return fail(err, "format: manifest key " + key + " twice");
        kv[key] = trim(line.substr(eq + 1));
    }
    if (kv["format"] == "1") return fail(err, "layout: an update for cards with two copies of the system");
    if (kv["format"] != "2") return fail(err, "format: manifest format " + kv["format"] + " is not 2");
    std::istringstream needs(kv["needs"]);
    bool programs = false;
    for (std::string word; needs >> word;) {
        if (word != "programs") return fail(err, "needs: the update needs " + word + ", which this updater does not know");
        programs = true;
    }
    Manifest m;
    if (kv["kind"] != "step" && kv["kind"] != "whole") return fail(err, "format: a kind that is neither step nor whole");
    m.whole = kv["kind"] == "whole";
    m.layout = kv["layout"];
    m.device = kv["device"];
    m.family = kv["family"];
    m.version = kv["version"];
    m.release = kv["release"];
    m.commit = kv["commit"];
    m.signature = kv.count("signature") ? kv["signature"] : "none";
    if (m.layout.empty() || m.device.empty() || m.family.empty() || m.version.empty()) {
        return fail(err, "format: the manifest names no layout, device, family or version");
    }
    uint64_t loader = 0;
    if (kv.count("loader") && (!parseSize(kv["loader"], &loader) || loader > 0xffff)) return fail(err, "format: the loader's number");
    m.loader = (uint32_t)loader;
    auto image = [&](const std::string& name, uint64_t* size, std::string* sha) {
        *sha = kv[name + ".sha256"];
        if (parseSize(kv[name + ".size"], size) && *size > 0 && isSha256Hex(*sha)) return true;
        return fail(err, "format: " + name + "'s size or sha256");
    };
    if (!image("root", &m.rootSize, &m.rootSha) || !image("boot", &m.bootSize, &m.bootSha)) return false;
    m.mapSha = kv["root.map.sha256"];
    m.blocksSha = kv["root.blocks.sha256"];
    if (!isSha256Hex(m.mapSha) || !isSha256Hex(m.blocksSha)) return fail(err, "format: the block map's or the blocks' sha256");
    if (!m.whole) {
        m.fromVersion = kv["from.version"];
        if (m.fromVersion.empty()) return fail(err, "format: a step that names no version it starts from");
        if (!image("from.root", &m.fromSize, &m.fromSha)) return false;
    }
    if (programs && !image("programs", &m.programsSize, &m.programsSha)) return false;
    if (m.programsSize > kMaxProgramList) return fail(err, "format: the programs' list is too large");
    constexpr uint64_t kMostBytes = 1ull << 40;
    if (m.rootSize % kBlockBytes || m.fromSize % kBlockBytes || m.rootSize > kMostBytes || m.fromSize > kMostBytes) {
        return fail(err, "format: a system that is no whole number of blocks");
    }
    *out = m;
    return true;
}

const TarMember* UpdateFile::program(const std::string& path, uint64_t size) const {
    for (const TarMember& t : programs) {
        if (t.name == path && t.size == size) return &t;
    }
    return nullptr;
}

bool openUpdateFile(const std::string& path, UpdateFile* out, std::string* err) {
    std::unique_ptr<Disk> file(new Disk);
    std::string why;
    if (!file->open(path, false, &why)) return fail(err, "nofile: " + why);
    return openUpdateFile(std::move(file), out, err);
}

bool openUpdateFile(std::unique_ptr<Disk> file, UpdateFile* out, std::string* err) {
    UpdateFile u;
    u.path = file->path();
    std::vector<TarMember> members;
    if (!readTar(*file, &members, err)) return false;
    auto whole = [&](const TarMember& t, std::vector<uint8_t>* bytes) {
        bytes->resize((size_t)t.size);
        return bytes->empty() || file->read(t.offset, bytes->data(), bytes->size(), nullptr);
    };
    if (members[0].name != "manifest") return fail(err, "format: the first member is not the manifest");
    if (members[0].size > kMaxManifest) return fail(err, "format: the manifest is too large");
    std::vector<uint8_t> text;
    if (!whole(members[0], &text)) return fail(err, "damaged: cannot read the manifest");
    if (!parseManifest(std::string(text.begin(), text.end()), &u.m, err)) return false;
    const TarMember *map = nullptr, *blocks = nullptr, *list = nullptr;
    const std::string programs = "programs/";
    for (const TarMember& t : members) {
        if (t.name == "root.map") map = &t;
        if (t.name == "root.blocks") blocks = &t;
        if (t.name == "programs.json") list = &t;
        if (t.name.compare(0, programs.size(), programs) == 0) {
            u.programs.push_back(t);
            u.programs.back().name = t.name.substr(programs.size());
        }
        if (t.name == "boot.img") {
            u.hasBoot = true;
            u.bootOffset = t.offset;
            if (t.size != u.m.bootSize) return fail(err, "damaged: boot.img is not the manifest's size");
        }
    }
    if (!map || !blocks || (u.m.whole && !u.hasBoot)) return fail(err, "damaged: a member is missing");
    if (map->size > kMaxMap || blocks->size % kBlockBytes || blocks->size > u.m.rootSize) return fail(err, "damaged: a member's size");
    std::vector<uint8_t> bytes;
    if (!whole(*map, &bytes) || sha256Hex(bytes.data(), bytes.size()) != u.m.mapSha) {
        return fail(err, "damaged: the block map does not match its SHA-256");
    }
    if (u.m.programsSize) {
        if (!list || list->size != u.m.programsSize || !whole(*list, &text) || sha256Hex(text.data(), text.size()) != u.m.programsSha) {
            return fail(err, "damaged: the programs' list does not match its SHA-256");
        }
        u.programList.assign(text.begin(), text.end());
    }
    u.blocksOffset = blocks->offset;
    u.blocksBytes = blocks->size;
    if (!decodeMap(bytes, blocksOf(u.m.rootSize), blocksOf(u.m.fromSize), blocksOf(blocks->size), &u.map, err)) return false;
    u.file = std::move(file);
    *out = std::move(u);
    return true;
}

}  // namespace update
}  // namespace thimsy
