# Adversarial review: `linux/tools/check_rcs.py`

Date: 2026-12-24. Queue base: `373eaef6` (457 lines). Current
`origin/linux-next` tip when checked: `3f3bc53d`; the file is byte-identical
there (blob `bf5ead3f`), so every finding stands at tip. Review only; no
fixes.

Evidence: read the file and its callers/composition (`test_rcs.py` planted
faults, `lib.sh` tool definitions, `post-build.sh`/`post-image.sh` runners,
`post-image.d/lib/card.sh`, overlay fragments, `30-permissions.sh`,
`docs/init.md`). Extracted `linux/board` at base under
`~/workspace/projects/check-rcs-review-extract/`; the checker passed that tree
with dash (`0 problem(s)`, `--no-git`). Probe-verified the bypass/crash
shapes below against synthetic copies and direct `check_text` calls. No
BusyBox on this VM, so BusyBox-ash behaviour was not executed.

Dedupe: the `test_rcs.py` review already filed the missing inittab allowlist
(extra `respawn` shell / second shutdown entry passes), BusyBox never being
exercised by the suite, and exec-bit coverage resting on this checker; the
`lib.sh` review already filed `init.conf` being syntax-checked but
unrestricted. Those are cited, not re-raised; the new material is the
checker's own discovery, spelling, parser and absence shapes.

## Verdict

The centre is right: one stdlib-only checker, exact S/D order, planted-fault
tests behind it, a sync-path blacklist with in-place allowances, persist
reader confinement, by-name refusal, git-index exec bits and `sh -n` across
found shells. The weaknesses are identity and absence: discovery is a hand
list of paths rather than the merged overlay/build composition it claims to
police, required files may simply not exist, "sources the library" and the
forbidden/persist checks are text spellings rather than command composition,
the line scanner can be made to suppress real code, and every "not checked"
path still exits success. No critical; several medium-high.

## Medium-high

### 1. Discovery is narrower than the docstring; merged overlays and sourced build code are invisible

The header promises "every script under `linux/board/*/rootfs-overlay`" plus
the post-build runners (lines 7-9). `scripts()` (135-162) instead hard-codes
the common overlay (`OVERLAY`, 44), four named `HELPERS` (50-51), common
`lib.sh`/`init.conf`, common runners, top-level regular files in
`post-build.d`/`post-image.d`, and `family_hooks()` (131-132) matching only
`board/*/common/rootfs-overlay/usr/share/thimsy/family/*/hook`.

But the image is a merge: `hw-rk3566.fragment` puts
`board/rk3566/common/rootfs-overlay` after the common overlay, `10-erofs.sh`
copies the whole family overlay over the stage, and dev fragments append
`rootfs-overlay-dev` after common. Probe: adding an executable
`board/rk3566/common/rootfs-overlay/etc/init.d/S99extra` (`#!/bin/bash`,
`sleep 1`) and a `usr/libexec/evil` helper calling `thimsy_persist_rcs`
produced zero problems — yet rcS runs executable `/etc/init.d/S[0-9][0-9]*`,
and a family/dev overlay can equally replace `rcS`, `inittab` or a helper.
The dev overlay is not discovered at all.

Current concrete miss: `board/common/post-image.d/lib/card.sh` is sourced by
the common post-image parts and the RK3566 parts, and it sources
`$BOARD/card.conf` (`board/rk3566/card.conf`,
`board/qemu-aarch64-virt/card.conf`); build discovery globs only top-level
regular files, so `lib/` and the conf files are in no role. Probe: appending
`[[ x ]]` to `card.sh` or to `rk3566/card.conf` stayed green. Any future
sourced build library under `lib/` inherits the blind spot.

### 2. Absence of named required files is success

Helpers, `LIB`, `CONF` and the common runners are included only
`if (...).exists()` (148-155); `check_order()` (325-354) requires rc
scripts, exact S/D lists and inittab, but nothing requires `lib.sh`, the four
helpers, `post-build.sh`/`post-image.sh`, or any family hook. Probe: deleting
`lib.sh`, `ssh-gate`, `post-build.sh` or `post-image.sh` each left the
checker at zero problems — scripts still contain the lib-source substring and
`sh -n` does not source the library. A broken symlink reads as absent the
same way. (`init.conf` deletion may be intentional tolerance, since `lib.sh`
sources it only if readable; no such tolerance is documented for the others.)
Conversely some present-but-wrong shapes crash or hang instead of reporting:
`rcS`/`rcD`/`rcK` are appended on `exists()` even if a directory, and
`check_text` then raises on `read_bytes()`; a helper/lib/hook symlink to a
FIFO blocks the read.

