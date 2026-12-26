# Adversarial review: `nano/platform/linux/display/Display.h`

Queue base `373eaef6` (397 lines, review #445). At `linux-next`
tip `ee99a5853` the target changed +6/−9: `disableOverlayPlanes()`
leaves the `Kms` vtable (and the release comment), and
`kAccelTurnKey` moves to a shared `AccelKey.h`. No finding below
is touched by that delta; all stand at tip (verified by diff).
Review only — no fixes, no merges.

Deduped against prior PR #160 reviews: `Display.cpp` (splash/output
latches, process globals, colour pending/file, backlight copy,
fire-and-forget properties, matrix rebuild, count-then-list
ioctls, `pickOutputMode` 0 Hz, locale, trimming, `writeCrtcColour`
success-without-property), `DisplayOverlayPlane.cpp`/`.h`
(`predictSize` fabricating `OutputMode` facts, its `Options`),
`display_test.cpp` (`homeScreen().overlay`, fake-KMS masking),
the Dual Screen module/test and SecondScreenSeam reviews, and
the Linux Settings review (hand-copied display keys, finding 6
there). Those are cited where they bound a finding, not re-filed;
the findings below are the header's own contracts.

Evidence: full read of the target, `Display.cpp`,
`DisplayKms.cpp`, `PanelOrientation.cpp`, the includers
(`Launcher.cpp`, `OverlayLayer.cpp`, `Power.cpp`,
`MonitorModesSeam.cpp`, `SecondScreenSeam.cpp`,
`LinuxPlatform.cpp`), `SecondScreen.cpp`'s picker use,
`libthimsy/include/thimsy/kms.h`, the session's
`core/DisplayRoute.h`/`core/DualScreen.h` key definitions, and
`display_test.cpp`'s `FakeKms` / `linuxplatform_test.cpp`'s
`NoKms`. Probe: the header compiled standalone against stub
`NanoDisplayColour.h`/`NanoPlatform.h`/`padd_protocol.h`
(extract removed after), confirming a `Kms` subclass that omits
`panelMain()` compiles and answers `""`, `LitCrtc{}` defaults
`panel=true`, an empty `ledBacklightDir` composes
`"/brightness"`, and `HomeScreen{shown,overlay,onOutput}` is
representable. No device/Nano run.

## Verdict

The seam's intent is right — `Kms` keeps EGL/libdrm out of
`Display.cpp`, the pickers are pure and shared, and the firmware
counterpart is a 28-line header doing exactly one job. This
header does five: the `Kms` vtable, the process-global free
functions, a 29-key cross-process registry, the pure
pickers/parsers, and the DRM-ioctl/colour helpers. Each audience
pays for all five, several contracts are stated only in the
implementation (or nowhere), and the one type that already has
a shared home — `IoctlFn` — is redefined here with a weaker
contract than libthimsy's.

## Medium

1. **`IoctlFn` is a second, weaker copy of libthimsy's seam.**
   Here (`:159`) it is a raw function pointer with no stated
   return/errno contract; `Display.cpp`'s `sysIoctl` and
   `DisplayKms.cpp`'s are bare `::ioctl`. libthimsy's
   `thimsy::kms::IoctlFn` (`libthimsy/include/thimsy/kms.h:39`)
   is a `std::function` documented "0 or −1 with errno set",
   and its `sysIoctl` retries EINTR/EAGAIN as libdrm does.
   So the session's card reads survive a signal interrupting an
   ioctl and Nano's do not: an EINTR in `findConnector`,
   `readPanelOrientation`, `readCrtcProps` or
   `writeCrtcColour` is indistinguishable from "no such
   connector/property" and feeds the one-shot latches the
   `Display.cpp` review filed. The two `IoctlFn` types are also
   not interchangeable, so a fake card written for one side
   cannot drive the other (`SecondScreenSeam.cpp` passes its
   own `sysIoctl` to `readPanelOrientation` while planning
   through libthimsy). Fix shape: alias or adopt
   `thimsy::kms::IoctlFn`/`sysIoctl`, as `connectorName`
   already forwards to libthimsy (`Display.cpp:773-775`).

