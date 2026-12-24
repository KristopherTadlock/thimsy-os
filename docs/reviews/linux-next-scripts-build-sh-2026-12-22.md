# Adversarial review: `scripts/build.sh`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (493 lines). Byte-identical at
current linux-next tip `3f3bc53d`, so all findings stand at tip.
Deduped against PR #160: the offline-mods review already filed that
the mods are never run in composition; the sprd_drm/test_dtbo reviews
cited this file's switch plumbing and dtbo step; `linux/build.sh`
(the Linux image build) is a different file, already reviewed. Below
is this orchestrator itself: variant/input identity, preflight,
mount/lock lifecycle, the written/deleted lists it defines, and
whether the finished `.pac` is ever verified. The patchers' and
mods' internals are cited only where this file consumes them.

## Architecture verdict

The shape is right for a vendor-image repack: one entry point,
switches validated up front for the test modules, REFRESH/PRSWAP/
ES-DE builds named so they cannot replace the release's `.pac`,
a same-`work/` build lock, stale-mount/loop prechecks, fresh
super/system extraction every build, module results held to pinned
hashes by the patchers, the dtbo held to the approved image, and a
read-back check (`check_image_files.py`) that the mods' writes
reached the image file before it is packed. Weaknesses are identity
and failure honesty at the joins: several switches change the
firmware without changing its name, the recorded commit does not
cover everything the build runs, the base PAC is trusted on first
use, and the finished `.pac` is renamed into place unverified.

## Medium-high

### 1. Most variant switches do not change the build's identity

Only ES-DE, REFRESH and PRSWAP enter `VARIANT` (`:163-165,205-210,
232-240`), and with it the `.pac` name, `THIMSY_BUILD_VERSION` and
the PAC product version (`:480,490`). `DOCK_FIX=0` (stock dtbo),
`CHARGE_FIX=0`, `COMPOSER_FIX=0` and `COMPOSER_FIX=ct4k` all write
the release-named `out/RG_Cube_Thimsy_OS_v1.0a.pac`, overwriting a
release build there, with identical Settings version; on the device
only the module hashes tell them apart. Worse, `CHARGE_FIX=1` /
`COMPOSER_FIX=1|ct4k` without `SYSTEM_IMG` are accepted silently
(`:245-256`) although the header says those fixes ran only with the
1.4.4 system — an untested-on-1.2 combination under the release
name, with no warning line. `EDID_1440=0` keeping the release name
is an owner decision, but it compounds the same ambiguity, as do
`ALLOW_BUNDLED_CORES=1` (a core kept from the base image) and an
arbitrary `SYSTEM_IMG`: every 1.4.4-based build is `v1.0a`.
`THIMSY_RELEASE` can label a build, but nothing requires it for a
non-default switch and it never reaches the file name.

### 2. The recorded commit does not cover what the build runs

`THIMSY_COMMIT` gets `-dirty` only when `git diff --quiet HEAD`
fails (`:175-177`) — tracked files only. An untracked
`mods/99-local.sh` is run by the glob at `:410-413` and an untracked
helper or data file used by a tracked mod is built in, while
`ro.thimsy.commit` records the clean hash (probe-verified shape:
untracked file present, `git diff --quiet HEAD` still clean). A
caller-supplied `THIMSY_COMMIT` is checked only for hex shape by
`mods/05-version.sh`, not that it exists or matches the tree. The
external inputs — `SYSTEM_IMG`, `ESDE_APK`, the download cache,
`MKBOOTIMG`/`AVB_KEY`, boot-logo files — are likewise outside the
recorded identity, so two different firmwares can carry the same
version and commit.

### 3. The base PAC is trust-on-first-use

`fetch.sh` pins the download parts, but the extracted PAC itself
has no expected hash in the script. If `work/pac/*.pac` exists it
is used as-is: with a `.sha256` sidecar it is checked against that
sidecar (both live in the same shared `work/` volume, so replacing
both passes), and without one it is checked only by `pactool.py
verify` — the PAC's own CRCs, which any modified PAC can recompute
— and then recorded as trusted (`:362-374`). The comment "a PAC
changed on disk is never built from" holds only while the sidecar
is intact and honest. A symlink at the PAC path is followed the
same way.

