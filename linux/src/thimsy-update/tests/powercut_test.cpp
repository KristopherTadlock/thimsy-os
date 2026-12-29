// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The power is cut everywhere. Each scenario installs an update on a fake device (fake_card.h) with the
// real apply, start system, commit and settle and boot.cmd's rule between them; the cut comes at every
// write and every flush of it in turn, in the loader's writes too. What was written and not flushed is
// then partly there and partly not, sector by sector, and one sector of each write is neither. The device is
// switched on again until it stands still, and every start on the way is judged from the card's bytes: a
// system that is started is whole and has its own kernel, and at the end one of the two versions runs with
// nothing of the update left. A second part cuts it twice, at every place and then soon after the next
// start began, which is where a copy that is written in the wrong order would be the last good one; a
// third cuts it again and again at random. The last ones cut the second of two updates, one that is chosen again
// after a cut, and one whose files a person changes between the starts. Where the versions have programs on
// the games drive, every system that is started finds its own there, and at the end no others are left.
//
// Whatever is cut, no write may leave the update's own places on the card: the two sectors of the record, the
// two partition tables, the pair of boot halves and the system. The settings and the games are not among them.
#include <algorithm>
#include <map>
#include <random>
#include <set>

#include "fake_card.h"

using namespace fake;

namespace {

struct PowerCut {};

// Undoes, at a cut, what was not flushed.
class Cutter : public IoWatch {
 public:
    explicit Cutter(uint32_t seed) : rnd(seed) { gIoWatch = this; }
    ~Cutter() override { gIoWatch = nullptr; }

    void beforeWrite(const std::string& path, int fd, uint64_t offset, const void*, size_t len) override {
        const auto within = [&](uint64_t from, uint64_t to) { return offset >= from && offset + len <= to; };
        if (path.find("/dev/mmcblk1") != std::string::npos && !within(512, 34 * 512) && !within(kDiskMiB * kMiB - 33 * 512, kDiskMiB * kMiB) &&
            !within(kRecordOffsetA, kRecordOffsetA + 512) && !within(kRecordOffsetB, kRecordOffsetB + 512) &&
            !within(kHalfA * kMiB, (kRootMiB + 1) * kMiB)) {
            ADD_FAILURE() << "a write at " << offset << ", " << len << " bytes";
        }
        event();
        Undo u;
        u.offset = offset;
        struct stat st;
        u.oldSize = fstat(fd, &st) == 0 ? st.st_size : 0;
        u.old.resize(len);
        const ssize_t n = pread(fd, u.old.data(), len, (off_t)offset);
        u.old.resize(n > 0 ? (size_t)n : 0);
        u.len = len;
        open_[path].push_back(std::move(u));
    }
    void flushed(const std::string& path) override {
        event();
        for (auto it = open_.begin(); it != open_.end();) it = under(it->first, path) ? open_.erase(it) : std::next(it);
        for (auto it = removed_.begin(); it != removed_.end();) it = under(it->first, path) ? removed_.erase(it) : std::next(it);
        for (auto it = renamed_.begin(); it != renamed_.end();) it = under(it->first, path) && it->first != path ? renamed_.erase(it) : std::next(it);
    }
    void beforeRemove(const std::string& path) override {
        event();
        removed_[path] = readFile(path);
        open_.erase(path);
    }
    void beforeRename(const std::string& from, const std::string& to) override {
        event();
        if (open_.count(from)) ADD_FAILURE() << from << " gets its name before it is on the card";
        renamed_[to] = from;
    }

    // The power is gone: called after everything that had files open has let go of them.
    void loseUnflushed(const std::string& card) {
        gIoWatch = nullptr;
        for (const auto& r : renamed_) {
            if (rnd() % 2 && access(r.first.c_str(), F_OK) == 0 && rename(r.first.c_str(), r.second.c_str()) != 0) FAIL();
        }
        for (const auto& r : removed_) {
            if (rnd() % 2 && access(r.first.c_str(), F_OK) != 0) writeFile(r.first, r.second.data(), r.second.size());
        }
        for (auto& f : open_) {
            if (f.first == card) {
                undoSectors(f.first, f.second);
            } else if (rnd() % 4 == 0) {
                unlink(f.first.c_str());
            } else if (rnd() % 3 == 0) {
                if (truncate(f.first.c_str(), (off_t)(rnd() % (readFile(f.first).size() + 1))) != 0) FAIL();
            } else {
                undoSectors(f.first, f.second);
            }
        }
        open_.clear();
        removed_.clear();
        renamed_.clear();
        events = 0;
        cutAt = 0;
        gIoWatch = this;
    }

