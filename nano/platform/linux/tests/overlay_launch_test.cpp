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

// Parity item 4: Linux OverlayLaunch against a fake stage.sock.

#include "platform/seams/OverlayLaunch.h"

#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "compat_test_util.h"

namespace {

class FakeStage {
 public:
    explicit FakeStage(const std::string& path) : path_(path) {
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof addr);
        addr.sun_family = AF_UNIX;
        memcpy(addr.sun_path, path.data(), path.size());
        listen_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        if (listen_ < 0 || bind(listen_, reinterpret_cast<struct sockaddr*>(&addr), sizeof addr) != 0 ||
            listen(listen_, 8) != 0) {
            if (listen_ >= 0) close(listen_);
            listen_ = -1;
            return;
        }
        thread_ = std::thread([this] { run(); });
    }
    ~FakeStage() {
        stop_ = true;
        if (listen_ >= 0) {
            shutdown(listen_, SHUT_RDWR);
            close(listen_);
        }
        if (thread_.joinable()) thread_.join();
        unlink(path_.c_str());
    }
    bool ok() const { return listen_ >= 0; }
    std::vector<std::string> verbs() {
        std::lock_guard<std::mutex> lock(mu_);
        return verbs_;
    }
    std::string closeReply = "ok";
    std::string statusReply = "status state=between game=0";
    std::atomic<bool> dieAfterClose{false};

 private:
    void run() {
        while (!stop_) {
            const int c = accept(listen_, nullptr, nullptr);
            if (c < 0) break;
            char buf[256];
            const ssize_t n = recv(c, buf, sizeof buf, 0);
            if (n > 0) {
                const std::string verb(buf, static_cast<size_t>(n));
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    verbs_.push_back(verb);
                }
                const std::string reply = verb == "status" ? statusReply : closeReply;
                ::send(c, reply.data(), reply.size(), MSG_NOSIGNAL);
                if (verb == "close keep" && dieAfterClose) {
                    close(c);
                    shutdown(listen_, SHUT_RDWR);
                    close(listen_);
                    listen_ = -1;
                    unlink(path_.c_str());
                    break;
                }
            }
            close(c);
        }
    }
    std::string path_;
    int listen_ = -1;
    std::atomic<bool> stop_{false};
    std::thread thread_;
    std::mutex mu_;
    std::vector<std::string> verbs_;
};

class OverlayLaunchTest : public compat_test::StoreTest {
 protected:
    void SetUp() override {
        compat_test::StoreTest::SetUp();
        path_ = dir_ / "stage.sock";
        setenv("THIMSY_STAGE_SOCK", path_.c_str(), 1);
    }
    void TearDown() override {
        unsetenv("THIMSY_STAGE_SOCK");
        compat_test::StoreTest::TearDown();
    }
    std::string path_;
};

}  // namespace

TEST_F(OverlayLaunchTest, CloseKeepGoneOnBetween) {
    FakeStage stage(path_);
    ASSERT_TRUE(stage.ok());
    std::string why;
    EXPECT_EQ(nanoseam::overlaylaunch::closeForSwitch(&why), nanoseam::overlaylaunch::Closed::Gone);
    EXPECT_EQ(stage.verbs().front(), "close keep");
}

TEST_F(OverlayLaunchTest, CloseKeepRefusedOnError) {
    FakeStage stage(path_);
    stage.closeReply = "error no game";
    ASSERT_TRUE(stage.ok());
    std::string why;
    EXPECT_EQ(nanoseam::overlaylaunch::closeForSwitch(&why), nanoseam::overlaylaunch::Closed::Refused);
    EXPECT_EQ(why, "no game");
}

TEST_F(OverlayLaunchTest, CloseKeepRefusedWithNoStage) {
    std::string why;
    EXPECT_EQ(nanoseam::overlaylaunch::closeForSwitch(&why), nanoseam::overlaylaunch::Closed::Refused);
}

TEST_F(OverlayLaunchTest, CloseKeepEndedWhenStageExits) {
    FakeStage stage(path_);
    stage.dieAfterClose = true;
    ASSERT_TRUE(stage.ok());
    std::string why;
    EXPECT_EQ(nanoseam::overlaylaunch::closeForSwitch(&why), nanoseam::overlaylaunch::Closed::Ended);
}

TEST_F(OverlayLaunchTest, GiveUpSendsCloseNow) {
    FakeStage stage(path_);
    ASSERT_TRUE(stage.ok());
    nanoseam::overlaylaunch::giveUp("com.retroarch.aarch64");
    usleep(100000);
    EXPECT_EQ(stage.verbs(), (std::vector<std::string>{"close now"}));
}
