# Adversarial review: `nano/NanoUsbGuard.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (476 lines). The file is
byte-identical at current linux-next tip `3f3bc53d` (blob
`ecac187aa` at both), so every finding stands at tip.
Deduped against PR #160: the `NanoUsbGuard_test.cpp` review
already filed the subject's partial-`/proc`-read double-count
in `MtpCount`, stall detail being best-effort in production,
multi-file watch disarm, stall armed across a gap, self-oracle
constants/process names, single-instance identity, clock-fake
divergence, `isStoragePath(nullptr)` UB, parser edges,
`dockWakeInput` bounds and concurrency/restart being
unmodelled; the `NanoUsbGuard.h` review filed the contract
edges (consume-on-look `DpAltFlag`, Android facts in `[core]`,
clock domains, bool-soup signatures, bare-pid identity,
nullable predicate); the `NanoMenuMtp.cpp` review filed the
caller glue. Those are cited, not re-raised. Below is what
the `.cpp` bodies themselves do that none of those covered.

Evidence: the file and header read in full at base; call sites
checked in `NanoMenuMtp.cpp` (host search, thread/file reads,
watchdog, activity tick, responder look); behaviours
probe-verified with a small program compiled against the
base extract (results quoted inline). No device, Android or
Linux-responder run.

## Architecture verdict

The shape is right: pure state machines and parsers with the
device-evidence reasoning written down, caller does `/proc`
and property writes, and the genuinely shared counting
(`MtpCount`/`Activity`/`Writing`) is parameterised by a
thread predicate so Linux's responder reuses it. Weaknesses
are failure honesty at the joins: decisions are consumed
before they are applied, a rate threshold silently decides
which transfers exist at all, host identity is latched by
the first evidence that found it, and one unreadable look
discards holds that exist precisely to ride out uncertainty.

## Medium-high

### 1. The stall reset is consumed before it is applied, and a suppressed second stall is lost for good

`Stall::update` (`:325-330`) disarms, clears the watch and
stamps `resetMs_` *before* returning true. The caller
(`NanoMenuMtp.cpp:1304-1313`) then applies the reset only
`if (mUsbOnline && mUsbRoleOk)`; otherwise it logs "not set
up again" and the decision is gone — no retry when the role
settles a second later, because the watch that produced it
no longer exists and re-arming needs fresh movement, which
a stuck transfer by definition does not produce. The same
consumption happens if `usbApplyAsync` itself fails to set
the functions. This is the `DpAltFlag` consume-before-done
shape the header review filed, in the one place where the
lost edge is a wedged copy.

The retry suppression has the same loss built in. Probe: a
stall resets at t=28 s; files move again at t=29 s (re-armed);
the transfer stalls again and stays stuck. The second
decision falls inside `kStallRetryMs` of the first, so
`update` disarms and returns false — and nothing ever
re-evaluates it after the retry window expires (probe: no
reset through t=228 s, `armed=0, watching=0`). "At most one
reset per `kStallRetryMs`" (header) is implemented as "a
second stall inside the window is never reset", although
the movement between the stalls is exactly the evidence
that this is a new jam, not the old one failing to clear.

### 2. A slow transfer never exists: stall arming and Writing both require 256 KiB/s in one look

`Stall` arms only when a single look's movement reaches
`kActiveBytesPerSec` (`:272-276`). Probe: 100 KiB/s sustained
for 10 s into a fresh open file, then quiet with the file
still open for 70 s — `armed` never set, no watch, no reset.
A copy throttled by a slow card below the threshold for its
whole life — the card class the stall comments spend the
most words on — can jam halfway and the watchdog will never
see it, because arming is gated on the same rate that
defines "in use" for the wakelock, where a threshold is a
deliberate trade. For the stall it is not stated anywhere:
the header says "a transfer moved files, then the host went
quiet".

`Writing` has the matching hole at its start: `receiving`
only *refreshes* an already-true `writing_` (`:347-348`).
Probe: slow receive from the first look (`receiving=true`,
1 KiB/s) leaves `writing` false throughout, so card scans
compete with exactly the slow receive they are meant to
wait for. On Linux the responder look passes
`receiving=false` always (`NanoMenuMtp.cpp:1369`), so there
a slow write never holds scans at all. Once any look crosses
the rate both work; a transfer that never does is invisible
to both.