    int events = 0;
    int cutAt = 0;   // the event at which the power goes; 0: never
    std::mt19937 rnd;

 private:
    struct Undo {
        uint64_t offset = 0;
        off_t oldSize = 0;
        size_t len = 0;
        Bytes old;
    };

    void event() {
        if (++events == cutAt) throw PowerCut();
    }
    static bool under(const std::string& path, const std::string& folder) {
        return path == folder || path.compare(0, folder.size() + 1, folder + "/") == 0;
    }
    void undoSectors(const std::string& path, const std::vector<Undo>& undos) {
        const int fd = open(path.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) return;
        for (size_t i = undos.size(); i-- > 0;) {
            const Undo& u = undos[i];
            for (size_t at = 0; at < u.old.size(); at += 512) {
                if (rnd() % 2) continue;
                const size_t n = std::min<size_t>(512, u.old.size() - at);
                if (pwrite(fd, &u.old[at], n, (off_t)(u.offset + at)) != (ssize_t)n) FAIL();
            }
        }
        for (const Undo& u : undos) {
            const Bytes junk = pattern(512, rnd());
            const uint64_t at = u.offset + rnd() % ((u.len + 511) / 512) * 512;
            if (rnd() % 4 && pwrite(fd, junk.data(), 512, (off_t)at) != 512) FAIL();
        }
        close(fd);
    }

    std::map<std::string, std::vector<Undo>> open_;
    std::map<std::string, Bytes> removed_;
    std::map<std::string, std::string> renamed_;   // the new name, and the old one
};

struct Scenario {
    const char* name;
    bool step;         // a step file, else a whole one
    bool backup;
    bool newWorks;     // the new system reaches the menu
    bool programs;     // both have programs on the games drive
};

const Scenario kScenarios[] = {
    {"a step that works", true, true, true, false},
    {"a step that does not start", true, true, false, false},
    {"a whole file that works", false, true, true, false},
    {"a whole file that does not start", false, true, false, false},
    {"a whole file without a way back", false, false, true, false},
    {"a step with programs that works", true, true, true, true},
    {"a step with programs that does not start", true, true, false, true},
    {"a whole file with programs without a way back", false, false, true, true},
};

class PowerCuts : public testing::Test {
 protected:
    PowerCuts() : old_(makeVersion("0.1.0", 1, 40)), new_(makeVersion("0.2.0", 2, 44)) {}

