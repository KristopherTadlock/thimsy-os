# Adversarial review: `tests/unit/test_gammapad.py`

Queue base `373eaef6` (535 lines, 30 tests). At
current `linux-next` tip `3f3bc53d` the file is 630
lines: padmerge56 adds a `slottransformer` program
and its name pins, `PadSlots.h` joins the lists, the
host compiles take AOSP's flags (`-std=gnu++20
-fno-exceptions`, fixing the base `-std=c++17`
divergence noted below), a `BionicPropertyHeaders`
class pins the property-serial header split, and
several wiring strings follow the slot refactor.
Every finding below was checked against that delta;
all stand at tip unless noted. Review only; no
fixes.

Evidence: the suite run from a base extract
(`tests/`, `patches/`, `tools/nano-tree/`, the two
`mods/` inputs, README/HOTKEYS) with no AOSP tree:
**30 tests, 21 passed, 9 skipped**, 17.6 s. A
combined run of **eight disjoint mutations to the
patch text also passed 21/9** (guard made
unreachable, one `applyTriggerMode()` call replaced
by a string literal containing the counted text,
dock-wake armed unconditionally, the vibrator phys
check narrowed, a duplicate function key, two chord
property defaults flipped, `KeyLayoutParser.cpp`
dropped from the Android.bp unit-test `srcs`, and a
new failing C++ test file added to the patch).
Subject texts read from the patch series
(`arrangement.shipped_text`, `dual.Sections`), the
gtest/android-base stand-ins, `tests/util.py`, and
the CI workflow. Deduped against the
`test_dual_screen` review (presence in the patch
series is not the composed result; "gone" checked
only inside hunks), the `NanoPadTransform.h` review
(the shared transform rules themselves), and the
`test_nano_units` review (the gtest stand-in): the
instances below are this file's, the themes are
cited, not re-filed.

Verdict: a strong centre — five C++ programs built
for real from the files the patch creates and run,
exact `[       OK ]` name pins where it pins
(trigger gate 18 of 28, pad axes 23 of 24),
wiring pinned by exact strings, counts and order,
the gate's function keys tied to
`mods/device-keys.json`, the Cube layout tied to
the shipped `.kl`. The weaknesses are the skip
shape (a third of the suite, including two whole
C++ programs and the daemon compile, runs only
where a synced AOSP tree happens to be), hand
lists tied to neither the patch nor Android.bp,
and wiring assertions that count text rather than
reachability.

## Medium-high

1. **Nine of thirty tests skip without a synced
   AOSP tree, including in CI, and there is no skip
   floor.** `texts_or_skip` skips the whole test
   when any one file is neither created by the
   patch nor present in the AOSP tree at the
   patch's post-image blob. The gammapad files the
   patch only modifies (`KeyLayoutParser.h/.cpp`,
   `GamepadManager.cpp`, `ForceFeedback.h`,
   `InputTransformer.cpp`, …) therefore gate:
   `test_face_buttons` and
   `test_trigger_keys_in_the_transformer` (the
   whole 13-test `InputTransformer_test.cpp`),
   `test_pad_axes` (all 24 `PadAxes_test.cpp`
   tests — the 23 name pins are never checked
   where they gate), `test_the_daemons_changed_
   files_compile`, four of the five `PadAxesWiring`
   tests, and `Docs.test_the_virtual_pad_is_an_
   xbox_wireless_controller`. CI's quick mode
   (`.github/workflows/host-tests.yml`) has no
   AOSP tree, so 21 of 30 run there; the extract
   run above reproduced exactly that shape. One
   stale file in a developer's tree likewise
   silences a whole test (all nine daemon TUs for
   one missing header). At tip the new
   `slottransformer` program needs
   `KeyLayoutParser.h` too, so it joins the
   skipped set in CI. Whether `atest --host
   gammapad_unit_tests` runs in an AOSP presubmit
   is outside this repo; nothing here fails when
   the answer is no. A skip floor, or extracting
   the modified files' post-images from the patch
   the way the created files already are, would
   close it.

2. **The hand lists are tied to neither the patch
   nor Android.bp.** `PROGRAMS`, `DAEMON` and
   `HEADERS` are maintained by hand, and
   `test_the_unit_tests_are_a_module` iterates
   `PROGRAMS` only: it checks the module name, the
   `test/*_test.cpp` glob, and that each listed
   test has a diff header in the patch. Probe-
   verified green together: a new
   `test/NewThing_test.cpp` in the patch whose
   only test fails — the AOSP glob would run it,
   the host suite never builds it, nothing
   complains; and `KeyLayoutParser.cpp` deleted
   from the bp `srcs`, which breaks the `atest`
   link while the host programs supply the file
   from their own lists. `DAEMON` likewise omits
   three changed daemon TUs the patch modifies
   (`MouseMode.cpp`, `VirtualMouse.cpp`,
   `VirtualTouchscreen.cpp`), so "the daemon's
   changed files compile" is nine of the twelve;
   a new daemon TU would join the uncompiled set
   silently. The compile flags are hand-copied
   from the bp (`-Wall -Werror
   -Wno-unused-parameter`, and at base
   `-std=c++17` where AOSP builds gnu++20 with
   `-fno-exceptions` — a `try`/`catch` in a new
   header compiled green here and failed in the
   tree; tip fixes the flags, the untied copy
   remains).

3. **Wiring assertions count text, not
   reachability or arguments.** `Sections` /
   `TriggerWiring` assert exact strings, first-
   occurrence order and occurrence counts over the
   patch's added/hunk text. Probe-verified green:
   the instance guard replaced by
   `lock = kHeld; if (false) holdInstanceLock(…)`
   (order, strings and the `return 1;` window all
   intact, second copy never refused);
   `dockWakeOnPress` armed by appending `|| true`
   to the property comparison; the Vibration
   Device phys check narrowed with
   `&& phys[9] == 'z'`; one of the three counted
   `applyTriggerMode();` calls replaced by a
   string literal containing that exact text (the
   count is of added text, comments and strings
   included). The same shape covers the rest:
   `setLastPad`/`cancelDevice`/`isPadPress`
   conditions, the gate-before-routing lines, and
   the marker ordering are present-and-ordered,
   never shown reachable, with the arguments they
   are asserted beside. This is the filed
   text-medium theme; the guard and the counted
   call are instances where the text is the whole
   safety property.

## Medium

4. **Name pins cover part of each C++ program,
   and the summary has no floor.**
   `build_and_run` requires `\n\d+ tests, 0
   failed\n$` and no `FAILED`, then each test
   pins a subset: rumble 1 of 11, instance lock
   1 of 4, dock wake 1 of 3, trigger gate 18 of
   28, analog triggers 6 of 9 (pad axes 23 of 24
   is the honourable exception, and it skips in
   CI per finding 1). Deleting every unpinned
   C++ test stays green by construction. The four
   single-pin tests assert the bare test name as a
   substring, not the `[       OK ] Suite.Name`
   line the others pin, so the name appearing in
   a log line or a longer test name satisfies
   them. `GTEST_SKIP` in the stand-in counts as
   passed; no gammapad test uses it today, and
   nothing would notice one starting to.

5. **"Gone" and function bodies are checked
   inside hunks only.** `left()` is the patch
   section's context+added lines, `added()` its
   added lines, and `dual.function` cuts a body
   out of that text at the first `\n}\n`. So
   `assertNotIn("findPhysicalWithFF", …)`,
   `kDefaultAxes`, `EV_REP`, `TRIGGER_PRESS =
   16000` and `ev.value > 8000` prove absence
   from the hunks, not from the composed files —
   a surviving copy in an untouched region of
   `ForceFeedback.cpp`/`GamepadManager.cpp` is
   invisible. Conversely, a body line that stops
   being an added line on a patch regen (it
   becomes context) drops out of `added()` and
   fails the wiring tests spuriously, or silently
   weakens a count. `PadAxesWiring.left` is the
   exception that proves the split: it reads the
   whole shipped file, but only where an AOSP
   tree supplies it (finding 1).

6. **The chord gate's property usage is sampled,
   and the function-key table is checked as a
   set.** `test_the_chord_is_allowed_…` regexes
   17 `CachedProperty` declarations in the header
   hunks, then asserts some of their uses in
   `triggerChordAllowed`. The `overApp` terms
   `propBool(mMinimalBootProp.Get(), false)` and
   `propBool(mNanoOverlayProp.Get(), false)`, the
   `hotkeys` derivation and its
   `mHotkeysEnableProp` default, and
   `mStartSelectProp`'s use are unasserted —
   probe-verified: flipping the minimal-boot and
   hotkeys-enable defaults stayed green, which
   inverts when triggers are held back. In
   `test_the_function_keys_are_device_keys_jsons`
   the table is compared as a set of names
   against a hand-copied code dict: a duplicate
   `KEY_F10` entry stayed green (probe-verified;
   `fnBit` indexes the table, so order and
   duplicates are identity), the `android` value
   of each device-keys entry is checked only for
   truthiness, a gate key with no device entry is
   not checked in reverse, and the RG Rotate
   match strings are asserted as substrings, not
   as the conjunction `rotateF9IsFunction`
   applies.

7. **The layout tie-out covers axis lines only.**
   `test_the_layouts_in_the_unit_test_are_the_
   real_ones` compares the Cube `.kl`'s 8 `axis`
   lines (sorted) with the test's literal, and
   `Generic.kl`'s axis lines only when an AOSP
   tree has the file (never in CI). The Cube
   file's 20-odd `key` lines — including the
   by-position face-button mapping the suite's
   ABXY story rests on — can drift from the
   test's copy, or from the vendor layout,
   unchecked here. Sorting the Cube side also
   hides duplicate-axis order, which Android's
   keylayout parser resolves last-wins. The
   literal extractor stops at the first `;` and
   reads quoted strings with a regex, so an
   escaped quote or a `;` inside the literal
   silently truncates the comparison.

## Medium-low

8. **Daemon compile is syntax-only against
   stand-ins, and nothing is sanitized.**
   `-fsyntax-only` per TU catches neither
   undefined symbols, duplicate definitions nor
   missing vtables; the android-base stand-ins
   (in-process property store, `LOG(VERBOSE)`
   dropped, `InitLogging` a no-op) diverge from
   libbase where the daemon's behaviour depends
   on them, and no host program is built with
   ASan/UBSan, unlike neighbouring suites. The
   `Docs` tests are substring checks over README/
   HOTKEYS. `build_and_run` also rebuilds the
   transformer program twice (face buttons and
   trigger keys) with no caching — 17.6 s for the
   file here, most of it recompiles.

## Cleared

- The exactness where it executes is real: the
  five CI-running C++ programs are built from the
  patch-created texts (never a stale tree copy —
  `shipped_text`'s blob check), the trigger-gate
  and pad-axes name pins are full `[       OK ]`
  lines, the strip-last regexes, marker-before/
  after ordering, `applyTriggerMode` count of
  three and strip count of two are exact as text,
  and the function-key/device-keys and layout
  tie-outs compare against the shipped data
  files rather than copies of them.
- `texts_or_skip`'s provenance rule itself is
  sound: a modified file is taken from the AOSP
  tree only at the patch's post-image blob, so a
  stale tree cannot silently substitute older
  code — it can only skip (finding 1).
- At tip, the AOSP-flag divergence and the
  property-serial header split are pinned by new
  tests; the base `-std=c++17` finding is fixed
  there and is not re-filed as standing.

## Gaps

Run from a base extract without an AOSP tree, so
the nine skipped tests' behaviour with a synced
tree (transformer/padaxes programs, daemon
compile, PadAxesWiring, Generic.kl comparison) is
assessed from the code and the patch sections, not
observed; whether `gammapad_unit_tests` runs in an
AOSP presubmit is outside this repo. Mutation
evidence is one combined run of eight disjoint
patch-text mutations, not each isolated, and no
device, daemon, uinput or PhoneWindowManager run
was made — chord-gate equivalence with
PhoneWindowManager is assessed from the asserted
strings. Tip assessed by diff; the suite was not
re-run at tip. Extract cleaned up.
