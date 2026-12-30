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

// Settings > Programs: the emulators, cores and browser that are files on the games drive, one row each, to
// remove or get back (linux/docs/programs.md 7.3, CU-PROGRAMS). What is there and the requests are the platform's
// (platform/seams/Programs.h): only Linux has any, and nothing here runs elsewhere (NanoMenuRender.cpp asks).
//
// The screen is an ordinary Ps3Level submenu, built again when the seam's changes() moves. The requests wait for
// the session, so they run on a thread of their own and programsTick takes what came of them. Copying shows as a
// percentage on its row, with no dialog: it goes on whatever the menu does, and says so when it is over.

#define LOG_TAG "GammaOSNano"

#include "NanoMenu.h"

#include <stdio.h>

#include <algorithm>
#include <memory>
#include <string>
#include <thread>

#include <utils/Log.h>

#include "NanoFileJob.h"   // sizeText
#include "NanoFrameFlag.h"
#include "NanoI18n.h"
#include "platform/seams/Programs.h"

namespace android {

namespace progs = nanoseam::programs;

namespace {

constexpr const char* kAllPrograms = "*";
enum ProgAction { PROG_CANCEL, PROG_GET, PROG_REMOVE };

// text with the name in it.
std::string named(const char* text, const std::string& name) {
    std::string s = text;
    const size_t at = s.find("%1$s");
    if (at != std::string::npos) s.replace(at, 4, name);
    return s;
}

const char* stateText(progs::State s) {
    switch (s) {
        case progs::State::Missing: return trDyn("Not installed");
        case progs::State::Partly: return trDyn("Not complete");
        case progs::State::Other: return trDyn("Other version");
        case progs::State::Damaged: return trDyn("Damaged");
        case progs::State::Installed:
        case progs::State::Unknown: break;
    }
    return "";
}

}  // namespace

bool NanoMenu::programRefused(const std::string& coreSo, const std::string& pkg, bool game) {
    if (!progs::listed()) return false;
    const std::string why = progs::refusal(coreSo, pkg);
    if (why.empty()) return false;
    ALOGW("programs: %s does not start: %s", coreSo.empty() ? pkg.c_str() : coreSo.c_str(), why.c_str());
    showXmbMessage(trDyn(game ? "The game did not start" : "The app did not start"), why, 300);
    return true;
}

void NanoMenu::programsOpen() {
    Ps3Level lvl;
    buildPrograms(lvl);
    stPush(lvl);
}

void NanoMenu::buildPrograms(Ps3Level& out) {
    out.items.clear();
    out.sel = 0;
    out.screenKind = PROGRAMS;
    out.title = trDyn("Programs");
    const progs::View v = progs::view();
    const std::string percent = v.copying < 0 ? std::string() : std::to_string(v.copying) + "%";
    bool shown = false;   // the percentage has a row
    for (const progs::Row& r : v.rows) {
        Ps3Item it;
        it.label = r.name;
        it.kind = PS3_PROG_ROW;
        it.payloadStr = r.group;
        char version[96] = {};
        if (!r.version.empty()) snprintf(version, sizeof(version), trDyn("Version %s"), r.version.c_str());
        it.desc = version;
        if (!percent.empty() && r.group == v.group) {
            it.value = percent;
            it.desc = named(trDyn("Copying %1$s"), r.name);
            shown = true;
        } else {
            const char* state = stateText(r.state);
            it.value = *state ? std::string(state) : nanofilejob::sizeText((uint64_t)r.bytes);
        }
        out.items.push_back(std::move(it));
    }
    Ps3Item all;
    all.label = trDyn("Get All Back");
    all.kind = PS3_PROG_ROW;
    all.payloadStr = kAllPrograms;
    all.desc = trDyn("Copies every program that is missing or damaged from the update file on the card.");
    if (!percent.empty() && !shown) {
        all.value = percent;
        all.desc = trDyn("Copying the programs");
    }
    out.items.push_back(std::move(all));
}

void NanoMenu::programsSelectRow(const Ps3Item& it) {
    mProgGroup = it.payloadStr;
    const bool all = mProgGroup == kAllPrograms;
    mProgName = all ? std::string(trDyn("Programs")) : it.label;
    const progs::View v = progs::view();
    if (v.copying >= 0 || mProgWork->busy.load()) {
        feInfoDialog(mProgName, trDyn("Programs or an update are being copied. Try again when that is done."));
        return;
    }
    const std::string problem = progs::driveProblem(mProgName);
    if (!problem.empty()) { feInfoDialog(mProgName, problem); return; }
    if (all) {
        if (std::all_of(v.rows.begin(), v.rows.end(),
                        [](const progs::Row& r) { return r.state == progs::State::Installed; })) {
            feInfoDialog(mProgName, trDyn("All programs are installed."));
            return;
        }
        programsStart(false);
        return;
    }
    const auto row = std::find_if(v.rows.begin(), v.rows.end(),
                                  [this](const progs::Row& r) { return r.group == mProgGroup; });
    if (row == v.rows.end()) return;
    if (row->state == progs::State::Installed) { programsRemoveConfirm(); return; }
    std::vector<std::string> options = {trDyn("Cancel"), trDyn("Get Back")};
    mProgActions = {PROG_CANCEL, PROG_GET};
    if (row->state != progs::State::Missing) {
        options.push_back(trDyn("Remove"));
        mProgActions.push_back(PROG_REMOVE);
    }
    stOpenChooser(kDlgProgram, mProgName, options, 1);
}

void NanoMenu::programsChosen(int sel) {
    const int action = sel >= 0 && sel < (int)mProgActions.size() ? mProgActions[sel] : PROG_CANCEL;
    if (action == PROG_GET) programsStart(false);
    else if (action == PROG_REMOVE) mProgAskRemove = true;   // once this dialog has closed (programsTick)
}

void NanoMenu::programsRemoveConfirm() {
    stOpenConfirm(kDlgProgramRemove, mProgName,
                  named(trDyn("Remove %1$s? Your games, saves and settings stay."), mProgName), "Remove");
}

void NanoMenu::programsStart(bool remove) {
    const std::shared_ptr<ProgramsWork> work = mProgWork;
    if (work->busy.exchange(true)) return;
    work->done.store(false);
    work->group = mProgGroup;
    work->remove = remove;
    work->error.clear();
    std::thread([work] {
        nanoThreadNormalPriority();
        work->error = work->remove ? progs::remove(work->group) : progs::get(work->group);
        work->done.store(true);
        FrameFlag::wake();
    }).detach();
}

void NanoMenu::programsTick() {
    const unsigned installs = progs::installs();
    if (installs != mProgInstallsSeen) {
        mProgInstallsSeen = installs;
        mAutoAddDefaultsRead = false;
        loadInstalledApps();
        mPs3CatsStale = true;
        mDisplayDirty = true;
    }
    const unsigned changes = progs::changes();
    if (changes != mProgSeen) {
        mProgSeen = changes;
        for (Ps3Level& lvl : mPs3Stack) {
            if (lvl.screenKind != PROGRAMS) continue;
            const int sel = lvl.sel;   // the rows are the list's: the same ones every time
            buildPrograms(lvl);
            lvl.sel = std::min(sel, (int)lvl.items.size() - 1);
            mDisplayDirty = true;
        }
    }

    // What a dialog of ours would open under or over: as the update's result (otaResultNoticeTick).
    const bool blocked = mBootScreenActive || mSetupWizardActive || mPromptStandalone || mPs3DlgActive || ndsInModal();
    if (mProgAskRemove && !mPs3DlgActive) {
        mProgAskRemove = false;
        programsRemoveConfirm();
        return;
    }
    if (blocked) return;
    if (mProgWork->done.load()) {
        mProgWork->done.store(false);
        const std::string error = mProgWork->error;
        mProgWork->busy.store(false);
        if (!error.empty()) { feInfoDialog(mProgName, error); mDisplayDirty = true; return; }
    }
    std::string group, error;
    if (progs::takeResult(&group, &error) && !(group.empty() && mOverlayMode)) {
        std::string name = trDyn("Programs");
        for (const progs::Row& r : progs::view().rows)
            if (r.group == group) name = r.name;
        if (!error.empty()) feInfoDialog(name, error);
        else if (group == kAllPrograms) photoShowBanner(trDyn("All programs are installed."));
        else if (!group.empty())   // else another Nano asked, and what for is not known here
            photoShowBanner(named(trDyn("%1$s is installed."), name));
        mDisplayDirty = true;
        return;
    }
    if (mProgEmptyDone || mProgEmptySeen == changes || mOverlayMode || quickMenuOpen()) return;
    mProgEmptySeen = changes;
    const std::string empty = progs::emptyNotice();
    if (empty.empty()) return;
    mProgEmptyDone = true;
    progs::emptyNoticeShown();
    feInfoDialog(trDyn("Programs"), empty);
    mDisplayDirty = true;
}

}  // namespace android
