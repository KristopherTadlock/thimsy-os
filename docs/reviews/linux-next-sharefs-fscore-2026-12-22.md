# Adversarial review: `linux/src/thimsy-sharefs/src/FsCore.cpp`

Queue base `373eaef6` (496 lines). At linux-next tip `3f3bc53d` this
file is byte-identical; only a `FsCore.h` ownership comment changed
(group `library`, `--gid`), so every finding stands at tip. Review
only; no fixes.

Evidence: full read of the file, `FsCore.h`, `Backend.h`,
`ShareTypes.h`, `AttrCache.h`, `FuseGlue.cpp`, the DAV/FTP backend
read/upload/rename/remove paths, `Curl.cpp`'s range/limit sink, and
the sharefs README. Deduped against the `sharefs_test.cpp` review
(fake cannot fail, program half unrun, concurrent writers and
removal-while-open unpresented, `create`/flag trust, cache cap,
DAV child-name slash) and the ShareMounts/share-mounts reviews —
cited where they interact, not re-raised as test gaps. The findings
below are the subject-side behaviours themselves.

Verdict: the shape is right — one single-threaded core behind the
Backend seam, attributes/listings cached a folder at a time, writes
spooled whole to an unlinked file and sent on flush, an exact-path
writer sent before open/rename, non-empty `rmdir` checked against
the server, read-only refused everywhere, unknown space never zero.
The weaknesses are identity and failure honesty at the joins:
handles are identified by path string, so unlink/rename-over
retarget or orphan open readers and writers; a download is bounded
by nothing the lookup already knew; and a failed or partial send
leaves the cache describing the file as it was before the server
was touched.

## Medium-high

1. **Rename-over does not retire the destination's handles; a dirty
   destination writer resurrects its content over the renamed
   file.** `rename` (`:430-474`) sends only a writer of `from`,
   checks `to` by lookup, renames on the server, then rewrites
   handle paths equal to (or under) `from`. Handles open on `to`
   are untouched. So: create/write `dst` (dirty spool, not yet
   flushed — the normal save pattern's other half), rename
   `src` over `dst`, then flush the `dst` writer: `send` uploads
   its spool to `dst`, silently replacing the just-renamed file
   with the pre-rename destination content. The same holds for an
   unsent created `dst` (lookup finds the cache entry `create`
   planted, backend rename replaces a server file that may not
   exist yet, writer still dirty at `to`). A destination *reader*
   likewise keeps `path == to` and thereafter reads the renamed
   source's bytes by path, where POSIX gives it the old, now
   unlinked inode. Identity is the path string, so replacement is
   indistinguishable from continuity.

2. **Unlink orphans open readers into reading the empty path.**
   `unlink` (`:405-407`) clears `path` on *every* handle for the
   file, readers included (the writer case is the documented
   "removed while open: nothing to send"). A reader with no valid
   buffer then calls `backend_.read("", off, …)` (`:266-285`):
   WebDAV GETs the share folder's URL (collection HTML or an
   error, depending on server), FTP RETRs the sign-in folder —
   either an errno where POSIX promises the open file's bytes, or
   wrong bytes. `hard_remove = 1` in the glue is chosen precisely
   so an unlinked open file is the client's to keep; the core
   keeps it only for writers (spool) and for readers whose
   read-ahead buffer happens to cover the offset. Rename of a
   folder similarly rewrites reader paths under it (correct for
   continuity), but rename-over (finding 1) and unlink break the
   open-file identity the mount advertises.

