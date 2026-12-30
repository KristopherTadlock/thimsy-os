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

// Nano's Rust, as its C++ sees it: one line here for each function that rust/crates/nano-ffi exports, all in one static
// library (libnano_ffi). Android: built before Android's own build and put beside Android.bp (scripts/aosp/system.sh).
// Linux: linux/package/thimsy-rust. tests/rust.sh holds the names to the library's.
//
// A module that is Rust keeps its header and a .cpp file that calls these functions through NanoFfiCall.h. All have one
// form: the arguments and the answer are values written one after another (NanoFfiWire.h), and what each takes and gives
// is in the module's file in rust/crates/nano-ffi/src.
//
// A program that links the library links with --gc-sections: the library calls zlib and libcrypto for some modules, and a
// program without those modules does not have them. Where another of its libraries needs one of the two, GNU's linker
// still wants to see it: then it goes last, after --as-needed.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <atomic>
#include <string>

extern "C" {

// The library's version and the compiler's, "nano-ffi 0.1.0, rustc 1.97.1", as snprintf writes: at most
// `size` bytes at `out` with the closing NUL, and the length of the whole text is returned.
size_t nano_ffi_version(char* out, size_t size);

// Values that the library owns until nano_ffi_free gets them back.
struct NanoFfiAnswer {
    uint8_t* data;
    size_t size;
    size_t room;
};
void nano_ffi_free(NanoFfiAnswer answer);

// What the Rust may ask of its caller while it runs (NanoFfiCall.h's Host). `ask` answers with one nano_ffi_answer.
struct NanoFfiHost {
    void* context;
    void (*ask)(void* context, uint32_t which, const uint8_t* asked, size_t size, void* to);
    const std::atomic<bool>* stopped;
};
void nano_ffi_answer(void* to, const uint8_t* bytes, size_t size);

typedef NanoFfiAnswer (*NanoFfiFunction)(void* self, const NanoFfiHost* host, const uint8_t* data, size_t size);
typedef void* (*NanoFfiNew)(const NanoFfiHost* host, const uint8_t* data, size_t size);
typedef void (*NanoFfiDrop)(void* self);
#define NANO_FFI_CALL(name) NanoFfiAnswer name(void* self, const NanoFfiHost* host, const uint8_t* data, size_t size)
#define NANO_FFI_NEW(name) void* name(const NanoFfiHost* host, const uint8_t* data, size_t size)
#define NANO_FFI_DROP(name) void name(void* self)

// NanoJson.cpp
NANO_FFI_CALL(nano_ffi_json_parse);
NANO_FFI_CALL(nano_ffi_json_serialize);
NANO_FFI_CALL(nano_ffi_json_utf8_text);

// NanoAtomicFile.h
NANO_FFI_CALL(nano_ffi_atomic_write);
NANO_FFI_CALL(nano_ffi_atomic_copy);
NANO_FFI_CALL(nano_ffi_atomic_open_temp);

// NanoSharedFiles.h
NANO_FFI_CALL(nano_ffi_shared_is_private);
NANO_FFI_CALL(nano_ffi_shared_may_lead_to);
NANO_FFI_CALL(nano_ffi_shared_real_path);
NANO_FFI_CALL(nano_ffi_shared_open_folder);
NANO_FFI_CALL(nano_ffi_shared_open_read);
NANO_FFI_CALL(nano_ffi_shared_folder_of);
NANO_FFI_CALL(nano_ffi_shared_create_new);
NANO_FFI_CALL(nano_ffi_shared_may_write_in);
NANO_FFI_CALL(nano_ffi_shared_replace);
NANO_FFI_CALL(nano_ffi_shared_copy);
NANO_FFI_CALL(nano_ffi_shared_move);
NANO_FFI_NEW(nano_ffi_new_file);
NANO_FFI_CALL(nano_ffi_new_file_fd);
NANO_FFI_CALL(nano_ffi_new_file_write);
NANO_FFI_CALL(nano_ffi_new_file_commit);
NANO_FFI_DROP(nano_ffi_new_file_free);

// NanoOwnedFiles.cpp
NANO_FFI_CALL(nano_ffi_owned_migration_done);
NANO_FFI_CALL(nano_ffi_owned_record_migration);
NANO_FFI_CALL(nano_ffi_owned_migration_records);
NANO_FFI_CALL(nano_ffi_owned_file_record);
NANO_FFI_CALL(nano_ffi_owned_file_records);
NANO_FFI_CALL(nano_ffi_owned_record_files);
NANO_FFI_CALL(nano_ffi_owned_forget_file);
NANO_FFI_CALL(nano_ffi_owned_owns_text);
NANO_FFI_CALL(nano_ffi_owned_sha256_hex);

// NanoDigest.h
NANO_FFI_NEW(nano_ffi_digest);
NANO_FFI_CALL(nano_ffi_digest_update);
NANO_FFI_CALL(nano_ffi_digest_finish);
NANO_FFI_DROP(nano_ffi_digest_free);
NANO_FFI_CALL(nano_ffi_digest_hex);
NANO_FFI_CALL(nano_ffi_digest_md5_hex);

// NanoLibraryFile.h and NanoLibraryRead.h
NANO_FFI_CALL(nano_ffi_library_stamp);
NANO_FFI_CALL(nano_ffi_library_write);
NANO_FFI_NEW(nano_ffi_library_read);
NANO_FFI_CALL(nano_ffi_library_read_scan_started);
NANO_FFI_CALL(nano_ffi_library_read_result_in);
NANO_FFI_CALL(nano_ffi_library_read_look_due);
NANO_FFI_DROP(nano_ffi_library_read_free);

}  // extern "C"

static_assert(sizeof(std::atomic<bool>) == 1, "Rust has it as an AtomicBool");

namespace android {
namespace nanoffi {

// What each main logs once at its start, so that a device's log says which Rust it runs.
inline std::string version() {
    char text[96] = {};
    nano_ffi_version(text, sizeof(text));
    return text;
}

}  // namespace nanoffi
}  // namespace android
