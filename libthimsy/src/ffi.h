// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The C interface between libthimsy's headers and its code, which is Rust (rust/crates/thimsy-ffi has what each function
// does and what it relies on; rust/crates/thimsy-base is the code). Only the .cpp files beside this one use it, and
// tests/rust.sh holds the names to the library's.
//
// Text is borrowed in both directions, for the call alone. What Rust gives out goes through a callback, with a context
// of the caller's, so neither side frees the other's memory. No callback may throw.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

struct ThimsyText {
    const char* data;
    size_t size;
};
using ThimsyGive = void (*)(void* context, ThimsyText text);

// ---- JSON ----
enum ThimsyJsonKind : uint32_t {
    kThimsyNull, kThimsyBool, kThimsyInt, kThimsyFloat, kThimsyString,
    kThimsyKey, kThimsyBeginArray, kThimsyEndArray, kThimsyBeginObject, kThimsyEndObject,
};
struct ThimsyJsonPiece {
    ThimsyJsonKind kind;
    ThimsyText text;
    int64_t integer;
    double number;
};
struct ThimsyJsonWriter;

// ---- uevents and the watcher ----
struct ThimsyUevent {
    ThimsyText action;
    ThimsyText devpath;
    int32_t major;
    int32_t minor;
    uint64_t seqnum;
};
struct ThimsyInotify;
using ThimsyTakeEvent = void (*)(void* context, ThimsyText dir, ThimsyText name, uint32_t what);

// ---- the store ----
struct ThimsyStore;
using ThimsyTakePair = void (*)(void* context, ThimsyText key, ThimsyText value);
using ThimsyFree = void (*)(void* context);
struct ThimsyWatcherCalls {
    bool (*addDir)(void* context, ThimsyText dir);
    bool (*wait)(void* context, int32_t timeoutMs, ThimsyTakeEvent take, void* events);
    void (*wake)(void* context);
    ThimsyFree free;
};

// ---- the display's calls ----
struct ThimsyKmsCalls {
    int fd;
    int (*call)(void* context, int fd, unsigned long request, void* arg);
    void* context;
    ThimsyGive error;
    void* errorContext;
};
struct ThimsyIds {
    const uint32_t* data;
    size_t count;
};
using ThimsyTakeIds = void (*)(void* context, ThimsyIds ids);
struct ThimsyKmsConnector {
    uint32_t id;
    bool connected;
    ThimsyText name;
    ThimsyIds crtcs;
};
struct ThimsyKmsPlane {
    uint32_t id;
    uint32_t type;
    ThimsyIds crtcs;
};
struct ThimsyKmsCard {
    ThimsyIds crtcs;
    const ThimsyKmsConnector* connectors;
    size_t connectorCount;
    const ThimsyKmsPlane* planes;
    size_t planeCount;
};
struct ThimsyKmsLease {
    ThimsyText connector;
    uint32_t connectorId;
    uint32_t crtcId;
    ThimsyIds planes;
};
struct ThimsyKmsMode {
    uint32_t width;
    uint32_t height;
    uint32_t refreshHz;
    bool preferred;
    bool interlaced;
    ThimsyText info;
};

