# Adversarial review: `nano/NanoProvisionFile.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (869 lines). Current linux-next tip
`b7f38abd7` grows the file by ~560 lines (padmerge56 `onceIfDefault`,
`ini_section`/`json_players`/`json_slots`, and a `validRule` fail-closed
check); PR #164 (`af0ddc04`) does not touch it. Where tip already fixes a
base finding it is marked **fixed at tip**; everything else stands at tip
and survives #164.

Deduped against the main adversarial review (provision-root second list,
Joey64 sharp-bilinear outside the launch provision root — cited there, not
re-raised) and the NanoHotkeys/Launcher call sites, which hold the lock
this file assumes. Rules come from profile JSON in system/root-owned
folders (`/system/etc/gammaos/hotkeys`, `/data/system/gammaos/hotkeys`,
the Linux equivalent), so rule-validation findings are profile-bug
robustness, not an attacker surface. The settings files themselves are
app/user-controlled, and that is where the weight sits.

Evidence: full read of the file and `NanoProvisionFile.h`, the callers in
`NanoHotkeys.cpp` and `nano/platform/linux/Launcher.cpp`,
`NanoProvisionFile_test.cpp` (358 lines, 15 tests), plus a host probe:
the base file compiled with the real `NanoJson`/`NanoOwnedFiles` and a
stub `utils/Log.h`, ASan+UBSan, driving `provisionFile`/`isAppDataRoot`
on synthetic files. Probe results are marked as such. No device run.

## Verdict

The file layer is genuinely careful where it aims: the folder is opened
component-by-component with `O_NOFOLLOW`, everything after is relative to
that pinned fd, the file must be a plain single-link file under a size
cap, replacement is temp-file + fsync + rename in the same folder, and
the "once" record is written before the setting so it can never be
forced twice. The weaknesses are around that core: identity of "the
file as read" is inode+size+mtime checked before an unconditional
rename, the line-based parsers model each format as one well-formed
shape (first key, first section, one line per XML entry), success is
reported when ownership/label/mode could not be applied, and several
"not applied" outcomes are recorded or returned as applied.

## Medium-high

### 1. Duplicate keys/sections: the effective value is never the one written (probe)

`applyLines` scans only the first matching section (`:355-364`) and, per
key, only the first occurrence in it (`:377-387`), then stops. Probe:
`[s]\nk = first\nk = second` with mode `set` becomes `k = new` /
`k = second`; a duplicated `[s]` section is likewise left holding
`k = second`. Most ini readers (and RetroArch's config reader) take the
last occurrence, so the provisioned value is the one that does *not*
take effect — while the run reports success, and in `once` mode the key
is recorded done and never retried. The same first-match shape is in
`applyXmlPrefs` (first line containing `name="k"`, `:554-569`; Android's
loader takes the last duplicate) and `applyMelonds` takes the *last*
`inputMapper` entry per input (`:675`) and the last `inputMapper` key
(`:656`), with no agreement about which copy the app reads. A section
header with a trailing comment (`[s] ; note`) is not recognised at all
(`:358-362` requires the trimmed line to end in `]`), so a second `[s]`
is appended at the end of the file and the keys land there.

### 2. XML prefs are parsed one line at a time; a multi-line string value corrupts the file (probe)

`applyXmlPrefs` treats each physical line as an entry. Probe: a
`<string name="k">line1\nline2</string>` value (an app storing JSON or
any multi-line text in a string pref) set by a rule becomes
`<string name="k">new</string>` followed by the orphan line
`line2</string>` — invalid XML, and Android's SharedPreferences loader
fails the whole file, so the app falls back to defaults and its next
save overwrites every other pref. The same line model means a
`name="k"` substring inside another entry's string value or a comment
is matched as the entry and that whole line replaced (`:558`), and the
insertion point is the first line containing `</map>` anywhere,
including inside a value (`:596-598`). `xmlEscape` (`:91-102`) also
leaves control characters and newlines in rule values untouched, so a
value containing `\n` is written literally into the attribute/string
and breaks the next run's parse of its own output.

### 3. "Changed meanwhile" is inode+size+mtime, checked before an unconditional rename

`writeLines` refuses only if inode, size, or mtime (sec+nsec) differ
from the read (`:185-191`), then `renameat` unconditionally replaces
whatever is there (`:195`). Three gaps: a same-size rewrite that
preserves or lands within the filesystem's mtime granularity (FAT/exFAT
on the card is 2-second granularity; several emulators rewrite configs
in place at exit, which is exactly when provisioning also runs) is
clobbered silently; anything the emulator writes between the
`fstatat` and the `renameat` is lost the same way; and the `fresh`
(template) path has the mirror race — a settings file the emulator
creates between the existence check (`:193`) and the rename is replaced
by the template, losing the file it just made. `st_dev`, `st_ctim`,
owner, mode and link count are not compared, so a delete-and-recreate
that reuses the inode is also invisible if size and mtime line up. The
rename is also never followed by an fsync of the folder, so a crash
can lose or revert a write the run reported as done (the temp file
itself is fsynced, `:166`, but its metadata changes at `:168-177` come
after that fsync).

