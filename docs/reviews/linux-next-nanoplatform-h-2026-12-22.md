# Adversarial review: `nano/NanoPlatform.h`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,133 lines). Current linux-next
`5567085d` changes it +21/−7: three added methods
(`Power::powerActionClosesGame`, `Boot::quickResumeStarting`,
`Emulators::choicesReady`) and two comment corrections; no finding
below is fixed by it, and the added methods follow the same patterns
(one default-virtual silent-false, two pure virtuals). PR #164
(`af0ddc04`) touches it comment-only (+6/−6, DraStic mentions), so
every finding survives #164.

Deduped against PR #160: the Audio seam's missing `pause()`
quiescence guarantee (NanoAudio finding 2), the unauthenticated
same-uid session critical, Network.cpp's Just-Works downgrade and
stale-ready findings, NanoMenuSettings' bridge field injection, and
the OverlayPause identity findings are cited, not re-raised. What
follows is the seam itself: where the three implementations
(firmware, Linux, host) diverge from the contracts this header
states, and where the header's shape makes that divergence
invisible to shared code.

Evidence: static review of the header against all three
implementations and the shared call sites at base. No code executed,
no device run.

## Architecture verdict

The seam's intent is right and unusually well documented: 14
interfaces, 113 pure virtuals, each method's comment naming its
call site, thread, blocking bound and per-platform behaviour, a
ratchet keeping non-installing binaries out, and a capability
registry whose addition is compiler-forced on two platforms. It is
also one 1,133-line header included by 133 files, so every
interface edit recompiles most of Nano, and its contracts are
prose: return-value meanings, fail-open vs fail-closed, blocking
bounds and snapshot-vs-live are stated per method but nothing
checks an implementation against them. The audit below found the
predictable result — each platform honours a slightly different
contract, and shared code, written against the header, cannot tell.
The recurring classes: success booleans that mean "sent", "queued"
or "bridge was up" rather than "done"; void methods whose failure
is silent by construction; and state that is live on one platform
and a construction-time snapshot on another.

## Medium-high

### 1. Linux GamePause drops pause/resume/close silently; "blocking" calls neither block nor confirm

The header promises pause/resume "carried out in order"
(`:960-968`), `abandon`/`resumeKept` blocking until done
(`:985-1006`) and `closeGame` blocking "until it is sent"
(`:1032-1034`). Linux sends one non-blocking packet and drops it on
`EAGAIN` or an absent stage (`platform/linux/GamePause.cpp:67-85`):
a dropped pause leaves `paused_=false` and the gate open with no
retry (`:213-221`), a second pause for a different game while held
is ignored (`:215`), `resumeKept()` is just non-blocking `resume()`
(`platform/linux/GamePause.h:115`), `stopping()` clears state
before the game is gone (`.h:114`), and a dropped `close now`
returns with the game unkilled (`GamePause.cpp:269-283`).
`letRun`/`waitSent` always return true (`.h:116-117`) even when
the pause they wait for was dropped. The firmware analogue ignores
`postAndWait` timeouts in `abandon`/`resumeKept`/`closeGame`
(`platform/firmware/GamePause.cpp:318-340`), and its `held()`
does not count a queued-but-not-run pause (`:312-317`), contra
`:973-977`. Shared overlay code reasons from these answers; a
dropped pause is indistinguishable from a held game.

### 2. Firmware radio actions trust a fire-and-forget bridge; shell quoting is per-method luck

