# Adversarial review: `linux/tests/test_portmaster.py` (634 lines)

Queue base `373eaef6`; byte-identical at linux-next tip `14b93135`
(blob `8d57597d` both places), so all findings stand at tip. Review
only — no fixes. Subjects read at base:
`linux/package/thimsy-portmaster/{portmaster-prepare,start,run-port,
gamelist-merge.py,mod_Thimsy.txt,thimsy-portmaster.mk}`, plus the CI
wiring (`tests/run.sh linux` → `linux/tests/run.sh` discovery, run by
host-tests.yml), so the suite does run in CI where bash exists.

27 tests: 17 over the shell scripts run for real against a scratch
tree, 10 over `gamelist-merge.py`. Not run in this pass — an
execution-risk notice on the local checkout limited it to plain-text
reading via the GitHub connector; behavioural claims are by
construction from the named code paths, and mutation claims are
"this edit touches nothing any assertion reads", not observed greens.

## Verdict

One of the more honest suites in the queue: the scripts run unmodified
under bash, the cut-copy/writer-failure arms are presented with a fake
tar rather than described, folder/link shapes under the tool and
platform-file names are each presented, the SIGTERM-to-group close is
driven through a real process group with a second TERM landing in the
after-merge, and the merge's doctype refusal is checked in UTF-16 as
well as ASCII. The weaknesses are the fixture's dialect — a three-file
release, GNU userland, absolute paths, one port shape — and several
documented behaviours no assertion would miss if they were deleted.

## Findings

### Medium-high

1. **`run-port` is only ever given an absolute script path, and a
   relative one with a directory part cannot work.** The fixture
   passes `str(script)` (absolute) and asserts `pwd`/`arg0`.
   `run-port` does `cd "$(dirname "$1")"` then `exec /bin/bash "$1"`:
   for `run-port ports/Cave.sh` the cd lands in `ports/` and bash is
   then asked for `ports/Cave.sh` under it, which does not exist.
   Whether Nano always passes an absolute path is exactly the kind of
   caller contract this file should pin; today the relative shape —
   the one a user or a future caller would naturally write — is
   unpresented and broken by construction. The refusal test likewise
   never presents a directory, a FIFO, or a symlink-to-script, only
   missing/none/two.

2. **Two prepares at once are never presented, though the code
   comments about them.** `portmaster-prepare` gives the mod file a
   per-process tmp name because "two prepares at once, the browser and
   a port, must not copy over each other" — but the copy itself has
   no such protection: a second prepare starting during the first's
   copy sees `.thimsy-copying`, treats the copy as cut, and starts
   its own tar over the same folder; either can remove the mark and
   the tool links under the other, and the loser can finish after
   the winner with the older state. No test runs two `start
   --prepare`/`run-port` concurrently, so the interleavings the
   comment worries about are exactly the ones with no witness.

3. **Documented merge behaviours that can be deleted green.**
   `gamelist-merge.py`'s docstring promises entries whose script is
   gone are kept as the user's own — no fixture entry lacks its
   script, so pruning gone entries passes everything. Four of the
   eight owned fields (`releasedate`, `developer`, `publisher`,
   `genre`) never appear in any gameinfo, so dropping them from
   `FIELDS` is invisible. The empty-`<name>` arm (reset to the stem)
   is unpresented — only empty `desc`/`image` are. And `games()`
   builds a dict keyed by path, so duplicate entries for one script
   in the output collapse before any assertion sees them; most tests
   also never assert the full entry set, so an extra spurious game
   is invisible outside the spellings test.

### Medium

4. **The release fixture is three files; the real tree's shapes are
   absent.** `release()` writes pin, `control.txt`, `PortMaster.sh`.
   Nothing presents nested directories, symlinks inside the release
   (tar copies them as links — including one pointing out of the
   control folder), exec bits, read-only files already in the
   control folder, names with spaces, or a file the new release
   *removed* (the merge-copy leaves it behind forever, stale or
   self-updated alike — unasserted either way). Pin identity is
   string equality on `cat` output: an empty pin file in the image
   passes the `-f` check, `want` and the absent control pin are both
   empty and equal, no copy happens, and `start` then cds into an
   empty control folder — `test_no_portmaster_in_the_image` removes
   the pin but never empties it. A same-pin control folder with
   `PortMaster.sh` deleted is likewise never repaired and never
   presented.

5. **Host userland stands in for the device's.** The scripts run
   under the CI/dev GNU tar, ln, mv, cp, readlink; the device runs
   BusyBox. The behaviours the tests pin hardest are precisely the
   ones whose spelling differs there: `ln -sfn` into/over a folder
   or a link-to-folder, `tar cf - .`/`xf -` merge and symlink
   handling, `readlink -f`, `mv` onto a link-to-folder. The
   symlink-to-folder shape is presented for `mod_Thimsy.txt` but not
   for a tool link, where the `[ -d ] && [ ! -L ]` guard skips it
   and `ln -sfn` decides. Tool targets are plain non-executable text
   files in the fixture, so a link to a non-executable or directory
   target counts as present (`[ -e ]` only) with no test noticing;
   only `gptokeyb2` is ever the missing tool — `7zz`/`libinterpose`
   absence arms are unpresented.

