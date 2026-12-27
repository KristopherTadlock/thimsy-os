# Adversarial review: `scripts/core_sources.py`

Date: 2026-12-22 · Review #491 · Review only, no fixes
Reviewed at queue base `373eaef6` (362 lines, blob `4ff48f6`).
Queue pick: the head entry `docs/linux/research/portmaster.md`
(364 lines) is docs-phase, which comes after code/build, so it
was skipped over (with the patches/data/generated entries above
it) and this was the next code/build entry. At the current
linux-next tip `0d1b6b608` the file has changed: one commit
(`530ae5b30`, "a pin by time follows the branch") rewrote
`commit_at` to walk first parents instead of taking GitHub's
newest-by-date list entry, and reworded the `--at` docs. That
fix is credited in finding 6; every other finding is in code
the tip diff does not touch and stands at tip. No existing
report or commit for this file on the review branch and no
Review #491 / `core_sources` comment on PR #160
(absence-checked; review head was `a13eec902`, the Review #490
commit, worktree clean, no `index.lock`, remote head
identical).

Evidence: full read of the file, `tests/unit/test_core_sources.py`,
the shipped `mods/retroarch-cores.src.lock` (32 rows: 28 full
commits, every one `~at:` time-inferred, 4 pending),
`scripts/refresh_cores.sh` (how cache files get their sha256
names), and the consumers (`linux/tools/lint_packages.py`
`--sync-cores` and its own src.lock parser,
`linux/tests/test_packages.py`'s equality checks). Verified on
an exact-base extract under `~/workspace/projects/` (cleaned
up afterwards): a probe importing the real module drove
`commit_from_binary`, `compute`, `read_lock`, `render` and
`main` against synthetic zips/caches; results quoted below.

Deduped against PR #160: the `lint_packages.py` and
`test_packages.py` reviews covered the consumer side (recipe
`_VERSION` checking, the equality tests' skip behaviour).
Nothing there covers this script's extraction, preservation or
`--at` state machine; what follows is new.

## Verdict

The bridge itself is the right seam: Android pins binaries by
sha256, Linux needs source commits, and one script translating
between them — with the repository table test-held equal to
the recipes — is exactly where that knowledge should live.
Preservation across offline reruns is carefully thought out
and well tested. The weaknesses are provenance and the state
machine around it: the script never verifies that the cache
file it reads is the binary the lock pins, the hash extractor
misses enough plausible version strings that the shipped lock
contains no commit actually read from a binary, and once a
commit is in the file the `--at` path that put it there can
never correct it. For a file whose whole purpose is "the
commit Android's binary was built from", those are the load-
bearing claims, and they are the unverified ones.

## Medium

1. **The cache file is never checked against the lock's
   sha256, so the `source` column asserts provenance nothing
   verified.** `compute` (`:269-278`) opens
   `<cache>/emulators/buildbot/<sha>` and writes
   `<zip>@<sha>` as the source of whatever hash it finds
   inside, without hashing the file. `refresh_cores.sh` names
   downloads by their sha256 and `10-update-emulators.sh`
   checks downloads against the lock, but this script trusts
   the filename: a corrupted, truncated-then-repaired,
   hand-copied or wrong-`--cache` file yields a commit
   attributed to the pinned binary, and `lint_packages
   --sync-cores` then writes it into the recipe's `_VERSION`.
   Probe-verified: a zip stored under `ffff…` (not its hash)
   produced `short:abc1234` sourced to
   `snes9x_libretro_android.so.zip@ffff…`. Relatedly,
   `core_binary` (`:190-196`) picks the *largest* `.so`
   member, not the member named for the core: probe-verified
   a zip containing the real core plus a larger `other.so`
   returns the other file's hash. Buildbot zips normally hold
   one `.so`, but "normally" is doing the work the sha256
   check should. Hash the cache file (it is already the
   filename) and select the member by name; on mismatch,
   `pending:unreadable` (or a new reason) instead of a
   confident wrong answer.

2. **Hash extraction misses plausible `library_version`
   shapes, and the digit-and-letter filter rejects ~3.8% of
   real 7-char hashes.** `VERSIONED_RE`/`BARE_RE`
   (`:145-146`) plus the digit+letter requirement (`:175`)
   accept only a bare version-then-lowercase-hex string.
   Probe-verified misses, all `pending:no-hash`: an
   all-digit hash (`1.62.3 1234567`) and an all-letter one
   (`1.62.3 deadbee`) — together (10/16)⁷+(6/16)⁷ ≈ 3.8% of
   7-char hashes, so roughly one core in 26 is unextractable
   on any given nightly no matter how clean its version
   string; uppercase hex (`1.62.3 ABC1234`); a full 40-char
   hash (`1.0 a1a1…`), the most explicit provenance a core
   could embed; 13+-char hashes; `v2 abc1234`, `2024
   abc1234`, `git-abc1234`, `1.0.0+abc1234`, `1.0
   abc1234-dirty`, and a name-prefixed `FBNeo v1.0.0.03
   abc1234`. `STRING_RE`'s 200-char cap (`:147`) also chunks
   long printable runs arbitrarily, so a version string
   embedded in a longer run is split or prefixed into
   unmatchability (probe-verified). The failure mode is not
   neutral: `pending:no-hash`/`ambiguous` pushes the core
   onto `--at`, a time-based guess, in place of a commit the
   binary was carrying. In the shipped lock all 28 full
   commits are `~at:` — none was read from a binary — so the
   extraction path this file exists for is currently
   decorative. (Whether that is cache absence at generation
   time or extraction failure per core cannot be told from
   the lock, which is itself a reporting gap: `not-in-cache`
   and `no-hash` collapse into the same `~at:` outcome.)
   The converse also bites: a single bare hex-looking string
   anywhere in the `.so` is accepted as the commit with no
   corroboration, while a second versioned string anywhere
   (a bundled dependency's version) makes the whole core
   `pending:ambiguous` — no ranking by proximity to the
   core's own name or `library_version`.

3. **A commit found by `--at` can never be corrected by
   `--at`.** Preservation runs before the `--at` lookup
   (`:281-295`): an existing full commit with a matching
   source is kept, the row is no longer `pending:`, and the
   `--at` gate (`commit.startswith("pending:")`) never
   fires. Probe-verified: with an `~at:…T05:00:00Z` commit
   in place, rerunning `--resolve --at …T08:00:00Z --core
   snes9x` (lookup faked to a different commit) silently
   keeps the old commit and old time, exit 0, no log line.
   This is live, not hypothetical: the tip commit exists
   because the base method picked a wrong FBNeo commit, and
   any pin generated by a wrong method or a wrong hour can
   only be fixed by hand-editing a file whose header says
   "don't edit", or by deleting the line. The same trap
   covers hand-chosen commits for not-in-Android cores. An
   explicit `--at --core X` naming a core should mean
   "look this one up again" — or at minimum log that it was
   skipped because a commit is already present.

4. **A short hash read from the cache downgrades an `--at`
   full commit even when it matches, contradicting the
   docstring.** The short-hash preservation branch
   (`:281-283`) requires `prev[2] == source` exactly, but an
   `--at` row's source is `source + "~at:…"`, so it never
   matches; the pending branch that does accept the `~`
   suffix is unreachable because the commit is `short:`, not
   `pending:`. Probe-verified: same lock sha, cache appears
   later containing `1.62.3 abc1234`, previous row the full
   `abc1234…` from `--at` — the rerun writes `short:abc1234`
   and drops the full commit. The docstring promises the
   opposite twice: "running this again offline loses nothing
   --resolve found" and "a short hash the cache later reads
   from the binary replaces it unless the commit starts with
   it". The existing test
   (`test_a_short_hash_from_the_cache_wins_over_a_time_lookup`)
   changes the lock sha, so it never exercises the same-sha
   case. Accept `prev[2] == source or prev[2].startswith(
   source + "~")` in the short branch too (keeping the
   prefix check, which is what makes it safe).

## Medium-low

5. **`--at` eligibility is wider than documented, and every
   refusal is silent.** The docstring scopes `--at` to "not
   in the cache (or gave no hash; never a bundled core or one
   Android does not build)", but the gate (`:292-294`) also
   admits `pending:ambiguous` and `pending:unreadable`
   (probe-verified for ambiguous) — a binary that is present
   but unreadable gets a time-guessed commit sourced to its
   sha, indistinguishable in the output from a not-in-cache
   lookup. In the other direction, naming a bundled,
   not-in-Android, not-in-lock or `LINUX_PINNED` core in
   `--core` is accepted by validation (`melondsds` is in
   `LINUX_CORES`, so it passes the unknown-core check) and
   then silently skipped; probe-verified `--core melondsds`
   exits 0 having done nothing. The `--at` time regex
   (`:339`) accepts impossible calendar values
   (`2026-13-45T99:99:99Z` probe-verified, exit 0), leaving
   GitHub to 422 into a log line. And `--resolve` resolves
   *every* core's short hash over the network even when
   `--at --core` scoped the run to one core. None of these
   corrupts the file, but an operator running the documented
   recovery procedure gets exit 0 and no signal about which
   cores were actually looked up. Log each named core's
   disposition; validate the date with `datetime`.

6. **`commit_at` treats committer date as branch-membership
   time.** At base, `until=<TIME>&per_page=1` took GitHub's
   newest-by-date commit reachable from the branch, which
   includes commits merged in later but dated earlier — the
   tip commit (`530ae5b30`) fixes exactly this by walking
   first parents, credit where due. What the tip version
   still assumes is that the first first-parent commit with
   committer date ≤ TIME was the branch head at TIME. A
   commit committed locally before TIME but pushed after it
   (the normal shape of a long-lived local branch, and of
   GitHub's own rebase/squash dates), or a future-dated
   commit, breaks that in both directions, and the tip
   docstring now states the stronger claim ("the head
   BRANCH had at WHEN") for what remains an approximation
   the base docstring was more honest about. The tip walk
   also indexes `c["sha"]`, `c["commit"]["committer"]
   ["date"]` unguarded: a malformed API payload raises
   `KeyError`, which `compute`'s `except (OSError,
   ValueError)` does not catch, killing the whole run; and
   up to `LINE_PAGES` (60) sequential requests at a 20 s
   timeout each is a 20-minute worst case per core with no
   overall deadline or rate-limit handling. (Tip assessed
   from its diff, not re-probed.)

7. **One bad zip or unwritable path kills the whole
   regeneration with a traceback.** `compute` catches
   `OSError`, `ValueError` and `BadZipFile` around
   `core_binary`, but probe-verified an unsupported
   compression method raises `NotImplementedError` straight
   through; an encrypted member (`RuntimeError`) and a
   corrupt deflate stream (`zlib.error`, not an `OSError`
   subclass) are the same shape. `main` catches `OSError`
   only around `read_lock`: `read_src_lock` on an unreadable
   existing output, and the `.partial` write itself,
   traceback (probe-verified `FileNotFoundError` for an
   `--out` in a missing directory). The old src.lock
   survives — the atomic replace sees to that — so the
   failure is loud but total: 31 good cores are not written
   because one is bad, and the operator cannot tell a
   one-core problem from a broken run without reading the
   traceback. `core_binary` also reads the whole
   uncompressed member into memory with no size bound, and
   `hash_candidates` regex-scans all of it; fine for real
   cores, unbounded for a corrupt/hostile cache entry.
   `render([])` raises `ValueError` on `max()` — latent
   only while `LINUX_CORES` minus `LINUX_PINNED` is non-empty.

## Low / seam

8. **Lock parsing validates nothing.** `read_lock`
   (`:151-161`) takes duplicate file lines last-wins
   silently, accepts a missing sha (empty string, which
   becomes the cache directory itself as a path) and any
   non-hex sha — probe-verified `../../etc/passwd` is stored
   verbatim and later joined onto the cache path, escaping
   it, with the result sourced as `<zip>@../../etc/passwd`.
   The lock is a generated, reviewed file, so this is
   defence-in-depth, but the sha is the one value the whole
   provenance story hangs on (finding 1) and a
   `^[0-9a-f]{64}$|bundled` check plus duplicate detection
   is three lines. `read_src_lock` likewise ignores
   duplicate cores and extra columns, and the lock's URL
   column is read and never used — the script cannot notice
   a lock line whose URL names a different file than its
   key.

9. **The core table is duplicated across four places, held
   together by tests; the branch assumption is held by
   nothing.** `LINUX_CORES` (repository + Android zip name)
   here, each recipe's `_SITE`/`_VERSION` under
   `linux/package/libretro-*/`, `LINUX_PINNED_CORES` plus a
   second src.lock parser in `lint_packages.py`, and the
   Android lock's filenames. `test_packages` enforces
   repository equality and the pinned set, and
   `test_core_sources` enforces zip names exist in the lock
   — that part is genuinely well sewn. What no test checks
   is `NIGHTLY_BRANCHES`: it has one entry (`sameboy:
   libretro`, found by hand after the fact), and every other
   core's `--at` lookup assumes the buildbot builds the
   repository's default branch. If that assumption is wrong
   for one more core, `--at` silently pins a commit from a
   line the buildbot never built, and the output looks
   identical to a correct pin. The table lives in `scripts/`
   (the Android side) while its consumers are `linux/` —
   defensible for a bridge, but adding a core means editing
   all four places and the failure for forgetting one is a
   test in a different tree.

10. **Write path is predictable and unguarded.** The temp
    file is `args.out + ".partial"` in the target directory:
    a pre-existing symlink there is followed on write and
    then `os.replace`d over the output, the output's mode is
    reset to the umask default, there is no `fsync` before
    the replace, and two concurrent runs share the one temp
    name. `--out` pointing at `--lock` overwrites the
    Android lock with src.lock format without complaint
    (the lock is read first, so the run itself succeeds).
    All operator-error territory on a trusted checkout;
    listed because the file it writes is a pin other builds
    trust. Exit status is 0 even when every core is pending
    or every `--resolve` lookup failed — reasonable for a
    generator whose consumer (`lint_packages`) reports
    pending, but it means a scripted `core_sources.py
    --resolve && lint --sync-cores` chain cannot tell a
    network failure from success.

## Checked / cleared

- Preservation when the source genuinely changes: a new lock
  sha drops the old commit (tested), a bundled core's
  hand-chosen `~at:` commit is kept while Android still
  bundles it (tested), and a not-in-Android hand pick is
  kept (tested) — findings 3–4 are the gaps around these,
  not the mechanism itself.
- `resolve_short` verifies the returned sha is full-length
  and starts with the short hash; `github_api` builds the
  URL on a fixed `api.github.com` host and only sends
  `GITHUB_TOKEN` there; HTTP errors and JSON decode failures
  are `OSError`/`ValueError` and are caught per core.
- `--at` correctly refuses bundled and not-in-Android cores
  in the lookup itself (finding 5 is about the silence, and
  about ambiguous/unreadable being admitted).
- Unknown `--core` names and `--at` without `--resolve`/
  `--core` are hard errors (exit 2, tested); `--dry-run`
  writes nothing; output is sorted, LF-only, and replaced
  atomically; the summary counts full/short/pending.
- The shipped src.lock's 28 full commits are all
  well-formed 40-hex with sources matching the Android
  lock's filenames; `flycast`/`mamearcade` pending
  `not-in-cache` and the two not-in-Android cores are
  honestly reported rather than guessed.
- Test coverage is real: extraction shapes, ambiguity,
  preservation, `--at` branch selection, argument errors,
  unreadable zip, dry-run. The gaps are the same-sha
  short-vs-`~at:` case (finding 4), cache-content
  verification (finding 1), and any test with a real cache
  (opt-in via `THIMSY_TEST_CACHE`, skipped by default).

## Refactors, in leverage order

1. Verify the cache file's sha256 against the lock before
   reading a hash from it, and select the zip member by
   name — finding 1 (the provenance claim).
2. Make an explicit `--at --core X` re-look-up X even when a
   commit is present, and log every named core's disposition
   — findings 3, 5 (the recovery procedure must work).
3. Accept the `~at:` source suffix in the short-hash
   preservation branch — finding 4 (one condition; restores
   the documented offline guarantee).
4. Widen extraction: full-length and 13+-char hashes,
   uppercase, name-prefixed and `git-`/`-dirty` forms, and
   drop or soften the digit-and-letter filter for
   version-prefixed matches (where the version context
   already excludes words) — finding 2.
5. Catch the remaining zip/API exception shapes per core so
   one bad entry degrades to `pending:` instead of killing
   the run — findings 6, 7.
6. Validate lock lines (sha shape, duplicates) and record
   each core's buildbot branch explicitly, even if the value
   is "default", so the assumption is data — findings 8, 9.

## Gaps

No real build cache was available (`THIMSY_TEST_CACHE`
unset), so no actual core binary was inspected: which
`library_version` shapes the 33 cores really embed, and
therefore how much of finding 2 is live versus latent, is
judgement from the regex and the all-`~at:` shipped lock,
not measurement. No network: GitHub API behaviour (date
ordering, `until` semantics, rate limits) is from the code
and the tip commit's own account, not probed. The tip
`commit_at` walk was read as a diff via the relay, not
executed. Whether the buildbot builds any other core from a
non-default branch (finding 9) was not checked against
libretro-super. `refresh_cores.sh` and `lint_packages.py`
were read only where they touch this file; their own queue
entries own the rest.
