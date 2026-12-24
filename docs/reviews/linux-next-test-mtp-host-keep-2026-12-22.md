# Adversarial review: `tests/unit/test_mtp_host_keep.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (443 lines, 7 tests). The test file is
byte-identical at linux-next tip `e3bf46149`, and so are its subjects as
extracted from the patch there (`MtpHostKeep.java`, `MtpHostKeepCheck.java`,
and the 154 added lines of `UsbDeviceManager.java`; the patch series was
renumbered around them), so every finding stands at tip.

Deduped against PR #160: the NanoMenuMtp and NanoUsbGuard reviews cover the
menu/stall side of MTP, and the screen-arrangement check review filed the
family shapes this file shares (a stringifying `check`, no count floor, a
skip where a JDK is absent, substring wiring pins above the pure layer).
Those are cited, not re-raised as new; what follows is what this file
itself would and would not catch.

Evidence: the file, its subjects, and the helpers it imports
(`test_monitor_audio.sections/added/java_tools`,
`test_screen_arrangement.new_file`, `tests/util.py`) read at base; tip
diffed and re-run. From a base extract (patch series, helpers, this file)
with JDK 17: **7/7 passed**, and 7/7 again from a tip extract. One combined
run of nine disjoint subject mutations (named in the findings) also passed
**7/7**.

## Verdict

The centre is exact where it names things: the pure decision table is
checked against a written-out copy of MtpReceiver's rule in all eight USB
states, the step table covers bound/unbound × keep/release/nothing × user
switch × failed-before, and the harness runs the patch's actual
UsbHandler code through plug, suspend, PTP continuation, charging-only
with and without USB debugging, ten plug cycles, a user switch, a died
binding (plus a stale callback and one after the session), and a failed
bind with its undo, its one log line, no retry in the session, and a retry
in the next. Bind identity is asserted as a whole string — component,
flags `0x4000001`, user — and the flags expression, the hook call text,
additions-only, and the five-hunk shape are pinned by text. Weaknesses are
identity and absence at the joins: half the callback surface is never
called, bind failure is presented in exactly one shape, the composition
that feeds the hook is invented by the harness, and the extraction that
feeds the harness silently drops the hunks it does not name.

## Medium-high

### 1. Three of the four ServiceConnection callbacks are never called

The harness drives `onBindingDied` three times and nothing else:
`onServiceConnected`, `onServiceDisconnected`, and `onNullBinding` are
never invoked, and `DEBUG` is hard-coded `false` in the harness, so the
debug branches are unrun either way. Verified green in the combined run:
making `onServiceDisconnected` call `releaseMtpHost()` (process death
dropping the binding the subject's comment says ActivityManager keeps —
the exact freezer/kill composition this feature exists for), making
`onNullBinding` release instead of log-and-keep, and deleting the
binding-died log line (the harness clears logs unasserted around the died
sequence). The died-during-suspend composition is likewise unpresented:
died is presented while configured and after the session ended, never
while connected-but-unconfigured (`NOTHING`), so whether the binding is
re-made during a host suspend or only on the next configured update —
the difference between the MtpServer staying bound through a long suspend
and the freeze returning until resume — is unpinned. Verified: changing
the died handler to rebind with `configured=true` forced stayed green.
A second died in the same session (package replaced twice) and a
connected callback naming the wrong component are also absent.

### 2. Bind failure is presented in one shape: `false`

`FakeContext.bindServiceAsUser` returns `answer` and never throws, so the
`SecurityException` arm — log "bind refused", fall through to the undo,
remember the failed user — is unrun. Verified: replacing that log with
`throw e;` stayed green, which in production would abort
`updateUsbStateBroadcastIfNeeded` before the broadcast and leave
`mMtpHostConn` set (it is assigned before the bind), so every later update
reads as bound and nothing ever retries. The same pre-assignment shape is
unpresented for any other runtime exception from bind, and for
`unbindService` throwing anything but `IllegalArgumentException` (the
fake throws only that, only when the connection is not live; in the
failed-bind path that throw is what the subject's catch is exercised by,
which is the one unbind-failure shape presented). Compositions around
failure are sampled, not covered: a rebind whose new bind fails (old
released, new refused, failed-user set to the new user), a failed user
switching to another user and back (the single `mMtpHostFailedUser` slot
is overwritten, so the first user is retried and re-logged inside the same
session despite the log-once claim), and failure clearing on a
function-change `RELEASE` while still plugged in. Verified: clearing the
failed user only on disconnect stayed green — the harness ends its failed
session by unplugging, so retry-after-RNDIS-then-MTP on the same cable is
unpinned either way.

### 3. The harness invents the composition that feeds the hook

`UsbHandler.update(connected, configured, functions)` sets the fields and
then calls the hook, which is the harness's model of the real callers, not
evidence about them. Nothing here presents: which `functions` value the
real call sites pass (the charging-only-with-debugging-off case rests
entirely on the caller passing `getAppliedFunctions(FUNCTION_NONE)` —
MTP with data locked — rather than the raw none; the harness passes MTP
by hand and the text pin covers only the mask expression), whether
`mConnected`/`mConfigured` are already updated when
`updateUsbStateBroadcastIfNeeded` runs, whether a user switch ever calls
it (the harness sets `mCurrentUser` and calls `update` itself, presenting
a rebind composition production may only reach on the next USB state
change), or the broadcast/MtpReceiver ordering the hook-first placement
claims (there is no broadcast or receiver in the harness; ordering is the
text check in finding 4). PTP is presented only as a continuation of an
MTP session, never as the function that binds from unbound, although
"MTP or PTP" is the feature's own statement. Verified: adding
`if (functions == UsbManager.FUNCTION_PTP) return;` ahead of the hook —
a PTP-only plug never binding — stayed green.

