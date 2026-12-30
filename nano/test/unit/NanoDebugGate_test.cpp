// USB / Wireless Debugging's credential gate and the copy notice (NanoDebugGate.h, parity-14):
// turning a switch on with no password or key of the user's own writes nothing until the
// keyboard's password has been set; a failed set writes nothing; a copy over MTP is warned about
// when USB Debugging changes. The Debugging Password row's own password, and why one is refused
// (CU-DEBUG-PASSWORD).

#include <gtest/gtest.h>

#include <functional>
#include <string>
#include <vector>

#include "NanoDebugGate.h"

using namespace android::nanodebug;
using nanoseam::debug::SetResult;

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
    EXPECT_FALSE(g.submit("", jobs.spawn(), [](const std::string&) { return SetResult::Ok; }));   // empty
    int done = 0;
    ASSERT_TRUE(g.submit(
        "s3cret", jobs.spawn(),
        [&setWith](const std::string& p) {
            setWith = p;
            return SetResult::Ok;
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
    ASSERT_TRUE(g.submit("pw", jobs.spawn(), [](const std::string&) { return SetResult::Ok; }));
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
    ASSERT_TRUE(g.submit("pw", jobs.spawn(), [](const std::string&) { return SetResult::Failed; }));
    jobs.runAll();
    EXPECT_TRUE(g.tick() == Gate::Tick::Failed);
    EXPECT_EQ(writes, 0);
    EXPECT_FALSE(g.holding());
    EXPECT_TRUE(g.tick() == Gate::Tick::Idle);
    // Nothing held: a password alone starts nothing.
    EXPECT_FALSE(g.submit("pw", jobs.spawn(), [](const std::string&) { return SetResult::Ok; }));
    EXPECT_TRUE(jobs.queued.empty());
}

// The published default password: the user is told to choose another, and the switch stays off.
TEST(DebugGate, ThePublicPasswordIsRefusedByName) {
    Gate g;
    Jobs jobs;
    int writes = 0;
    ASSERT_TRUE(g.commit(kWifiKey, "1", false, [&writes] { ++writes; }) == Gate::Commit::AskPassword);
    ASSERT_TRUE(g.submit("pw", jobs.spawn(), [](const std::string&) { return SetResult::Public; }));
    jobs.runAll();
    EXPECT_TRUE(g.tick() == Gate::Tick::Public);
    EXPECT_EQ(writes, 0);
    EXPECT_FALSE(g.holding());
    // The Debugging Password row says the same.
    ASSERT_TRUE(g.ask());
    ASSERT_TRUE(g.submit("pw", jobs.spawn(), [](const std::string&) { return SetResult::Public; }));
    jobs.runAll();
    EXPECT_TRUE(g.tick() == Gate::Tick::Public);
}

// One SSH would refuse at every login: said by its reason, from a switch and from the row.
TEST(DebugGate, ATooLongPasswordIsRefusedByName) {
    Gate g;
    Jobs jobs;
    int writes = 0;
    const auto tooLong = [](const std::string&) { return SetResult::TooLong; };
    ASSERT_TRUE(g.commit(kUsbKey, "1", false, [&writes] { ++writes; }) == Gate::Commit::AskPassword);
    ASSERT_TRUE(g.submit("pw", jobs.spawn(), tooLong));
    jobs.runAll();
    EXPECT_TRUE(g.tick() == Gate::Tick::TooLong);
    EXPECT_EQ(writes, 0);
    ASSERT_TRUE(g.ask());
    ASSERT_TRUE(g.submit("pw", jobs.spawn(), tooLong));
    jobs.runAll();
    EXPECT_TRUE(g.tick() == Gate::Tick::TooLong);
}

// What the menu says for each end, and that the row's value is read again after every one.
TEST(DebugGate, EveryEndHasItsNotice) {
    using T = Gate::Tick;
    const auto title = [](T t, bool own = true) { return std::string(noticeFor(t, own).title); };
    const auto text = [](T t, bool own = true) { return std::string(noticeFor(t, own).text); };
    for (T t : {T::Idle, T::Running}) {
        EXPECT_EQ(title(t), "");
        EXPECT_FALSE(noticeFor(t, true).refresh);
    }
    for (T t : {T::Applied, T::Changed, T::Public, T::TooLong, T::Failed, T::ChangeFailed}) {
        EXPECT_TRUE(noticeFor(t, true).refresh);
        EXPECT_TRUE(noticeFor(t, false).refresh);
    }
    EXPECT_EQ(title(T::Applied), "");   // the switch itself shows it
    EXPECT_EQ(title(T::Changed), "The password was set");
    EXPECT_EQ(title(T::Changed, false), "Debugging Password");   // a dev image's own default
    EXPECT_EQ(text(T::Changed, false), "Not Set");
    EXPECT_EQ(title(T::Public), "Choose another password");
    EXPECT_EQ(text(T::Public), "Everybody knows this one: it is the public default.");
    EXPECT_EQ(title(T::TooLong), "Choose another password");
    EXPECT_EQ(text(T::TooLong), "The password is too long.");
    EXPECT_EQ(title(T::Failed), "The password was not set; debugging stays off");
    EXPECT_EQ(title(T::ChangeFailed), "The password was not set");
}

// Developer Options > Debugging Password: a password of its own, whatever is set already.
TEST(DebugGate, TheRowSetsAPasswordAndWritesNothing) {
    Gate g;
    Jobs jobs;
    ASSERT_TRUE(g.ask());
    EXPECT_FALSE(g.holding());
    EXPECT_FALSE(g.submit("", jobs.spawn(), [](const std::string&) { return SetResult::Ok; }));   // empty
    EXPECT_TRUE(jobs.queued.empty());
    ASSERT_TRUE(g.submit("pw", jobs.spawn(), [](const std::string&) { return SetResult::Ok; }));
    EXPECT_FALSE(g.ask());   // one at a time
    int writes = 0;
    EXPECT_TRUE(g.commit(kUsbKey, "1", true, [&writes] { ++writes; }) == Gate::Commit::Busy);
    jobs.runAll();
    EXPECT_TRUE(g.tick() == Gate::Tick::Changed);
    EXPECT_EQ(writes, 0);
    EXPECT_TRUE(g.tick() == Gate::Tick::Idle);
    // Not set: the row's own word, since no switch stays off for it.
    ASSERT_TRUE(g.ask());
    ASSERT_TRUE(g.submit("pw", jobs.spawn(), [](const std::string&) { return SetResult::Failed; }));
    jobs.runAll();
    EXPECT_TRUE(g.tick() == Gate::Tick::ChangeFailed);
    EXPECT_FALSE(g.submit("pw", jobs.spawn(), [](const std::string&) { return SetResult::Ok; }));   // nobody asked
}

// A keyboard that was cancelled leaves nothing for the next one: a switch is not turned on by the
// row's password, and the row's ask does not swallow a switch's write.
TEST(DebugGate, ACancelledKeyboardLeavesNothingBehind) {
    Gate g;
    Jobs jobs;
    int writes = 0;
    ASSERT_TRUE(g.commit(kUsbKey, "1", false, [&writes] { ++writes; }) == Gate::Commit::AskPassword);
    ASSERT_TRUE(g.ask());   // the first keyboard was closed with Back
    ASSERT_TRUE(g.submit("pw", jobs.spawn(), [](const std::string&) { return SetResult::Ok; }));
    jobs.runAll();
    EXPECT_TRUE(g.tick() == Gate::Tick::Changed);
    EXPECT_EQ(writes, 0);
    ASSERT_TRUE(g.ask());   // closed with Back too
    ASSERT_TRUE(g.commit(kUsbKey, "1", false, [&writes] { ++writes; }) == Gate::Commit::AskPassword);
    ASSERT_TRUE(g.submit("pw", jobs.spawn(), [](const std::string&) { return SetResult::Ok; }));
    jobs.runAll();
    EXPECT_TRUE(g.tick() == Gate::Tick::Applied);
    EXPECT_EQ(writes, 1);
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
