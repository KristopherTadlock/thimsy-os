# Adversarial review: `nano/test/java/GammaosScreenArrangementCheck.java`

Reviewed at queue base `373eaef6` (1,202 lines, 420 `check(...)` calls plus
loop iterations). Byte-identical at current linux-next `5567085d` and on
PR #164 (`af0ddc04`; that PR only renumbers the patch series around it), so
every finding stands at tip and survives #164. Review only; no fixes.

The subjects are not in the tree as files: `GammaosScreenArrangement.java`
(1,043 lines) and `GammaosEdid.java` (216) exist only inside
`patches/thimsy/0012-frameworks-base.patch`, and
`tests/unit/test_screen_arrangement.py` extracts them from the patch (the
check itself from `nano/` first), compiles all three on the host and runs
the check. Run evidence for this review: compiled the extracted subjects
and the check with host JDK 21 and ran it — `all passed`, exit 0. Several
escapes below were probe-verified against the compiled subjects.

## Architecture verdict

This is one of the stronger checks in the tree. The decision layer is
genuinely pure and Android-free, the check pins exact plan strings
(display 0, off/on/mirrored lists, remembered panel) rather than properties,
Auto's eight steps are walked in both list orders at the tie boundaries,
the EDID fixtures include the owner's two real monitors (serial zeroed)
plus made-up blocks for the rejection paths, and the store/crash-guard
state machine is exercised through multi-restart loops (audio crash loop,
crash-keep counting, power-hold variants) rather than single transitions.
The Python harness's insistence on compiling what the patch ships, not what
a possibly stale AOSP tree holds, is the right instinct and is itself
unit-tested.

False confidence concentrates in four places: the harness cannot count or
type its own checks, several load-bearing constants are read back from the
subject instead of pinned, everything above the pure layer (the mapper,
the display service, the EDID sysfs read, the store file) is substring
pins at best, and the decision functions are presented as total but are
only ever fed caller-maintained inputs — garbage in is untested and, in
places, wrong out.

Deduped, cited not re-raised: the Linux display/overlay-plane test gaps
(display_test, overlay_plane_test reviews — different subjects), and the
crash-guard wiring that `test_screen_arrangement.py`'s `CrashGuardWiring`
already substring-pins (init trigger, chown/chmod order, power-hold marks,
settle-before-connect, mark-on-apply). Sibling Python suites
(`test_dual_screen.py`, `test_dockwake53.py`) pin more wiring by text; none
of them executes the framework callers either, which is finding 3.

## Medium-high

### 1. No count floor, a type-blind `check`, and a skip where CI should fail

`check` (`:38-43`) compares `String.valueOf(expected)` with
`String.valueOf(actual)`. That makes `1` equal `"1"`, `true` equal
`"true"`, and — the sharp edge — `null` equal the string `"null"`, which
the EDID section itself uses as a sentinel (`parsed()` returns `"null"`,
`:1182-1186`), so a subject change returning the string where null is
expected (or vice versa in `keepRefusal`/`tryRefusal`/`monitorKey`) passes.
There is no check count anywhere: deleting any subset of the 420 checks,
a whole section, or the body of `main` still prints
`GammaosScreenArrangementCheck: all passed`, and the Python harness asserts
only that substring plus exit 0 (`test_screen_arrangement.py`
`test_check_passes`). The same test `skipTest`s when no JDK is found, and
`.github/workflows/host-tests.yml` never installs one — CI coverage of
this whole subsystem rests on the runner image continuing to preinstall a
JDK, and if it stops, the suite goes green by skipping. One `main` also
means the first unexpected exception (several checks dereference parse
results, e.g. `bare.name` at `:695-696`) aborts the remaining hundreds of
checks; that at least goes red, but it converts a one-line regression into
"everything after this point is unknown".

### 2. Load-bearing constants are self-oracles; the monitor key has no golden

