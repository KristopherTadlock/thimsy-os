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

// The Linux game pause (GamePause.h) against a stand-in for the stage: a SOCK_SEQPACKET socket in
// the scratch directory that reads the verbs the way the stage's stage.sock will
// (docs/linux/overlay.md 4.2: a `SOCK_SEQPACKET` socket, one verb per packet).

#include "GamePause.h"

#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

#include "compat_test_util.h"

using namespace nanolinux::gamepause;

namespace {

// The stage's side: every verb received since the last call.
class Stage {
 public:
    explicit Stage(const std::string& path) : path_(path) {
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof addr);
        addr.sun_family = AF_UNIX;
        if (path.size() >= sizeof addr.sun_path) return;
        memcpy(addr.sun_path, path.c_str(), path.size());
        listen_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (listen_ < 0) return;
        if (bind(listen_, reinterpret_cast<struct sockaddr*>(&addr), sizeof addr) != 0 || listen(listen_, 8) != 0) {
            close(listen_);
            listen_ = -1;
        }
    }
    ~Stage() {
        if (listen_ >= 0) {
            close(listen_);
            unlink(path_.c_str());
        }
    }
    bool ok() const { return listen_ >= 0; }
    std::vector<std::string> verbs() {
        std::vector<std::string> out;
        for (;;) {
            const int c = accept4(listen_, nullptr, nullptr, SOCK_CLOEXEC);
            if (c < 0) break;
            char buf[64];
            const ssize_t n = recv(c, buf, sizeof buf, 0);
            if (n > 0) out.emplace_back(buf, static_cast<size_t>(n));
            close(c);
        }
        return out;
    }

 private:
    std::string path_;
    int listen_ = -1;
};

class GamePauseTest : public compat_test::StoreTest {
 protected:
    std::unique_ptr<LinuxGamePause> make() {
        Options o;
        o.stagePath = stagePath;
        return create(o);
    }
    std::string stagePath = dir_ / "stage.sock";
};

TEST(LinuxGamePauseNames, TheStagesSocket) {
    EXPECT_STREQ(kDefaultStagePath, "/run/thimsy/stage.sock");
    EXPECT_STREQ(kStageEnv, "THIMSY_STAGE_SOCK");
}

TEST_F(GamePauseTest, PauseAndResumeAreTheStagesVerbs) {
    Stage stage(stagePath);
    ASSERT_TRUE(stage.ok());
    std::unique_ptr<LinuxGamePause> p = make();
    p->pause("retroarch");
    EXPECT_TRUE(p->paused());
    p->pause("retroarch");   // the map opened from the menu: still one pause
    p->resume();
    EXPECT_FALSE(p->paused());
    p->resume();             // nothing outstanding: nothing sent
    EXPECT_EQ(stage.verbs(), (std::vector<std::string>{"pause", "resume"}));
}

TEST_F(GamePauseTest, CloseGameSendsNoResume) {
    Stage stage(stagePath);
    ASSERT_TRUE(stage.ok());
    std::unique_ptr<LinuxGamePause> p = make();
    p->pause("ppsspp");
    p->abandon(true);        // the stage drops reason menu with the game's `close`
    EXPECT_FALSE(p->paused());
    p->resume();             // the hide that follows the close
    EXPECT_EQ(stage.verbs(), (std::vector<std::string>{"pause"}));
}

TEST_F(GamePauseTest, AGameKeptRunningIsResumed) {
    // Keep Running in Background under a launch from the overlay: the stage removes reason menu and
    // hands RetroArch its PAUSE_TOGGLE back, unlike Close Game.
    Stage stage(stagePath);
    ASSERT_TRUE(stage.ok());
    std::unique_ptr<LinuxGamePause> p = make();
    p->pause("retroarch");
    p->resumeKept();
    EXPECT_FALSE(p->paused());
    p->resumeKept();         // nothing outstanding: nothing sent
    EXPECT_EQ(stage.verbs(), (std::vector<std::string>{"pause", "resume"}));
}

TEST_F(GamePauseTest, NoStageMeansNoPause) {
    std::unique_ptr<LinuxGamePause> p = make();   // nothing listens at stagePath
    p->pause("ppsspp");
    EXPECT_FALSE(p->paused());
    p->resume();
    p->abandon(false);
    p->resumeKept();
    p->recover();
    EXPECT_FALSE(p->paused());
}

TEST_F(GamePauseTest, ATooLongPathIsRefused) {
    Options o;
    o.stagePath = std::string(200, 'x');
    std::unique_ptr<LinuxGamePause> p = create(o);
    p->pause("ppsspp");
    EXPECT_FALSE(p->paused());
}

}  // namespace
