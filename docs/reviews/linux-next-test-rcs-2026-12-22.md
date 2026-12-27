# Adversarial review: `linux/tests/test_rcs.py`

Reviewed 2026-12-22 at queue base `373eaef6` (4,663 lines, 232 tests).
Current `linux-next` (`8fabee35`) adds 20 lines — one test,
`test_a_link_for_the_ssh_folder_keeps_ssh_off` — and changes no subject
script; no finding below is affected. PR #164 (`remove/drastic-runner`,
unmerged) deletes one line here (`:1014`, emulator `config.folders`
paths; already dead — no shipped definition has a `folders` key) and
leaves the test's docstring stale. Review only, no fixes. Deduped
against PR #160's earlier reports: none mentions this file; the known
key-only-SSH/default-password critical is not re-reported, only this
suite's relationship to it (finding 3).

## What it is / architecture verdict

The init-script suite: 21 test classes over a 293-line `World`
fake-root harness (`:154-446`) that merges the common + rk3566 overlays
verbatim and **executes the unmodified production shell scripts**
(S00base, S01props, S04board, D20sound, D35bluetooth, D50ssh,
D60firstboot, D62fwcheck, ssh-gate, thimsy-ssh-passwd, family hook,
post-build runner/parts) with fake tools, plus `check_rcs.py` static
checks with planted faults. This is the right architecture — behavior
over text — and mostly executed well: exact argv assertions, planted
symlink/FIFO/hardlink victim checks, D60 power-cut-at-every-step,
ssh-gate range tables. It runs in CI (`tests/run.sh linux` via
host-tests.yml on linux-next).

The weaknesses are at the seams of that model: the init glue itself
(`rcD`/`rcK`/`inittab`) is never executed, the fakes have no semantics
(mount/chown/flock/sync/daemons), the device shell (BusyBox ash) is
never the shell under test, and several security invariants are
asserted as the insecure status quo. Structurally, `World` is a shared
library living in a test module, imported by `test_net_scripts.py` and
`test_session_sys.py` under a second module name (finding 9).

Coverage split worth knowing: D15swap/D30net/D40time/wpa/udhcpc are
behaviorally covered in sibling files, not here; the docstring
(`:9-20`) understates scope (omits D20/D35/S02/rcS, says "two" post-build
parts, actually three) and doesn't note the split.

## Findings

### High — init glue never executed; torn-GPT guard is substring-only

1. **`rcD` and `rcK` are never run anywhere in the tree; the one rcS
   order test is order-insensitive** (`:2373-2385` sorts the boot marks,
   asserts only first `mount` < first `thimsy-prop`). Mutation-proven:
   rcS running S03modules before S01props passes, though on device S03
   would read the module list before thimsy-prop seals it. A glob typo
   in rcD, broken reverse-order stop, a failing D script aborting the
   rest, rcK's game-group kill / TERM→KILL escalation / unmount
   fallback — all stay green; every D script is only invoked directly.
   `test_order_lists_match_scripts` (`:474-477`) compares sorted globs
   to `check_rcs` constants: it enshrines the list, not execution.
2. **Torn-GPT protection is guarded only by substring order, and
   comments satisfy it** (`:3478-3486`, sole guard for device-safety-1).
   Mutation-proven: commenting out D60's `trap '' TERM` and replacing
   rcK's firstboot.lock wait with a comment containing the same text
   leaves both tests green. Trap-reset later, lock held *during* the
   sfdisk write, bounded wait, order vs `rcD stop`/KILL — unchecked.
   This is the shutdown-mid-repartition data-loss path.
3. **`inittab` has no allowlist test** (`:587` mutates only the sysinit
   line; checker `check_rcs.py:348-354` requires one `sysinit→rcS` and
   presence of `shutdown→rcK`). Adding `ttyS2::respawn:/bin/sh`, a
   second shutdown entry, or changing session `::respawn:` to `::once:`
   (session crash = dead device; that respawn *is* the watchdog — no
   `/dev/watchdog` in the overlay) all pass. The getty test (`:4623`)
   only inspects text after the `# release images get none` marker, so
   a shell/getty line in the overlay inittab itself is invisible. A
   stray debug getty merged into the overlay ships serial root login
   on release images, suite green.

