# Adversarial review: `installer/engine/crates/thimsy-engine/src/drivers.rs`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,125 lines). The file is
byte-identical at current linux-next `5567085d`, and PR #164
(`af0ddc04`) does not touch it, so every finding stands at tip and
survives #164.

Deduped against PR #160: the app-side driver check/install not being
in `busy`/single-flight and not gating install (app_state review),
and flash's driver stage ordering (flash.rs review), are cited, not
re-raised. What follows is this file: how it decides a driver is
present, and what its two elevated installs (Windows UAC/PowerShell,
Linux pkexec/udev) actually guarantee.

Evidence: static plain-text review of the file, its callers
(`cli.rs` drivers command, `flash.rs` driver stage), the catalog
shape, and the packaging workflow. No code executed (an
execution-risk notice barred running the extracted tree), no
Windows/Linux device run.

## Architecture verdict

The shape is right: one module owns "can `spd_dump` open the
download-mode device" per host, the decision logic
(`install_ids`, INF recognition, udev text) is factored behind
injected closures and unit-tested, the elevated Windows script is
unusually careful (admin-only GUID folder under a checked
ProgramData root, copy-then-hash inside it, absolute `pnputil`/
PowerShell paths, `-EncodedCommand`, single-quote doubling
including the Unicode quote variants), and the Linux script takes
rules/path as quoted argv, never interpolated. The weakness is the
definition of "covered": on both platforms it is a textual claim
about files on disk (a published INF mentioning the ID; a udev line
mentioning both hex strings), never a check that a working driver
is bound or that this user can open the device — and when that
claim is wrong in the "ok" direction, the module offers no repair
path, because explicit install early-returns on the same claim.

## Medium

### 1. Windows "covered" means a matching INF is published, not that a working driver is bound; no force-reinstall

`store_covers`/`for_each_published` (`:199-224`) scan
`%Windows%\INF\oem*.inf` text. Nothing checks what driver the
device instance is bound to, whether the service exists/loads, or
driver ranking. Scenarios: WinUSB installed via Zadig, then Windows
Update or a vendor installer binds a better-ranked usbser/vendor
driver while the WinUSB package stays published → status `ok`,
`ensure_for_flash` no-ops, `spd_dump` fails. Same if the package is
load-blocked (HVCI/blocklist, Code 52) or its service was deleted.
It also bites on first install: `pnputil /add-driver /install`
(`:448`) only stages the package if an existing bound driver
outranks sprdvcom; the rescan finds the newly published INF and
reports success while the device stays on the old driver. And
pnputil `3010` (restart required) is mapped to success (`:452`),
so flash proceeds immediately against a device that will not work
until reboot, with no restart hint. Worst: explicit
`drivers --install` goes through the same `todo.is_empty()` early
return (`:505-507`), so a user in any of these states has no
in-installer repair path short of manually removing drivers in
Device Manager.

### 2. INF recognition is a whole-file textual conjunction

`inf_flat` + the two recognisers (`:155-186`) delete all whitespace
and substring-match over the whole file: no section parsing, no
comment/string stripping. False positives: a multi-device vendor
INF where `VID_1782&PID_4D00` maps to a usbser install section
while other IDs use `AddService=sprdvcom,` (the Unisoc check has no
exclusivity requirement, unlike WinUSB); the ID appearing only in a
comment, `[Strings]`, or `[ControlFlags] ExcludeFromSelect=`
(explicitly not selectable) combined with a real service for
another device; `USB\VID_1782&PID_4D00&MI_00` substring-matching, so
a driver for one composite interface counts for the whole device;
architecture/OS decoration ignored (ID only under
`[Models.NTarm64]` counts on x64); `AddService` flags, start type
and `ServiceBinary` unchecked, and WinUSB's `Include=winusb.inf`
accepted from an unrelated section with no `Needs=WINUSB.NT`. The
comment test (`:883`) only proves a comment mentioning the words
doesn't count; a comment containing the actual patterns would.
Combined with finding 1, any of these permanently suppresses
installation. The other direction also exists (low): UTF-16BE or
BOM-less UTF-16 INFs decode to garbage (`:141-152`),
`AddService=WinUSB` without trailing comma, a quoted service name,
or `%strkey%` substitution all fail the literal match, and an
`AddService=` mention in a comment disqualifies a genuine WinUSB
package via the count check — a needless UAC prompt and a driver
swap the user didn't need.

### 3. Linux `rules_cover` reports "ok" for rules that grant nothing; no remediation

