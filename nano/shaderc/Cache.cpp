// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
#include "Cache.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "Diag.h"
#include "shade/ShadeBundle.h"
#include "Version.h"

namespace thimsy {
namespace shaderc {

namespace {

std::string errnoText(const std::string& what) { return "cache: " + what + ": " + strerror(errno); }

bool isKeyName(const std::string& s) { return sb_is_key_(s.data(), s.size()) != 0; }

void writeAll(int fd, const std::string& data, const std::string& path) {
    size_t off = 0;
    while (off < data.size()) {
        const ssize_t n = ::write(fd, data.data() + off, data.size() - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            const std::string msg = errnoText(path);
            close(fd);
            compileFail(msg);
        }
        off += static_cast<size_t>(n);
    }
}

// Writes path (which must not exist), synced to the disk.
void writeNew(const std::string& path, const std::string& data) {
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) compileFail(errnoText(path));
    writeAll(fd, data, path);
    if (fsync(fd) != 0) {
        const std::string msg = errnoText(path);
        close(fd);
        compileFail(msg);
    }
    if (close(fd) != 0) compileFail(errnoText(path));
}

void syncDir(const std::string& dir) {
    const int fd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return;
    fsync(fd);
    close(fd);
}

// rm -r without following links. Best effort.
void removeTree(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR* d = opendir(path.c_str());
        if (d != nullptr) {
            while (struct dirent* e = readdir(d)) {
                const std::string n = e->d_name;
                if (n == "." || n == "..") continue;
                removeTree(path + "/" + n);
            }
            closedir(d);
        }
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}

long long readStamp(const std::string& bundleDir) {
    FILE* f = fopen((bundleDir + "/atime").c_str(), "re");
    if (f != nullptr) {
        long long v = 0;
        const int ok = fscanf(f, "%lld", &v);
        fclose(f);
        if (ok == 1) return v;
    }
    struct stat st;
    if (stat(bundleDir.c_str(), &st) == 0) return static_cast<long long>(st.st_mtime);
    return 0;
}

std::string readSmall(const std::string& path) {
    std::string out;
    FILE* f = fopen(path.c_str(), "re");
    if (f == nullptr) return out;
    char buf[128];
    const size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    out.assign(buf, n);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) out.pop_back();
    return out;
}

// The bundle's file list (ShadeBundle.h): every file but those written again later, the manifest
// last.
std::string filesText(const std::vector<std::pair<std::string, std::string>>& files) {
    std::string out, manifest;
    for (const auto& f : files) {
        if (f.first == "deps" || f.first == "atime") continue;
        char line[SB_FILE_MAX + 32];
        sb_file_format(static_cast<long long>(f.second.size()), f.first.c_str(), line, sizeof(line));
        (f.first == "manifest" ? manifest : out) += line;
    }
    return out + manifest;
}

// sb_file_check over a folder on the disk; ctx is its path.
int fileHasSize(void* ctx, const char* name, long long size) {
    struct stat st;
    return stat((*static_cast<const std::string*>(ctx) + "/" + name).c_str(), &st) == 0 && S_ISREG(st.st_mode) &&
           static_cast<long long>(st.st_size) == size;
}

}  // namespace

std::string cacheKey(const std::deque<ReadFile>& files, const std::string& flags) {
    std::vector<const ReadFile*> sorted;
    for (const ReadFile& f : files) sorted.push_back(&f);
    std::sort(sorted.begin(), sorted.end(), [](const ReadFile* a, const ReadFile* b) { return a->path < b->path; });
    sb_sha256 s;
    sb_sha256_init(&s);
    const std::string head = std::string("thimsy-shaderc ") + THIMSY_SHADERC_VERSION + "\nformat " +
                             std::to_string(SB_FORMAT_LATEST) + "\nflags " + flags + "\n";
    sb_sha256_update(&s, head.data(), head.size());
    for (const ReadFile* f : sorted) {
        const std::string h = f->path + '\0' + std::to_string(f->data.size()) + '\0';
        sb_sha256_update(&s, h.data(), h.size());
        sb_sha256_update(&s, f->data.data(), f->data.size());
    }
    unsigned char d[32];
    sb_sha256_final(&s, d);
    char hex[SB_KEY_HEX + 1];
    sb_digest_hex(d, hex);
    return hex;
}

std::string depsText(const std::deque<ReadFile>& files, const std::set<std::string>& missing) {
    std::string out;
    const auto add = [&out](const std::string& path, const FileInfo& info) {
        sb_dep d;
        memset(&d, 0, sizeof(d));
        d.size = info.size;
        d.mtime_ns = info.mtime_ns;
        d.ctime_ns = info.ctime_ns;
        snprintf(d.path, sizeof(d.path), "%s", path.c_str());
        char line[SB_PATH_MAX + 96];
        sb_dep_format(&d, line, sizeof(line));
        out += line;
    };
    for (const ReadFile& f : files) add(f.path, f.info);
    for (const std::string& path : missing) add(path, FileInfo());  // all 0: sb_dep_absent
    return out;
}

void makeDirs(const std::string& dir) {
    if (dir.empty()) return;
    std::string cur;
    size_t pos = 0;
    while (pos <= dir.size()) {
        size_t end = dir.find('/', pos);
        if (end == std::string::npos) end = dir.size();
        cur = dir.substr(0, end);
        pos = end + 1;
        if (cur.empty()) continue;
        if (mkdir(cur.c_str(), 0755) != 0 && errno != EEXIST) compileFail(errnoText(cur));
    }
}

