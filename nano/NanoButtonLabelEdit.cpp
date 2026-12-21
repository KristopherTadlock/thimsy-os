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

#include "NanoButtonLabelEdit.h"

#include <algorithm>

namespace android {
namespace bmap {
namespace labels {

void Editor::open(const std::vector<std::string>& controls, int pageRows) {
    mControls = controls;
    mSel = 0;
    mPage = pageRows > 0 ? pageRows : 1;
    mOpen = true;
    mConfirm.cancel(nanoconfirm::Cancel::OverlayDismissed);
}

void Editor::rebuild(const std::vector<std::string>& controls) {
    const std::string was = control();
    const int at = mSel;
    mControls = controls;
    mSel = std::max(0, std::min(at, (int)mControls.size() - 1));
    if (was.empty()) return;
    for (size_t i = 0; i < mControls.size(); i++)
        if (mControls[i] == was) { mSel = (int)i; return; }
}

const std::string& Editor::control() const {
    static const std::string kNone;
    return mSel >= 0 && mSel < (int)mControls.size() ? mControls[mSel] : kNone;
}

bool Editor::move(int to) {
    if (mControls.empty()) return false;
    to = std::max(0, std::min(to, (int)mControls.size() - 1));
    if (to == mSel) return false;
    mSel = to;
    return true;
}

Editor::Cmd Editor::key(Key k) {
    if (!mOpen) return Cmd::kNone;
    if (mConfirm.isOpen()) {
        nanoconfirm::Result r = nanoconfirm::Result::Open;
        switch (k) {
            case Key::Left: case Key::Up: r = mConfirm.key(nanoconfirm::Key::Left); break;
            case Key::Right: case Key::Down: r = mConfirm.key(nanoconfirm::Key::Right); break;
            case Key::Ok: r = mConfirm.key(nanoconfirm::Key::A); break;
            case Key::Back: case Key::Select: r = mConfirm.key(nanoconfirm::Key::B); break;
            default: return Cmd::kNone;
        }
        return r == nanoconfirm::Result::Yes ? Cmd::kResetAll : Cmd::kMoved;
    }
    const bool have = !mControls.empty();
    switch (k) {
        case Key::Up: return move(mSel - 1) ? Cmd::kMoved : Cmd::kNone;
        case Key::Down: return move(mSel + 1) ? Cmd::kMoved : Cmd::kNone;
        case Key::PageUp: return move(mSel - mPage) ? Cmd::kMoved : Cmd::kNone;
        case Key::PageDown: return move(mSel + mPage) ? Cmd::kMoved : Cmd::kNone;
        case Key::Ok: return have ? Cmd::kEdit : Cmd::kNone;
        case Key::North: return have ? Cmd::kResetOne : Cmd::kNone;
        case Key::Select:
            mConfirm.open("reset-all");
            return Cmd::kMoved;
        case Key::Back: return Cmd::kLeave;
        case Key::Left: case Key::Right: return Cmd::kNone;
    }
    return Cmd::kNone;
}

Editor::Cmd Editor::tap(int row) {
    if (!mOpen || mConfirm.isOpen() || row < 0 || row >= (int)mControls.size()) return Cmd::kNone;
    if (row == mSel) return Cmd::kEdit;
    mSel = row;
    return Cmd::kMoved;
}

}  // namespace labels
}  // namespace bmap
}  // namespace android