The swap gap and applying window are read from the subject
(`SWAP_GAP_MS` at `:205-210`, `APPLYING_MS` at `:1037`), so changing either
value passes every boundary check built on it. `TRIAL_MS` and `VERIFY_MS`
are never referenced at all: `trialSecondsLeft` is checked against a
hand-computed 15 s (`:239-242`) that nothing ties to `TRIAL_MS`, so
doubling the trial length — a user-visible behaviour — is green.
`CRASH_KEEPS` is asserted as the literal `2` (`:966`), which is exactly
the pattern the others lack. `monitorKey` is checked for length, stability
and difference (`:758-766`) but never against a golden value: changing the
hash input format or algorithm passes, while on a device it orphans every
stored mode, applying marker and `nonative` entry keyed by the old hash.
The same applies to the wire constants Nano reads as literals on its side
(`persist.gammaos.display.mode`, `sys.gammaos.display.main_now`,
`sys.gammaos.display.panel_notice`, `sys.gammaos.display.monitor_mode`,
`persist.gammaos.display.main`, `gammaos_monitor_modes.txt`,
`persist.sys.gammaos.monitor.edidnative`, the EDID sysfs path and
`MAX_BYTES`): only `ARRANGED_PROP` (`:301`) and `FRAMEWORK_CRASH_FILE`
(`:881`) are pinned as literals in the check, and the Python wiring tests
read the others back out of the subject source, so renaming one side of
the contract is green everywhere.

### 3. Everything above the pure layer is unexecuted, and `arranged()` cannot see the mirror

The check runs decisions; production runs `LogicalDisplayMapper` applying
the plan, `DisplayManagerService` owning trials/timers/props/the store
file, `LocalDisplayAdapter` holding modes, the EDID read from
`/sys/class/drm/card0-DP-1/edid`, and the `cmd display` entry points. None
of that executes here or in the Python siblings — it is substring pins on
patch text, which cannot catch a caller passing the wrong list, reading
the prop after arranging, writing the store non-atomically, or a timer
armed with the wrong generation. Two subject-level consequences are
visible from the check itself: `arranged()` takes only display 0, layout
size and an enabled-lookup, so the mirror checks (`:280-286`) pass on
"panel is display 0, monitor disabled" without anything asserting the
monitor is actually showing the panel (`plan.mirrored` is never an input
to `arranged`), and `plan.panel` — the remembered panel the whole restore
path depends on — is likewise never verified against the layout.

### 4. Garbage and stale inputs are untested, and several answers are wrong

The decision functions are only fed inputs a correct caller would produce.
Probe-verified against the compiled subjects:

- `tryMainReply(false, "banana", ...)` with the monitor asked for returns
  `"main banana"` — any non-empty `mainNow` that isn't `"panel"` counts as
  dual-screen-with-monitor-main, and the reply echoes it back as if it
  were a screen name. `keepRefusal("", "")` returns null (kept).
- A remembered panel that is no longer in the panels list is carried
  through verbatim: `plan("tv", ["panel2"], ["tv"], "gone", DOCKED)`
  remembers `"gone"`, and the unplug plan then restores display 0 to
  `"gone"`, a display that does not exist. No check feeds a stale
  `panel`, a `current` in neither list, or duplicate addresses.
- A NaN refresh rate is offered and wins Auto: `autoMode` over
  `[1920x1080@NaN, 1280x720@60]` picks index 0, because `offered` never
  rejects NaN and `autoRank`'s comparisons all go false in a way that
  lands it in a late step with a finite rank. Infinity is handled only by
  accident of the same arithmetic. Composer rates should never be NaN,
  but nothing in the check or the subject says so.

Reachability today is caller-maintained, which is the point: the check
presents this layer as the place the rules live, and the rules' behaviour
off the happy path is neither pinned nor, in these cases, sane.

## Medium

- **Precedence is only ever tested one flag at a time.** `swapRefusal`
  (`:191-201`) and `tryMainReply` (`:213-233`) get single-true rows;
  trial-plus-pending, pending-plus-already-main, and every multi-refusal
  ordering can be permuted green. The one composed case that matters in
  production (power hold after a known crash) is hand-composed in the
  check (`:1020-1034`) by replicating the caller's `||` — if the caller
  changes, the check still passes its own copy.
- **Boundaries just off the tested ones.** `matches` at exactly 0.5 Hz
  (false, probe-verified) vs the tested 59.94; `offered` in dual at
  exactly 49.5 (true) and 49.49 (false) vs the tested 49.95;
  `listed` at 639/479/3841 and absurd heights (3840x10000 is listed);
  `MonitorMode.of` at its 16384/1000 bounds, and its parser accepting
  `+1920` and hex-float rates (`1920x1080@0x1.8p1` parses as @3,
  probe-verified) — a stored or cmd-supplied mode string is not the
  canonical form `toString` writes, and nothing pins that.