    // Switches the device on until a normal start has settled. Cuts at rnd events when again > 0; when
    // again < 0 at event -again % 100 of the first start, and at -again / 100 of the one after that.
    // Returns the version that runs then; -1 with a failure.
    int runToTheEnd(Device& d, Cutter& cut, const Scenario& s, int again) {
        for (int start = 0; start < 60; start++) {
            if (again > 0 && cut.rnd() % 3) {
                again--;
                cut.cutAt = cut.events + 1 + (int)(cut.rnd() % (cut.rnd() % 2 ? 14 : 60));
            } else {
                cut.cutAt = again >= 0 || start > 1 ? 0 : start == 0 ? -again % 100 : -again / 100;
            }
            try {
                const Boot kind = d.loader();
                d.booted(kind);
                d.mountGames(true);
                if (kind == Boot::Start) {
                    if (changes_ > 0 && cut.rnd() % 2) change(d, cut);
                    const StartEnd e = startSystem(d.startOptions());
                    if (e.what != StartEnd::Restart) {
                        ADD_FAILURE() << "the start system gave up: " << e.file;
                        return -1;
                    }
                    continue;
                }
                const int v = d.runs(kind, {&old_, &new_});
                if (v < 0) {
                    ADD_FAILURE() << (kind == Boot::Trial ? "a trial" : "a normal") << " start with no whole system";
                    return -1;
                }
                d.runningList(v ? new_ : old_);
                hasItsPrograms(d, v);
                if (kind == Boot::Trial) {
                    if (v != 1) ADD_FAILURE() << "a trial of the old system";
                    if (s.newWorks && !commit(d.opt).ok) ADD_FAILURE() << "commit";
                    continue;
                }
                d.opt.version = v ? new_.name : old_.name;
                // The games drive is there when the menu shows, or a moment later, or not in this start at all.
                const uint32_t drive = cut.rnd() % 3;
                d.mountGames(drive == 0);
                Outcome o = settle(d.opt);
                if (o.ok && o.reason != "none") result_ = o.reason;
                if (o.ok && o.filesLeft) {
                    EXPECT_NE(0u, drive);
                    d.mountGames(true);
                    if (drive == 2) continue;
                    o = settle(d.opt);
                }
                d.mountGames(true);
                if (!o.ok) {
                    ADD_FAILURE() << "settle: " << o.reason << " " << o.detail;
                    return -1;
                }
                if (v == 0 && applies_ > 0) {   // chosen again, and cut again
                    applies_--;
                    result_ = "none";
                    cut.cutAt = cut.events + 1 + (int)(cut.rnd() % 90);
                    const Outcome again = thimsy::update::apply(d.opt, file_);
                    if (!again.ok) ADD_FAILURE() << "apply again: " << again.reason << " " << again.detail;
                    continue;
                }
                if (!d.clean() || d.programFiles() != programsOf(v)) {
                    ADD_FAILURE() << "something of the update is left";
                    return -1;
                }
                return v;
            } catch (const PowerCut&) {
                cut.loseUnflushed(d.disk);
            }
        }
        ADD_FAILURE() << "it never stands still";
        return -1;
    }

    // The files a version has on the drive: the player had removed "gone" before the update.
    std::set<std::string> programsOf(int v) const {
        std::set<std::string> out;
        for (const Prog& p : (v ? new_ : old_).programs) {
            if (p.id != "gone") out.insert(p.path());
        }
        return out;
    }
    void hasItsPrograms(const Device& d, int v) {
        for (const Prog& p : (v ? new_ : old_).programs) {
            if (d.hasProgram(p) != (p.id != "gone")) ADD_FAILURE() << (v ? "the new" : "the old") << " system and " << p.id;
        }
    }

    // What a person or a game does to the two files; both versions' whole files lie on the drive.
    void change(Device& d, Cutter& cut) {
        changes_--;
        const std::string path = d.left(cut.rnd() % 2 ? kBackupName : kNewName);
        Bytes b = readFile(path);
        if (b.empty() || cut.rnd() % 2) {
            unlink(path.c_str());
        } else {
            b[cut.rnd() % b.size()] ^= 1;
            writeFile(path, b.data(), b.size());
        }
    }

    // One update with the power cut at event `at` (0: not at all). The events there were.
    int once(const Scenario& s, int at, uint32_t seed, int again, std::set<std::string>* ends) {
        old_.programs = s.programs ? oldPrograms_ : std::vector<Prog>();
        new_.programs = s.programs ? newPrograms_ : std::vector<Prog>();
        Device d(before_ ? *before_ : old_);
        for (const Prog& p : old_.programs) {
            if (p.id == "gone") unlink(d.program(p).c_str());
        }
        if (before_) {   // an update that nothing cuts, so that this one goes back into the first half
            updated(d);
        }
        const std::string file = d.put(s.step ? stepOf(old_, new_) : wholeOf(new_), new_);
        if (changes_ > 0) {
            d.put(wholeOf(old_), old_, "whole-old");
            d.put(wholeOf(new_), new_, "whole-new");
        }
        file_ = file;
        result_ = "none";
        d.opt.withoutBackup = !s.backup;
        Cutter cut(seed);
        cut.cutAt = at;
        bool prepared = false;
        int events = 0;
        bool wasCut = false;
        try {
            const Outcome o = thimsy::update::apply(d.opt, file);
            EXPECT_TRUE(o.ok) << o.reason << ": " << o.detail;
            prepared = true;
            // The restart, and all that follows until the first cut.
            for (int start = 0; at > 0 && start < 12; start++) {
                const Boot kind = d.loader();
                d.booted(kind);
                if (kind == Boot::Start) {
                    EXPECT_TRUE(startSystem(d.startOptions()).what == StartEnd::Restart);
                } else if (kind == Boot::Trial) {
                    d.runningList(new_);
                    EXPECT_TRUE(!s.newWorks || commit(d.opt).ok);
                } else {
                    d.runningList(d.runs(kind, {&old_, &new_}) == 1 ? new_ : old_);
                    EXPECT_TRUE(settle(d.opt).ok);
                    break;
                }
            }
        } catch (const PowerCut&) {
            wasCut = true;
            cut.loseUnflushed(d.disk);
        }
        if (at > 0 && !wasCut) return 0;   // the whole of it has fewer events than that
        const int v = runToTheEnd(d, cut, s, again);
        events = cut.events;
        // An update that works, was prepared and had its files is installed; one that does not start is not.
        EXPECT_TRUE(s.newWorks || v == 0) << v;
        EXPECT_TRUE(at > 0 || !s.newWorks || v == 1) << v;
        if (ends) ends->insert(std::string(v == 1 ? "new " : "old ") + (prepared ? result_ : "-"));
        return at > 0 ? 1 : events;
    }