### Medium-high — the suite enshrines the known SSH hole; loopback bypass asserted as intended

4. **Tests assert the insecure SSH design and would fight its fix**
   (`:2412` default hash is `thimsy`, `:2434` static regex forbidding
   dropbear `-s`, `:2557` runtime `-s` absence, `:2563`/`:2901`/`:2927`
   default hash in live shadow, `:2510` dev SSH-on by default). Known
   critical, not re-reported — but there is **no test with
   `authorized_keys` present and no `root.hash`** asserting shadow
   state; `:1356` even says "so a key-only user can log in" and asserts
   only the `/root` bind. A fix locking the shadow when a key exists
   passes; a fix adding `-s` even conditionally fails two tests.
5. **ssh-gate loopback bypass enshrined** (`:2788`, `:2809`): `127.0.0.1`/
   `::1` admitted regardless of debugging switches or network trust.
   Whenever the listener is up for any reason (e.g. USB debugging
   only), any nano-uid process — game, port, core — can SSH to
   loopback and log in as root with the public default password, even
   with Wireless Debugging off. Local-privilege-escalation variant of
   the known critical, asserted as intended ("loopback is the device
   itself") without distinguishing root's processes from nano's.

### Medium — fakes without semantics; device shell never tested

6. **BusyBox ash/applets never exercised** (`:58-59` takes `SHELLS[0]`
   only; CI installs no BusyBox, so SH is dash and `sh -n` sees dash).
   Production is BusyBox ash; bare `ln -sfn`, `od -A n -t u1 -j -N`,
   `chmod g-s`, `sed -i`, `[ -O ]`, fractional `sleep` run as host
   GNU/dash here. `World.run` also bypasses shebang/exec bit and
   `_template()` force-chmods scripts 0755 — exec-bit regressions rest
   solely on the git-index check, skipped without git (`:591`).
7. **Fake mount/chown/flock/sync are log-and-exit-0** (`:164-266`).
   Fake mount doesn't hide the underlying directory and `World`
   pre-creates `run/ storage/ tmp/`, so mounting tmpfs on `/run`
   *after* creating `run/thimsy/*` loses nothing in tests, hides it on
   device. `test_base_mounts` (`:644`) asserts targets only — dropping
   `nosuid,nodev,noexec` from `/run`/`/tmp`/`/dev/shm`/`/dev/pts`
   passes (storage/info options *are* exact — cleared). Pre-existing
   mounts are trusted blindly (`:892` enshrines skipping `/storage`/
   `/root` on `/proc/mounts` presence alone, no source/options check).
   `sync` is faked and never asserted: removing every sync before a
   retype/marker write stays green. Fake flock doesn't lock, so
   D50ssh/D15swap contention, ssh_wanted re-check after lock wait, and
   flock-failure fail-open are untested (D35's real-flock test is the
   exception). Bind-mount failure can't be injected (fake mount fails
   only `-t ext4/vfat/exfat`), so the known shadow-apply failure path
   (`apply_shadow || :` → SSH on image shadow) has no test.
8. **Daemon fakes exit immediately; "started" asserted for dead
   daemons.** tcpsvd/bluetoothd/dbus-daemon/bluealsa exit 0, never
   appear in fake `/proc`, so `wait_exec`/`pid_is` comm correctness
   for self-started daemons is unexercised. Verified: two D50ssh starts
   each launch tcpsvd and log "SSH on" with a dead pidfile;
   `test_host_key_made_once` (`:2631`) asserts only dropbearkey not
   re-run — never its args or key content/mode (fake writes `key\n`
   for any `-f`; a symlinked/0666 host key on the card is accepted).
   D35's bluealsa restart sequence (`:3326`) only happens because the
   fake exits — the test enshrines fake-induced broken audio.
9. **Power-cut model is atomic at tool-call boundaries** (`:3613-3637`
   et al.): cuts only before/after fake sfdisk/mkfs (JSON disk replaced
   atomically); mid-sfdisk torn GPT, mid-shell-write, unsynced
   page-cache loss unmodeled. `World.reboot()` (`:437-446`) empties
   only `/run`; every pre-cut write survives regardless of sync.