### 4. Mount/loop cleanup has failure shapes that strand state

`mounted=1` is set only after `sudo mount` returns (`:402-403`): a
mount that attaches the loop device and then fails, or a kill in
that window, leaves the image attached with cleanup unaware, and
the next build refuses at the `losetup -j` precheck until a human
detaches it. Cleanup ignores umount failure (`:339-346`), and
`wait_for_loop` reads a failed `sudo losetup` (expired timestamp,
for example) as "no loop device" because it tests only for empty
output. The keepalive that refreshes sudo (`:322`) exits silently
if `sudo -n -v` ever fails, so a later step can block on a password
prompt mid-build despite the header's "password once, at the
start". There is no INT/TERM trap, only EXIT: TERM does run cleanup
(probe-verified), but SIGINT delivered to the script alone waits
for the foreground child to finish first (probe-verified), and
SIGKILL/power loss leaves the mount for the next build to refuse.
`loopdev` from `losetup -f` is also taken without reservation, so
another process can claim it before the mount.

### 5. The written/deleted lists see regular-file contents only

Both lists are `find -type f` (`:408,415-418`), so a mod that
creates or retargets a symlink, creates a directory/device/FIFO,
or changes only mode/owner/xattrs of a file is invisible to
`check_image_files.py`: the content hash is unchanged or the path
never appears. (Replacing a file with a symlink or directory is
caught, via the deleted list.) The deleted list itself is built
with process substitution (`:418`), whose failures are not
propagated even under `pipefail`: if the second `find` dies
partway, `comm` sees a truncated after-list and reports files as
deleted that are still there (probe-verified: failing producer,
pipeline exit 0, spurious deletion emitted). `-cnewer` against a
stamp also misses a write whose ctime lands at or before the stamp
under a clock step backwards during the build.

### 6. The finished `.pac` is never verified, and never fsynced

The output is assembled in `pac.partial`, CRC-fixed, info-stamped
and renamed over the release name (`:487-491`), then super/system
are deleted and the script exits 0. `pactool.py verify` is never
run on the output, no replaced partition is read back from the
super or the PAC, and neither the partial file nor the `out/`
directory is fsynced before/after the rename — so a writeback
error or power loss after `mv` can leave a corrupt file under the
final name with the inputs already removed, and a replace that
wrote the wrong bytes still gets a matching CRC computed over
them. The same no-fsync shape applies to the base PAC's recorded
`.sha256`.

### 7. Preflight runs late, and half of it is missing

The quick tests run before the lock, before switch validation and
before tool checks (`:147-155`), so an invalid switch or missing
tool is discovered only after the test suite, and two concurrent
builds both run tests before one is refused by the lock. Of the
header's needs list, only 7-Zip, the erofs tools, `secilc`,
`debugfs`, `fdtoverlay`, `aapt` and `nano-bootlogo` are checked;
`curl`, `xz`, `zstd`, `unzip`, `e2fsck`, `resize2fs`, `dumpe2fs`,
`setfattr`, `flock`, `cc`, `python3` and `sudo` are assumed and
fail where they are first used — inside `fetch.sh`, the `cc` line,
or a mod with the image already mounted. `ESDE_APK` with
`SYSTEM_IMG` is refused only inside `mods/37-esde.sh`, after
download, extraction, mounting and mods 05–30, and by the presence
of `etc/gammaos/apps.list` rather than by the switch combination
the header forbids; a `SYSTEM_IMG` without that file would take
ES-DE on 1.4.4. `THIMSY_RELEASE` charset/length is likewise
validated only in `mods/05-version.sh` after mounting, and the
REFRESH/PRSWAP suffix append (`:209,239`) can push a 40-character
release over the limit or double a trailing space into a late
refusal. There is no disk-space preflight although the README
wants about 40 GB.

### 8. `SYSTEM_IMG` and the signing inputs are identified by shape