### 3. Sync-path forbidden check is line spelling; `thimsy_tool` lines are wholly exempt

`check_text` skips the forbidden scan for any line matching
`^\s*thimsy_tool\s` (304), and the patterns (261-271) match bare names/vars at
text boundaries. Probe-verified green on the sync path:

- `thimsy_tool SLEEP sleep` then `"$SLEEP" 1` (definition exempt, `SLEEP`
  not in `FORBIDDEN_SYNC_VARS`);
- `thimsy_tool X x; sleep 1` — the whole physical line is exempt;
- `x=sleep; "$x" 1`, `'sle'ep 1`, `slee\p 1`, a name split by
  backslash-newline, and `sleep>/dev/null` (redirect is not an accepted
  trailing boundary).

The lists are hand-maintained and tied to neither `lib.sh`'s `thimsy_tool`
definitions nor the documented fork budget: current tool vars outside
`FORBIDDEN_SYNC_VARS` include `AMIXER`, `DD`, `FLOCK`, `IP`, `CRYPTPW`,
`WPA_CLI`, `MKSWAP`/`SWAPON`, `BLUEALSA`, `BTAGENT`, `BTAUDIO` (some may be
deliberate exceptions, but nothing records which), and bare `fdisk`, `flock`,
`dd`, `ip`, `wpa_cli`, `dropbearkey` are unlisted — all probe-green. The
checker enforces a blacklist, not the `init.md` whitelist of sync forks, so
any unlisted external command, FIFO/device read or poll loop is outside it;
it cannot prove the ~0.1 s budget. The allowance is also broader than
documented: "allow one name" (23) but `_ALLOW` (109) parses a comma/space set
applied to the whole line — probe `sleep 1; ntpd # rcs-allow: sleep, ntpd`
passed.

### 4. "Sources the library" is substring presence; persist confinement is spelling-deep

`check_sources_lib()` (317-322) only requires the text
`/usr/share/thimsy/init/lib.sh` somewhere in the file. Probe: replacing
S03modules' source line with `: /usr/share/thimsy/init/lib.sh # not sourced`
stayed green. A comment, string or dead code satisfies it; there is no
requirement for an actual `.` command, the `${THIMSY_ROOT:-}` prefix,
sourcing before first library use, or sourcing the file the checker checked.
The planted test only removes the substring.

