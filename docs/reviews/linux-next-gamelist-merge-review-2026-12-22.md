# Adversarial review: `linux/package/thimsy-portmaster/gamelist-merge.py` (376 lines)

Date: 2026-12-22 · Review #466 · Review only, no fixes
Reviewed at queue base `373eaef6`; blob `dced4256` identical at base,
at review-branch head `8fa1ac87d`, and at linux-next tip `37b9da6ac`,
so all findings stand at tip. Callers read: `start` (merge before and
after the PortMaster GUI, `$PM_PORTS=/roms/ports`), the package `.mk`
install list, `linux/tests/test_portmaster.py` merge tests, and Nano's
reader wiring (`PlatformSystem::gamelist`, `gamelistsInReadOrder`).

Deduped against PR #160: the `test_portmaster.py` review already
covered this file as a subject of tests — its coverage gaps (gone
entries, unpresented fields, matching/limit sampling, gamelist
symlink unpresented) and cleared list (doctype refusal incl. UTF-16,
outside/climbing/linked covers, planted tmp link, unreadable gamelist
left byte-identical, user tags kept) are cited, not re-raised as test
findings. Below is what the merge itself does wrong, probed by
running the extracted file (byte-identical blob) against scratch
ports folders on this VM; each numbered item was observed unless
marked "by construction".

## Verdict

Carefully written for the shapes its author imagined: doctype/entity
refusal is parser-based and encoding-proof, size caps, cover
confinement through links, atomic rename with fsync, user tags and
comments preserved. The failures are at the edges of its own
invariants — it can write a gamelist it then refuses to read, crash
with a traceback on a list inside its size cap, and attach one port's
metadata to another — plus the usual read-modify-replace races.

## Findings

### High

1. **A script name with a control character or non-UTF-8 bytes makes
   the merge write invalid XML, then brick itself.** Script names go
   into `<path>`/`<name>` unsanitised (lines 289–332). Probed:
   `Bad\x01Name.sh` → rc 0 and a gamelist containing a raw `\x01`;
   a `Bad\xff.sh` (surrogateescape) → `Bad&#56575;.sh`. The next run
   refuses its own output ("not well-formed (invalid token)" /
   "reference to invalid character number"), returns 1, and leaves
   it alone — forever, for every port, until the user hand-deletes
   the list. That breaks the file's own promise in both directions:
   it destroyed a readable list by writing an unreadable one, and
   one oddly-named copied-in port stops all later merges (new
   installs never listed). XML 1.0 cannot represent these names at
   all, so they need skipping/escaping policy, not silent writing.

2. **A deeply nested gamelist inside the size cap crashes with a
   traceback instead of being left alone.** The 8 MiB cap bounds
   bytes, not depth or node count. Probed: `<gameList>` with 20,000
   nested `<x>` (~140 KB) parses, then `ET.indent` (line 335) raises
   `RecursionError`, uncaught — traceback, rc 1, every start, as
   long as any change is pending. The documented contract is
   "a malformed gamelist is left alone" with a clean message; a
   hostile or corrupted card list instead kills the merge noisily
   (the GUI still runs; `start` logs "gamelist merge failed").
   Same shape, unprobed for memory: ~2M empty elements fit in
   8 MiB and the tree is built twice (expat check + ElementTree),
   on a handheld, before the GUI.

3. **Port-to-gameinfo matching can attach the wrong port's metadata,
   silently.** Three probed arms:
   - `by_path` keys on the basename of `<path>` alone (line 111),
     ignoring its directory, and takes precedence over the script's
     own folder (lines 119–121): a `zzz/gameinfo.xml` claiming
     `<path>/etc/A.sh</path>` overrode `a/gameinfo.xml` and renamed
     A.sh to the claimant's name. Any stale copied folder, or a
     second port whose gameinfo names the same script, wins by
     sorted order with no warning.
   - `squashed()` strips everything outside `[a-z0-9]` (line 84), so
     non-ASCII folder/script names all squash to `""` and collide:
     with folders `ゲーム` and `ポート`, script `ポート.sh` got
     `ゲーム`'s metadata. Accented names collide or miss similarly
     (`Café`→`caf`).
   - Squash collisions generally (`Stardew Valley` vs
     `Stardew-Valley`) resolve first-sorted-wins, silently — noted
     as a test gap in the earlier review; here it is the behaviour
     itself, with no diagnostic either way.

### Medium