### 4. Success is reported when the app may not be able to use the file

In `writeLines`, a failed `fchown` to the folder owner is logged and
the write proceeds (`:170-173`); `fchmod`'s result is discarded
(`:175`); a failed SELinux label copy is logged and the write proceeds
(`:177`); if the `fstat` at `:168` fails, owner and mode are skipped
silently. Nano runs as root, so the failure mode is a root-owned (or
wrongly labelled) settings file at mode 0660 that the emulator can
neither read nor write — provisioning returns true, and in `once` mode
the key is recorded done, so it is never repaired. The replacement
also drops everything about the old file except permission bits
(masked to 0666): ACLs and xattrs other than the folder's SELinux
label are lost, and ownership is forced to the *folder's* owner even
when the old file belonged to someone else in a shared folder.
`copyFolderLabel` (`:237-242`) additionally treats a label longer than
its 256-byte buffer (`getxattr` → `ERANGE`, `n <= 0`) as "no label"
and reports success.

### 5. A "once" key skipped for a `unique` conflict is recorded as done (probe; fixed at tip)

In `applyXmlPrefs`, `onceValue` inserts the key into `newly` (`:584`)
before the `valueTakenElsewhere` check (`:589-594`) `continue`s past
it, and `newly` is then recorded (`:604`). Probe: an xml `once` rule
whose value was bound to another key left the file untouched, recorded
`my_key` in the sidecar, and still did not apply on a second run after
the conflict was removed. **Fixed at tip**: `newly.erase(...)` on that
path. The neighbouring shapes remain at base and tip: `onceRestore`
ignores its own failure (`:291-294`), so a failed restore leaves the
record standing and the setting is never retried; and a crash between
recording and writing (the documented order) settles a key that was
never set. `stickRecord` failure is likewise log-only (`:255`): binds
written but unrecorded are never taken off again when the combo moves
to the sticks, because `stickOwned` then reads empty.

### 6. The app-folder guard is a string match; non-canonical spellings walk through it (probe)

`isAppDataRoot` (`:735-745`) compares the literal path. Probe:
`/data/user/0` is a root, but `/data//user/0`, `/data/user/./0` and
`/data/./user/0` are not — while `openTarget` happily opens all of
them (empty and `.` components are skipped, `:38`). So a rule whose
expanded path contains a double slash or a `.` component (a join of a
folder with a trailing slash is enough) makes `makeFolders`
(`:769-784`) create the app's own folder under `/data/user/0`, the one
thing the guard exists to prevent, with the parent folder's owner,
mode (`& 0777`, so a 0777 parent yields a world-writable folder, and
the setgid bit is stripped) and label. The same spelling sensitivity
keys the sidecar records (`path + "#once"` / `"#l3r3"`), so the same
file reached by two spellings gets two records and a "once" setting is
forced twice. `makeLastFolder`'s cleanup has the mirror problem: if
setting up the new folder fails it `unlinkat(AT_REMOVEDIR)`s it
(`:760`), but if the app has already put a file in it the removal
fails silently and the wrongly-owned folder stays for the next run to
provision into.

