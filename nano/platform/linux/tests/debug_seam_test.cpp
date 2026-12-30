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

// Linux's Debug seam (platform/seams/Debug.h; parity-14): whether root has a credential is the
// session's key, read without waiting and closed when unset; a password goes to the session in a
// new 0600 file of Nano's own folder, named by the request debug:set-password:<nonce>, and no file
// is left whatever the answer.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include <cutils/properties.h>

#include "SysSeams.h"
#include "compat_test_util.h"
#include "platform/seams/Debug.h"

using compat_test::ScratchDir;
using nanoseam::debug::SetResult;

namespace {

std::vector<std::string> entries(const std::string& dir) {
    std::vector<std::string> out;
    if (DIR* d = opendir(dir.c_str())) {
        while (struct dirent* e = readdir(d)) {
            if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0) out.push_back(e->d_name);
        }
        closedir(d);
    }
    return out;
}

class LinuxDebugSeam : public ::testing::Test {
 protected:
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
        run = dir / "nano";
        ASSERT_EQ(mkdir(run.c_str(), 0755), 0);
        setenv("THIMSY_NANO_RUN_DIR", run.c_str(), 1);
    }
    void TearDown() override {
        if (answerer >= 0) nanocompat::removePropertyObserver(answerer);
        unsetenv("THIMSY_NANO_RUN_DIR");
    }

    // A stand-in session: for each request it records the request, the password file it names
    // (its text and mode, read as the session would), and answers "<seq>:<answer>".
    void answerWith(const std::string& answer) {
        answerer = nanocompat::addPropertyObserver(
            "sys.thimsy.session.request", [this, answer](std::string_view, std::string_view value) {
                const std::string v(value);
                written.push_back(v);
                const std::string nonce = v.substr(v.rfind(':') + 1);
                const std::string file = run + "/sshpw." + nonce;
                std::string text;
                struct stat st;
                if (stat(file.c_str(), &st) == 0) {
                    modes.push_back(st.st_mode & 0777);
                    if (FILE* f = fopen(file.c_str(), "rb")) {
                        char buf[512];
                        const size_t n = fread(buf, 1, sizeof buf, f);
                        text.assign(buf, n);
                        fclose(f);
                    }
                    if (takeFile) unlink(file.c_str());
                }
                texts.push_back(text);
                const size_t colon = v.find(':');
                if (colon == std::string::npos || answer.empty()) return;
                property_set("sys.thimsy.session.done", (v.substr(0, colon) + ":" + answer).c_str());
            });
    }

    ScratchDir dir;
    std::string run;
    int answerer = -1;
    bool takeFile = true;
    std::vector<std::string> written;
    std::vector<std::string> texts;
    std::vector<unsigned> modes;
};

}  // namespace

TEST_F(LinuxDebugSeam, PasswordSetIsTheSessionsKeyAndFailsClosed) {
    EXPECT_FALSE(nanoseam::debug::passwordSet());   // no session yet: no
    property_set("sys.thimsy.ssh.credential", "0");
    EXPECT_FALSE(nanoseam::debug::passwordSet());
    property_set("sys.thimsy.ssh.credential", "yes");
    EXPECT_FALSE(nanoseam::debug::passwordSet());
    property_set("sys.thimsy.ssh.credential", "1");
    EXPECT_TRUE(nanoseam::debug::passwordSet());
}

