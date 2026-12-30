// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project

// Nano's rules, asked line by line for tests/headers.rs, which knows what this crate says to the same. A line is a
// question and its arguments with a space between them: numbers, and texts as "x" and their bytes in hexadecimal. The
// answer is one line, in which a text looks the same.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <functional>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "NanoAutoState.h"
#include "NanoKeepRule.h"
#include "NanoLaunchGuard.h"
#include "NanoLowMem.h"
#include "NanoProxyKey.h"
#include "NanoSwapPlan.h"
#include "NanoWriteBufferCap.h"
#include "shade/ShadeCompile.h"

namespace plan = android::swapplan;
namespace wbuf = android::writebuf;
namespace keep = android::keeprule;
namespace shade = thimsy::shade;
namespace ls = thimsy::shade::linuxsession;

namespace {

using N = int64_t;

struct Args {
    std::istringstream in;
    explicit Args(const std::string& line) : in(line) {}
    N n() {
        std::string s;
        if (!(in >> s)) abort();
        return strtoll(s.c_str(), nullptr, 10);
    }
    std::string text() {
        std::string s, out;
        if (!(in >> s) || s[0] != 'x') abort();
        for (size_t i = 1; i + 1 < s.size(); i += 2) {
            out += static_cast<char>(strtol(s.substr(i, 2).c_str(), nullptr, 16));
        }
        return out;
    }
    std::vector<std::string> texts() {
        std::vector<std::string> out(static_cast<size_t>(n()));
        for (std::string& s : out) s = text();
        return out;
    }
};

std::string hex(const std::string& s) {
    std::string out = "x";
    char two[3];
    for (unsigned char c : s) {
        snprintf(two, sizeof two, "%02x", c);
        out += two;
    }
    return out;
}
std::string num(N v) { return std::to_string(v); }
std::string yes(bool v) { return v ? "1" : "0"; }
std::string all(const std::vector<std::string>& list) {
    std::string out;
    for (const std::string& s : list) out += (out.empty() ? "" : " ") + hex(s);
    return out;
}

struct Parked {
    int n;
    std::string package, rom;
    bool closing;
};

plan::AgeClock g_clock;
plan::HourBudget g_budget;

using Answer = std::function<std::string(Args&)>;
const std::map<std::string, Answer> kAnswers = {
    // ---- Numbers and names ----
    {"constants", [](Args&) {
        std::string out;
        for (N v : {plan::kKiB, plan::kMiB, plan::kGiB, plan::kPage, plan::kStepBytes, plan::kStepPages,
                    plan::kWindowPages, N(plan::kSwappinessCalm), N(plan::kSwappinessShort), plan::kFoldHomeMs,
                    plan::kFoldAgainMs,
                    wbuf::kMiB, wbuf::kIdleCap, wbuf::kMinCap, wbuf::kMaxCap, N(android::lowmem::kLowMemKb),
                    N(keep::kMaxParts), nanolaunchguard::kStartWatchMs, N(ls::kMaxRoots), N(ls::kJobIdMax),
                    N(shade::kTimeoutMs), N(shade::kNice)}) {
            out += num(v) + " ";
        }
        for (N v : plan::kAges) out += num(v) + " ";
        return out + all({plan::kSettingKey, plan::kSettingAuto, wbuf::kDirtyBytes, wbuf::kDirtyBackgroundBytes,
                          wbuf::kCapRequestKey, wbuf::kCapAppliedKey, wbuf::kCapError, android::netproxy::kProxyKey,
                          keep::kBackgroundPkgsKey, android::nanoautostate::kSavedRecord, ls::kVerb, ls::kRunDir,
                          ls::kJobFile, ls::kStatusFile, ls::kStderrFile, ls::kResultKey, ls::kCacheDir, ls::kBinary});
    }},
    // ---- NanoSwapPlan.h ----
    {"area", [](Args& a) {
        const N v = a.n();
        std::string out = num(plan::areaBytes(v)) + " " + num(plan::reserveBytes(v)) + " " + num(plan::growBytes(v));
        return out + " " + num(plan::lowBytes(v));
    }},
    {"next", [](Args& a) {
        const N file = a.n(), area = a.n(), free = a.n(), total = a.n(), gave = a.n();
        const N next = plan::nextFileBytes(file, area, free, total, gave != 0);
        return (next == file ? "none" : num(next)) + " " + yes(plan::driveShort(free, total));
    }},
    {"blocks", [](Args& a) {
        const N peak = a.n(), used = a.n(), step = a.n(), file = a.n(), area = a.n();
        return yes(plan::stepFits(used, step, file, area)) + " " + num(plan::peakAfter(peak, used, step, file)) + " " +
               num(plan::trimmedBytes(used, peak, file));
    }},
    {"when", [](Args& a) {
        const N avail = a.n(), area = a.n(), mem = a.n(), took = a.n(), now = a.n();
        const int level = plan::levelOf(avail, area);
        return num(level) + " " + yes(plan::enough(avail, area)) + " " +
               yes(plan::worthWriting(level, mem, area)) + " " +
               num(plan::lookMs(false, avail, area)) + " " + num(plan::lookMs(true, avail, area)) + " " +
               num(plan::swappinessFor(avail, area, static_cast<int>(now))) + " " +
               num(plan::pauseMs(level, took)) + " " + num(static_cast<N>(plan::agesFor(level)));
    }},
    {"clock-new", [](Args&) { return g_clock = plan::AgeClock(), std::string("new"); }},
    {"clock-look", [](Args& a) {
        const N awake = a.n(), boot = a.n();
        g_clock.look(awake, boot);
        std::string out;
        for (N age : plan::kAges) out += num(g_clock.kernelAge(age, awake, boot)) + " ";
        return out;
    }},
    {"budget-new", [](Args&) { return g_budget = plan::HourBudget(), std::string("new"); }},
    {"budget-add", [](Args& a) {
        const N awake = a.n(), bytes = a.n(), later = a.n(), area = a.n();
        g_budget.add(awake, bytes);
        return num(g_budget.left(later, area, false)) + " " + num(g_budget.left(later, area, true));
    }},
    {"fold", [](Args& a) {
        const N stored = a.n(), avail = a.n(), used = a.n(), file = a.n(), area = a.n(), drive = a.n();
        return yes(plan::foldWanted(stored, avail, used, file, area, drive != 0));
    }},
    {"setting", [](Args& a) { return yes(plan::settingOn(a.text().c_str())); }},
    // ---- NanoWriteBufferCap.h ----
    {"cap", [](Args& a) {
        const N cap = a.n(), was = a.n();
        return yes(wbuf::capOk(cap)) + " " + num(wbuf::backgroundFor(cap)) + " " + yes(wbuf::backgroundFirst(cap, was));
    }},
    {"cap-text", [](Args& a) {
        N out = 0;
        return wbuf::parseCap(a.text().c_str(), &out) ? num(out) : std::string("none");
    }},
    // ---- NanoLowMem.h ----
    {"meminfo", [](Args& a) {
        const std::string text = a.text();
        const long total = android::lowmem::memTotalKb(text);
        return num(total) + " " + num(android::lowmem::memAvailableKb(text)) + " " +
               yes(android::lowmem::lowMemory(total));
    }},
    // ---- NanoProxyKey.h ----
    {"proxy", [](Args& a) {
        const std::string value = a.text();
        std::string out = hex(android::netproxy::urlFromKey(value));
        for (const auto& kv : android::netproxy::environmentFor(value)) {
            out += " " + hex(kv.first) + " " + hex(kv.second);
        }
        return out;
    }},
    // ---- NanoKeepRule.h ----
    {"list", [](Args& a) {   // the base's value, then its continuations'
        const std::vector<std::string> values = a.texts();
        const std::string name = a.text();
        const auto get = [&](const std::string& key) {
            for (size_t i = 0; i < values.size(); ++i) {
                if (key == (i == 0 ? "base" : "base_" + std::to_string(i))) return values[i];
            }
            return std::string();
        };
        return yes(keep::listHas(get, "base", name)) + " " + all(keep::listRead(get, "base"));
    }},
    {"never-kept", [](Args& a) { return yes(keep::neverKept(a.text())); }},
    {"parked", [](Args& a) {
        std::vector<Parked> parked(static_cast<size_t>(a.n()));
        int n = 0;
        for (Parked& p : parked) {
            p.n = ++n;
            p.package = a.text();
            p.rom = a.text();
            p.closing = a.n() != 0;
        }
        const std::string package = a.text(), rom = a.text(), url = a.text();
        const keep::ParkedChoice c = keep::parkedChoice(parked, package, rom, url);
        const char* use = c.use == keep::ParkedUse::Launch   ? "launch "
                          : c.use == keep::ParkedUse::Resume ? "resume "
                                                             : "replace ";
        return use + num(c.n);
    }},
    // ---- NanoAutoState.h ----
    {"power-off", [](Args& a) {
        const bool launched = a.n() != 0, now = a.n() != 0;
        return yes(android::nanoautostate::saveAtPowerOff(launched, now));
    }},
    // ---- shade/ShadeCompile.h ----
    {"job", [](Args& a) {
        const std::string text = a.text();
        const unsigned long long ram = static_cast<unsigned long long>(a.n());
        shade::CompileJob nanos;
        unsigned long id = 0;
        std::string why;
        if (!ls::jobParse(text, &nanos, &id, &why)) return "no " + hex(why);
        const shade::CompileJob job = ls::linuxJob(nanos, "/bin/shaderc", ram);
        return num(static_cast<N>(id)) + " " + num(job.memoryMb) + " " + num(job.timeoutMs) + " " +
               num(job.nice) + " " + hex(job.binary) + " " + all(shade::shadercArgs(job));
    }},
    {"ended", [](Args& a) {
        const unsigned long id = static_cast<unsigned long>(a.n());
        const N how = a.n();
        shade::CompileEnd end;
        end.how = how == 0   ? shade::Ended::Exited
                  : how == 1 ? shade::Ended::Signalled
                  : how == 2 ? shade::Ended::TimedOut
                  : how == 3 ? shade::Ended::OutOfMemory
                             : shade::Ended::NotStarted;
        end.code = static_cast<int>(a.n());
        return ls::resultValue(id, end);
    }},
};

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::string line;
    while (std::getline(std::cin, line)) {
        Args args(line);
        std::string question;
        args.in >> question;
        const auto answer = kAnswers.find(question);
        if (answer == kAnswers.end()) {
            std::cerr << "no question " << question << "\n";
            return 1;
        }
        std::cout << answer->second(args) << "\n";
    }
    return 0;
}
