// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
#include "SourceFs.h"

#include <cerrno>
#include <climits>
#include <cstdlib>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "Diag.h"

namespace thimsy {
namespace shaderc {

// ---- Paths --------------------------------------------------------------------------------------

std::string dirName(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) return ".";
    if (slash == 0) return "/";
    return path.substr(0, slash);
}

std::string baseName(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string stemName(const std::string& path) {
    const std::string base = baseName(path);
    const size_t dot = base.find_last_of('.');
    return dot == std::string::npos || dot == 0 ? base : base.substr(0, dot);
}

std::string extLower(const std::string& path) {
    const std::string base = baseName(path);
    const size_t dot = base.find_last_of('.');
    if (dot == std::string::npos || dot == 0) return "";
    std::string ext = base.substr(dot + 1);
    for (char& c : ext)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return ext;
}

std::string joinPath(const std::string& dir, const std::string& rel) {
    if (!rel.empty() && rel[0] == '/') return rel;
    if (dir.empty()) return rel;
    if (dir[dir.size() - 1] == '/') return dir + rel;
    return dir + "/" + rel;
}

std::string normalizePath(const std::string& path) {
    const bool absolute = !path.empty() && path[0] == '/';
    std::vector<std::string> parts;
    size_t pos = 0;
    while (pos <= path.size()) {
        size_t end = path.find('/', pos);
        if (end == std::string::npos) end = path.size();
        const std::string part = path.substr(pos, end - pos);
        if (part.empty() || part == ".") {
            // nothing
        } else if (part == "..") {
            if (!parts.empty() && parts.back() != "..") parts.pop_back();
            else if (!absolute) parts.push_back("..");
        } else {
            parts.push_back(part);
        }
        pos = end + 1;
    }
    std::string out = absolute ? "/" : "";
    for (size_t i = 0; i < parts.size(); i++) {
        if (i > 0) out += "/";
        out += parts[i];
    }
    if (out.empty()) out = ".";
    return out;
}

std::string relativeTo(const std::string& path, const std::string& dir) {
    if (dir.empty()) return path;
    const std::string prefix = dir[dir.size() - 1] == '/' ? dir : dir + "/";
    if (path.compare(0, prefix.size(), prefix) == 0) return path.substr(prefix.size());
    return path;
}

// ---- MemoryFs -----------------------------------------------------------------------------------

void MemoryFs::add(const std::string& path, const std::string& text) {
    Entry e;
    e.text = text;
    e.stamp = mNext++;
    mFiles[normalizePath(path)] = e;
}

std::string MemoryFs::canonical(const std::string& path) const {
    const std::string p = normalizePath(path);
    if (mFiles.count(p)) return p;
    // A folder exists when a file is under it (the allowed roots are folders).
    const std::string prefix = p == "/" ? p : p + "/";
    auto it = mFiles.lower_bound(prefix);
    if (it != mFiles.end() && it->first.compare(0, prefix.size(), prefix) == 0) return p;
    return "";
}

bool MemoryFs::read(const std::string& canonical, std::string* data, FileInfo* info) const {
    auto it = mFiles.find(canonical);
    if (it == mFiles.end()) return false;
    *data = it->second.text;
    info->size = static_cast<int64_t>(it->second.text.size());
    info->mtime_ns = it->second.stamp * 1000000000LL;
    info->ctime_ns = info->mtime_ns;
    return true;
}

// ---- DiskFs -------------------------------------------------------------------------------------

std::string DiskFs::canonical(const std::string& path) const {
    char buf[PATH_MAX];
    if (realpath(path.c_str(), buf) == nullptr) return "";
    return buf;
}

bool DiskFs::read(const std::string& canonical, std::string* data, FileInfo* info) const {
    const int fd = open(canonical.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || static_cast<uint64_t>(st.st_size) > mMax) {
        close(fd);
        return false;
    }
    data->clear();
    data->resize(static_cast<size_t>(st.st_size));
    size_t got = 0;
    while (got < data->size()) {
        const ssize_t n = ::read(fd, &(*data)[got], data->size() - got);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        got += static_cast<size_t>(n);
    }
    close(fd);
    if (got != data->size()) return false;
    info->size = static_cast<int64_t>(st.st_size);
    info->mtime_ns = static_cast<int64_t>(st.st_mtim.tv_sec) * 1000000000LL + st.st_mtim.tv_nsec;
    info->ctime_ns = static_cast<int64_t>(st.st_ctim.tv_sec) * 1000000000LL + st.st_ctim.tv_nsec;
    return true;
}

// ---- Reader -------------------------------------------------------------------------------------

Reader::Reader(const SourceFs& fs, const std::vector<std::string>& roots) : mFs(fs) {
    for (const std::string& r : roots) allowDir(r);
}

void Reader::allowDir(const std::string& dir) {
    const std::string c = mFs.canonical(dir);
    if (c.empty()) return;
    for (const std::string& r : mRoots)
        if (r == c) return;
    mRoots.push_back(c);
}

bool Reader::allowed(const std::string& canonical) const {
    for (const std::string& r : mRoots) {
        if (r == "/") return true;
        if (canonical == r) return true;
        if (canonical.size() > r.size() && canonical.compare(0, r.size(), r) == 0 && canonical[r.size()] == '/') return true;
    }
    return false;
}

std::string Reader::look(const std::string& fromDir, const std::string& path) const {
    const std::string at = normalizePath(joinPath(fromDir, path));
    const std::string c = mFs.canonical(at);
    if (c.empty()) mMissing.insert(at);
    return c;
}

std::string Reader::resolve(const std::string& fromDir, const std::string& path, const std::string& shown) const {
    const std::string c = look(fromDir, path);
    if (c.empty()) return "";
    if (!allowed(c)) parseFail(shown + ": outside the shader folders");
    return c;
}

bool Reader::exists(const std::string& fromDir, const std::string& path) const {
    return !look(fromDir, path).empty();
}

const ReadFile& Reader::read(const std::string& canonical, const std::string& shown) {
    auto it = mIndex.find(canonical);
    if (it != mIndex.end()) return mFiles[it->second];
    if (!allowed(canonical)) parseFail(shown + ": outside the shader folders");
    ReadFile f;
    f.path = canonical;
    if (!mFs.read(canonical, &f.data, &f.info)) parseFail(shown + ": cannot read");
    mIndex[canonical] = mFiles.size();
    mFiles.push_back(std::move(f));
    return mFiles.back();
}

}  // namespace shaderc
}  // namespace thimsy
