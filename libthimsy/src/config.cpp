// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The header's functions over rust/crates/thimsy-base/src/config.rs.
#include "thimsy/config.h"

#include <cstdlib>
#include <utility>

#include "ffi.h"
#include "thimsy/watch.h"

namespace thimsy {

bool isValidKey(std::string_view key) { return thimsy_key_valid(ffi::text(key)); }

bool isSecretKey(std::string_view key) { return thimsy_key_secret(ffi::text(key)); }

mode_t runKeyMode(std::string_view key) { return thimsy_key_run_mode(ffi::text(key)); }

std::string redactValue(std::string_view key, std::string_view value) {
    std::string out;
    thimsy_value_redact(ffi::text(key), ffi::text(value), ffi::assign, &out);
    return out;
}

std::string escapeValue(std::string_view value) {
    std::string out;
    thimsy_value_escape(ffi::text(value), ffi::assign, &out);
    return out;
}

std::string unescapeValue(std::string_view text) {
    std::string out;
    thimsy_value_unescape(ffi::text(text), ffi::assign, &out);
    return out;
}

const char* toString(ConfigStore::SetResult r) {
    switch (r) {
        case ConfigStore::SetResult::Ok: return "ok";
        case ConfigStore::SetResult::InvalidKey: return "invalid key";
        case ConfigStore::SetResult::ValueTooLong: return "value longer than 91 bytes";
        case ConfigStore::SetResult::InvalidValue: return "value contains a NUL byte";
        case ConfigStore::SetResult::ReadOnly: return "read-only key";
        case ConfigStore::SetResult::IoError: return "I/O error";
    }
    return "?";
}

struct ConfigStore::Impl {
    ~Impl() { thimsy_store_free(store); }

    Roots roots;
    ThimsyStore* store = nullptr;
};

ConfigStore::Roots ConfigStore::defaultRoots() {
    Roots r;
    const char* p = getenv("THIMSY_PERSIST_FILE");
    const char* d = getenv("THIMSY_RUN_DIR");
    r.persistFile = p && *p ? p : "/storage/.config/thimsy/persist.props";
    r.runDir = d && *d ? d : "/run/thimsy/props";
    return r;
}

ConfigStore::ConfigStore(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

ConfigStore::~ConfigStore() = default;

std::unique_ptr<ConfigStore> ConfigStore::open(const Roots& roots, std::string* err) {
    std::string runDir;
    ThimsyStore* store = thimsy_store_open(ffi::text(roots.persistFile), ffi::text(roots.runDir), ffi::assign, &runDir,
                                           ffi::assign, err);
    if (!store) return nullptr;
    auto impl = std::make_unique<Impl>();
    impl->store = store;
    impl->roots = {roots.persistFile, std::move(runDir)};
    return std::unique_ptr<ConfigStore>(new ConfigStore(std::move(impl)));
}

const ConfigStore::Roots& ConfigStore::roots() const { return impl_->roots; }

std::string ConfigStore::get(std::string_view key, std::string_view def) const {
    std::string out;
    if (!thimsy_store_get(impl_->store, ffi::text(key), ffi::assign, &out)) out = def;
    return out;
}

std::map<std::string, std::string> ConfigStore::list(std::string_view prefix) const {
    std::map<std::string, std::string> out;
    thimsy_store_list(impl_->store, ffi::text(prefix), [](void* context, ThimsyText key, ThimsyText value) {
        static_cast<decltype(out)*>(context)->emplace(ffi::view(key), ffi::view(value));
    }, &out);
    return out;
}

ConfigStore::SetResult ConfigStore::trySet(std::string_view key, std::string_view value) {
    return static_cast<SetResult>(thimsy_store_set(impl_->store, ffi::text(key), ffi::text(value)));
}

ConfigStore::SetResult ConfigStore::trySetDefaults(const std::map<std::string, std::string>& defaults,
                                                   std::vector<std::string>* added) {
    std::vector<ThimsyText> keys, values;
    for (const auto& kv : defaults) {
        keys.push_back(ffi::text(kv.first));
        values.push_back(ffi::text(kv.second));
    }
    std::vector<std::string> stored;
    const auto r = static_cast<SetResult>(thimsy_store_set_defaults(
        impl_->store, keys.data(), values.data(), keys.size(), [](void* context, ThimsyText key) {
            static_cast<decltype(stored)*>(context)->emplace_back(ffi::view(key));
        }, &stored));
    if (added) *added = std::move(stored);
    return r;
}

uint32_t ConfigStore::serial(std::string_view key) const { return thimsy_store_serial(impl_->store, ffi::text(key)); }

bool ConfigStore::waitChange(std::string_view key, uint32_t oldSerial, int timeoutMs) const {
    return thimsy_store_wait_change(impl_->store, ffi::text(key), oldSerial, timeoutMs);
}

int ConfigStore::addObserver(std::string_view keyOrPrefix, Observer observer) {
    return thimsy_store_add_observer(
        impl_->store, ffi::text(keyOrPrefix), [](void* context, ThimsyText key, ThimsyText value) {
            try {
                (*static_cast<const Observer*>(context))(ffi::view(key), ffi::view(value));
            } catch (...) {
                // An observer can't veto or undo a stored value.
            }
        }, new Observer(std::move(observer)), [](void* context) { delete static_cast<Observer*>(context); });
}

void ConfigStore::removeObserver(int id) { thimsy_store_remove_observer(impl_->store, id); }

bool ConfigStore::startWatching() { return thimsy_store_start_watching(impl_->store, nullptr, nullptr); }

bool ConfigStore::startWatching(std::unique_ptr<Watcher> watcher) {
    if (watching()) return true;
    if (!watcher) return false;
    static const auto of = [](void* context) { return static_cast<Watcher*>(context); };
    static const ThimsyWatcherCalls calls = {
        [](void* context, ThimsyText dir) { return of(context)->addDir(std::string(ffi::view(dir))); },
        [](void* context, int32_t timeoutMs, ThimsyTakeEvent take, void* to) {
            std::vector<Watcher::Event> events;
            const bool ok = of(context)->wait(&events, timeoutMs);
            for (const auto& e : events) take(to, ffi::text(e.dir), ffi::text(e.name), e.what);
            return ok;
        },
        [](void* context) { of(context)->wake(); },
        [](void* context) { delete of(context); },
    };
    return thimsy_store_start_watching(impl_->store, &calls, watcher.release());
}

void ConfigStore::stopWatching() { thimsy_store_stop_watching(impl_->store); }

bool ConfigStore::watching() const { return thimsy_store_watching(impl_->store); }

bool ConfigStore::sealReadOnly() { return thimsy_store_seal(impl_->store); }

bool ConfigStore::readOnlySealed() const { return thimsy_store_sealed(impl_->store); }

}  // namespace thimsy