extern "C" {

bool thimsy_json_parse(ThimsyText text, bool anyBytes, void (*take)(void* context, const ThimsyJsonPiece* piece),
                       void* context, ThimsyGive error, void* errorContext);
ThimsyJsonWriter* thimsy_json_writer_new(int32_t indent, bool asciiOnly);
void thimsy_json_writer_put(ThimsyJsonWriter* writer, const ThimsyJsonPiece* piece);
void thimsy_json_writer_finish(ThimsyJsonWriter* writer, ThimsyGive out, void* context);

int32_t thimsy_file_write(ThimsyText path, ThimsyText data, uint32_t mode, bool durable, bool keepOwner, ThimsyGive error,
                          void* context);
int32_t thimsy_file_read(ThimsyText path, bool regular, uint64_t max, ThimsyGive out, void* context);
void thimsy_file_temp_prefix(ThimsyText path, ThimsyGive out, void* context);
void thimsy_file_remove_stale_temps(ThimsyText path);
int32_t thimsy_make_dirs(ThimsyText dir, uint32_t mode);
void thimsy_file_set_test_hook(void (*hook)(const char* temp));

bool thimsy_uevent_parse(ThimsyText message, void (*take)(void* context, const ThimsyUevent* event), ThimsyTakePair pair,
                         ThimsyGive error, void* context);

ThimsyInotify* thimsy_inotify_new();
void thimsy_inotify_free(ThimsyInotify* watcher);
bool thimsy_inotify_add_dir(const ThimsyInotify* watcher, ThimsyText dir);
bool thimsy_inotify_wait(const ThimsyInotify* watcher, int32_t timeoutMs, ThimsyTakeEvent take, void* context);
void thimsy_inotify_wake(const ThimsyInotify* watcher);

ThimsyStore* thimsy_store_open(ThimsyText persistFile, ThimsyText runDir, ThimsyGive runDirUsed, void* usedContext,
                               ThimsyGive error, void* errorContext);
void thimsy_store_free(ThimsyStore* store);
bool thimsy_store_get(const ThimsyStore* store, ThimsyText key, ThimsyGive out, void* context);
int32_t thimsy_store_set(const ThimsyStore* store, ThimsyText key, ThimsyText value);
int32_t thimsy_store_set_defaults(const ThimsyStore* store, const ThimsyText* keys, const ThimsyText* values, size_t count,
                                  ThimsyGive added, void* context);
void thimsy_store_list(const ThimsyStore* store, ThimsyText prefix, ThimsyTakePair take, void* context);
uint32_t thimsy_store_serial(const ThimsyStore* store, ThimsyText key);
bool thimsy_store_wait_change(const ThimsyStore* store, ThimsyText key, uint32_t old, int32_t timeoutMs);
int32_t thimsy_store_add_observer(const ThimsyStore* store, ThimsyText keyOrPrefix, ThimsyTakePair observer, void* context,
                                  ThimsyFree free);
void thimsy_store_remove_observer(const ThimsyStore* store, int32_t id);
bool thimsy_store_start_watching(const ThimsyStore* store, const ThimsyWatcherCalls* calls, void* context);
void thimsy_store_stop_watching(const ThimsyStore* store);
bool thimsy_store_watching(const ThimsyStore* store);
bool thimsy_store_seal(const ThimsyStore* store);
bool thimsy_store_sealed(const ThimsyStore* store);
bool thimsy_key_valid(ThimsyText key);
bool thimsy_key_secret(ThimsyText key);
uint32_t thimsy_key_run_mode(ThimsyText key);
void thimsy_value_escape(ThimsyText value, ThimsyGive out, void* context);
void thimsy_value_unescape(ThimsyText text, ThimsyGive out, void* context);
void thimsy_value_redact(ThimsyText key, ThimsyText value, ThimsyGive out, void* context);

int thimsy_kms_ioctl(int fd, unsigned long request, void* arg);
const char* thimsy_kms_connector_type_name(uint32_t type);
int32_t thimsy_kms_read_card(const ThimsyKmsCalls* calls, void (*take)(void* context, const ThimsyKmsCard* card),
                             void* context);
bool thimsy_kms_plan_leases(const ThimsyKmsCard* card, const ThimsyText* names, size_t nameCount,
                            void (*take)(void* context, const ThimsyKmsLease* lease), void* context, ThimsyGive error,
                            void* errorContext);
uint32_t thimsy_kms_free_crtc(const ThimsyKmsCard* card, ThimsyText connector, ThimsyIds taken, ThimsyGive error,
                              void* errorContext);
int32_t thimsy_kms_read_modes(const ThimsyKmsCalls* calls, uint32_t connector, bool probe,
                              void (*take)(void* context, const ThimsyKmsMode* mode), void* context);
int32_t thimsy_kms_crtc_lit(const ThimsyKmsCalls* calls, uint32_t crtc, bool* lit);
int32_t thimsy_kms_set_crtc(const ThimsyKmsCalls* calls, uint32_t crtc, uint32_t connector, uint32_t fb, ThimsyText mode);
int32_t thimsy_kms_crtc_off(const ThimsyKmsCalls* calls, uint32_t crtc);
int32_t thimsy_kms_remove_fb(const ThimsyKmsCalls* calls, uint32_t fb);
int32_t thimsy_kms_set_master(const ThimsyKmsCalls* calls);
int32_t thimsy_kms_drop_master(const ThimsyKmsCalls* calls);
int32_t thimsy_kms_revoke_lease(const ThimsyKmsCalls* calls, uint32_t lessee);
int32_t thimsy_kms_page_flip(const ThimsyKmsCalls* calls, uint32_t crtc, uint32_t fb);
int32_t thimsy_kms_upright_planes(const ThimsyKmsCalls* calls, ThimsyTakeIds take, void* context);
int32_t thimsy_kms_overlay_planes_off(const ThimsyKmsCalls* calls, ThimsyTakeIds take, void* context);
int32_t thimsy_kms_create_lease(const ThimsyKmsCalls* calls, ThimsyIds objects, int* fd, uint32_t* lessee);

}  // extern "C"

namespace thimsy {
namespace ffi {

inline ThimsyText text(std::string_view s) { return {s.data(), s.size()}; }
inline std::string_view view(ThimsyText t) { return {t.data, t.size}; }

// A ThimsyGive whose context is a std::string*, which may be null.
inline void assign(void* context, ThimsyText t) {
    if (context) static_cast<std::string*>(context)->assign(t.data, t.size);
}

}  // namespace ffi
}  // namespace thimsy
