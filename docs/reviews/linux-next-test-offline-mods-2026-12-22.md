# Adversarial review: `tests/e2e/test_offline_mods.py` (1,311 lines, 47 tests)

Reviewed at queue base `373eaef6`. The file is byte-identical at current linux-next
`975da983` and on PR #164 (`remove/drastic-runner` `af0ddc04`, which does not touch it).
Review only, no fixes.

Dedupe: no prior single-file report covers this suite or its subjects. The recurring
classes it shares with earlier test reviews — no count/skip floor, self-oracle fixtures,
substring pins — are cited as instances, not re-derived. Run evidence: from a base archive
extract (`tests/`, `mods/`, `scripts/`), `unittest discover -p test_offline_mods.py` ran
**47 tests, OK, skipped=7** in 12.6 s; the 7 skips are the AOSP-sandbox tests (finding 1).
Two mutation escapes below were demonstrated in that extract, the rest are by reading.

Paths: `T=` this file, `M=` `tests/e2e/modrun.py`, `U=` `tests/util.py`,
`S=` `tests/fixtures/systree.py`, `B=` `tests/fixtures/setup_sandbox.py`.

## Verdict

A strong suite where it runs: real mod scripts executed as root in a user namespace on
fake `/system` trees for both bases, exact manifest comparisons (path, hash, mode, link
target) around skips, refusals and second runs, exact payload member sets and modes for
several driver packs, and a genuinely deep case matrix for the Dolphin and PanVK
first-boot hooks. False confidence concentrates in three places: the first-boot hook
execution tests mostly do not run in CI, the mods are never run in the sequence the
build runs them, and the idempotence claim in the file's own header is broader than what
is pinned.

## High

1. **Seven of 47 tests — every first-boot hook execution test — skip without a local
   AOSP tree, including in CI, and nothing fails on the skip.** The ARMSX2 (`T:190`),
   Azahar (`T:294`), Dolphin-replace (`T:442`), Dolphin (`T:536`), ScummVM (`T:753`),
   hakuX folder (`T:846`) and hakuX PanVK (`T:1105`) hook tests all `skipTest` unless
   `setup_sandbox.available()`, i.e. `~/gammaos-src/gammaos/setup.sh` exists (`B:53-54`).
   The CI workflow (`.github/workflows/host-tests.yml`) checks out only this repo and
   runs `tests/run.sh quick`; it never provides an AOSP tree, so in CI these hooks are
   verified only by the text assertions in the mod tests. There is no count floor, no
   skip budget, and no fail-if-missing anywhere in the chain: deleting any subset of
   the 47 tests, or the whole file's registration, is green. The same shape one level
   down: `ModCase.setUp` skips the entire class without user namespaces or any of
   `unshare/zstd/xz/unzip/gzip/tar/awk` (`M:18-22`), and the workflow's apt list does
   not name several of those tools — they happen to be in the runner image today; if
   one drops, the file silently stops testing anything. When the sandbox tests do run,
   `SETUP_SOURCE` is whatever `~/gammaos-src` happens to be: no version or hash is
   pinned, so a stale or newer GammaOS `setup.sh` than the base the fixture models
   (`S:SETUP_NANO`/`APPS_LIST`) is tested against without anything noticing.

2. **The mods are never run in composition.** `scripts/build.sh` runs every
   `mods/*.sh` in glob order against the same mounted system tree and the same cache.
   Here each mod gets a fresh `systree.build` tree (`T:16-20`); the only sequences are
   hand-picked pairs (45-dolphin→45-replace, 47 folder+PanVK in one mod). Untested
   interactions include: five-plus post-install hooks accumulating in one `setup.sh`
   and one `apps.list` (marker/anchor collisions, hook ordering relative to
   `install_apps`, duplicate function names), 05 and 52 both appending to `build.prop`,
   25/16/49 setup-step insertions relative to each other, and cache state shared
   across mods. The sandbox tests compound this: each extracts one hook into the real
   `setup.sh` with a one-app `apps.list` (`B:apps`), so hook-vs-hook and
   hook-vs-other-apps behaviour at first boot is unexercised even where the sandbox
   runs. A mod that corrupts a shared anchor another mod already used passes here and
   fails (or silently mis-inserts) in the real build.

3. **The header's idempotence claim is broader than the pin.** The docstring promises
   "each run twice: the second run must change nothing, or refuse loudly"
   (`T:1-2`), but `OFFLINE` (`T:12`) lists 12 of the ~19 mod entry points the file
   tests. 45-azahar, 46, 47, 52, 16 and 49 pin their own second run; **54-shaders has
   no second-run check at all**, and 37's two runs are both the no-`ESDE_APK` skip —
   the ES-DE install path's idempotence (and success path) is never exercised here.
   Worse, the generic check accepts either outcome without pinning which:
   a second run that exits non-zero passes as long as stderr is non-empty
   (`T:1305-1310`). Mutation-verified: making 58-bootanimation refuse loudly on its
   second run keeps `test_second_run_changes_nothing` green — a mod regressing from
   idempotent to refuse-on-rerun (which would break a resumed build) is invisible.
   And the manifest that proves "changes nothing" records only kind, content hash and
   mode (`U:manifest`): ownership, xattrs/SELinux labels and mtimes are invisible, so
   a second run that re-chowns or relabels the tree passes. `setfattr` is a logging
   shim (`M:21`), and label calls are asserted only for 27 and 51 — 54's directory
   labels, 55's and 58's installed files have no label assertion at all.

