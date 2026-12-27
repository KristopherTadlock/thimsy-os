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

// Linux's RAR reader for .cbr comic manuals (ArchiveRar.cpp, NanoArchive.h nanoarc::rar; CU-PDF), on
// libarchive, built with NANO_FEATURE_ARCHIVE_RAR as the image's Nano is. The fixture is
// test/fixtures/archive/comic.cbr (nano/test/archive/make_comic_fixtures.py): a RAR 5 archive of
// p10.png, p2.png, p1.png, notes.txt and __MACOSX/._p1.png, stored; comic.cbz holds the same as a zip.

#include "NanoArchive.h"

#include <stdio.h>
#include <string.h>

#include <atomic>
#include <string>
#include <vector>

#include "compat_test_util.h"

#ifndef PDF_TEST_FIXTURES
#error "PDF_TEST_FIXTURES (nano/test/fixtures) must be defined"
#endif

using nanoarc::Err;
namespace rar = nanoarc::rar;

namespace {

std::string fixture(const char* name) { return std::string(PDF_TEST_FIXTURES) + "/archive/" + name; }

bool isPng(const std::vector<uint8_t>& d, uint32_t width) {
    static const uint8_t kSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    if (d.size() < 24 || memcmp(d.data(), kSig, 8) != 0) return false;
    const uint32_t w = (uint32_t)d[16] << 24 | (uint32_t)d[17] << 16 | (uint32_t)d[18] << 8 | d[19];
    return w == width;
}

}  // namespace

TEST(ArchiveRar, ListsTheFixture) {
    std::vector<rar::Item> items;
    Err err = Err::Open;
    rar::Reader* r = rar::open(fixture("comic.cbr"), &items, &err);
    ASSERT_TRUE(r != nullptr);
    EXPECT_EQ(err, Err::None);
    ASSERT_EQ(items.size(), 5u);
    const char* names[] = {"p10.png", "p2.png", "p1.png", "notes.txt", "__MACOSX/._p1.png"};
    const uint64_t sizes[] = {72, 72, 73, 12, 20};
    for (size_t i = 0; i < 5; i++) {
        EXPECT_EQ(items[i].name, names[i]);
        EXPECT_EQ(items[i].size, sizes[i]) << names[i];
        EXPECT_FALSE(items[i].isDir);
        EXPECT_FALSE(items[i].isLink);
        EXPECT_FALSE(items[i].encrypted);
        EXPECT_FALSE(items[i].unsupported);
    }
    rar::close(r);
    rar::close(nullptr);
}

TEST(ArchiveRar, ReadsForwardAndBack) {
    std::vector<rar::Item> items;
    Err err = Err::Open;
    rar::Reader* r = rar::open(fixture("comic.cbr"), &items, &err);
    ASSERT_TRUE(r != nullptr);
    std::vector<uint8_t> d;
    // Page order as the viewer asks: p1 (third), p2 (second: back, so the stream starts again),
    // p10 (first), then forward to p1 again past p2.
    ASSERT_EQ(rar::load(r, 2, 73, &d), Err::None);
    EXPECT_TRUE(isPng(d, 2));
    ASSERT_EQ(rar::load(r, 1, 72, &d), Err::None);
    EXPECT_TRUE(isPng(d, 3));
    ASSERT_EQ(rar::load(r, 0, 72, &d), Err::None);
    EXPECT_TRUE(isPng(d, 4));
    ASSERT_EQ(rar::load(r, 2, 73, &d), Err::None);
    EXPECT_TRUE(isPng(d, 2));
    ASSERT_EQ(rar::load(r, 3, 12, &d), Err::None);
    EXPECT_EQ(std::string(d.begin(), d.end()), "Not a page.\n");
    rar::close(r);
}

TEST(ArchiveRar, LoadRefusals) {
    std::vector<rar::Item> items;
    Err err = Err::Open;
    rar::Reader* r = rar::open(fixture("comic.cbr"), &items, &err);
    ASSERT_TRUE(r != nullptr);
    std::vector<uint8_t> d(3, 1);
    EXPECT_EQ(rar::load(r, 5, 1, &d), Err::Open);          // no such entry
    EXPECT_TRUE(d.empty());
    EXPECT_EQ(rar::load(r, 0, 71, &d), Err::Corrupt);      // not the listed size
    EXPECT_EQ(rar::load(nullptr, 0, 72, &d), Err::Open);
    // A refusal leaves the reader usable.
    EXPECT_EQ(rar::load(r, 0, 72, &d), Err::None);
    rar::close(r);
}

TEST(ArchiveRar, OpenRefusals) {
    std::vector<rar::Item> items;
    Err err = Err::None;
    EXPECT_TRUE(rar::open(fixture("missing.cbr"), &items, &err) == nullptr);
    EXPECT_EQ(err, Err::Open);
    // Only RAR is read here: a zip (a .cbz, or a .cbr that is one) goes to NanoArchive's zip reader.
    err = Err::None;
    EXPECT_TRUE(rar::open(fixture("comic.cbz"), &items, &err) == nullptr);
    EXPECT_NE(err, Err::None);
    // Cut short in the last entry's data: the 8-byte end of archive header and 10 of the entry's 20
    // bytes gone. (A cut inside a header reads as the end of the archive to libarchive's RAR 5
    // reader; the listing is then shorter, and a page in it is still read whole or not at all.)
    compat_test::ScratchDir dir;
    const std::string whole = compat_test::readFile(fixture("comic.cbr"));
    ASSERT_GT(whole.size(), 18u);
    const std::string cut = dir / "cut.cbr";
    FILE* f = fopen(cut.c_str(), "wb");
    ASSERT_TRUE(f != nullptr);
    fwrite(whole.data(), 1, whole.size() - 18, f);
    fclose(f);
    err = Err::None;
    EXPECT_TRUE(rar::open(cut, &items, &err) == nullptr);
    EXPECT_EQ(err, Err::Corrupt);
    EXPECT_TRUE(items.empty());
}

// The manual was closed: a solid RAR is not decoded to its end for nobody.
TEST(ArchiveRar, Stops) {
    std::vector<rar::Item> items;
    Err err = Err::None;
    std::atomic<bool> stop{true};
    EXPECT_TRUE(rar::open(fixture("comic.cbr"), &items, &err, &stop) == nullptr);
    EXPECT_EQ(err, Err::Cancelled);
    EXPECT_TRUE(items.empty());
    stop = false;
    rar::Reader* r = rar::open(fixture("comic.cbr"), &items, &err, &stop);
    ASSERT_TRUE(r != nullptr);
    stop = true;
    std::vector<uint8_t> d;
    EXPECT_EQ(rar::load(r, 2, 73, &d), Err::Cancelled);   // two pages to pass first
    stop = false;
    EXPECT_EQ(rar::load(r, 2, 73, &d), Err::None);
    rar::close(r);
}
