// Merge Controllers and player numbers (NanoPadMerge.h, player_slots_plan.md
// §5) on the shared cases (cases.json, T-M1..T-M19 and T-M22 in §20.1) that
// gammapad's and thimsy-padd's suites run too, plus direct checks of the
// parts a table cannot say (boot-order and sleep/wake permutations, the
// reassignment preview, accessors, bounds).
//
// A gammaos_nano_unit_tests test (test/unit/*_test.cpp glob): GoogleTest
// provides main; the shared cases are test/fixtures/players/cases.json,
// found through nano_test_util.h. The repo's test_padmerge56.py also builds
// it on the host with the nano_gtest stand-in.

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "NanoPadMerge.h"
#include "nano_test_util.h"

using namespace android::padmerge;

namespace {

int gChecks = 0;
int gFailures = 0;

void fail(const char* file, int line, const std::string& what) {
    ++gFailures;
    std::printf("FAIL %s:%d: %s\n", file, line, what.c_str());
}

#define CHECK(cond)                                       \
    do {                                                  \
        ++gChecks;                                        \
        if (!(cond)) fail(__FILE__, __LINE__, #cond);     \
    } while (0)

#define CHECK_EQ(got, want)                                                            \
    do {                                                                               \
        ++gChecks;                                                                     \
        auto got_ = (got);                                                             \
        auto want_ = (want);                                                           \
        if (!(got_ == want_))                                                          \
            fail(__FILE__, __LINE__,                                                   \
                 std::string(#got " == " #want " (got ") + show(got_) + ", want " +   \
                     show(want_) + ")");                                               \
    } while (0)

std::string show(int v) { return std::to_string(v); }
std::string show(bool v) { return v ? "true" : "false"; }
std::string show(std::size_t v) { return std::to_string(v); }
std::string show(const std::string& v) { return "\"" + v + "\""; }
std::string show(const std::vector<int>& v) {
    std::string out = "[";
    for (int n : v) out += std::to_string(n) + " ";
    return out + "]";
}

std::string kindName(Change::Kind k) {
    switch (k) {
        case Change::Kind::Join: return "join";
        case Change::Kind::Part: return "part";
        case Change::Kind::Wait: return "wait";
    }
    return "?";
}

std::string fmt(const std::vector<Change>& cs) {
    std::string out;
    for (const Change& c : cs)
        out += kindName(c.kind) + " " + std::to_string(c.id) + " " +
               std::to_string(c.player) + "; ";
    return out;
}
std::string show(const std::vector<Change>& v) { return fmt(v); }

Member ext(int id, const std::string& key) {
    Member m;
    m.id = id;
    m.key = key;
    return m;
}
Member ext(int id) { return ext(id, "pad" + std::to_string(id)); }
Member builtIn(int id = 1) {
    Member m = ext(id, "builtin");
    m.builtIn = true;
    return m;
}

// --- A minimal JSON reader, just enough for cases.json. ---
struct Value {
    enum class Type { Null, Bool, Num, Str, Arr, Obj };
    Type type = Type::Null;
    bool boolean = false;
    double num = 0;
    std::string str;
    std::vector<Value> arr;
    std::map<std::string, Value> obj;

    const Value* find(const std::string& key) const {
        if (type != Type::Obj) return nullptr;
        auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }
    std::string getString(const std::string& key, const std::string& def = "") const {
        const Value* v = find(key);
        return v && v->type == Type::Str ? v->str : def;
    }
    int getInt(const std::string& key, int def = 0) const {
        const Value* v = find(key);
        return v && v->type == Type::Num ? static_cast<int>(v->num) : def;
    }
    bool getBool(const std::string& key, bool def = false) const {
        const Value* v = find(key);
        return v && v->type == Type::Bool ? v->boolean : def;
    }
};

struct Parser {
    const char* p;
    const char* end;
    bool ok = true;

    void ws() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
    }
    bool eat(char c) {
        ws();
        if (p < end && *p == c) {
            ++p;
            return true;
        }
        return false;
    }
    Value value() {
        ws();
        Value v;
        if (p >= end) {
            ok = false;
            return v;
        }
        if (*p == '{') {
            ++p;
            v.type = Value::Type::Obj;
            if (eat('}')) return v;
            for (;;) {
                Value k = value();
                if (!ok || k.type != Value::Type::Str || !eat(':')) {
                    ok = false;
                    return v;
                }
                v.obj[k.str] = value();
                if (eat('}')) return v;
                if (!eat(',')) {
                    ok = false;
                    return v;
                }
            }
        }
        if (*p == '[') {
            ++p;
            v.type = Value::Type::Arr;
            if (eat(']')) return v;
            for (;;) {
                v.arr.push_back(value());
                if (eat(']')) return v;
                if (!eat(',')) {
                    ok = false;
                    return v;
                }
            }
        }
        if (*p == '"') {
            ++p;
            v.type = Value::Type::Str;
            while (p < end && *p != '"') {
                char c = *p++;
                if (c == '\\' && p < end) {
                    char e = *p++;
                    switch (e) {
                        case 'n': v.str += '\n'; break;
                        case 't': v.str += '\t'; break;
                        case 'r': v.str += '\r'; break;
                        case 'b': v.str += '\b'; break;
                        case 'f': v.str += '\f'; break;
                        case 'u': {
                            unsigned cp = 0;
                            for (int i = 0; i < 4 && p < end; ++i) {
                                cp <<= 4;
                                char h = *p++;
                                cp += h >= '0' && h <= '9'   ? unsigned(h - '0')
                                      : h >= 'a' && h <= 'f' ? unsigned(h - 'a' + 10)
                                      : h >= 'A' && h <= 'F' ? unsigned(h - 'A' + 10)
                                                             : 0;
                            }
                            if (cp < 0x80) {
                                v.str += char(cp);
                            } else if (cp < 0x800) {
                                v.str += char(0xC0 | (cp >> 6));
                                v.str += char(0x80 | (cp & 0x3F));
                            } else {
                                v.str += char(0xE0 | (cp >> 12));
                                v.str += char(0x80 | ((cp >> 6) & 0x3F));
                                v.str += char(0x80 | (cp & 0x3F));
                            }
                            break;
                        }
                        default: v.str += e; break;
                    }
                } else {
                    v.str += c;
                }
            }
            if (p >= end) {
                ok = false;
                return v;
            }
            ++p;  // closing quote
            return v;
        }
        if (end - p >= 4 && std::string(p, p + 4) == "true") {
            p += 4;
            v.type = Value::Type::Bool;
            v.boolean = true;
            return v;
        }
        if (end - p >= 5 && std::string(p, p + 5) == "false") {
            p += 5;
            v.type = Value::Type::Bool;
            return v;
        }
        if (end - p >= 4 && std::string(p, p + 4) == "null") {
            p += 4;
            return v;
        }
        char* stop = nullptr;
        v.num = std::strtod(p, &stop);
        if (stop == p) {
            ok = false;
            return v;
        }
        p = stop;
        v.type = Value::Type::Num;
        return v;
    }
};

bool parseJson(const std::string& text, Value* out) {
    Parser parser{text.data(), text.data() + text.size(), true};
    *out = parser.value();
    parser.ws();
    return parser.ok && parser.p == parser.end;
}

Member memberFrom(const Value& v) {
    Member m;
    m.id = v.getInt("id", -1);
    m.key = v.getString("key");
    m.builtIn = v.getBool("built_in");
    m.player = v.getInt("player");
    m.manual = v.getBool("manual");
    m.bus = v.getInt("bus", kBusOther);
    m.phys = v.getString("phys");
    m.uniq = v.getString("uniq");
    m.arrivedMs = v.getInt("arrived_ms");
    return m;
}

std::string fmtWant(const Value& want) {
    std::string out;
    for (const Value& w : want.arr)
        out += w.arr[0].str + " " + std::to_string(static_cast<int>(w.arr[1].num)) + " " +
               std::to_string(static_cast<int>(w.arr[2].num)) + "; ";
    return out;
}

// Every step of cases.json through PlayerPlan, each reassignment through
// reassigned() as well (what Nano shows at once), and req 13 after every
// step: the built-in member, while present, is player 1 (T-M22).
void sharedCases(const Value& doc) {
    CHECK_EQ(doc.getInt("version"), 2);
    CHECK_EQ(doc.getInt("max_players"), kMaxPlayers);
    const Value* list = doc.find("cases");
    CHECK(list && list->type == Value::Type::Arr && !list->arr.empty());
    if (!list) return;
    int steps = 0;
    for (const Value& c : list->arr) {
        const std::string name = c.getString("name");
        PlayerPlan plan(c.getBool("merge", true));
        int n = 0;
        for (const Value& st : c.find("steps")->arr) {
            const std::string what = st.getString("do");
            const std::string where = name + ", step " + std::to_string(n) + " (" + what + ")";
            std::vector<Change> got;
            if (what == "arrive") {
                got = plan.arrive(memberFrom(st));
            } else if (what == "arrive_boot") {
                std::vector<Member> members;
                for (const Value& mv : st.find("members")->arr) members.push_back(memberFrom(mv));
                got = plan.arriveBoot(members);
            } else if (what == "restore") {
                got = plan.restore(memberFrom(st));
            } else if (what == "remember") {
                plan.remember(st.getString("key"), st.getInt("player"), st.getBool("manual"));
            } else if (what == "promote") {
                got = plan.promoteWaiting();
            } else if (what == "leave") {
                got = plan.leave(st.getInt("id"));
            } else if (what == "merge") {
                got = plan.setMerge(st.getBool("on"));
            } else if (what == "new_boot") {
                plan.newBoot();
            } else if (what == "assign") {
                // The picker preview (what Nano shows at once) must agree
                // with the plan, waiting-pad promotion included.
                const std::map<int, int> before = plan.players();
                const auto next =
                    reassigned(plan.members(), st.getInt("id"), st.getInt("player"), plan.merge());
                got = plan.assign(st.getInt("id"), st.getInt("player"));
                ++gChecks;
                if (next && *next != plan.players())
                    fail(__FILE__, __LINE__, where + ": preview disagrees with assign");
                ++gChecks;
                if (!next && plan.players() != before)
                    fail(__FILE__, __LINE__, where + ": preview says no move, assign moved");
            } else {
                ++gChecks;
                fail(__FILE__, __LINE__, where + ": unknown step");
            }
            ++gChecks;
            if (fmt(got) != fmtWant(*st.find("want")))
                fail(__FILE__, __LINE__,
                     where + ": changes got [" + fmt(got) + "] want [" +
                         fmtWant(*st.find("want")) + "]");
            std::vector<std::vector<int>> players, want;
            for (const Member& m : plan.members())
                players.push_back({m.id, m.player, m.manual ? 1 : 0});
            for (const Value& p : st.find("players")->arr)
                want.push_back({static_cast<int>(p.arr[0].num), static_cast<int>(p.arr[1].num),
                                static_cast<int>(p.arr[2].num)});
            ++gChecks;
            if (players != want) fail(__FILE__, __LINE__, where + ": players differ");
            CHECK_EQ(plan.merged() ? *plan.merged() : -1, st.getInt("merged", -1));
            // Req 13, after every step (T-M22).
            if (plan.hasBuiltIn()) CHECK_EQ(plan.playerOf(*plan.builtInId()), 1);
            for (const Member& m : plan.members()) {
                CHECK(m.player >= 0 && m.player <= kMaxPlayers);
                if (m.builtIn) CHECK(!m.manual);
            }
            // Nobody waits while a number is free, except mid-restore.
            if (what != "restore" && what != "remember" && !plan.waiting().empty())
                CHECK_EQ(plan.lowestFree(), 0);
            ++n;
            ++steps;
        }
    }
    CHECK(steps >= 100);
    std::printf("shared cases: %zu cases, %d steps\n", list->arr.size(), steps);
}

// Section 14: the new key wins when stored (non-empty, even garbage);
// while it is unset, the older key is read as the fallback.
void mergeKeyCases(const Value& doc) {
    const Value* list = doc.find("merge_on");
    CHECK(list && list->type == Value::Type::Arr && !list->arr.empty());
    if (!list) return;
    for (const Value& c : list->arr) {
        std::map<std::string, std::string> store;
        store[kMergeKey] = c.getString("value");
        store[kMergeOldKey] = c.getString("old_value");
        std::vector<std::string> read;
        auto get = [&](const std::string& k) {
            read.push_back(k);
            return store[k];
        };
        CHECK_EQ(mergeOn(get), c.getBool("want"));
        CHECK_EQ(read.empty() ? std::string() : read[0], std::string(kMergeKey));
        if (c.getString("value").empty()) {
            CHECK_EQ(read.size(), std::size_t(2));
            CHECK_EQ(read.size() > 1 ? read[1] : std::string(), std::string(kMergeOldKey));
        } else {
            CHECK_EQ(read.size(), std::size_t(1));  // stored: old key never read
        }
    }
}

// The generic Merge Controllers row (Gamepad Settings, the Settings tree) reads through
// mergeSetting: the same two-key rule as mergeOn, "1"/"0", the row's own default when nothing
// is stored. An old stored merge=0 shows Off before gammapad has copied it (review: the row
// read only the new key and showed On).
void mergeSettingChecks() {
    auto row = [](const std::string& stored, const std::string& old, const std::string& def) {
        std::map<std::string, std::string> store;
        store[kMergeKey] = stored;
        store[kMergeOldKey] = old;
        return mergeSetting([&](const std::string& k) { return store[k]; }, def);
    };
    CHECK_EQ(row("", "", "1"), std::string("1"));       // nothing stored: the row's default (On)
    CHECK_EQ(row("", "", "0"), std::string("0"));
    CHECK_EQ(row("", "0", "1"), std::string("0"));      // the old key's Off, new key unset
    CHECK_EQ(row("", "false", "1"), std::string("0"));  // an older writer's "false"
    CHECK_EQ(row("", "true", "1"), std::string("1"));
    CHECK_EQ(row("", "1", "1"), std::string("1"));
    CHECK_EQ(row("1", "0", "1"), std::string("1"));     // the new key wins once stored
    CHECK_EQ(row("0", "1", "1"), std::string("0"));
    CHECK_EQ(row("false", "1", "1"), std::string("0"));
    CHECK_EQ(row("garbage", "0", "1"), std::string("1"));   // stored but unrecognised: the default
    CHECK_EQ(row("garbage", "1", "0"), std::string("0"));
    // The row and the planner's reader always agree.
    const char* values[] = {"", "0", "1", "true", "false", "off", "on", "x"};
    for (const char* n : values)
        for (const char* o : values) {
            std::map<std::string, std::string> store;
            store[kMergeKey] = n;
            store[kMergeOldKey] = o;
            auto get = [&](const std::string& k) { return store[k]; };
            CHECK_EQ(mergeSetting(get, "1") == "1", mergeOn(get));
        }
    // Both keys are read in order, the old only while the new is unset.
    std::vector<std::string> read;
    auto spy = [&](const std::string& k) { read.push_back(k); return std::string(); };
    CHECK_EQ(mergeSetting(spy, "1"), std::string("1"));
    CHECK_EQ(read.size(), std::size_t(2));
    CHECK_EQ(read.size() == 2 ? read[1] : std::string(), std::string(kMergeOldKey));
}

void directChecks() {
    CHECK_EQ(kMaxPlayers, 16);
    for (const char* on : {"1", "true", "on", "yes", "y"}) CHECK(boolValue(on, false));
    for (const char* off : {"0", "false", "off", "no", "n"}) CHECK(!boolValue(off, true));
    CHECK(boolValue("", true));
    CHECK(!boolValue("maybe", false));

    // Accessors and isFree (§5.2): slot 1 free for an external only under
    // Merge on with no external there; the built-in member never makes it
    // taken, a hand-set Player 1 pad does.
    {
        PlayerPlan plan;
        CHECK(plan.merge());
        CHECK(!plan.hasBuiltIn());
        CHECK(plan.isFree(1));  // defensive: no member at all
        plan.arrive(builtIn());
        CHECK(plan.isFree(1));
        CHECK_EQ(plan.lowestFree(), 1);
        plan.arrive(ext(10));
        CHECK(!plan.isFree(1));
        CHECK(plan.isFree(2));
        CHECK_EQ(plan.membersOf(1), std::vector<int>({1, 10}));
        CHECK_EQ(plan.merged().value_or(-1), 10);
        plan.assign(10, 4);
        CHECK(plan.isFree(1));
        CHECK_EQ(plan.membersOf(4), std::vector<int>({10}));
        CHECK(plan.manualOf(10));
        plan.setMerge(false);
        CHECK(!plan.isFree(1));  // merge off: built-in alone
        CHECK_EQ(plan.lowestFree(), 2);
        CHECK_EQ(plan.playerOf(1), 1);
        CHECK(!plan.isFree(0));
        CHECK(!plan.isFree(17));
        CHECK_EQ(plan.playerOf(99), 0);
        CHECK(!plan.has(99));
    }

    // Assigning the number a pad already has marks it manual with no
    // Change; Automatic on an automatic pad at the lowest free number is
    // likewise silent. Unknown ids and out-of-range numbers change nothing.
    {
        PlayerPlan plan;
        plan.arrive(builtIn());
        plan.arrive(ext(10));
        plan.arrive(ext(11));
        CHECK(plan.assign(11, 2).empty());
        CHECK(plan.manualOf(11));
        CHECK(plan.assign(11, 0).empty());
        CHECK(!plan.manualOf(11));
        CHECK_EQ(plan.playerOf(11), 2);
        CHECK(plan.assign(99, 3).empty());
        CHECK(plan.assign(11, 17).empty());
        CHECK(plan.assign(11, -1).empty());
        CHECK_EQ(plan.playerOf(11), 2);
    }

    // Remembered entries: visible for the slots file, consumed on return,
    // capped oldest-first, cleared by newBoot (members and Merge stand).
    {
        PlayerPlan plan;
        plan.arrive(builtIn());
        plan.arrive(ext(10));
        plan.assign(10, 6);
        plan.leave(10);
        CHECK_EQ(plan.remembered().size(), std::size_t(1));
        CHECK_EQ(plan.remembered().at("pad10").player, 6);
        CHECK(plan.remembered().at("pad10").manual);
        plan.arrive(ext(20, "pad10"));
        CHECK(plan.remembered().empty());
        CHECK_EQ(plan.playerOf(20), 6);
        CHECK(plan.manualOf(20));
        plan.leave(20);
        plan.setMerge(false);
        plan.newBoot();
        CHECK(plan.remembered().empty());
        CHECK(!plan.merge());
        CHECK_EQ(plan.playerOf(1), 1);
        plan.arrive(ext(21, "pad10"));
        CHECK_EQ(plan.playerOf(21), 2);  // fresh: lowest free from 2, automatic
        CHECK(!plan.manualOf(21));
    }
    {
        PlayerPlan plan;
        for (int i = 0; i < 65; ++i)
            plan.remember("key" + std::to_string(i), 3, i % 2 == 0);
        CHECK_EQ(plan.remembered().size(), kMaxRemembered);
        CHECK(plan.remembered().count("key0") == 0);  // oldest forgotten
        CHECK(plan.remembered().count("key64") == 1);
        plan.remember("", 3, false);   // empty key ignored
        plan.remember("bad", 17, false);
        CHECK_EQ(plan.remembered().size(), kMaxRemembered);
        // Re-remembering a key refreshes its place in the queue.
        plan.remember("key1", 4, true);
        plan.remember("new", 5, false);
        CHECK(plan.remembered().count("key1") == 1);
        CHECK(plan.remembered().count("key2") == 0);
    }

    // Restore: exact numbers and marks, built-in forced to 1, out-of-range
    // waits, duplicates ignored.
    {
        PlayerPlan plan;
        Member b = builtIn();
        b.player = 9;
        b.manual = true;
        CHECK_EQ(plan.restore(b), std::vector<Change>({{Change::Kind::Join, 1, 1}}));
        Member m = ext(10);
        m.player = 99;
        CHECK_EQ(plan.restore(m), std::vector<Change>({{Change::Kind::Wait, 10, 0}}));
        CHECK(plan.restore(m).empty());
        CHECK(plan.arrive(ext(10)).empty());
        CHECK_EQ(plan.promoteWaiting(), std::vector<Change>({{Change::Kind::Join, 10, 1}}));
    }

    // Returns while every number is taken: a hand-set number is shared
    // (Q6) even with a pad waiting; an automatic one waits (Q7/Q8).
    {
        PlayerPlan plan;
        plan.arrive(builtIn());
        for (int id = 10; id < 26; ++id) plan.arrive(ext(id));
        plan.assign(12, 3);
        plan.leave(12);                 // remembered manual 3
        plan.arrive(ext(26));           // takes the freed 3
        plan.arrive(ext(27));           // waits
        plan.arrive(ext(32, "pad12"));  // shares 3 by hand
        CHECK_EQ(plan.playerOf(32), 3);
        CHECK(plan.manualOf(32));
        CHECK_EQ(plan.waiting(), std::vector<int>({27}));
    }
    {
        PlayerPlan plan;
        plan.arrive(builtIn());
        plan.arrive(ext(10));
        plan.arrive(ext(11));  // 2
        plan.leave(11);        // remembered automatic 2
        for (int id = 12; id < 27; ++id) plan.arrive(ext(id));
        plan.arrive(ext(31, "pad11"));  // 2 taken, nothing free: waits
        CHECK_EQ(plan.playerOf(31), 0);
        CHECK(plan.isWaiting(31));
    }

    // Merge on with only hand-set externals: nobody is moved into slot 1.
    {
        PlayerPlan plan(false);
        plan.arrive(builtIn());
        plan.arrive(ext(10));
        plan.assign(10, 4);
        CHECK(plan.setMerge(true).empty());
        CHECK_EQ(plan.playerOf(10), 4);
        CHECK_EQ(plan.playerOf(1), 1);
    }

    // The reassignment preview (members in arrival order): overlap,
    // Automatic, waiting promotion, refusals. No map-only form exists (M2):
    // it could not tell the earliest waiting pad, or a defensive slot 1.
    {
        PlayerPlan plan;
        plan.arrive(builtIn());
        plan.arrive(ext(10));  // merged 1
        plan.arrive(ext(11));  // 2
        plan.arrive(ext(12));  // 3
        auto overlap = reassigned(plan.members(), 12, 2, true);
        CHECK(overlap.has_value());
        CHECK_EQ(overlap->at(12), 2);
        CHECK_EQ(overlap->at(11), 2);  // holder unmoved, no swap
        auto p1off = reassigned(plan.members(), 11, 1, false);
        CHECK(p1off.has_value() && p1off->at(11) == 1);
        CHECK(!reassigned(plan.members(), 11, 17, true).has_value());
        CHECK(!reassigned(plan.members(), 99, 3, true).has_value());
        CHECK(!reassigned(plan.members(), 11, 2, true).has_value());  // already there
        CHECK(!reassigned(plan.members(), 1, 3, true).has_value());   // built-in
    }
    {
        // Automatic with a gap, and a waiting pad promoted into the freed
        // sole-occupied number (earliest waiting first, by arrival order).
        PlayerPlan plan;
        plan.arrive(builtIn());
        plan.arrive(ext(10));
        plan.arrive(ext(11));
        plan.assign(11, 5);
        auto automatic = reassigned(plan.members(), 11, 0, true);
        CHECK(automatic.has_value() && automatic->at(11) == 2);
        PlayerPlan full;
        full.arrive(builtIn());
        for (int id = 10; id < 26; ++id) full.arrive(ext(id));
        full.arrive(ext(30));  // waits, earliest
        full.arrive(ext(31));  // waits behind it
        auto promoted = reassigned(full.members(), 11, 0, true);
        // 11 was player 2 sole; Automatic keeps 2 (lowest free counting its
        // own), so no move and nobody promoted.
        CHECK(!promoted.has_value());
        auto moved = reassigned(full.members(), 11, 3, true);
        CHECK(moved.has_value() && moved->at(11) == 3 && moved->at(30) == 2 &&
              moved->at(31) == 0);
    }

    // M1: the built-in member returns while Merge is Off and an automatic
    // external holds defensive slot 1: it is displaced, a hand-set Player 1
    // external stays, and Merge On brings the displaced pad back.
    {
        PlayerPlan plan(false);
        plan.arrive(ext(10));  // defensive slot 1
        plan.arrive(ext(11));  // 2
        CHECK_EQ(plan.playerOf(10), 1);
        plan.arrive(builtIn());
        CHECK_EQ(plan.playerOf(1), 1);
        CHECK_EQ(plan.playerOf(10), 3);  // lowest free from 2 (11 has 2)
        CHECK_EQ(plan.playerOf(11), 2);
        CHECK(!plan.merged().has_value());
        plan.setMerge(true);
        CHECK_EQ(plan.playerOf(10), 1);  // the displaced pad rejoins
        CHECK_EQ(plan.merged().value_or(-1), 10);
    }
    {
        PlayerPlan plan(false);
        plan.arrive(ext(10));
        plan.assign(10, 1);  // hand-set Player 1
        plan.arrive(builtIn());
        CHECK_EQ(plan.playerOf(10), 1);
        CHECK(plan.manualOf(10));
    }
    {
        // Merge On: the automatic external simply becomes the merged pad.
        PlayerPlan plan(true);
        plan.arrive(ext(10));
        plan.arrive(builtIn());
        CHECK_EQ(plan.playerOf(10), 1);
        CHECK_EQ(plan.merged().value_or(-1), 10);
    }
    {
        // Merge Off with 2..16 full: the displaced pad waits.
        PlayerPlan plan(false);
        for (int id = 10; id < 26; ++id) plan.arrive(ext(id));
        CHECK_EQ(plan.playerOf(10), 1);
        plan.arrive(builtIn());
        CHECK_EQ(plan.playerOf(1), 1);
        CHECK_EQ(plan.playerOf(10), 0);
        CHECK(plan.isWaiting(10));
    }
}

// T-M15: every readdir order of the same boot pads plans identically.
void bootOrderPermutations() {
    std::vector<Member> pads;
    pads.push_back(builtIn());
    Member usbB = ext(11, "usb-b");
    usbB.bus = kBusUsb;
    usbB.phys = "usb2/input0";
    Member usbA = ext(12, "usb-a");
    usbA.bus = kBusUsb;
    usbA.phys = "usb1/input0";
    Member btLate = ext(13, "bt-late");
    btLate.bus = kBusBluetooth;
    btLate.phys = "aa:bb";
    btLate.uniq = "aa:bb";
    Member btEarly = ext(10, "bt-early");
    btEarly.bus = kBusBluetooth;
    btEarly.phys = "00:11";
    btEarly.uniq = "00:11";
    pads.insert(pads.end(), {usbB, usbA, btLate, btEarly});
    const std::vector<int> wantOrder{1, 12, 11, 10, 13};
    std::sort(pads.begin(), pads.end(),
              [](const Member& a, const Member& b) { return a.id < b.id; });
    int permutations = 0;
    do {
        std::vector<int> order;
        for (const Member& m : bootOrder(pads)) order.push_back(m.id);
        CHECK_EQ(order, wantOrder);
        PlayerPlan plan;
        plan.arriveBoot(pads);
        CHECK_EQ(plan.playerOf(1), 1);
        CHECK_EQ(plan.playerOf(12), 1);  // first external merges
        CHECK_EQ(plan.playerOf(11), 2);
        CHECK_EQ(plan.playerOf(10), 3);
        CHECK_EQ(plan.playerOf(13), 4);
        ++permutations;
    } while (std::next_permutation(pads.begin(), pads.end(),
                                    [](const Member& a, const Member& b) { return a.id < b.id; }));
    CHECK_EQ(permutations, 120);
}

// T-M18: sleep/wake return order does not change the plan.
void sleepWakePermutations() {
    std::vector<int> wake{10, 11, 12};  // A merged, B 2, C 3 manual
    int permutations = 0;
    do {
        PlayerPlan plan;
        plan.arrive(builtIn());
        plan.arrive(ext(10));
        plan.arrive(ext(11));
        plan.arrive(ext(12));
        plan.assign(12, 3);
        plan.leave(10);
        plan.leave(11);
        plan.leave(12);
        int nextId = 20;
        std::map<int, int> returned;  // original id -> new id
        for (int id : wake) {
            returned[id] = nextId;
            plan.arrive(ext(nextId++, "pad" + std::to_string(id)));
        }
        CHECK_EQ(plan.playerOf(returned[10]), 1);
        CHECK_EQ(plan.playerOf(returned[11]), 2);
        CHECK_EQ(plan.playerOf(returned[12]), 3);
        CHECK(plan.manualOf(returned[12]));
        CHECK_EQ(plan.playerOf(1), 1);
        ++permutations;
    } while (std::next_permutation(wake.begin(), wake.end()));
    CHECK_EQ(permutations, 6);
}

Value loadCases() {
    const std::string path = nanotest::fixture("players/cases.json");
    std::ifstream f(path, std::ios::binary);
    EXPECT_TRUE(f.good()) << path;
    std::ostringstream ss;
    ss << f.rdbuf();
    Value doc;
    EXPECT_TRUE(parseJson(ss.str(), &doc)) << path;
    return doc;
}

}  // namespace

TEST(NanoPadMerge, SharedCases) {
    const int before = gFailures;
    sharedCases(loadCases());
    EXPECT_EQ(gFailures, before);
}

TEST(NanoPadMerge, MergeSettingRow) {
    const int before = gFailures;
    mergeSettingChecks();
    EXPECT_EQ(gFailures, before);
}

TEST(NanoPadMerge, MergeKeyFallback) {
    const int before = gFailures;
    mergeKeyCases(loadCases());
    EXPECT_EQ(gFailures, before);
}

TEST(NanoPadMerge, DirectChecks) {
    const int before = gFailures;
    directChecks();
    EXPECT_EQ(gFailures, before);
}

TEST(NanoPadMerge, BootOrderPermutations) {
    const int before = gFailures;
    bootOrderPermutations();
    EXPECT_EQ(gFailures, before);
}

TEST(NanoPadMerge, SleepWakePermutations) {
    const int before = gFailures;
    sleepWakePermutations();
    EXPECT_EQ(gFailures, before);
}
