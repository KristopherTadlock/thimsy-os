# Adversarial review: `linux/board/common/rootfs-overlay/usr/share/thimsy/init/lib.sh`

Queue base `373eaef6` (470 lines). At linux-next tip `3f3bc53d` the file
differs only by two added tool names (`CHATTR`, `FSYNC`); every finding
below stands at tip. Review only — no fixes.

## Verdict

Shape right, and unusually carefully reasoned for a shell library: one
sourced file for rcS/rcK/rcD and every S*/D* script, builtins only on the
synchronous path (the one program-starting helper, `thimsy_persist`, is
split from its rcS twin and the split is enforced by `check_rcs.py`),
tool names resolved through one test seam, boot disk taken from the
mounted root's major:minor rather than a PARTUUID two cloned cards would
share, duplicate-PARTUUID and duplicate-partition-name cases refused or
warned instead of guessed, and the root-only config folder explained
where it is defined. Weaknesses are identity and dialect at the joins:
several parsers read one spelling of their file and silently return a
default, a stale value, or the wrong field for the others, and two
identity values (`BOOT_DISK` from the saved file, the family name) are
trusted as path components without the validation their consumers
elsewhere apply.

Probe-verified under dash against a fake root (`THIMSY_ROOT`): the
parser, `find_part`, `load_bootdisk` and family shapes below. Deduped
against the D60firstboot, S00base-adjacent, test_rcs and test_session_sys
reviews; the family-hook traversal shape was already noted in the
test_rcs review and is cited, not re-raised, in finding 6.

## Findings

### Medium-high: the key=value readers drop the last line and keep the CR

`thimsy_persist_rcs`, `thimsy_build_prop`, `thimsy_uevent` and
`thimsy_load_bootdisk` all read with `while IFS='=' read -r _k _v`, which
never processes a final line with no trailing newline (probe: a
`persist.props` ending `b=2` with no newline reads `b` as the default;
same for `build.props`). `thimsy_device_id` has the same shape (probe: a
one-line `device.json` whose `id` line has no trailing newline returns
failure). And a CRLF file keeps the `\r` in every value (probe:
`persist.thimsy.ssh.enabled=1\r` reads back `1\r`, which no caller's
`[ "$PERSIST_OUT" = 1 ]` matches — SSH, airplane mode, NTP and swap size
all read as their defaults). The writers in tree emit LF and a trailing
newline today, so this is a dialect the readers silently misread rather
than one they refuse: a `persist.props` or `build.props` produced by a
Windows-side tool, or truncated by a power cut mid-write, flips
features off with no log line. Duplicate keys are last-wins in all of
them, which is at least consistent, but a duplicate whose second copy
is the unterminated last line is first-wins by accident (probe:
`k=first\r\nk=second` reads `first\r`).

### Medium-high: `thimsy_device_id` takes the first `"id"`-shaped text, whatever it is

The scan matches any line containing `"id"` followed by a colon, then
takes the next quoted string on the line. Probe: `{"name":"x","id":123,
"other":"zzz"}` returns `other` as the device id — a numeric id (or a
nested object, or an earlier string value containing `"id":`) yields a
confident wrong answer, and S00base compares it against the firmware
pack's device. The comment relies on importers putting `id` on the
second line; nothing checks that the value found is at the top level, is
a string in the source, or is non-empty before `break` (an empty first
`id` stops the scan and fails even if a later one is set).
`thimsy_json_str`/`thimsy_json_num` have the same first-match identity
(probe: a nested `"device"` before the top-level one wins; duplicate
keys are first-wins, opposite the key=value readers), plus a strict
no-space dialect: `"device": "x"` (one space, as most JSON writers
emit) is not found at all, and values are returned with escapes raw
(`\n`, `\uXXXX` undecoded), so a release string containing an escape
compares unequal to itself spelled plainly. The firmware.json writer
in tree writes sorted, spaceless JSON, so the centre holds; the
readers cannot tell that dialect from a near miss.

### Medium-high: `thimsy_find_part` matches an empty name, and duplicates resolve lexically

