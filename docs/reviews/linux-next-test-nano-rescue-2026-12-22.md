# Adversarial review: `tests/unit/test_nano_rescue.py`

Queue base `373eaef6` (558 lines, 41 test methods). At current
`linux-next` tip `3f3bc53d` the file is 557 lines; the delta is
only the DraStic/native-session renames (`"DS game"` → `"Game"`,
test-name renames, one heartbeat-clear pin dropped, `thawProcess`
rename). Every finding below stands at tip. Review only; no fixes.

Evidence: full read of the file at base, its harness
(`test_nano_units.HostTests.build_and_run_sources`,
`test_screen_arrangement.shipped_text`/`new_file`,
`test_dual_screen.Sections`), and the subjects it pins
(`nano/Android.bp`, `nano/gammaos-nano.rc`,
`nano/rescue/nano_rescue.cpp`, `NanoMenuPS3Menu.cpp`,
`NanoMenuOverlay.cpp`, the i18n JSON). Suite run at base in a
clean worktree: **41 tests, 40 passed, 1 skipped** (103 s; the
skip is finding 3). Pin-weakness claims probe-verified by
simulating the pin logic against mutated rc/bp/i18n text.

Deduped against PR #160: the `test_nano_units.py` review (generic
silent-skip class, C++ `GTEST_SKIP` invisibility, wiring pins are
presence + order over patch-hunk splices, never reachability),
the `NanoRescue_e2e_test.cpp` review (26 of its 36 names pinned
here), the `nano_rescue.cpp` review, and the Linux
`rescue_test.cpp` review. What follows is this file's own
presentation gaps.

Verdict: a strong centre — eleven C++ programs (236 tests) built
for real from the shipped sources and run, the load-bearing
scenarios name-pinned exactly (focus, stall timing, GPU-lock
close, display-change grace), and unusually specific wiring pins
for the init trigger, the settings trees, and the thaw order.
The weaknesses are completeness of the hand-maintained lists,
how little of the C++ suite the name pins actually hold, and
wiring pins that check a named subset of the properties their
docstrings claim.

## Medium-high