6. **Ports/control folder identity is one shape.** The fixture's
   `/roms/ports` is an absolute symlink to a not-yet-made folder.
   Never presented: a relative symlink target (`mkdir -p
   "$(readlink …)"` then creates it relative to the caller's cwd,
   and the following `mkdir -p "$PM_CONTROL"` has to rescue it
   through a dangling link), `PM_PORTS` as a regular file, the
   control folder itself as a symlink to elsewhere (copy, links,
   `rm -rf` of folder shapes and the mod file all land in the
   target), or `.thimsy-copying`/`.thimsy-pin` planted as a symlink
   or folder (`: >` truncates through the link; `rm -f` on a folder
   fails the prepare after the copy). The mod/tool folder shapes
   got this treatment; the folder and mark shapes did not.

7. **Sync failure and start's argument/signal edges are
   unpresented.** The fake sync always succeeds: the arm where sync
   fails, logs, and the mark is still removed (copy counts as done)
   has no witness, so making it fatal or silent both pass. `start`
   validates nothing: `start --bogus` runs the GUI, `start x
   --prepare` runs the GUI, extra args after `--prepare` are
   ignored — none presented, beside `run-port`'s exact refusal
   test. Only TERM is ever sent; the INT/HUP traps, a GUI that dies
   by a signal itself (rc > 128 wait-loop arm), a close during
   `prepare` (before traps are armed), and a missing
   `PortMaster.sh` at GUI time are all unpresented. The group-TERM
   test never asserts the process's exit code or stderr — only the
   gamelist — so `start` could report failure after a clean close
   and stay green.

8. **Merge matching and limits are sampled, not covered.** No test
   presents: `<stem>.gameinfo.xml` beside the script, by-`<path>`
   precedence over by-folder, two folders squashing to the same key
   (first sorted wins, silently), a multi-`<game>` gameinfo (only
   the first is read), namespaced gameinfo tags, duplicate field
   elements in gameinfo or in an existing entry (the dedupe arm),
   `.SH`/hidden/symlinked/directory-named-`.sh` scripts, script
   names needing XML escaping, the 1 MiB/8 MiB size refusals, a
   gamelist whose root is not `gameList`, a missing ports folder
   (rc 0) or a file in its place (rc 1), no-argument invocation, a
   gamelist symlink (the rename replaces the link, not its target),
   mode preservation, or no-change-no-rewrite (mtime/inode). The
   cover tests are thorough on escape shapes but never present an
   absolute cover under the `/roms/ports` alias spelled inside, a
   relative cover without `./`, or a cover that does not exist yet
   (kept as spelled).

9. **`mod_Thimsy.txt` and the package are checked by substring and
   one dialect.** Sourced tests cover 640×480, absent size, and a
   non-digit size; never 0×0, leading zeros, a preset `PORT_32BIT=Y`
   (kept, by `${:-}`), preset `GODOT_OPTS` (overwritten), or
   `pm_message_close` failing under a port's `set -e`. The package
   test asserts two substrings of the `.mk` — a commented-out
   install line passes — and nothing in this file pins the pin
   being written, the leave-out list (the zip's copyleft builds),
   script install modes, or the `/roms/ports` link; deleting any
   of those from the `.mk` is green here (other suites may cover
   the package; this file's name claims the scripts).

### Medium-low

10. **Harness edges.** No count floor anywhere; the whole shell
    class skips without bash (CI has it, a Windows dev box may
    not), while `GamelistMerge.merge()` invokes a literal `python3`
    rather than `sys.executable` — under the docstring's own
    `py -3.12` Windows invocation that is a different or missing
    interpreter — and with no timeout, so a hung merge hangs the
    suite where `run_script` caps at 30 s. The fake-tar tests assume
    `tar` exists (`shutil.which` returning None is formatted into
    the fake). `env()` inherits the host environment minus
    `THIMSY_`/`HM_`, so locale/umask/PATH leak in; the signal tests
    poll on fixed 50 ms × 200 budgets with 2 s fake merges, the
    classic loaded-CI flake shape, and the before-merge test's two
    iterations share one ports folder, so the second iteration's
    gamelist assertion is not independent of the first.

## Cleared

- Cut copy and failed writer both leave the mark, fail the start,
  and the next start recopies whole; sync is witnessed with the
  mark still present, and no-copy means no sync.
- Same-pin self-update survives, new pin copies over, ports' own
  files stay, and the copy does not write through the old tool
  links into the image.
- Tool folder shapes (present and left-out alike) are removed and
  logged; mod file folder/link/link-to-folder shapes are replaced,
  not written through; missing mod file only logs.
- GUI failure rc propagates (3) with both merges done; group TERM
  plus a second TERM during the after-merge still lists the
  session's installs; close during the before-merge, group or
  shell-alone, never launches the GUI and dies by the signal.
- Merge: user tags/edits kept, broken gameinfo lists bare with rc 1
  while the rest merge, doctype refused in ASCII and UTF-16 while a
  comment mentioning one passes, entry spellings fold keeping both
  sides' tags and the comment, outside/climbing/linked covers
  clear the field, planted tmp link not followed, unreadable
  gamelist left byte-identical.

## Gaps

Static review only: an execution-risk notice on the local checkout
barred running the suite or the scripts in this pass, so no pass
count and no observed mutation greens are claimed; the relative
`run-port` break and the concurrent-prepare race are by construction
from `run-port`/`portmaster-prepare` as written. Device userland
(BusyBox tar/ln/mv), the real PortMaster.zip tree, Nano's actual
`run-port` argument form, and whether another suite pins the `.mk`
install/leave-out lines were read from the tree layout, not
observed. Tip assessed by blob identity of the test file; subject
files were read at base only.
