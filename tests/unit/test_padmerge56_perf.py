"""padmerge56: a host benchmark of the per-input-event paths (player_slots_plan.md section 18, "no added per-frame
cost"; T-G12). The real InputTransformer, as the patch ships it, and the slot gate and merger of PadSlots.h run over
a long stream of key and axis events, built with -O2 as the daemon is.

What is measured, in nanoseconds per event on the host:
- "lone": one member in slot 1, the stream of a single pad (what a user with one controller runs);
- "shared4" against "members4": the same 4-pad stream through ONE transformer (build 56's shape: a shared stage
  for every pad) and through four, one per member (this work's shape). Each event goes to exactly one
  transformer either way, so the two must cost about the same per event: the bound is a ratio, so it does not
  depend on the host's speed;
- the slot gate (keyPassesGate) and the merger (SlotMerger::setHeld and merged) per key edge.

The absolute budget is generous (the H700-class chip is some 10x slower than a development PC, and events are a few
hundred a second per pad): it catches an allocation, a property read, a lock or a map walk added to the path, which
cost microseconds, not a slightly different branch. It is a slow-tier test: a timing wants a quiet machine, and
tests/run.sh slow|all builds it.
"""
import os
import re
import shutil
import sys
import tempfile

from tests import util
from tests.unit import test_gammapad as gp
from tests.unit.padmerge56_tier import slow_tier

HARNESS = r'''
#include <chrono>
#include <cstdio>
#include <memory>
#include <unordered_map>
#include <vector>

#include <android-base/properties.h>

#include "InputTransformer.h"
#include "PadSlots.h"

using namespace gammapad;

struct Member {
    InputTransformer t;
    std::unordered_map<int, AxisInfo> absInfo;
    explicit Member(int slot) {
        t.loadConfig();
        std::unordered_map<int, int> keys;
        for (int k : {BTN_A, BTN_B, BTN_X, BTN_Y, BTN_TL, BTN_TR, BTN_SELECT, BTN_START, BTN_MODE})
            keys[k] = k;
        t.setDeviceMaps({}, keys);
        t.setSlot(slot);
        AxisInfo info;
        info.min = -32768;
        info.max = 32767;
        absInfo[ABS_X] = info;
        absInfo[ABS_Y] = info;
    }
};

static const int kKeys[] = {BTN_A, BTN_B, BTN_X, BTN_Y, BTN_TL, BTN_TR};
static volatile long sink;

// Event i of a pad: a key edge on even i (press, release, press, ...), a stick sample on odd i.
static struct input_event eventAt(long i) {
    struct input_event ev = {};
    if (i % 2 == 0) {
        ev.type = EV_KEY;
        ev.code = static_cast<uint16_t>(kKeys[(i / 4) % 6]);
        ev.value = (i / 2) % 2 == 0 ? 1 : 0;
    } else {
        ev.type = EV_ABS;
        ev.code = (i / 2) % 2 == 0 ? ABS_X : ABS_Y;
        ev.value = static_cast<int32_t>((i * 7919) % 60000) - 30000;
    }
    return ev;
}

static double nsPer(long events, std::chrono::steady_clock::time_point t0) {
    auto dt = std::chrono::steady_clock::now() - t0;
    return std::chrono::duration<double, std::nano>(dt).count() / static_cast<double>(events);
}

int main() {
    const long N = 1500000;
    long acc = 0;
    // lone: one pad, slot 1.
    Member lone(1);
    auto t0 = std::chrono::steady_clock::now();
    for (long i = 0; i < N; ++i) {
        auto ev = eventAt(i);
        acc += lone.t.transform(ev, lone.absInfo) ? ev.code : -1;
    }
    double loneNs = nsPer(N, t0);
    // shared4: the 4-pad stream through one transformer.
    Member shared(1);
    t0 = std::chrono::steady_clock::now();
    for (long i = 0; i < N; ++i) {
        auto ev = eventAt(i + (i % 4));
        acc += shared.t.transform(ev, shared.absInfo) ? ev.code : -1;
    }
    double sharedNs = nsPer(N, t0);
    // members4: the same stream, each event to its own pad's transformer.
    std::vector<std::unique_ptr<Member>> members;
    for (int s = 1; s <= 4; ++s) members.push_back(std::make_unique<Member>(s));
    t0 = std::chrono::steady_clock::now();
    for (long i = 0; i < N; ++i) {
        auto ev = eventAt(i + (i % 4));
        Member& m = *members[i % 4];
        acc += m.t.transform(ev, m.absInfo) ? ev.code : -1;
    }
    double membersNs = nsPer(N, t0);
    // the gate, per key edge, slots 1..4.
    android::padslots::GateContext ctx;
    ctx.menuContext = false;
    ctx.appLimit = 4;
    t0 = std::chrono::steady_clock::now();
    for (long i = 0; i < N; ++i)
        acc += android::padslots::keyPassesGate(1 + i % 4, kKeys[i % 6], ctx) ? 1 : 0;
    double gateNs = nsPer(N, t0);
    // the merger: a press and a release of one code by each of 4 members.
    android::padslots::SlotMerger merger;
    t0 = std::chrono::steady_clock::now();
    for (long i = 0; i < N; ++i) {
        acc += merger.setHeld(static_cast<int>(i % 4), kKeys[(i / 8) % 6], (i / 4) % 2 == 0) ? 1 : 0;
        acc += merger.merged(kKeys[i % 6]) ? 1 : 0;
    }
    double mergerNs = nsPer(N, t0);
    sink = acc;
    std::printf("NS lone %.1f shared4 %.1f members4 %.1f gate %.1f merger %.1f\n", loneNs, sharedNs, membersNs,
                gateNs, mergerNs);
    return 0;
}
'''

