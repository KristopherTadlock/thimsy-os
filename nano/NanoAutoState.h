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

// A key's value in a RetroArch settings file's text, without its quotes; "" when it is not there. The last
// one counts.
inline std::string valueIn(const std::string& cfgText, const std::string& key) {
    std::string value;
    for (const std::string& raw : detail::lines(cfgText)) {
        const std::string line = detail::trimmed(raw);
        const std::size_t eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        if (detail::trimmed(line.substr(0, eq)) != key) continue;
        value = detail::trimmed(line.substr(eq + 1));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
    }
    return value;
}

// The two keys in retroarch.cfg's text; RetroArch's default for either is off.
inline AutoState autoStateIn(const std::string& cfgText) {
    auto on = [&cfgText](const char* key) {
        const std::string value = valueIn(cfgText, key);
        return value == "true" || value == "1";
    };
    return AutoState{on("savestate_auto_save"), on("savestate_auto_load")};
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
// where the game's auto state is and which file is there (`pending`). Once a power off is recorded as saved,
// a file there that is no longer that one is Quick Resume's, kept by its last change and size (`made`). The
// first launch that loads it, the resume or one with the user's Auto Load, marks it `used`; the next one that
// would load it again puts it aside: renamed, never deleted. A file that changed since is the user's.

struct MadeState {
    std::string path;
    std::string stamp;
    bool used = false;   // a launch has loaded it
};

struct QuickResumeStates {
    std::string pending;           // the last launch's auto state path, "" for none
    std::string pendingStamp;      // the file that was there at that launch, "" for none
    std::vector<MadeState> made;   // the newest last
};

constexpr std::size_t kMaxStates = 500;

// The list as its file has it: "pending <stamp>\t<path>", then "<stamp>\t<path>" lines, "used <stamp>\t<path>"
// for one that was loaded.
inline QuickResumeStates quickResumeStatesIn(const std::string& text) {
    QuickResumeStates s;
    const std::string pending = "pending ", used = "used ";
    for (const std::string& line : detail::lines(text)) {
        const std::size_t tab = line.find('\t');
        if (tab == std::string::npos || tab == 0 || tab + 1 == line.size()) continue;
        const std::string path = line.substr(tab + 1);
        std::string stamp = line.substr(0, tab);
        if (stamp.compare(0, pending.size(), pending) == 0) {
            s.pending = path;
            s.pendingStamp = stamp.substr(pending.size());
            continue;
        }
        const bool isUsed = stamp.compare(0, used.size(), used) == 0;
        if (isUsed) stamp.erase(0, used.size());
        s.made.push_back(MadeState{path, stamp, isUsed});
    }
    return s;
}

inline std::string quickResumeStatesText(const QuickResumeStates& s) {
    std::string out;
    if (!s.pending.empty()) out += "pending " + s.pendingStamp + "\t" + s.pending + "\n";
    const std::size_t from = s.made.size() > kMaxStates ? s.made.size() - kMaxStates : 0;
    for (std::size_t i = from; i < s.made.size(); ++i)
        out += (s.made[i].used ? "used " : "") + s.made[i].stamp + "\t" + s.made[i].path + "\n";
    return out;
}

// The path a launch notes: only with Quick Resume on and the user's Auto Save off (with it on, every auto
// state is the user's). A path the file cannot hold is not noted.
inline std::string pendingFor(bool quickResume, const AutoState& user, const std::string& statePath) {
    const bool noted = quickResume && !user.save && statePath.find_first_of("\t\r\n") == std::string::npos;
    return noted ? statePath : std::string();
}

// A power off was recorded as saved: the pending path's file, with `stamp` now ("" when it is not there), is
// Quick Resume's. Not one that is still as it was at the launch: that power off wrote its state elsewhere (a
// core's or a game's own state folder), and this file is what it was before, the user's or an older one of
// Quick Resume's.
inline void noteSaved(QuickResumeStates* s, const std::string& stamp) {
    const std::string path = std::move(s->pending), before = std::move(s->pendingStamp);
    s->pending.clear();
    s->pendingStamp.clear();
    if (path.empty() || stamp.empty() || stamp == before) return;
    std::vector<MadeState> made;
    for (MadeState& m : s->made) {
        if (m.path != path) made.push_back(std::move(m));
    }
    made.push_back(MadeState{path, stamp, false});
    s->made = std::move(made);
}

// The entry for the file now at `path`, when it is still the one Quick Resume made; else null.
inline const MadeState* madeAt(const QuickResumeStates& s, const std::string& path, const std::string& stamp) {
    if (path.empty() || stamp.empty()) return nullptr;
    for (const MadeState& m : s.made) {
        if (m.path == path) return m.stamp == stamp ? &m : nullptr;
    }
    return nullptr;
}

// What a launch does with the game's auto state. gameLoads: an override of the user's turns Auto Load on for
// this game alone (a core's, a folder's or the game's own file, which RetroArch reads over what a launch
// gives it); asked only when the answer matters.
//   Nothing: not Quick Resume's, or no launch loads it, or the user's Auto Save goes on from it.
//   Use: this launch loads it, the first to do so (the resume, always): noteUsed().
//   PutAside: a launch had it already: renamed to asidePath(), then forget().
enum class StateUse { Nothing, Use, PutAside };
template <typename GameLoads>
StateUse stateUseFor(const QuickResumeStates& s, const AutoState& user, bool resumeLaunch, const std::string& path,
                     const std::string& stamp, GameLoads&& gameLoads) {
    const MadeState* m = user.save ? nullptr : madeAt(s, path, stamp);
    if (m == nullptr || !(resumeLaunch || user.load || gameLoads())) return StateUse::Nothing;
    return m->used && !resumeLaunch ? StateUse::PutAside : StateUse::Use;
}

inline void noteUsed(QuickResumeStates* s, const std::string& path) {
    for (MadeState& m : s->made) {
        if (m.path == path) m.used = true;
    }
}

// Put aside: a user who gives it its old name back has made it theirs.
inline void forget(QuickResumeStates* s, const std::string& path) {
    std::vector<MadeState> made;
    for (MadeState& m : s->made) {
        if (m.path != path) made.push_back(std::move(m));
    }
    s->made = std::move(made);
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