Any regular file is accepted as the 1.4.4 system (`:157-160`); the
checks are the charger rc/binary and button-map assets, plus
`mods/05-version.sh` requiring a GammaOS version line. Nothing
pins the image to the RG Cube, to 1.4.4, or to a known hash, and a
smaller image is zero-padded to the partition (`:385-390`).
`e2fsck -fy` then repairs it in place with stdout discarded and
exit 1 accepted (`:395-398`), so a damaged image is silently
modified — files possibly moved to `lost+found` — before the
before-list is taken, and the build proceeds. `resize2fs` is given
`size/4096` blocks, assuming a 4096-byte filesystem block size
the script never checks. `AVB_KEY` is any existing file and
`MKBOOTIMG` any existing file or PATH command (`:286-288`): a
wrong AVB key signs vendor_boot with a key the bootloader does not
expect and the build still succeeds, and a bare `mkbootimg` name
breaks the `AOSP` derivation (`:291`), producing boot-logo paths
under a relative directory and a misleading refusal.

## Medium

- **Lock scope.** The lock covers one `work/` (`:154-155`). The
  Docker service mounts a volume over `work/` while `out/` stays in
  the checkout (compose.yaml), so a host build and a container
  build of the same checkout hold different locks and race on the
  same `out/*.pac.partial`. The lock fd is inherited by every
  child (only the keepalive closes it), so a stray mod/tool process
  surviving the build keeps the next build refused, with no holder
  named in the message.
- **Fixed names follow symlinks.** `work/.lock` is truncated
  through a planted symlink, `pac.partial` is overwritten by `cp`
  through one, and the stamp/lists/`crc16arc`/`*.patched` outputs
  are all fixed paths in the shared `work/`/`out/` written without
  `O_EXCL` or link checks. `work/` is build-owned, but it persists
  across builds and containers and mods run with a live sudo
  timestamp.
- **Environment leakage is inconsistent.** Switches the caller
  exported stay exported to mods and patchers; the same switches
  set only in the script do not. The mods' cwd is the caller's,
  the cache directory is never created by this script, and the
  mod glob's order is locale collation over two-digit prefixes,
  with a literal unexpanded pattern (and a late failure) if no
  mod matches.
- **Informational steps are fatal.** `df -h | tail -1` after the
  mods (`:414`) and either `find` failing on an unreadable or
  vanishing path stop the build under `pipefail`, although the
  `df` output is only a log line.
- **`ROOT` is spelling-deep.** `cd "$(dirname "$0")/.." && pwd`
  (`:144`) resolves a symlinked invocation to the link's tree, not
  the script's, and keeps logical symlink components, so the
  `losetup -j` identity check compares the spelling this build
  used, not necessarily the one an earlier build attached with.

## Checked and cleared

`set -euo pipefail` throughout; most switch values validated with
named refusals; REFRESH/PRSWAP/ES-DE naming and release suffixes;
same-`work/` lock with the keepalive closing the lock fd;
stale-mount and loop-attachment prechecks; fresh super/system
extraction each build so a failed build's half-patched images are
not reused; `sync -f` before umount and waiting for the loop
device to detach before packing; `e2fsck -fn` after the mods and
after zeroing free blocks; exact-size `pactool replace`; both
dtbo/vendor_boot slots and both logo copies written deliberately;
the output held as `.partial` until the final rename so a failed
build leaves the previous `.pac` intact; the archive password is
the published upstream one, so its presence in argv is not a leak;
TERM runs the EXIT cleanup (probe-verified).

## Gaps

Static review plus synthetic shell probes (trap/signal shape,
process-substitution failure, untracked-file dirty check,
`bash -n` clean); the build itself was not run — it downloads the
release, loop-mounts with sudo and writes a `.pac` — and nothing
was run in Docker or on a device. Mods, patchers, `pactool.py`,
`lptool.py` and `check_image_files.py` were read only for the
contracts this file depends on; whether a wrong-AVB-key or
wrong-device `SYSTEM_IMG` build is caught by the flash tool or
bootloader is assessed from the script, not observed. Tip assessed
by diff (byte-identical).
