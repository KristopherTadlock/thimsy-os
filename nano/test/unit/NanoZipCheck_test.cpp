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

// NanoZipCheck: a zip that says it has files in a list of no bytes, which would end the program in
// libziparchive, is found; whatever the library answers itself is left to it.
#include <gtest/gtest.h>

#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <string>

#include "NanoZipCheck.h"
#include "nano_test_util.h"

using nanoarc::zipFileListMissing;
using nanoarc::zipListMissing;

namespace {

std::string number(uint64_t v, int bytes) {
    std::string s;
    for (int i = 0; i < bytes; i++) s.push_back((char)(uint8_t)(v >> (8 * i)));
    return s;
}

std::string endRecord(uint64_t filesHere, uint64_t files, uint64_t listBytes, uint64_t listAt,
                      const std::string& comment = "") {
    return "PK\x05\x06" + number(0, 4) + number(filesHere, 2) + number(files, 2) + number(listBytes, 4) +
           number(listAt, 4) + number(comment.size(), 2) + comment;
}

// The zip64 end record and its locator, for a file where they come at `at`.
std::string end64(uint64_t files, uint64_t listBytes, uint64_t at) {
    return "PK\x06\x06" + number(44, 8) + number(45, 2) + number(45, 2) + number(0, 8) + number(files, 8) +
           number(files, 8) + number(listBytes, 8) + number(0, 8) +
           "PK\x06\x07" + number(0, 4) + number(at, 8) + number(1, 4);
}

bool missing(const std::string& file) {
    return zipListMissing(file.size(), [&](uint64_t at, uint8_t* buf, size_t bytes) {
        EXPECT_LE(at + bytes, file.size());   // never past the end
        if (at + bytes > file.size()) return false;
        memcpy(buf, file.data() + at, bytes);
        return true;
    });
}

const std::string kList(46, 'L');   // one file's place in the list

}  // namespace

TEST(NanoZipCheck, FilesInAListOfNoBytes) {
    EXPECT_TRUE(missing(endRecord(1, 1, 0, 0)));                    // all there is of the file
    EXPECT_TRUE(missing(std::string(4096, 'x') + endRecord(3, 3, 0, 4096)));
    EXPECT_TRUE(missing(endRecord(0, 1, 0, 0)));                    // the two counts differ
    EXPECT_TRUE(missing(endRecord(1, 0, 0, 0)));
}

TEST(NanoZipCheck, AListShorterThanOneFile) {
    EXPECT_TRUE(missing(std::string(45, 'L') + endRecord(1, 1, 45, 0)));
    EXPECT_FALSE(missing(kList + endRecord(1, 1, 46, 0)));
    // Too short for the count, not for one file: the library reads what is there and refuses it.
    EXPECT_FALSE(missing(kList + endRecord(9, 9, 46, 0)));
}

TEST(NanoZipCheck, AnEmptyArchiveIsTheLibrarys) {
    EXPECT_FALSE(missing(endRecord(0, 0, 0, 0)));
    EXPECT_FALSE(missing(end64(0, 0, 0) + endRecord(0xFFFF, 0xFFFF, 0, 0)));
}

TEST(NanoZipCheck, Zip64) {
    const std::string empty = std::string(100, 'x') + end64(1, 0, 100);
    // Each of the fields that send the library to the zip64 record.
    EXPECT_TRUE(missing(empty + endRecord(0xFFFF, 1, 46, 0)));
    EXPECT_TRUE(missing(empty + endRecord(1, 0xFFFF, 46, 0)));
    EXPECT_TRUE(missing(empty + endRecord(1, 1, 0xFFFFFFFF, 0)));
    EXPECT_TRUE(missing(empty + endRecord(1, 1, 46, 0xFFFFFFFF)));
    // A comment of 65,535 bytes: the locator is then outside the end of the file that is read first.
    EXPECT_TRUE(missing(empty + endRecord(1, 1, 46, 0, std::string(65535, 'c'))));
    // None of them: the zip64 record does not count.
    EXPECT_FALSE(missing(empty + endRecord(1, 1, 46, 0)));

    EXPECT_TRUE(missing(std::string(45, 'L') + end64(1, 45, 45) + endRecord(0xFFFF, 0xFFFF, 0, 0)));
    // The old record's fields do not count beside a good zip64 one.
    EXPECT_FALSE(missing(kList + end64(1, 46, 46) + endRecord(0xFFFF, 0xFFFF, 0, 0)));
    EXPECT_FALSE(missing(kList + end64(70000, 70000 * 46, 46) + endRecord(0xFFFF, 0xFFFF, 0xFFFFFFFF, 0xFFFFFFFF)));
}