2. **The `Kms` vtable reports almost nothing, and its two
   defaults fail silently.** Twelve of its methods return
   `void` (`earlySplash`, `finishGpu`, `setRotationDeg`,
   `setHomeTurnDeg`, `readPanelFlips`, `waitForFlips`,
   `rememberInstallMatrix`, `stop`, `useOutput`,
   `rebuildMatrix`, `lockRefresh`, `setFrameHook`); state is
   recovered by polling `active()`/`onOutput()`/`fd()`/
   `litCrtcs()` afterwards, with no stated ordering,
   preconditions, or fd ownership — `earlySplash(int fd)`
   (`:108`) does not say the callee owns the fd (the test
   asserts it, `display_test.cpp` "drmEarlySplash owns the
   fd"; `DrmKms` may also open card0 itself and substitute
   it). `panelMain()` is the one non-pure virtual, defaulting
   to `""` (`:127`): a binding that forgets it compiles and
   silently disables two-panel leasing (probe-confirmed;
   `NoKms` in `linuxplatform_test.cpp` already relies on the
   default). `LitCrtc::panel` defaults `true` (`:140`), so a
   binding that forgets to classify a monitor CRTC gets the
   panel's DC dim applied to it (`Display.cpp` `applyColour`:
   `cs.dim = c.panel ? dim : 1.0`). Degrees, Hz and timeout
   arguments are unbounded `int`/`uint32_t` with no range
   contract. Fix shape: results (or a state snapshot) from
   the mutating calls, `panelMain` pure, `panel` defaulting
   to the safe side or required at construction, and the fd
   ownership written at `:108`.

3. **One header, five audiences, and the key registry is why
   keys get hand-copied.** The 29 `constexpr` keys
   (`:224-359`) are a cross-process protocol — the session
   redefines the same strings in `core/DisplayRoute.h` and
   `core/DualScreen.h` because it cannot include a nano
   platform header — yet reading one key from here pulls in
   `NanoPlatform.h` (76 KB), `NanoDisplayColour.h` (14 KB)
   and `thimsy/padd_protocol.h` (18 KB, for the
   `kPowerStateKey` re-export at `:199`, which no includer
   uses through `display::`). `Power.cpp` includes all of it
   for `kBacklightKey` alone ("a constant only", its include
   comment); `Launcher.cpp`/`OverlayLayer.cpp` for keys only.
   The Settings review filed the resulting hand-copied
   literals; the cause is here: the canonical home for the
   protocol is the heaviest header in the area. Tip's move of
   `kAccelTurnKey` to `AccelKey.h` is the right shape applied
   to one key. Fix shape: a keys-only header (libthimsy,
   beside `padd_protocol.h`, so the session shares it too),
   with this header keeping the vtable and pickers.

4. **`Options` sentinels mean four different things, none
   stated.** `ioctl = nullptr` means "use `::ioctl`"
   (`:167`), while a null `IoctlFn` argument to
   `findConnector`/`readPanelOrientation`/`readCrtcProps`/
   `writeCrtcColour` means "fail". Empty `deviceJson` means
   env-or-default, empty `colourFile` means "disabled",
   empty `fbconRotatePath` means "no fbcon source", and
   empty `ledBacklightDir` composes `"/brightness"` for the
   `access(W_OK)` probe (probe-confirmed) — a stray file at
   the root would be driven as the panel backlight.
   `reacquireTimeoutMs` is unchecked; a negative value flows
   straight to `takeBack`. Production uses the defaults, so
   this is a trap for the next caller/test rather than a
   live bug — the same shape the overlay-plane header review
   filed for its `Options`, in the header that should have
   set the pattern. Fix shape: resolve and validate in
   `create()`, name the disabled state per field.

5. **The pure layer's stated contracts and its behaviour
   disagree in the small print.** The rotation parsers are
   documented "−1 when the text names no rotation"
   (`:201-207`), but `rotationFromSfOrientation` returns 0
   for any garbage (deliberately, per `Display.cpp:710-717`;
   `publish()` relies on it) — a caller trusting the header
   cannot distinguish "ORIENTATION_0" from "sideways".
   `pickRotation`'s `source` out-param is nullable in fact
   (`SecondScreen.cpp:166` passes `nullptr`) but not in the
   header, and its three `std::function` sources must be
   callable or the call throws `bad_function_call` out of a
   splash path; neither is stated. `lockedRefreshHz` caps
   at 1000 Hz undocumented (`Display.cpp:853-857`), so a
   stored 1001+ silently unlocks. `panelMountTurn` answers 0
   for everything but exactly `"180"` — `"270"` from a
   future device.json is silently "not turned" rather than
   an error the way `panelMainPort`'s −1 is. (Trimming
   inconsistency across these parsers is the `Display.cpp`
   review's finding 15, not re-filed.)

