# Adversarial review: `linux/tools/bt_pack.py`

Date: 2026-12-22 · Review #484 · Review only, no fixes
Reviewed at queue base `373eaef6` (366 lines, blob `9494274`).
The file is unchanged at the current linux-next tip `0d1b6b608`
(same blob; its caller `40-bt-pack.sh` also unchanged
base-to-tip, while `test_packages.py` and `gpu_pack.py` moved).
Findings are the base file's and stand at tip. No existing
report or commit for this file on the review branch and no
Review #484 comment on PR #160 (absence-checked; review head
was `71bba5d55`, the Review #483 commit, worktree clean).

Evidence: full read of the file, `40-bt-pack.sh`, the
Bluetooth-pack parts of `post-image.d/10-erofs.sh`,
`bluetooth.fragment`, `defconfig.py`'s pack prefixes, the
`BtPack` cases in `linux/tests/test_packages.py`, and the
sibling `gpu_pack.py` at base. Verified on an exact-base
extract under `~/workspace/projects/`: `py_compile` clean and
a probe harness over fake tier roots confirmed the behaviours
quoted below (missing pack library, REQUIRED by docfile and
by dangling symlink, dangling-symlink/FIFO/text providers,
manifest and child escape through a directory symlink,
removal through an ancestor symlink, `--out` without
`--mkfs`, stale-pack version mixing, path spellings, modes,
huge `PT_DYNAMIC`, non-`lib` soname, shared ownership,
missing KEEP, unlisted boot script, `--none` leftovers). The
extract was cleaned up afterwards. The `BtPack` suite was
read but not run (it needs the full repo layout; the probe
covered this file directly), and `mkfs.erofs` is not
installed here, so image-level claims are from the command
line the code builds.

Deduped against PR #160: the test-packages review already
filed `elf_needed` returning `[]` for malformed/truncated
ELF, `users_of` skipping symlinked ELF users, a same-named
library anywhere satisfying a need, and missing `EXTRA`
files being silently absent. None is re-filed here; the
findings below are the pack builder's own closure, identity,
symlink, staleness and reproducibility handling. The
D35bluetooth review covered the runtime start/stop side.

## Verdict

The shape is right: one small standard-library tool, the
package list in one place, boot scripts dropped and the
activation helper kept for the documented reasons, the
earlier-pack fallback for rebuilds without per-package
directories, the new tree built beside the old one and
renamed over it, directories forced 0755 so unpacking the
pack cannot tighten a shared root directory, and removal
from the target only after the image is written, so a failed
`mkfs.erofs` leaves a recoverable target.

The weaknesses are that the guarantees are checked by name
rather than by content: nothing verifies the pack itself is
runnable (its programs' libraries, the required programs'
identity), the root-side check accepts any same-named file
as a library provider, a directory symlink in the file list
lets the tree builder write outside the pack tree, and the
earlier-pack fallback trusts whatever is in `--work` with no
provenance, so versions can mix silently. The pack core
(`copy_one`/`build_tree`/`make_image`/`remove_from_target`)
is also a near-verbatim copy of `gpu_pack.py`'s, and the two
have already diverged (`.new` tree and 0755 directories here,
in-place `rmtree` and no chmod there; different
directory-removal floors), so every fix below has to be made
twice until that core is shared.

## Medium

1. **The pack's own closure is never checked.** Rule 3
   (`users_of`, `:338-343`) checks only programs left in the
   root. Nothing checks that a packed program's `DT_NEEDED`
   entries are satisfied by pack plus root, and a listed
   file missing from both target and earlier pack is
   silently skipped (`:327-332`) unless its basename is in
   `REQUIRED`. Probed: `bluetoothd` needing
   `libdbus-1.so.3` with no libdbus anywhere builds green
   (exit 0) and packs a daemon that cannot start; the same
   holds for a missing codec library under `bluealsa` or a
   missing ALSA plugin. The build is the only place this can
   be caught — card assembly only checks the image is EROFS
   (`10-erofs.sh`), and the manifest is read by nothing.
   Run the same needed-vs-provided check over the packed
   ELFs against pack ∪ root, and refuse a listed file that
   is in neither place by name.

2. **REQUIRED is satisfied by any same-named file anywhere.**
   `names` is the set of basenames of all sources (`:333`),
   so probed: with the real `usr/bin/bluetoothctl` deleted,
   a `usr/share/doc/bluetoothctl` readme satisfies REQUIRED
   and the pack builds without the program Nano runs; a
   dangling symlink `usr/bin/bluealsa -> /nonexistent/...`
   likewise satisfies it and is packed as a dangling link.
   No check that a required program is at its expected path,
   is a regular file (or a symlink resolving inside
   pack ∪ root), or is executable — `copy2` preserves a
   0644 mode just as happily. Pin REQUIRED to paths (as
   `EXTRA` and `KEEP` already are) and require an executable
   regular file or a resolvable link.