Probe: `thimsy_find_part mmcblk0 ""` returns the first partition whose
uevent has no `PARTNAME` — an empty `THIMSY_INFO_NAME` (a tunable
`init.conf` can set) makes S00base mount an arbitrary unnamed partition
as the firmware-info FAT and point the kernel firmware path into it,
instead of finding nothing. The function also never checks
`UE_DEVTYPE=partition` or `UE_PARTN`, so any sub-directory uevent under
the disk with a matching `PARTNAME` qualifies. When two partitions
share the name it warns and keeps the first in glob order, which is
lexical, not partition order (probe: `mmcblk0p10` beats `mmcblk0p2` for
`data`) — the warning says "using $FOUND_PART" but the choice is the
one a reader would least expect, and for `data` that is the partition
mounted at `/storage` and fscked on failure.

### Medium-high: saved boot-disk identity is unvalidated on load, and save failure is silent

`thimsy_load_bootdisk` accepts any non-empty `BOOT_DISK` (probe:
`BOOT_DISK=../../etc` loads successfully) and any `ROOT_PART`/`DATA_PART`/
`BOOT_EMMC` beside it; D60firstboot then runs `sfdisk` against
`$R/dev/$BOOT_DISK` and retypes/formats entries on it. The updater
reading the same file validates with `safeName`; the shell loader does
not. In the normal boot S00base writes the file (even on resolve
failure, with an empty disk) into a sticky root-owned folder before
Nano runs, so a planted file needs the save to have been skipped —
which is exactly the silent case: `thimsy_save_bootdisk` returns 0
doing nothing when `/run/thimsy` is absent, its write failure is
unchecked by S00base, and the truncate-in-place write leaves a
concurrent reader (the session, D60 on a rerun) a partial or empty
file whose load then falls back to re-resolving — or, if a stale file
from an earlier S00 run in the same boot survives a failed rewrite,
to the previous disk. The saved identity is also name-only: nothing
rechecks that the named disk is still the mounted root's disk when
D60 acts on it later in the boot.

### Medium: boot-disk resolution accepts any block device the root sits on

The mountinfo arm takes the first `/sys/class/block/*/dev` whose
major:minor matches the `/` mount, whatever it is: root on
device-mapper, md, or a loop device resolves `BOOT_DISK` to `dm-0` /
`md0` / `loop0`, `thimsy_find_part` then searches for `data` under a
device that has no such partition sub-directories, and the cmdline
fallback — documented as covering "not a block partition this can
see" — never runs because a name was found. `thimsy_partname` has the
matching edge: any disk ending in a digit gets a `p` (`dm-0` →
`dm-0p1`, a name the kernel never creates). The cmdline arm is one
dialect: `root=UUID=`/`LABEL=`/by-partuuid paths are unhandled,
`root=/dev/...` is trusted by existence under `sys/class/block`
without rejecting `..` components, and quoted `root="..."` is not
unquoted. Multiple `/` entries in mountinfo resolve last-wins, which
is the overmount on top, but the mount root field is ignored, so a
root bind-mounted from a subdirectory and a root that is the whole
partition are indistinguishable in `BOOT_HOW`.

### Medium: family and hook identity are path components taken on trust

`thimsy_family` returns the contents of `/run/thimsy/family` or the
`ro.thimsy.family` property verbatim (probe: `../../etc` is accepted),
and `thimsy_family_hook` sources `$R/usr/share/thimsy/family/$FAMILY/hook`
as root — already noted in the test_rcs review; cited here because the
library is where a name check belongs. Beyond that: a family with no
hook file, or no family at all, is silent success (`return 0`), so a
misspelled family in device.json disables the boot/deferred/
sound-defaults hooks with no log line; the fallback counts
`family/*/` directories including symlinks to elsewhere; the hook is
sourced into the caller's shell, so it can change directory, variables
and functions for the rest of the script (only "must not call exit" is
documented), `THIMSY_HOOK` is left set afterwards, and a hook's
non-zero return propagates to callers that ignore it (S03modules,
D05family, D20sound), so a failing hook and a missing hook are the
same outcome.

### Medium: `init.conf` is sourced with no validation of what it sets

