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

#ifndef GAMMAOS_NANO_WIFI_RADIO_H
#define GAMMAOS_NANO_WIFI_RADIO_H

// The Wi-Fi radio just switched on, and the scan the player asked for. The radio takes seconds to
// follow its switch (Linux starts wpa_supplicant, Android's bridge answers before the radio is up),
// and a scan or a connect sent before that is lost. These rules say what the screens show meanwhile,
// when the scan is sent again and how long a connect waits. Pure (no Android, no Nano headers), the same on both builds; the
// wiring is in NanoMenuSettings.cpp (toggleWifiRadio, wifiScanThreadFunc, wifiConnectReady) and NanoMenuPS3Menu.cpp
// (the network wizard). Host test: test/unit/NanoWifiRadio_test.cpp.

#include <cstdint>

namespace nanowifi {

// How long a switched radio is shown as asked before it has followed. Linux's D30net alone may wait
// 5 s for the interface. After it the screens show what the radio reports, so a device whose Wi-Fi
// never comes up says so.
constexpr int64_t kRadioHoldMs = 12000;
// The scan page ends after this long whatever happened: the network list says the rest.
constexpr int64_t kScanPageMaxMs = 15000;

// The radio was asked to be WANT (1 on, 0 off, -1 never asked) and may still be on its way there.
inline bool radioPending(int want, int64_t nowMs, int64_t untilMs) {
    return want >= 0 && nowMs < untilMs;
}

// The state the screens show for the REPORTED one.
inline bool radioShown(bool reported, int want, int64_t nowMs, int64_t untilMs) {
    return radioPending(want, nowMs, untilMs) ? want == 1 : reported;
}

// A connect asked for while the radio is still coming on (a network entered by hand in the setup): its
// worker waits here until the radio is on, the hold has passed (AWAITED), or a newer attempt has taken
// over (CURRENT is false). True when it had to wait.
constexpr int kRadioStepMs = 500;
template <class Awaited, class IsOn, class Current, class SleepMs>
bool waitForRadio(Awaited awaited, IsOn isOn, Current current, SleepMs sleepMs) {
    bool waited = false;
    while (awaited() && current() && !isOn()) {
        sleepMs(kRadioStepMs);
        waited = true;
    }
    return waited;
}

// The wizard's "Scanning..." page may go on to the network list. TURNEDON: this scan had to turn the
// radio on, so the page also waits for the first networks in range (NETWORKS); otherwise it only has its short dwell,
// and the list says that the search goes on.
inline bool scanPageDone(int64_t shownMs, int64_t dwellMs, bool turnedOn, int networks, bool scanning) {
    if (shownMs < dwellMs) return false;
    return !turnedOn || networks > 0 || !scanning || shownMs >= kScanPageMaxMs;
}

// What the scan thread does between two looks at the list: a scan at once, then looks every 3 s,
// 30 more while nothing was found, with a new scan every fifth. A radio that comes on meanwhile
// starts this over, so that its first scan does not wait for the next fifth look.
class ScanPlan {
 public:
    struct Step {
        bool done;     // the scan is over
        bool scan;     // send a scan now
        int tenths;    // then wait this long (tenths of a second) and look again
    };

    // RADIOON: what the look reported. AWAITED: the radio was switched on and has not followed yet.
    // NETWORKS: how many the list has now.
    Step next(bool radioOn, bool awaited, int networks) {
        // At most a few times, so a radio that comes and goes cannot keep the thread for ever.
        if (radioOn && !wasOn_ && step_ > 0 && restarts_ < 3) {
            step_ = 0;
            restarts_++;
        }
        wasOn_ = radioOn;
        const bool waiting = awaited && !radioOn;
        // Networks listed before the radio is on are only the saved ones: the scan is still to come.
        if (step_ > 30 || (step_ > 0 && networks > 0 && !waiting)) return {true, false, 0};
        // Only looks until the radio is on (the hold ends this).
        if (step_ > 0 && waiting) return {false, false, 10};
        const bool scan = step_ == 0 || (step_ - 1) % 5 == 0;
        step_++;
        return {false, scan, waiting ? 10 : 30};
    }

 private:
    int step_ = 0;
    int restarts_ = 0;
    bool wasOn_ = false;
};

}  // namespace nanowifi

#endif  // GAMMAOS_NANO_WIFI_RADIO_H