## Medium-high

4. **The sandbox fakes cannot express the failures the hooks exist for.** `pm`,
   `chown`, `restorecon`, `svc`, `nsenter`, `settings` and friends are loggers that
   always exit 0 (`B:FAKES`); assertions are that the right command string was
   logged, never that ownership or labels took effect. The Dolphin-replace hook test
   states the gap itself: "the sandbox's pm takes any APK, so it updates in place"
   (`T:443-445`) — signature-mismatch detection, uninstall-keeping-data, and the uid
   change the hook re-reads (`T:428-430`) are never exercised; only ordering is.
   Similarly 25-usb-mtp's inserted step (`svc usb setScreenUnlockedFunctions mtp`
   under `nsenter`) is asserted as exact text (`T:63-76`) and executed nowhere in
   the tree, and 16/49's hooks are asserted as verbatim copies of the repo `.hook`
   files plus position (`T:1248`, `T:1282`) with no execution in this file (Brave's
   hook logic has a unit suite elsewhere; Joey64's is covered only as text here).
   Failure injection is nearly absent throughout: shims always succeed except `curl`,
   so mid-write failures — `setfattr` refusing, tar/zstd failing, disk full during a
   payload write — have no test for any mod.

5. **Failure atomicity is enshrined as partial, against the header.** When 27 finds
   unexpected PPSSPP binds it fails, but the keylayout and idc files (and their
   directories) are already installed, and the test explicitly pops them from the
   manifest before comparing (`T:112-121`). "Refuse loudly and leave the tree as it
   was" (`T:2`) is therefore false for the one mid-mod refusal the file checks in
   detail, and the test would keep passing if the residue grew. The other refusals
   (45 meta.json, 52 old SurfaceFlinger, 51 stale lock) do assert an unchanged
   manifest — the inconsistency is the point: nothing pins a uniform contract.

6. **Self-oracle fixtures and byte-equality to repo files.** 27's keylayout/idc, 51's
   arcade tables, 54's shaders, 55's hotkeys, 58's bootanimation and 16/49's hook
   text are asserted byte-equal to the repo copies they were installed from — wrong
   shipped content passes; only the copy is tested. The fake trees are hand-maintained
   (`S:SETUP_12`, `SETUP_NANO`, `APPS_LIST`, `CONTROLS_INI`, `MALISX2_META`) and
   nothing ties them to the real inputs: the fixture's Dolphin APK is
   `dolphin-master-2609-197.apk` while `mods/added-apps.txt` now ships
   `dolphin-2609-382-a33da0457-thimsy3.apk`. The mods derive the name by pattern, so
   the tests still pass — which is exactly the drift mechanism: a future added-apps
   rename that breaks a mod's pattern, or a controls.ini format change in a PPSSPP
   bump, is invisible until a real build.

## Medium

7. **05-version: the setup step and the model rewrite are unasserted.**
   `mods/05-version.sh` also inserts a first-boot step resetting a GammaOS device
   name and rewrites `ro.product.*model/name` values containing GammaOS. The fixture's
   model is `RG Cube` (`S:build`), so the rewrite never fires, and no assertion reads
   `setup.sh`. Mutation-verified: neutering the device-name step keeps
   `test_05_version` green. `THIMSY_BUILD_VERSION`/`THIMSY_VERSION` themselves are
   neither validated by the mod nor probed by the test (unlike release/commit, whose
   bad-value matrix at `T:50-55` is good): a version containing `/`, `&` or a newline
   goes into the sed replacement and `build.prop` unchecked. `product/etc/build.prop`
   being untouched is also unasserted.

8. **45-armsx2 is asserted much more weakly than its siblings.** On Nano the tar
   member set is not exact (extra members ship unnoticed), only `meta.json`'s
   mode/uid and the driver directory's are checked — the `.so`'s are not — and the
   prefs are substring checks that duplicate keys would pass (`T:157-176`). On 1.2
   the payload's contents are not asserted at all, only that the file exists
   (`T:186`). `test_45_skips_without_armsx2` removes the MaliSX2 zip, not ARMSX2:
   the skip-when-app-absent path (zip present, no ARMSX2 line) is untested for both
   45-armsx2 and 45-dolphin.

9. **Skip assertions without a manifest.** 54 on 1.2 (`T:230-231`), 58 on 1.2
   (`T:1200-1202`) and 12 with no overlays (`T:83-84`) assert only that stdout
   contains "skipping"/the skip line; a mod that writes first and then prints the
   skip message passes. Most other skip tests do compare manifests — again the
   inconsistency. `assertIn("skipping", ...)` also cannot distinguish skipping for
   the intended reason from skipping for a wrong one where the message is generic.

10. **Narrow matrices where the mod has more branches.** 51: only MAME's lock hash is
    made stale — fbneo/mame2003_plus staleness, `ALLOW_STALE` values other than
    unset/`1`, and a missing table are untested. 52: `THIMSY_MONITOR_4K` values other
    than unset/`0`/`1`, a pre-set `ro.gammaos.display.y420=false` (only `uhd` is
    pre-set, `T:1158`), and the capability oracle is string presence in a fake ELF —
    the test enshrines grep-the-binary as proof of the 4:2:0 output. 46: a missing
    or partial ROM pack (only `sky.dsk`, no `.scummvm` marker) and version derivation
    from a differently-named ScummVM APK are untested; the ini is exact only for the
    fixture's version. 47: the PanVK zip is accepted with a minimal meta.json and a
    bogus `SHA256SUMS.txt` (`T:906-908`) — no schema/sum validation is expected,
    in asymmetry with 45-dolphin's meta refusal matrix; a corrupt PanVK package
    ships. 27: only `Cross` is made unexpected; other face buttons, trigger tokens
    and payload member modes/uids (`read_payload` drops metadata) are unchecked, and
    `controls.ini` assertions are substrings, so other binds can be mangled freely.

11. **Hook extraction by string slicing, host-dependent leftovers.**
    `hook_in_setup` cuts from a start marker to the first `\n}\n` after the function
    (`T:188-196`): a helper defined after the post function, or a nested `}` at
    column 0 inside it, silently changes what is tested. The `/dev/mali0` →
    `/state/mali0` rewrite asserts its count in the Azahar/Dolphin/PanVK tests but
    not in Dolphin-replace (`T:454`); a second occurrence would read the build
    machine's real `/dev` (bind-mounted into the sandbox, `B:binds`), making the
    result host-dependent. The 1.2 PanVK test (`T:1124`) is the honourable
    exception that runs the extracted lines without the AOSP tree.

## Medium-low / low

- The cache directory is shared across builds within one test (`M:setUp` makes one
  `self.cache`; `T:build` rebuilds only the system tree), so cross-base and
  cross-case cache contamination is possible in both directions — masking a mod that
  wrongly reuses cache, or coupling cases that look independent. The 05 bad-value
  loop and the second-run loop both reuse it.
- Message assertions are substring-based throughout (`assertIn("skipping", ...)`,
  stdout fragments); a mod printing the right words while doing the wrong thing is
  caught only where a manifest or exact-content assertion backs it up. The exact
  `setup.sh` equality for 25 (`T:76`) shows the stronger pattern exists.
- Subtest loops rebuild into the same `nano`/`v12` paths; a failure mid-loop leaves
  the tree for the next subtest's `build` to delete, which is fine, but shim logs
  (`self.log`) accumulate across subtests, so `shim_calls` assertions can be
  satisfied by an earlier case's calls (27 checks setfattr per base in one log).
- `test_37_esde_errors` asserts a curl shim call happened but not the URL beyond the
  `https://gitlab.com/` prefix in the failure message; the download's destination
  and partial-file cleanup are unchecked (manifest covers the system tree only, not
  the cache).

## Checked and cleared

Exact manifest equality around most skips/refusals/second runs; exact payload member
sets and modes for Azahar, Dolphin, PanVK, ScummVM and hakuX settings; the Dolphin
hook case matrix (fresh/untouched/picked/own-driver/unfinished/no-Mali/moved-config/
failed-then-retry) and the PanVK matrix on both bases, where they run; 05's
release/commit validation matrix; 51's stale-lock and missing-licence refusals;
45-dolphin's meta.json refusal matrix with unchanged manifest; 52's old-SurfaceFlinger
refusal; the write-through-symlink refusal (`T:1204`); 25's exact-text insertion;
both-bases coverage for 05/12/25/27/37/45/47/51/52/55/58/16.

## Refactors, in leverage order

1. Make the hook execution tests run in CI: vendor a pinned `setup.sh` fixture (or
   fetch the exact base's) and fail — not skip — in CI when it or the tools/userns
   are missing; add a test-count/skip floor for the file.
2. One composition test per base: run the offline mods in build.sh's glob order on
   one tree and cache, assert the cumulative `setup.sh`/`apps.list`/`build.prop`,
   then run the sequence again.
3. Derive the idempotence list from the mods directory (every offline entry point,
   54 included), pin each mod's second-run outcome (ok vs refuse), and extend the
   manifest to ownership/xattrs or assert setfattr calls for every installed file.
4. Failure-injection shims (setfattr/tar/zstd/pm failing at chosen points) and a
   uniform refusal contract: manifest unchanged, no residue — fixing or explicitly
   documenting 27's partial install.
5. Tie fixtures to real inputs: generate `APPS_LIST`/APK names from
   `mods/added-apps.txt`, and assert content properties (not byte-equality) for the
   shipped tables/shaders/hotkeys where a wrong file would matter.

## Gaps

Static review plus the run/mutations above; no real GammaOS base tree, no device, no
first-boot run. Whether CI's runner image currently provides all of `modrun.TOOLS`
was not verified against a live run; the claim is that nothing would fail if it
stopped doing so. Dedupe by prior report text.