1. **`PROGRAMS`/`HEADERS` are hand lists with no completeness
   check, and one rescue suite is already missing.**
   `nano/test/unit/NanoRescueText_test.cpp` (7 tests: locale
   rule, font choice, bitmap fallback, FreeType translation)
   exists at base, is globbed into `gammaos_nano_unit_tests` in
   Android.bp, and is run by nothing in this repo's CI — it is
   not in `PROGRAMS`, and `NanoRescueText.h`/`.cpp` are not in
   `HEADERS` or any program's helpers, although
   `NanoRescueText.cpp` is a `nano-rescue` source. Nothing
   compares `PROGRAMS` against `nano/test/unit/*Rescue*_test.cpp`
   (or the bp glob), so the next rescue test file, header, or
   helper TU added the same way is silently never host-run.
   The bp-side pin does not close the loop either:
   `test_the_unit_tests_build_the_rescue_sources` checks only
   that two helper names appear in the unit module and the e2e
   test name in the e2e module — probe-verified, deleting
   `NanoRescueCore.cpp` and `NanoCpuRaster.cpp` from
   `gammaos_nano_rescue_e2e_tests`' srcs stays green, and no
   rescue test file's presence in either module is asserted
   (the unit module's glob is doing that work, unpinned).

2. **Name pins hold 70 of the 236 C++ tests; four programs have
   none.** `expect_passed` pins Focus 9/21, OverlayPause
   15/76, RescueShm 2/7, GpuStall 11/28, RescueProcs 3/5,
   CpuRaster 4/17, RescueE2E 26/36 — and closelabel (6),
   confirm (11), rescuemenu (14), and rescueinput (15) are run
   with no name pin at all. The only floor under any program is
   `build_and_run_sources`' `\n\d+ tests, 0 failed\n$`, so
   deleting the unpinned 166 tests — or emptying one of the
   four unpinned programs to zero tests — stays green. The
   confirm dialog's opens-on-No and the rescue menu/input
   suites are exactly the behaviours the docstrings claim
   ("only an explicit Yes closes anything") with no count or
   name holding them in the run.

3. **The PhoneWindowManager wiring test skips wherever there is
   no AOSP tree — including CI.** `shipped(PWM)` resolves
   through `nano_file` (no: not a Nano file), `new_file` (no:
   the patch only changes PWM), then the AOSP tree, so without
   `~/gammaos-src` it `skipTest`s. Verified in the base run:
   it is the suite's one skip. The summon-over-any-app focus
   rule (`NanoAppSuspendPolicy.appHasFocus`, `rescue_active`
   in PWM) is therefore pinned nowhere that runs in CI, and
   the file's own docstring lists it as covered. The same
   `shipped()` skip shape is available to every `Wiring` test;
   today the rest resolve through `nano/`, but a pin added for
   another framework file would skip the same silent way.

4. **The init pin checks a subset of the service definition
   its comment relies on.** `test_init_starts_it_in_nano_mode`
   pins the start trigger exactly (good) and requires
   not-oneshot, KILL, IPC_LOCK, and input+readproc groups.
   Probe-verified green with all of these removed or changed:
   `user root`, `SYS_NICE` (SCHED_FIFO), `seclabel u:r:su:s0`,
   `disabled` (without it the service is in the default class
   and can start outside Nano mode), `rlimit memlock`/
   `rtprio`, `ioprio rt 0`, `task_profiles MaxPerformance`,
   and the `graphics`/`package_info`/`system` groups. The
   `/dev/nano` mkdir pin is the line anywhere in the rc, not
   under `on early-init` (moving it to `on boot` is green),
   and nothing excludes a second trigger — an added
   `on property:persist.gammaos.nano.overlay=0 / stop
   nano-rescue`, a `critical` line (init reboots after
   repeated deaths), or a `namespace` option (the comment's
   default-mount-namespace requirement for the direct close)
   all pass.

5. **"Links no GPU library" is five exact names in one module
   body plus one file's includes.** `module()` takes the first
   `cc_*` block whose first attribute is `name: "nano-rescue"`
   at four-space indent; the pin then excludes `"libEGL"`,
   `"libGLESv1_CM"`, `"libGLESv2"`, `"libGLESv3"`, `"libvulkan"`
   as exact quoted strings in that body, and EGL/GLES includes
   in `rescue/nano_rescue.cpp` only. Probe-verified green:
   adding `defaults: ["egl_defaults"]` and `"libEGL_angle"` /
   `"libGLESv2_angle"` to the module. The other nine
   `nano-rescue` sources (`NanoRescueCore.cpp`,
   `NanoRescueText.cpp`, `NanoCpuRaster.cpp`,
   `NanoAppSuspendClient.cpp`, `NanoDeviceKeys.cpp`,
   `NanoDisplayTarget.cpp`, `NanoI18n.cpp`, `NanoJson.cpp`,
   `NanoBidi.cpp`) are never scanned for GPU includes, the
   srcs list itself is not asserted (a GPU TU added to srcs
   passes), transitive linkage through `libgui`/`libui` is
   out of scope of the check, and a second module also named
   `nano-rescue` later in the file is invisible to the
   first-match regex. `mlockall` is presence-only.

## Medium

6. **"The close row comes first" never asserts the row order.**
   `test_the_close_row_comes_first_and_asks` pins the
   `QA_CLOSE_APP` case, the dialog case, `closeAsksFirst()`,
   and No before Yes in the dialog — but not
   `buildQuickMenuItems` pushing the Close row first
   (`NanoMenuPS3Menu.cpp:2093`), not `quickCloseRowShown()`
   gating it, and not the landing row after it. Moving the
   Close row after Power, or showing it with no app in front,
   keeps every pin in the test green.

7. **The direct kill/thaw wiring is pinned by absence and
   presence, not by the call that selects the processes.**
   `test_the_direct_kill_and_thaw_are_the_packages_alone`
   asserts `pidsOfUid` is absent and
   `nanoappctl::closeFallbackAllowed(status)` appears
   somewhere in `nano_rescue.cpp` (a comment or dead branch
   satisfies it), and orders `unfreezeBinder(pid)` before
   `freezeNative(pid, false)` in the `thawDirect` slice. It
   never pins that `killDirect`/`thawDirect` call
   `pidsOfPackage(mPackages, f.pkg)` — the actual
   shared-uid protection, whose helper the rescueprocs
   program tests in isolation — nor the native-pid arm of
   either. The firmware `GamePause.cpp` check is the same
   presence-only shape. Likewise
   `test_surfaceflinger_calls_stay_off_the_recovery_loop`
   excludes `backend.` only in the text from the first
   `for (;;) {` in `main` to EOF: a helper defined before
   `main` and called from the loop can touch the backend
   freely, and `refreshIfIdle`'s absence is the only other
   guard.

8. **Translations: a hand list, truthiness only.**
   `NEW_STRINGS` (23) and `LANGUAGES` (21, matching the i18n
   directory today) are hand-copied with no derivation from
   the strings the rescue/overlay actually show or the files
   present, so a new user-visible string or a new language
   is unchecked until someone extends the lists. Each value
   need only be truthy: probe-verified, replacing every
   German value with the English key passes, as does a stray
   `%s %n` in `"Close Game"` — format specifiers are counted
   only for the one `%s will be closed…` body, non-string
   JSON values (a list, a number) pass the truthiness check,
   and duplicate keys in a language file collapse last-wins
   in `json.loads` unnoticed.

9. **Specific text-pin shapes that match non-code or
   splice-limited text** (beyond the generic class already
   filed): the display-change pin
   `"displayMoved();   // the first frame on the new surface
   may wait on the display"` matches the commented-out call
   verbatim; `NoAppLeft`'s reset-count equalities
   (`mRaiseFocus = nanofocus::Focus();` vs `mRaiseFocusPidSeen
   = 0;` / `mRaiseFocusPid = 0;`, `left_pkg` count 3) count
   only hunk-visible lines of `NanoMenuOverlay.cpp`
   (`left()` is context+added lines, not the file), so a
   reset site outside every hunk is invisible to both sides
   of the equality; `publishForegroundPackage(pkg);` counted
   once in added lines only, so a second one-argument call in
   context lines (the binder-thread shape the test exists to
   exclude) is unseen; and the `index()` order pins
   (`publishLive` before `fg_pkg`, `publishPrevGone` before
   `fg_pkg`) take first occurrences across the whole
   added-lines splice, not within the publishing function.

10. **Consumer-side defaults and values are presence-only.**
    The setting is pinned in both trees (prop name, default
    `"0"`, Off/On), but the overlay consumer is pinned only
    by the prop string appearing in `NanoMenuOverlay.cpp` —
    `property_get_bool("persist.gammaos.nano.rescue.always",
    false)` flipping its default to true (CPU Quick Menu
    always on) is green. The PS3 data row's trailing fields
    (`"Off",1,nullptr,0`) are outside the regex. Similarly
    `sys.gammaos.nano.rescue_active` is presence in the
    overlay only (set/clear values unpinned here),
    `kHeartbeatPath`'s value is asserted nowhere in this file
    (both sides naming the constant is the pin), and
    `nanorescue::gpuEnd(` in the render file has no pairing
    pin against its begin.

## Medium-low

11. **Every program is rebuilt for every test method that
    names it.** 25 C++ builds per run of this file
    (rescue_e2e six times, overlaypause four, rescueshm
    three, focus/gpustall twice, plus displaytarget and
    usbguard borrowed from `test_nano_units`), 103 s at base
    on this VM, with no caching between methods. A subject
    breakage is reported as up to six identical failures, and
    the cost is paid again by `test_nano_units.py`'s own runs
    of the shared programs in the same quick run.

12. **`test_linux_close_asks_first_and_kills_at_once`** pins
    `closeAsksFirst()` by presence anywhere in the Linux
    `GamePause.h` (comment or another class satisfies it) and
    the verb by `send("close now")` present / `send("close")`
    absent in the first `closeGame` slice — a concatenated or
    variable verb evades both. Its nano-144 skip is by design
    and stated; on linux-next it runs.

## Gaps

Run at base only (41 tests, 40 passed, 1 skipped); tip assessed
by diff, suite not re-run at tip. No AOSP tree, so the PWM pin's
behaviour with a tree present is read, not observed; whether
`gammaos_nano_unit_tests` runs in any AOSP presubmit (which
would run `NanoRescueText_test` there) is outside this repo.
Mutation evidence is pin-logic simulation against mutated text,
not full suite re-runs per mutation. The C++ subjects' own
coverage is their suites' reviews, not re-filed here.