`nanoNetBridgeCmd` "returns true whenever the bridge is up, never
confirming the op" (`platform/firmware/SystemActions.cpp:52-58`),
yet Wi-Fi/Bluetooth enable and Bluetooth connect use it as success
and skip the shell fallback (`:45-49,68-72,87-93`); same pattern
in `setBtRadio`/`startWifiScan` (`platform/firmware/Network.cpp:626-628,860-867`).
A silent no-op is exactly the failure the forget path was rewritten
to avoid. The fallback Bluetooth connect bounces the whole radio,
dropping other devices, contra "reconnects a bonded device"
(`:388-389`). Firmware `setTimeZone` is unquoted shell
(`SystemActions.cpp:101-105`) where Linux validates
(`platform/linux/actions/SystemActions.cpp:198-220`); firmware
`setTimeFormat`'s detached threads can reorder 12→24
(`SystemActions.cpp:96-99`) and Linux's is a dead no-op
(`actions/SystemActions.cpp:195`), contra `:390-392`. The seam
returns void for all of these (`:383-393`), so no caller can
detect any of it; the contract "the state they change is read back
by the callers' own polls" (`:375-376`) is the only safety net,
and for time format there is no poll.

### 3. Linux SystemActions are async and optimistic; a failed enable cannot be retried

Linux writes the persist key immediately and queues the script on
one worker (`platform/linux/actions/SystemActions.cpp:169-185,225-254`),
so `forgetWifiNetwork` can sit behind a 35 s radio script, and a
Wi-Fi script failure leaves `persist.thimsy.wifi.enabled=1`
(`:256-262`) — unlike the Bluetooth-none path, which reverts
(`:129-135`). `Settings::write` for `wifi_on`/`bluetooth_on` then
short-circuits "already that state → true" without re-running the
script (`platform/linux/Settings.cpp:669-687`), so rewriting the
same value cannot recover a failed enable. Linux radio setting
reads are switch state, not live radio (`Settings.cpp:315-322,616-617`).
The header allows blocking (`:375-376`); the async-optimistic
choice is invisible in it.

### 4. Linux Display's panel-notice ask is a stale per-process snapshot

The header's firmware contract is that home and overlay read the
same property back so neither undoes the other's ask, and Linux
"keeps the ask in the process and in
`sys.thimsy.display.panel_notice`, which a Nano started again reads
back" (`:92-99`). Linux `panelAskedForNotice()` returns cached
`panelAsked_` (`platform/linux/display/Display.cpp:333`),
refreshed only on non-overlay `startScanout` (`:241`); the overlay
start never reads it (`:223-229`). Worse,
`askPanelForNotice(false)` early-returns when the cache is already
false without clearing the property (`:366-370`) — an ask made by
the other instance can never be given back by this one, so the
session keeps restarting Nano onto the panel. Firmware is live
(`platform/firmware/Display.cpp:92-100`, though its
`property_set` failure is ignored); the host is in-process only
(`platform/host/FakeDisplay.cpp:110-119`), so host scenarios
cannot express the two-instance case.

### 5. Firmware Settings violates the return contract outright

Header: an unsupported write "does nothing (logged once per
setting) and returns false; false too when the store refused the
value" (`:825-827`), and `supports` means the platform keeps or
provides the key (`:819-822`). Firmware `supports()` is true even
for `kNone`/empty key, and `write()` always returns true, ignoring
`property_set`/`system()` failure and no-oping empty/`kNone`
(`platform/firmware/Settings.cpp:77-96,146-158`). Its read
truncates at 255 chars and maps stored-empty/`"null"` to the
default (`:59-70`); the host also maps stored-empty to default
(`platform/host/FakeSettings.cpp:97-100`), so a setting
deliberately stored empty is indistinguishable from absent on two
platforms and present on Linux. Linux is the faithful one
(`platform/linux/Settings.cpp:628-654`), except its fragment
gates use a second private `Capabilities` snapshot and a cached
`shaders_` bool (`:609-614`) that can disagree with
`Platform::has()`.

### 6. Network success meanings diverge and fail open

- Firmware `forgetFailedJoin` returns true regardless of the
  forget command's result (`platform/firmware/Network.cpp:699-707`)
  vs "true when it was forgotten" (`:497-501`); the host returns
  true even if the id does not exist
  (`platform/host/FakeNetwork.cpp:175-183`). Linux checks properly
  (`platform/linux/actions/Network.cpp:751-771`), though a
  SAVE_CONFIG failure still returns true (`:761-764`).
