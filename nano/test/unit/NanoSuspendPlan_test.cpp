// When an overlay suspends the app with focus, what each overlay action needs first, and the order
// the requests go out in (NanoSuspendPlan.h, PLAN.md section 1.4).

#include <gtest/gtest.h>

#include "NanoSuspendPlan.h"

using namespace android::nanosuspend;
using android::nanofocus::FocusKind;

namespace {
Target pkg(const char* p) {
    Target t;
    t.pkg = p;
    return t;
}
Target pid(int n) {
    Target t;
    t.pid = n;
    return t;
}
}  // namespace

TEST(SuspendPlan, OnlySummonedRaisesOverAnAppSuspend) {
    for (RaiseKind k : {RaiseKind::QuickMenu, RaiseKind::Applications, RaiseKind::ButtonMap, RaiseKind::PowerHold}) {
        EXPECT_TRUE(raiseSuspends(k, FocusKind::App));
        EXPECT_TRUE(raiseSuspends(k, FocusKind::Game));
        EXPECT_TRUE(raiseSuspends(k, FocusKind::NativeGame));
        EXPECT_FALSE(raiseSuspends(k, FocusKind::None));   // Nano's own menus: nothing to suspend
    }
}

TEST(SuspendPlan, TheKeyboardPopUpsToastsAndControlCenterNeverSuspend) {
    // The app must keep running under them: the keyboard types into it.
    for (RaiseKind k : {RaiseKind::Keyboard, RaiseKind::Prompt, RaiseKind::Toast, RaiseKind::ControlCenter,
                        RaiseKind::Clock}) {
        EXPECT_FALSE(raiseSuspends(k, FocusKind::App));
        EXPECT_FALSE(raiseSuspends(k, FocusKind::Game));
    }
}

TEST(SuspendPlan, SummonCodes) {
    EXPECT_TRUE(raiseKindForSummon(1) == RaiseKind::QuickMenu);
    EXPECT_TRUE(raiseKindForSummon(2) == RaiseKind::Applications);
    EXPECT_TRUE(raiseKindForSummon(3) == RaiseKind::ButtonMap);
    EXPECT_TRUE(raiseKindForSummon(0) == RaiseKind::PowerHold);
}

TEST(SuspendPlan, WhatEachActionNeedsFirst) {
    EXPECT_TRUE(needFor(Action::Hide) == Need::Resume);
    // Closing kills it frozen: no thaw first.
    EXPECT_TRUE(needFor(Action::Close) == Need::Terminate);
    EXPECT_TRUE(needFor(Action::KillAll) == Need::Terminate);
    // It has to run to do its part: save and quit on ESC, save for Quick Resume, lay itself out again.
    EXPECT_TRUE(needFor(Action::LaunchOther) == Need::EnsureRunning);
    EXPECT_TRUE(needFor(Action::PowerWithQuickResume) == Need::EnsureRunning);
    EXPECT_TRUE(needFor(Action::Orientation) == Need::EnsureRunning);
    EXPECT_TRUE(needFor(Action::MoveScreen) == Need::EnsureRunning);
    // Stays frozen.
    EXPECT_TRUE(needFor(Action::ScreenOff) == Need::Nothing);
    EXPECT_TRUE(needFor(Action::MenuOnly) == Need::Nothing);
    EXPECT_TRUE(needFor(Action::PowerPlain) == Need::Nothing);
}

TEST(SuspendPlan, RequestsGoOutInOrder) {
    RequestQueue q;
    EXPECT_TRUE(q.push(Op::Suspend, pkg("a.b")));
    Request r;
    ASSERT_TRUE(q.pop(&r));
    q.sent(r, true);
    EXPECT_TRUE(q.suspended(pkg("a.b")));
    EXPECT_TRUE(q.push(Op::Resume, pkg("a.b")));
    EXPECT_TRUE(q.push(Op::Suspend, pkg("c.d")));
    ASSERT_TRUE(q.pop(&r));
    EXPECT_TRUE(r.op == Op::Resume);
    EXPECT_EQ(r.target.pkg, "a.b");
    q.sent(r, true);
    ASSERT_TRUE(q.pop(&r));
    EXPECT_TRUE(r.op == Op::Suspend);
    EXPECT_EQ(r.target.pkg, "c.d");
    EXPECT_FALSE(q.pop(&r));
}

