// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The boot's deferred work, as its readers name it: rcD's two breadcrumbs, the key the session sets
// when it has reaped rcD, the keys of the first drive scan, and how long anyone waits for either (linux/docs/init.md, "Breadcrumbs";
// linux/docs/session.md, "/run/thimsy/volumes.json"; DECISIONS.md CU-SESSION-ROWS-1, CU-GROUP-W40-1).
// Two programs must agree on them: thimsy-session (core/DeferredWatch.h, Session.cpp) must not hold
// its key back longer than Nano waits for it (nano/platform/linux/BootMarks.h). Header only, no
// library.
//
// The writers are shell: init/lib.sh's thimsy_mark, called by rcD, spells the same names itself. The
// tests on both sides keep the names as text, so a change here that the scripts do not follow fails.
#pragma once

namespace thimsy {
namespace bootmarks {

// S00base's folder, root's own and 0755: every reader but root only reads it.
inline constexpr const char* kDir = "/run/thimsy/boot";
// Before the first deferred script and after the last. Each file's text is the seconds since boot as
// /proc/uptime's first field gives them (CLOCK_BOOTTIME).
inline constexpr const char* kDeferredStart = "deferred-start";
inline constexpr const char* kDeferredDone = "deferred-done";
// D61ports' work in the background after deferred-done has ended, well or not, or there was none
// (CU-PM-READY-14): the setup wizard waits for it.
inline constexpr const char* kPortsDone = "ports-done";
// "1" once rcD has finished AND the session has read the uevents that were waiting then; "0" from the
// session's start until that.
inline constexpr const char* kDeferredDoneKey = "sys.thimsy.boot.deferred_done";
// "1" once the session's drive list holds the drives that were in at boot, "0" until then: at the end of
// rcD at the latest, and before it when the boot card has its games drive already (every start but the
// first, where D60firstboot makes it), as rcD then holds its other scripts back until Nano's menu shows
// (BOOT-1500). For a reader that waits for the drives only (Nano's games scan). One that needs all of
// rcD's work done waits for kDeferredDoneKey.
inline constexpr const char* kDrivesScannedKey = "sys.thimsy.boot.drives_scanned";
// D10cards' "1": the kernel has been asked to announce every drive that was in, and those uevents are in
// the session's socket.
inline constexpr const char* kCardsSentKey = "sys.thimsy.boot.cards_sent";
// How long after deferred-start the end of the deferred work is waited for: an rcD that was killed, or
// hangs in a script, must hold nothing up for the whole boot.
inline constexpr double kDeferredGiveUpSec = 300.0;

}  // namespace bootmarks
}  // namespace thimsy
