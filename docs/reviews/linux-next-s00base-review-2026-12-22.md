# Review: `linux/board/common/rootfs-overlay/etc/init.d/S00base` (681 lines)

Queue base `373eaef6`; linux-next tip `b7f38abd` changes the file
(+89/−19): factory-reset orders are versioned (`erase-2`), dropped rather
than kept when they cannot run, unreadable mounts refuse the erase,
immutable mount points are cleared, a failed name no longer retries every
boot; `/run/thimsy/game` is made root's, the osk folder becomes
nano:library 2770, a RetroArch seed config is added, DraStic folders go.
Findings below are at base; each says whether it stands at tip. Review
only — no fixes. Deduped against the PR #160 subsystem report (root-name
symlink siblings, S00base:365-425), the D60firstboot review (bootdisk save
silence), and the test_rcs review (fake-root harness shape).

## Verdict

This is unusually careful init shell: the root-name planting problem is
thought through name by name (sticky folders, protected_regular/fifos at
2, descriptor-based hand-offs deferred to the session, link checks before
chown/chmod under `data/`), the boot disk is bound to the mounted root
rather than a partition name, and eMMC partitions are refused. The gaps
are at the edges the comments do not cover: identity checks that accept
"unknown" as "match", stamp files in a nano-writable folder opened by
name, and mount/failure results recorded as intention rather than
outcome. Several base findings in factory_reset are already fixed at tip
and are not re-filed.

## Findings

### Medium-high

1. **A firmware pack with no readable `device` is used anyway.**
   `mount_info` reads only the first line of `firmware.json`
   (`IFS= read -r _j`), extracts `device` with the first-match
   `thimsy_json_str`, and refuses only when the value is non-empty *and*
   differs: `[ -n "$pack_dev" ] && [ "$pack_dev" != "$DEVICE_ID" ]`.
   A pretty-printed (multi-line) `firmware.json`, a missing `device`
   key, an escaped-quote value cut short, or an unreadable
   `device.json` (`thimsy_device_id || :` leaves `DEVICE_ID` empty, so
   any non-empty pack device mismatches — but an empty one passes)
   all end with `firmware_class.path` pointed at the pack and the log
   line `firmware pack: unknown unknown`. The comment promises "a pack
   whose firmware.json names another device is not used"; a pack that
   names no device is indistinguishable from one that names this
   device. This runs before S03modules and the hash check is
   D62fwcheck's, later, so wrong-device firmware can be loaded into
   hardware on the strength of an absent field. `manifest_version` and
   `release` are parsed only for the log; neither gates anything.
   Stands at tip.

2. **Stamp files in the config folder are opened by name: FIFO hangs
   the boot, symlink truncates its target.** The config folder is
   root:nano 1770 — nano can create names in it. `nano_owner` does
   `[ -r "$_stamp" ] && read -r _v < "$_stamp"` on `.owner` with no
   regular-file/link check: a FIFO planted there blocks rcS forever
   (probe-verified: `read < fifo` hangs; test_rcs even notes "a blocked
   open of a FIFO would time out" for a different name). The write side
   is `printf '%s\n' "$OWNER_VERSION" > "$_stamp"`, which follows a
   planted symlink and truncates its target as root — `persist.props`,
   `firmware-check`, or anything root can write. `first_boot_tree`'s
   `.tree-v3` is the same shape: `[ -e "$stamp" ]` accepts a symlink to
   an existing file as "tree made" (skipping the tree), and a dangling
   symlink falls through to `: > "$stamp"`, creating/truncating the
   target. `config_names`/`old_names` show the authors know this
   pattern (CU-REVIEW-48) — the two stamps are the names it missed,
   presumably because they predate it. Reachable whenever the image is
   upgraded (new stamp version) or `.owner` is deleted, with nano
   having had any earlier boot to plant the name. Stands at tip.

3. **`persist.props` hard link hands root's file to nano.**
   `persist_files` removes a link or non-regular file but accepts a
   regular file; `nano_owner` then `chown -Rh`s it to nano. A hard link
   planted as `persist.props` to a same-filesystem root file nano can
   name — `persist.lock` itself (root:nano 0660, same folder) is the
   obvious one — passes `[ -f ]`, and the chown gives the lock's inode
   to nano, recreating exactly the protected_regular failure
   `persist_files` exists to prevent (root's O_CREAT opens refused,
   every root persist write failing). `nano_logs`' comment spells out
   this exact mechanism for log files and defers to the session's
   descriptor + link-count check; `persist.props` has no such check.
   `protected_hardlinks=1` (run_dirs) stops nano creating the link
   *after* this boot sets it, but a link made on a PC, by an earlier
   image, or before the sysctl is set is accepted. Same shape:
   `config_names`' `firmware-check` passes `thimsy_own_file` (root,
   regular, no link) even as a hard link to `persist.lock`, and is
   then `chmod 0644`, loosening the lock; D62fwcheck's writes to it
   would truncate the lock inode. And `nano_owner`'s recursive
   `chown -Rh` over whole trees (emulated/0, .local, ports…) chowns
   any hard-linked root inode found inside them, and crosses
   mountpoints — a drive mounted under a tree during an owner-version
   boot gets recursively chowned (or the chown fails and retries every
   boot). Stands at tip.