TEST_F(LinuxDebugSeam, ThePasswordGoesToTheSessionInAFileOfNanos) {
    answerWith("ok");
    EXPECT_TRUE(nanoseam::debug::setPassword("s3cret pass") == SetResult::Ok);
    ASSERT_EQ(written.size(), 1u);
    const std::string& w = written[0];
    const std::string verb = w.substr(w.find(':') + 1);
    ASSERT_EQ(verb.size(), std::string("debug:set-password:").size() + 16) << verb;
    EXPECT_EQ(verb.compare(0, 19, "debug:set-password:"), 0) << verb;
    for (char c : verb.substr(19)) EXPECT_TRUE((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) << verb;
    EXPECT_EQ(w.find("s3cret"), std::string::npos);   // never in the request
    ASSERT_EQ(texts.size(), 1u);
    EXPECT_EQ(texts[0], "s3cret pass\n");
    ASSERT_EQ(modes.size(), 1u);
    EXPECT_EQ(modes[0], 0600u);
    EXPECT_TRUE(entries(run).empty());
}

TEST_F(LinuxDebugSeam, ARefusalOrNoAnswerLeavesNoFile) {
    takeFile = false;   // a session that refused without taking it
    answerWith("error:no password file");
    EXPECT_TRUE(nanoseam::debug::setPassword("pw") == SetResult::Failed);
    ASSERT_EQ(written.size(), 1u);
    EXPECT_EQ(texts[0], "pw\n");
    EXPECT_TRUE(entries(run).empty());
    // A request whose answer cannot be waited on (the hooks replace the request) is not set either.
    nanolinux::sysseams::Hooks h;
    std::vector<std::string> sent;
    h.sessionRequest = [&sent](const std::string& verb) { sent.push_back(verb); };
    nanolinux::sysseams::setHooksForTest(h);
    EXPECT_TRUE(nanoseam::debug::setPassword("pw") == SetResult::Failed);
    nanolinux::sysseams::setHooksForTest(nanolinux::sysseams::Hooks());
    EXPECT_EQ(sent.size(), 1u);
    EXPECT_TRUE(entries(run).empty());
}

// Why it was refused: the published default by name, anything else as a failure.
TEST_F(LinuxDebugSeam, ThePublicPasswordIsNamed) {
    answerWith("error:public password");
    EXPECT_TRUE(nanoseam::debug::setPassword("pw") == SetResult::Public);
    EXPECT_TRUE(entries(run).empty());
}

TEST_F(LinuxDebugSeam, AnyOtherErrorIsAFailure) {
    for (const char* why : {"error:thimsy-ssh-passwd exited 1", "error:a password is being set", "error:",
                            "error:not the public password"}) {
        if (answerer >= 0) nanocompat::removePropertyObserver(answerer);
        answerWith(why);
        EXPECT_TRUE(nanoseam::debug::setPassword("pw") == SetResult::Failed) << why;
    }
    EXPECT_TRUE(entries(run).empty());
}

TEST_F(LinuxDebugSeam, ABadPasswordIsRefusedWithoutAsking) {
    answerWith("ok");
    EXPECT_TRUE(nanoseam::debug::setPassword("") == SetResult::Failed);
    EXPECT_TRUE(nanoseam::debug::setPassword("two\nlines") == SetResult::Failed);
    EXPECT_TRUE(nanoseam::debug::setPassword("carriage\r") == SetResult::Failed);
    EXPECT_TRUE(nanoseam::debug::setPassword(std::string("nul\0x", 5)) == SetResult::Failed);
    EXPECT_TRUE(nanoseam::debug::setPassword(std::string(101, 'x')) == SetResult::TooLong);   // dropbear's limit
    EXPECT_TRUE(written.empty());
    EXPECT_TRUE(entries(run).empty());
    EXPECT_TRUE(nanoseam::debug::setPassword(std::string(100, 'x')) == SetResult::Ok);
}

TEST_F(LinuxDebugSeam, HelpTextIsSshs) {
    EXPECT_NE(strstr(nanoseam::debug::helpText("USB Debugging"), "SSH"), nullptr);
    EXPECT_NE(strstr(nanoseam::debug::helpText("Wireless Debugging"), "SSH"), nullptr);
    EXPECT_EQ(nanoseam::debug::helpText("Stay Awake"), nullptr);
    EXPECT_EQ(nanoseam::debug::helpText(nullptr), nullptr);
}
