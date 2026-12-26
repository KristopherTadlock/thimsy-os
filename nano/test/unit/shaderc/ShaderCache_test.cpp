// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// The bundle cache on a real folder (docs/linux/slang-global-shaders.md 4.9): a published bundle's
// file list, what counts as a whole bundle, and a damaged one replaced by the next compile. No
// glslang: the files are made up here, so make check runs it (ShadercTool_test.cpp has the compiler).
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include <gtest/gtest.h>

#include "shade/ShadeBundle.h"
#include "shaderc/Cache.h"

using namespace thimsy::shaderc;

namespace {

const char kKey[] = "0123456789abcdef0123456789abcdef";

using BundleFiles = std::vector<std::pair<std::string, std::string>>;

BundleFiles bundle(const std::string& pass = "void main() {}\n") {
    BundleFiles f;
    f.push_back(std::make_pair(std::string("lut-mask.rgba"), std::string(16, '\xff')));
    f.push_back(std::make_pair(std::string("manifest"), std::string("thimsy-bundle 2\n")));
    f.push_back(std::make_pair(std::string("deps"), std::string("1 2 3 /a\n")));
    f.push_back(std::make_pair(std::string("param_meta"), std::string()));
    f.push_back(std::make_pair(std::string("atime"), std::string("100\n")));
    f.push_back(std::make_pair(std::string("pass0.es300.glsl"), pass));
    return f;
}

class ShaderCache : public ::testing::Test {
protected:
    void SetUp() override {
        std::string tmpl = testing::TempDir();
        if (tmpl.empty() || tmpl.back() != '/') tmpl += "/";
        tmpl += "shadercache-XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        ASSERT_NE(nullptr, mkdtemp(buf.data()));
        mDir = buf.data();
        mCache = mDir + "/cache";
    }
    void TearDown() override {
        if (mDir.empty()) return;
        const std::string cmd = "rm -rf '" + mDir + "'";
        if (system(cmd.c_str()) != 0) fprintf(stderr, "could not remove %s\n", mDir.c_str());
    }

    std::string path(const std::string& name) const { return mCache + "/" + kKey + "/" + name; }

    void put(const std::string& name, const std::string& data) const {
        FILE* f = fopen(path(name).c_str(), "wb");
        ASSERT_NE(nullptr, f) << name;
        EXPECT_EQ(data.size(), fwrite(data.data(), 1, data.size(), f));
        fclose(f);
    }

    std::string get(const std::string& name) const {
        std::string out;
        FILE* f = fopen(path(name).c_str(), "rb");
        if (f == nullptr) return "(none)";
        char buf[256];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
        fclose(f);
        return out;
    }

    std::string mDir, mCache;
};

}  // namespace

TEST_F(ShaderCache, APublishedBundleListsItsFilesWithTheManifestLast) {
    EXPECT_FALSE(cacheHas(mCache, kKey));
    cachePublish(mCache, kKey, bundle());
    EXPECT_EQ("16 lut-mask.rgba\n0 param_meta\n15 pass0.es300.glsl\n16 manifest\n", get("files"));
    EXPECT_TRUE(cacheHas(mCache, kKey));
    // deps and the use stamp are written again while the bundle is used: not in the list.
    cacheRewriteDeps(mCache, kKey, "10 20 30 /a longer path\n");
    cacheStamp(mCache, kKey);
    EXPECT_TRUE(cacheHas(mCache, kKey));
}

TEST_F(ShaderCache, ADamagedBundleIsNotWholeAndTheNextPublishReplacesIt) {
    const std::string list = "16 lut-mask.rgba\n0 param_meta\n15 pass0.es300.glsl\n16 manifest\n";
    const struct {
        const char* file;
        const char* text;  // nullptr: the file is gone
    } damage[] = {
        {"pass0.es300.glsl", ""},
        {"pass0.es300.glsl", nullptr},
        {"lut-mask.rgba", "short"},
        {"manifest", "thimsy-"},
        {"files", nullptr},
        {"files", ""},
        {"files", "16 lut-mask.rgba\n0 param_meta\n"},                              // cut at a line's end
        {"files", "16 lut-mask.rgba\n0 param_meta\n15 pass0.es300.glsl\n16 manif"},  // and inside one
        {"files", "16 ../lut-mask.rgba\n16 manifest\n"},
    };
    for (const auto& d : damage) {
        SCOPED_TRACE(std::string(d.file) + (d.text ? std::string(": ") + d.text : std::string(" gone")));
        cachePublish(mCache, kKey, bundle());
        ASSERT_TRUE(cacheHas(mCache, kKey));
        if (d.text == nullptr) {
            EXPECT_EQ(0, unlink(path(d.file).c_str()));
        } else {
            put(d.file, d.text);
        }
        EXPECT_FALSE(cacheHas(mCache, kKey));
        cachePublish(mCache, kKey, bundle());
        EXPECT_TRUE(cacheHas(mCache, kKey));
        EXPECT_EQ("void main() {}\n", get("pass0.es300.glsl"));
        EXPECT_EQ(list, get("files"));
    }
}

TEST_F(ShaderCache, AWholeBundleAnotherShadercPublishedIsKept) {
    cachePublish(mCache, kKey, bundle("first\n"));
    cachePublish(mCache, kKey, bundle("second\n"));
    EXPECT_EQ("first\n", get("pass0.es300.glsl"));
    // The temporary folder is gone either way.
    struct stat st;
    EXPECT_NE(0, stat((mCache + "/" + kKey + ".tmp-" + std::to_string(static_cast<long>(getpid()))).c_str(), &st));
}

TEST(ShaderCacheDeps, NamesTheFilesReadThenThePathsThatWereNotThere) {
    std::deque<ReadFile> files(1);
    files[0].path = "/sh/my p.slangp";
    files[0].info.size = 12;
    files[0].info.mtime_ns = 34;
    files[0].info.ctime_ns = 56;
    EXPECT_EQ("12 34 56 /sh/my p.slangp\n", depsText(files, {}));
    const std::string text = depsText(files, {"/sh/my.params"});
    EXPECT_EQ("12 34 56 /sh/my p.slangp\n0 0 0 /sh/my.params\n", text);
    size_t pos = 0;
    int bad = 0;
    sb_dep d;
    ASSERT_EQ(1, sb_dep_next(text.data(), text.size(), &pos, &d, &bad));
    EXPECT_FALSE(sb_dep_absent(&d));
    ASSERT_EQ(1, sb_dep_next(text.data(), text.size(), &pos, &d, &bad));
    EXPECT_TRUE(sb_dep_absent(&d));
    EXPECT_STREQ("/sh/my.params", d.path);
}
