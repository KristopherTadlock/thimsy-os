# Adversarial review: `nano/NanoMenuEsdeMenu.cpp`

Reviewed at queue base `373eaef6` (1,582 lines). Byte-identical at current
linux-next `6a4f8450`; PR #164 (`af0ddc04`) touches only a comment at `:522`
("drastic-nano return" → "native-game return"), no code. Review only; no
fixes. The TU is `[core]` (`nano/build/sources.txt:68`), compiled on Android
and Linux. No compiled unit test links it; it is linked into `nano-headless`,
but the one scenario aimed at it (`esde_theme_download.jsonl`) is parked in
`pending.json` (no `NanoArchive` in the headless build), and the remaining
coverage is source-text pins in `tests/unit/test_nano_units.py`.

**Dedupe:** already filed and not re-raised — theme-zip download has no size
cap (`linux-next-nanosvg-review`, citing this file at `:966`); `mEsdeDlThread`
never joined/detached in `~NanoMenu` (`linux-next-nanomenu-h-review` M2);
viewer sync decode at native resolution (`linux-next-nanomenuscraper-review`
#3, `linux-next-stb-image-review`); downloaded-theme parse/decode bombs
(theme-engine H1/MH1, nanosvg, stb_image); ES-DE store traversal/XML/trust
findings (`linux-next-nanoesdestore-review`); 91-char property-cap class
(ps3menu/photos). Extensions of those are marked as such below.

**Run evidence:** static review only; no code executed, no device/host run.
Callers and seams read at the same commit (`NanoMenuInput.cpp`,
`NanoMenuXmb.cpp`, `NanoMenuRender.cpp`, `NanoMenu.h`,
`NanoEsdeThemeDownload.h`, `NanoEsdeTheme.cpp`).

## Architecture verdict

Mixed. The downloader's *steps* are well factored — shared logic in
`NanoEsdeThemeDownload.h` over Http/FileOps/`nanoarc` seams, `Cap::Applications`
gating the APPLICATIONS row — and that is the model the rest of the file does
not follow. The TU is a grab-bag of five responsibilities (start menu,
downloader worker, disc picker, media viewer, game-info panel, plus
settings-theme lending and `esdeReturnHome` global-state reset), all as
methods on the `NanoMenu` god-object reaching into PS3 stack, OSK, search,
Wi-Fi/BT, video, PDF and apps state. Shared code still speaks Android
directly: `cutils/properties.h` `persist.*` props are the config API
throughout (Linux shims them), `log/log.h`, `linux/input.h` (included twice),
GLES2. Panel geometry/rendering is copy-pasted three times (`renderEsdeMenu`,
`renderEsdeDiscList`, `drawEsdeInfoPanel`: menu width/title/row heights,
corner radius, separators, scroll indicators, title shrink, the `rowShade`
lambda) and already drifting — disc picker uses dt-based animation, centered Y
and a plain dim; menu/info use per-frame `1/8` steps, `0.13H` Y and blur
capture. Theme roots are duplicated in three places
(`esdeMenuEnumerateInstalled:214`, `esdeDlInstalled:1011`,
`esdeSetDir`/`kEsdeDataDir` in NanoThemeEngine.cpp) with
`esdeDataDir()+"/themes"` open-coded four times; adding a root in one place
silently desyncs picker vs downloader vs loader. Root-row indexing is
table-plus-raw-offsets (`optRow = sel-1`, back `+1`,
`sel>=1 && sel<kEsdeRowPlatform` in cycle/select/render/help), so inserting a
row above the options breaks five sites — the `kEsdeRow*` constants only
fixed the action rows. Dead weight signals the drift: unused includes
(`NanoJson.h`, `NanoLaunch.h`, `utils/SystemClock.h`, `fcntl.h`,
`sys/wait.h` — leftovers from before the seam refactor) and unused
`mEsdeDlSel`/`mEsdeDlScroll` in the header.

## High

### 1. Stale `mEsdeDlDone` makes the render thread join a *running* download — UI freeze

`esdeDlStartFetch:1015` and `esdeDlStartInstall:1064` never clear
`mEsdeDlDone`; `esdeDlTick:1081` trusts it and joins `mEsdeDlThread`.
Trigger: a fetch/install finishes (flags false, `Done=true`), then the user
presses A on another theme (or re-enters the downloader after a failed fetch)
during input polling, which runs before `render()` in the loop, spawning a
new worker; that frame's `esdeDlTick` (`NanoMenuRender.cpp:7649`) sees the
old `Done`, exchanges it, and joins the *new* thread inside render. With
`timeoutSec=0` (finding 4) that is an unbounded freeze with no heartbeat —
likely watchdog abort, and at minimum the whole download happens with a dead
UI. Fix direction: clear `Done` in the start functions after joining the old
thread (or a generation counter), and have tick refuse to join while
fetching/installing.

### 2. Menu open synchronously parses every `capabilities.xml` on the card, unbounded, on the UI thread

`esdeMenuEnumerateInstalled:212` walks three roots including the card's
`ES-DE/themes` and calls `Theme::parseCapabilities` per directory; that
(`NanoEsdeTheme.cpp:477`) is a bare tinyxml2 `LoadFile` — no size cap, no
entry-count cap, unlike `Theme::load`'s documented limits. It runs on every
menu open, every return from a settings screen (`esdeMenuReopen`), theme
change, download completion, and sdcard-folder change. A card with many sets,
or one set with a huge/hostile `capabilities.xml` parsed by the root UI,
stalls or OOMs on Start; where the filesystem supports it, a FIFO
`capabilities.xml` blocks `LoadFile` indefinitely. Fix: size/count caps in
`parseCapabilities`, regular-file check, cache keyed by dir signature, or
move enumeration to a worker.

### 3. Downloader worker outlives the menu instance (extension of nanomenu-h M2)

Already filed: `mEsdeDlThread` is joined only by `esdeDlTick()` while the
menu renders and never joined/detached in `~NanoMenu`, so exit/hand-off with
a worker in flight hits a joinable `std::thread` → `std::terminate`. The
concrete trigger in this TU: open the downloader (fetch starts) or start an
install, close the menu, launch a game/app before it finishes — or after it
finishes but before reopening the menu, since tick only runs while the menu
is active/closing. The worker captures `this` (`:1019`, `:1071`);
`~NanoMenu` detaches the Wi-Fi/net/BT threads for exactly this reason and
omits this one. Fix: shared worker state (not `this` capture) plus
cancel/detach in the destructor, as the other workers do.

## Medium

### 4. Downloads untimed-out and uncancellable as root (extension of nanosvg no-cap)

The missing byte cap is already filed. New here: `esdeDlOps:956` sets
`req.timeoutSec=0` and passes no cancel and no progress callback, though the
Http seam offers all three. A stalled server wedges `mEsdeDlInstalling`
forever (closing the menu does not stop it), blocking all future installs;
the progress bar sits at its initial value for the whole download. The repo
URL comes from the fetched list unvalidated beyond the seam's http/https
allowlist, so an `http://` downgrade or arbitrary-host zip is installed and
later parsed as root with no integrity check; the list itself is then
`readWhole` into memory and parsed. Fix: byte caps (list small, zip
generous), a stall/total timeout, cancel on menu close/shutdown, wire http
progress to the bar, require https for repo URLs.

### 5. Per-frame recomputation in menu/info render

`esdeDrawMenuBackdrop:550` calls `captureGlass` (full-framebuffer copy + blur
chain; `NanoMenuRender.cpp` notes ~20 ms tile resolve) *every frame*, though
its own comment says ES-DE snapshots once on menu-open — the disc picker
comment at `:813` even calls out avoiding "the ES-DE menu's per-frame blur
capture". Root render also rebuilds all five option lists with string copies
+ UTF-8 upper-casing per frame (`esdeMenuOptionCtx` from `:700`), and
`esdeMenuPlatformLabel:482` calls `esdeRebuildSysList()` — allocation + sort
of all systems — per frame for one label. `drawEsdeInfoPanel:1311` re-wraps
the full synopsis per frame (`wrapTextToWidth` measures a growing trial
string per word, so long descriptions are quadratic), rebuilds
rows/`mEsdeInfoLines`, and re-measures/truncates the location line. Normal
content hides this; a long gamelist synopsis or many systems makes the
menu/info visibly jank and burn battery. Fix: snapshot the backdrop on open;
cache option lists/platform label/info layout keyed by their inputs.

### 6. Media viewer decode (extension of scraper #3)

Already filed: `renderEsdeViewer:1183` uses `scraperDecodeTex`, whose CPU
half does `stbi_load` at native resolution before downscaling — `maxDim`
bounds only the output, so a highly-compressible huge image in
`downloaded_media` allocates gigabytes as root inside render, bypassing the
async art worker that exists precisely to avoid this. Noted here only
because this TU is the call site; the fix (dimension pre-check with a pixel
cap, and/or route through the async decode worker) belongs with the filed
finding.

### 7. Option rows misreport state and silently drop choices

- `esdeMenuOptionCtx:153` returns index 0 when the stored prop is not among
  the options (e.g. a variant from a previously selected theme). The row
  displays the first option as current, the picker opens on it, and
  Right-cycle jumps to the second — the first option is unreachable by
  cycling until wrap-around.
- `esdeMenuApplyOption:264` ignores `property_set`'s result (extension of
  the filed 91-char/false-success class). Values ≥92 bytes (long theme-dir
  or variant names from a card) or with rejected characters fail on both
  Android and the Linux shim, yet it still force-reloads and kicks the user
  out of the gamelist to the system view, choice unapplied, no message.
