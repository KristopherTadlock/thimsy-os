# Adversarial review: `nano/NanoBiosUtil.cpp`

Reviewed at queue base `373eaef6` (620 lines). At current linux-next
tip `14b93135de` the file differs +55/−9: `OWN_SYSTEM`
(`/data/system/drastic-nano`) is removed and `iniPlainGet/Set` are
added. Every finding below stands at tip; the new plain-ini pair is a
third settings-text dialect beside `iniMain*` and the prefs trio, not
a shared reader. Review only — no fixes. Evidence: full read of the
subject, `NanoBiosUtil.h`, its 21-test suite
(`nano/test/unit/NanoBiosUtil_test.cpp`), and callers in
`NanoBiosWorker.cpp`/`NanoSdMove.cpp`/`NanoAppFiles.cpp`; a probe
program compiled from the base extract under ASan/UBSan with stub
Android headers (probe-verified where marked). Deduped against the
`NanoBiosWorker.cpp` review (copy source TOCTOU/unbounded size,
`Packages::installed` fail-open, `setPlainRoots` global never cleared,
`applyOwnerFd` failures swallowed), the `NanoAppFiles.cpp` review
(duplicate prefs keys first-vs-last and `<map`-substring destruction in
the `sdPrefs*` family — the bool trio here shares both shapes, noted
once below), and the `NanoSdMove.cpp` review (dir-fsync durability).

## Architecture verdict

The confinement core is genuinely careful and is the right shape for
root writing into app folders: `openDir` walks component by component
with `O_NOFOLLOW`, `ownerFor` refuses other apps' `Android/data`,
all of `Android/obb`, and everywhere unlisted, writes go through a
temp file + fsync + `RENAME_NOREPLACE`, `appFileCreate`'s final step
itself refuses a name the app took meanwhile, and `admit` compares
without an overflowing sum. This is shared `[core]` code
(`sources.txt:134`) that also runs on Linux, and the Android places
(`/data/media/0`, `/data/data`, `AID_EXT_DATA_RW`,
`/system/bin/restorecon` hard-coded at `:558`/`:607`, the
`android::nanobios` namespace) sit inside it rather than behind the
`Layout`/`root`/`setPlainRoots` seams that exist for exactly that —
the seams cover *where* files go, not *whose* rules apply once there.

The weaknesses are at the text and identity edges around that core:
the settings-text parsers are substring searches whose failure mode is
silently editing or deleting the wrong entry, `packages.list` parsing
turns malformed lines into root or no-op ownership, and several
"made it, owned it" paths report success for a folder/file the app
still cannot use, with no repair on retry.

## Medium-high