- **EDID edges.** The extension-block case is a zero-filled second block
  (`:564-565`): a CTA extension carrying the real preferred timing, or a
  bad extension checksum, is never fed (base-block-only is by design, but
  the design's consequence is unpinned). Name-descriptor variants —
  non-ASCII bytes (become `?`), a second name descriptor, reserved byte
  non-zero — are untested. A first detailed timing with zero active size
  returns null outright instead of trying the next descriptor, the
  opposite of the clock-0 skip; only the null outcome is checked.
  `parsed()` rounds Hz to two decimals, masking small rate errors.
  `forMonitor` with exactly one of PnP/product null (never matches, so
  the EDID is silently unused) and `offered` with null/mismatched arrays
  are untested; `autoNative` with a short array would throw.
- **Store parser edges.** Duplicate `mode` lines (last wins), tab or CRLF
  separators (tabs are skipped as unknown lines), keys of 65 chars or
  uppercase hex, `crashkeep` negative or far above `CRASH_KEEPS`, and
  extra-field lines are all untested; the tested malformed set
  (`:773-779`, `:806-808`, `:982-984`) is the friendly subset. `Applying`
  with `now` moving backwards returns more than `APPLYING_MS` remaining;
  untested.
- **Crash classification.** Cause chains deeper than the 16-frame walk,
  suppressed exceptions, and prefix over-matching (`com.android.server.wm.Display*`
  is any WM class starting "Display"; any `com.android.server.audio.*`
  frame makes a crash "known" even if the mode caused it via monitor
  audio) are untested. `crashLine`'s `\r` replacement can be deleted
  green (only `\n` is checked, `:925-926`), and the 200-char truncation
  asserts length only, not content or surrogate safety.
- **`oldModes` truthiness.** `isTrue` claims SystemProperties.getBoolean
  semantics but is case-sensitive and only `true/false/1/0/""` are
  checked (`:1058-1078`); `"True"`/`"TRUE"`/`"yes"`/`"on"`/`"y"` values
  from an older build's props are untested, and probe shows
  `primary=TRUE` with `cleared=1` would clear the prop but not the forced
  size it implies.
- **Fixture realism.** Addresses are `String`s, so `plan`'s
  contains/equals/remove behaviour is tested under value equality the
  production `DisplayAddress` may or may not share. Mode lists are
  hand-cut: no duplicate size/rate entries, no interlaced modes, no
  59.940002-style float rates from a real composer. `nativeAuto`
  (`:1104-1117`) parses its fixture strings with the subject's own
  `MonitorMode.parse` and returns the original string, so a parse/toString
  drift that preserves indices is invisible. Loop-generated check names
  repeat (`other crash, start N` aside, names are otherwise unique), so a
  failure line does not always identify its iteration.

## Checked / cleared

Exact plan/arranged semantics for docked/dual/mirror/main-panel including
two panels, two monitors, boot ordering and mode switching; Auto's step
order and tie-breaking in both list orders; native-size cropping and the
4K-to-1080p mapping; real-EDID parsing, identity, key stability across
extension presence, and the dock53 opt-in matrix; held-mode precedence
(trial > stored > Auto) including dual-screen and UHD filtering; try/list
refusals and ordering; store round-trip, applying-marker lifecycle,
settle rules for clean/known/other/display crashes and power holds;
density scaling; old-mode cleanup basics. The Python harness's
patch-vs-tree source selection is unit-tested and fails loudly when the
patch stops creating a subject file.

## Refactors, leverage order

1. Count floor in the check (print the number run, Python asserts it) and
   fail — not skip — in CI when no JDK is present; install a JDK in the
   workflow instead of relying on the runner image.
2. Pin the constants that are contracts: literal `TRIAL_MS`/`VERIFY_MS`/
   `SWAP_GAP_MS`/`APPLYING_MS`, a golden `monitorKey` vector, and the
   prop/file/path literals cross-checked against Nano's copies.
3. Typed `check` overloads (or `Objects.equals`) so null, numbers and
   booleans cannot alias their string forms.
4. A garbage-input contract row set for the decision functions (unknown
   `mainNow`, stale panel/current, NaN/duplicate modes) — deciding, per
   case, whether the subject or the caller owns the guard.
5. One executed caller-level test (fake mapper/service around the pure
   layer) or, failing that, extend `arranged()`'s inputs so mirrored and
   remembered-panel state are part of what "arranged" means.

## Gaps

Static review plus host compile/run of the extracted subjects and check
(JDK 21, all passed) and probe programs for the garbage-input claims; no
AOSP build, no device, no real composer mode list. CI JDK presence is
inferred from the workflow installing none, not from a CI log. Dedupe by
prior report text and the Python sibling suites' headers/wiring classes,
read but not re-run under mutation.
