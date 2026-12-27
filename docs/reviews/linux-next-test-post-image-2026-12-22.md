# Adversarial review: `linux/tests/test_post_image.py`

Reviewed at queue base `373eaef6` (891 lines, 47 tests). At current
linux-next tip the file grows +40/−3 (a PanVK pack fixture and
`test_no_gpu_pack_stops_before_any_root`); none of the findings below is
fixed by that delta. PR #164 does not touch the file. Review only, no
fixes.

Evidence: full read of the test, `post_image_fake_tool.py`, and the
subjects (`board/common/post-image.sh`, `post-image.d/{10,20,28,30,40}`,
`lib/card.sh`, `board/rk3566/post-image.d/{22,25,50}`); suite run at
base from an archive extract, **47/47 passed**; three subject mutations
run against `Rk3566CardTest`; one cfg mutation run against the full
file; fake-tool probes. CI traced: `tests/run.sh linux` →
`linux/tests/run.sh` discover, run in `host-tests.yml`.

Deduped against the `gpt_check.py` review (GPT entry attributes,
idbloader-by-absence, cfg-reader absorption — cited, not re-raised) and
the `test_packages.py` review (CI never runs Buildroot/genimage).

## Verdict

A genuinely strong assembly suite: exact tool order and step order,
per-device roots/data/boot/info, Bluetooth matrix (OA-15), GUID pinning
checked against the real `card_image.py` and `gpt_check.py`, and one
class running the real `gpt_check.py` on fake-genimage GPT images
(good / other-release / basic-data). The false confidence is in what
the fakes cannot represent — file type, mode and binary content — and
in argv/manifest fields nobody asserts.

## Medium-high

### 1. The fake filesystem is text-only: modes, symlinks, empty dirs and binary content are invisible

`post_image_fake_tool.tree()` records `{path: text}` with
`decode("utf-8", "replace")`; symlinks to directories and empty
directories are dropped entirely (probe-verified), symlink targets and
file modes are never recorded, and `fsck.erofs --extract` recreates
plain text files. So the whole stage-assembly contract that is about
anything but names and text is unasserted: the family hook's
`chmod 0755` (`10-erofs.sh`), `device.json`/`board-id` `chmod 0644`,
the Syncthing pack's `0644`, `cp -a` preservation of the overlay's and
Bluetooth pack's links, and modules/firmware that are links. A real
tier root is mostly symlinks (busybox, ld.so, …); a script change that
dereferenced or dropped them would pass. Mutation-verified: hook
`chmod 0755` → `0644` passes `Rk3566CardTest` 10/10.

### 2. Argv is asserted by subset and the fakes accept anything; the update manifest is barely read