3. **A directory symlink in the sources lets the tree
   builder write outside the pack tree.** `copy_one`
   recreates symlinks verbatim (`:120-121`) and later copies
   and the manifest write follow them. Probed: a listed
   `usr/share/thimsy` symlink to a directory outside `--work`
   makes `build_tree` write `bluetooth.json` into that
   outside directory (exit 0, pack without its manifest);
   a listed child under a listed directory symlink
   (`usr/share/dbus-1/system.conf` under a symlinked
   `usr/share/dbus-1`) is written through the link to
   wherever it points. The mirror image on the target side:
   probed, `remove_from_target` deletes through a symlinked
   ancestor, removing a file outside `--target`. A recipe
   installing a directory symlink (or an overlay doing so)
   is enough; no `..` in the file list is needed, and
   `read_file_list`'s `..` check does not see it. Refuse a
   source whose path has a symlinked ancestor in the tree
   being built (and in `--target` on removal), or refuse
   directory symlinks in the sources outright except the
   known `var/lib/bluetooth` leaf.

## Medium-low

4. **The earlier-pack fallback has no provenance, so
   versions mix and `--none` does not clear it.** A listed
   file absent from `--target` is taken from the old tree
   (`:328-332`) with no check that the tree came from this
   tier, config or package versions, and the manifest
   records no hashes to check against. Probed: after a first
   pack, installing a new `dbus-daemon` into the target
   while `libdbus-1.so.3` is absent there packs the new
   daemon with the old library, exit 0, no note of which
   files came from where. `--none` removes the old image but
   not the `--work` tree (it takes no `--work`), so
   re-enabling Bluetooth later resurrects that tree as the
   fallback. Record per-file origin (and ideally a hash) in
   the manifest, warn or refuse when target and tree files
   mix, and have `--none` clear the work tree too.

5. **Rule 3's provider side accepts non-libraries, and its
   library side misses non-`lib` sonames.** `remaining`
   collects every basename left in the root (`:188-197`)
   before any type check. Probed, each satisfies a root
   program's `libdbus-1.so.3` need and the build passes: a
   dangling symlink `usr/lib/other/libdbus-1.so.3 ->
   ../libdbus-1.so.3` (pointing at the very file being
   packed, so it dangles on a non-Bluetooth device), a FIFO
   of that name, and a text file of that name. Conversely
   `is_library` (`:180-182`) only recognises `lib*.so*`, so
   probed: a packed `usr/lib/bluetooth/plugins/foo.so` that
   a root program needs as `foo.so` is not in `libs` and
   rule 3 never checks it. Count as a provider only a
   regular file (or a symlink resolving to one left in the
   root) whose ELF identity matches, and take `libs` from
   every packed ELF's soname, not from a name pattern.

6. **The file list is the sole truth, with no cross-checks.**
   Probed, all exit 0: a file listed by both `dbus` and a
   package that stays in the root is moved into the pack
   anyway (`read_file_list` discards the other owner), so
   the root package loses its file on non-Bluetooth devices;
   the KEEP helper absent from list and target is not
   noticed (`kept` is just empty, manifest
   `left_in_root: []`), deferring the failure to makedevs;
   an unlisted `etc/init.d/S30dbus` in the target stays and
   rcS will run it on every device. `--none` is the same
   shape: probed, it leaves `dbus-daemon`, `S30dbus` and
   `20-bluealsa.conf` in the target if they are present,
   removing only `EXTRA` — correct only while a previous
   pack run already stripped the target. Cross-check shared
   ownership, require KEEP to be present when `dbus` is
   listed, sweep `etc/init.d/S??*` in the target rather than
   only in the list, and make `--none` refuse or clean a
   target that still holds pack programs.

7. **Reproducibility is asserted but not pinned.**
   `make_image` (`:252-260`) passes `-T<epoch>` only when an
   epoch is given, and the caller passes one only when
   `SOURCE_DATE_EPOCH` is set; it never passes `-U`, where
   card assembly pins `-U "$uuid"` for the root image it
   calls reproducible — if `mkfs.erofs`'s default UUID is
   random (not run here; see Gaps), two packs of the same
   tree differ. Inside the tree, `copy2` preserves target
   mtimes (only the epoch, when present, overrides them in
   the image) and the manifest's mode follows the build
   umask (probed 0600 under umask 077) while directories
   are forced 0755. `gpu_pack.py`'s identical `make_image`
   has the same hole, which is the shared-core point above.
   Pin a UUID (derived from the manifest), require or
   default the epoch, and chmod the manifest 0644.

## Low

8. **`elf_needed` can be made to raise instead of returning
   `[]`.** The dynamic segment is read whole
   (`dyn = f.read(dynamic[1])`, `:160`) with no bound;
   probed, a `PT_DYNAMIC` with `p_filesz = 2**40` raises
   `MemoryError`, which the `except (OSError, struct.error)`
   does not catch, so one crafted or corrupt ELF in the
   root kills the pack with a traceback instead of being
   treated as unreadable. Needed-string offsets are also
   not checked against `DT_STRSZ` (never read) and names
   are truncated at 256 bytes, so an out-of-range offset
   reads whatever else is in the file. Bound the segment
   read by the file size and validate offsets.