A line counts if it merely contains both hex substrings (`:122`).
No check for `ATTR{idVendor}`/`ATTR{idProduct}` equality, `usb`
subsystem, or an actual grant (`TAG+="uaccess"`, `MODE`, `GROUP`).
False-oks: `MODE="0600", OWNER="root"`; negated
`ATTR{idVendor}!="1782", … TAG+="uaccess"` (grants everything
except this device); trailing comments (`… MODE="0666" # 1782
4d00` — only whole-line comments are filtered, `:114`); IDs inside
unrelated attributes/serials or swapped roles; `GOTO`-skipped
lines, `OPTIONS+="ignore_device"`, a later rule removing the tag
or resetting `MODE`. Masking is inverted: an empty
`/etc/udev/rules.d/51-android.rules` masks the same-named
`/usr/lib` file in real udev, but both are read here (`:106-119`),
so the masked rule still counts; conversely `/run/udev/rules.d`
and `/usr/local/lib/udev/rules.d` are missing from
`UDEV_RULE_DIRS` (`:24-28`). Concrete case: an Android-style file
with `GROUP="plugdev"` for a user not in `plugdev` — the file's own
test enshrines exactly this as "covered" (`:1118-1119`). Status
says `ok`, the app never shows the install button,
`ensure_for_flash` doesn't even warn (`:288`), and `spd_dump`
fails with no in-app fix. Same class: the generated
`TAG+="uaccess"` rule (`:133`) is inert without systemd-logind or
for a non-local/inactive seat (SSH, OpenRC/eudev), still `ok`
after install. False negatives (needless password prompt + file
rewrite): vendor-only rules (`ATTR{idVendor}=="1782",
MODE="0666"`, a very common Android form), globs, split
`ENV{}`/`GOTO` rules, non-UTF-8 bytes silently dropping a whole
file (`read_to_string`, `:110`), and a FIFO named `*.rules`
blocking the read forever (admin-planted, hence low).

### 4. Empty USB IDs: guaranteed-fail Linux install that clobbers a working rule; infinite "missing" loop on Windows

`Identify.usb` defaults to empty, catalog validation never
requires it even for a buildable `spd` device, 22 of 30 bundled
devices have none, and `cli.rs` accepts any device ID. Per host:
Linux status is `missing` with detail "USB access for  isn't set
up yet…" (empty `ids()`); Linux install prompts for the password,
writes a header-only file (`udev_rules`, `:128-138`) over
`70-thimsy-installer.rules` — destroying a previously working RG
Cube rule — reloads udev, then errors "…was written, but udev
still has no rule for ". Windows status is `missing`, but
`install_ids` sees an empty todo and returns `Ok` silently
(`:505-507`); status re-reads `missing`, so install can be clicked
forever, each time "succeeding". `ensure_for_flash` warns "…access
to ;…" on every Linux flash; macOS/Android say `not_required`.
Reachable today via CLI/custom catalogs; in-app it is latent until
a no-USB device (e.g. a fastboot one) becomes selectable, at which
point the app's host-only `checksDriver` will offer this broken
install. Relatedly the logic is mode- and method-blind: nothing
filters `identify.usb` by `mode` (flash.rs filters
`mode == "download"`) or checks `flash.method`, so a future
`adb`/`fastboot` detection ID would get a `uaccess` grant on Linux
(for a generic ID, any such device) and make Windows status
`missing` forever, failing the post-install check even though the
download ID is covered.

## Medium-low

### 5. The elevated package is hashed against itself, not against the pinned package

`bundled_package` (`:551-562`) hashes whatever files are in the
located `unisoc-driver` folder at runtime; the elevated script
checks the copies equal those hashes. That proves copy integrity
across the elevation boundary, not authenticity: the CI workflow
pins all six files' SHA-256 when assembling the tools, but those
pins never reach the engine. `locate_dir` searches exe-relative
folders, and the Windows app ships as a zip, so in a user-writable
extraction a standard-user process can swap in a different
*signed* driver package under the fixed filenames; the user's UAC
consent to "install Unisoc's USB driver" then installs that
package via elevated `pnputil` (the BYOVD shape). Bounded by
pnputil's signature requirement and by needing write access to the
installer folder, but the pins to close it already exist in the
workflow.

### 6. Elevated run can hang forever, invisibly; failures are undiagnosable

