// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "UpdateFile.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "Hash.h"

namespace thimsy {
namespace update {
namespace {

constexpr size_t kBlock = 512;
constexpr size_t kMaxManifest = 64 * 1024;
const char* const kImageNames[] = {"uboot", "boot", "root"};

bool preadAll(int fd, void* buf, size_t len, uint64_t off) {
    char* p = static_cast<char*>(buf);
    while (len > 0) {
        const ssize_t n = pread(fd, p, len, (off_t)off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        len -= (size_t)n;
        off += (uint64_t)n;
    }
    return true;
}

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

bool readTar(int fd, uint64_t fileSize, std::vector<TarMember>* out, std::string* err) {
    out->clear();
    uint64_t off = 0;
    uint8_t h[kBlock];
    for (;;) {
        if (off + kBlock > fileSize) return fail(err, "damaged: the archive ends without its end block");
        if (!preadAll(fd, h, kBlock, off)) return fail(err, "damaged: cannot read the archive");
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

const ImageSpec* Manifest::image(const std::string& name) const {
    for (const ImageSpec& i : images) {
        if (i.name == name) return &i;
    }
    return nullptr;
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
    Manifest m;
    if (kv["format"] != "1") return fail(err, "format: manifest format " + kv["format"] + " is not 1");
    m.format = 1;
    m.device = kv["device"];
    m.family = kv["family"];
    m.version = kv["version"];
    m.release = kv["release"];
    m.commit = kv["commit"];
    m.signature = kv.count("signature") ? kv["signature"] : "none";
    if (m.device.empty() || m.family.empty() || m.version.empty()) {
        return fail(err, "format: the manifest names no device, family or version");
    }
    for (const char* name : kImageNames) {
        const std::string pre = std::string("image.") + name + ".";
        const bool any = kv.count(pre + "file") || kv.count(pre + "size") || kv.count(pre + "sha256");
        if (!any) {
            if (strcmp(name, "uboot") == 0) continue;
            return fail(err, std::string("format: the manifest has no ") + name + " image");
        }
        ImageSpec s;
        s.name = name;
        s.member = kv[pre + "file"];
        s.sha256 = kv[pre + "sha256"];
        if (s.member.empty() || !parseSize(kv[pre + "size"], &s.size) || s.size == 0 || !isSha256Hex(s.sha256)) {
            return fail(err, std::string("format: the ") + name + " image's file, size or sha256");
        }
        m.images.push_back(s);
    }
    *out = m;
    return true;
}

bool openUpdateFile(const std::string& path, Manifest* out, std::string* err) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return fail(err, std::string("nofile: ") + strerror(errno));
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return fail(err, "nofile: not a plain file");
    }
    std::vector<TarMember> members;
    bool ok = readTar(fd, (uint64_t)st.st_size, &members, err);
    std::string text;
    if (ok) {
        if (members.empty() || members[0].name != "manifest") {
            ok = fail(err, "format: the first member is not the manifest");
        } else if (members[0].size > kMaxManifest) {
            ok = fail(err, "format: the manifest is too large");
        } else {
            text.resize((size_t)members[0].size);
            if (!text.empty() && !preadAll(fd, &text[0], text.size(), members[0].offset)) {
                ok = fail(err, "damaged: cannot read the manifest");
            }
        }
    }
    close(fd);
    if (!ok) return false;
    Manifest m;
    if (!parseManifest(text, &m, err)) return false;
    for (ImageSpec& s : m.images) {
        const TarMember* found = nullptr;
        for (const TarMember& t : members) {
            if (t.name == s.member) found = &t;
        }
        if (!found) return fail(err, "damaged: no member " + s.member);
        if (found->size != s.size) return fail(err, "damaged: " + s.member + " is not the manifest's size");
        s.offset = found->offset;
    }
    *out = m;
    return true;
}

}  // namespace update
}  // namespace thimsy