9. **CLI combinations are under-validated.** Probed:
   `--out DIR` without `--mkfs` exits 0, strips the target
   and writes no image anywhere — the caller always passes
   both, but the tool's own usage line presents `--out` as
   meaningful alone. `--epoch` is not checked numeric
   (passed through as `-T<epoch>` for mkfs to reject),
   `--keep`/`--work`/`--file-list` with `--none` are
   silently ignored, and nothing checks that `--work`,
   `--out` and `--target` do not overlap (a `--work` inside
   `--target` would be walked by `users_of` and partly
   removed). Refuse `--out` without `--mkfs` (and vice
   versa is already refused), validate the epoch, and
   refuse overlapping roots.

10. **Path spellings are not normalised.** `read_file_list`
    strips one leading `./` or all leading `/` and rejects
    `..` components (checked), but probed it returns
    `./usr/bin/x`, `usr//bin/y` and `usr/bin/x ` (trailing
    space) as distinct entries alongside `usr/bin/x`. The
    `./`-spelled duplicate copies to the same destination
    twice, is recorded in the manifest under both spellings,
    and `remove_from_target` treats them as two files;
    the trailing-space entry names a file that does not
    exist and is silently skipped (finding 1). Normalise
    with a posixpath norm and refuse empty, `.` or
    whitespace-padded components. (CRLF lists are fine:
    text-mode reading translates them — checked.)

11. **Copy fidelity and error shape.** `copy2` carries data,
    mode and times only: xattrs (including file
    capabilities), ACLs and hardlink identity are lost, so
    a packed program relying on a capability, or two listed
    hardlinks, silently change meaning in the pack (not
    probed: `setcap` would not apply here; see Gaps).
    Errors outside the file-list read and the mkfs call —
    a `tree.new` that is a symlink (probed: `OSError:
    Cannot call rmtree on a symbolic link`), a file/directory
    path conflict in the sources, a directory where
    `remove_from_target` expects a file — propagate as
    tracebacks, sometimes after partial removal, rather
    than the documented exit-1-with-message. The rerun path
    recovers via the tree fallback, so this is polish, but
    the partial-removal case should say so.

## Checked / cleared

- `..` components and absolute paths in the file list are
  refused or rooted (`:105-107`); a path cannot escape by
  spelling alone (finding 3 needs a symlink).
- Boot-script pattern matches only `etc/init.d/S[0-9][0-9]*`
  at the top level, so `deferred/D35bluetooth` and `rcS` are
  safe (pinned by test); kept/boot files are excluded from
  both the pack and the removal set.
- Removal happens after the image is written, and a failed
  mkfs leaves the target intact and the tree in place, so a
  rerun recovers; the `.new` tree is renamed over the old
  only once complete.
- Directory modes forced 0755 and `--all-root` are the
  documented decisions (W7-BT-9/W7-BT-11), including the
  launch helper becoming root:root 4750; not re-raised.
- `PACKAGES` matches `bluetooth.fragment`'s selections and
  the tests pin the agent/bluealsa/codec membership;
  `defconfig.py`'s prefix list is a deliberate subset
  (only the symbols a features fragment must not select).

## Refactors, in leverage order

1. Check the pack's own closure and pin REQUIRED to
   executable paths (findings 1-2); refuse listed files
   present in neither target nor tree.
2. Symlink-ancestor refusal in tree building and target
   removal (finding 3); provider/library identity in
   `users_of` (finding 5).
3. Manifest provenance (origin and hash per file), mixed-
   source warning, `--none` clearing the work tree
   (finding 4); file-list cross-checks (finding 6).
4. Extract the pack core shared with `gpu_pack.py`
   (`copy_one`, tree building, image making, removal) so
   findings 3, 7 and 11 are fixed once; pin UUID/epoch and
   manifest mode there (finding 7).
5. Bound `elf_needed` reads (finding 8); CLI validation
   (finding 9); path normalisation (finding 10).

## Gaps

The `BtPack` suite was read but not run (full repo layout
needed; this file was probed directly on the exact-base
extract instead). `mkfs.erofs` is not installed on this
machine, so finding 7's UUID point is from the command line
built here versus card assembly's `-U` pin, not from two
built images; whether the epoch alone makes the image
byte-identical was likewise not run. File-capability loss
(finding 11) is from `copy2`'s documented behaviour —
`setcap` would not apply in this environment, so it was not
probed. What Buildroot's real `packages-file-list.txt`
contains for these packages (directory symlinks, shared
ownership, the helper's exact path — the header itself
marks the permissions line a guess from Buildroot 2025.02)
was not checked against a real tier build, so findings 3
and 6 are stated as what the tool guarantees, not as
observed in a shipped pack.
