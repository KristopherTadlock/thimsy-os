// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// Where thimsy-shaderc's files come from. The front end (the preset reader and the text pass) reads
// only through a SourceFs, so its tests feed it an in-memory map of path to text (MemoryFs) with
// no mocks (slang-global-shaders.md 12.1), and the tool reads the disk (DiskFs). Reader adds the
// rules of 4.3 (allowed roots, checked after realpath) and records every file read, in order, for
// the cache key and the deps file, and every path looked for in vain, for the deps file (4.9).
#ifndef THIMSY_SHADERC_SOURCEFS_H
#define THIMSY_SHADERC_SOURCEFS_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace thimsy {
namespace shaderc {

// ---- Paths (lexical, '/'-separated, as on the device) -------------------------------------------

std::string dirName(const std::string& path);   // "/a/b/c.slang" -> "/a/b"; "/c" -> "/"
std::string baseName(const std::string& path);  // "/a/b/c.slang" -> "c.slang"
std::string stemName(const std::string& path);  // "/a/b/c.slang" -> "c"
std::string extLower(const std::string& path);  // "/a/b/C.SlangP" -> "slangp"; "" without one
// dir joined with rel; rel itself when it is absolute.
std::string joinPath(const std::string& dir, const std::string& rel);
// "." and ".." and repeated slashes folded, lexically. An absolute path stays at or under "/".
std::string normalizePath(const std::string& path);
// path relative to dir when it is under it ("crt/a.slang"), else path unchanged.
std::string relativeTo(const std::string& path, const std::string& dir);

// ---- Sources ------------------------------------------------------------------------------------

struct FileInfo {
    int64_t size = 0;
    int64_t mtime_ns = 0;
    int64_t ctime_ns = 0;
};

class SourceFs {
public:
    virtual ~SourceFs() = default;
    // The canonical path (realpath on the disk) of an absolute path, or "" when it does not exist.
    virtual std::string canonical(const std::string& path) const = 0;
    // Reads a canonical path. False when it cannot be read or is not a regular file.
    virtual bool read(const std::string& canonical, std::string* data, FileInfo* info) const = 0;
};

// Files in memory. Paths are canonical by lexical normalisation (there are no links). Each file's
// mtime is the order it was added in, so two fixtures never look the same to the deps check.
class MemoryFs final : public SourceFs {
public:
    void add(const std::string& path, const std::string& text);
    std::string canonical(const std::string& path) const override;
    bool read(const std::string& canonical, std::string* data, FileInfo* info) const override;

private:
    struct Entry {
        std::string text;
        int64_t stamp;
    };
    std::map<std::string, Entry> mFiles;
    int64_t mNext = 1;
};

// The disk. maxFileBytes bounds every read (a LUT or a source larger than that is refused).
class DiskFs final : public SourceFs {
public:
    explicit DiskFs(size_t maxFileBytes) : mMax(maxFileBytes) {}
    std::string canonical(const std::string& path) const override;
    bool read(const std::string& canonical, std::string* data, FileInfo* info) const override;

private:
    size_t mMax;
};

// ---- The reader ---------------------------------------------------------------------------------

struct ReadFile {
    std::string path;  // canonical
    std::string data;
    FileInfo info;
};

class Reader {
public:
    // roots: the allowed folders (4.3); each is made canonical, and a missing one is dropped.
    Reader(const SourceFs& fs, const std::vector<std::string>& roots);

    // Adds a folder to the allowed roots (the preset's own folder).
    void allowDir(const std::string& dir);

    // The canonical path of `path` as written in a file of folder fromDir (absolute, or relative to
    // fromDir), or "" when nothing is there. A path that exists outside the roots is parse_fail,
    // reason "<shown>: outside the shader folders".
    std::string resolve(const std::string& fromDir, const std::string& path, const std::string& shown) const;

    // Whether `path` (absolute, or relative to fromDir) exists, without the roots check: the
    // wildcard rule's "used only if it exists" (2.1).
    bool exists(const std::string& fromDir, const std::string& path) const;

    // Reads a canonical path that resolve returned, once; later calls return the same text. A read
    // failure is parse_fail, reason "<shown>: cannot read".
    const ReadFile& read(const std::string& canonical, const std::string& shown);

    // Every file read, in the order of the first read. A deque, so the references read() returns
    // stay valid while more files are read.
    const std::deque<ReadFile>& files() const { return mFiles; }
    // Every path resolve and exists found nothing at, absolute: an optional include, a wildcard's
    // path, a #reference that brings values. A file that is put there later changes the outcome.
    const std::set<std::string>& missing() const { return mMissing; }
    const SourceFs& fs() const { return mFs; }

private:
    bool allowed(const std::string& canonical) const;
    // The canonical path of what is at path, "" (and path recorded as missing) when nothing is.
    std::string look(const std::string& fromDir, const std::string& path) const;

    const SourceFs& mFs;
    std::vector<std::string> mRoots;
    std::deque<ReadFile> mFiles;
    std::map<std::string, size_t> mIndex;
    mutable std::set<std::string> mMissing;  // a record of the looks, which are const
};

}  // namespace shaderc
}  // namespace thimsy

#endif  // THIMSY_SHADERC_SOURCEFS_H
