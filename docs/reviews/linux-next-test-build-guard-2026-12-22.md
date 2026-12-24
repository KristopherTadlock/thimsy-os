# Adversarial review: `linux/tests/test_build_guard.py`

Queue base `373eaef6` (565 lines, 39 tests). Byte-identical at
current `linux-next` tip `3f3bc53d`; `linux/tools/build_guard.sh`
is also unchanged there, and the tip's `linux/build.sh` /
`linux/external.mk` changes (two archive rows, container packages,
a Mesa override check) do not touch the shapes below, so all
findings stand at tip. Review only; no fixes.

Evidence: full read of the file at base, `linux/tools/build_guard.sh`
(210 lines) and the `linux/build.sh` argument, guard, card, fetch
and version paths it presents, plus `linux/tests/run.sh` (unittest
discovery over `linux/tests`, so this suite is CI-wired where the
linux mode runs). Suite run from a base extract (`linux/` +
`tools/nano-tree/`): **39 tests, 38 passed, 1 skipped**
(`test_publish_takes_the_version_from_heads_tag` skips without a
git checkout, which the extract is not; in a real checkout it
runs). A combined run of **8 disjoint subject mutations also
passed** (details below), and a few unpresented shapes were
probe-verified against the unmutated guard.

Deduped against PR #160: the `linux/build.sh` review's
`--guarded`-is-a-public-flag finding (this suite never presents
`--guarded`; cited, not re-raised), its working-tree-inputs and
archive findings, and the subsystem report's CI-never-builds
finding. What follows is this suite's own presentation gaps.

Verdict: a strong centre — the guard is run for real against a
fake meminfo/loadavg/`wsl.exe`/docker and a genuinely held flock,
memory floors are pinned at the exact boundary with exact
messages, `--force` is shown to skip memory/load and nothing
else, the light small-target list is presented name by name, the
command really runs holding the lock and really does not run on
refusal, and `build.sh` dry runs pin the guard before any work,
fetch's own tree and hash-check posture, card device mapping and
dedup, and the version step's text and place. The weaknesses are
that the fakes do not check how they were called, several policy
compositions are never presented, and the dry-run assertions are
substring/step-prefix checks that a writing or reordering dry run
still passes.

## Medium-high

1. **The fake `wsl.exe` and `docker` ignore their arguments, so
   the guard's exact invocations are unpinned.** The fakes
   (`:53-57`) cat a canned file and exit with a canned code;
   docker checks only `$1 = ps`. Mutation-verified green together:
   dropping `-l --running` and `WSL_UTF8=1` from the `wsl.exe`
   call, and dropping `--format '{{.Names}}'` from `docker ps`.
   Those are load-bearing spellings: `wsl.exe -l` without
   `--running` lists *installed* distros, so a stopped
   `thimsy-aosp` would refuse every build; without `WSL_UTF8=1`
   the output dialect changes under the parser the test feeds
   UTF-16 by hand; `docker ps` without the format prints a table
   whose words the glob loop would match incidentally (image and
   command words included) instead of names only. Assert argv
   (and `WSL_UTF8`) in the fakes, as the docker fake already
   half-does for `$1`.

2. **Mode composition is unpresented, and `--target` alone
   bypasses in a mutation.** `small` requires `--light` plus a
   small `--target` (`build_guard.sh:73`), but no test presents
   `--target check-unit-0` *without* `--light`: deleting the
   `light` condition stayed green in the mutation run, and that
   mutant lets a full build command through an Android build and
   drops its memory floor to 6 GB on a flag `build.sh` never
   passes but a Makefile or a hand run could. The same run showed
   three more policy drifts green: adding `all sdk` to
   `SMALL_TARGETS` (the negative side presents only `check-unit`,
   `syntax-core`, `headless`), widening the container glob to
   `*thimsy-*build*` (no similar-name container is ever presented;
   the distro side has that test, the docker side does not), and
   `LOAD_MAX` 8 → 8.9 (the refusal message is asserted as the
   substring "above 8", which "above 8.9" contains, and the
   presented loads are 8.00/9.00/9.50, so any ceiling under 9
   passes). `--force` combined with `--light`, repeated flags,
   and `--target` with no value are likewise unpresented. The
   memory floors, by contrast, are pinned exactly (boundary plus
   full message) — the load ceiling and target list deserve the
   same treatment: present 8.01, assert the whole message, and
   present a near-miss small target and container name.

