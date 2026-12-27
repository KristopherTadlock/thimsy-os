# Adversarial review: `nano/test/unit/esde_theme_download_test.cpp`

Date: 2026-12-22 · Review #487 · Review only, no fixes
Reviewed at queue base `373eaef6` (366 lines, blob `11f35f2`).
The file is unchanged at the current linux-next tip
`0d1b6b608` (same blob). Findings are the base file's and
stand at tip. No existing report or commit for this file on
the review branch and no Review #487 comment on PR #160
(absence-checked; review head was `5a5ccb40`, the Review
#486 commit, worktree clean).

Evidence: full read of the file, the header under test
(`nano/NanoEsdeThemeDownload.h`), `nano_test_fs.h`/
`nano_test_util.h`, the caller filling `Ops`
(`NanoMenuEsdeMenu.cpp` `esdeDlOps`), `isValidRepoName`
(`NanoLaunch.cpp` and its own test), the host scenario
`esde_theme_download.jsonl` and `pending.json`, and the
build wiring (`build/sources.d/esde-themes.txt`,
`build/unit-closure.txt`, Android.bp's unit-test glob).
Verified on an exact-base extract under
`~/workspace/projects/` (the test, header, `NanoJson`,
`NanoLaunch`, host `StorageNames` verbatim; a minimal
gtest shim, no system gtest on this machine): all 18
tests pass. A probe harness against the same extract
confirmed the behaviours quoted below (zip-URL edge
cases, duplicate/url-less list entries kept,
directory-`capabilities.xml` counting as a set, and
`install`/`fetchList` succeeding with every auxiliary
`Ops` call failing). The extract was cleaned up
afterwards.

Deduped against PR #160: the NanoMenuEsdeMenu review
already filed the parked host scenario, the uncapped
theme-zip download, `reponame` validation being present,
and a broken archive destroying a working set; the
firmware-Http review filed the `systemNetwork` transport
dropping request fields. None is re-filed here. The
findings below are this test file's own fakes, pins and
coverage shape — what it cannot catch in the shared
steps it exists to guard.

## Verdict

The shape is right, and it is the model the rest of the
downloader should follow: the shared steps are tested
once, platform-free, against fake `Ops`, with exact
call-sequence assertions for the list fetch and the
install, failure cases that check the old set is left
alone, a boundary case at exactly `kMinZipBytes`, and
one real-folder install. It is wired into both builds
(host `check-unit-0` closure and Android.bp's glob).

The weaknesses are that the fakes are more capable than
the seams in some places and incapable of failing in
others, several pins read their expected value from the
code under test, and the one case the header's design
calls out — a set at the zip's top level — is the one
shape the real-folder test does not build. The header
comment's claim that "the real seams run in the host
scenario" is not true today: that scenario is parked in
`pending.json`, so this file is currently the *only*
executable coverage of the downloader, which raises the
cost of every gap below.

## Medium

1. **Half the `Ops` contract cannot fail in the fake.**
   `FakeOps` hardcodes `makeDirs`, `removeTree`,
   `fixOwnership` and `removeFile` to `true` (`:58-76`);
   only `downloadCode`, `extractOk` and `moveOk` are
   scriptable. The steps ignore those four results
   entirely, and the test cannot notice: probed, an
   `install` whose `makeDirs`, both `removeTree`s and
   `fixOwnership` all return `false` still returns
   `Failure::None`, and a `fetchList` whose `makeDirs`
   and `removeFile` fail still returns the parsed list.
   Those are not exotic failures — a `removeTree(target)`
   that fails leaves the old set in place for `moveTo` to
   merge into or fail against, a failed staging
   `removeTree` lets a previous attempt's `theme.zip`
   satisfy the size check, a failed `removeFile` plus a
   failed download resurrects the stale list the step
   exists to suppress (`AListThatParsesIsTrustedWhatever
   TheCode` then blesses it), and a failed `fixOwnership`
   is the difference between a set Nano can read and one
   it cannot. Make every `Ops` member scriptable and pin
   what each failure must do — which first requires the
   header to decide, since today the answer is "nothing,
   silently".

2. **The fake download models neither transport's file
   behaviour.** `download` records the call and sets a
   single global `zipSize`; `fileSize` ignores its path
   and returns that value (`:46-78`). So the fake cannot
   express: a second attempt that deletes or truncates
   the first attempt's file (Linux keeps no part file on
   failure, firmware curl `-o` truncates — the two seams
   already diverge here, per the Http reviews), a
   `fileSize` asked about the wrong path, or a stale
   `theme.zip` from a previous install. The master-error-
   page-then-main case (`:238-252`) passes because the
   script overwrites the size, not because the file was
   replaced. The download's return code is likewise
   never varied for `install` — probed, rc 22 with a big
   file installs fine, which is the header's stated
   "the file decides" rule, but unlike the list side
   (`:218-225`) no test pins it, so a future "check the
   code too" change breaks Android's unreliable helper
   status silently. Model the file, not the size: a
   path→bytes map the fake download writes, truncates or
   deletes per script.

3. **The top-of-zip set — the design's named hazard — is
   untested.** The header's step 3 exists so "a set with
   `capabilities.xml` at the zip's top does not carry the
   zip along", and `findThemeDir` returning the tree
   itself is covered in isolation (`:165-167`). But the
   only end-to-end install, fake and real-folder alike,
   unpacks into a `<repo>-<branch>/` subfolder, so
   `moveTo(tree, target)` — moving the staging tree
   itself, then `removeTree(staging)` on what remains —
   never runs. That is also the shape where a zip
   containing a `.dl_stage`-named or symlinked entry
   would matter most. Add the top-level variant to
   `InstallOnARealFolderReplacesTheSet`; it is a
   five-line change to the fake `extract`.

## Medium-low

4. **`zipUrls` is tested only on well-formed input.**
   Three happy paths (`:102-111`); probed, the untested
   edges all produce nonsense the downloader will then
   fetch: a trailing slash yields `…/mini-es-de.git//
   archive/…` (the `.git` strip and the repo-name split
   both miss), `https://gitlab.com.evil.com/…` and even
   `https://evil.com/gitlab.com/…` are treated as GitLab
   (substring match, not host match), an empty URL yields
   `/archive/refs/heads/master.zip`, and an SSH-style
   `git@github.com:…` URL is passed through as if HTTP.
   These inputs arrive from a remote `themes.json`, and
   `parseList` does not validate `url` at all (finding
   5), so the list is the only thing keeping them out.
   Pin the edges — trailing slash at minimum, since
   hand-edited lists produce it — and decide whether
   host detection is a parse or a substring.

5. **`parseList` keeps sets the install cannot use.**
   The list test checks name/reponame filtering well,
   but probed: duplicate `reponame`s are both kept (two
   rows installing into one folder, the second replacing
   the first), a missing `url` is kept (see finding 4's
   `/archive/…`), a `file:///etc/passwd` URL is kept
   verbatim for the Http seam to refuse later, and
   non-string fields (`"name": 123`, `"variants":
   "many"`) silently become empty/zero rather than
   dropping the entry. `AListThatParsesIsTrustedWhatever
   TheCode` also has no `url` in its fixture, so the
   suite currently *depends* on url-less entries being
   kept. Whatever the intended contract is — the header
   says only name and reponame gate an entry — pin
   duplicates and url presence explicitly so it is a
   decision, not an accident.

6. **`findThemeDir`/`installedIn` accept a directory
   named `capabilities.xml`, and ambiguity is unpinned.**
   Both use `access(F_OK)`; probed, a *directory* called
   `capabilities.xml` makes `findThemeDir` return its
   parent and `installedIn` return true, and a symlinked
   one is followed the same way. A zip that unpacks a
   folder of that name (or a partially-extracted set)
   therefore counts as installed and blocks reinstall
   from the UI — the exact trap the EsdeMenu review
   noted for broken archives. The tests only ever write
   regular files. Also unpinned: two candidate subfolders
   (first `readdir` wins, order unspecified — a zip with
   `__MACOSX`-style siblings or a nested second set picks
   arbitrarily), and `installedIn` does no reponame
   validation of its own (probed, `"../x"` traverses;
   today's callers pass validated names, but the helper
   is the one a future caller will trust).

7. **Several pins read the expected value from the code
   under test.** Progress is asserted against
   `kProgressStart/Downloaded/Extracted/Done` themselves
   (`:252`), so renumbering the bar 5/50/80/100 to
   anything passes; the roots test (`:187-196`) asserts
   only the `/data/system/` and `/system/etc/` prefixes
   and that the folder names match each other, so
   renaming `nano_esde_themes` in both constants passes
   while breaking every installed set and the bundled
   assets — the comment says the host scenario checks the
   whole path, but that scenario is parked (verdict), so
   nothing does. `stagingDir`/`listFile` are asserted
   against their own definitions. The `kMinZipBytes`
   boundary is better (the 120/5,000/250,000 literals
   bracket it), and `kDefaultListUrl` is pinned as a
   literal — that is the standard the others should
   meet. `kDiagLog` and `kListUrlProp` are not pinned at
   all.

## Low

8. **Failure-path progress and the destructive ordering
   are only half-asserted.** Progress is checked on
   success and on `NoZip` (start only); the extract,
   no-theme and move failures emit downloaded/extracted
   first and no test pins where the bar stops. `AFailed
   MoveIsReported` checks `fixOwnership` is skipped but
   not that `removeTree(/r/mini-es-de)` already ran —
   the old-set-is-gone property the header documents as
   the one destructive failure is asserted nowhere in
   the failure tests, only implicitly in the success
   sequence.

9. **The real-folder fakes are weaker than the seams
   they stand in for.** `extract` accepts any existing
   file as a zip (the download writes 4,096 `'z'`s, not
   an archive), `makeDirs` handles exactly two levels
   and treats `EEXIST` as success even for a regular
   file, `removeTree`'s `nftw` callback ignores
   `remove` failures, `moveTo` is bare `rename` (same
   filesystem only; the real `moveTo` is `mv`/FileOps),
   and `fixOwnership` is `exists`. The comment is honest
   about this, but combined with the parked scenario it
   means no test anywhere unpacks a real zip into this
   flow. `InstalledMeans…` and the real-folder test also
   skip the `ASSERT_FALSE(tmp.path().empty())` the
   find test has: if `mkdtemp` fails, `tmp / "mini-es-de"`
   is `/mini-es-de` and the test tries to create it at
   the filesystem root.

10. **Header comment overclaims the scenario.** Line 5,
    "The real seams run in the host scenario
    `esde_theme_download.jsonl`", and the roots test's
    "the host scenario checks the whole path" describe a
    scenario that `pending.json` parks (no `NanoArchive`
    in `nano-headless`) and whose own header says "Not
    played yet". Until it runs, say so here — a reader
    auditing coverage from this file will count coverage
    that does not exist.

## Checked / cleared

- Exact call sequences for `fetchList` and the
  two-attempt install, including make-root-before-
  download and remove-old-list-first, are pinned
  literally; reordering any step fails the suite.
- Bad-name install touches nothing (`calls` empty) for
  empty, traversal, dot-folder, slash and space names;
  the fuller `isValidRepoName` matrix (length cap,
  backslash, shell metacharacters) is covered in
  `NanoLaunch_test.cpp`, not duplicated here.
- `parseList` structural rejects (empty, HTML, wrong
  key, non-array, top-level array) clear the output;
  counts come from array lengths only.
- `findThemeDir` precedence (top beats subfolder),
  dot-folder skipping, two-levels-down rejection and
  missing-base handling are all pinned.
- The suite builds in both wirings (host closure
  `NanoJson.cpp NanoLaunch.cpp StorageNames.cpp`,
  Android.bp glob) and all 18 tests pass on the exact
  base extract.

## Refactors, in leverage order

1. Scriptable failure for every `Ops` member, and a
   header decision on what each failure does (finding
   1); model the downloaded file as path→bytes so
   truncation/deletion/stale-file cases are expressible
   (finding 2).
2. Top-of-zip install variant in the real-folder test
   (finding 3); regular-file check for
   `capabilities.xml` pinned in `findThemeDir`/
   `installedIn` (finding 6).
3. `zipUrls`/`parseList` edge pins: trailing slash,
   host-exact GitLab detection, duplicate reponames,
   url presence/scheme (findings 4, 5).
4. Literal pins for progress values, both theme roots,
   `kDiagLog`, `kListUrlProp` (finding 7); failure-path
   progress and move-failure ordering assertions
   (finding 8).
5. Correct the scenario claim until `pending.json`
   releases it (finding 10); `TempDir` empty-path
   asserts in every test that uses one (finding 9).

## Gaps

No Android or Linux-image run: the extract ran the
exact-base test and probes on this machine's g++ with a
minimal gtest shim (no system gtest), so Soong/host-
Makefile builds and the real Http/FileOps/nanoarc seams
were read, not executed. Whether `themes.json` in the
wild contains trailing-slash, duplicate or url-less
entries was not checked against the live list; findings
4–5 are about what the code accepts, not what the
current list contains. `readdir` ordering (finding 6)
is filesystem-dependent and was not reproduced with two
candidates. Caller behaviour beyond `esdeDlOps` (menu
state, thread join) is the EsdeMenu review's ground and
was not re-traced.
