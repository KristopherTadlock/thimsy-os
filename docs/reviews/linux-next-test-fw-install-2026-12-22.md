# Adversarial review: `linux/tests/test_fw_install.py`

Date: 2026-12-22 · Review #488 · Review only, no fixes
Reviewed at queue base `373eaef6` (365 lines, blob `6e90091`,
22 tests). At the current linux-next tip `0d1b6b608` the file
differs only in `test_the_arc_d_loads_the_chips_drivers`: the
ARC-D/ARC-S module lists gained `panfrost` (a0e1af823), in the
test and the device JSON alike. Nothing else under the subject
(`fw_install.py`, `fwinstall.py`, `test_fwinstall.py`, the
committed `firmware.json`/`firmware.mk`, the recipe, the ARC-D
JSON's firmware fields) changed base→tip, so every finding
stands at tip. No existing report or commit for this file on
the review branch and no Review #488 comment on PR #160
(absence-checked; review head was `2199c834`, the Review #487
commit, worktree clean, remote head identical).

Evidence: full read of the file, `linux/tools/fw_install.py`,
`thimsy_import/fwinstall.py`, the sibling suite
`linux/tests/thimsy_import/test_fwinstall.py`, the recipe and
`Config.in`, `linux/linux-ext-thimsy-firmware.mk`,
`linux-extra-firmware.mk`, and the committed RK3566 document
(306 entries, 10 downloads; plan: 247 files, 57 links, 304
dests). Verified on an exact-base extract of `linux/` under
`~/workspace/projects/` (cleaned up afterwards): all 22 tests
pass. Mutation probes against that extract, restored after
each, are quoted below, as are install probes run through the
suite's own `Scratch`/`small_doc`.

Deduped against PR #160: the `firmware.py` importer review and
its `test_firmware.py` review filed the importer's
known-shape mistranslations and the unpresented shapes there;
the catalog review filed duplicate/clashing firmware paths
downstream. None is re-filed here. `fw_install.py`,
`fwinstall.py` and `test_fwinstall.py` are still in the queue
unreviewed, so subject behaviour is cited only as what this
suite does or does not pin. The findings below are this
file's own pins, fixtures and coverage shape.

## Verdict

The layering is right and is the model for a generated-data
seam: a scratch install of a small document (overlay bytes
through a listed-target link, unlisted-target link as copy,
regdb excluded, modes), refusals that stop before writing,
then the committed document, its rendered `firmware.mk`, the
hash file, the hw pack selection, the recipe, and the ARC-D's
drivers/kernel/DT. Several pins are exactly the literal kind
that catches a silent regression: the tarball URL and sha256,
the ARC-D's four files and licence, `GPL-2` and
`LICENCE.open-ath9k-htc-firmware` named, no `brcm/*-pcie.*`,
the `$(file <)`-before-`generic-package` ordering, the rtw88
modprobe line as an exact line list.

The weakness is that the committed half mostly compares the
document with itself. Plan dests are checked against the
document's entries, `firmware.mk` against rendering the same
document, download sums against the same document's sums, so
a consistently shrunken or consistently wrong document is
green; and the scratch half never installs the committed
document, never runs `check`, and presents a fixture dialect
the importer does not emit. The substring pins on the recipe,
the kernel-wait extension and BusyBox pass with the line
commented out.

## Medium

1. **The committed document can shrink by a third, green.**
   `test_every_listed_file_is_installed_and_nothing_else`
   derives `want` from `doc["entries"]` and `got` from
   `plan(doc)` (`:205-212`); `test_firmware_mk_is_rendered_
   from_the_document` renders the same doc (`:242-243`); the
   hash test takes each download's expected sum from the doc
   (`:259-265`). No count anywhere: not entries, dests, files,
   links or downloads. Mutation-verified: deleting 100 of
   306 entries (keeping the ARC-D files, licence entries and
   one namer per licence) and regenerating `firmware.mk`
   from the shrunken doc passes all 22 tests. The first
   attempt at that mutation failed only incidentally, on the
   `LICENCE.open-ath9k-htc-firmware` anchor — the anchors are
   doing accidental count duty for the few names they pin.
   This is the suite that is supposed to notice an importer
   regression dropping a family's firmware; today it notices
   only if the drop hits the ARC-D, a licence namer, or makes
   the document uninstallable. Pin counts (306/304/247/57/10)
   or a dest-list hash, updated deliberately on re-import.
   The same self-reference covers wrong-but-consistent
   values: a ROCKNIX download's sha256 changed in doc and
   hash file together, and its URL path changed under the
   pinned prefix keeping the basename, both pass
   (`test_downloads_are_pinned` checks prefix only for
   `rocknix`/`rocknix-extra-firmware`, `:245-254`; only the
   tarball is literal). Buildroot's hash check would catch
   the first at download time; nothing catches the second
   until a 404 or wrong bytes with a matching edited sum.

2. **The committed document is never installed.** The scratch
   install runs a 7-entry hand-written doc; the committed
   306-entry doc is only planned. So the install path never
   executes on the shapes the real document is full of: 57
   links, most cross-directory (`brcm/… -> ../cypress/…`),
   8 paths with spaces, the one `rocknix-extra-firmware`
   download (`aw88166_acf.bin`), 13 `LICENCES/` entries, 8
   ROCKNIX overlay files. Probed, a cross-directory link and
   a space path do install correctly — but nothing in the
   suite would notice if they stopped. Synthesising a fake
   tree/dl from the plan (one file per `plan.files` source)
   and installing the committed doc into a scratch dest is
   cheap and turns the whole committed half into an
   end-to-end check: every dest present, every link resolves
   inside dest, modes throughout. It would also give finding
   1 a natural place for its counts.

3. **The recipe's install arguments are mostly unpinned, and
   the substring pins pass commented out.** `test_the_recipe`
   asserts `"tools/fw_install.py install"` and `"--dest
   $(TARGET_DIR)/lib/firmware"` (`:290-291`) but not `--doc`,
   `--tag`, `--tree` or `--dl`. Mutation-verified: replacing
   each of the four values with a wrong one passes. Those are
   the arguments that decide *which* document, tarball and
   download folder the pack is built from; a `--tag` or
   `--doc` typo is exactly the silent-wrong-firmware class
   this file exists for, and the tag check in `fw_install`
   only helps if the recipe passes the generated tag.
   Likewise mutation-verified green: commenting out the
   `LINUX_DEPENDENCIES` line in `linux-ext-thimsy-firmware.mk`
   (`test_the_kernel_waits_for_the_firmware`, `:300-304`, is a
   bare `assertIn`), and commenting out `CONFIG_MODPROBE=y`
   in `busybox.fragment` (`:330`, substring `CONFIG_MODPROBE=
   y\n` matches inside `#CONFIG_MODPROBE=y`). The rtw88
   `.conf` in the same test is parsed as exact lines — that
   is the standard; apply it to the three substring checks
   (strip comments / anchor at line start), and pin the full
   install command.

## Medium-low

4. **`check`, usage and unreadable documents are untested.**
   `fw_install.main`'s `check` subcommand — the only
   diagnostic a human runs against a generated document —
   has no test at all: not the ok line, not the problems
   listing, not exit 1. No-args exit 2 is untested. A missing
   or malformed `--doc` raises `FileNotFoundError`/
   `JSONDecodeError` out of `main` (probed) rather than the
   documented exit 1/2 — whether that traceback is acceptable
   is the subject review's call, but this suite neither pins
   it nor would notice a change. `Scratch.run` also discards
   stdout, so the install success line (file/link counts) is
   unpinned.

5. **Refusals after writing, and stale dest contents, are
   unpinned.** The missing-source refusal is asserted to
   write nothing (`:158-164`), but the folder-in-the-way
   refusal is discovered mid-install: probed, four files are
   already in dest when it stops, and the test asserts only
   code and message (`:181-189`). The link-does-not-reach
   refusal is untested entirely: probed with a two-entry
   link cycle, install writes all files and both links, then
   stops, leaving a dest whose links dangle. A second
   install never removes: probed, a file dropped from the
   doc and an unrelated `stale.bin` both survive
   `test_a_second_install_replaces_files_and_links`'s
   scenario, and the final `os.walk` chmods *every* directory
   under dest to 0755, including a pre-existing unrelated
   `other/` at 0700 (probed). In Buildroot's target dir that
   scope may be intended — other packages' firmware dirs
   included — but no test states it, and a dest-parent
   symlink is followed out of dest (probed: `rtw88` as a
   symlink installs the Wi-Fi file outside). Pin the partial-
   write and stale-file behaviour as decided, whichever way
   the decision goes; add the cycle case.

6. **The scratch fixture is a dialect the importer never
   emits, duplicated from the sibling suite.** `small_doc`
   (`:51-80`) restates `test_fwinstall.py`'s `doc()` — same
   `COMMIT`, `OV`, entries — but stripped: no `purpose` on
   most entries, no `licence_files`, no `replaces`, no
   `bytes`, `packages: []`, and both downloads carrying the
   same fake sha256 `"ab"*32`. Two hand-maintained copies of
   one fixture will drift, and the stripped copy means
   install is tested against documents missing fields the
   real one always has; if `problems()`/`plan()` starts
   requiring one, this suite stays green while the committed
   doc breaks (caught only by `test_the_rk3566_document_can_
   be_installed`), and vice versa. Share the fixture or
   derive the scratch doc from the committed one (finding
   2). The `want` set in finding 1 also excludes *any*
   upstream `wireless-regdb` entry, while `fwinstall._is_
   regdb` requires `load == "builtin"` — a regdb entry with
   `load: "file"` would make `want` and `plan` disagree in
   the direction that hides it from both.

7. **Hash-file checks are one-directional and can be
   vacuous.** Extra stale hash lines pass (mutation-verified:
   appending a `stale-removed.bin` line), licence/WHENCE
   sums are presence-only (zeroing the WHENCE sum passes),
   and the family loop is `glob("*/firmware.mk")` with no
   non-empty assertion — mutation-verified, with no
   `firmware.mk` anywhere the hash test passes having
   checked nothing (other tests would fail on the missing
   rk3566 file, but a second family silently dropping out of
   the glob would not be noticed). Assert the family set,
   and that hash names are exactly downloads + licences.

8. **ArcDeviceTest couples firmware to the whole module
   list, and the DT test asserts patch text, not the tree.**
   `assertEqual(d["modules"], ["rtw88_8821cs", "hci_uart"])`
   (`:320`) already forced an edit to this file for the
   unrelated `panfrost` change at tip — the exact-equality
   pin makes every future module addition a firmware-test
   edit, training editors to update it unread. Assert the two
   drivers are present (and in order relative to each other
   if load order matters), not the whole list. The DT test
   (`:355-363`) asserts `"rtl8821cs wifi"` and the dtsi name
   appear *somewhere* in the 1009 patch — subject line and
   context lines satisfy both — and says nothing about the
   Bluetooth half its name claims, `status = "okay"`, or
   whether the patch is in the applied series. The kernel
   fragment test is better (nine literal options), but its
   `want` dict silently takes the last of duplicate
   assignments and ignores `# CONFIG_… is not set` lines, so
   a fragment that both sets and unsets an option reads as
   set.

## Low

9. **Gating and portability shape.** `InstallTest` is skipped
   wholesale where symlinks cannot be made, yet
   `test_a_folder_in_a_files_place_stops` is separately
   gated on `SYMLINKS` although it stops before any link is
   created — coverage lost on exactly the platform
   (Windows, per `run.sh`'s `THIMSY_PYTHON`) where the mode
   assertions (`0o644`/`0o755`, `:145-146`, ungated) are
   most likely to misbehave. `can_symlink()` runs at import,
   creating a temp dir as an import side effect. Refusal
   messages are substring-pinned only; `test_a_missing_
   download_stops` does not assert dest was not created,
   unlike its missing-source sibling.

10. **No count floor for the suite itself.** Deleting a test
    class leaves discovery green; same class as other queue
    suites, noted once. `setUpClass` computing `plan` once
    also means a broken committed doc errors every
    CommittedTest at setup rather than failing the one test
    that names the problem — acceptable, but it hides which
    pin broke first.

## Checked / cleared

- Overlay-through-link bytes, unlisted-target link as copy
  with no `cypress/` dir created, regdb absent, licence
  installed, file/dir modes, second install replacing file
  and link: all pinned with literal bytes and link target.
- Missing tree source and missing download stop before dest
  is created (source case asserted; download case probed to
  the same pre-check), wrong tag and problem document stop
  with the named message.
- ARC-D Wi-Fi/Bluetooth files, link, overlay source and
  Realtek licence are literal; every named licence text is
  in the plan; no backslash names, with the Raspberry Pi
  space name pinned; `brcm/*-pcie.*` absent.
- Tarball URL/sha256 literal; hw pack merge selects the
  package and family and wireless-regdb; recipe lint clean,
  `$(file <)` ordering and no-`include` pinned, licence
  quote check, dependencies and licence-files variables
  exact, generated mk sets only `THIMSY_FIRMWARE_*`.
- rtw88 modprobe line exact; nine kernel options literal and
  present in the imported base config; ARC-D bluetooth on,
  ARC-S off.
- Cross-directory relative link and space-in-name install
  probed working (unpinned, finding 2); self-link installs
  as a copy (probed); `THIMSY_FIRMWARE_DL_DIR` is
  Buildroot's generic-package variable, not a missing
  definition.

## Refactors, in leverage order

1. Install the committed document end-to-end from a
   synthesised tree/dl, with count pins (entries/dests/
   files/links/downloads) — findings 1, 2.
2. Pin the recipe's full install command; make the
   kernel-wait and BusyBox checks comment-proof — finding 3.
3. `check`/usage/bad-doc tests; pin partial-write, cycle and
   stale-file behaviour as decided — findings 4, 5.
4. One shared fixture with `test_fwinstall.py` (or derive
   from committed); hash-file exactness and family-set
   assertion — findings 6, 7.
5. Module-list presence instead of equality; DT assertions
   on added lines and the Bluetooth node — finding 8.

## Gaps

Base-extract run, not `linux/tests/run.sh` in-tree and not a
Buildroot build: recipe behaviour is read and mutated as
text, not executed by make, so `$(file <)`/generic-package
claims are the file's own comments plus the pins, not a
build. Windows behaviour (symlink gate, mode assertions) was
reasoned, not run. Whether a shrunken-but-consistent document
is caught by the importer's golden tests or catalog checks
outside this file was checked only by grep (no count of the
committed RK3566 entries found in `linux/tests/`); the
importer-side suites are the `test_firmware.py` review's
ground. Tip delta was read for this file and its subjects
only.