1. **`prefsSetBool`/`prefsRemoveBool` delete every entry between a
   non-self-closing `<boolean>` and the next `/>`**
   (`:411-440`). The tag search finds `<boolean name="a"` and then
   the next `/>` anywhere after it. A valid-XML
   `<boolean name="a" value="false"></boolean>` (hand-edited,
   restored, or written by another tool — Android's own writer
   self-closes, which is the only shape the test presents) makes
   set/remove replace/erase the span up to some later entry's `/>`.
   Probe-verified: setting `a` in a map holding `a`, a
   `<string name="keep">`, and boolean `b` returned true and left
   only `a` — `keep` and `b` deleted, success reported, result
   written back as root by the Vita3K setup-flag path
   (`NanoBiosWorker.cpp:1266`). `prefsGetBool` has the mirror flaw:
   no `/>` after the tag means it searches the rest of the file for
   `value="true"`, so a later entry answers for this one.
   Attribute order/quoting variants (`value=` before `name=`,
   single quotes, extra spaces) are likewise not found and get a
   duplicate inserted instead. Fix shape: one real prefs-text reader
   (the `NanoAppFiles` review's recommendation) shared by the
   `sdPrefs*` and bool families, parsing entries rather than
   substrings.

## Medium

2. **`iniMainSet` never replaces; `iniMainGet` then reads the stale
   value** (`:452-481`). Set only *inserts* — at the end of the
   `[scummvm]` section, at EOF, or as a new prepended section — even
   when the key is already set there. Probe-verified:
   `iniMainSet("[scummvm]\nextrapath=/old\n[other]\n…", "extrapath",
   "/new")` yields both lines, and `iniMainGet` on the result
   returns `/old` (first match), while ScummVM's loader overwrites
   in order and reads `/new`. So Nano and the emulator permanently
   disagree about the value Nano just wrote, every repeated install
   appends another duplicate line, and the worker's
   `appFileWrite(ini, iniMainSet(...))` success path
   (`NanoBiosWorker.cpp:1213`) cannot detect it. The suite's
   `IniMain` test only ever sets a key that is absent. Fix: set
   rewrites the existing line in the section (and collapses
   duplicates), get returns the last, matching the app.

3. **`Packages::load` turns malformed lines into root/no-op
   ownership and trusts partial reads** (`:158-181`). The uid is
   `(uid_t)strtoul(...)` with no validation: probe-verified,
   `com.bad abc` loads as uid **0**, `com.neg -1` and an overflowing
   number load as `4294967295` (−1 to `fchown`, i.e. owner silently
   unchanged). A corrupt/truncated `packages.list` line therefore
   chowns an app's BIOS folder to root or leaves it root-owned,
   while `applyOwnerFd` reports success (failure-swallowing already
   filed). `readable = true` is set even when the read loop broke
   on error or at the 16 MiB cap, so a partial map is trusted as
   complete (`installed()` then answers false for every package
   past the break); a reload that fails to open leaves the previous
   map and `readable` in place, so stale uids survive. Duplicate
   package lines are last-wins with no note. `packages.list` is a
   system file, which bounds the blast radius, but this parser is
   the identity source for every `OWN_APPEXT` chown.

4. **`writeNewWith`'s temp name is deterministic and shared**
   (`:284-317`). `.nanobios-<name>.tmp` is unlinked, then created
   `O_EXCL`. `appFileWriteAs` already learned this lesson
   (pid-tid temp, review51 comment at `:569-571`); the BIOS copy
   path did not. Two concurrent writers of one destination (BIOS
   worker vs. `NanoMaliSx2Upgrade`'s `copyNew`, or a retried
   install overlapping the first) unlink each other's temp: one
   writes to an unlinked inode and fails at rename, or fails
   `O_EXCL` outright. In a shared-storage folder another app can
   pre-plant `.nanobios-<name>.tmp` as a *directory*, which
   `unlinkat` cannot remove, permanently blocking that BIOS file's
   install with `EEXIST`. A destination name near `NAME_MAX` also
   becomes uninstallable once the 13-byte temp prefix/suffix is
   added, though the name itself is legal. Fix: pid-tid (or
   `O_TMPFILE`-style) temp naming as in `appFileWriteAs`, with the
   name-length check against the temp, not just the destination.

5. **A folder `openDir` made but failed to own is never repaired**
   (`:238-262`). When `mkdirat` succeeds but `applyOwnerFd` fails
   (e.g. `OWN_APPDATA`'s stat of the app folder races an uninstall),
   the error returns but the folder stays: root-owned, mode `0700`.
   Every later run finds it existing, walks through it, and writes
   files inside whose own ownership is applied — the app still
   cannot traverse its own BIOS folder, and nothing ever re-applies
   the folder's owner/mode/label. The `EEXIST` race arm has the
   same shape by design ("made meanwhile by someone else: used, not
   owned"): in shared storage, a folder pre-created by another app
   with attacker-chosen mode/ownership is adopted as the install
   destination; the no-replace rename protects existing names, but
   the folder's owner can unlink or replace the installed file
   afterwards. Fix shape: on failure after mkdir, remove the
   just-made folder (or record and repair on next sight); treat a
   pre-existing folder in a place `ownerFor` would have owned as
   needing owner/mode verification, not blind adoption.

6. **`appFileWriteAs` reports success for a folder/file the app may
   not be able to read** (`:543-611`). In the missing-folder arm,
   a failed `openat`/`fchown` of the new folder is only a warning —
   the write proceeds into a root-owned `0771` folder and returns
   true; the folder's `restorecon` result is not checked at all,
   and the file's `restorecon` failure at `:607` is likewise
   warn-and-return-true, though a wrong label is exactly "the app
   cannot read it" (the comment at `:585` makes that argument for
   chown, which *does* fail the write). A `mkdirat` `EEXIST` race
   (the app starting and making its own folder meanwhile) fails
   the whole write instead of adopting the folder. The `.bak`
   unlink after rename is unchecked: if it fails, SharedPreferences
   restores the backup over the new file on next load and the
   settings write silently reverts. Fix: folder chown/label and
   `.bak` removal are part of the write's success, same as file
   chown; `EEXIST` on mkdir re-opens and continues.

7. **`appFileRead` silently truncates a growing file;
   `appPrefsRead` has no fallback from a bad `.bak`**
   (`:496-521`). Size is taken from `fstat`, the buffer sized to
   it, and exactly that many bytes read: a file that grows between
   stat and read (the app writing prefs while Nano reads) returns
   `ok` with a torn prefix; only shrinking is detected. The
   64 MiB cap is `<`, so a file of exactly 64 MiB is refused
   despite the header's "up to 64 MB". `appPrefsRead` chooses
   `.bak` on `lstat` existence alone: a `.bak` that is a symlink,
   unreadable, or torn makes the read fail (or return the torn
   text) with no fall back to the main file, and the
   exists-then-read race can pick a `.bak` the app has since
   consumed. Mirroring SharedPreferences means the backup *is*
   authoritative when present — but then a failed backup read
   should be distinguishable from "no prefs", which callers
   currently cannot do.

## Medium-low

8. **`canonical` can return a path whose tail escapes its head**
   (`:73-82`). Only the deepest existing prefix is resolved; the
   nonexistent tail is appended verbatim, including `..` parts:
   `canonical("/data/media/0/ROMs/../../etc/passwd")` with `ROMs`
   absent returns that string unchanged in shape — textually under
   `/data/media/0`, resolving elsewhere. Callers that pair it with
   `safePath` (the worker) are safe, and `openDir` re-checks, but
   `sdCanon` consumers comparing identity/confinement by prefix
   (`NanoFileJob`, `NanoMenuFileExplorer`, `NanoSdMove`) get a
   "canonical" path that is neither. A dangling-symlink or
   symlink-loop head similarly returns unresolved (realpath fails,
   head kept), so confinement checks run on the link's own path.
   `roundUp` (`:120`) wraps on overflow (`roundUp(UINT64_MAX,
   4096)` is small) where `admit` beside it was written not to.
   `setPlainRoots` entries must be exactly `/…` with no trailing
   slash — `"/"` or `"/storage/"` match nothing, silently
   re-refusing Linux destinations. `OWN_SHARED` copies the parent
   folder's full `07777` mode onto a new directory, setuid/setgid
   bits included (`:211`). The SELinux label copy caps at 256
   bytes and silently skips longer contexts (`:191-197`).

## Cleared

`safePath` (absolute, no controls/NUL, no `.`/`..` parts — empty
parts and trailing slashes pass but `openDir` skips them);
`rawView`/`appView` boundary checks (`/sdcardx` not rewritten,
other-user `/storage/emulated/<n>` handled); `ownerFor` refusal
shapes (other app, obb, unlisted places, root-scoping); `admit`
overflow behaviour; `openDir`'s no-follow component walk and its
refusal to create the card mount, `/data/media/0`, or an app folder;
`writeNewWith` fsync-before-rename and no-replace semantics
including the check-then-rename fallback being confined to
filesystems without `renameat2`; `appFileCreate`'s
free-name-only final step and `.bak` presence check;
`moveIntoPlaceIfFree` hard-link fallback; `appFileRead`'s
no-follow walk, regular-file and FIFO handling; `isCardMoveFolder`
rejecting `emulated`/`self` in the `/storage` form;
`throughMoveLinks` leaving non-move links and missing paths for
the caller's checks.

## Gaps

Static review plus the named probe program; the in-tree
`NanoBiosUtil_test` suite was read, not run (no Android/gtest host
harness in this extract), and no device run — SELinux label
behaviour, `restorecon` outcomes, FUSE/shared-storage ownership
semantics, and exFAT `renameat2`/hard-link support are as documented
in code and comments, not observed. Whether concurrent same-dst
`copyNew` callers actually overlap in production scheduling was
read from call sites, not exercised.