## Medium

- **Rule validation is fall-through at base** (probe): an unknown mode
  (`"sets"`) behaves as `add` (`wantValue`, `:130-145`); an object/array/
  null value becomes the empty string and is written (`valueText`,
  `:80-89` — probe wrote `o = `); `mode:"once"` on `flycast_mapping` or
  `melonds_mapper` is ignored and applies with no sidecar (probe);
  unknown format is only refused *after* `mkdir`/template side effects
  (`:826-843`). **Mostly fixed at tip** by `validRule` (unknown
  mode/format/key, non-scalar values, format/mode combinations, refused
  before any side effect). Still unvalidated at tip: xml `type` is
  interpolated raw into the tag (`:601-603` — probe wrote
  `<integer name="k" value="5" />`, which Android's loader rejects,
  taking the whole prefs file with it), and `section`/`assign`/
  `separator`/key names containing newlines or `=` inject extra lines
  into ini output. `iniSetRule` (`:849-859`) builds its template the
  same way from caller strings.
- **`requires` conflates "not yet" with "never"** (probe): a missing,
  unreadable, symlinked, hardlinked, oversized or malformed requirement
  file, a relative path, or an empty `line`+`contains` all make
  `requirementMet` false (`:786-796`), and `provisionFile` returns
  *true* — applied — with no log (`:815`). A profile typo therefore
  disables a rule forever and invisibly. When both are given, `line`
  silently wins over `contains`.
- **Embedded NULs are truncated on rewrite** (probe): lines are kept as
  `std::string` but written with `fprintf(o, "%s\n", …)` (`:165`), so
  any line of the existing file containing a NUL byte loses everything
  after it the first time any key in that file is provisioned. CRLF
  files are likewise rewritten whole-file as LF, and a final newline
  is always added — harmless for most parsers, but the file Nano
  returns is never byte-identical outside the keys it touched.
- **Flycast numbering preserves gaps the format forbids** (probe): the
  comment says binds are "numbered from 0 without gaps", but `next` is
  max+1 (`:531`), so `bind0`/`bind2` gains a `bind3` and the gap at
  `bind1` — where Flycast stops reading — remains, leaving the new
  bind dead. A bind with no `:` makes the keycode prefix empty
  (`:539`), which matches any existing bind (skipped) or, with none,
  writes a malformed `bind0 = <text>` line. Duplicate `[digital]`
  sections bind into the last one while `have` is read from it only
  (`:519-524`), so a keycode bound in the first is bound again.
- **JSON formats rewrite the whole file through the DOM**:
  `applyJsonKeys`/`applyMelonds` reserialize everything
  (`:640`, `:733`), so number formatting, duplicate keys and any
  parser-normalised spelling in unrelated fields change on every
  provisioning write; a `json_keys` key present with a non-string
  value counts as absent and is overwritten (`:631-635`); a melonDS
  `kc` that does not parse as a number binds keycode 0
  (`atoi`, `:666`), and an entry whose `assignment` is missing gets
  one even if its `altAssignment` is the user's bind (`:707-725`).
- **The lock is unbounded and the locked API is a trap**:
  `provisionFileLocked` blocks in `flock(LOCK_EX)` with no timeout
  (`:867`), so a hung holder stalls the launch path forever (the
  hotkey caller polls with a deadline; this entry point does not), and
  it cannot pass a `RuleState`, so `once`/`stickClicks`/`requires`
  rules sent through it silently no-op or return true. The lock file
  is opened by path (parent links followed, `O_NOFOLLOW` only on the
  last component) at mode 0600, so a lock file pre-created by another
  uid makes every run fail.
