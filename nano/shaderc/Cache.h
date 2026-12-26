// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// The bundle cache (docs/linux/slang-global-shaders.md 4.9): the key, the atomic publish, the
// index, the deps file, the use stamps and the eviction. thimsy-shaderc is the only writer of the
// cache on both builds (Linux: user nano; Android: its own uid), so it also keeps the index and
// evicts; the launch policy only reads (ShadeCompile.h, SHADER-CUSTOM).
#ifndef THIMSY_SHADERC_CACHE_H
#define THIMSY_SHADERC_CACHE_H

#include <deque>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "SourceFs.h"

namespace thimsy {
namespace shaderc {

// How many bundles are kept (4.9's guess). Built-in bundles live in the image, not here.
const int kCacheKeep = 8;

// The key: the first 32 hex digits of sha256(shaderc's version, the bundle format, the flags, and
// the canonical path, size and contents of every file read, in path order).
std::string cacheKey(const std::deque<ReadFile>& files, const std::string& flags);

// The deps file's text: one sb_dep line per file read, then one per path that was looked for and not
// there (ShadeBundle.h's sb_dep_absent).
std::string depsText(const std::deque<ReadFile>& files, const std::set<std::string>& missing);

// Whether <cache>/<key> is a whole bundle: every file its file list names is there with its size
// (ShadeBundle.h's sb_files_ok). False for one the card has damaged.
bool cacheHas(const std::string& cacheDir, const std::string& key);

// Writes the bundle and its file list into <cache>/<key>.tmp-<pid>/ and renames that to
// <cache>/<key>/. When the rename finds the key already published (another shaderc, the same bytes by
// construction), the temporary folder is removed and that counts as success; a damaged bundle there
// is replaced. Throws compile_fail on an I/O error.
void cachePublish(const std::string& cacheDir, const std::string& key,
                  const std::vector<std::pair<std::string, std::string>>& files);

// Rewrites a published bundle's deps file (a rerun whose hash matched, 4.9) by atomic rename.
void cacheRewriteDeps(const std::string& cacheDir, const std::string& key, const std::string& deps);

// <cache>/index/<sb_path_name(preset)>: one line naming the preset's current key.
void cacheWriteIndex(const std::string& cacheDir, const std::string& presetCanonical, const std::string& key);

// <cache>/<key>/atime: the use stamp (seconds), since SD cards are mounted noatime.
void cacheStamp(const std::string& cacheDir, const std::string& key);

// Keeps the kCacheKeep most recently stamped bundles (keepKey always), removes the rest and the
// index entries that name them, and removes temporary folders whose writer is gone. Best effort:
// an error here never fails a compile.
void cacheEvict(const std::string& cacheDir, const std::string& keepKey);

// Writes a file by a temporary name and rename(2), so a reader never sees a partial file. Throws
// compile_fail on an I/O error.
void writeFileAtomic(const std::string& path, const std::string& data);

// mkdir -p, mode 0755.
void makeDirs(const std::string& dir);

}  // namespace shaderc
}  // namespace thimsy

#endif  // THIMSY_SHADERC_CACHE_H
