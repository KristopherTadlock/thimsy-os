/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Linux's RAR reader for .cbr comic book manuals (NanoArchive.h, nanoarc::rar; OA-42, CU-PDF), on
// libarchive (BSD-2-Clause), which reads RAR 4 and RAR 5. Built only with NANO_FEATURE_ARCHIVE_RAR,
// which cmake/features.d/pdf.cmake defines with NANO_WITH_PDF on the Linux platform; without it this
// file compiles to nothing and NanoArchive.cpp refuses RAR, as Android does.
//
// libarchive reads an archive as a stream: no entry can be reached without reading past the ones
// before it. So open() lists the entries in one pass and closes the stream; load() reopens it the
// first time and then reads forward, skipping entries, and reopens only to go back. Page turns go
// forward mostly, and the viewer keeps the pages around the current one (NanoMenuPdf.cpp), so a
// solid RAR is decoded from its start only on a turn back past them. Only the RAR 4 and RAR 5
// readers are enabled: a .cbr that is really a zip or a 7z never reaches here (the viewer reads by
// content, NanoManual.h), and nothing else of libarchive is exposed to a manual.
//
// Limits, for 1 GB devices: at most kMaxItems entries with names of at most kMaxNameBytes; an entry
// is read only up to its listed size (Corrupt past it). libarchive keeps RAR's dictionary window
// itself and takes no memory limit; its RAR 5 reader refused dictionaries over 64 MiB when the
// research read it (docs/linux/research/archive-and-manuals.md 4.1), so a read costs about twice the
// dictionary at most (TODO Phase 0, CU-PDF-7: Nano's RSS on a 1 GB unit with a solid RAR 5 manual,
// and the cap in the libarchive version Buildroot pins).

#ifdef NANO_FEATURE_ARCHIVE_RAR

#define LOG_TAG "ThimsyRar"

#include "NanoArchive.h"

#include <archive.h>
#include <archive_entry.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <vector>

#include <log/log.h>