4. **The gamelist's identity is not preserved: symlink, FIFO, mode
   bits, ownership.** `is_file()` follows links for reading, but
   `os.replace` replaces the link itself (lines 228, 356): probed, a
   symlinked `gamelist.xml` became a regular file and its target
   (the user's shared/real list) was orphaned with the old content.
   A FIFO at that path is likewise silently replaced by a regular
   file (probed) — anything that is not a regular file or directory
   is treated as "no gamelist" and renamed over. Mode preservation
   copies `S_IMODE` wholesale (line 342): probed, a `04777` gamelist
   produced a `04777` replacement, setuid bit included; if the merge
   ever runs privileged (privilege of the GUI argv path not
   established here) that is a planted setuid file, and even
   unprivileged it is wrong. Ownership, group, ACLs and xattrs are
   dropped on every rewrite, so a list shared between users/groups
   quietly changes who can edit it.

5. **Duplicate folding and field refresh lose user data they claim
   to keep.** Folding (lines 257–272) keeps only tags the first
   entry lacks: probed, duplicate entries with
   `<favorite>false</favorite>` then `<favorite>true</favorite>`
   kept `false`, dropped the second entry's comment and its `id`
   attribute, and kept only the non-duplicated `<playcount>`.
   Duplicate `<path>` elements inside one entry are never deduped
   (only `FIELDS` are, lines 313–321): probed, `<path>./A.sh</path>
   <path>./Evil.sh</path>` survived untouched for whichever reader
   takes the last one. And refreshing a field sets `el.text` without
   removing children (lines 328–332): probed,
   `<name>Old<b>STALE</b></name>` became `New<b>STALE</b>`, so a
   reader using itertext sees "NewSTALE" — stale markup rides along
   under fresh values, and because the text then equals the value,
   no later merge ever cleans it.

6. **No locking or change detection around read-modify-replace**
   (by construction). Two merges at once (two GUI starts, a manual
   run during `start`, ES-DE or the user editing the list between
   parse at line 230 and replace at line 356) silently lose the
   loser's updates — favourites, play counts, new entries — because
   the second rename overwrites the first with a tree parsed before
   it. A gamelist created in the window after the `is_file()` check
   is overwritten unread. The rename makes each write atomic; it
   does not make the merge atomic.

7. **Broken or semantically empty gameinfo is only reported when it
   happens to match by folder.** The index parse failure is swallowed
   (lines 106–108) and `by_path` cannot claim a script for a file
   that did not parse: probed, `othername/gameinfo.xml` naming
   `./A.sh` but truncated produced rc 0, no message, A.sh listed
   bare — the exact case the "reported and still listed" promise
   exists for, invisible because matching needed the broken file.
   Similarly silent: a gameinfo with no `<game>` (fields `{}`,
   rc 0), multiple `<game>` elements (only the first read, in both
   index and fields), and duplicate field elements (first wins,
   even if empty — an empty first `<desc>` clears a real second
   one). A user debugging "why is this port bare" gets no signal.

8. **Existing-entry matching is case- and spelling-sensitive where
   the rest of the file is not.** Folder matching squashes case and
   spacing; `entry_key` (lines 199–210) does not. Probed: existing
   `./celeste.sh` with `<favorite>true</favorite>` plus installed
   `Celeste.sh` produced two entries, favourite stranded on the
   dead spelling — the normal outcome of a case-only rename, or of
   a list written on a case-insensitive card. `.//Celeste.sh`,
   `.\Celeste.sh`, and `Celeste.sh/` likewise key as foreign
   entries and duplicate rather than fold.

### Medium-low

9. **Cover resolution has no fallback and mangles foreign
   spellings.** If `ports/<rel>` exists but is a link out of the
   ports folder, `image_value` returns None without trying the
   beside-the-gameinfo spelling (lines 149–154; probed: cover
   cleared although `a/cover.png` existed). A URL or Windows path
   (`https://…`, `.\celeste\cover.png`) is kept as a mangled
   relative path (`./https://…`) rather than cleared. And the
   `/roms/ports` + `/storage/ports` aliases are honoured whatever
   directory the merge is pointed at, so entries/covers spelled
   against them fold into an unrelated ports folder.

10. **Work is repeated and unbounded in count.** Every direct-child
    folder's gameinfo is parsed in the index, then matched ones are
    parsed again in `fields_from` — each parse being two passes
    (expat check + tree build). `ports.resolve()` is recomputed per
    entry and per cover. With many port folders on a slow card this
    is all before-GUI latency, twice per GUI session; there is no
    cap on folder count to match the per-file caps.

11. **Removed and renamed ports never leave the list** — documented
    intent ("kept, as the user's own"), but in tension with
    `start`'s stated reason for the after-GUI merge ("the GUI may
    have installed or removed ports"): an uninstall leaves a broken
    playlist entry pointing at a gone script, and a rename strands
    favourite/playcount on the old entry while the new one starts
    bare. Recorded as a design tension, not a code bug.

12. **Write-path leftovers.** A crash between `mkstemp` and rename
    leaves `.gamelist.xml.*.tmp` in the ports folder; nothing ever
    cleans these up, so repeated power cuts accumulate them.
    `chmod` happens after `fsync` and before rename, so the mode
    itself is not synced; directory-fsync failure is swallowed
    unconditionally (lines 357–363), including on filesystems where
    it is the difference between the old list and a zero-length one
    after a power cut — the atomicity comment overstates what is
    guaranteed. A broken gameinfo also makes the whole run rc 1
    even though the list was written, so `start` logs "gamelist
    merge failed" for a merge that succeeded.

## Cleared

- Doctype/entity refusal is parser-based (UTF-16 included), size
  caps are read-bounded, XInclude is never processed, field text is
  escaped by ElementTree — no XML injection from gameinfo fields.
- Cover confinement: `..` in any component, absolute outside,
  climbing relative, and symlink-out spellings all clear the field;
  relative paths stay card-portable.
- Atomic write: fresh `mkstemp` name (planted link not followed),
  fsync before rename, old list intact on write failure, unreadable
  or non-`gameList` gamelist left alone with rc 1.
- User edits, unknown tags, comments and PIs survive; empty owned
  fields clear (empty `<name>` resets to the stem); unmentioned
  fields are kept; no-change runs do not rewrite the file.
- Missing ports folder rc 0, file-in-its-place rc 1, too many
  arguments rc 2 with usage; hidden and non-`.sh` scripts excluded.

## Gaps

Probed on this VM with the extracted blob, not on device: BusyBox/
FAT-card behaviour (case-insensitivity, mode/ownership meaning,
fsync semantics), Nano's reader tolerance for the invalid-XML and
duplicate-entry outputs, real PortMaster gameinfo shapes (whether
`<path>` claims and non-ASCII names occur in the wild), and the
privilege `start` runs with. Concurrency loss is by construction,
not observed. Node-count memory at the 8 MiB cap was not measured.