`run_elevated` waits `u32::MAX` ignoring the result (`:625-631`);
the UAC prompt is parentless (`hwnd` null, `SW_HIDE`) and can sit
behind a fullscreen app while the engine — in flash, holding the
workspace lock — blocks indefinitely. Same for a stalled pnputil,
a `Copy-Item` from a network source, or AV scanning; the Linux
`pkexec` wait likewise has no timeout. On failure, the hidden
PowerShell's and pnputil's output are discarded and the `catch`
swallows `$_` (`:447-458`), so Constrained Language Mode/WDAC,
copy access-denied, and signature rejection are indistinguishable
bare "exit code N". Exit-code namespaces collide: pnputil
returning 3 or 6 is reported as "package changed" / the
unsafe-root message, the script's own code 5 (folder exists,
`:386`) is unmapped, and the "accept the permission prompt" hint
is attached even where accepting is not the remedy. Launch
failures propagate as raw OS errors with no `ToolFailed` code or
manual-install hint; `powershell_path` doesn't check existence,
and without `SEE_MASK_FLAG_NO_UI` ShellExecuteEx may pop its own
error dialog despite `SW_HIDE`. Linux mirrors this: pkexec
stdout/stderr are nulled (`:762-763`), 126/127 are always
"cancelled" though 127 also means no auth agent / not authorized
and the root script itself can exit 126/127 after a successful
password entry, and every hint is "install polkit" — including
for read-only `/etc`, disk-full, and the udevadm-missing case
(copy-paste hint, `:748`).

### 7. Prelude DACL holes: null DACL passes, created folder's ACL unverified, dangling junction unrecoverable

`Assert-AdminRoot` (`:349-381`) only rejects Allow rules granting
write to untrusted SIDs. A null DACL (everyone full control)
yields an empty rule collection and passes — a standard user could
then delete/rename `driver-<guid>` mid-run and replace it with a
junction, after which the recursive admin `Remove-Item -Force`
(`:456`) runs on the junction path (hash-checking still protects
the installed contents). A root whose DACL denies Administrators
or grants write only to SYSTEM/TrustedInstaller passes and then
fails generically instead of with the code-6 guidance.
`New-AdminFolder` (`:385-389`) relies on
`CreateDirectory(path, security)`, which silently does nothing if
the folder already exists (race after `Test-Path`) without
applying the ACL; the follow-up checks owner + reparse only, not
the ACL, so "only administrators can change it" is never verified
for the created folder (hard to reach for the GUID folder under a
checked root; matters if the prelude is reused with predictable
paths — it currently has no other users). A dangling
junction/symlink at `%ProgramData%\Thimsy Installer`, which any
standard user can plant, makes `Test-Path` false and
`CreateDirectory` throw "already exists" → generic exit 1, no
delete-it guidance, every retry identical. Orphans accumulate:
`$made` is set only after `New-AdminFolder` returns, removal
failure is silenced, and there is no sweep of stale `driver-*`
folders.

### 8. Linux install semantics: fixed file replaces other devices, root no-op, reload/trigger gaps