TEST(NanoZipCheck, ADamagedZip64IsTheLibrarys) {
    const std::string end = endRecord(0xFFFF, 0xFFFF, 0, 0);
    EXPECT_FALSE(missing(end));                                     // no room for a locator
    EXPECT_FALSE(missing(std::string(200, 'x') + end));             // none there
    EXPECT_FALSE(missing(end64(1, 0, 21) + end));                   // names a place with no record
    EXPECT_FALSE(missing(end64(1, 0, 42) + end));                   // the same, the last place one could be
    EXPECT_FALSE(missing(end64(1, 0, 43) + end));                   // past the end
    EXPECT_FALSE(missing(end64(1, 0, UINT64_MAX) + end));
    const std::string locatorOnly = end64(1, 0, 0).substr(56);
    EXPECT_FALSE(missing(locatorOnly + end));                       // a file too small to hold a record
}

TEST(NanoZipCheck, TheLastEndRecordCounts) {
    const std::string good = kList + endRecord(1, 1, 46, 0, "a comment");
    EXPECT_FALSE(missing(good));
    // The library takes the one in the comment, so that is the one to look at.
    EXPECT_TRUE(missing(kList + endRecord(1, 1, 46, 0, endRecord(1, 1, 0, 0))));
    EXPECT_FALSE(missing(endRecord(1, 1, 0, 0) + good));
    // Too close to the end to be a whole one: not looked at.
    EXPECT_FALSE(missing(kList + endRecord(1, 1, 46, 0, "PK\x05\x06")));
}

TEST(NanoZipCheck, NoEndRecord) {
    EXPECT_FALSE(missing(""));
    EXPECT_FALSE(missing(endRecord(1, 1, 0, 0).substr(0, 21)));     // cut short by one byte
    EXPECT_FALSE(missing(std::string(22, 'x')));
    EXPECT_FALSE(missing(std::string(100000, 'x')));
    // The furthest from the end the library looks, and one byte further.
    EXPECT_TRUE(missing(endRecord(1, 1, 0, 0) + std::string(65535, 'x')));
    EXPECT_FALSE(missing(endRecord(1, 1, 0, 0) + std::string(65536, 'x')));
}

TEST(NanoZipCheck, AFileOfManyGigabytes) {
    const uint64_t size = (6ull << 30) + 7;
    const std::string end = end64(1, 0, size - 98) + endRecord(0xFFFF, 0xFFFF, 0, 0);   // 56 + 20 + 22 bytes
    int reads = 0;
    EXPECT_TRUE(zipListMissing(size, [&](uint64_t at, uint8_t* buf, size_t bytes) {
        reads++;
        EXPECT_GE(at, size - 65557);
        EXPECT_LE(at + bytes, size);
        for (size_t i = 0; i < bytes; i++) {
            const uint64_t fromEnd = size - (at + i);
            buf[i] = fromEnd <= end.size() ? (uint8_t)end[end.size() - (size_t)fromEnd] : 0;
        }
        return true;
    }));
    EXPECT_EQ(reads, 3);
}

TEST(NanoZipCheck, AReadThatFailsIsTheLibrarys) {
    const std::string file = end64(1, 0, 0) + endRecord(0xFFFF, 0xFFFF, 0, 0);
    ASSERT_TRUE(missing(file));
    for (int good = 0; good < 3; good++) {   // the end of the file, the locator, the zip64 record
        int reads = 0;
        EXPECT_FALSE(zipListMissing(file.size(), [&](uint64_t at, uint8_t* buf, size_t bytes) {
            if (reads++ == good) return false;
            memcpy(buf, file.data() + at, bytes);
            return true;
        })) << good;
        EXPECT_EQ(reads, good + 1);
    }
}

TEST(NanoZipCheck, Files) {
    const std::string dir = nanotest::makeTempDir("zipcheck"), path = dir + "/a.zip", fifo = dir + "/fifo.zip";
    auto put = [&](const std::string& data) {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f << data;
    };
    put(std::string(100000, 'x') + endRecord(1, 1, 0, 0));
    EXPECT_TRUE(zipFileListMissing(path));
    put(kList + endRecord(1, 1, 46, 0));
    EXPECT_FALSE(zipFileListMissing(path));
    put("");
    EXPECT_FALSE(zipFileListMissing(path));
    unlink(path.c_str());
    EXPECT_FALSE(zipFileListMissing(path));   // not there
    EXPECT_FALSE(zipFileListMissing(dir));    // a folder
    ASSERT_EQ(mkfifo(fifo.c_str(), 0600), 0);
    EXPECT_FALSE(zipFileListMissing(fifo));   // and does not wait for a writer
    unlink(fifo.c_str());
    rmdir(dir.c_str());
}