The fakes ignore unknown flags, and the assertions sample argv:
`mkfs.ext4`'s `-F -q -E root_owner=0:0 -d <stage>` is never asserted
(mutation-verified: deleting `-E root_owner=0:0` passes 10/10 — the
data partition's root ownership is a stated contract, "only root
writes here"); `genimage`'s `--rootpath/--tmppath/--outputpath` are
never asserted; `fit.py` and `card_image.py info` argv are sampled by
`a.index(...)` lookups. `mkupdate.py` is not even logged, so its argv
is wholly unasserted, and the update tar is checked for member names,
`device=` and `root.erofs` bytes only — `boot.img`/`u-boot.itb`
contents are never compared with the card's, and the manifest's
version/release/commit/family are never read. Mutation-verified:
`50-update-file.sh --version 0.0.0` passes 10/10. The Rig also does not
scrub `THIMSY_RELEASE`/`THIMSY_GIT_SHA` from the inherited environment
(it pops seven other variables), so the manifest the suite produces
depends on the caller's shell — which is presumably why it is not
asserted.

### 3. The bmaptool branch is untested, and whether it runs depends on the host

`30-genimage.sh` runs `bmaptool create` when `command -v bmaptool`
succeeds. The Rig's PATH is `fakebin` + the real PATH, with no fake
bmaptool, so on a machine that has bmaptool the real one runs against
the fake JSON card, unasserted (and its `.bmap` output, and the
`rm -f "$card.bmap"` on rerun, are never checked); on a machine
without it the branch never runs. Either way the suite's behaviour
differs by host, and a bmaptool failure mode (`card_die "$id: bmaptool
failed"`) is never presented. The same PATH inheritance is already
acknowledged for `cp` (`fake_coreutils` skip), but not closed for the
other real tools the scripts may pick up.

### 4. Failure and edge arms are sampled once, mostly single-device

`FAKE_FAIL` is used only for `genimage`. Unpresented: `mkfs.erofs`,
`fsck.erofs`, `mkfs.ext4`, `fit.py` and `card_image.py` (cfg and info)
failures; `40-gpt-check.sh`'s accumulate-and-continue across devices
(the `failed` list — the one failure test is single-device, so
stopping at the first bad card would pass); its missing-card,
missing-idbloader and missing-`CARD_INFO_MIB` arms; the runner's
bad-family, non-executable-part and missing-family-directory arms
(a `--family=` typo is silently skipped by the runner and only caught
later, if at all, by `card_init`); duplicate, empty or
known-plus-unknown `THIMSY_DEVICES`; `ROLE=none` (no tier/hw word)
skipping; a QEMU tier that *has* `gpu-swrast.erofs` (only its absence
is presented); a missing kernel `Image` (missing dtb is presented).

## Medium

- **No count/skip floor.** `needs_sh` skips every class but
  `BootCmdTest` when no shell is found, and nothing pins the 47-test
  count in CI's discover run; deleting a class, or a shell-detection
  regression, stays green.
- **Determinism is checked on two files.** `test_rerun_is_clean`
  compares the card image and cfg only — not `rootfs.erofs`,
  `data.ext4`, `info.vfat` or the update tar, whose byte-reproducibility
  (epoch, UUIDs, tar times) is the stated point of several scripts.
- **Fake genimage does no size validation.** It checks inputs exist,
  never that they fit their partitions. Root and data oversize are
  script-checked and tested; an oversize `boot.img` or `info.vfat`
  passes the fake and would only fail real genimage (boot is caught
  later by `50-update-file.sh`'s `--max-boot`, after the card is
  written). The fake `fit.py` likewise never checks the kernel/dtb it
  was handed exist or what they contain.
- **`lib/card.sh` readers are only fed the two real cfgs.**
  `CardLibTest` asserts sizes/output/images for rk3566 and qemu; no
  synthetic cfg (comments in odd places, `size = 0`, K/M/G units,
  duplicate partitions, dashed image names) and `card_release` gets
  three well-formed cases (no duplicate keys, CRLF, spaces, or a
  version with a suffix). The cfg-reader absorption findings from the
  `gpt_check.py` review apply to this shell reader too and are not
  re-raised.
- **`BootCmdTest` is substring-shaped.** Line presence and a few
  orderings are asserted, but e.g. the magic check is not ordered
  before the `mmc read`, and `part uuid …:3` is a literal matched
  against itself. (The partition-order half is in fact covered
  elsewhere: swapping the root/data blocks in `genimage.cfg` fails 25
  tests — see Cleared.)
- **Shared class run.** `Rk3566CardTest` runs the assembly once in
  `setUpClass`; a failure there fails all ten tests identically, and
  the tests read shared mutable state, so an order-dependent mutation
  by a future test would be hard to see. `Rig.close` also removes the
  tree even on failure, leaving no artefact to inspect.

## Cleared

- Exact tool/step order, per-device outputs, Bluetooth only where the
  device has it, pack/overlay clash and copy-failure arms, no-pack and
  non-boolean arms.
- GUID pinning: cfg text equals `card_image.pin_cfg(...)`, disk and
  per-partition GUIDs equal `gpt_check.pinned_guid(...)`, release
  fallback chain (env → build.props → `0.0.0-dev`) and bad-release arm.
- Real `gpt_check.py` end-to-end: good card passes, other-release cfg
  fails, basic-data entry fails; invocation argv asserted exactly.
- Partition order is pinned in practice: swapping root/data in
  `genimage.cfg` fails 25/47. An extra `mkfs.erofs` flag is caught,
  incidentally, by the positional argv assertion.
- Tier mode: root-only check, not-erofs and too-large arms, no calls,
  no `cards/` created. QEMU card shape and explicit tier dir.
- `boot.cmd` ↔ `uboot.fragment` join is exact
  (`uboot_bootcmd.kconfig_line`), board-check placement before `bootm`,
  FIT header/bootargs agreement with `fit.py`.

## Refactors, in leverage order

1. Make the fake tree record type, mode and link target (and a hash for
   binary content), and extract recreating them; assert hook/device.json
   modes and at least one symlink end-to-end.
2. Assert full argv for every logged tool, log `mkupdate.py`, and read
   the whole update manifest plus boot/uboot bytes; scrub
   `THIMSY_RELEASE`/`THIMSY_GIT_SHA` in the Rig and set them explicitly.
3. Fake `bmaptool` on PATH (present and absent cases) and stop
   inheriting the host PATH beyond a pinned minimum.
4. Parameterise the failure matrix (`FAKE_FAIL` per tool, two-device
   gpt-check accumulation, runner arms) and add a test-count floor.

## Gaps

No Buildroot, real genimage, real erofs/ext4 tools or device run —
fake fidelity is assessed from the fake's code, not against the real
tools. Windows/Git-Bash shell path not run. Tip delta assessed from
the diff, not by running the tip file.