The script (`:726`) unconditionally `mv -f`s a file containing
only the current device's IDs over `70-thimsy-installer.rules`:
setting up device B removes device A's rule, and admin edits are
destroyed without backup (latent today — all catalog IDs are the
same — except via finding 4/custom catalogs). The fixed `$f.tmp`
races concurrent installs (app + CLI can interleave
printf/mv; a leftover `$f.tmp` directory breaks every future
install generically), and a pre-existing tmp keeps its mode
despite `umask`. Running as root, `linux_status` is `ok`
(`:66-71`), so `sudo … drivers --install` writes no rule and the
next non-root run is `missing` again — status conflates "this
process can open it" with "access is set up". If
`udevadm control --reload-rules` fails after the `mv` (udevd not
running, container/WSL), the user gets a generic failure but the
file is in place, so retry reports "already set up" though udev
never reloaded; the post-install recheck only re-reads file text
through the same `rules_cover`. `udevadm trigger` with no
subsystem/action filter re-triggers change events for every
device (re-running other rules' `RUN+=` programs as root), and
with no settle/wait, install can return before the ACL reaches an
already-connected device. `first_existing` checks `is_file()` only
— not executable, not ownership — and accepts
`/usr/local/bin/pkexec`; the `udevadm` found the same way is
executed as root. Fixed candidate lists miss NixOS/Guix paths.
The script relies on `PATH` for `mkdir`/`mv` inside the root
shell, an unforced inconsistency next to the Windows side's
absolute-path discipline. `ensure_for_flash` warn-and-proceed
means a known-missing, device-present flash can wait out
`spd_dump`'s full timeout before the permissions explanation
(documented tradeoff, but the known-missing case isn't
distinguished).

## Low

- Host wildcarding: every non-Windows/non-Linux host is
  `not_required`/no-op (`:37,272,296`), including Android (which
  would need USB-host permission); `Host::current()` maps unknown
  OSes to Linux; the caller's `Host` is trusted, so a `--host`
  override can no-op a real install or attempt pkexec on macOS.
- Store scan unbounded and never short-circuits (`:199-224`):
  every `oem*.inf` read fully, flattened, rescanned per ID even
  after all are covered, on each status/install/rescan;
  unreadable INFs silently skipped, so a successful pnputil
  install can be reported "still has no driver" if the rescan
  can't read it back.
- Elevated copy source: `$src` is lossy `display()` (unpaired
  surrogates corrupted while the Rust hash used the real path);
  mapped-drive/UNC/EFS sources may be unreadable by the elevated
  session (different logon, over-the-shoulder admin) → generic
  exit 1; deep paths can exceed PS 5.1 limits. The package ships
  amd64/i386 only with no arm64 section, yet status promises
  installation on Windows-on-ARM. `driver_script` hardcodes
  `pkg\amd64`, `pkg\i386` and `sprdvcom.inf` despite taking a
  `files` list, so adding an `arm64/` file fails at `Copy-Item`.
- `windows_dir()` falls back to `C:\Windows` on API
  failure/overflow — wrong on other-drive installs, causing
  perpetual missing→install→missing; `powershell_path()` reports
  `last_os_error()` even when the API succeeded with a too-long
  length. ShellExecuteEx success with null `hProcess` is reported
  as "nothing was written" though the script may have started; a
  retry can race a second elevated install.

## Tests

The in-file tests pin the recognisers on six hand-cut INF samples,
`ps_literal` quote doubling, and the driver script's text
(substring/order assertions), plus `install_ids` outcomes via
injected closures and the udev text/`rules_cover` basics. They do
not test: `status`/`install_for`/`ensure_for_flash` on any host,
empty `usb`, multi-ID partial coverage, mode filtering, the
false-ok INF/udev shapes above (the one udev positive case locks
in finding 3), `linux_install` at all (pkexec
missing/declined/success/recheck, script behaviour), the elevated
script executing (only a Windows-only parse check), or
`store_covers` against a real INF directory. Elsewhere, samples
cover only the declined-UAC path via the test hook, and the app
tests use a fake engine hardcoding `1782:4d00`, so app flow tests
pass regardless of real driver behaviour. CI does run the engine
tests on Windows/macOS/Linux and pnputil-installs the real package
on a throwaway runner, which is the strongest evidence in the
area — but it proves staging, not binding (finding 1).

## Checked / cleared

- `ps_literal` doubling of `'` and U+2018–U+201B is correct;
  `-EncodedCommand` removes command-line quoting; script length
  is well under limits.
- Prelude core: write-rights mask covers all write bits plus
  `GENERIC_ALL`/`GENERIC_WRITE`; trusted-SID list sound;
  excluding `InheritOnly` rules is safe because the child DACL is
  protected; owner + reparse checks, never taking over an
  existing root, GUID folder, copy-then-hash inside it, absolute
  pnputil/PowerShell, `-NoProfile` — the usual PATH/cwd/profile
  hijacks are closed (null-DACL root excepted, finding 7).
- Process FFI: wide strings NUL-terminated and outliving the call,
  `SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC`, `ERROR_CANCELLED`
  read immediately, handle closed once in `Drop`, no handle
  inheritance. Exit 259 is safe because the rescan verifies the
  package landed.
- Linux injection: rules and udevadm path are quoted argv, never
  interpolated; IDs are `u16` hex; `printf '%s'` format-safe;
  same-directory tmp + `mv` is an atomic rename that replaces a
  symlinked destination rather than following it; generated rule
  form is the standard systemd pattern.
- Callers: dry-run flash doesn't reach `ensure_for_flash`; the app
  offers install only when `missing` and drops stale results by
  generation; a failed CLI install still reports status/detail.
  Windows empty-`usb` status can't report `ok` (the inconsistency
  is in install, finding 4).

## Refactors, leverage order

1. Make "covered" mean bound/usable: query the device instance's
   bound driver/service on Windows (and treat 3010 as
   restart-required, surfaced), probe actual device-node access
   or the uaccess ACL on Linux; add a force-reinstall path that
   bypasses the todo early-return.
2. Parse, don't substring: INF section/model/service association
   (with arch decoration and comment stripping) and udev rule
   semantics (equality matches, grant tokens, masking/precedence,
   override order) — or narrow the claim the status text makes.
3. Gate on mode/method and empty IDs in one place: no download
   IDs → `not_required` on every host, never write an empty rule
   file, never offer Unisoc for non-Unisoc devices; validate in
   the catalog too.
4. Carry the CI package pins into the engine and verify the
   bundled files against them before elevation.
5. Give the elevated runs a result channel and a bound: capture
   script/pnputil/pkexec output to a log the engine can surface,
   namespace the exit codes, timeout/cancel both prompts.
6. Merge udev rules per device instead of replacing the file,
   unique tmp name, `trigger --subsystem-match=usb` + settle;
   verify the created folder's DACL (and reject null DACLs) in
   the prelude, map the dangling-junction case to code 6, sweep
   stale `driver-*` folders.

## Gaps

Static review only: no code executed, no Windows/Linux device or
driver-store run, PnP ranking/udev precedence/uaccess behaviour
from platform semantics rather than observation, dedupe by prior
report text.