- Firmware `joinWifi` returns true (refused) only if the output
  literally contains "Connection failed"; timeout, empty output or
  any other refusal returns false, i.e. "not refused"
  (`Network.cpp:669-674`) vs `:478-485`. The inverted return
  (true = refused, `:478-479`) is itself a trap the one caller
  happens to name `cmdFailed`. Invalid `security` defaults to open
  and still appends the password on firmware (`:650-662`) and
  Linux (`actions/Network.cpp:698-700`): a caller bug or a new
  security value silently joins an open network with the key sent.
- Linux `join()` ignores `SELECT_NETWORK` and `SAVE_CONFIG`
  failure and returns success (`actions/Network.cpp:710-722`), and
  re-joining an existing network with a different security type
  never clears the old `psk`/`wep_key0`/`sae_password`/
  `ieee80211w` fields (`:674-709`) — stale credentials and
  security settings survive a downgrade.
- Firmware `connectSavedWifi`/`pairBt`/`unpairBt`/`btWiz*` accept
  the substring `"OK"` anywhere in the output
  (`Network.cpp:631-642,824-843,878-919`), and MAC/PIN are
  concatenated unquoted into shell (`:826,837,879-880,898,905-918`),
  unlike `joinWifi`'s `shellQuote` (`:658-662`). Linux validates
  MAC/PIN and uses argv (`actions/Network.cpp:833-838,863-885`).
  The seam takes these as plain strings (`:388-389`, `:552-558`)
  with no stated validation duty, so each platform invented its
  own.
- Host `wifiNetState().everConnected = !wrongKey`
  (`FakeNetwork.cpp:163-172`): a saved network that never
  connected counts as ever-connected, defeating the
  forget-after-failed-join path in host scenarios.
- Firmware `btListState()` trusts `settings get global
  bluetooth_on` (`Network.cpp:800-813`) that its own `pollState`
  calls unreliable (`:581-587`); `bondedBt()` auto-enables the
  adapter as a query side effect (`:852-857`). Linux `bondedBt()`
  returns paired devices regardless of radio state
  (`actions/Network.cpp:840-842`); the host likewise
  (`FakeNetwork.cpp:255-258`). A query that changes state, and a
  list whose meaning depends on platform, behind one name.

## Medium

### 7. Power read-backs lie in different directions

Firmware `mirrorBrightness` has a lost wakeup: a level queued
between the worker's last exchange and `sRunning=false` is
stranded until a later call, and `sPushed` is set before `system()`
so a failed push suppresses retry of the same level
(`platform/firmware/Power.cpp:243-264`) vs "the latest level
only" (`:297-300`). Firmware `setBrightnessViaHal` returns true if
any backlight light exists, ignoring `getLights`/`setLightState`
status, and packs the level as 0–255 ARGB (`Power.cpp:224-241`)
vs "level in the panel's node range… false when it was not
reached" (`:292-295`). Linux `setBrightnessViaHal` always returns
false but publishes the DC-dimming key as a side effect, with
`rangeMax_` cached forever and unsynchronised
(`platform/linux/Power.cpp:142-150,198-202`) — a false that did
something. Host `mirrorBrightness` records but `savedBrightness()`
always returns -1 (`platform/host/FakePower.cpp:66-79`), so the
mirror/read-back pair cannot be scenario-tested. Firmware
`readBattery` overwrites `charging` with sysfs `c2=false` even
when the status was unreadable (`Power.cpp:203-204`), contra "a
value no source can give is left as it was" (`:287-290`);
`supplies()` marks garbage capacity known and unclamped
(`:291-294`). Linux `takePowerHold` coalesces multiple bumps
between polls into one and ignores same-value rewrites
(`platform/linux/SessionKeyWatch.h:52-63`) vs "reports each new
count once" (`:358-360`).

### 8. ExternalPads fails open on Linux and host