- The OA-37 grey-out (`:160`) only covers a *missing* set. A set that exists
  but fails to load falls back to the default doc with `mEsdeMissingSet`
  empty, so variant/colour/font rows stay enabled showing the *default's*
  options and write props against the broken set. Relatedly, enumeration
  lists dirs whose `capabilities.xml` is invalid/empty (`caps.valid` never
  checked) as selectable themes.

### 8. Input during menu fade-out still acts on the menu

Callers route Back/Up/Down/Left/Right to the menu while `mEsdeMenuClosing`
(`NanoMenuInput.cpp`, `NanoMenuXmb.cpp`), but Select only when active. So
L/R pressed just after closing (intending home navigation) cycles/applies a
theme option; B on a picker pops to the root page mid-fade; a quick
double-Start does not reopen. Gate cycle/move/back on `mEsdeMenuActive` like
select, or reopen on Start while closing.

### 9. Android-Games leak on Linux

Y in Applications (`esdeMenuToggleAndroidGame:411`, help prompt `:925`) is
ungated by platform; on Linux, where Applications lists ports/apps, it calls
`androidGameToggle`, which writes `/storage/emulated/0/ROMs/androidgames/*.app`
and shells `am broadcast …` (`NanoMenuXmb.cpp`). Either gate it behind a
capability or give it the Linux ports-folder behaviour its label promises.
This is the `[core]`-in-form, Android-in-content pattern again: the row is
capability-gated, the action inside it is not.

