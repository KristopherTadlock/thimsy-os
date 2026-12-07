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

// The No / Yes confirmation behind Close Game / Close App, and behind Restart and Power Off in the
// CPU Quick Menu (PLAN.md section 2.2, D12). It opens on No, so a stray press, or A pressed twice,
// never closes anything: only moving to Yes and pressing A does. B, the function button and every
// way the dialog can go away by itself mean No. The XMB dialog and nano-rescue's both run this, so
// they behave the same. No Android code: host-tested.
#pragma once

#include <string>

namespace android {
namespace nanoconfirm {

enum class Choice { No = 0, Yes = 1 };

enum class Key { Up, Down, Left, Right, A, B, Function };

// Ways the dialog closes without an answer.
enum class Cancel {
    OverlayDismissed,  // the overlay went away (function button, Back on the menu behind it)
    TargetGone,        // the app it would close exited by itself
    RescueTookOver,    // the CPU Quick Menu took over; it asks again in its own dialog
};

enum class Result { Open, No, Yes };

class Confirm {
public:
    // Opens the dialog for target (the package, or whatever the caller acts on), on No.
    void open(const std::string& target) {
        mOpen = true;
        mSel = Choice::No;
        mTarget = target;
    }

    bool isOpen() const { return mOpen; }
    Choice selection() const { return mSel; }
    // What Yes acts on: the target captured when the dialog opened, never what has focus later.
    const std::string& target() const { return mTarget; }

    // One key. The options are [No] [Yes] side by side: Left and Up go to No, Right and Down to Yes,
    // with no wrapping. A answers with the selection; B and the function button answer No.
    Result key(Key k) {
        if (!mOpen) return Result::No;
        switch (k) {
            case Key::Left:
            case Key::Up:
                mSel = Choice::No;
                return Result::Open;
            case Key::Right:
            case Key::Down:
                mSel = Choice::Yes;
                return Result::Open;
            case Key::A:
                mOpen = false;
                return mSel == Choice::Yes ? Result::Yes : Result::No;
            case Key::B:
            case Key::Function:
                mOpen = false;
                return Result::No;
        }
        return Result::Open;
    }

    // The dialog went away by itself: always No.
    Result cancel(Cancel) {
        mOpen = false;
        mSel = Choice::No;
        return Result::No;
    }

private:
    bool mOpen = false;
    Choice mSel = Choice::No;
    std::string mTarget;
};

}  // namespace nanoconfirm
}  // namespace android