    void updated(Device& d) {
        ASSERT_TRUE(thimsy::update::apply(d.opt, d.put(stepOf(*before_, old_), old_, "first")).ok);
        ASSERT_TRUE(d.loader() == Boot::Start);
        ASSERT_TRUE(startSystem(d.startOptions()).what == StartEnd::Restart);
        ASSERT_TRUE(d.loader() == Boot::Trial);
        d.booted(Boot::Trial);
        ASSERT_TRUE(commit(d.opt).ok);
        d.opt.version = old_.name;
        d.booted(Boot::Normal);
    }

    Version old_, new_;
    // One that stays, one that changes, one removed by the player, and one that only one of them has.
    const std::vector<Prog> oldPrograms_ = {{"stays", "stays", pattern(5000, 50), ""}, {"core-one", "retroarch/cores", pattern(9000, 51), "retroarch"},
                                            {"gone", "gone", pattern(700, 52), ""}, {"dropped", "dropped", pattern(3000, 53), ""}};
    const std::vector<Prog> newPrograms_ = {{"stays", "stays", pattern(5000, 50), ""}, {"core-one", "retroarch/cores", pattern(8000, 61), "retroarch"},
                                            {"gone", "gone", pattern(800, 62), ""}, {"added", "added", pattern(2000, 63), ""}};
    std::string result_, file_;
    const Version* before_ = nullptr;   // installed first; old_ is the update of it
    int applies_ = 0;                   // how often the update is chosen again after a cut
    int changes_ = 0;                   // how often the update's files are changed between two starts
};

}  // namespace

TEST_F(PowerCuts, WithoutOneEveryScenarioEndsAsItShould) {
    for (const Scenario& s : kScenarios) {
        SCOPED_TRACE(s.name);
        std::set<std::string> ends;
        EXPECT_GT(once(s, 0, 1, 0, &ends), 0);
        EXPECT_EQ(1u, ends.count(s.newWorks ? "new none" : "old rolled-back"));
    }
}

// Every combination takes many minutes with the sanitizers, so without THIMSY_POWERCUT_ALL=1 the places are
// all tried but not all the ways to lose what was not flushed, and of two cuts in a row every fourth pair.
bool everything() { return getenv("THIMSY_POWERCUT_ALL") != nullptr; }

TEST_F(PowerCuts, AtEveryWriteAndEveryFlush) {
    for (const Scenario& s : kScenarios) {
        SCOPED_TRACE(s.name);
        std::set<std::string> ends;
        int cuts = 0;
        for (int at = 1;; at++) {
            SCOPED_TRACE("event " + std::to_string(at));
            bool any = false;
            for (uint32_t seed = 1; seed <= (everything() ? 3 : 1); seed++) any = once(s, at, seed * 7919 + (uint32_t)at, 0, &ends) > 0 || any;
            if (HasFailure()) return;
            if (!any) break;
            cuts = at;
        }
        printf("%s: %d places to cut the power at;", s.name, cuts);
        for (const std::string& e : ends) printf(" [%s]", e.c_str());
        printf("\n");
        EXPECT_GT(cuts, 40);
    }
}