10. **Ownership boundary untestable as built** — one uid, fake chown;
    `thimsy_own_file/dir`'s `[ -O ]` check is never exercised against
    a nano-owned file (comment admits it, `:686-688`). Dropping
    `[ -O "$1" ]` from lib.sh keeps every planted-link test green
    while root trusts nano-owned `ssh/`/`bluetooth/`/`root/` on device.
    All "stays root's / given to nano" claims verify argv, not owner.
11. **props/ro protection is call-log only; failure forges ro.* props**
    (`:1299` asserts the `--bind ro ro` call; fake doesn't mount).
    Bind failure (warns, boots on, `ro/` renameable by nano) has no
    injection path; downstream, `thimsy_family_hook` sources
    `family/$FAMILY/hook` as root and S03modules word-splits
    `ro.thimsy.modules` into modprobe args — no traversal
    (`FAMILY=../../…`) or option-injection (`-r`) test (`:2297` uses
    benign names only).

### Medium — silent skips and substring cluster

12. **Skip gating wrong in both directions.** `@needs_links` on the
    whole `TestS00Base` class (`:611`) skips all 54 S00 tests on
    Git-Bash/Windows — a documented platform — though ~10 need links
    (six redundantly repeat the decorator). No-FIFO skips the whole
    config-names test (`:693`); no-sparse-files in setUp skips all 31
    Readopt+PackIns tests (`:3721`, `:3935`); no-sha256sum skips all
    D62 (`:2073`). Missing-tree tolerance: `mods/emulators` (`:1002`),
    `libthimsy/` (`:2241`), control-keys.json silently unasserted if
    absent (`:2360` — reports as pass, worst variant).
    `test_tree_passes` (`:467`) skipTests *after* asserting, so
    "sh -n not run" reports as skip. Conversely `TestD20Sound`/
    `TestD35Bluetooth`/`TestStateLinks` lack `@needs_sh` and fail
    (28 red) instead of skipping on shell-less hosts.
13. **Static substring assertions pass on commented/dead code.**
    Mutation-proven: `test_helpers_checked_and_made_executable`
    (`:2449`) passes with ssh-gate/passwd/wpa/udhcpc lines commented
    out of `30-permissions.sh`; `test_permissions_and_getty` checks
    exec bit only for `rcS` — a non-executable ssh-gate in the image
    is invisible here. Same shape: `TestFirmwarePackStatic`
    (`:1821`), persist-reader confinement scan (`:1805`, slices lib.sh
    at first `\n}\n`, forbids only literal `[ -f`, doesn't scan
    ssh-gate/passwd/hooks), LOCK/log-path/build.sh substrings
    (`:670`, `:822`, `:4519`) all match comments. 58 `boot_log()` calls
    / 150 `assertIn` of exact sentences couple tests to copy-edits.
14. **`assertNoCallMentions` and call-log parsing blind spots**
    (`:457-461`, `:418-433`): only logged fake-tool args containing
    `"/"+name` — bare names, relative paths, shell redirections, host
    tools invisible; `mmcblk1` matches `/dev/mmcblk10p4`. Tab/newline
    in an arg corrupts the tab-separated log; root-path stripping
    replaces substring anywhere. Filter helpers assume arg shapes
    (`args[:2]==["-t",fs]`, `args[0]=="0:0"`), so reordered-equivalent
    invocations evade negative assertions. These prove "the other card
    was never touched" — silent wrongness beats a crash in badness.
15. **Timing assertions pass when the mechanism is broken.**
    `test_one_start_or_stop_at_a_time` (`:3269`): sleep 0.7, assert
    blocked, flip switch, unlock — on a loaded host where start hadn't
    reached the lock, same assertions pass with flock removed. Same
    shape at `:2325`, `:3250`, `:1939`, `:1963`. Production wait
    defaults in init.conf are never asserted (setUp overrides them);
    a boot wait ballooning to 60 s stays green. No duration assertion
    anywhere (120 s timeout).

### Medium-low / low — harness architecture and fixtures

16. **`World` is a shared library in a test module, loaded twice**
    (imported by `test_net_scripts.py:36`, `test_session_sys.py:38` via
    bare `from test_rcs import`, while discovery loads `tests.test_rcs`;
    verified both in `sys.modules`, class identity split, probe/template
    built twice). Import-time side effects: `sys.path` inserts
    (`:47-48`, already forcing import-order workarounds in
    `test_session_sys.py`) and a shell subprocess probe at import
    (`:80-95`). Fake-tool log format re-implemented in ~5 places
    (embedded `SH_FAKE`, `rcs_fake_tool.py`, inline cryptpw, both
    importing suites — already drifted); call-filtering copy-pasted
    ~64 times with no `World.args_of()` helper. Env leakage:
    `World._env` inherits `os.environ`, popping only four
    `THIMSY_FAKE_*` vars (`:382-392`, duplicated verbatim in `run`
    `:397-405`); ambient `THIMSY_*` leaks into scripts under test.
17. **Hand-copied fixtures vs shipped files**: `image_parts` layout
    (`:126-151`, mitigated by `test_layout.py`), `BOARD_ID` omits
    shipped fields, device/firmware JSON hand-shaped (`:1680-1695`) so
    a real-writer format change the shell readers can't parse isn't
    caught; pack-ins on host fs, not exFAT (case collisions, invalid
    names, >4 GiB pass); template merges only common+rk3566 overlays
    (qemu/dev shapes unrepresented) and RK3566 layout/board are baked
    into `World` with no family seam — a second board gets silently
    absent coverage. `test_family_hook_is_sync` (`:560`) checks only
    the first-globbed family hook.
18. **Small**: firmware-check "ok" keyed only on release+manifest,
    stale-ok on same-version pack swap enshrined (`:2088`); D62 hashes
    firmware after the kernel already consumed it, manifest unsigned
    (`:1828` — physical-access design, presented as integrity check);
    post-build permissions mostly string-presence (`:2449`, `:4623`
    exec bit only for rcS); key=value parsers last-wins ×4 hiding
    duplicate keys; `default_hash()` first-line only; duplicated
    power-cut scaffolding ×3 and non-exception-safe fault-restore in
    `TestCheckRcsFaults` (`:517-551`); thin spots S02 start-failure,
    S03/D05/D10 error branches, rcS failure isolation; docstring drift.

## Refactors in leverage order

1. Execute `rcD`/`rcK` in `World` (reverse stop, failure isolation,
   firstboot-lock wait, TERM→KILL, unmount fallback) and make the rcS
   test assert real order; replace torn-GPT substring asserts with
   execution. Add an inittab allowlist test (exact respawn set).
2. Decide the SSH end-state tests first (key-present shadow state,
   loopback scope) so the critical's fix isn't fought by the suite.
3. Run the suite under BusyBox ash in CI (install busybox, set
   `THIMSY_SH`); assert exec bits on helpers, not just rcS.
4. Give fakes semantics where claims depend on them: mount overlay +
   bind-failure injection, real flock for D50 (as D35 does), daemon
   fakes that stay alive with `/proc` comm, sync-call assertions at
   durability points, two-uid ownership check or explicit waiver.
5. Extract `linux/tests/rcs_world.py` (`World`/`WorldCase`/skips,
   lazy probe, one import path, `add_fake_tool`/`args_of`, hermetic
   env allowlist, robust call log); fix skip gating (method-level
   `needs_links`, `needs_sh` in `WorldCase.setUp`); then split classes
   by script and prune source-spelling asserts that duplicate
   behavioral coverage. Parameterize `World(family=…)` before h700.

## Checked and cleared

No try/except/pass swallowing; `check=False` sites assert rc + state;
`edit()` asserts planted-fault anchors exist. Exact-argv assertions
(ext4/vfat mounts, tcpsvd, daemon order), D60 step sequence and
other-disk-untouched by disk bytes, GUID randomization, planted
link/FIFO/hardlink victim checks with modes/contents, ssh-gate range
tables incl. IPv6/mapped/link-local, S00 boot-disk selection across
mountinfo/PARTUUID/clones/eMMC, check_rcs fault planting (bashisms,
sync-path, order, CRLF, shebang, by-name), storage/info mount options
exact, hash validation fail-closed, shadow non-root preservation,
persist reader, S04 board matrix, D35 lock/pid/airplane behavior.
D15/D30/D40 and genimage/board-id pinning live in sibling files — not
gaps. Gaps in this review: suite not run end-to-end here (spot tests
only), dedupe by report text, device/BusyBox behavior inferred.