# Nanoseconds per event on the host. A property read, an allocation, a lock or a map walk added to the event path
# costs hundreds of ns to microseconds; these are about 10x above what the paths took on the development PC (about 30-40 ns for the transformer, 3 for the gate, 70 for the merger).
BUDGET_NS = {"lone": 500.0, "shared4": 500.0, "members4": 500.0, "gate": 50.0, "merger": 700.0}
# members4 / shared4: per-member transformers must cost about what the shared one did.
MAX_RATIO = 2.0


@slow_tier
class PerEventCost(util.TestCase):
    def test_the_per_event_paths_stay_within_budget(self):
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        sources = ("DpadAxis.h", "KeyLayoutParser.h", "KeyLayoutParser.cpp", "PadAxes.h", "AnalogTriggers.h", "PadSlots.h",
                   "InputTransformer.h", "InputTransformer.cpp")
        texts = gp.texts_or_skip(self, list(sources))
        work = tempfile.mkdtemp(prefix="thimsy-perf-")
        try:
            gp.write_all(work, list(sources), texts)
            gp.write_shared(work)
            main = os.path.join(work, "bench.cpp")
            with open(main, "w", encoding="utf-8") as f:
                f.write(HARNESS)
            exe = os.path.join(work, "bench")
            srcs = [os.path.join(work, "InputTransformer.cpp"), os.path.join(work, "KeyLayoutParser.cpp"), main]
            # -O2 as the daemon is built; PadSlots.h's namespace is android::padslots.
            self.assertOk(util.run([gxx] + gp.AOSP_CXX + ["-O2", "-Wall",
                                    "-Wno-unused-parameter", "-I", gp.STUBS,
                                    "-I", work] + srcs + ["-o", exe], timeout=300))
            # The best of three runs: one slow run (another process on the machine) is not the code.
            best = {}
            for _ in range(3):
                out = self.assertOk(util.run([exe], timeout=300)).stdout
                m = re.search(r"NS lone ([\d.]+) shared4 ([\d.]+) members4 ([\d.]+) gate ([\d.]+) merger ([\d.]+)", out)
                self.assertTrue(m, out)
                for name, value in zip(("lone", "shared4", "members4", "gate", "merger"), m.groups()):
                    best[name] = min(best.get(name, 1e18), float(value))
            print("\nns/event on this host: %s" % best, file=sys.stderr)   # the numbers, in a -v run
            for name, budget in BUDGET_NS.items():
                self.assertLessEqual(best[name], budget, f"{name}: {best[name]} ns/event over the budget {budget} ({best})")
            self.assertLessEqual(best["members4"] / best["shared4"], MAX_RATIO,
                                 f"one transformer per member costs more per event than the shared one: {best}")
        finally:
            util.rmtree(work)
