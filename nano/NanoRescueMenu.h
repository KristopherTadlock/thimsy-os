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

// The CPU Quick Menu's model (PLAN.md section 4.5): its rows for what has focus, the line saying
// why it is up, the cursor, and the No / Yes confirmation behind Close, Restart and Power Off
// (NanoConfirm.h, D12). nano-rescue draws it (NanoCpuRaster.h) and acts on what it returns. No
// Android code: host-tested.
//
//   Quick Menu
//   The game isn't responding.
// > Close Game          (Close App; only while an app or game has focus, never in Nano's menus)
//   Resume
//   Restart
//   Power Off
#pragma once

#include <string>
#include <vector>

#include "NanoCloseLabel.h"
#include "NanoConfirm.h"
#include "NanoFocus.h"
#include "NanoGpuStall.h"

namespace android {
namespace nanorescuemenu {

enum class Row { Close, Resume, Restart, PowerOff };

struct Context {
    nanofocus::Focus focus;
    nanostall::Verdict reason = nanostall::Verdict::Stall;
    bool mapRequested = false;   // the summon was for the controller view (D9)
    std::string targetName;      // the name the Close dialog shows (nanoclose::displayName)
};

// English keys (translated by NanoI18n where the fonts allow, PLAN.md D10).
constexpr const char* kTitle = "Quick Menu";
constexpr const char* kGameStuck = "The game isn't responding.";
constexpr const char* kAppStuck = "The app isn't responding.";
constexpr const char* kNoGraphics = "Graphics aren't available.";
constexpr const char* kForcedOn = "CPU Quick Menu is on.";
constexpr const char* kNoMap = "The controller view isn't available.";
constexpr const char* kResume = "Resume";
constexpr const char* kRestart = "Restart";
constexpr const char* kPowerOff = "Power Off";
constexpr const char* kRestartTitle = "Restart?";
constexpr const char* kPowerOffTitle = "Power Off?";
constexpr const char* kRestartBody = "The system will restart. Anything you haven't saved will be lost.";
constexpr const char* kPowerOffBody = "The system will power off. Anything you haven't saved will be lost.";
constexpr const char* kNo = "No";
constexpr const char* kYes = "Yes";

inline std::vector<Row> rows(const Context& c) {
    std::vector<Row> r;
    if (c.focus.any()) r.push_back(Row::Close);
    r.push_back(Row::Resume);
    r.push_back(Row::Restart);
    r.push_back(Row::PowerOff);
    return r;
}

inline const char* rowLabel(Row row, const nanofocus::Focus& f) {
    switch (row) {
        case Row::Close: return nanoclose::label(f);
        case Row::Resume: return kResume;
        case Row::Restart: return kRestart;
        case Row::PowerOff: return kPowerOff;
    }
    return "";
}

// Why the menu is up.
inline const char* statusLine(const Context& c) {
    switch (c.reason) {
        case nanostall::Verdict::Forced: return kForcedOn;
        case nanostall::Verdict::GpuUnavailable:
        case nanostall::Verdict::OverlayDead: return kNoGraphics;
        default:
            if (!c.focus.any()) return kNoGraphics;
            return c.focus.game() ? kGameStuck : kAppStuck;
    }
}

// The second line, when the controller view was asked for (D9). Empty when there is none.
inline const char* secondLine(const Context& c) { return c.mapRequested ? kNoMap : ""; }

// What a key did.
enum class Outcome {
    None,         // nothing changed
    Moved,        // the cursor moved
    ConfirmOpen,  // a confirmation dialog opened (or its selection moved)
    ConfirmNo,    // the dialog closed with No: back on the menu
    Resume,       // close the CPU menu and thaw the app
    Close,        // Yes on Close Game / Close App
    Restart,      // Yes on Restart
    PowerOff,     // Yes on Power Off
};

class Menu {
public:
    void open(const Context& c) {
        mCtx = c;
        mRows = rows(c);
        mSel = 0;   // Close when it is shown (the stuck app is why the menu is up), else Resume
        mConfirm = nanoconfirm::Confirm();
    }

    const Context& context() const { return mCtx; }
    const std::vector<Row>& rowList() const { return mRows; }
    int selection() const { return mSel; }
    Row selectedRow() const { return mRows[mSel]; }
    bool confirmOpen() const { return mConfirm.isOpen(); }
    const nanoconfirm::Confirm& confirm() const { return mConfirm; }
    Row confirmRow() const { return mConfirmRow; }

    // The open dialog's title and body.
    std::string confirmTitle() const {
        switch (mConfirmRow) {
            case Row::Close: return nanoclose::confirmTitle(mCtx.focus);
            case Row::Restart: return kRestartTitle;
            case Row::PowerOff: return kPowerOffTitle;
            default: return "";
        }
    }
    // The body's format and its one argument (the Close body names the app; the others take none).
    const char* confirmBodyFormat() const {
        switch (mConfirmRow) {
            case Row::Close: return nanoclose::kCloseBody;
            case Row::Restart: return kRestartBody;
            case Row::PowerOff: return kPowerOffBody;
            default: return "";
        }
    }

    // Navigation: D-pad / stick up and down wrap; A chooses; B and the function button resume.
    Outcome key(nanoconfirm::Key k) {
        using nanoconfirm::Key;
        if (mConfirm.isOpen()) {
            const nanoconfirm::Result r = mConfirm.key(k);
            if (r == nanoconfirm::Result::Open) return Outcome::ConfirmOpen;
            if (r == nanoconfirm::Result::No) return Outcome::ConfirmNo;
            switch (mConfirmRow) {
                case Row::Close: return Outcome::Close;
                case Row::Restart: return Outcome::Restart;
                case Row::PowerOff: return Outcome::PowerOff;
                default: return Outcome::None;
            }
        }
        const int n = (int)mRows.size();
        switch (k) {
            case Key::Up:
                mSel = (mSel + n - 1) % n;
                return Outcome::Moved;
            case Key::Down:
                mSel = (mSel + 1) % n;
                return Outcome::Moved;
            case Key::Left:
            case Key::Right:
                return Outcome::None;
            case Key::B:
            case Key::Function:
                return Outcome::Resume;
            case Key::A:
                switch (mRows[mSel]) {
                    case Row::Resume: return Outcome::Resume;
                    case Row::Close:
                        mConfirmRow = Row::Close;
                        mConfirm.open(mCtx.focus.pkg);
                        return Outcome::ConfirmOpen;
                    case Row::Restart:
                    case Row::PowerOff:
                        mConfirmRow = mRows[mSel];
                        mConfirm.open("");
                        return Outcome::ConfirmOpen;
                }
        }
        return Outcome::None;
    }

    // The app the Close dialog was for went away, or the menu is closing: the dialog answers No.
    void cancelConfirm(nanoconfirm::Cancel why) {
        if (mConfirm.isOpen()) mConfirm.cancel(why);
    }

private:
    Context mCtx;
    std::vector<Row> mRows;
    int mSel = 0;
    nanoconfirm::Confirm mConfirm;
    Row mConfirmRow = Row::Close;
};

}  // namespace nanorescuemenu
}  // namespace android