### 3. `MtpCount` credits a first-counted thread with its whole lifetime

A thread absent from `last_` contributes all of its
`rchar`/`wchar` (`:169-176`), on the comment's assumption
that it "started after [the last look]". That assumption
fails for a thread that existed before the baseline but is
first *counted* later: its `comm` set after creation
(`pthread_setname_np` runs after the thread starts moving
data), a pooled worker renamed to `AsyncIO work` for its
first file, or an `MtpServer` event thread that was already
running when the host was found by name and only appears
once named. Probe: baseline look with no counted threads,
next look one `MtpServer` thread at 5 MB/5 MB — `moved`
jumps 10 MB, `written` 5 MB, for movement that may predate
the baseline entirely. That phantom jump arms `Stall`,
fires `Activity`/`Writing` holds and counts as a transfer
that may have ended before Nano started watching. (The
partial-read reappearance arm of this shape is already
filed in the test review; the rename/first-naming arm needs
no read failure at all.) The totals also cannot distinguish
it downstream: `Activity` sees a genuine-looking burst.

### 4. A host found by its endpoints is never looked for again, even if the endpoints move

`HostSearch::due` returns false forever for
`known && byEndpoints` (`:139-142`), and the caller's
same-host check is name-only (`mtpSameHost`,
`NanoMenuMtp.cpp:1263-1266`). While the link stays up, if
MtpServer stops in that process and another process opens
the endpoints — the app/module switch the two process
names exist for — measurement stays pinned to the old
process: its counted threads are gone, so `moved` freezes,
`Activity` lapses, `Stall` watches the old process's files,
and the watchdog (name-only search, pid alive, function
linked) reports Ok. The transfer in the new process is
invisible until the link drops for `kLinkGraceMs` or the
old process exits. The header's "kept while it is the same
process" is the stated rule, but "same process" is checked
by name and the endpoint evidence that justified latching
is never re-read; identity is the first evidence, held
past where it can change.

### 5. The watchdog resets the gadget during a transfer it can see moving, if the host is unnamed

`Watchdog::check` consults `active` only in the unlinked
branch; the missing-host branch applies on the second
check regardless (`:84-90`). Probe:
`check(false, true, true)` twice returns Wait, then Apply.
In production the watchdog's host search is name-only
(`mtpFindHost()`, `NanoMenuMtp.cpp:1220`) while the activity
tick's search scans every process for the endpoints — so
on a build where MTP runs in a process with neither known
name (the case the endpoint scan exists for), the activity
tick measures a moving transfer and publishes
`mtp_active=1`, and the watchdog simultaneously sees "host
missing" and, `moving` notwithstanding, forces the gadget
setup again mid-copy, repeatedly (rate-limited only by the
apply cadence). The header promises active "proves MTP
works" and the caller comment says "never for the link
while files are moving"; the missing-host arm honours
neither. It needs both known names absent, so the Cube as
shipped does not hit it — but the endpoint-scan machinery
is there precisely for builds where it would.

### 6. One unreadable look discards the Activity/Writing holds

`Activity::update` and `Writing::update` reset to inactive
on any `pid <= 0 || bytes < 0` look (`:188-196`, `:336-343`),
and the next good look is a fresh baseline. Probe: active
after a burst, one look at `bytes=-1`, then the same total
again — active stays false; the 20 s hold is gone. In
production `bytes=-1` is one transient failure to read the
host's task list (`threadsRead=false` →
`MtpCount::moved()=-1`), i.e. exactly the uncertainty the
hold periods exist to ride out; instead a single failed
`/proc` read lets the screen timeout, powersave governor
and card scans back in mid-transfer, and reactivation needs
a fresh above-threshold burst. (The responder path already
treats refused counts as unknown-not-idle for `mtp_active`;
the Android path and `Writing` on both platforms do not.
`Stall` disarming on `bytes<0` is the same shape and was
filed with the best-effort-detail finding.)

## Medium

- **Shrink counts as stall progress.** The watch treats any
  size change as growth (`:311-315`, `now->size != w.size`).
  Probe: a watched file oscillating 1000↔999 bytes never
  resets and stays watching indefinitely. A truncation, a
  rewrite by the host process's other work (Downloads/FUSE
  share the process and the watch set), or a restarted
  receive of the same file all read as the stuck copy
  making progress. The comment says "any byte is progress";
  a byte removed is not.
