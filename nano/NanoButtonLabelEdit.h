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

// The Button Map's edit mode (wiibmap53): a pure state machine over the rows of the table shown, by
// their label ids (Row.control). The caller turns the pad's buttons, by position through the pad that
// sent them, into keys, does what each command says (the keyboard for Edit, the labels file for the
// resets) and rebuilds the rows after a change; the selection stays on the same control.
//
//   Up / Down (held: repeats)   the row above / below, stopping at the ends
//   L1 / R1                     a page up / down
//   OK (Nano's)                 Edit(row): type its label
//   North                       ResetOne(row): back to Thimsy's label (or none)
//   Select                      the "Reset all labels for this game?" box, on No
//   Back                        Leave
//   in the box: Left / Up No, Right / Down Yes, OK answers (Yes: ResetAll), Back and Select No
//   tap a row                   select it; tap the selected row: Edit(row)
#pragma once

#include <string>
#include <vector>

#include "NanoConfirm.h"

namespace android {
namespace bmap {
namespace labels {

class Editor {
public:
    enum class Key { Up, Down, PageUp, PageDown, Left, Right, Ok, North, Select, Back };
    enum class Cmd {
        kNone,        // nothing changed
        kMoved,       // the selection or the box changed: redraw
        kEdit,        // open the keyboard for row()
        kResetOne,    // remove the user's label of row()
        kResetAll,    // remove every label of the game
        kLeave,       // leave edit mode
    };

    // Opens on the rows' controls (one per table row, "" for a row that has none), the first selected.
    void open(const std::vector<std::string>& controls, int pageRows = 8);
    bool isOpen() const { return mOpen; }
    void close() { mOpen = false; mConfirm.cancel(nanoconfirm::Cancel::OverlayDismissed); }
    // The rows again after a change: the same control stays selected (else the same place, clamped).
    void rebuild(const std::vector<std::string>& controls);
    void setPageRows(int n) { mPage = n > 0 ? n : 1; }

    int row() const { return mSel; }
    const std::string& control() const;
    bool confirmOpen() const { return mConfirm.isOpen(); }
    bool confirmOnYes() const { return mConfirm.selection() == nanoconfirm::Choice::Yes; }

    Cmd key(Key k);
    Cmd tap(int row);   // a row of the table; -1: outside the rows (nothing)

private:
    bool move(int to);
    std::vector<std::string> mControls;
    int mSel = 0;
    int mPage = 8;
    bool mOpen = false;
    nanoconfirm::Confirm mConfirm;
};

}  // namespace labels
}  // namespace bmap
}  // namespace android
