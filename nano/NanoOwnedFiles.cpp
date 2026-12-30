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

// The layer over rust/crates/nano-core/src/owned_files.rs and sha256.rs.

#include "NanoOwnedFiles.h"

#include <optional>
#include <utility>

#include "NanoFfiCall.h"

namespace android {
namespace nanoowned {

template <class W>
static void wire(W& w, MigrationRecord& r) { w(r.id, r.files); }
template <class W>
static void wire(W& w, FileRecord& r) { w(r.file, r.owner, r.keys, r.values, r.sha256); }

bool migrationDone(const std::string& path, const std::string& id, bool* usable) {
    const auto done = nanoffi::call<std::optional<bool>>(nano_ffi_owned_migration_done, path, id);
    if (usable) *usable = done.has_value();
    return done.value_or(true);   // a one-time change is not repeated on a guess
}

bool migrationRecords(const std::string& path, const std::string& prefix, std::vector<MigrationRecord>* out) {
    auto records = nanoffi::call<std::optional<std::vector<MigrationRecord>>>(nano_ffi_owned_migration_records, path, prefix);
    out->clear();
    if (records) *out = std::move(*records);
    return records.has_value();
}

bool migrationFiles(const std::string& path, const std::string& prefix, std::vector<std::string>* out) {
    out->clear();
    std::vector<MigrationRecord> records;
    if (!migrationRecords(path, prefix, &records)) return false;
    for (auto& rec : records)
        for (auto& f : rec.files) out->push_back(std::move(f));
    return true;
}

bool recordMigration(const std::string& path, const std::string& id, const std::vector<std::string>& files,
                     const std::vector<std::string>& superseded) {
    return nanoffi::call<bool>(nano_ffi_owned_record_migration, path, id, files, superseded);
}

bool fileRecord(const std::string& sidecar, const std::string& file, FileRecord* out) {
    auto record = nanoffi::call<std::optional<FileRecord>>(nano_ffi_owned_file_record, sidecar, file);
    if (record) *out = std::move(*record);
    return record.has_value();
}

std::vector<FileRecord> fileRecords(const std::string& sidecar, const std::string& owner) {
    return nanoffi::call<std::vector<FileRecord>>(nano_ffi_owned_file_records, sidecar, owner);
}

bool recordFile(const std::string& sidecar, const FileRecord& r) { return recordFiles(sidecar, {r}); }

bool recordFiles(const std::string& sidecar, const std::vector<FileRecord>& rs) {
    return nanoffi::call<bool>(nano_ffi_owned_record_files, sidecar, rs);
}

bool forgetFile(const std::string& sidecar, const std::string& file) {
    return nanoffi::call<bool>(nano_ffi_owned_forget_file, sidecar, file);
}

bool ownsText(const std::string& sidecar, const std::string& file, const std::string& text) {
    return nanoffi::call<bool>(nano_ffi_owned_owns_text, sidecar, file, text);
}

std::string sha256Hex(const std::string& data) { return nanoffi::call<std::string>(nano_ffi_owned_sha256_hex, data); }

}  // namespace nanoowned
}  // namespace android