Header: `available()` means the service lists pads and takes
requests, `list()` is lowest-player-first, `assign` is false when
the request could not be sent (`:1084-1090`). Linux `available()`
is unconditionally true, `list()` is parse order (unsorted) with
the name looked up by player key rather than pad id, and `assign`
returns true once the store key is written even if padd is absent
or dead, with no id/player validation
(`platform/linux/ExternalPads.cpp:48-79`). The host's
`available()` is true, its list always empty and `assign` always
true (`platform/host/FakeExternalPads.cpp:35-40`) — the header
only promises "lists nothing and records" (`:1070-1071`), so the
UI shows an available-but-empty section in host scenarios, unlike
the firmware's honest false/empty/false
(`platform/firmware/ExternalPads.cpp:43-45`).

### 9. Volumes: present/absent/rawRoot are three different predicates

Linux/host `present` requires mounted-and-in-use while `absent`
is false for "checking", so neither holds
(`platform/linux/Volumes.cpp:141-158`,
`platform/host/FakeVolumes.cpp:58-66`) vs the header's
folder-existence definitions (`:244-248`). Linux `rawRoot`
returns the listed path even when ejected, checking or not mounted
(`Volumes.cpp:172-176`); the host is the same
(`FakeVolumes.cpp:80-83`) and the firmware constructs it
unconditionally (`platform/firmware/Volumes.cpp:110`) — a path
that may not exist, returned as if it were the mount. The Linux
list is a snapshot re-read only when the serial-key observer
fires; a missed bump is stale forever, and a read failure clears
the list fail-closed and retries on every call under the mutex
(`Volumes.cpp:240-259`). Linux `writableFolders` ignores
`v.readOnly` (`:160-168`) unlike `cardRoot` (`:120-124`), so a
read-only volume can be offered as a writable ES-DE home.
Firmware `directMountOk` does not check the volume is actually
mounted, only gid/mode/SELinux (`Volumes.cpp:150-154`).

### 10. Launcher state meanings: queued vs started, stale definitions, every process an "emulator"

Linux `launch()` true means queued, not started — the header
half-admits this (`:158-162`) — and `childRunning()` stays false
until `startQueued`, so a caller reading `:163-166` literally sees
no child after a successful launch
(`platform/linux/Launcher.cpp:487-514,628-631`). Linux
`runningEmulators()` trusts `sys.thimsy.game.definition` plus
`/proc/<pid>` existence without verifying the executable matches,
so PID reuse with a stale definition reports an emulator running
and settings writers stand down (`:1559-1586`); the header also
says "RetroArch only today" (`:176-177`) but the implementation
maps all definitions. Firmware `runningEmulators()` returns
every process's package, not just emulators
(`platform/firmware/Launcher.cpp:61-75,105`) — membership tests
work, but the set's size and contents are not what the name says,
and the scan reads every `/proc/*/cmdline` under a contract that
says "never blocks" (`:169-170`). The host drops a child past its
scripted end from `runningEmulators` before `pollChild` reports
it (`platform/host/FakeLauncher.cpp:197-204`) vs `:180-182`,
while `childRunning` keeps it (`:154-157`).

### 11. Audio: start/pause/negotiated-format guarantees differ per platform

Beyond the already-raised missing `pause()` quiescence guarantee:
Linux/host `pause()` waits until no Fill is running while the
firmware's `requestPause` is async
(`platform/linux/AudioPull.cpp:71-78`,
`platform/host/FakeAudio.cpp:88-93`,
`platform/firmware/Audio.cpp:61-63`), so shared code can rely on
neither. Linux `start()` sets a flag and returns true even if the
sink is dead or the card changed, the disconnect arriving later
(`AudioPull.cpp:63-69`) vs "true when the output accepted the
start" (`:209`); its destructor joins the thread, so a hung ALSA
write or Fill blocks destruction (`:54-61`,
`platform/linux/AudioAlsa.cpp:166-187`) under a contract that says
only "destroying it stops and closes it" (`:204-205`). Linux/host
`sampleRate()`/`channelCount()` echo the request
(`AudioPull.cpp:80-81`, `FakeAudio.cpp:95-96`) vs "what the output
agreed to" (`:211`) — justified for ALSA soft-resample
(`AudioAlsa.cpp:21-23,154-156`) but not stated in the header, so a
caller checking for a renegotiated format is checking nothing on
two platforms. The firmware dereferences possibly-empty
`Fill`/`OnDisconnect` (`Audio.cpp:91-99`) where Linux/host guard,
and its builder-creation failure returns null without the
promised log under `format.name` (`Audio.cpp:80` vs `:226-227`).
`AudioFormat::name` is a borrowed `const char*` (`:199`) with no
stated lifetime.

