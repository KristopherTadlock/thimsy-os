/*
 * Copyright (C) 2026 GammaOS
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

// NanoEsdeFiles.h: what Nano reads of the ES-DE folder on a card, which anything can write to.

#include <gtest/gtest.h>

#include <sys/stat.h>
#include <unistd.h>

#include <string>

#include "NanoAtomicFile.h"
#include "NanoEsdeFiles.h"
#include "nano_test_util.h"

using android::esdefiles::folderHolds;
using android::esdefiles::FolderNames;
using android::esdefiles::gameRelOk;
using android::esdefiles::readFile;

TEST(EsdeFiles, AGamesPathStaysBelowItsFolder) {
    for (const char* rel : {"game.zip", "sub/game.zip", "./sub/game.zip", "Wait...zip", "..game.zip", "a../b..", "Game/"})
        EXPECT_TRUE(gameRelOk(rel)) << rel;
    for (const char* rel : {"", ".", "./", "/", "..", "../game.zip", "sub/../../data/system", "sub/..", "./.."})
        EXPECT_FALSE(gameRelOk(rel)) << rel;
}

TEST(EsdeFiles, ReadsRegularFilesOnly) {
    const std::string dir = nanotest::makeTempDir("esdefiles");
    ASSERT_FALSE(dir.empty());
    const std::string file = dir + "/es_settings.xml", fifo = dir + "/gamelist.xml";
    std::string text = "before";
    EXPECT_FALSE(readFile(file, &text));   // not there
    ASSERT_TRUE(android::atomicfile::writeFile(file, "<?xml version=\"1.0\"?>\n"));
    EXPECT_TRUE(readFile(file, &text));
    EXPECT_EQ("<?xml version=\"1.0\"?>\n", text);
    ASSERT_TRUE(android::atomicfile::writeFile(file, ""));
    EXPECT_TRUE(readFile(file, &text));
    EXPECT_EQ("", text);
    ASSERT_EQ(0, mkfifo(fifo.c_str(), 0600));   // nobody writes it: refused, never waited for
    EXPECT_FALSE(readFile(fifo, &text));
    EXPECT_FALSE(readFile(dir, &text));
    // Longer than any gamelist: refused before a byte is read (a file with a hole takes no room).
    ASSERT_EQ(0, truncate(file.c_str(), (off_t)android::esdefiles::kMaxBytes));
    EXPECT_FALSE(readFile(file, &text));
    unlink(file.c_str());
    unlink(fifo.c_str());
    rmdir(dir.c_str());
}

TEST(EsdeFiles, AMediaFolderWithNothingInItIsAsGoodAsNone) {
    const std::string dir = nanotest::makeTempDir("esdefolder");
    ASSERT_FALSE(dir.empty());
    const std::string covers = dir + "/covers", file = covers + "/game.png";
    EXPECT_FALSE(folderHolds(covers));   // not there
    ASSERT_EQ(0, mkdir(covers.c_str(), 0755));
    EXPECT_FALSE(folderHolds(covers));
    ASSERT_TRUE(android::atomicfile::writeFile(file, "x"));
    EXPECT_TRUE(folderHolds(covers));
    EXPECT_FALSE(folderHolds(file));     // no folder
    unlink(file.c_str());
    rmdir(covers.c_str());
    rmdir(dir.c_str());
}

TEST(EsdeFiles, AGamesPictureIsFoundByTheNamesOfItsMediaFolder) {
    const std::string dir = nanotest::makeTempDir("esdenames");
    ASSERT_FALSE(dir.empty());
    const std::string covers = dir + "/covers", sub = covers + "/Lumines";
    ASSERT_EQ(0, mkdir(covers.c_str(), 0755));
    ASSERT_EQ(0, mkdir(sub.c_str(), 0755));
    const std::string files[] = {covers + "/Zelda v1.0 (USA).png", covers + "/noextension", sub + "/EBOOT.jpg"};
    for (const std::string& f : files) ASSERT_TRUE(android::atomicfile::writeFile(f, "x"));
    FolderNames names;
    EXPECT_TRUE(names.has(covers, "Zelda v1.0 (USA)"));
    EXPECT_TRUE(names.has(covers, "ZELDA V1.0 (usa)"));   // a card does not tell the case apart
    EXPECT_FALSE(names.has(covers, "Zelda v1"));
    EXPECT_FALSE(names.has(covers, "Zelda"));
    EXPECT_FALSE(names.has(covers, "noextension"));
    EXPECT_FALSE(names.has(covers, "Lumines"));           // a folder is no picture
    EXPECT_TRUE(names.has(covers, "Lumines/EBOOT"));      // a game in a folder of its own
    EXPECT_FALSE(names.has(covers, "Lumines/Other"));
    EXPECT_FALSE(names.has(covers, "Echochrome/EBOOT"));
    EXPECT_FALSE(names.has(dir + "/videos", "Zelda v1.0 (USA)"));   // no such folder
    // Read once: the folder is not looked at again for the next game.
    for (const std::string& f : files) unlink(f.c_str());
    EXPECT_TRUE(names.has(covers, "Zelda v1.0 (USA)"));
    EXPECT_FALSE(FolderNames().has(covers, "Zelda v1.0 (USA)"));
    rmdir(sub.c_str());
    rmdir(covers.c_str());
    rmdir(dir.c_str());
}