3. **A dry run is only checked not to write under `THIMSY_WORK`,
   and its step order is mostly substring presence.** Mutation:
   `build.sh --dry-run` creating a directory under
   `THIMSY_BUILD_DIR` stayed green — `assertFalse(self.work.exists())`
   is the only no-write check, in the publish, fetch and card
   dry runs alike; writes to the build dir, the repo, or an
   images dir are invisible. Ordering is pinned for guard-before-
   work, version-after-guard and fetch's `pin` last, but the
   relative order of the remaining steps (archive, creds, docker,
   buildroot) is asserted nowhere, and the fetch fail-closed test
   (`:382-402`) is presence of strings in `build.sh`/`external.mk`
   text — `fetch_part` is everything after the first
   `if [ "$FETCH" = 1 ]`, so a later re-enable, an unreachable
   arm, or `[ -f "$sdk" ]` anywhere in the file all satisfy it.
   Snapshot the whole temp tree (work, build dir) around a dry
   run, assert the full step-name sequence for one target of each
   kind, and present the fetch posture by running the container
   script's guard lines rather than grepping for them.

## Medium

4. **Identity dialects are one spelling per surface.**
   Probe-verified against the unmutated guard, none presented:
   a distro named `thimsy-aosp (copy)` is refused as
   `thimsy-aosp` (the sed strips any trailing parenthetical, not
   just `(Default)`); `* thimsy-aosp` (the other default marker)
   is handled but unpresented; outside WSL with a `wsl.exe`
   nevertheless on PATH listing `thimsy-aosp`, the guard refuses
   — the outside-WSL test always also removes `wsl.exe`, so this
   composition (noted vs refused) is unpinned either way;
   duplicate `MemAvailable:` lines take the first (awk `exit`),
   so a meminfo whose first value is stale-high passes;
   an unreadable loadavg is an Android sign (full mode refuses,
   a small light target is allowed "despite: cannot read the
   load"), and deleting that check stayed green in the mutation
   run — `test_unreadable_meminfo` has no loadavg counterpart.
   Docker output with CRLF, duplicates, or a name that merely
   contains the glob's pieces is likewise unpresented, as are
   `THIMSY_GUARD_*` overrides for floors/load/distro/glob (the
   header documents every probe as overridable; the suite
   overrides only lock/meminfo/loadavg/proc-version/docker-path
   via PATH).

5. **Lock and command shapes are sampled once.** The held lock is
   always an exclusive flock from this process; a *shared* holder
   (which blocks the exclusive command lock but not the shared
   probe), a lock path that is a directory/symlink/read-only
   file, and `flock` missing from PATH (the guard's
   "cannot check the build lock" arm — the suite skips the whole
   class instead) are unpresented. The command is shown holding
   the lock and passing status 7 through, but not: arguments with
   spaces or empty strings surviving, a missing command (127), a
   command killed by a signal, fd 9 inheritance by a grandchild
   that outlives the command (documented behaviour, and the
   reason a daemonised build keeps excluding others), or refusal
   skipping the command for an Android sign rather than memory
   (the marker check is memory-only; the lock-held `-- true` case
   asserts the message, not that nothing ran — `true` leaves no
   trace to check). Temp-file cleanup is asserted only on the
   passing path (`build_guard.*` glob), not on refusal or after
   a command.

6. **`BuildSh` inherits the host environment and the real repo's
   target table.** `build()` (`:294-304`) starts from
   `os.environ`, removing only the three version variables, so a
   host/CI `THIMSY_DEVICES`, `THIMSY_GUARD_*`, `THIMSY_DOCKER*`
   or similar leaks into every dry run; and the target/device
   names asserted (`thimsy_v8_0`, `qemu-virt`, the rk3566 family)
   are the shipped catalogue, so the suite pins today's names
   rather than the mapping rule — a second family, a device in
   two families (the card loop takes the *last* match), or a
   hardware target whose defconfig names the family twice are
   unpresented. The version checks sample two release shapes and
   two commit shapes; leading/trailing space, tab/newline in
   `THIMSY_RELEASE`, uppercase or 41-digit `THIMSY_COMMIT`, a
   garbage non-publish `THIMSY_OS_VERSION`, a dirty-tree publish
   (the clean-tree `check` arm), and two release tags at HEAD are
   unpresented. `clone()` silently skips without git/a checkout
   and copies only the working tree's `build.sh` into a clone of
   HEAD, so the publish-tag test can pass against a
   `defconfig.py`/`targets.json` pair that never coexisted.
   `test_export_assets_is_called_as_the_tool_takes_it` pins arity
   and no-dash-args only: any single positional string, including
   a wrong path, parses; and a commented-out call would count in
   the regex.

## Medium-low / low

- **No count floor anywhere.** The `Guard` class (23 of 39
  tests) skips whole where `sh`/`flock`/`fcntl` is missing
  (Git Bash, by design), and discovery has no floor, so deleting
  tests — or a platform quietly losing `flock` — stays green.
- `assertPassed` ignores stdout, so the guard printing to stdout
  (which `build.sh`'s re-exec would interleave with build
  output) is unpinned; `--help` is asserted to contain `--light`
  only, so a truncated help (the `sed -n '2,35p'` range drifting
  as the header grows) stays green. `build.sh --help` likewise:
  `--publish` and "Exit status" substrings.
- `test_every_reason_is_listed` presents memory+distro+load;
  lock+container+unreadable combinations and duplicate-reason
  suppression are unpresented, as is the light-mode refusal
  listing hard and android reasons together (small target, low
  memory, distro running).
- Fixture hygiene: `addCleanup(shutil.rmtree, ..., True)` ignores
  cleanup failure, and the fake-bin PATH keeps the host PATH
  behind it, so a host `wsl.exe`/`docker` earlier in some other
  spelling, or a missing coreutil, changes what runs.

## Checked / cleared

- Memory floors: 8,999,999 refuses with the exact message,
  9,000,000 passes; light small target passes at 7,000,000 and
  refuses at 5,999,999 naming the 6,000,000 floor; a heavy light
  target at 7,000,000 refuses naming 9,000,000.
- `--force` with the exact words skips memory and load and still
  refuses on distro, container and held lock; three wrong
  spellings refuse with the typed-confirmation message.
- Distro matching: UTF-16 and UTF-8 output, `(Default)` in both
  positions, `thimsy-aosp-old`/`my-thimsy-aosp` pass; wsl failure
  and missing wsl refuse inside WSL and are only noted outside
  it, while memory/load/container still refuse there; an
  unreadable `/proc/version` keeps every check, and an openable
  held lock still refuses outside WSL.
- Docker failure is noted, not refused; load 8.00 passes and
  9.50 refuses naming the value; every presented reason is
  listed together.
- The command runs holding the lock (probe from inside sees it
  held), the lock is released afterwards, a light command does
  not take it, status passes through, and a memory refusal does
  not run the command. Usage errors exit 2, refusals 3.
- `build.sh`: publish refused (exit 4, no stdout, no work dir)
  for three non-publish targets; dry-run guard precedes work
  with only `check` steps before it; publish dry run includes
  `legal-info`, hardware pack does not; fetch dry runs pin the
  fetch tree, defconfig spelling, log path, pin step last, no
  creds; fetch/card argument errors exit 2 with empty stdout;
  card dedupes devices and maps both presented families;
  version step text/place and the tag-derived publish version,
  including a differing override and a post-tag build.

## Refactors, in leverage order

1. Make the fakes assert their invocation (argv, `WSL_UTF8`,
   docker `--format`) and present the composition negatives:
   `--target` without `--light`, near-miss small target and
   container names, load 8.01 with the whole message, unreadable
   loadavg. These are the guard's policy surface; today eight
   disjoint drifts in it stay green.
2. Snapshot the whole temp tree around dry runs and assert full
   step sequences per target kind, so "dry run writes nothing"
   and step order are properties, not samples.
3. Scrub `THIMSY_*` from the inherited environment in `build()`
   (allowlist instead of denylist), and give the suite a count
   floor so a whole-class skip is visible where it gates.

## Gaps

Run from a base extract, not `linux/tests/run.sh`/CI and not in
WSL: the publish-tag test skipped here for want of a checkout,
and real `wsl.exe` output dialect, Docker Desktop's `docker ps`,
and `/mnt/wsl` lock sharing across distros are taken from the
guard's comments, not observed. Mutation evidence is one
combined run of 8 disjoint mutations, not each isolated; the
probe shapes in finding 4 were run against the unmutated guard
directly. `linux/build.sh` was read for the paths this suite
presents; its other findings are the build.sh review's.
Extract under `~/workspace/projects/buildguard-review/` cleaned
up after posting.