### 12. Capabilities are a construction-time snapshot on Linux; two header claims are stale

Fixed conditions (marker, device flag/count, shaders, memory,
hook action) are evaluated once in the constructor; only runtime
keys are live via observers
(`platform/linux/Capabilities.cpp:268-309`). A marker installed
or a device key arriving after `createPlatform()` is invisible
until Nano restarts, while a runtime key flips live — the header
states neither (`:659-668`). `ControlCenter` is now gated like
`DualStack` (`Capabilities.cpp:181`) contra the header's "Linux:
not yet" (`:778-782`), and `ShaderStatusEveryCustomType` is always
true even when the shader runner is absent (`:130`), so the
Custom Shader row can show a status nothing publishes. The
registry mechanics themselves are strong: adding a `Cap` breaks
the firmware switch and the Linux rule table at compile time, and
`Cap::Count`/out-of-range answer false on all three platforms.

### 13. Blocking bounds are exceeded on the render and input threads

Header: `wifiRadioEnabled`/`wifiAddresses`/`wifiMacAndIp` run on
the render thread and `unpairBt` on input handling, "every
platform bounds those to a few seconds" (`:409-412`);
`wifiConnectedSsidNow` is bounded to about 2 s (`:502-504`).
Firmware `wifiAddresses` is up to three sequential 3 s commands
(`platform/firmware/Network.cpp:734-748`), `wifiMacAndIp` two
(`:751-762`), and `unpairBt` 20 s (`:835-843`) — on the input
thread. Linux's wpa reply deadline is 3 s
(`platform/linux/actions/Network.h:101`), so
`wifiConnectedSsidNow`/`wifiRadioEnabled` can block 3 s
(`actions/Network.cpp:773-787`), and `pollState`'s Bluetooth side
is `powered()` plus a per-device `info`, each up to 3 s
(`:523-532,1157-1203`). Linux `autoEnableWifi()` is a no-op
relying on a boot script/key (`:492-494`) vs `:451-452`. The
bounds live in comments; nothing enforces or tests them.

### 14. InputPolicy silence is fail-open, and grab failure is silent

Linux `silenceGamePad(true)` returns void with the lease possibly
not taken; retry happens only via `readStandby()`
(`platform/linux/InputPolicy.cpp:130-139,239-262`), so
menu-up-while-the-game-keeps-the-pad is possible with no signal
to the caller — the implementation comment acknowledges this.
Firmware/host `deviceOpened` log an `EVIOCGRAB` failure but return
void; the caller proceeds believing input is silenced
(`platform/firmware/InputPolicy.cpp:45-79`,
`platform/host/FakeInput.cpp:51-59`). Both are void methods
(`:578`, `:583`) whose whole purpose is a guarantee they cannot
report failing.

### 15. Emulators: catalog meaning, load-once caching, host cannot script browsers

Linux `catalogAppReady` is `inPackageList || appInstalled`
(`platform/linux/Emulators.cpp:179-181`) vs the header's "its
runnable definitions answer instead" (`:903-904`) — a stale true
from the caller marks a non-runnable app ready; the host has the
same OR behind a config flag
(`platform/host/FakeEmulators.cpp:48-50`). Linux definitions load
once per process, `imageDefaults()` caches after first read, and
device facts snapshot at construction
(`Emulators.cpp:151-160,185-196,564-588`), so definitions or
cores installed later are invisible until restart; the header
states no freshness contract (`:832-834`). Firmware
`appInstalled` fails open on an unreadable package list
(`platform/firmware/Emulators.cpp:86-87`) — documented at
`:901-903`, and `catalogAppReady` correctly uses the list alone —
but the seam's other installed checks fail closed, so "installed"
means three things. Host and firmware rely on the default-virtual
`listsBrowsers=false`/`browsers=nullopt` (`:940-942`); the host
therefore cannot script the Linux browser path at all
(`FakeEmulators.cpp:35-65`).

