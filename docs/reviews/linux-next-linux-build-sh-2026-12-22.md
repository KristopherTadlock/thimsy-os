# Adversarial review: `linux/build.sh` (670 lines)

Reviewed at queue base `373eaef6`. At current linux-next tip `fe5b0e7a` the
file differs by +13/-1 (two more `archive -` lines for gammapad /
retroarch-multitap mods, and `bison flex bsdextrautils` added to the
container's apt install). No finding below is affected; all stand at tip.
Review only; no fixes.

Dedupe: the defconfig.py review covers `--info` field parsing and
`--verify-config` internals; the assets_allowlist review covers the filter
itself (including that an empty export packs and succeeds); the
test_packages review covers the substring tests over this file's archive
lines; the subsystem report covers CI never building an image. Nothing
below repeats those. `linux/tests/test_build_guard.py` runs this script
only with `--help`, `--dry-run` and refusals, never a build.

Evidence: full read of the file at base, the tip diff, and the counterparts
it invokes (`tools/build_guard.sh`, `tools/ss_creds.py`,
`board/common/post-build.d/20-build-props.sh`) read for the claims that
depend on them. No build, container or dry run was executed; behaviour
claims are by construction from the named lines.

## Verdict

The publish discipline is unusually deliberate — clean tree at a release
tag, tier stamp bound to the same commit, source tarballs from HEAD with
generated hash files, forced download hashes verified in `.config`, the
assets filter applied before packing, credentials kept out of every
tarball. The weaknesses are around that core: the guard that is supposed
to serialise builds can be skipped by typing its internal flag, several
build inputs come from the working tree rather than the stamped commit,
the extracted Buildroot tree and the container toolchain are trusted
across runs without re-verification, and success/stamp state is recorded
before the copy that publishes it.

## Medium-high

1. **`--guarded` is a public flag, so the build lock is optional**
   (`:118`, `:299-311`). The guard re-runs the script with `--guarded`,
   and nothing distinguishes that re-run from a user typing
   `linux/build.sh --guarded <target>`: no token, no check that fd 9 holds
   the lock. That invocation skips the lock, the memory/load floors and
   the Android-build checks entirely — the exact concurrency the guard
   exists to prevent (two builds sharing `dl/`, `output-<target>/`, the
   nano-assets staging dir and the images directory, each `rm -rf`-ing
   staging the other is packing). `--force` is at least validated by the
   guard; `--guarded` is validated by nobody.

2. **The stamped commit is not the only input: the working tree builds
   too.** The tarballs are `git archive HEAD:...`, but the container
   mounts the working tree's `linux/` read-only at `/thimsy` (`:557`) —
   every package recipe, board script and post-image script that runs is
   the working-tree version — and on the host, `tools/defconfig.py`
   (target checks, `--check`, `--build`), `tools/assets_allowlist.py`,
   `package/thimsy-data/assets.list`,
   `package/*/extra-downloads.hash` (`:348`) and
   `tools/nano-tree/nano_tree.py export-assets` (`:408`) all run from the
   working tree. For a non-publish build that is a deliberate convenience
   and `dirty=1` says so. For `--publish` the only barrier is one
   `git status --porcelain` snapshot at `:214-220`: it does not see
   ignored files (an ignored file under `linux/` is mounted and can be
   named by a recipe, contrary to the header's "nothing untracked
   reaches an image"), and nothing re-checks cleanliness or HEAD after
   the snapshot — the source archive at `:512-514` archives whatever
   `HEAD` is when it runs, which need not be the tagged commit the
   checks approved, while the stamp still records the earlier `$SHA`.

3. **The extracted Buildroot tree is trusted forever** (`:571-572`).
   The tarball is hash-checked before download, but extraction is
   `[ -d "$B" ] || tar -xJf ...`: once `/build/buildroot-$BR_VERSION`
   exists, its contents are never compared with the pinned tarball
   again. A modified, half-extracted or wrong-version tree (the
   directory name is the only version evidence) is used by every later
   build, including `--publish --clean`, which empties the output tree
   and images but not `$B`. The container also runs as root with
   `/build` and `/dl` writable, so any package/post-build script in one
   build can plant changes in `$B` that the next publish build executes
   as its build system. Same shape, smaller: the SDK is re-extracted
   from the tier's tarball each hw build (good), but the tier tarball
   itself is trusted on the stamp's word (finding 5).

4. **The container toolchain floats** (`:95`, `:567-570`). Buildroot is
   pinned by version and sha256; `debian:trixie-slim` is a mutable tag
   with no digest, and `apt-get update` + unpinned package names run on
   every build. Two publish builds of the same tag on different days
   compile with different host compilers/tools, and a compromised or
   broken trixie update enters a release build with no record of what
   was used — the stamp records sha/version/target/publish/dirty, not
   the image digest or package versions. The tip's addition of
   `bison flex bsdextrautils` to the same unpinned install shows the
   list is load-bearing (host-mesa3d, sameboy), so drift here is a
   build-breaker as well as a reproducibility hole.

## Medium

5. **The tier stamp is written before the images are copied, and read
   as proof.** Inside the container the stamp is written to
   `$O/images/` (`:652-656`) and only then are images and legal-info
   copied to `/images` (`:657-658`). If the copy fails (full disk,
   permission), the run dies but the stamp remains with `publish=1`,
   and a later `--publish` hardware pack accepts the tier on that
   stamp (`:282-284`). Mirror: the old stamp is removed only at
   `:633`, after apt, SDK extraction, defconfig and verify have all
   succeeded in the container; a tier re-run that fails before that
   point leaves the previous stamp in place, indistinguishable from a
   fresh one. `sget` also takes the first occurrence of each key
   (`:277`), so a stamp with duplicate keys reads whichever line
   comes first.

6. **`card` re-runs post-image against whatever tree is there.**
   The only built-ness check is `[ -f "$O/.config" ]` inside the
   container (`:579`), after apt has run. Nothing binds the existing
   output tree to the current commit, defconfig or tier stamp, and
   `make defconfig` is re-run before `target-post-image`, so the
   `.config` can move under a rootfs built with a different one.
   Cards for the named devices can silently carry a root from an
   older commit while the run reports success. Device-id resolution
   has the same last-wins shape: a device id present under two
   families resolves to the lexicographically last `board/*/devices/`
   match (`:147-150`) with no ambiguity refusal, unlike the
   hardware-target lookup below it, which does refuse multiples.

7. **Make targets are unvalidated words, including for `--publish`**
   (`:129`, `:296`, `:651`). Everything after the target is split and
   handed to `make` unquoted in the container. That admits variable
   assignments and make options, not just target names. For a dev
   build that is the builder's own machine; for `--publish` it means
   the "public build" can be steered by extra words on the command
   line while still stamping `publish=1` and producing the source
   archive — the publish checks constrain the tree and tag, not what
   make is asked to do.

8. **Images and legal-info merge into whatever is already there**
   (`:657-658`). Only `--publish` empties `images/<target>/` first
   (`:331-333`). A normal or `card` run copies over the previous
   contents: stale card images for devices no longer built, old
   legal-info files, and a previous run's source archive all survive
   beside the new output, with nothing marking which files this run
   wrote.

9. **Relative or comma-bearing paths break the container mounts.**
   `THIMSY_WORK`/`THIMSY_BUILD_DIR` are used as given: a relative
   `THIMSY_WORK=work` makes `DL`/`IMAGES` relative, and
   `-v "$DL":/dl` is then not a host path bind at all, while the
   host-side steps wrote the tarballs into `./work/dl` — the
   container builds against an empty or unrelated `/dl`. A comma in
   any mounted path is parsed as mount options by `-v`. The
   Windows-drive checks (`:232-237`) cover `/mnt/<drive>` and
   `/<drive>/` shapes only; neither relative nor comma paths are
   refused, and the failure surfaces deep inside the container as
   missing downloads rather than at the checks.

10. **`--fetch` ends by swallowing its lint** (`:666`):
    `lint_packages.py -q || true` — a fetch run whose whole purpose is
    pinning hashes for the next real build reports "fetched" even when
    the package lint fails, and the message tells the builder to commit
    the filled hash files. The pin check above it (`:664`) does stop
    on mismatch; the lint that would catch a malformed filled file
    does not.

## Low-medium

11. The Buildroot tarball is downloaded straight onto its final path
    (`:338`); an interrupted download leaves a partial file that the
    next run hash-checks and re-downloads over — safe, but two
    unguarded runs (finding 1) can interleave writes to it, and a
    failed hash after download (`:339`) leaves the bad file in place
    for the next run to find.
12. `hashfile` appends `extra-downloads.hash` lines verbatim after
    stripping comment lines (`:348-350`): no validation that the lines
    are hash entries, and a duplicate filename line would sit beside
    the generated one for Buildroot to arbitrate.
13. The arcade table copy splits `git ls-tree` output on whitespace
    (`for f in $(...)`, `:429`), so a table or licence filename with a
    space is silently skipped — including, in the worst shape, the
    licence file whose presence is checked immediately after.
14. `BR2_GLOBAL_PATCH_DIR` is scraped from the generated defconfig
    with `sed` (`:592`) and re-emitted as a second assignment; if the
    generated file ever contains the symbol twice, `gpd` becomes two
    lines and the appended assignment is malformed, and
    `--verify-config` is then verifying a file this script rewrote.
15. Exit-status contract: docker/apt/make failures all collapse to
    `die 1` with the log path (`:659`), including usage-class failures
    inside the container (card tree not built, missing SDK) that the
    header's 2/4 codes would describe better; the tail-40 of the log
    is the only diagnostic for make failures.

## Cleared

Publish gating (publishable target, clean tree, exact release tag,
override refused), tier-stamp binding for publish hw packs, fetch tree
isolation (its own output tree, hash-checks off only there, real builds
assert `BR2_DOWNLOAD_FORCE_CHECK_HASHES=y` in `.config`), defconfig
warnings shown plus `--verify-config`, credentials header kept out of
dl/images/source archive with stale-credential reconfigure handling.
The `--dry-run` plan prints steps without running them, including the
guard step.

## Gaps

No build, container, dry run or guard run was executed; claims are from
reading the script and its named counterparts at base, plus the tip
diff. Whether ignored files under `linux/` exist in practice, whether
GNU make variable assignment through `MAKE_TARGETS` survives
Buildroot's own makefile guards, and docker's exact `-v` parsing for
relative paths were not exercised. `tools/defconfig.py --info` output
shape is taken from the defconfig review, not re-verified here.
