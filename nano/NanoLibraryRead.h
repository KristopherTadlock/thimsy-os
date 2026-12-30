// LibraryRead: whether the game library is known yet (see NanoMenu.h). Free of Android dependencies so the host
// tests can exercise it. The Rust is rust/crates/nano-core/src/library_read.rs.
#pragma once

#include <stdint.h>

#include "NanoFfiCall.h"

namespace android {

// A scan that started before the drives of this start were mounted reads their folders as empty, so
// its result does not say that there are no games. The library is known after the first scan that
// started with the drives in. The render thread only.
class LibraryRead {
public:
    bool known() const { return mKnown; }
    // A scan starts; drivesIn: nanoseam::romFoldersReady() at that moment.
    void scanStarted(bool drivesIn) { mRead.call<void>(nano_ffi_library_read_scan_started, drivesIn); }
    // Its result was taken in; again: another scan was asked for meanwhile, so parts of this one may
    // have been dropped. True when the library is known from here on.
    bool resultIn(bool again) {
        const bool from = mRead.call<bool>(nano_ffi_library_read_result_in, again);
        mKnown = mKnown || from;
        return from;
    }
    // The drives came in after the last scan had started: scan again now, not at the next periodic
    // scan. drivesIn() reads files, so it is asked every two seconds at most and never once known.
    template <typename DrivesIn>
    bool scanDue(int64_t nowMs, DrivesIn drivesIn) {
        return !mKnown && mRead.call<bool>(nano_ffi_library_read_look_due, nowMs) && drivesIn();
    }

private:
    nanoffi::Object mRead{nano_ffi_library_read, nano_ffi_library_read_free, nullptr};
    bool mKnown = false;   // the Rust's, for a look every frame
};

}  // namespace android