### 16. Boot quick-resume edges

Linux `quickResumeReady("/storage/<id>")` with no trailing slash
returns true without checking the volume
(`platform/linux/Boot.cpp:63-75`); the host's `quickResumeReady`
is always true even in Linux-QR mode
(`platform/host/FakeBoot.cpp:106-110`), so the storage gate
cannot be scenario-tested. Firmware trusts the DE cache file over
the persist property without cross-checking once properties are
ready, and a missing `skip_nano` defaults to the boot animation
(`platform/firmware/Boot.cpp:84-124`); its `quickResumeReady`
ignores the `rom` argument (`:224-226`). `handOverBootScreen`
either exits the process or returns depending on platform
(`:616-621`) — stated, but a caller cannot tell from the type,
and the Linux log-and-return path means a future shared caller
that assumes exit continues with the early fd still held.

### 17. Platform nullability and mutability are by convention

The header says every member is never null once `createPlatform()`
returns and call sites use them untested (`:1094-1113`; `volumes`
at `:1103` does not even carry the comment). `install()` aborts
only on a null platform or double install; it never validates the
members (`nano/NanoPlatform.cpp:41-49`), and the firmware/Linux
`createPlatform()` return the platform unconditionally
(`platform/firmware/Platform.cpp:42-60`,
`platform/linux/LinuxPlatform.cpp:41-74`). Today every factory
`new`s its object, but the host's `createFakeDisplay` can return
null (`platform/host/FakeDisplay.cpp:130-133`) and Linux display
creation returns null on a null KMS
(`platform/linux/display/Display.cpp:1030-1033`), wired in with no
check — the first symptom would be a null dereference at a call
site that was told not to test. The members are also public
mutable `unique_ptr`s and `get()` returns a mutable reference
(`:1096-1113`, `:1130`), so any of the 133 includers can reset or
replace a service at runtime, racing every other thread; the
"never destroyed, reference stays valid" promise (`:31-34`) rests
on nobody doing so. Cross-service raw pointers compound it: Linux
settings holds `actions`, pause captures `caps`, the launcher
holds `display` (`LinuxPlatform.cpp:41-74`), safe only because
the platform is leaked and member order happens to destroy in a
safe sequence if it ever were destroyed.

### 18. Dead and default-virtual surface

`Launcher::nanoExitsOnLaunch` (`:148-154`) is read by no
production code — its own comment says "Nothing reads it yet" —
yet all three platforms and two test doubles implement it.
`Network::checkWifiJoin` (`:488-491`) is kept "for the platforms'
tests" after its caller was replaced; three implementations of a
dead method are three places for the join semantics to drift from
`wifiNetState`. Seven methods are default-virtual silent-false
(`Power::takePowerHold`/`shutdownStarted` `:361,366`,
`Emulators::listsBrowsers`/`browsers` `:940-942`,
`GamePause::park`/`parks`/`turnLive` `:1041,1046,1057`): intended
for the firmware, but a new platform, or a host fake that forgets
one, silently disables the feature instead of failing to compile
— the opposite of the pure-virtual discipline everywhere else,
and of the `Cap` registry's compiler forcing. The tip's
`powerActionClosesGame` adds an eighth. Stringly-typed seams
throughout: `powerAction(const char*)` (`:310`) with unknown
actions unspecified, `btWizPair`'s `"--ask"` sentinel (`:552`),
`security` as a bare int (`:417`), `LaunchRequest::trigger` as a
property-key string (`:112`), and the whole launch identity in
Android package/core names (`:832-834`) — the shared vocabulary
is Android's, with Linux translating, rather than a neutral one.

## Medium-low / low