- **Unbounded, quadratic watch matching on the tick.**
  `Stall::update` matches watch × files (`:305-308`),
  `copyDevs` dedups by linear search (`:222-224`), and
  neither the subject nor `mtpHostWriteFiles` caps the file
  list: the host process also runs Downloads/FUSE, so every
  write-open storage file in it is a candidate each second.
  A process holding thousands of write fds makes each tick
  millions of comparisons on the USB-C thread; a tick that
  then runs late is a gap, and a gap disarms the watch —
  the cost of watching can defeat the watch. (Allocations
  per tick with no exception boundary were filed in the
  header review; the quadratic term is this file's.)
- **Endpoint identity is one exact spelling.** `isMtpEndpoint`
  rejects `/dev/usb-ffs/mtp/ep1 (deleted)` (probe), the fd
  link spelling after the FunctionFS mount is torn down
  under a host still holding the endpoints — precisely the
  gadget-reset moments the watchdog reasons about. A named
  host falls back to name ranking; an unnamed one (finding
  5's build) disappears from the scan entirely. Likewise
  only the `mtp` FunctionFS instance is recognised, so a
  build naming it differently is name-only forever.
- **`pickMtpHost` ranks any endpoint holder over the named
  app.** An unnamed candidate with endpoints (rank 4) beats
  `android.process.media` without them (rank 2) (probe), and
  the caller's full scan stops at the first unnamed holder
  in `readdir` order. A process that merely inherited or was
  handed a dup of an endpoint fd — not the server — becomes
  the measured host, and the real host's threads are never
  read. Holding the endpoints is strong evidence; it is
  treated as conclusive over the name evidence the rest of
  the file is built on.
- **`storageLookPath` trusts the user id's spelling.**
  `/storage/emulated/00/...` maps to `/data/media/00/...`
  (probe), which does not exist; the file is then silently
  omitted from the stall's list. Canonical fd links should
  not produce `00`, but the parser validates digits without
  canonicalising, so its below-FUSE guarantee is
  spelling-deep. (The `..`-in-tail arm is already filed.)
- **`cgroupV2Path` returns a truncated path as a valid one.**
  The caller reads `/proc/<pid>/cgroup` into 512 bytes; a
  longer line is cut mid-path and the parser returns the
  prefix, so the freeze check stats a directory that does
  not exist and reports "not frozen" — the log-only use
  makes this minor, but the parser has no truncation signal
  and the same shape in `meminfoPendingKb`'s 4 KiB caller
  buffer was filed only as a test gap.
- **The file's own summary is stale.** The top comment says
  "Reads, ADB, PTP and Android mode do not use these" and
  counts "three things in Nano"; the file now also carries
  the ADB pause, the dock wake/settle/DP-alt helpers (in the
  header) and the Linux responder counting, none of which
  the summary mentions. A reader trusting it misjudges what
  breaks if the TU changes. (Android facts in `[core]` are
  filed in the header review; the summary not describing
  the file is this file's.)

## Checked and cleared

Cable plug/unplug/host-link debounce and gap restart,
Watchdog two-check rule for each miss kind alone, DeviceRole
steady wait and back-from-host once, AdbUsbPause
delay/stay/undock, `statState` last-`)` parsing,
`meminfoPendingKb` Dirty+Writeback selection,
`storageLookPath` volume/emulated mapping for canonical
spellings, `dockWakeInput` press/hat rules, and the
`MtpCount` worker-turnover accounting for threads that
genuinely start and end between looks all behave as their
comments say, probe- or test-verified. The decision-layer
split itself — pure state machines, caller does I/O — remains
the right seam; the findings are about thresholds, latching
and consumption, not the split.

## Gaps

Static review plus probes against a base extract; no device,
Android `/proc`, FunctionFS or Linux-responder run, so
whether MtpServer event threads are renamed after moving
data, whether an unnamed host build exists in the fleet
(findings 4–5), endpoint fd inheritance, and open-file counts
in the host process (quadratic watch) are assessed from call
sites and the file's own device-evidence comments, not
observed. Tip is byte-identical, so no tip delta to assess.