TEST(SuspendPlan, AResumeCanNeverOvertakeItsSuspend) {
    // The suspend is sent and done; the resume queued after it comes out after it, whatever else waits.
    RequestQueue q;
    q.push(Op::Suspend, pkg("a.b"));
    Request first;
    ASSERT_TRUE(q.pop(&first));
    q.push(Op::Resume, pkg("a.b"));   // the overlay hid while the suspend was on the wire
    q.sent(first, true);
    Request second;
    ASSERT_TRUE(q.pop(&second));
    EXPECT_TRUE(second.op == Op::Resume);
    EXPECT_GT(second.seq, first.seq);
    q.sent(second, true);
    EXPECT_FALSE(q.suspended(pkg("a.b")));
}

TEST(SuspendPlan, AQuickHideCancelsAWaitingSuspend) {
    // Raise then hide before the worker sent anything: nothing goes out at all.
    RequestQueue q;
    EXPECT_TRUE(q.push(Op::Suspend, pkg("a.b")));
    EXPECT_FALSE(q.push(Op::Resume, pkg("a.b")));
    EXPECT_TRUE(q.empty());
    EXPECT_FALSE(q.suspended(pkg("a.b")));
}

TEST(SuspendPlan, RepeatedRaisesDoNotDoubleSuspend) {
    RequestQueue q;
    EXPECT_TRUE(q.push(Op::Suspend, pkg("a.b")));
    EXPECT_FALSE(q.push(Op::Suspend, pkg("a.b")));   // still waiting
    Request r;
    q.pop(&r);
    q.sent(r, true);
    EXPECT_FALSE(q.push(Op::Suspend, pkg("a.b")));   // already suspended
    EXPECT_TRUE(q.empty());
}

TEST(SuspendPlan, AResumeOfARunningAppIsDropped) {
    RequestQueue q;
    EXPECT_FALSE(q.push(Op::Resume, pkg("a.b")));
    EXPECT_TRUE(q.empty());
}

TEST(SuspendPlan, TerminateDropsWhatWaitsAndIsAlwaysSent) {
    RequestQueue q;
    q.push(Op::Suspend, pkg("a.b"));
    q.push(Op::Suspend, pkg("c.d"));
    EXPECT_TRUE(q.push(Op::Terminate, pkg("a.b")));
    Request r;
    ASSERT_TRUE(q.pop(&r));
    EXPECT_TRUE(r.op == Op::Suspend);
    EXPECT_EQ(r.target.pkg, "c.d");
    ASSERT_TRUE(q.pop(&r));
    EXPECT_TRUE(r.op == Op::Terminate);
    EXPECT_EQ(r.target.pkg, "a.b");
    EXPECT_FALSE(q.pop(&r));
}

TEST(SuspendPlan, CloseKillsFrozenWithoutAThawFirst) {
    RequestQueue q;
    q.push(Op::Suspend, pkg("a.b"));
    Request r;
    q.pop(&r);
    q.sent(r, true);
    EXPECT_TRUE(q.push(Op::Terminate, pkg("a.b")));
    ASSERT_TRUE(q.pop(&r));
    EXPECT_TRUE(r.op == Op::Terminate);   // not a Resume first
    q.sent(r, true);
    EXPECT_FALSE(q.suspended(pkg("a.b")));
    // A terminate counts the target as gone even when it failed (the fallback kills it).
    q.push(Op::Suspend, pkg("e.f"));
    q.pop(&r);
    q.sent(r, true);
    q.push(Op::Terminate, pkg("e.f"));
    q.pop(&r);
    q.sent(r, false);
    EXPECT_FALSE(q.suspended(pkg("e.f")));
}

TEST(SuspendPlan, AFailedSuspendLeavesItRunningAndAFailedResumeLeavesItFrozen) {
    RequestQueue q;
    q.push(Op::Suspend, pkg("a.b"));
    Request r;
    q.pop(&r);
    q.sent(r, false);
    EXPECT_FALSE(q.suspended(pkg("a.b")));
    EXPECT_TRUE(q.push(Op::Suspend, pkg("a.b")));   // the next raise tries again
    q.pop(&r);
    q.sent(r, true);
    q.push(Op::Resume, pkg("a.b"));
    q.pop(&r);
    q.sent(r, false);
    EXPECT_TRUE(q.suspended(pkg("a.b")));
    EXPECT_TRUE(q.push(Op::Resume, pkg("a.b")));    // and the next hide tries again
}