- One header, 133 includers: any interface change recompiles most
  of Nano, and every includer pays for `<functional>`, `<set>`,
  `<optional>` and the two pure headers (`:39-48`) whether it
  wants Display or only `Cap`. The per-area split the comments
  already draw (`// --- Display ---` …) is not a file split.
- Const is decorative: query methods are almost all non-const
  (`cardRoot`, `has` is the exception), `Platform::has` is const
  but reachable only through a mutable `get()`, and several
  "queries" mutate (`bondedBt` enables the adapter, Linux
  `setBrightnessViaHal` publishes a key while returning false).
- No `noexcept` anywhere and no stated exception policy: a
  throwing allocation in any of the 113 methods propagates into
  render/input/audio threads that do not catch; `Fill` is a
  `std::function` invoked on the platform audio thread (`:221`)
  where an empty or throwing callable is fatal in different ways
  per platform (finding 11).
- `SettingSource` is duplicated in `android::`
  (NanoMenuSettingsTree.h) and `nanoplat::` (`:815`), held
  together by a static_assert and an int cast at the one
  conversion site — correct today, but the seam did not get to
  own its own enum.
- `Volumes::present`/`absent`/`writableFolders` order and
  `ExternalPads::list` order are unspecified or violated
  (findings 8–9); `writableFolders` says "in no set order"
  (`:250`) while its caller picks the ES-DE folder from it.
- `Boot::awaitSavedSettings`'s reader enum encodes two call
  sites' timeouts in the seam (`:626-632`); a third reader means
  editing the header and every platform.
- Header comment drift beyond finding 12: `Emulators` says Linux
  "starts none yet" for apps (`:833-834`) and `runningEmulators`
  says "RetroArch only today" (`:176-177`); both are stale
  against the implementations, which is how the next reader
  misjudges what shared code may assume.

## Checked / cleared

- Display release/reacquire false cases and start-scanout fd
  ownership match `:74-84` on all three platforms.
- Launcher: firmware launch-false-with-error and no child, Linux
  `pollChild` once-only with signal-vs-status, process-group
  SIGTERM, and `retroarchFiles().ready` semantics match
  `:158-189`.
- Volumes slot-before-USB ordering, `directMountOk=false` on
  Linux/host, checking-state `slotVolumePresent` match
  `:238-271`.
- Power screen-hold/own-timeout split and file-transfer gating
  match `:329-351`; host records each call.
- Linux Network forget/join/forget-failed hold the join lock as
  `:497-501` requires; `wifiRefusesKey`'s platform split matches
  `:505-508`; BT wizard bools are true-when-done on Linux.
- InputPolicy digitizer-mount known/unknown split matches
  `:588-594`; Linux boot always-owns/no-wait and graceful-only
  quick resume match `:611-653` apart from finding 16.
- Linux Settings unknown-key unsupported, read-only
  supported-but-unwritable and refused-once logging match
  `:801-827`; `supports` does not block.
- Empty core/package counts as installed everywhere (`:896-899`);
  firmware park/parks/turnLive defaults and Linux park's
  ~600 ms/`ok`-only rule match `:1036-1057`; firmware
  ExternalPads unavailable is as documented.
- `install`/`get` abort semantics, never-destroyed platform and
  `has()` false when caps are unset match `:1096-1131`
  (`nano/NanoPlatform.cpp:35-55`); the ratchet keeping
  non-installing binaries from including the header is as stated
  (`:26-29`).

## Refactors, in leverage order

1. Make success mean done, or rename it: GamePause and the radio
   actions need either confirmation/retry inside the platform or
   a result type shared code can act on; void fire-and-forget
   (`SystemActions`, `silenceGamePad`, `deviceOpened`) should
   return whether the guarantee was established.
2. A conformance test per interface, run against all three
   implementations (host fakes included), asserting the header's
   stated return meanings, fail-open/closed choice and blocking
   bounds — the `Cap` registry shows the codebase can force this
   kind of completeness when it decides to.
3. Validate the platform in `install()` (every member non-null,
   named in the abort) and make the members private behind
   accessors, so "never null, never replaced" is enforced rather
   than conventional.