void writeFileAtomic(const std::string& path, const std::string& data) {
    const std::string tmp = path + ".tmp-" + std::to_string(static_cast<long>(getpid()));
    unlink(tmp.c_str());
    writeNew(tmp, data);
    if (rename(tmp.c_str(), path.c_str()) != 0) {
        const std::string msg = errnoText(path);
        unlink(tmp.c_str());
        compileFail(msg);
    }
}

bool cacheHas(const std::string& cacheDir, const std::string& key) {
    std::string dir = cacheDir + "/" + key;
    FILE* f = fopen((dir + "/" SB_FILES_NAME).c_str(), "re");
    if (f == nullptr) return false;
    std::string text;
    char buf[1024];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    fclose(f);
    return sb_files_ok(text.data(), text.size(), fileHasSize, &dir) != 0;
}

void cachePublish(const std::string& cacheDir, const std::string& key,
                  const std::vector<std::pair<std::string, std::string>>& files) {
    makeDirs(cacheDir);
    const std::string tmp = cacheDir + "/" + key + ".tmp-" + std::to_string(static_cast<long>(getpid()));
    removeTree(tmp);
    if (mkdir(tmp.c_str(), 0755) != 0) compileFail(errnoText(tmp));
    try {
        for (const auto& f : files) writeNew(tmp + "/" + f.first, f.second);
        writeNew(tmp + "/" SB_FILES_NAME, filesText(files));
        syncDir(tmp);
    } catch (...) {
        removeTree(tmp);
        throw;
    }
    const std::string dst = cacheDir + "/" + key;
    int failed = rename(tmp.c_str(), dst.c_str()) == 0 ? 0 : errno;
    if (failed == EEXIST || failed == ENOTEMPTY) {
        // Another shaderc published the same key first: the same bundle, by construction (4.9).
        if (cacheHas(cacheDir, key)) {
            removeTree(tmp);
            return;
        }
        removeTree(dst);  // a damaged one, which this compile was run to replace
        failed = rename(tmp.c_str(), dst.c_str()) == 0 ? 0 : errno;
    }
    if (failed != 0) {
        removeTree(tmp);
        errno = failed;
        compileFail(errnoText(dst));
    }
    syncDir(cacheDir);
}

void cacheRewriteDeps(const std::string& cacheDir, const std::string& key, const std::string& deps) {
    writeFileAtomic(cacheDir + "/" + key + "/deps", deps);
}

void cacheWriteIndex(const std::string& cacheDir, const std::string& presetCanonical, const std::string& key) {
    const std::string dir = cacheDir + "/index";
    makeDirs(dir);
    char name[SB_KEY_HEX + 1];
    sb_path_name(presetCanonical.c_str(), name);
    writeFileAtomic(dir + "/" + name, key + "\n");
}

void cacheStamp(const std::string& cacheDir, const std::string& key) {
    try {
        writeFileAtomic(cacheDir + "/" + key + "/atime", std::to_string(static_cast<long long>(time(nullptr))) + "\n");
    } catch (const ShadercError&) {
        // A stamp that cannot be written only makes the bundle look older to the eviction.
    }
}

void cacheEvict(const std::string& cacheDir, const std::string& keepKey) {
    DIR* d = opendir(cacheDir.c_str());
    if (d == nullptr) return;
    std::vector<std::pair<long long, std::string>> bundles;
    std::vector<std::string> deadTemps;
    while (struct dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (isKeyName(n)) {
            if (n != keepKey) bundles.push_back(std::make_pair(readStamp(cacheDir + "/" + n), n));
            continue;
        }
        // <key>.tmp-<pid> of a shaderc that is gone.
        const size_t t = n.find(".tmp-");
        if (t == SB_KEY_HEX && isKeyName(n.substr(0, t))) {
            const long pid = strtol(n.c_str() + t + 5, nullptr, 10);
            if (pid > 0 && kill(static_cast<pid_t>(pid), 0) != 0 && errno == ESRCH) deadTemps.push_back(n);
        }
    }
    closedir(d);
    for (const std::string& n : deadTemps) removeTree(cacheDir + "/" + n);
    std::sort(bundles.begin(), bundles.end(), [](const std::pair<long long, std::string>& a, const std::pair<long long, std::string>& b) {
        return a.first != b.first ? a.first > b.first : a.second < b.second;
    });
    for (size_t i = static_cast<size_t>(kCacheKeep - 1); i < bundles.size(); i++) removeTree(cacheDir + "/" + bundles[i].second);

    const std::string indexDir = cacheDir + "/index";
    DIR* id = opendir(indexDir.c_str());
    if (id == nullptr) return;
    std::vector<std::string> stale;
    while (struct dirent* e = readdir(id)) {
        const std::string n = e->d_name;
        if (!isKeyName(n)) continue;
        const std::string key = readSmall(indexDir + "/" + n);
        if (!isKeyName(key) || !cacheHas(cacheDir, key)) stale.push_back(n);
    }
    closedir(id);
    for (const std::string& n : stale) unlink((indexDir + "/" + n).c_str());
}

}  // namespace shaderc
}  // namespace thimsy
