# Adversarial review: `.github/workflows/installer.yml`

Queue base `373eaef6` (479 lines). Byte-identical at linux-next tip
`3f3bc53d`, so all findings stand at tip. Review only; no fixes.

Evidence: full read at base and tip; trigger/dependency/artifact joins
checked against `host-tests.yml`, `installer/engine/Cargo.toml`,
`installer/app/pubspec.yaml`, the macOS project, `installer/README.md`
and `installer/tools/spd_dump.patch`. The pin checker's regex was
probe-run against a synthetic tree (a `.yaml` workflow and a composite
action, below). No workflow was run; runner-image contents, cache
behaviour and archive contents are assessed from the workflow text and
the actions' documented defaults, not observed.

Deduped against the initial PR #160 review, which already filed: CI
trigger gaps including "pin check paths miss new workflows; installer PR
paths omit pactool/lptool" (its CI section), Rust stable unpinned and
apt unpinned, silent skips green, and CI never building the image/
firmware path. Cited where relevant, not re-raised. The installer
engine/app reviews' findings about the subjects are likewise not
repeated; this file is only the workflow.

## Verdict

The centre is strong and unusually careful for a packaging workflow:
read-only token, `persist-credentials: false` on every checkout, every
action SHA-pinned with a checker job, spd_dump built from a pinned
commit plus the in-tree patch on all three desktops, libusb and the
Unisoc archive hash-pinned (the archive's used files hashed again
individually), engine tests with and without `test-hooks`, Flutter
analyze/test on all three OSes with `--enforce-lockfile`/`--no-pub`,
universal macOS binaries checked with `lipo`, Windows programs smoked
with only Windows folders on `PATH`, the driver package actually
installed with pnputil, and a first-line-arrival timing check for
spd_dump's piped log. The weaknesses are at the joins: the pin gate
neither gates nor covers everything it claims, the package's identity
and completeness are asserted by subset, the clean-machine smoke runs
on the build machine's image, and nothing bounds or deduplicates the
work.

## Medium-high

### 1. The "Pinned actions" job gates nothing, and its net has holes

No job `needs: pins` (`:337` is the only `needs`, app on engine/tools).
Engine, tools and app start in parallel with the checker, so an
unpinned action introduced in this file executes — and its job's
artifact uploads, and the app job packages it — before, or regardless
of, the checker failing. A red workflow still leaves downloadable
artifacts. The checker is a report, not a gate.

