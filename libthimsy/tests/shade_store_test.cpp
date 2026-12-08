// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// libthimsy writes the store; libthimsy-shade's C reader (linux/src/libthimsy-shade, the one the
// shader hook runs inside games) reads it back, so the two cannot drift
// (docs/linux/global-shaders.md 6.2). The values go through ConfigStore, so the file under test is
// what formatPersist and escapeValue really write; the sys.* keys are the run dir's one file per
// key, read through store_io with THIMSY_RUN_DIR, as the hook finds them.
#include <gtest/gtest.h>
#include <stdlib.h>

#include <map>
#include <string>

#include "test_util.h"
#include "thimsy/config.h"

// C headers with their own extern "C" guards (a C library header inside an extern "C" block can
// break libstdc++'s overloads).
#include "thimsy/shade_core.h"
#include "thimsy/shade_store.h"

using thimsy::ConfigStore;
using thimsy_test::ScratchDir;

namespace {

ConfigStore::Roots rootsIn(const ScratchDir& dir) {
    ConfigStore::Roots r;
    r.persistFile = dir / "config/thimsy/persist.props";
    r.runDir = dir / "run/props";
    return r;
}

std::map<std::string, std::string> kept(const ts_store& st) {
    std::map<std::string, std::string> m;
    for (int i = 0; i < st.count; ++i) m[st.items[i].key] = st.items[i].value;
    return m;
}

}  // namespace

TEST(ShadeStore, ThePersistFileReadsBackForTheShaderKeysOnly) {
    ScratchDir dir;
    ASSERT_FALSE(dir.path().empty());
    const ConfigStore::Roots roots = rootsIn(dir);
    std::string err;
    auto store = ConfigStore::open(roots, &err);
    ASSERT_TRUE(store != nullptr) << err;

    const std::string atLimit(thimsy::kMaxValueLength, 'x');
    const std::map<std::string, std::string> shader = {
        {"persist.gammaos.shader.enable", "1"},
        {"persist.gammaos.shader.type", "blur-fill"},
        {"persist.gammaos.shader.custom.preset", "/data/media/0/GammaShader/a\\b\nc\rd=e.slangp"},
        {"persist.gammaos.shader.4x3.exclude", atLimit},
        {"persist.gammaos.shader.crt-simple.curv", "0.030"},
    };
    for (const auto& kv : shader) ASSERT_TRUE(store->set(kv.first, kv.second)) << kv.first;
    // Keys no shader needs, the user's secrets among them: never kept.
    ASSERT_TRUE(store->set("persist.gammaos.scraper.sspass", "hunter2"));
    ASSERT_TRUE(store->set("persist.gammaos.scraper.ssuser", "someone"));
    ASSERT_TRUE(store->set("persist.sys.locale", "en-US"));
    // An empty value removes a key, in the store and so in the file.
    ASSERT_TRUE(store->set("persist.gammaos.shader.debug", "1"));
    ASSERT_TRUE(store->set("persist.gammaos.shader.debug", ""));
    // libthimsy refuses a value over its limit, so the reader never meets one.
    EXPECT_EQ(store->trySet("persist.gammaos.shader.lcd.gap_px", atLimit + "x"), ConfigStore::SetResult::ValueTooLong);
    store.reset();

    const std::string text = thimsy_test::slurp(roots.persistFile);
    ASSERT_FALSE(text.empty());
    ts_store st;
    ts_store_clear(&st);
    EXPECT_EQ(ts_store_parse_persist(&st, text.data(), text.size()), (int)shader.size());
    EXPECT_EQ(kept(st), shader) << "every shader key, unescaped exactly; nothing else";
    EXPECT_EQ(st.dropped, 0);
    for (int i = 0; i < st.count; ++i) EXPECT_TRUE(ts_store_key_kept(st.items[i].key)) << st.items[i].key;
    // The reader's limits hold every value and key libthimsy can write for a shader.
    static_assert(thimsy::kMaxValueLength < TS_STORE_VALUE_MAX, "a libthimsy value always fits the reader");
}

TEST(ShadeStore, TheRunDirReadsBackThroughStoreIo) {
    ScratchDir dir;
    ASSERT_FALSE(dir.path().empty());
    const ConfigStore::Roots roots = rootsIn(dir);
    std::string err;
    auto store = ConfigStore::open(roots, &err);
    ASSERT_TRUE(store != nullptr) << err;
    ASSERT_TRUE(store->set("sys.thimsy.shader.bundle", "surface:0123456789abcdef0123456789abcdef"));
    ASSERT_TRUE(store->set("sys.gammaos.nano.launch_app", "com.dsemu.drastic"));
    ASSERT_TRUE(store->set("sys.gammaos.nano.app_launched", "1"));
    ASSERT_TRUE(store->set("sys.gammaos.shader.status", "ok"));  // written by the overlay; not the hook's
    ASSERT_TRUE(store->set("persist.gammaos.shader.enable", "true"));
    store.reset();

    // The hook finds the roots as libthimsy's defaultRoots does.
    ASSERT_EQ(setenv("THIMSY_PERSIST_FILE", roots.persistFile.c_str(), 1), 0);
    ASSERT_EQ(setenv("THIMSY_RUN_DIR", roots.runDir.c_str(), 1), 0);
    const char* persist = nullptr;
    const char* run = nullptr;
    ts_store_roots(nullptr, &persist, &run);
    ASSERT_TRUE(persist && run);
    EXPECT_EQ(std::string(persist), roots.persistFile);
    EXPECT_EQ(std::string(run), roots.runDir);

    ts_store st;
    ASSERT_TRUE(ts_store_load(&st, persist, run));
    const std::map<std::string, std::string> want = {
        {"persist.gammaos.shader.enable", "true"},
        {"sys.gammaos.nano.app_launched", "1"},
        {"sys.gammaos.nano.launch_app", "com.dsemu.drastic"},
        {"sys.thimsy.shader.bundle", "surface:0123456789abcdef0123456789abcdef"},
    };
    EXPECT_EQ(kept(st), want);

    ts_settings s;
    ts_settings_read(&st, &s);
    EXPECT_EQ(s.type, GS_TYPE_CRT_SIMPLE) << "enable 'true' with no type is CRT Simple, as SurfaceFlinger reads it";
    // The published "<target>:<key>" (slang-global-shaders.md 4.11, SHADE-CHAIN): the key names the
    // bundle's folder in the cache, the target is Nano's effective one.
    EXPECT_EQ(std::string(s.bundle), "surface:0123456789abcdef0123456789abcdef");
    EXPECT_EQ(std::string(s.bundle_key), "0123456789abcdef0123456789abcdef");
    EXPECT_EQ(s.bundle_target, GS_TARGET_SURFACE);
    unsetenv("THIMSY_PERSIST_FILE");
    unsetenv("THIMSY_RUN_DIR");
}
