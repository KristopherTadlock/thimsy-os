// LibraryRead: whether the game library is known yet, and SetupScan: the scan made while the setup
// wizard is up (see NanoMenu.h). Header-only and free of Android dependencies so the host tests can exercise it.
#pragma once

#include <stdint.h>

#include <string>
#include <utility>

namespace android {

// A scan that started before the drives of this start were mounted reads their folders as empty, so
// its result does not say that there are no games. The library is known after the first scan that
// started with the drives in. The render thread only.
class LibraryRead {
public:
    bool known() const { return mKnown; }
    // A scan starts; drivesIn: nanoseam::romFoldersReady() at that moment.
    void scanStarted(bool drivesIn) { mDrivesIn = drivesIn; }
    // Its result was taken in; again: another scan was asked for meanwhile, so parts of this one may
    // have been dropped. True when the library is known from here on.
    bool resultIn(bool again) {
        if (mKnown || !mDrivesIn || again) return false;
        mKnown = true;
        return true;
    }
    // The drives came in after the last scan had started: scan again now, not at the next periodic
    // scan. drivesIn() reads files, so it is asked every two seconds at most and never once known.
    template <typename DrivesIn>
    bool scanDue(int64_t nowMs, DrivesIn drivesIn) {
        if (mKnown || nowMs < mNextLookMs) return false;
        mNextLookMs = nowMs + 2000;
        return drivesIn();
    }

private:
    bool mKnown = false;
    bool mDrivesIn = false;
    int64_t mNextLookMs = 0;
};

// The scan of the games made under the setup wizard's last pages (CU-SETUP-WORK-1), so the first home has
// its lists. What it found is not taken before the wizard ends, and only when nothing it read from has
// changed since: places is the mounted drives and ES-DE's ROM folder. The wizard's end scans again
// either way.
class SetupScan {
public:
    // Not while the first start still copies, nor on the page that moves files.
    static bool may(bool platform, bool copied, bool moving) { return platform && copied && !moving; }
    void start(std::string places) {
        mBegun = true;
        mPlaces = std::move(places);
    }
    bool begun() const { return mBegun; }
    bool stale(const std::string& placesNow) const { return mBegun && mPlaces != placesNow; }
    // A drive came or went since, asked while the wizard is up: the same card taken out and put back is
    // mounted with the same text, so the wizard's end alone cannot tell. (places is the mounts' text,
    // an empty line, the ROM folder.)
    bool remounted(const std::string& mountsNow) const {
        return mBegun && mPlaces.compare(0, mountsNow.size() + 1, mountsNow + "\n") != 0;
    }
    // Its result waits: the lists stay as they are while the wizard is up.
    bool holds(bool wizardUp) const { return mBegun && wizardUp; }
    void forget() {
        mBegun = false;
        mPlaces.clear();
    }

private:
    bool mBegun = false;
    std::string mPlaces;
};

}  // namespace android