### Medium

4. **Mount results are not checked; degraded boots proceed as if
   mounted.** `mount_base` ignores the exit status of the proc, sysfs,
   devtmpfs, /run and /tmp mounts and of its `mkdir -p`; `run_dirs`
   failure only warns. If the /run tmpfs mount fails, the thimsy tree
   is made on the rootfs (or nowhere, if read-only) and every later
   step — props, bootdisk save (already filed as silent in the
   D60firstboot review), charge screen, session sockets — fails
   downstream with no single clear cause. `is_mounted` is a substring
   test over a space-joined list parsed from `/proc/mounts` with plain
   `read`: mountpoints containing escaped characters (`\040` etc.)
   never match their literal name, a final line without newline is
   dropped, and `[ -d /sys/class ]` / `[ -e /dev/null ]` stand in for
   "mounted", so stale rootfs content suppresses the real mount.
   `mount_storage` returns success if *anything* is mounted at
   /storage, without checking it is the data partition — factory_reset
   would then erase that filesystem's top level. The tmpfs fallback
   mount is likewise unchecked: if it fails, `STORAGE_VOLATILE=1`
   while /storage is still the rootfs directory, and first_boot_tree
   writes the tree there. Stands at tip.

5. **Factory reset durability and retry shape (base; mostly fixed at
   tip).** At base: an erase that fails on one name returns with the
   flag kept, so every later boot re-erases everything — including
   settings made since — until the stuck name goes; an unreadable
   `/proc/mounts` reads as "no drive mounted" and the erase proceeds;
   a flag left while storage is volatile is kept and fires on a later
   boot the user no longer expects. Tip fixes all three (versioned
   order, drop-don't-keep, mounts-must-be-readable) and is not
   re-filed. What stands at tip: no `sync`/fsync anywhere in the
   reset — `rm -f "$flag"` is journal metadata, and a power cut can
   resurrect the flag after the user has set the device up again,
   erasing the new state on the next boot; the same applies in
   miniature to `.owner`/`.tree-v3` (resurrection only repeats
   idempotent work). Also `rm -rf` of the whole data partition is
   unbounded synchronous rcS work with no progress or deadline.

6. **`first_boot_tree` link/mode steps trust names outside `data/`.**
   The careful link checks cover only `$THIMSY_CONFIG/data`'s children.
   The rest of the mkdir list — `$THIMSY_CONFIG/ssh`,
   `home/root/.ssh`, `.config/*`, `emulated/0`, `self`, `ports` — is
   `mkdir -p` (follows links) followed by `chmod 0700` on `ssh`,
   `home/root`, `home/root/.ssh` (follows links): a symlink planted at
   `ssh` in the config folder (nano-writable, before an upgrade boot
   that makes a new tree) gets its target chmodded 0700 as root before
   `config_names` removes the name later in the same boot. The comment
   says these folders are in root's /storage and /storage/.config,
   but `$THIMSY_CONFIG` itself (`/storage/.config/thimsy`) and
   `.config` are never checked for being links, so one planted link
   redirects the whole config tree. `ln -sfn ../data "$d/user/0"` when
   `user/0` is an existing real directory creates `user/0/data`
   instead of replacing it (probe-verified), silently leaving
   /data/user/0 not pointing at /data/data; `media/0` and
   `self/primary` are the same shape, and none of the three `ln`
   results is checked. `android_folder` checks `emulated/0` for being
   a link but not `emulated`, and chowns only the leaf. Stands at tip
   (tip adds retroarch_config with better checks than its neighbours).

7. **`bind_home` identity is path-shaped.** It refuses links at
   `home`, `home/.ssh`, `authorized_keys`, but not at
   `$THIMSY_CONFIG` or `.config` above them, and `authorized_keys` as
   a hard link to a nano file (e.g. persist.props) is chowned root and
   chmodded 0600 in place. `is_mounted /root` accepts any existing
   mount there as the bound home. In `home` mode (D50ssh turning SSH
   on while Nano runs) the link checks and the `mkdir -p`/`chown`/
   `chmod` by name race a running nano that owns the parent folders'
   contents — the checks are test-then-use with no descriptor. The
   enable test is exact `= 1` on persist values, so any other truthy
   spelling the settings UI might write leaves /root unbound and SSH
   keyless with only a log line. Stands at tip.

8. **Re-running `start` is not safe, though nothing says so.**
   On a fresh boot /run is empty and the name-planting analysis holds.
   Run again while nano is up (a manual `S00base start`, a future
   caller), `run_dirs`' `mkdir -p …/update`/`…/osk` followed by
   chown/chmod by name follows a symlink nano planted in the
   group-writable /run/thimsy — pointing `update` at
   `/run/thimsy/ssh` hands nano the SSH shadow folder (chown nano,
   chmod 0700). `root_names`' `>> swap.lock` follows a planted link
   or blocks on a planted FIFO; `boot_reason`'s `printf >` truncates
   through a planted link in props. The `home` verb shows re-entry
   was considered for one function; the rest silently assume
   once-per-boot. Stands at tip.

### Low-medium

9. `mount_storage` runs `e2fsck -p` after any failed mount, including
   "already mounted elsewhere" or wrong-filesystem, ignores its exit
   status, and retries the mount once; a data partition whose mount
   fails for a transient reason gets an unattended repair pass.
   `DATA_PART` stays set on the volatile path, so later consumers
   reading the saved bootdisk see a data partition that is not
   mounted. Stands at tip.

10. `persist_files` repairs `persist.lock` every boot but an existing
    regular `persist.props` keeps whatever owner/mode it has; outside
    an owner-version boot nothing re-gives it to nano, so a root-owned
    0600 persist.props (left by a PC edit or an earlier bug) breaks
    Nano's settings writes indefinitely with no log line. Stands at
    tip.

11. `config_names`/`old_names` failures only warn, and `bind_home`
    runs regardless; if `ssh/` could not be remade as root's, the
    boot proceeds to bind a home whose `.ssh` may be the planted one
    config_names just failed to remove. Ordering (config_names before
    bind_home) is right; the failure composition is not checked.
    Stands at tip.

## Cleared

Boot-disk binding to the mounted root with PARTUUID ambiguity refused
(lib.sh), eMMC exclusion, info FAT mounted ro,nosuid,nodev,noexec,
props/ro self-bind against rename, protected_* sysctls set before
anything runs as nano, log folder split with descriptor hand-off,
persist.lock recreation, config_names/old_names root-name handling,
factory_reset keeping only thimsy/ and lost+found (base shape; tip
hardens it further), write_buffer set before data takes writes,
charger boot-reason recorded as a store-shaped key.

## Evidence / gaps

Static review of the base file in full, `init/lib.sh` (470 lines) for
the helpers it calls, the tip diff, and prior PR #160 reports for
dedupe. Two shell semantics probe-verified locally (FIFO read hangs;
`ln -sfn` into an existing directory). The script was not executed
under the test_rcs fake-root harness and no device boot was run;
BusyBox ash/BusyBox coreutils behaviour (chown -Rh traversal, rm -rf
on links) is as documented, not observed on the image. Whether nano
can in practice plant names in the config folder on a shipped image
before an upgrade boot is from the folder's stated 1770 root:nano
mode, not a device test.