- **Temp-file name is fixed and predictable** (`<name>.nanohotkeys`,
  `:159`): correctness rests entirely on the caller holding the lock —
  `writeLines`/`provisionFile` themselves take none, and two unlocked
  runs unlink and rename each other's temp file. A directory or FIFO
  planted at that name in the app's folder blocks provisioning of
  that file permanently (unlink fails, `O_EXCL` fails, no log says
  why). `openTarget` reuse leaks the previous fd and keeps a stale
  `readSt` (`:26-45` never resets the `Target`), and a second
  `writeLines` on one `Target` without re-reading always fails the
  changed-check — safe, but neither is stated in the header.
- **Architecture**: the header claims "shared on every platform; no
  platform call", but the file is Linux/Android-shaped throughout —
  `security.selinux` xattrs via `/proc/self/fd`, `flock`, `O_PATH`,
  `/data/user/<n>` literals, `android::` namespace and `utils/Log.h`.
  That is the right shape for the two current platforms; it is the
  claim, and the non-`static` helpers exported with generic names
  (`bindCode`, `makeFolders`, `folderThere`, `stickOwned`, …), that
  will bite the next platform or a unity build. `Target` also cannot
  be moved, so callers hold arrays of them by index
  (`NanoHotkeys.cpp:160`).

## Cleared

- Folder traversal: component-by-component `openat(O_NOFOLLOW)` from
  `/`, `..` refused, everything after relative to the pinned fd — a
  folder swapped or renamed after opening cannot redirect the write,
  and a symlinked settings file is refused on read and never followed
  on write (rename replaces the link itself).
- Read side: plain-file, single-link and 16 MB caps checked on the
  opened fd and again while reading, so a growing file is bounded;
  `O_NONBLOCK` keeps a FIFO from hanging the read before the type
  check.
- "Once" ordering as designed: record before write, restore on write
  failure, no sidecar means nothing is set, a missing file never
  clears a record, and a settled rule does not even read its
  `requires` file. Stick-click ownership is recognised by exact value
  (and, for melonDS, absence of `deviceId`), so a user's rebind is
  never taken off.
- BOM preservation in ini files, RetroArch `"nul"` and Azahar int-0
  unbound spellings, `freeKey`/`unique` conflict checks themselves,
  and the template-only-when-folder-exists rule all do what their
  comments say. The 15 existing tests cover the set/once/link/lock
  happy paths they name.

## Refactors, in leverage order

1. One identity for "the file as read": compare dev+inode+size+mtime+
   ctime, re-check after rename is impossible — instead link the temp
   file into place with `linkat`+unlink for `fresh`, and accept (and
   document) the residual rename window, or write only while the
   emulator is known stopped. Fsync the folder after rename.
2. Parse duplicates the way the owning app does: last key/section/entry
   wins, or refuse a file with duplicates rather than writing the
   ineffective copy; same for the XML entry search (parse entries, not
   lines — a multi-line string value must round-trip or the file is
   left alone).
3. Make write success mean usable: `fchown`/`fchmod`/label failure
   fails the write (and restores the once record), and copy the old
   file's ACL/xattrs or state plainly that they are dropped.
4. Canonicalise the path once at `openTarget` (collapse `//` and `.`)
   and use the canonical spelling for the app-folder guard and both
   sidecar record keys.
5. Finish `validRule` at tip: xml `type` allow-list, and reject
   newline/`=`/`]` in section, key, assign and separator; log and
   return false for a malformed/unreadable `requires` instead of
   true-forever.
6. Write lines with `fwrite` of the stored bytes (NUL-safe), give the
   temp file a unique name, and state the lock/`Target`-reuse contract
   in the header.

## Gaps

No device run: SELinux label behaviour, sdcardfs/FUSE link counts and
mtime granularity, and Android's exact duplicate-entry and unknown-tag
handling are from the code and AOSP behaviour as documented, not
measured on hardware. Tip delta was read as a diff; the new
`onceIfDefault`/player/slot formats at tip were not reviewed here
(they postdate the queue base). `NanoProvisionFile_test.cpp` is a
separate queue entry and was read only for coverage context.