`_PERSIST_RCS` (275) likewise requires specific boundary characters. Probe:
a deferred `"thimsy_persist_rcs" key default` and
`x=thimsy_persist_rcs; "$x" key default` both passed, although the
confinement is the CU-REVIEW-47 security boundary (the builtin reader is safe
only before nano's session can run). A wrapper function under another name is
invisible at the call site generally.

### 5. The line scanner can suppress real code (and invent code that is not there)

`code_lines()`/`split_comment()` (220-258) are a physical-line scanner, not a
shell parser. Probe-verified:

- `_HEREDOC` (108) matches `<<EOF` inside a quoted string
  (`echo '<<EOF'`), inside arithmetic (`x=$((1<<EOF))`) and in a here-string
  (`cat <<<EOF`); following lines are then suppressed as heredoc body, so a
  real `sleep 1` after them is invisible until a bare `EOF` line. An
  unterminated "heredoc" suppresses the rest of the file for text checks.
- A body line ` EOF` (leading space) ends the checker's heredoc via
  `raw.strip()` (229), although plain `<<EOF` requires the delimiter at line
  start — scanning resumes inside the real heredoc.
- `<<\EOF` and non-word delimiters (`<<EOF-1`) are not recognised, so real
  heredoc bodies are scanned as code.
- Multi-line quoted strings are not tracked across lines: `sleep 1` on the
  continuation line of a quoted string is flagged; conversely `echo sleep`
  and `echo '[[ x ]]'` are flagged because quoted/argument text stays in
  `code`, and there is no allowance mechanism for bashism false positives.
- `split_comment` does not treat `#` after `)`/`}` as a comment start and
  does not model nested quotes inside `$(...)`, so comment/allow parsing can
  desynchronise.

The planted tests cover one comment and one simple heredoc shape.

### 6. "Not checked" still exits success; shell identity is unverified

`Report.ok` is only `not problems` (124-126); notes never affect the exit
status (453), despite "none found is a note, not a pass" (12-13). Probe: no
shell found, `--no-git`, unreadable git index, and `--sh /nonexistent/sh`
all produced notes and zero problems (exit 0). `check_syntax()` (396-411)
turns a shell that cannot run or times out into a note and breaks that
shell's loop, leaving remaining files unchecked. `find_shells()` (184-215)
returns an override/`THIMSY_SH` split on whitespace without validating it —
`--sh true` makes every syntax check pass (probe: planted `if then` green
under `true`, caught under dash) — and discovery only looks for BusyBox,
dash and `/bin/sh` (Git sh on Windows), not `ash`/`mksh`/`yash`; a caller
relying on exit status in an environment without dash/BusyBox gets a pass
with nothing syntax-checked. Git-mode failure is the same shape:
`git_modes()` (357-374) returns `None` on missing git, error or 60 s timeout,
and `check_modes` notes and continues.

## Medium

### 7. Inittab parser crashes on malformed input (allowlist gap already filed)

`check_order` reads inittab with strict UTF-8 (346) and indexes
`e.split(":", 3)[3].split()[0]` (349). Probe: `::sysinit:` raised
`IndexError`; a Latin-1 byte in a comment raised `UnicodeDecodeError` —
traceback instead of a reported problem. Other files decode with
`errors="replace"` (292), so invalid UTF-8/NUL there can pass text checks if
`sh -n` accepts the file. The missing inittab allowlist itself is already
filed in the `test_rcs.py` review and is not re-raised.

### 8. Bashism list gaps and false positives

Probe-green: process substitution `<(cmd)`, `set -o pipefail`,
`case … ;&` fallthrough, array element `a[1]=x`, `test "$a" == b` (only
`[ … == … ]` is patterned, 103), `read -r -p prompt x` (102 sees only the
first option), `$SECONDS`. `sh -n` under dash catches the syntax-shaped ones,
but the runtime-shaped ones (`pipefail`, `test ==`, `read -p`, `$SECONDS`)
pass both gates and fail or silently differ under BusyBox ash. In the other
direction, several builtin patterns accept any preceding whitespace, so
`echo declare` / `echo source` flag, as does bashism text inside strings
(finding 5).

### 9. Git mode identity is index-only and lossy

`check_modes` (377-389) checks the index mode is exactly `100755` for
discovered executables. It does not see worktree mode/content divergence from
the index, conflict-stage duplicates in `ls-files -s` collapse last-wins in
the dict (368-373), non-UTF-8 paths decode with replacement and fail to match
`rel()`, inherited `GIT_DIR`/`GIT_INDEX_FILE` are not sanitised, and output
is captured unbounded. `30-permissions.sh` chmods the final init scripts and
helpers, so this is source discipline rather than image identity — but then
the checker's claim should be read that way, and a script executable in the
image via overlay merge (finding 1) is outside it entirely.

## Cleared

- Exact S/D order lists match the common overlay, and extra/misnamed common
  S/D files are caught even when non-executable or outside the runtime glob.
- Planted-fault coverage behind the checker is real: 13 bashism spellings,
  forbidden-sync examples including `"$SFDISK"` and path-qualified
  `wpa_supplicant`, allowance and off-sync-path cases, persist-reader
  S-allowed/D-refused, family hook treated as sync, CRLF/shebang/lib-source/
  by-name, inittab sysinit mutation, synthetic git exec bit.
- Current tree passes under dash; the three live `rcs-allow` uses are narrow.
- Stdlib-only, no shell injection surface in its own subprocess calls (argv
  lists throughout), timeouts on shell/git subprocesses.

## Gaps

- No BusyBox on this VM: ash-specific acceptance of listed/unlisted
  constructs was not executed; CI likewise runs dash (already filed).
- Probes ran on extracted/synthetic trees with `--no-git` or direct function
  calls; git-mode behaviour was read, not exercised against a conflicted or
  non-UTF-8 index.
- Final-image composition (package-installed `S??*` scripts, overlay merge
  result) was read from fragments/runners, not built; no image was produced.