6. **Snapshots that are not snapshots.** `homeScreen()`
   returns four plain fields (`:192-198`) read sequentially
   from non-atomic state; the header says "on the render
   thread" for it and `followRoute()`, but `routePending()`
   and `publishPanelMainNow()` carry no thread contract at
   all, and `Kms`'s const queries (`active`, `onOutput`,
   `panelMain`, `fd`, `litCrtcs`) are const in signature
   only — `DrmKms::panelMain` reads three globals,
   `FakeKms::onOutput` mutates its recorder. `fd()` and
   `litCrtcs()` are separate calls with no consistency
   guarantee; `colourAfterSplash`/`offered`/`applyColour`
   call them in sequence and assume one card state. Which
   `HomeScreen` fields are meaningful when `shown` is false
   (stale `onOutput`, `splashes` from a previous home) is
   unstated; `SecondScreenSeam::poll` happens to check
   `overlay` first. The globals' lifetime half is the
   `Display.cpp` review's finding 4; this is the header
   never stating the thread/validity contract its callers
   already depend on.

## Medium-low / low

7. **`pickOutputMode`'s −1 has three caller meanings.** The
   header frames it splash-specifically ("the splash then
   takes the preferred mode", `:292-293`). `SecondScreen.cpp`
   `pickMode` treats −1 as fatal ("no mode that fits"), so a
   second screen on a >1080p-only monitor never lights even
   though the home shows that monitor at its preferred mode;
   the overlay's `predictSize` falls back to mode 0 (filed
   in its review). A shared picker needs one documented −1
   policy, or a variant that takes the fallback.

8. **Duplicated names for shared things.** `connectorTypeName`
   /`connectorName` (`:259-261`) re-export libthimsy's under
   `nanolinux::display::`, so the same function has two
   spellings in one process and grep finds half the callers
   under each. `kPowerStateKey` is re-exported from
   `thimsy::padd` (`:199`) though nothing reads it as
   `display::kPowerStateKey`. `create()` returning `nullptr`
   for a null `Kms` is undocumented (`:174`;
   `LinuxPlatform.cpp:44` assigns unchecked, the launcher
   tolerates a null display, `MonitorModesSeam` checks —
   the contract lives in three callers). `CrtcProps` allows
   `gammaProp != 0` with `lutSize` 0/1, which `colour()`
   passes through and `planFor`/`writeCrtcColour` then
   disagree about (probe-confirmed representable;
   `readCrtcProps` never produces it).

## Checked / cleared

- The header itself needs no EGL/libdrm, as claimed (`:85-87`):
  it compiles standalone (probe, with stub dependencies).
- Key values match the session's definitions as read
  (`output`, `shown`, `panel_notice`, `main_now`,
  `persist…main`, `second`, `panel_main`); no drift found
  today — finding 3 is that nothing would catch it.
- `createKms()`/`create()` ownership is `unique_ptr` end to
  end; `Kms` has a virtual destructor.
- Rotation source ordering in the header comment matches
  `pickRotation`'s implementation (lazy reads filed as
  cleared in the `Display.cpp` review).

## Refactors, in leverage order

1. Adopt libthimsy's `IoctlFn`/`sysIoctl` (EINTR-safe, one
   fake-card type) — finding 1.
2. Split the keys into a shared keys-only header the session
   also includes; drop the `padd_protocol.h` re-export —
   findings 3, 8.
3. Make `Kms` report state: pure `panelMain`, safe
   `LitCrtc` construction, fd ownership and thread/validity
   contracts written down — findings 2, 6.
4. Resolve/validate `Options` in `create()` — finding 4.
5. Align the pure layer's contracts with its behaviour
   (Sf −1 or documented 0, nullable `source`, callable
   sources, refresh cap, mount-turn error) and give
   `pickOutputMode`'s −1 one policy — findings 5, 7.

## Gaps

- No device, card, Nano or overlay run; EINTR reachability,
  rescan-hook threading and master behaviour are from the
  code and kernel contracts as read.
- The probe used stub dependency headers, so it proves the
  header's own defaults/representability, not a production
  compile; `display_test.cpp` was read, not built (its
  coverage is the earlier review's subject).
- Whether any includer outside `nano/` (installer, tools)
  reads these keys was checked by grep at base only for
  `nano/`, `linux/` and `libthimsy/`.
- Tip delta verified by diff, not by building at tip.