3. **`download` is bounded by nothing, although the caller just
   looked the size up.** `download` (`:195-208`) loops in 1 MiB
   chunks until a short chunk; `open` (`:224-225`) and `truncate`
   (`:312-319`) both have the `Entry` (with `size`) in hand and
   pass only the path. A file growing on the server during the
   download, a server that ignores the range and returns a full
   chunk at every offset (FTP `REST` refused/ignored is the
   realistic shape; the DAV side is protected by Curl's skip, the
   FTP side has no equivalent check), or simply a file larger
   than the spool partition all fill the data partition until
   `ENOSPC`, and the open/truncate then fails having consumed
   the space other shares and Nano need. The whole-file spool is
   the documented design; the missing bound is not — the known
   size (plus slack for growth) is right there. Relatedly,
   `truncate` to any non-zero size downloads the entire file
   first (`:319`), so truncating a 20 GiB file to 1 byte costs a
   20 GiB download and spool before the `ftruncate`.

4. **A failed or partial send leaves the cache describing the
   pre-send file.** `send` (`:337-350`) and the `truncate` upload
   path (`:321-324`) call `noteWritten` only on success and forget
   nothing on failure. A PUT/STOR that truncates the server file
   and then fails (connection drop, quota mid-transfer) leaves
   the server holding a partial file while `getattr`/`readdir`
   keep serving the old size and mtime from cache for the TTL,
   and open readers keep their read-ahead buffers (finding 7).
   The dirty flag correctly survives for a retry, but if the
   process is restarted, the handle released (release erases the
   handle and closes the spool even when `send` fails, `:359-369`
   — the data is then unrecoverable and the error is one FUSE
   release's return, which the kernel discards), or the user
   simply looks, the mount's account and the server's contents
   disagree with no marker. The FTP rename fallback has the same
   shape one level down (destination deleted, rename fails;
   `FsCore` forgets neither cache entry and clears no destination
   handle), cited here only for the cache consequence.

5. **An unsent writer is invisible to `lookup` once its cache
   entry expires, so other operations collide with it.**
   `lookup` (`:100-129`) consults cache then server listing,
   never `handles_`. `create` plants a cache entry, but after
   the 10 s TTL (or a cache trim) the not-yet-flushed file
   vanishes from lookup while `getattr` (writer check first) and
   `readdir` (writer appended) still show it. Consequences:
   `mkdir` over the unsent file succeeds on the server
   (`:371-386`), after which the writer's flush PUTs onto a
   folder and fails, and `getattr` keeps showing the spool file
   shadowing the folder; a second `create` of the same path
   starts a second spool (the concurrent-writer shape the test
   review flagged as unpresented — here it is reachable through
   ordinary expiry, not just racing programs); rename *onto* the
   unsent file takes finding 1's path with a lookup that may
   even report the destination missing. The CU-WEBDAV-15 comment
   in `open` shows the expiry shape was considered for open;
   `mkdir`/`create`/rename-destination were not given the same
   writer check.

6. **`rmdir`'s server check narrows but does not close the
   recursive-delete window, and local writers inside are not
   checked at all.** The list-then-DELETE sequence (`:420-425`)
   is right against a static tree, but a file created by another
   client between `list` and `removeDir` is deleted with the
   folder by WebDAV DELETE — the exact outcome the check exists
   to prevent, now dependent on timing rather than refused. The
   local version needs no race: a folder containing only an
   unsent writer lists empty on the server, `rmdir` succeeds,
   the writer's path is not cleared or rewritten, and its flush
   uploads into a missing parent and fails (data lost at
   release, finding 4). Rename onto an existing empty folder
   has the same local shape: an unsent writer inside the
   destination folder survives the rename at its old path, which
   is now inside the renamed tree, and its flush creates or
   overwrites a file there.

7. **Read identity is a path plus a buffer, so a reader can be
   served two versions of one file in one pass.** A reader's
   `bufValid` buffer is never invalidated by a writer's flush,
   `truncate`, rename-over, or unlink; reads inside the buffer
   return the old bytes, reads past it fetch the new file by
   path (`:266-292`). `fillStat` reports mtime at one-second
   resolution (0 when the server does not say) and size, and the
   glue sets `auto_cache`, so a same-size replacement within the
   same second — or any replacement of a file whose mtime is
   unknown — also keeps the kernel page cache. A game or video
   reading a file another program is saving through the same
   mount (the settings-save pattern this filesystem is built
   around) can therefore assemble a torn file with no error
   anywhere. POSIX would give the reader the old inode whole.

8. **`statfs` caches failure as 1 TiB free, and most mutations do
   not invalidate known space.** Any `space` failure — transient
   network, auth, a quota-less answer — is cached for the full
   space TTL as total = available = 1 TiB (`:476-494`), so `df`
   reports an empty terabyte on a share that may be full or
   unreachable, and programs that pre-check space proceed to
   spool and upload into the failure. Conversely, when space is
   known, only `noteWritten` invalidates it; `unlink`, `mkdir`,
   `rmdir`, and `rename` leave the cached figures to age out.
   Never-zero is the documented choice; caching the *failure*
   for 30 s and reporting available == total is the part that
   misleads.

## Medium

9. **Same-path and case-only renames are sent to the server.**
   `rename("/d", "/d")` with a non-empty folder lists the
   destination (itself) and returns `-ENOTEMPTY` (`:452-457`);
   `rename("/f", "/f")` issues a MOVE/RNFR+RNTO onto itself,
   whose result is server-defined (some WebDAV servers delete
   then fail). On a case-blind server, `/A` → `/a` is the same
   file, but string identity sees a destination that exists and
   replaces it. POSIX rename onto itself is a successful no-op;
   nothing here special-cases it.

10. **`readdir` can duplicate and misdescribe writers.** Two
    writer handles for one path (finding 5) each append an entry
    if the name is unlisted (`:164-180`); if the name *is* listed
    (the usual overwrite-in-progress), the listed entry keeps the
    server's stale size/mtime while `getattr` reports the
    spool's, so a listing and a stat of the same name disagree
    for the whole write. A cached listing is also served without
    re-checking that the path is still a folder, so a folder
    replaced by a file externally lists its old contents until
    expiry.

11. **Handle/path agreement is never checked.** `getattr(path,
    fh)` returns fh's spool size/mtime under `path`'s name even
    if fh belongs to another file, and falls back to `writer
    (path)` when fh is a reader, so an fstat of an open reader
    reports a concurrent writer's spool (`:131-150`).
    `truncate(path, size, fh)` likewise falls back to any writer
    of the path when fh is not one (`:305-306`). The kernel
    normally passes matching pairs, so this is a core-contract
    edge rather than a mount exploit, but the header presents fh
    as identity and the code treats it as a hint. Access mode is
    not stored at all: the core will read from a write spool and
    treat `O_RDONLY|O_TRUNC` as a truncating writer (`:212-213`);
    VFS filters most of this before FUSE, which is exactly the
    precondition that belongs in the header.

12. **No bounds on handles, buffers, or listings, and no
    exception boundary.** Each reader retains its read-ahead
    buffer, each writer a full spool, `handles_` and a folder
    listing grow without limit, and allocations (`download`
    chunks, listing copies into cache and `readdir`) can throw
    `bad_alloc` straight through the FUSE callbacks — the glue
    has no try/catch — terminating the mount and losing every
    dirty spool. A server with a very large folder (the ROM-set
    shape) is the plausible trigger; the attr cache has a cap,
    the listing and handle sets do not.

13. **Names the mount cannot represent are accepted until flush.**
    `statfs` advertises `f_namemax = 255` (glue), but `create`/
    `mkdir`/`rename` never check segment length, so a longer
    name spools a whole file and fails only at upload, or is
    created on a WebDAV server that allows it and then cannot be
    listed or looked up through the kernel. Duplicate names in
    one server listing are resolved first-wins in `lookup`
    (`:122-127`) with no detection, so on a case-blind server
    two entries differing only in case shadow each other
    nondeterministically by listing order.

14. **Small honesty edges.** `newSpool` ignores `unlink` failure
    (`:190`), leaving a named spool with the file's contents in
    the spool folder after a crash. `fillStat` casts size to
    `off_t` unchecked (a >8 EiB claim wraps negative; blocks
    likewise) and reports unknown mtime as the epoch.
    `write`/`read` return `int` counts and `writeAll` casts
    offsets to `off_t` unchecked — bounded by FUSE request sizes
    today, unstated in the contract. `mkdir`/`create`/
    `noteWritten` stamp mtime from the wall clock while cache
    expiry uses the monotonic clock, so a wall-clock jump makes
    the mount's own files future- or past-dated against the
    server's, feeding finding 7's auto-cache comparison.
    `unlink` returns the backend's `-ENOENT` even after clearing
    handles and cache for a file that is, in fact, gone
    (`:403-409`).

## Checked / cleared

- Read-only refusal is complete across create/open-for-write/
  write-via-spool/truncate/mkdir/unlink/rmdir/rename, and
  `newSpool` refuses with `EROFS` when no spool dir is configured.
- Spool files are `mkostemp` (0600) and unlinked at creation;
  nothing is left behind on the success path, and the destructor
  closes every spool fd.
- An exact-path dirty writer is sent before a second open and
  before rename, so the temp-file-save pattern and
  open-after-write see current contents; rename type rules
  (file↔folder, non-empty destination folder, into-itself,
  exchange/unknown flags, root) are all checked before the
  backend is asked.
- `rmdir` asks the server, not the cache, whether the folder is
  empty; mutations forget the touched path, its subtree, and its
  parent listing via `AttrCache::forget`.
- Known space is clamped (`available = min(a, t)`), unknown space
  is never zero, and a successful write invalidates cached space.
- Read-ahead serves sequential reads from one buffer per handle
  and a short backend read is treated as EOF per the Backend
  contract (`Backend.h:45`); the DAV range-ignored case is
  handled in Curl's sink.

## Refactors, in leverage order

1. Give handles an identity that survives path operations:
   retire or detach destination handles on rename-over and
   unlink (readers keep a snapshot or a stable backend identity,
   writers are sent or explicitly discarded), instead of
   clearing/keeping path strings.
2. Bound `download` by the looked-up size (with a growth
   allowance) and fail the open/truncate before the spool fills
   the partition; truncate-to-small should not download the
   whole file.
3. On any failed send/upload/rename, forget the affected cache
   entries (and destination handles) so the mount stops
   describing the pre-operation file; keep dirty data reachable
   after a failed release or report the loss where the kernel
   will surface it.
4. Make `lookup` (and `mkdir`/`create`/rename-destination)
   writer-aware, so an unsent file exists for every operation
   for as long as its handle does, not for one cache TTL.
5. Close the `rmdir`/rename-onto-folder windows: refuse when a
   local writer lives inside, and re-check emptiness as part of
   the delete where the protocol allows, or document the
   recursive-delete race as accepted.
6. Invalidate reader buffers on flush/truncate/rename-over of
   the same path, and give `fillStat` an mtime/identity the
   kernel auto-cache can distinguish (or drop `auto_cache`).
7. Do not cache `space` failures as a terabyte free; invalidate
   cached space on unlink/mkdir/rmdir/rename as well as writes.
8. Cap handles/buffers/listings or catch allocation failure at
   the glue boundary so a huge folder degrades to an errno, not
   a dead mount with dirty spools.

## Gaps

Static review only: the local checkout tripped an execution-risk
notice and relay resources were green with an image build running
(tiny jobs only), so the file and its contracts were read as plain
text through the relay and nothing was built, run, or
probe-verified; sequences above are by construction from the cited
code paths. No device, FUSE mount, WebDAV, or FTP server was
exercised, so server behaviours (MOVE onto itself, DELETE racing
a create, REST ignored, partial PUT visibility) are argued from
the protocol contracts and backend code, not observed. Whether
VFS filtering makes the access-mode and fh-mismatch edges
unreachable through the mount was assessed from the glue, not
traced through the kernel. Tip assessed by diff (byte-identical).