namespace nanoarc {
namespace rar {

namespace {

constexpr size_t kMaxItems = 65536;
constexpr size_t kMaxNameBytes = 4096;
constexpr size_t kBlockBytes = 64 * 1024;   // libarchive's read size from the file
constexpr size_t kChunkBytes = 64 * 1024;   // one archive_read_data call

struct archive* openStream(const std::string& path) {
    struct archive* a = archive_read_new();
    if (!a) return nullptr;
    archive_read_support_format_rar(a);
    archive_read_support_format_rar5(a);
    if (archive_read_open_filename(a, path.c_str(), kBlockBytes) != ARCHIVE_OK) {
        ALOGW("%s: %s", path.c_str(), archive_error_string(a) ? archive_error_string(a) : "can't be opened");
        archive_read_free(a);
        return nullptr;
    }
    return a;
}

// A header read: OK and WARN give an entry, EOF ends the list, anything else is a failure.
bool headerOk(int r) { return r == ARCHIVE_OK || r == ARCHIVE_WARN; }

bool stopped(const std::atomic<bool>* stop) { return stop && stop->load(std::memory_order_relaxed); }

}  // namespace

struct Reader {
    std::string path;
    std::vector<Item> items;
    struct archive* stream = nullptr;   // positioned before entry `next`, or null
    size_t next = 0;
    const std::atomic<bool>* stop = nullptr;
};

Reader* open(const std::string& path, std::vector<Item>* items, Err* err, const std::atomic<bool>* stop) {
    items->clear();
    *err = Err::None;
    struct archive* a = openStream(path);
    if (!a) {
        *err = Err::Open;
        return nullptr;
    }
    std::vector<Item> list;
    struct archive_entry* e = nullptr;
    int r = ARCHIVE_OK;
    while (headerOk(r = archive_read_next_header(a, &e))) {
        if (stopped(stop)) {
            *err = Err::Cancelled;
            break;
        }
        if (list.size() >= kMaxItems) {
            ALOGW("%s: over %zu entries, not read", path.c_str(), kMaxItems);
            *err = Err::TooBig;
            break;
        }
        Item it;
        const char* name = archive_entry_pathname_utf8(e);
        if (!name) name = archive_entry_pathname(e);
        it.name = name ? name : "";
        if (it.name.size() > kMaxNameBytes) it.name.clear();   // NanoArchive leaves an empty name out
        const mode_t type = archive_entry_filetype(e);
        it.isDir = type == AE_IFDIR;
        it.isLink = !it.isDir && (type != AE_IFREG || archive_entry_hardlink(e) != nullptr);
        it.encrypted = archive_entry_is_encrypted(e) != 0;
        if (archive_entry_size_is_set(e)) it.size = (uint64_t)std::max<la_int64_t>(0, archive_entry_size(e));
        else if (!it.isDir && !it.isLink) it.unsupported = true;
        list.push_back(std::move(it));
        // Headers only: the data is skipped (a solid RAR still decodes it to move on).
        if (archive_read_data_skip(a) != ARCHIVE_OK) {
            r = ARCHIVE_FATAL;
            break;
        }
    }
    if (*err == Err::None && r != ARCHIVE_EOF) {
        // A RAR 5 with encrypted headers fails on its first header.
        *err = archive_read_has_encrypted_entries(a) > 0 ? Err::Encrypted : Err::Corrupt;
        ALOGW("%s: %s", path.c_str(), archive_error_string(a) ? archive_error_string(a) : "damaged");
    }
    archive_read_free(a);
    if (*err != Err::None) return nullptr;
    Reader* rd = new Reader();
    rd->path = path;
    rd->items = list;
    rd->stop = stop;
    *items = std::move(list);
    return rd;
}

Err load(Reader* r, size_t index, uint64_t size, std::vector<uint8_t>* out) {
    out->clear();
    if (!r || index >= r->items.size()) return Err::Open;
    const Item& want = r->items[index];
    if (want.isDir || want.isLink) return Err::Open;
    if (want.encrypted) return Err::Encrypted;
    if (want.unsupported) return Err::Method;
    if (size != want.size) return Err::Corrupt;
    // Back, or the first read: from the start again.
    if (!r->stream || index < r->next) {
        if (r->stream) archive_read_free(r->stream);
        r->stream = openStream(r->path);
        r->next = 0;
        if (!r->stream) return Err::Open;
    }
    struct archive_entry* e = nullptr;
    while (r->next <= index) {
        if (!headerOk(archive_read_next_header(r->stream, &e))) {
            archive_read_free(r->stream);
            r->stream = nullptr;
            return Err::Corrupt;
        }
        if (r->next++ == index) break;
        const bool stop = stopped(r->stop);
        if (stop || archive_read_data_skip(r->stream) != ARCHIVE_OK) {
            archive_read_free(r->stream);
            r->stream = nullptr;
            return stop ? Err::Cancelled : Err::Corrupt;
        }
    }
    // The archive changed under us if the entry at this place is not the one listed.
    const char* name = archive_entry_pathname_utf8(e);
    if (!name) name = archive_entry_pathname(e);
    if (!name || want.name != name) {
        archive_read_free(r->stream);
        r->stream = nullptr;
        return Err::Corrupt;
    }
    out->reserve((size_t)size);
    std::vector<uint8_t> chunk(kChunkBytes);
    for (;;) {
        const la_ssize_t n = archive_read_data(r->stream, chunk.data(), chunk.size());
        if (n == 0) break;
        if (n < 0) {
            ALOGW("%s: %s: %s", r->path.c_str(), want.name.c_str(),
                  archive_error_string(r->stream) ? archive_error_string(r->stream) : "read failed");
            // The stream can't be trusted past a failed entry: the next read starts again.
            archive_read_free(r->stream);
            r->stream = nullptr;
            out->clear();
            return archive_entry_is_data_encrypted(e) ? Err::Encrypted : Err::Corrupt;
        }
        if ((uint64_t)n > size - out->size()) {   // more than it listed: never kept
            archive_read_free(r->stream);
            r->stream = nullptr;
            out->clear();
            return Err::Corrupt;
        }
        out->insert(out->end(), chunk.data(), chunk.data() + n);
    }
    if (out->size() != size) {
        out->clear();
        return Err::Corrupt;
    }
    return Err::None;
}

void close(Reader* r) {
    if (!r) return;
    if (r->stream) archive_read_free(r->stream);
    delete r;
}

}  // namespace rar
}  // namespace nanoarc

#endif  // NANO_FEATURE_ARCHIVE_RAR