## Medium-low / low

- **Downloader list/installed state is write-once.** Fetch only happens when
  the list is empty (`:321`), so list updates never appear without a
  restart; the empty-list footer says "Press A to fetch the theme list"
  (`:783`) but A on an empty list does nothing (back out and re-enter is the
  retry). `installed` flags refresh only after a worker finishes, so a set
  installed/removed externally shows stale state — stale-installed also
  means no reinstall/update path at all (`:366` skips installed entries),
  and install replaces the old set after validating only `capabilities.xml`
  presence (`NanoEsdeThemeDownload.h:280-291`), so a broken archive destroys
  a working set that then cannot be reinstalled from the UI.
- **Latent enum/row-order trap.** `kEsdeMenuRows` order is THEME, VARIANT,
  COLOR, **FONT, ASPECT** (`:60`); `EsdeMenuPage` is THEME, VARIANT, COLOR,
  **ASPECT, FONT** (`NanoMenu.h`). Harmless today only because picker
  prop/title are stored separately and nothing tests
  `ESDE_PG_FONT`/`ESDE_PG_ASPECT` — the first such test will be wrong. Align
  the orders and static-assert the mapping.
- **Duplicated guard** in `esdeMenuCycle:297`: the
  `mEsdeMenuSel >= kEsdeRowPlatform` return appears twice verbatim —
  harmless, but a sign the row-offset logic is edited by copy.
