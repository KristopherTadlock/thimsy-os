// USB / Wireless Debugging's credential gate and the copy notice (NanoDebugGate.h, parity-14):
// turning a switch on with no password or key of the user's own writes nothing until the
// keyboard's password has been set; a failed set writes nothing; a copy over MTP is warned about
// when USB Debugging changes.

#include <gtest/gtest.h>

#include <functional>
#include <string>
#include <vector>

#include "NanoDebugGate.h"

using namespace android::nanodebug;

namespace {

// Runs the gate's jobs when the test says, as a worker thread would later.
struct Jobs {
    std::vector<std::function<void()>> queued;
    Gate::Spawn spawn() {
        return [this](std::function<void()> job) { queued.push_back(std::move(job)); };
    }
    void runAll() {
        std::vector<std::function<void()>> now;
        now.swap(queued);
        for (auto& j : now) j();
    }
};

}  // namespace

TEST(DebugGate, OnlyTheDebuggingSwitchesTurnedOnWithoutACredentialAreHeld) {
    Gate g;
    int writes = 0;
    auto apply = [&writes] { ++writes; };
    EXPECT_TRUE(g.commit("persist.gammaos.nano.kiosk", "1", false, apply) == Gate::Commit::Write);
    EXPECT_TRUE(g.commit(kUsbKey, "0", false, apply) == Gate::Commit::Write);       // turning off
    EXPECT_TRUE(g.commit(kWifiKey, "0", false, apply) == Gate::Commit::Write);
    EXPECT_TRUE(g.commit(kUsbKey, "1", true, apply) == Gate::Commit::Write);        // Android, or set
    EXPECT_TRUE(g.commit(kWifiKey, "1", true, apply) == Gate::Commit::Write);
    EXPECT_FALSE(g.holding());
    EXPECT_EQ(writes, 0);   // Write means the caller writes; the gate ran nothing
}

TEST(DebugGate, NothingIsWrittenUntilThePasswordIsSet) {
    Gate g;
    Jobs jobs;
    int writes = 0;
    std::string setWith;
    ASSERT_TRUE(g.commit(kUsbKey, "1", false, [&writes] { ++writes; }) == Gate::Commit::AskPassword);
    EXPECT_TRUE(g.holding());
    EXPECT_TRUE(g.tick() == Gate::Tick::Idle);   // the keyboard is up: nothing yet
    EXPECT_EQ(writes, 0);
    EXPECT_FALSE(g.submit("", jobs.spawn(), [](const std::string&) { return true; }));   // empty
    int done = 0;
    ASSERT_TRUE(g.submit(
        "s3cret", jobs.spawn(),
        [&setWith](const std::string& p) {
            setWith = p;
            return true;
        },
        [&done] { ++done; }));
    EXPECT_TRUE(g.running());
    EXPECT_TRUE(g.tick() == Gate::Tick::Running);
    EXPECT_EQ(writes, 0);
    // Another toggle while it runs asks nothing and writes nothing.
    EXPECT_TRUE(g.commit(kWifiKey, "1", false, [&writes] { writes += 10; }) == Gate::Commit::Busy);
    EXPECT_EQ(done, 0);
    jobs.runAll();   // the worker set it, and asked for a frame
    EXPECT_EQ(setWith, "s3cret");
    EXPECT_EQ(done, 1);
    EXPECT_EQ(writes, 0);   // still only on the menu thread's tick
    EXPECT_TRUE(g.tick() == Gate::Tick::Applied);
    EXPECT_EQ(writes, 1);
    EXPECT_FALSE(g.holding());
    EXPECT_TRUE(g.tick() == Gate::Tick::Idle);
}

// The settings tree's write is the toggle itself again: the gate lets its own replay through.
TEST(DebugGate, TheHeldWriteIsLetThroughWhenReplayed) {
    Gate g;
    Jobs jobs;
    int writes = 0;
    std::function<void()> toggle;
    toggle = [&] {
        if (g.commit(kWifiKey, "1", false, toggle) == Gate::Commit::Write) ++writes;
    };
    toggle();
    EXPECT_EQ(writes, 0);
    ASSERT_TRUE(g.submit("pw", jobs.spawn(), [](const std::string&) { return true; }));
    jobs.runAll();
    EXPECT_TRUE(g.tick() == Gate::Tick::Applied);
    EXPECT_EQ(writes, 1);
    // Outside the replay the gate holds again (passwordSet is still false here).
    toggle();
    EXPECT_EQ(writes, 1);
    EXPECT_TRUE(g.holding());
}

TEST(DebugGate, APasswordThatIsNotSetWritesNothing) {
    Gate g;
    Jobs jobs;
    int writes = 0;
    ASSERT_TRUE(g.commit(kUsbKey, "1", false, [&writes] { ++writes; }) == Gate::Commit::AskPassword);
    ASSERT_TRUE(g.submit("pw", jobs.spawn(), [](const std::string&) { return false; }));
    jobs.runAll();
    EXPECT_TRUE(g.tick() == Gate::Tick::Failed);
    EXPECT_EQ(writes, 0);
    EXPECT_FALSE(g.holding());
    EXPECT_TRUE(g.tick() == Gate::Tick::Idle);
    // Nothing held: a password alone starts nothing.
    EXPECT_FALSE(g.submit("pw", jobs.spawn(), [](const std::string&) { return true; }));
    EXPECT_TRUE(jobs.queued.empty());
}

TEST(DebugGate, ACopyIsWarnedAboutWhenUsbDebuggingChanges) {
    EXPECT_TRUE(stopsTransfer(kUsbKey, "0", "1", true));
    EXPECT_TRUE(stopsTransfer(kUsbKey, "1", "0", true));
    EXPECT_TRUE(stopsTransfer(kUsbKey, "", "1", true));    // unset is off
    EXPECT_FALSE(stopsTransfer(kUsbKey, "", "0", true));   // still off
    EXPECT_FALSE(stopsTransfer(kUsbKey, "1", "1", true));
    EXPECT_FALSE(stopsTransfer(kUsbKey, "0", "1", false));   // nothing moving
    EXPECT_FALSE(stopsTransfer(kWifiKey, "0", "1", true));   // Wi-Fi leaves the port alone
    EXPECT_FALSE(stopsTransfer("persist.gammaos.nano.kiosk", "0", "1", true));
}