The tunables are plain assignments and the conf file is root-owned in
the image, so this is not a privilege boundary — but nothing checks
the values the library then hands on: `THIMSY_SOUND_WAIT_S=abc` reaches
D20sound's `[ "$i" -lt ... ]` as a test error and a zero-length wait,
an empty `THIMSY_INFO_NAME` reaches finding 3, `THIMSY_DATA_MOUNT_OPTS`
can drop `nosuid,nodev` from the `/storage` mount, and the conf can
also reassign `R`, the tool variables, or library functions, since it
is sourced after they are set and before `THIMSY_CONFIG` is derived
(probe: `R=/nonexistent` and `MOUNT=evil` in the conf both take
effect). `check_rcs.py` syntax-checks the conf but does not restrict
it to the documented tunables, so a board overlay's typo is a boot
behaviour change with no diagnostic. The defaults are also duplicated
between this file and the shipped conf, so the two can drift with the
conf silently winning.

### Medium: logging and marks fail silently, and messages are not one line

`thimsy_log` and `thimsy_mark` do nothing and return success when
their directory is absent, and neither checks the write: a full tmpfs
or a removed `boot/` folder loses breadcrumbs the session waits on,
with the same return as a written mark. Message text is interpolated
verbatim, so a value containing a newline (a GPT partition name in
`thimsy_find_part`'s warning, a device id) writes extra lines into
`boot.log` and extra `thimsy:` lines into kmsg. `thimsy_mark`'s name
is a path component taken on trust from callers. `thimsy_uptime`
trusts the first field of `/proc/uptime` unvalidated; a malformed
value propagates into every log line and mark.

### Medium-low: caller-state and dialect edges

- `thimsy_resolve_boot_disk` runs `set -f` … `set +f`, clobbering a
  caller's noglob state; every helper writes shared globals (`_k`,
  `_v`, `_p`, `_d`, `JSON_OUT`, …) and assumes the caller's `IFS` is
  default — a caller with a modified `IFS` breaks the readers.
- `thimsy_ro` cannot distinguish an empty value from a missing key
  (both yield the default) and reads only the first line; a value
  with a trailing CR is returned with it.
- `thimsy_persist` holds the whole file (up to 1 MiB) in a variable
  and a heredoc; values are returned with escapes raw, as documented,
  but an empty `key=` overrides the default with empty while a missing
  key yields the default — callers comparing against `1`/`0` see the
  same answer for both, callers using the value as a string do not.
- `thimsy_own_file`/`thimsy_own_dir` do not check link count or mode:
  a hard link to another root-owned file passes (callers in D15swap/
  D20sound/D30net document working around exactly this), and a
  bind-mounted root-owned directory passes `own_dir` before a caller's
  `chmod`.
- `thimsy_lower_hex` lowers only `A`–`F`; correct for GUIDs and IPv6,
  but the name invites general use (a MAC or hostname with `G`–`Z`
  passes through unchanged).

## Cleared

- `thimsy_tool`'s `eval` does not re-scan the tool-directory value:
  a `THIMSY_TOOLDIR` containing quotes or `$(...)` is assigned
  literally (probe-verified), and a path with spaces works because
  callers quote `"$MOUNT"` and friends.
- Duplicate `root=PARTUUID=` across two cloned cards is refused with a
  warning rather than guessed; the mounted-root major:minor wins over
  cmdline identity.
- `thimsy_persist`'s readfile seam (no link following, no FIFO wait,
  1 MiB cap) and the rcS/builtin split are as documented.
- The log/boot folders are root-owned 0755 by S00base, so the
  append/truncate by name in `thimsy_log`/`thimsy_mark` is not
  reachable by a planted link in the normal boot.

## Gaps

Static review plus dash probes against a fake root; not run under
BusyBox ash on a device, so ash-specific `read`/glob behaviour and
the mountinfo/dm/loop shapes are from the documented contracts and
call sites, not observed. Whether any shipped `persist.props`,
`build.props`, `device.json` or `firmware.json` writer can emit the
CRLF, unterminated-last-line, spaced-JSON or numeric-id shapes is
assessed from the writers in tree, not a corpus. Tip assessed by
diff (two added tool names only).