### 4. The extraction drops what it does not name, and the text pins are substring-deep

The harness is assembled from three hunks found by marker (`@FIELDS@`,
`@HOOK@`, `@METHODS@`) plus hand-written imports, so the patch's two
import hunks are never extracted or checked beyond the total hunk count.
Verified: changing `import android.os.IBinder;` to
`import android.os.Binder;` stayed green; the harness supplies its own
`IBinder`, and only an AOSP build would catch the unresolved type.
`test_the_hook_comes_first` checks the last non-added line before the hook
is the method signature, but added lines before the hook inside the hunk
are not examined — the PTP guard in finding 3 sits exactly there. The
README check asserts three substrings anywhere in the whole added README,
not the MTP command's identity. Verified: pointing the documented
`javac` command at `services/usb/MtpHostKeep.java` stayed green. The
no-wakelock check reads the added UsbDeviceManager lines and
`MtpHostKeep.java` for `WakeLock|PowerManager`; a keep-awake mechanism in
another patch section, or a stay-on setting write, is outside its scope
(the owner rule is about the cable letting the Cube sleep, not about
these two files). Likewise `test_pure` forbids `import` lines, which is
the shape the host compile needs, but fully-qualified or reflective
Android references are only caught insofar as the host compile then fails.

### 5. Skips, counts, and self-oracles

Where no JDK 11+ is found, the two compile-and-run tests skip and the
suite is five text checks; nothing in this file makes that a failure, so
a runner image losing its JDK turns the behavioural coverage off silently
(the family shape filed in the screen-arrangement review, repeated here).
There is no test-count or name floor: deleting any one of the seven tests,
or any harness scenario, keeps the suite green. Both Java harnesses
compare `String.valueOf(expected)` with `String.valueOf(actual)`, so
`1`/`"1"` and `true`/`"true"` are indistinguishable, and the Python side
asserts only exit 0 plus the `all passed` substring. Logs are asserted at
three points (kept, released, failed) and cleared unasserted at five
others, so log identity on rebind, died, and the second session is
unpinned. The stubs are the test's own invention and are tied to nothing:
`UsbManager`'s bit assignments, the `Context` flag values behind the
asserted `0x4000001`, and `bindServiceAsUser`'s signature are whatever
the stub says, `FakeContext` never delivers a connected callback, and
the handler-identity assertion runs on the first bind only (the bind
call's text pin is the backstop there).

## Medium

- User identity is presented as users 0 and 10 only: no boot state with
  the current user unset, no switch during `NOTHING` in the harness (the
  pure table covers the step, not the composition), and no failed-bind
  user other than 0.
- Function identity beyond the mask text is sampled: MTP|ADB, MTP alone,
  PTP as continuation, ADB alone, RNDIS, NONE. Accessory/MIDI/NCM and
  MTP|PTP together never occur; the exact mask expression is the only pin.
- `compile_and_run` writes to a `tempfile.mkdtemp` in the system temp
  directory rather than the case's `self.tmp`, keys the check sources by
  basename (a future same-basename source would silently overwrite), and
  a missing README section raises `KeyError` where sibling tests assert —
  red either way, but as an error with no message naming the file.
- The forbidden-flags list is a subset of the bind flags that would
  defeat the purpose; the exact-expression equality is what actually
  pins the value, so the list is documentation, not coverage. The failed
  -bind regex pins unbind-before-remember order but not that the
  connection and user fields are cleared; the harness's no-retry sequence
  is the backstop.
- `sections()`/`new_file()` trust the patch text: a second section for
  the same path merges into the first, a created-then-modified
  `MtpHostKeep.java` would compile as created, and hunk headers/context
  are never validated here — patch applicability is other suites' job,
  but this file's green does not imply the patch applies.

## Cleared

Exact bind identity (component, flags, user) on every presented bind;
unbind-before-bind order on user switch; failed bind undone, logged once,
not retried in-session, retried next session, and working again after;
stale died callback ignored and died-after-session binding nothing; ten
plug cycles leaving nothing bound; charging-only with debugging off
staying bound until cable-out; the pure decision table against the
receiver rule in all eight states and the step table including
failed-for-another-user; additions-only with five hunks; the exact flags
expression and hook call text; no wakelock names in the two files checked.

## Gaps

Base and tip extracts only (patch series plus helpers), not a full tree,
an AOSP build, or a device: ActivityManager callback semantics
(disconnected vs died vs null binding, when a failed bind leaves a
record), the real callers' `functions` provenance and user-switch path,
and whether the documented README command runs as written are assessed
from the patch text and Android contracts, not observed. Mutation
evidence is one combined run of nine, not isolated. Whether CI's runner
image always provides a JDK was not verified, so finding 5's skip is
stated as the file's behaviour, not as an observed CI state.