TEST_F(PowerCuts, TwiceInARow) {
    for (const Scenario& s : {kScenarios[0], kScenarios[1]}) {
        SCOPED_TRACE(s.name);
        for (int at = 1; at <= 100; at++) {
            for (int then = 1; then <= 12; then++) {
                if (!everything() && (at + then) % 4 != 0) continue;
                SCOPED_TRACE("event " + std::to_string(at) + ", then " + std::to_string(then));
                once(s, at, (uint32_t)(at * 100 + then), -then, nullptr);
                if (HasFailure()) return;
            }
        }
    }
}

// The one way to lose both copies of the record while the system is half written, were they written in a
// fixed order: a cut in the system, one in the record's second copy, and one in its first.
TEST_F(PowerCuts, ThreeInARowWhileTheRecordIsSaved) {
    for (int n = 0; n < (everything() ? 2 : 1); n++) {
        const Scenario& s = kScenarios[n];
        SCOPED_TRACE(s.name);
        for (int at = 1; at <= 100; at += 2) {
            for (int save = 1; save <= 16; save++) {
                const int second = 1 + (save - 1) / 4, third = 1 + (save - 1) % 4;
                SCOPED_TRACE("event " + std::to_string(at) + ", then " + std::to_string(second) + ", then " + std::to_string(third));
                once(s, at, (uint32_t)(at * 100 + save), -(third * 100 + second), nullptr);
                if (HasFailure()) return;
            }
        }
    }
}

TEST_F(PowerCuts, AgainAndAgainAtRandom) {
    std::mt19937 rnd(2026);
    for (int i = 0; i < (everything() ? 1000 : 250); i++) {
        const Scenario& s = kScenarios[(size_t)i % (sizeof kScenarios / sizeof *kScenarios)];
        SCOPED_TRACE(std::string(s.name) + ", run " + std::to_string(i));
        once(s, 1 + (int)(rnd() % (s.programs ? 130 : 90)), rnd(), 6, nullptr);
        if (HasFailure()) return;
    }
}

// The boot halves have changed places, and the record and table hold what the first update left.
TEST_F(PowerCuts, InTheNextUpdate) {
    const Version first = makeVersion("0.0.9", 9, 42);
    before_ = &first;
    for (const Scenario& s : {kScenarios[0], kScenarios[1], kScenarios[3]}) {
        SCOPED_TRACE(s.name);
        for (int at = 1; at <= 100; at++) {
            if (!everything() && at % 3 != 0) continue;
            SCOPED_TRACE("event " + std::to_string(at));
            once(s, at, (uint32_t)at * 31, at % 4, nullptr);
            if (HasFailure()) return;
        }
    }
}

// The player tries again at once, over whatever the cut one left.
TEST_F(PowerCuts, WhenItIsChosenAgainAfterACut) {
    std::mt19937 rnd(512);
    for (int i = 0; i < (everything() ? 600 : 150); i++) {
        const Scenario& s = kScenarios[(size_t)i % (sizeof kScenarios / sizeof *kScenarios)];
        SCOPED_TRACE(std::string(s.name) + ", run " + std::to_string(i));
        applies_ = 3;
        once(s, 1 + (int)(rnd() % (s.programs ? 130 : 90)), rnd(), 3, nullptr);
        if (HasFailure()) return;
    }
}

// The files are changed or deleted in the minutes in which the system may be half written, and the power goes too.
// With the whole files on the drive every way ends in one of the two versions.
TEST_F(PowerCuts, WhileThePlayerChangesTheFiles) {
    std::mt19937 rnd(810);
    for (int i = 0; i < (everything() ? 800 : 200); i++) {
        const Scenario& s = kScenarios[(size_t)i % (sizeof kScenarios / sizeof *kScenarios)];
        SCOPED_TRACE(std::string(s.name) + ", run " + std::to_string(i));
        changes_ = 1 + (int)(rnd() % 3);
        once(s, 30 + (int)(rnd() % (s.programs ? 100 : 60)), rnd(), 4, nullptr);
        if (HasFailure()) return;
    }
}
