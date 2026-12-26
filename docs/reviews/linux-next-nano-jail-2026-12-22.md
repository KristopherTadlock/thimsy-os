# Adversarial review: `tests/e2e/nano_jail.py`

Date: 2026-12-24. Queue base: `373eaef6` (457 lines). Current
`origin/linux-next` tip when checked: `e3bf46149`; the file is byte-identical
there (blob `7e39a1fda`), so every finding stands at tip. Review only; no
fixes.

Evidence: read the file, its callers (`nano_scenario.py`,
`test_nano_headless.py`), the property-store implementation it mirrors
(`libthimsy/src/config.cpp`), and the design text in
`docs/linux/IMPLEMENTATION.md`. Probe-verified the layout, property, FIFO and
command-generation shapes below against an extracted copy under
`~/workspace/projects/nano-jail-review-extract/`. No real namespace run was
completed in this VM.

Dedupe: the `nano_scenario.py` review already filed lexical jail-path escapes
(`..` in scenario files, prop keys, device nodes and `expect_file`, through
`resolve`/`write_props`/`fifo`), and the `test_nano_headless.py` review
already filed `Jail.available()` being a weaker probe than the jail it gates
(no pid namespace, `--mount-proc`, chroot or overlay in the probe). Those are
cited, not re-raised. The new material is what the jail does not isolate, the
identity of an existing root, read-only verification below the top mount, host
shape assumptions, and the property dialect.

## Verdict

The centre is right: no real-root fallback, a fresh user/mount/pid namespace,
the image's link layout reproduced so Nano's path literals work unedited,
read-only binds with the top mount verified read-only afterwards, an exact
environment via `env -i`, shell-quoted argv/env values/root, and FIFO input
held open read-write so reads never see end-of-file. The weaknesses are at
the joins: the "jail" shares the host's network and IPC, an existing root is
trusted by name rather than identity, read-only is verified only at the top
of each bind tree, the host layout is assumed rather than discovered, and the
property writer can create states libthimsy itself would refuse. No critical;
several medium-high.

## Medium-high

### 1. Only user/mount/pid namespaces: host network, IPC and identity are shared