Its scope is also narrower than the header comment ("Every action is
pinned", `:18-19`) and host-tests.yml's claim that this job checks
every workflow:

- Only `.github/workflows/*.yml` is grepped (`:50`, `:57`). GitHub also
  runs `.yaml` workflows; probe-verified: a `b.yaml` containing
  `uses: actions/checkout@v4` produces no `bad` line.
- Composite actions are never scanned: `./.github/actions/x` is
  allowed as local, and the `uses: evil/action@main` inside its
  `action.yml` is in no glob the checker reads (probe-verified).
- A local reusable workflow is allowed by the same `./` arm; if it is
  a `.yaml` file its own `uses:` lines are likewise invisible.
- The SHA is checked for shape only (40 lowercase hex). Nothing ties
  it to the tag in the comment, so `# v4` can sit next to any commit
  of that repo, including a years-old one with known issues; the
  printed list (`:57`) is for a human who may not look.
- Conversely the regex false-positives on forms GitHub accepts:
  an uppercase SHA is flagged (probe-verified), as is a quoted
  `uses:` value even when pinned. That pressures authors toward the
  one spelling the regex likes rather than the pin itself.

(The trigger-path half of this — a change to another workflow doesn't
run this workflow at all — is already filed in the initial review.)

### 2. The package is identified by a version string and checked by subset

- `VER` is the first `^version` line of `installer/engine/Cargo.toml`
  (`:389`), currently the workspace version by position. The app's own
  version (`installer/app/pubspec.yaml`, `0.1.0+1`) is never compared,
  so app and engine can drift and the archive name follows whichever
  the grep finds first if the Cargo file is rearranged.
- Nothing in the archive or artifact name carries the commit, run or a
  checksum: `ThimsyInstaller-0.1.0-<platform>` from a pull request, a
  branch push and a release dispatch are indistinguishable once
  downloaded, and there is no `SHA256SUMS`/attestation step. For a
  tool whose job is flashing firmware, a user (or a bug report) cannot
  tie a downloaded package to the source that built it.
- Completeness is a subset check. The `need` list (`:403-405`) and the
  Windows zip list (`:467-470`) omit `spd_dump-LICENSE`,
  `UNISOC-NOTICE.txt`, the i386 driver and both
  `WdfCoInstaller01009.dll` files; extra files are never rejected on
  any platform, and the Linux tar and macOS zip contents are never
  listed at all. A package missing its notices, or carrying a stray
  `.pdb`/debug file from the Flutter build, passes.
- `cp ../../LICENSE ../../NOTICE "$ENG/" 2>/dev/null || true`
  (`:400`) makes the license files optional in practice, and neither
  file is in the trigger paths (`:9`, `:11`), so renaming or deleting
  one neither rebuilds nor fails — the next unrelated installer change
  silently ships without them. Same shape for the `chmod +x … || true`
  at `:399`, though the `need` check catches the executable half.

### 3. The clean-machine smoke runs on the build machine

The Windows `PATH` restriction (`:422`) is the right idea, applied to
one platform and two programs:

- Linux: `RUNPATH=$PATH` and the app runner is the same ubuntu-22.04
  image with the build dependencies apt-installed (`:367`). The Linux
  `spd_dump` is `make` against the system libusb (`:147`, `:173`) and
  only the binary is copied (`:175`) — no libusb is bundled, no `ldd`
  is printed or checked, and the smoke passes wherever the runner's
  libusb exists. A user distro without `libusb-1.0-0` gets a bundled
  tool that cannot start, in a package named only `linux-x64` with no
  stated distro/glibc floor (the engine and Flutter bundle have the
  same unexamined GTK/glibc assumptions).
- macOS: everything is smoked on `macos-latest` and checked for
  architectures, but nothing reads the minimum-OS load command, so the
  `MACOSX_DEPLOYMENT_TARGET: "12.0"` contract (`:36`) is trusted, not
  verified, for the engine, spd_dump, libusb and app. The Intel half
  runs only "where Rosetta can" (`:428-435`) and the GUI app itself is
  never launched on any platform. Signing is ad-hoc
  (`codesign --force --deep -s -`, `:459`) after the smoke tests, with
  no `codesign --verify`, so the shipped bundle is not the bundle that
  was smoked and its signature is never validated.
- Windows: the import allowlist (`:307-315`) covers `spd_dump.exe`
  only. `Channel9.dll` — loaded at connect time, not by `--help` — the
  engine, the Flutter runner and its plugin DLLs are never
  import-checked; the CRT copies (`:449-453`) are taken by name from
  whichever MSVC redist directory sorts last, or from System32, with
  no version check, and a pre-existing Flutter-shipped DLL is kept
  even if its version differs from the two copied beside it. The zip
  check then asserts names, not versions.

### 4. Nothing bounds the work, and every platform waits for every other

There is no `concurrency` and no `timeout-minutes` anywhere (host-tests
has both). Push has no branch filter, so a branch push and its pull
request each run the full nine-job matrix, and repeated pushes queue
full rebuilds instead of cancelling superseded ones. A hung step —
apt, Chocolatey, MSYS2 update, pnputil, a network fetch with no
`curl --retry`/timeout (`:155`, `:237`, `:250`) — holds its job to
GitHub's six-hour default. And because `app` needs all of engine,
tools-unix and tools-windows (`:337`) with `fail-fast: false`
matrices, one platform's flake or hang blocks the other two platforms'
packages too, even though each app matrix leg only downloads its own
OS's artifacts (`:379-386`).

## Medium

### 5. Floating inputs under a pinned headline

Beyond the already-filed unpinned Rust stable/apt: `windows-latest`
and `macos-latest` float while Ubuntu is pinned to 22.04, so the same
commit packages against different Xcode/VS/runner images over time;
`dtolnay/rust-toolchain` is SHA-pinned but installs floating `stable`;
MSYS2 runs `update: true` with unpinned packages (acknowledged at
`:217-219`, versions printed, not enforced); Chocolatey's `unzip`
(`:358`) is unpinned; `Swatinem/rust-cache` and flutter-action's
`cache: true` restore build state keyed by inputs this file doesn't
state, so a poisoned or stale cache is indistinguishable from a clean
build in the log. None of this breaks the pin checker's claim about
actions; all of it means the package is not reproducible from the
commit alone, which compounds finding 2.

### 6. Lint and generation checks run in one dialect

`cargo fmt`, clippy, `test_apply_pack.py` and the systems.yaml check
run only on Linux (`:90-101`), and clippy is `--all-targets` without
`--all-features`, so `#[cfg(windows)]`/`#[cfg(macos)]` code and the
`test-hooks` code that the test step compiles are never linted. The
engine parity tests skip when python3 is unavailable (already filed
as silent-skip generally); on the Windows leg that makes the
pactool/lptool parity claim Linux-only in practice. The app's
analyze/test do run on all three OSes — the asymmetry is the engine's.

### 7. Artifact hand-offs are name-only and warn-only

Every `upload-artifact` omits `if-no-files-found`, so the v4 default
(`warn`) applies: an engine/tools/dist upload that matches nothing is
a green job with a warning, caught only indirectly when the app job's
download or `need` check fails — and for the final `dist/*` upload
(`:476-479`) not caught at all within the workflow. The engine upload
lists both the plain and `.exe` paths (`:118-120`), so it cannot
distinguish "the right one" from "either". Downloads are by artifact
name within the run with no digest comparison against what the
producing job built. Retention is the 90-day default for artifacts
that include Unisoc's proprietary driver and Channel9.dll, from pull
requests as well as pushes.

### 8. Windows tool checks assert presence, not identity

- The pnputil check (`:300-304`) accepts exit 259 alongside 0/3010 and
  then greps every `C:\Windows\INF\oem*.inf` for
  `AddService *= *sprdvcom` — any pre-existing published package with
  that service name (including a `sprdvcom`-prefixed different one;
  no word boundary) satisfies it. The published INF/SYS/CAT are never
  compared to the shipped files whose hashes were verified at
  `:256-264`.
- The patch checks are string presence in the binary (`:187`, `:293`,
  `:294`): a log string in dead code, or the patch applied but its
  code path unreachable, passes. Nothing runs spd_dump against a
  device or a fake; `--help` exit 1 plus the string is the whole
  functional claim, on every platform (`:183-186`, `:439-441`).
- The first-line timing check (`:324-334`) is exact about arrival but
  the pipeline drains `--wait 6` to completion every run, and a
  `date +%s%N` dialect change in MSYS2 would fail it as "buffered
  output" rather than as a broken clock.

### 9. Archive steps are never read back

Smoke tests run in the build tree before archiving. The Linux tar
`--transform` (`:457`), the Windows 7z (`:458`) and the macOS
ditto-after-signing (`:459`) outputs are not extracted and re-run or
even listed, except the Windows name subset. A transform that renamed
the wrong prefix, a zip that stored the driver tree with backslash
separators the name check normalises away (`:465`), or a ditto that
dropped the engine directory would ship green. The one read-back that
exists normalises `\` to `/` before comparing, so it cannot see the
separator shape other unzip tools would trip on.

## Medium-low

- The pin regex's final listing (`:57`) can fail the job under
  `pipefail` if no `uses:` line matches, while the `bad` computation
  masks grep errors with `|| true` (`:51`) — an unreadable workflow
  file reads as "nothing unpinned" in the first half.
- `git clone "$SPD_DUMP_REPO"` (`:165`, `:243`) is a full clone of a
  floating repo to check out a pinned commit; the commit pin makes
  this safe but slow, and there is no `--depth`/fetch-by-SHA. The
  Windows patch application strips every `\r` from the patch
  (`:248`), including any that were content.
- Command-line `CFLAGS=` overrides (`:169`, `:249`) replace, rather
  than extend, any flags the upstream Makefile sets with `+=`; the
  Linux build (`make`, `:173`) uses upstream defaults entirely, so
  the three spd_dump builds are compiled under three different flag
  regimes, only two of them stated here.
- `VER` extraction (`:389`) assumes double quotes and a `version` at
  column 0; a single-quoted or indented workspace version produces a
  package name containing the whole line or nothing.
- The app matrix case statements (`:374-378`, `:390-395`) have no
  default arm: an unrecognised `RUNNER_OS` would fall through with
  `APP`/`OUT` unset rather than failing at the case. The matrix is
  fixed today; the shape is the finding.
- `workflow_dispatch` takes no inputs and there is no release job, so
  "packages one download per platform" (header) ends at expiring
  artifacts; promoting one to a release is a manual download/re-upload
  with no checksum to compare (finding 2).

## Cleared

Read-only permissions with no secrets used; `persist-credentials:
false` everywhere; spd_dump commit, libusb and Unisoc archive/file
hashes genuinely pinned and checked before use; engine built
`--locked` without test-hooks for shipping, tests run both ways;
Flutter lockfile enforced and `--no-pub` after; macOS universal
architectures and `@loader_path` libusb actually checked; Windows
restricted-PATH smoke and DLL allowlist for spd_dump; driver package
installed for real on the runner; artifact names cannot collide
across the matrix legs (`runner.os` distinct per leg, tools split by
OS); sparse checkouts for the tools jobs; `fail-fast: false` so one
OS's failure doesn't hide the others' results.

## Gaps

Static review plus the pin-regex probe; the workflow was not run, no
artifact was downloaded or extracted, and no package was installed on
a clean machine of any OS. Runner-image contents (whether Linux
spd_dump's libusb is present on the app runner, Rosetta availability,
pre-existing `oem*.inf` files), cache scoping/poisoning behaviour,
upload-artifact rerun semantics, and Channel9.dll's import table are
assessed from the workflow text and documented defaults, not observed.
Whether the ad-hoc-signed macOS bundle and the Linux tar are intended
as final distribution shapes or test builds is taken from
`installer/README.md`'s status section, not from a release record.