- **`minima.bg` hex parse** (`:92`, sibling of minima #9): `strlen>=6 &&
  sscanf("%2x%2x%2x")==3` still accepts partial/signed hex (e.g. `-1` fields,
  trailing junk); cosmetic and GL-clamped, noted for completeness.

## Refactors, in leverage order

1. **Downloader worker ownership**: shared state object (not `this`), clear
   `Done` on start / generation counter, tick refuses to join a running
   worker, cancel+detach in `~NanoMenu`, timeout/caps/https in `esdeDlOps`.
   Closes findings 1, 3, 4.
2. **Bounded, cached enumeration**: size/count caps + regular-file check in
   `parseCapabilities`, cache `mEsdeInstalled` keyed by root dir signatures,
   check `caps.valid`. Closes 2 and part of 7.
3. **One theme-roots table** shared by picker, downloader and loader.
4. **Snapshot-on-open backdrop + cached render inputs** (option lists,
   platform label, info layout). Closes 5.
5. **Row descriptor table** for the root page (kind, label, prop, action)
   replacing table-plus-offsets; align `EsdeMenuPage` order and
   static-assert. Closes the latent trap and the five-site insert hazard.
6. **Shared panel painter** for menu/disc/info (geometry, separators, scroll
   indicators, title shrink), ending the three-way drift.
7. **Honest option state**: unknown current value shown as such (not index
   0), `property_set` result surfaced, broken-set rows greyed like missing.
   Closes 7.
8. **Capability-gate the Applications Y action** (or Linux behaviour), and
   gate fade-out input. Closes 8, 9.

## Checked and cleared

Archive extraction confinement (absolute/`..`/symlink entries skipped,
`O_NOFOLLOW`, declared-size and free-space checks — `NanoArchive.h/.cpp`);
`reponame` validation in both `parseList` and `install`; Http seam
scheme/length allowlist and TLS verification on Linux; bounds checks in
select/move/touch handlers and picker/apps/downloader rendering;
scroll-window math including 0-row pages; rating-star parsing clamps;
UTF-8-safe location truncation; volume keys handled before
`esdeOverlayKey` consumes keys; touch zones registered only while active;
`esdeDataDir()` is a static prop read, safe from the fetch worker;
`mEsdeDlError` reads in render are in practice ordered by the
fetching/installing flag stores (fragile and undocumented — the mutex comment
claims it guards only the list — but not a live race); disc-picker row bounds
and first-row computation.

## Gaps

No device/host run; dual-panel secondary pass (`renderEsdeSecondary`) not
fully traced, so whether menu/viewer/info touch zones or animation can
double-register beside a monitor is unverified. Watchdog timeout and
tinyxml2 FIFO behaviour taken from comments/source, not measured.
`/data/local/tmp/esde_dl.log` append-as-root symlink exposure depends on
Linux `/data` layout/permissions not verified here. `AImageDecoder` fallback
(`esdeDecodeImageTex`) dimension caps not checked. Property-observer side
effects of the `persist.*` writes (other processes reacting mid-apply) not
traced. Dedupe by prior report text.