`Jail.UNSHARE` (362-363) is `--user --map-root-user --mount --pid --fork
--kill-child --mount-proc`. There is no `--net`, `--ipc`, `--uts` or
`--cgroup`, and no resource limits. The jailed process therefore shares the
host's network namespace (loopback services and the internet), abstract Unix
sockets, System V IPC, hostname, and cgroup. The scenario runner's HTTP
fixture deliberately depends on this (`nano_scenario.py` `start_http`: "the
jail shares the host's network"), but that makes host reachability the
default for every scenario rather than an opt-in for the ones that serve a
fixture: Nano code under test can reach whatever else listens on the
developer's loopback, and a scenario can pass or fail because of host
services. The host `/etc` bind (245) compounds the identity leak: the jail
sees the host's `resolv.conf`, `hosts`, `passwd`, CA store and
`localtime` (whose symlink target is bound only if it lands in
`/usr/share/zoneinfo`), not the image's. Nothing in the module's contract
names this sharing; the docstring describes a jail.

### 2. An existing root is trusted by name: symlinked dirs are followed out, stale shapes break or linger

`JailLayout` documents the root as "must be empty or a previous layout"
(90), but `build()` (143-170) never checks which it is. Every directory is
`os.makedirs(..., exist_ok=True)`, which follows symlinks: probe — a root
whose `storage` is a symlink to a folder outside the root built
successfully and created `emulated/0/Android`, `.config`, the drive tree
and `self` in the outside folder. The same applies to any pre-existing
symlink at a `ROOT_DIRS`/`DATA_DIRS` component, and to the device-node
placeholders (163-166), which are left as-is if anything lexists there: a
symlink at `/dev/null` is then the mount target the setup script binds over.
A previous jailed run can plant such links in its writable trees, so
rebuilding or reusing a root is not confined to the root.

Stale identity in the other direction: rebuilding a layout whose host shape
changed fails or keeps the old shape. Probe — build with host `bin` a
symlink to `usr/bin`, then rebuild the same root with host `bin` a real
directory: `FileExistsError` from `_link` trying to symlink over the
existing path (the reverse order leaves the old symlink in place and
`makedirs` creates through it into the root's `usr/bin`). Changing
`devices` or `drive` between builds likewise leaves the old FIFOs and the
old drive tree/link behind; nothing reconciles the root with the layout it
claims to be.

### 3. Read-only is verified only at the top of each bind tree; submounts may stay writable

`RO_TREE` (296-314) remounts a bind and every mount below it, but a mount
below the top that refuses is "reported and left as it is" (warning on
stderr), and the final verification checks only that the top mountpoint is
`ro`. Recursive binds (`--rbind`, 283) deliberately pull in submounts
(WSL's `/usr/lib/wsl/*` is the cited case), so a writable host submount
inside `/usr/lib` or `/etc` remains writable from inside the jail, with the
only evidence a warning line in a log the scenario may not surface. Device
binds have the same shape one level down: a refused remount is swallowed
with `|| true` (277).

The mountpoint matching is also spelling-deep. `ro_tree` compares awk field
5 of `/proc/self/mountinfo` against the literal target path, but mountinfo
escapes spaces, tabs, newlines and backslashes in mountpoints as octal.
The jail root itself is rejected if it contains whitespace or backslashes
(109-111), but a submount below a bind whose host path contains a space is
never matched, never remounted, and never warned about — it simply is not
in the list. Conversely the root is `abspath`, not `realpath` (108): if any
component of the root path is a symlink, mountinfo records the canonical
mountpoint, the exact match fails, and setup dies with "is not read-only"
for a bind that may in fact be read-only. Identity is the path string the
caller spelled, not the mount.

### 4. Host shape is assumed: symlinked `/usr` folders vanish, `/usr/bin/env` is hard-coded

`mount_plan()` (231-234) binds a `USR_BINDS` folder only if it is a
directory and not a symlink. Probe — a host whose `usr/bin` is a symlink to
`../bin` (with a real top-level `bin` bound) produces no `/usr/bin` bind at
all, yet `setup_script` unconditionally execs `/usr/bin/env` (and
`/usr/bin/setarch` when `aslr_off`, 290-292): the jail cannot start its
first command on such a host, and the failure is a chroot exec error, not a
layout diagnosis. The same assumption runs through the plan: `USR_BINDS`
(56) omits `libexec`, although the design text says `/usr/libexec` is bound,
so host helpers there are absent; the tmpfs at `/usr` hides `/usr/local`
entirely; only `share/zoneinfo` of `/usr/share` is bound. And the plan
never checks that `assets`, `fonts` or `binary_dir` exist (250-260): a
mistyped path becomes a mount failure inside the namespace rather than an
error at layout time. `host` itself is not made absolute (114), so a
relative host root makes every bind source relative to wherever the setup
script happens to run.

### 5. The property writer creates states libthimsy refuses; the reader accepts a wider dialect

`write_props` (196-216) validates nothing. Probe: it happily wrote
`persist.bad key=x` and a 200-byte persist value into `persist.props`, and
a NUL byte into a run-dir key file. libthimsy's `isValidKey` rejects the
key, `ConfigStore::set` refuses values over 91 bytes and values containing
NUL, and its `parsePersist` silently drops invalid or non-`persist.` lines
— so a scenario can boot Nano into a property state the real store can
never produce, and `layout.prop()` will read it back as if it were real.
`read_persist` (332-343) is the mirror image: probe — it returned
`sys.x`, `persist..bad` and a CRLF value with its `\r` retained, all of
which libthimsy would drop or never write; `write_props` then preserves
those foreign lines forever because it round-trips through `read_persist`.

The write itself is not the store's write: run-dir key files and
`persist.props` are truncated in place (no atomic rename, no lock, no
fsync), `persist.props` is chmodded 0600 only after the content is written
(215-216, so an existing looser mode covers the new content until the
chmod), and run-dir key modes are whatever the umask gives — libthimsy
distinguishes secret keys (0640) from ordinary ones (0660) via
`runKeyMode`; the jail writer does not, so a `sys.*token*` key's file mode
in the jail is an accident of the test process's umask. `prop()` (218-227)
also lets a non-UTF-8 value raise `UnicodeDecodeError` where a missing key
returns `""`.

## Medium

### 6. Overlay `lowerdir` is built by string concatenation

The image-file overlay source is `image_extra + ":" + assets` (256) and is
passed as one `-o ro,lowerdir=...` option (269). A colon or comma in the
root path (hence in `image_extra`, which is `root + "-image"`) or in the
assets path is parsed by the kernel as a layer separator or an option
separator: probe — root `r,oot` with assets `as:set,s` produced
`lowerdir=.../r,oot-image:.../as:set,s`, i.e. three bogus layers and a
truncated option. The root validation (109-111) rejects whitespace and
backslashes for mountinfo's sake but not the two characters the overlay
option grammar cares about, and `assets`/`fonts`/`binary_dir` are not
validated at all. Shell quoting is correct; the mount-option encoding is
not.

### 7. `Fifos` lifecycle: duplicate nodes leak, partial construction leaks, a regular control file is overwritten

`Fifos.__init__` (428-439) stores fds in a dict keyed by node name: probe —
`devices=["event0", "event0"]` opened the FIFO twice and kept only the
second fd, so `close()` leaks the first. If opening a later device or the
control FIFO raises, the already-open fds are never closed (no
try/except, no destructor, no context manager), so a failed `prepare`
leaks them for the life of the test process — and a leaked read-write fd
keeps the FIFO from ever signalling EOF to a later run. The control path
is created only `if not os.path.exists(control)`: probe — pointing it at
an existing regular file opened it read-write and `control("quit")`
overwrote its first bytes in place instead of refusing a non-FIFO (the
device nodes get exactly that check in `build`, 167-172; the control FIFO
does not). `write` (441-446) loops on partial writes but the fd is
`O_NONBLOCK`, so a full pipe raises `BlockingIOError` after a partial
event has been delivered, leaving the caller to guess how much of the
input event Nano saw; `control` (448-452) ignores `os.write`'s return, so
a partial line is silent.

### 8. Command generation: script name, environment keys and empty argv are unvalidated

`Jail.command` (385-392) writes the setup script to `work/<name>.sh`
without validating `name`: probe — `name="../escape"` wrote outside the
work folder. Two commands with the same name (the default is `"run"`)
overwrite each other's script, and because `command()` returns before
anything runs, a caller that builds two commands and spawns them later
runs the second script twice. The script persists in the work folder with
default permissions, environment values included. Environment keys are
interpolated as `key=value` for `env -i` (288) without validation: probe —
keys `""`, `"-u"` and `"A B"` produced `=x -u=PATH 'A B=1'` on the exec
line, so a malformed key silently becomes an `env` option or a command
name rather than an error. An empty `argv` produces `exec chroot "$R"
/usr/bin/env -i` with no command, which prints the environment and exits
0 — `Jail.run([])` reports success having run nothing.

### 9. `descendants` is an unlabelled snapshot

`descendants(pid)` (398-414) scans `/proc` once and returns bare pids with
no start-time identity. A process that forks during the scan is missed; a
pid can be reused between the scan and the caller's use of it
(`nano_scenario.abort_stuck` SIGABRTs `below[-1]`, which is merely the
last pid in breadth-first order, not identified as Nano's main process).
`descendants(0)` returns the children of pid 0's namespace roots rather
than refusing a nonsense pid. For a stuck-process diagnostic this is
mostly harmless, but the API presents the list as "the processes below
pid" with no snapshot caveat.

### 10. No resource bounds on the jailed process or its output

Nothing limits CPU, memory, process count or disk use inside the jail
(no rlimits, no cgroup namespace, writable trees on the host filesystem),
and `Jail.run` (416-419) captures stdout/stderr unbounded into memory.
`spawn` has no timeout at all; the scenario runner's watchdog is the only
bound, and it depends on the event stream the stuck process may have
stopped producing. A runaway Nano can fill the work folder's filesystem
or fork without limit on a developer machine; the design's only mitigation
is disabling `mlockall` by property.

## Cleared

- No real-root fallback: without user namespaces the tests skip, as
  designed (the weakness of the availability probe itself is already
  filed against the test file).
- Shell quoting of the root, argv and env values is correct, including a
  root containing `$`; the environment inside is exactly the given one
  (`env -i`), and `aslr_off` is explicit.
- The top mount of every bind tree is verified read-only after remount,
  and setup fails rather than proceeding writable at the top.
- `/proc` is the pid namespace's own, proc is mounted
  `nosuid,nodev,noexec`, and the image link layout (data, sdcard,
  system/etc, fonts, bin, media) matches the documented B.5 shape.
- FIFO devices held open read-write give `EAGAIN`, not EOF, to Nano's
  non-blocking opens, as intended.
- For valid keys and values, the persist escaping (`\\`, `\n`, `\r`) and
  sorted `key=value` format match libthimsy's `escapeValue`/`formatPersist`
  exactly, and empty persist values delete, as in the store.

## Gaps

- No real namespace run was completed in this VM, so mount-propagation
  behaviour, overlay availability, submount remount refusals and the
  network/IPC reachability of finding 1 are assessed from the `unshare`
  invocation and documented namespace semantics, not observed from inside
  a jail. The HTTP fixture's dependence on shared loopback is from the
  caller's own comment.
- Probes ran against an extracted copy with synthetic roots/hosts; host
  shapes beyond the symlink cases (non-merged `/usr`, missing
  `env`/`setarch`, noexec work folders) are read from the plan and script
  text, not executed.
- Whether any current scenario relies on host `/etc` content or on
  reaching non-fixture loopback services was not audited scenario by
  scenario.