4. State freshness in the header per interface (live, snapshot at
   construction, cached after first read) and bring the stale
   comments (`ControlCenter`, `runningEmulators`, Emulators apps)
   back in line; delete `nanoExitsOnLaunch` and `checkWifiJoin`,
   and make the seven default-virtuals pure with explicit
   firmware/host answers.
5. Split the header per area behind the existing section markers
   so includers take only the interface they use; replace the
   stringly-typed actions (`powerAction`, `"--ask"`, `security`
   int, launch trigger) with enums at the same time.

## Gaps

Static review only: no code executed, no device or host-scenario
run, implementation behaviour read at base rather than observed.
Dedupe by prior report text. Tip delta from the local remote ref;
the three methods added at tip were checked for pattern only, not
audited against their implementations.

## Addendum: call-site audit

A second pass over the shared call sites and tests adds:

- **Medium: `GamePause::waitSent`'s result is ignored at its only
  shared call site.** The header says it blocks until pause
  requests are carried out "before a main screen revert swaps the
  screens under a game that was just suspended" (`:1018-1021`),
  returning false on timeout. The caller discards it and reverts
  unconditionally (`nano/NanoMenuMonitorMode.cpp:520`), so on
  timeout the swap proceeds under a not-yet-frozen game — exactly
  the case the method exists to prevent, compounded by finding
  1's always-true Linux answer. Contrast `letRun`, checked and
  logged at all three sites (`NanoMenuOverlay.cpp:869,1165,1180`).
- **Dead surface is wider than finding 18:** `Launcher::requestChildQuit`
  (`:168`) also has no production caller, and
  `Display::releaseForChild`/`reacquire` plus
  `Launcher::launch`/`childRunning`/`pollChild` are called only
  inside `platform/linux`, never by shared code — Linux-internal
  plumbing wearing a cross-platform virtual interface, with
  firmware/host stubs maintained for a contract shared code never
  uses. The header's "only Linux's launch test switch uses it"
  (`:75-78`) is stale: `MonitorModesSeam::renderTick` reuses
  release/reacquire for monitor-mode re-splash in production.
- **The Cap registry is largely write-only:** 32 of 68 `Cap` values
  are never queried in shared code; at least 15 appear nowhere
  outside the three capability tables, their features actually
  gated through `Settings::supports`. Partly by design (the
  catch-up wave, `:668-670`), but each still forces a firmware
  switch case, a Linux rule row and a host name, with no consumer
  to catch a wrong answer.
- **No cross-platform conformance suite:** `install`/`get` are well
  covered (`nano/test/host/headless/tests/seam_test.cpp:45-76`)
  and host caps are checked exhaustively against firmware caps,
  but firmware `createPlatform()` has no test at all, Linux and
  host have separate "has every service" tests with slightly
  different member sets rather than one shared assertion list, and
  `wifiConnectedSsidNow`, `wifiRefusesKey` and `waitSent` have
  zero direct test references. Host `GamePause::turnLive` returns
  true where the firmware takes the default false, so host
  scenarios exercise a path the firmware never takes.
- Firmware `main()` does `install(createPlatform(...))` unchecked
  (`nano/main.cpp:985`), so a null return aborts in `install`
  rather than "main() then exits with an error" as `:1120-1123`
  promises; Linux/headless mains check. Firmware
  `startScanout` dereferences `forceSfPath` unchecked
  (`platform/firmware/Display.cpp:62`) while Linux/host tests
  pass `nullptr` — an unstated precondition, a conformance trap
  rather than a live bug.
- Cleared on this pass: threading/blocking discipline is
  documented per method and callers honour it (blocking GamePause
  exits dispatched off-render, Network/SystemActions on workers,
  `savedBrightness` helper-threaded, `takePowerHold` one consumer
  per mode); `Capabilities::has` any-thread/never-blocks holds on
  all three platforms; most error returns are checked at call
  sites (`Audio::open` null, `Settings::write` false,
  `ExternalPads::assign`, `park` failure fallback, optional
  returns tested before deref).
