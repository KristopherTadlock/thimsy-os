// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// RetroArch's Auto Save State and Auto Load State (savestate_auto_save, savestate_auto_load) beside Nano's
// Quick Resume (docs/linux/DECISIONS.md CU-AUTOSAVE-OFF-1). Both settings are the user's and off by default;
// Quick Resume needs a state only at a power off or a restart, and loads it at the one launch that resumes.
// The rules both platforms need, as pure functions:
//   - the user's own two values, told from the ones a launch gave RetroArch for itself, which RetroArch's
//     config_save_on_exit may have written over them;
//   - what a launch gives RetroArch;
//   - a resume only after a close that is recorded as saved;
//   - which auto states Quick Resume made, so that a user with only Auto Load on does not get one again at
//     every later launch.
// Used by Linux's launcher, boot and session, and by the host's fake boot. Android's half (RetroArch's
// ESC and nanoRetroArchKeys) does not read it yet: docs/linux/PARITY.md.
//
// Header only and plain C++, no Android dependency; Apache-2.0 OR MIT, as thimsy-session (MIT) includes it.
// Read once a launch or an event, never per frame. Tested in test/unit/NanoAutoState_test.cpp.
#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace android {
namespace nanoautostate {

struct AutoState {
    bool save = false;
    bool load = false;
};

namespace detail {

inline std::string trimmed(const std::string& s) {
    const char* const kSpace = " \t\r\n";
    const std::size_t from = s.find_first_not_of(kSpace);
    if (from == std::string::npos) return std::string();
    return s.substr(from, s.find_last_not_of(kSpace) - from + 1);
}

// text's lines, without their ends; a last line needs none.
inline std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> out;
    for (std::size_t at = 0; at < text.size();) {
        std::size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        out.push_back(text.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

}  // namespace detail

// ---- The user's own settings ----

// The two keys in retroarch.cfg's text; RetroArch's default for either is off.
inline AutoState autoStateIn(const std::string& cfgText) {
    AutoState s;
    for (const std::string& raw : detail::lines(cfgText)) {
        const std::string line = detail::trimmed(raw);
        const std::size_t eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        const std::string key = detail::trimmed(line.substr(0, eq));
        if (key != "savestate_auto_save" && key != "savestate_auto_load") continue;
        std::string value = detail::trimmed(line.substr(eq + 1));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
        (key == "savestate_auto_save" ? s.save : s.load) = value == "true" || value == "1";
    }
    return s;
}

// What the last RetroArch launch was given, kept so that the next one can tell the user's values from it.
struct AutoStateRecord {
    bool present = false;
    AutoState user;
    AutoState appended;
    std::string stamp;   // retroarch.cfg's last change and size before that launch
};

// What the user has set, from the file's values now, its stamp and the last launch's record: the file's
// without a record; the record's where the file is unchanged or a value is still the one that launch was
// given; else the user changed it in RetroArch, and the file's counts. An older image's record reads the
// same: there "appended" has the auto save Quick Resume turned on at every launch, so the "true" that
// RetroArch saved for it is not taken for the user's.
inline AutoState userAutoState(const AutoState& file, const std::string& stamp, const AutoStateRecord& last) {
    if (!last.present) return file;
    // Untouched since that launch (RetroArch saved nothing): what it said then still holds.
    if (!stamp.empty() && stamp == last.stamp) return last.user;
    AutoState s;
    s.save = file.save == last.appended.save ? last.user.save : file.save;
    s.load = file.load == last.appended.load ? last.user.load : file.load;
    return s;
}

// What a launch gives RetroArch: the user's own auto save, never one for Quick Resume (its state is asked for
// at the power off alone), and auto load for the user or for the one launch that resumes.
inline AutoState appendedAutoState(const AutoState& user, bool resumeLaunch) {
    return AutoState{user.save, user.load || resumeLaunch};
}

// The record as it is stored ("<4 digits> <stamp>": the user's save and load, the given save and load), and
// back (present false for anything else).
inline std::string autoStateRecordText(const AutoStateRecord& r) {
    if (!r.present) return std::string();
    std::string t;
    for (bool b : {r.user.save, r.user.load, r.appended.save, r.appended.load}) t += b ? '1' : '0';
    return t + " " + r.stamp;
}

inline AutoStateRecord parseAutoStateRecord(const std::string& text) {
    AutoStateRecord r;
    if (text.size() < 5 || text[4] != ' ' || text.find_first_not_of("01") != 4) return r;
    r.present = true;
    r.user = AutoState{text[0] == '1', text[1] == '1'};
    r.appended = AutoState{text[2] == '1', text[3] == '1'};
    r.stamp = text.substr(5);
    return r;
}

// ---- Quick Resume: a state at the power off, a resume only after a saved one ----

// Whether the close at a power off or a restart asks RetroArch for its state: the game was started with
// Quick Resume on, and it still is (a user who turned it off in the game wants no resume).
inline bool saveAtPowerOff(bool launchedWithQuickResume, bool quickResumeOnNow) {
    return launchedWithQuickResume && quickResumeOnNow;
}

// The record of a power off that saved the game: RetroArch said that its state file is written. Older Linux
// images recorded "graceful" for any clean exit, whether there was a state or not: no resume from that one.
constexpr const char kSavedRecord[] = "saved";
inline bool resumeAllowed(const std::string& record) { return record == kSavedRecord; }

// ---- The auto states Quick Resume made ----
//
// RetroArch has one auto state per game. With Auto Save off and Auto Load on, one that Quick Resume made
// would load at every later launch and put the player back to that evening each time. So a launch notes
// where the game's auto state is (`pending`); once a power off is recorded as saved, the file there now is
// Quick Resume's, kept by its last change and size (`made`); and a later launch that would load it by the
// user's Auto Load alone puts it aside: renamed, never deleted. A file that changed since is the user's.

struct QuickResumeStates {
    std::string pending;                                      // the last launch's auto state path, "" for none
    std::vector<std::pair<std::string, std::string>> made;    // path, stamp; the newest last
};

constexpr std::size_t kMaxStates = 500;

// The list as its file has it: "pending\t<path>", then "<stamp>\t<path>" lines.
inline QuickResumeStates quickResumeStatesIn(const std::string& text) {
    QuickResumeStates s;
    for (const std::string& line : detail::lines(text)) {
        const std::size_t tab = line.find('\t');
        if (tab == std::string::npos || tab == 0 || tab + 1 == line.size()) continue;
        if (line.compare(0, tab, "pending") == 0) {
            s.pending = line.substr(tab + 1);
        } else {
            s.made.emplace_back(line.substr(tab + 1), line.substr(0, tab));
        }
    }
    return s;
}

inline std::string quickResumeStatesText(const QuickResumeStates& s) {
    std::string out;
    if (!s.pending.empty()) out += "pending\t" + s.pending + "\n";
    const std::size_t from = s.made.size() > kMaxStates ? s.made.size() - kMaxStates : 0;
    for (std::size_t i = from; i < s.made.size(); ++i) out += s.made[i].second + "\t" + s.made[i].first + "\n";
    return out;
}

// The path a launch notes: only with Quick Resume on and the user's Auto Save off (with it on, every auto
// state is the user's). A path the file cannot hold is not noted.
inline std::string pendingFor(bool quickResume, const AutoState& user, const std::string& statePath) {
    const bool noted = quickResume && !user.save && statePath.find_first_of("\t\r\n") == std::string::npos;
    return noted ? statePath : std::string();
}

// A power off was recorded as saved: the pending path's file, with `stamp` now ("" when it is not there), is
// Quick Resume's.
inline void noteSaved(QuickResumeStates* s, const std::string& stamp) {
    const std::string path = std::move(s->pending);
    s->pending.clear();
    if (path.empty() || stamp.empty()) return;
    std::vector<std::pair<std::string, std::string>> made;
    for (auto& m : s->made) {
        if (m.first != path) made.push_back(std::move(m));
    }
    made.emplace_back(path, stamp);
    s->made = std::move(made);
}

// Whether this launch puts the game's auto state aside: it would load by the user's Auto Load alone, and it
// is still the file Quick Resume made.
inline bool putsAside(const QuickResumeStates& s, const AutoState& user, bool resumeLaunch, const std::string& path,
                      const std::string& stamp) {
    if (resumeLaunch || !user.load || user.save || path.empty() || stamp.empty()) return false;
    for (const auto& m : s.made) {
        if (m.first == path) return m.second == stamp;
    }
    return false;
}

// Where it goes: "<name>.nano-resume.state.auto" beside it (".auto" last, which the game list skips). Only
// this ever writes that name, so what is replaced there is an older one of Quick Resume's. "" for a path that
// is no auto state's.
inline std::string asidePath(const std::string& autoPath) {
    const std::string suffix = ".state.auto";
    if (autoPath.size() <= suffix.size() ||
        autoPath.compare(autoPath.size() - suffix.size(), suffix.size(), suffix) != 0)
        return std::string();
    return autoPath.substr(0, autoPath.size() - suffix.size()) + ".nano-resume" + suffix;
}

}  // namespace nanoautostate
}  // namespace android