TEST(SuspendPlan, NativeTargetsAreKeptApartFromPackages) {
    RequestQueue q;
    EXPECT_TRUE(pid(1234).native());
    EXPECT_FALSE(pkg("a.b").native());
    EXPECT_FALSE(Target().valid());
    EXPECT_FALSE(q.push(Op::Suspend, Target()));
    EXPECT_TRUE(q.push(Op::Suspend, pid(1234)));
    EXPECT_TRUE(q.push(Op::Suspend, pkg("a.b")));
    Request r;
    q.pop(&r);
    EXPECT_TRUE(r.target.native());
    EXPECT_EQ(r.target.pid, 1234);
    q.sent(r, true);
    EXPECT_TRUE(q.suspended(pid(1234)));
    EXPECT_FALSE(q.suspended(pkg("a.b")));
    EXPECT_EQ(q.suspendedTargets().size(), 1u);
}

TEST(SuspendPlan, EffectiveStateFollowsWhatWaits) {
    RequestQueue q;
    EXPECT_FALSE(q.effective(pkg("a.b")));
    q.push(Op::Suspend, pkg("a.b"));
    EXPECT_TRUE(q.effective(pkg("a.b")));
    q.push(Op::Terminate, pkg("a.b"));
    EXPECT_FALSE(q.effective(pkg("a.b")));
}

TEST(SuspendPlan, ASuspendWithNoAnswerStillGetsItsResume) {
    // system_server did not answer the suspend in time: the call may still land, so the app counts
    // as suspended and the Resume that dismissing the menu makes is sent, not dropped.
    RequestQueue q;
    q.push(Op::Suspend, pkg("a.b"));
    Request r;
    q.pop(&r);
    q.sent(r, Sent::Unknown);
    EXPECT_TRUE(q.suspended(pkg("a.b")));
    EXPECT_TRUE(q.push(Op::Resume, pkg("a.b")));
    ASSERT_TRUE(q.pop(&r));
    EXPECT_TRUE(r.op == Op::Resume);
    // A Resume with no answer leaves it counted as frozen: the next hide tries again.
    q.sent(r, Sent::Unknown);
    EXPECT_TRUE(q.suspended(pkg("a.b")));
    EXPECT_TRUE(q.push(Op::Resume, pkg("a.b")));
    q.pop(&r);
    q.sent(r, Sent::Ok);
    EXPECT_FALSE(q.suspended(pkg("a.b")));
    // A definite failure leaves it running: no Resume follows.
    q.push(Op::Suspend, pkg("c.d"));
    q.pop(&r);
    q.sent(r, Sent::Failed);
    EXPECT_FALSE(q.push(Op::Resume, pkg("c.d")));
}

TEST(SuspendPlan, AnAppClosedOutsideTheQueueIsSuspendedAgainWhenItComesBack) {
    // The overlay's Close sends the terminate itself: the queue forgets the app, so the next Quick
    // Menu over a new run of the same game suspends it instead of dropping the Suspend.
    RequestQueue q;
    q.push(Op::Suspend, pkg("a.b"));
    Request r;
    q.pop(&r);
    q.sent(r, Sent::Ok);
    ASSERT_TRUE(q.suspended(pkg("a.b")));
    q.forget(pkg("a.b"));
    EXPECT_FALSE(q.suspended(pkg("a.b")));
    EXPECT_FALSE(q.effective(pkg("a.b")));
    EXPECT_TRUE(q.push(Op::Suspend, pkg("a.b")));
}

TEST(SuspendPlan, ASuspendOnTheWireWhenTheAppIsClosedDoesNotCount) {
    RequestQueue q;
    q.push(Op::Suspend, pkg("a.b"));
    Request old;
    q.pop(&old);                       // on the wire
    q.push(Op::Resume, pkg("a.b"));    // waiting: goes with the close
    q.forget(pkg("a.b"));
    EXPECT_TRUE(q.empty());
    EXPECT_FALSE(q.effective(pkg("a.b")));
    // The relaunched app's Suspend is queued while the old one is still out.
    EXPECT_TRUE(q.push(Op::Suspend, pkg("a.b")));
    q.sent(old, Sent::Unknown);
    EXPECT_FALSE(q.suspended(pkg("a.b")));
    Request r;
    ASSERT_TRUE(q.pop(&r));
    q.sent(r, Sent::Ok);
    EXPECT_TRUE(q.suspended(pkg("a.b")));
}
