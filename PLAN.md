# Overlay Suspend, Close App and CPU Fallback Plan

**Since 2026-12-22 Nano has no DS player of its own and no handling of DraStic (DECISIONS.md, CU-DRASTIC-REMOVE).** What this document says of drastic-nano, DrasticRunner and DraStic is history.

Status: plan only, nothing implemented. Waiting for the go-ahead.

Date: 2026-12-05

Owner request, in short:
1. While an overlay (the Quick Menu or the controller view) is up, suspend the app that has focus, using OS-level suspension so every app is covered.
2. Put **Close Game** / **Close App** at the top of the Quick Menu whenever an app or game has focus. It terminates that app. It is hidden while Nano's own menus have focus.
3. Make the overlays more responsive. The overlay always takes priority, on its own dedicated thread.
4. When the GPU thread is stalled or the GPU can't be used, the Quick Menu falls back to a simple CPU-rendered menu. It must work from 640x480 to 1080p and reliably get past the stuck app.
5. Add a System Settings toggle that forces the CPU menu on, write unit tests for the GPU-lock case, and write a small app that forces a GPU lock so the fallback can be checked on a device.

Trees:
- This repo, branch `nano-144`. The plan is written against the current head (`ed72365`), which contains the requested base `4e054dc` (322 commits on top of it). The local branch is also 5 commits ahead of `origin/nano-144`. Nothing was reset or rebased.
- AOSP: `~/aosp-gammaos` (GammaOS Next 1.4.4 base). Its `.thimsy-patch.sha256` doesn't match the current patch, so it must be synced first (`scripts/aosp/system.sh` / `sync_patch.py`). The code is edited there and the patch regenerated, as for every other plan.

Paths:
- `nano/` = `frameworks/base/cmds/gammaos-nano/`
- `am/` = `frameworks/base/services/core/java/com/android/server/am/`
- `gammaos/` = `frameworks/base/services/core/java/com/android/server/gammaos/`
- `pwm/` = `frameworks/base/services/core/java/com/android/server/policy/`
- `file:N` is a line in the patched source (read from a scratch tree the current patch was applied to).

"Unverified" means it was read from source, not checked on a device.

---

## 0. Summary

What exists today (read from source):

| Area | Today | Where |
|---|---|---|
| Pausing the app | `overlayPauseApp()` sends SIGSTOP/SIGCONT to the app's PIDs, **off by default** (`persist.gammaos.nano.overlay.pause`). The comments say SIGSTOP and a bare cgroup freeze left apps such as RetroArch deadlocked on resume, because system_server's binder calls into the stopped app never returned. | `nano/NanoMenuOverlay.cpp:344-375`, `:377-417` |
| Close row | **Close Current App** (`QA_CLOSE_APP`) is the 3rd row (after Kiosk Mode (ON) and Power), shown when `quickAppBehind()`. It calls `overlayQuitToHome()`: games get ESC (save and quit, 3 s grace, then force-stop), and apps that are *Keep Running in Background* or run a foreground service are kept alive. | `nano/NanoMenuPS3Menu.cpp:1908-1939`, `:7289`; `nano/NanoMenuOverlay.cpp:1076-1166` |
| Overlay thread | One render thread (`NanoMenu::threadLoop`) does everything: property polling, evdev reads (`pollInput`), launches, rendering. It runs SCHED_FIFO 2 only while shown. The EGL context already asks for `EGL_CONTEXT_PRIORITY_HIGH_IMG`. | `nano/NanoMenu.cpp:4100+`, `:864-878`; `nano/NanoMenuOverlay.cpp:545-557` |
| Raise latency | `overlayShow()` runs `dumpsys activity activities \| grep \| sed` **synchronously on the render thread** to find the foreground app (`overlayResolveForegroundPkg`). | `nano/NanoMenuOverlay.cpp:311-342`, `:477` |
| GPU wedge | The watchdog comment says an app that wedges the shared GPU makes "nano's next GL call block indefinitely". The watchdog is deliberately skipped while `app_launched=1`, so the overlay just hangs, and the Quick Menu can't open. | `nano/NanoMenuRender.cpp:6182-6250` |
| Independent rescue | `nano-powerwatch` is a small separate service that reads the power key from the kernel and shuts down even when system_server or Nano is stuck. It is the model for the CPU fallback. | `nano/powerwatch/nano_powerwatch.cpp`, `nano/gammaos-nano.rc:410-415` |

What changes:

1. **Suspend.** A new Thimsy binder service in system_server, `thimsy_app_control`, freezes the focused app the way Android's cached-app freezer does: **binder freeze first, then a cgroup v2 freeze**, for every process of the app's uid. Binder freeze is what was missing before. With it, binder calls into the frozen app fail fast with an error instead of blocking forever, which was the RetroArch deadlock. The app stays frozen until the overlay goes away. If the overlay process dies, system_server resumes the app by itself (linkToDeath). This becomes the default for every user-summoned raise: Quick Menu, Applications view, controller view and power-hold.
2. **Close Game / Close App** becomes the first row (above Kiosk Mode (ON) and Power). The label is chosen by what has focus: a game started from a ROM is "Close Game", anything else is "Close App". Choosing it opens a **confirmation dialog, "Close Game?" / "Close App?", with No / Yes and the cursor on No**, so a stray press or a double A never closes anything. Only Yes terminates the focused package, through `thimsy_app_control` (AMS `forceStopPackage`), which works on a frozen or hung app. The CPU fallback menu asks the same question the same way. It is never shown in Nano's own menus. "Has focus" means the app really in front, however it got there, not only apps Nano launched (D13).
3. **Responsiveness.** A dedicated input thread (epoll on evdev, RT priority) feeds the render thread and starts the suspend at the moment of the summon, before the render thread wakes. The blocking `dumpsys` calls leave the raise path, replaced by `sys.gammaos.gamepad.fg_pkg`, which system_server already publishes. The render thread gets big-core placement and a utilisation floor (uclamp) while shown. Suspending the app also takes its GPU work off the queue, so the overlay's frames get the GPU.
4. **CPU fallback.** A new tiny native service, **`nano-rescue`**, runs alongside the overlay the way `nano-powerwatch` does. It never links EGL or GLES. It watches the overlay's frame heartbeat through a small shared-memory block. When a summon isn't answered in time, or a GPU frame is stuck, or the overlay is dead, it draws a simple Quick Menu with the CPU into its own opaque SurfaceFlinger layer: Close Game/App, Resume, Restart, Power Off. It reads the controller from evdev itself, freezes or kills the app through system_server, and falls back to SIGKILL and `sys.powerctl` when system_server doesn't answer. If system_server is stuck too, holding the function button opens it.
5. **Settings > System Settings > CPU Quick Menu** (Off/On, `persist.gammaos.nano.rescue.always`) sends every Quick Menu summon to `nano-rescue`.
6. **Tests:** host unit tests for every new pure piece, plus a host end-to-end test of the GPU-lock case: a fake render thread blocks in a "GPU call", the rescue core detects it, draws the menu, takes **A** on Close Game and terminates the app. There are Java host tests for the system_server policy, and a debug APK, **GPU Lock Test** (`tools/gpu-lock-test`), that hogs, hangs or stalls the GPU on the device.

| Decision | Recommended | Alternative |
|---|---|---|
| D1. What "Close Game" does | **Terminate at once** (force-stop), as asked: no ESC save, and no *Keep Running in Background* or foreground-service exemption, since the user asked to close this app. The hotkey paths that save and quit (hold the combo, the Quit Game button) stay as they are. | Keep today's ESC save-and-quit for RetroArch/DraStic and force-stop only if they don't exit within 3 s (today's Close Current App). |
| D2. Suspend mechanism | **Binder freeze + cgroup v2 freeze through system_server** (`thimsy_app_control`), reusing `CachedAppOptimizer`'s primitives. | `am freeze --sticky <process>`: one process per call, an app_process spin-up per call (hundreds of ms), and the stock unfreeze kills the app if it got a sync binder call while frozen (D6). |
| D3. Suspend by default | **On** for every user-summoned raise. `persist.gammaos.nano.overlay.pause` stays as a kill switch (default changes from 0 to 1, no menu row). | A Settings row. |
| D4. Where the CPU fallback runs | **A separate process, `nano-rescue`.** A thread stuck in the GPU driver can hold its process's `mmap_lock`, EGL locks or allocator locks, which would also stop a fallback thread in the same process. A separate process shares none of them and survives the overlay crashing. | A thread inside the overlay process: less code and no IPC, but it can be wedged by the same stuck GL call. |
| D5. Opening the CPU menu when system_server is also stuck | **Function button held 2 s** with no `show_overlay` change, read from evdev by `nano-rescue`. | Rely on PhoneWindowManager's summon only (dead when system_server is stuck). |
| D6. A frozen app that got a sync binder call | **Resume it anyway** and log it. Stock Android kills it (`SUBREASON_FREEZER_BINDER_TRANSACTION`), which would close the user's game because some other process called it while the menu was up. The caller already got an error. | Stock behaviour (kill). |
| D7. What is suspended | **The focused app only**: every process of its uid. Never the Nano Keyboard (IME), Nano, system uids (< 10000), persistent apps, or the dual screen's second-screen app. Build 48 (dualfocus): in Dual Screen over a game on the main screen nothing is suspended for the Quick Menu, Applications or the power-hold menu: they are touch-only and the game keeps running (OWNER_DECISIONS_45.md dualfocus-1). | Also the second-screen app. |
| D8. Raises that don't suspend | **The Nano Keyboard (OSK), pop-ups (ThimsyPrompt), toasts, the PSP clock when it isn't summoned over the app, and the dual screen Control Center.** The app must keep running under those (the OSK types into it). | — |
| D9. Controller view during a GPU stall | **Opens the CPU Quick Menu** (the map's art needs the GPU), with a line saying the controller view isn't available. | Show nothing. |
| D10. CPU menu text | **Pre-rasterised with FreeType** from the shipped XMB font at service start and on a locale change, so all 21 languages work; an embedded 8x16 bitmap font is the fallback for English. | Bitmap font, English only. |
| D11. Where the cursor lands on a Quick Menu raise | **The row after Close** (today it lands on row 0, which would be Close), so a reflex A doesn't end the game. Close is one press of Up away. | Land on Close (row 0), as the code does today for whatever row is first. |
| D12. Confirming Close (owner request, 2026-12-05) | **Always asked, in both menus.** A dialog titled "Close Game?" or "Close App?" names the game or app and warns that unsaved progress is lost. It offers **No** (selected when it opens) and **Yes**. B, the function button, or the overlay being dismissed all mean No. The app stays suspended while the dialog is up; No returns to the Quick Menu with it still paused. Restart and Power Off in the CPU menu use the same dialog. | A setting to skip the question: not offered, since the point is to prevent accidental closes. |
| D13. What "an app or game has focus" means | **The real focused package, not Nano's launch flag** (`nanofocus::resolve`, section 2.0). An app reached from inside a game (a browser link), or one that came up from outside Nano's launcher (a USB-attach intent, a notification action, `adb shell am start`), counts. A drastic-nano DS session counts as a game. Boot Android mode is out of scope: the overlay doesn't run there. | Keep `app_launched` + `launched_pkg` (today's `quickAppBehind()`): misses apps Nano didn't start, and labels a browser opened from a game "Close Game". |

Phases (section 10), effort each:
0. Device facts (freezer, Mali hang behaviour, HWC composition, `/dev` across namespaces, apps opened outside Nano, drastic-nano freeze). One day plus device time.
1. `thimsy_app_control` + suspend/resume/terminate + ANR guard + Java host tests. 2 days.
2. Nano: focus rule, suspend client (including drastic-nano), Close Game/App row, its confirm dialog, terminate path, i18n. 3 days, plus 1 day if PhoneWindowManager's summon checks must change (fact 5).
3. Responsiveness: input thread, raise path without blocking calls, scheduling. 2 days.
4. `nano-rescue`: shared block, detector, CPU raster, menu, input, actions, rc and sepolicy. 4 days.
5. CPU Quick Menu setting, fault injection, GPU Lock Test app. 1.5 days.
6. Host tests (unit and end-to-end), docs, device checks. 2 days plus device time.

Total: about 15 days (16 if fact 5 needs the PhoneWindowManager change), plus device time. No device is attached to this machine (`adb devices` is empty), so section 9's checks need the device connected.

---

## 1. Suspending the focused app

### 1.1 Why the earlier attempts deadlocked, and what is different

`overlayPauseApp()` sent SIGSTOP. The pspclock comment (`nano/NanoMenuOverlay.cpp:378-381`) says the same was tried with a cgroup freeze. Both stop the app's threads but leave its **binder** open. A synchronous call into the app (system_server's activity, window or audio code, another app's provider query) then waits for a reply that never comes. The caller's binder thread is stuck, and after enough of them system_server or the app is wedged for good.

Android's own cached-app freezer avoids this with **binder freeze** (`BINDER_FREEZE` ioctl, `CachedAppOptimizer.freezeBinder(pid, true, timeout)`, `am/CachedAppOptimizer.java:1064`). It flushes pending transactions, then makes every new sync call to the process fail at once (`BR_FROZEN_REPLY`). One-way calls are queued and delivered on unfreeze. Only after the binder is frozen does it freeze the cgroup (`Process.setProcessFrozen`). Thawing goes the other way: binder first, then the cgroup. This plan uses exactly that, from inside system_server, so it is "OS-level": it works for any app, native or Java, emulator or browser, with no cooperation from the app.

### 1.2 `thimsy_app_control` (system_server)

New files:
- `gammaos/NanoAppControlService.java`: a `Binder` registered as `thimsy_app_control` by `SystemServer` in Nano mode (the same gate as `ThimsyPromptService`). It uses raw `onTransact` codes, with no AIDL plumbing, so Nano's C++ side calls it with a hand-built `Parcel` through libbinder:
  - `SUSPEND(token: IBinder, pkg: String) -> int status`
  - `RESUME(pkg) -> int status`
  - `TERMINATE(pkg) -> int status`
  - `STATE(pkg) -> int` (frozen / running / unknown). Used by tests and logs.
- `gammaos/NanoAppSuspendPolicy.java`: pure, no Android types (like `NanoProcessGuard`), host-tested. It covers which packages and uids may be suspended (D7), caller validation (uid 0, and the caller's `/proc/<pid>/cmdline` is `gammaos-nano --overlay` or `nano-rescue`), what to do with a sync-while-frozen flag (D6), and the auto-resume rule.

What SUSPEND does, under `mAm` / `mProcLock` / `mFreezerLock`:
1. Resolve the package's uid for the current user and collect its `ProcessRecord`s. Refuse anything `NanoAppSuspendPolicy` refuses (D7).
2. For each process, call a new `CachedAppOptimizer.thimsySuspendLSP(app)`:
   - `opt.setFreezeSticky(true)`. OomAdjuster's `updateAppFreezeStateLSP` and every `unfreezeAppLSP` path skip a sticky process (`am/CachedAppOptimizer.java:1470-1479`). That matters because a TOP app would otherwise be thawed on the next oom-adj pass.
   - Cancel a pending freeze, then one `freezeBinder(pid, true, 20)` under mAm (`thimsySuspendLSP` answers FROZEN, BUSY or FAILED). On `-EAGAIN` (transactions in flight: BUSY) the service lets the locks go for 12 ms and tries again, up to 8 rounds within about 150 ms (`NanoAppSuspendPolicy.suspendRound`), each round admitting the suspend again and checking its caller. Some processes frozen: `PARTIAL`; none: `NOT_FROZEN` (7), the paused players are started again, and Nano's queue tries the suspend again after 200, 400 and 800 ms unless the menu closed (pause53, build 52: Dolphin).
   - `Process.setProcessFrozen(pid, uid, true)`, `opt.setFrozen(true)`, `mFrozenProcesses.put(pid, app)`.
   - It is synchronous, unlike `freezeAppAsyncInternalLSP`, which posts to the freezer handler. The overlay knows the app is frozen when the call returns.
3. `token.linkToDeath(...)`: if the calling overlay or rescue process dies, every app it suspended is resumed. This replaces `/data/local/tmp/.nano_overlay_frozen` (the marker file and the SIGTERM handler that thaws from it are removed. One release keeps a one-time thaw from an old marker, for a device updated while an app was stopped).

What RESUME does: `thimsyResumeLSP(app)` clears sticky, reads `getBinderFreezeInfo(pid)` and **logs** `SYNC_RECEIVED_WHILE_FROZEN` instead of killing (D6). Then it runs `freezeBinder(pid, false)`, then `setProcessFrozen(pid, uid, false)`. Afterwards it runs a normal oom-adj update so a process that really is cached goes back under the stock freezer's control.

What TERMINATE does: clears sticky on the package's processes, then `mAm.forceStopPackage(pkg, userId)` (all processes killed, tasks removed). SIGKILL reaches a cgroup-v2-frozen task, and AMS already kills frozen cached apps this way. A process stuck in an uninterruptible GPU-driver wait dies once the driver lets go (section 4.7).

Freezer support: `CachedAppOptimizer.isFreezerSupported()` (`:1090-1129`) checks `cgroup.freeze`, binder freeze info and the task profiles. SUSPEND checks it once and returns `UNSUPPORTED` when it fails. Nano then raises without suspending, as it does today, and logs why. It never falls back to SIGSTOP. Whether the AMS freezer *feature* is enabled (`cached_apps_freezer`) doesn't matter: these calls use the primitives directly.

### 1.3 Keeping a frozen app from being called "not responding"

- Input: while an overlay is up, `sys.gammaos.nano.drop_input=1` already makes InputDispatcher and PhoneWindowManager hold the pad back from the app (`pwm/PhoneWindowManager.java` hunks at patch lines 203648-203722). No key event is in flight to the frozen window, so no input ANR starts.
- Belt and braces: `am/ProcessErrorStateRecord.appNotResponding` returns early, logging "suspended by Nano", for a pid that `NanoAppControlService.isSuspended(pid)` reports. That covers service, broadcast and provider timeouts that start while the app is frozen.
- The window, configuration and lifecycle calls system_server makes to the app are one-way (`IApplicationThread`, `IWindow`). They queue in the frozen binder and are delivered on resume.

### 1.4 When Nano suspends and resumes

A new `nano/NanoAppSuspendClient.{h,cpp}`: one worker thread that sends the requests in order, newest last, the same pattern as `pspClockFreezeApp`'s worker (`nano/NanoMenuOverlay.cpp:390-416`). A resume can never land before the suspend it follows. The decision logic is a pure header, `NanoSuspendPlan.h`, which is unit-tested.

| Event | Action |
|---|---|
| Raise for the Quick Menu, Applications view, controller view (`qs_summon` 1/2/3) or power-hold, while an app or game has focus (`nanofocus::resolve`, section 2.0; not only `app_launched=1`) | SUSPEND the focused target (a package, or the drastic-nano process). It is started by the input thread the moment `show_overlay` changes (section 3.1), so the app stops before the overlay's first frame and its GPU work leaves the queue. |
| Raise for the OSK, a pop-up, a toast, or the Control Center | Nothing (D8). |
| Overlay hidden (Back, Resume, function button) | RESUME. |
| Close Game / Close App, Kill All Apps | TERMINATE (no resume first). |
| Anything that needs the app to run: launching another game or app from the overlay (its ESC save-and-quit in `overlayCloseRunningApp`), Power Off/Restart while Quick Resume is on (the game saves first), Screen Orientation, Move to Other Screen, Second Screen moves | `ensureRunning()`: RESUME first and wait for its reply, then act. |
| Screen off with the overlay up | Stay suspended (it saves battery). The resume happens when the overlay closes. |
| Overlay or rescue process dies | system_server resumes the app (linkToDeath). |

`overlayPauseApp()`'s SIGSTOP path, `overlaySignalPackage(…, SIGSTOP)` and the marker are removed. `pspClockFreezeApp()` (the opt-in *Freeze App Under Clock*, a lifecycle pause through NanoPauseActivity) is skipped whenever the OS suspend took the app, because a frozen app can't run onPause. Otherwise it stays as it is.

The focused target comes from `nanofocus::resolve` (section 2.0), whose main input is `sys.gammaos.gamepad.fg_pkg`, published by system_server on every task change (`GammapadVibrationBridge.java:112-175`). It is a shared-memory read, not a `dumpsys`. If the binder service is missing (a service crash), raises carry on unsuspended.

A drastic-nano session has no package, so `thimsy_app_control` can't take it. Nano freezes it directly instead: its pid (found by cmdline, as `procCmdlineContains("drastic-nano")` does in `nano/NanoMenuSystem.cpp:1028`) goes into a `cgroup.freeze` write, and is thawed on hide. It is a binder *client* only, so a bare cgroup freeze can't deadlock anyone calling into it. Phase 0 checks this (section 9, fact 7). The overlay process records the pid in its shared heartbeat block, so `nano-rescue` can thaw it if the overlay dies.

Audio: a frozen app's AudioTrack underruns and AudioFlinger plays silence, so the game's sound stops while the menu is up, which is what pausing means. Nano's own menu sounds and background music are unaffected.

---

## 2. Close Game / Close App

### 2.0 Who has focus

Today Nano treats "an app is in front" as `sys.gammaos.nano.app_launched=1` plus `launched_pkg` (`quickAppBehind()`, `nano/NanoMenuPS3Menu.cpp:1942-1949`). Only Nano's own launch paths set that flag:
- the overlay's launch hand-off (`NanoMenuOverlay.cpp:1396`);
- `RootWindowContainer`'s Nano launch;
- drastic-nano;
- the Control Center.

So it misses apps that reach the front another way:

| Case | Today's flag says | Really in front |
|---|---|---|
| A game Nano started opens another app (a browser link, a share sheet, Android Settings opening a sub-screen) | the game (`launched_pkg`, and `launch_rom` still set) | the other app |
| An app comes up while Nano's menus are showing and nothing was launched (a USB-attach intent, a notification action, an alarm, `adb shell am start`) | nothing (`app_launched=0`) | that app |
| A drastic-nano DS session | a game (`sys.gammaos.drastic_nano.session`) | the drastic-nano native process (no package) |
| Boot Android mode (Trebuchet is the home) | n/a: the overlay only starts with `sys.gammaos.minimal_boot=1` (`nano/gammaos-nano.rc:121`) | out of scope (D13). Android's own recents close apps there. |

A new pure header, `NanoFocus.h`, decides it once per raise:

```
struct FocusInputs {
    std::string fgPkg;          // sys.gammaos.gamepad.fg_pkg
    bool drasticSession;        // sys.gammaos.drastic_nano.session
    bool nanoShownAsHome;       // the overlay was already up as the launcher (wallpaper mode) when the summon came
    bool coldBootHome;          // not the overlay instance (the DRM home is in front)
    std::string launchedPkg;    // sys.gammaos.nano.launched_pkg
    std::string romHostPkg;     // the package this launch's ROM runs in (launch_app when launch_game/launch_rom is set)
    bool romLaunch;             // the gameOnMonitor() signals: launch_game, launch_rom, this launch's game file
};
enum class FocusKind { None, App, Game, NativeGame };
struct Focus { FocusKind kind; std::string pkg; };
Focus resolve(const FocusInputs&);
```

Rules:
1. `coldBootHome` or `nanoShownAsHome` gives **None**: Nano's menus have focus.
2. `drasticSession` gives **NativeGame**.
3. `fgPkg` empty, or one of Nano's own or the system's (`android`, `com.android.systemui`, the Android launcher, `com.gammaos.shadercontrol` (the Nano Keyboard and NanoPauseActivity host)), gives **None**.
4. `romLaunch` and `fgPkg == romHostPkg` gives **Game**. Any other `fgPkg` is **App**, including a browser opened from a game, and RetroArch opened from its own icon.

Everything that needs to know uses this one result:
- the Close row and its label (2.1);
- the confirmation dialog's title and name (2.2);
- what is suspended and what is closed (1.4, 2.3);
- the CPU menu (4.5);
- whether a raise is "over an app" (scrim) or "Nano's home" (wallpaper) when `app_launched` and the focus disagree.

`quickAppBehind()` is reimplemented on top of it, so its other callers (Screen Orientation, the second-screen rows) follow the same rule.

When an app came up outside Nano's launcher (case 2) and the Quick Menu is raised over it, the overlay treats it as an app behind: scrim, suspend, Close row. If the user closes it, the home transition is the same as for a launched app (2.3).

**When the last app exits (test 47).** In Nano mode no home activity follows an exit: Nano's home is a SurfaceFlinger layer. So nothing may go on treating the app that exited as the app in front:
- **The framework's focused app for input.** WindowManager clears its focused app when the activity goes (`ActivityRecord.onRemovedFromDisplay` calls `setFocusedApp(null)`), but the JNI layer ignored a null (`NativeInputManager::setFocusedApplication` returned early), so InputDispatcher kept the removed `ActivityRecord` as display 0's focused application for good. With the overlay lowered every key and stick event then waited 5 s "for it to add a window" and was dropped. The null now clears the dispatcher's too (`com_android_server_input_InputManagerService.cpp`).
- **`fg_pkg`.** `GammapadVibrationBridge.updateForegroundPackage` only ever wrote a package, so with no task left (or only a finishing activity in the top one) it kept naming the app that exited. It is now cleared to empty. gammapad drops that app's per-app profile with it. Every update now runs on the main thread, in order (the task listener posts there instead of writing from its own thread), so a poll whose `getTasks` ran just before an app came up can't publish "no app" after the listener published the app.
- **Nano and nano-rescue.** `nanofocus::frontPkg` falls back to the app Nano launched only while `fg_pkg` has never been published (the property doesn't exist yet). Once published, empty means no app, whatever `app_launched` still says.
- **Never lowered onto nothing.** `nanofocus::appToReturnTo` decides whether hiding the overlay shows an app or game that is still there: never when the overlay is up as Nano's home, nor with no task left, nor when the app it was raised over left the front (Nano's own NanoPauseActivity over the game counts as the game). A drastic-nano session and a standalone PSP clock keep their own lowering. Back/Resume at the top level and a cleared `show_overlay` (the CPU Quick Menu's Resume, a power hold) both go through it. When there is nothing to return to, the overlay stays up as the home (`overlayStayAsLauncher`: it resumes whatever it suspended, switches to the wallpaper and sets `show_overlay=1` again).
- **The framework's net.** A home pass in Nano mode with nothing launched (`launch_app` empty), nothing running on the target display and the overlay down, once the overlay has run (`overlay_ran=1`), raises the overlay as the home (`RootWindowContainer.startHomeOnTaskDisplayArea`) instead of starting nothing.
- **nano-rescue.** The overlay's heartbeat says when it is up as the home (section 4.2), counted only while the overlay process that wrote it still runs and no drastic-nano session is live; the rescue then gives no app focus, and its Resume leaves the home up. An app that isn't running when the menu opens isn't the focus either (section 4.5). When Resume has no app to go back to (`nanofocus::appToReturnTo`, the overlay's rule, with an app found not running taken as gone whatever `fg_pkg` still names), the rescue raises the overlay as the home itself (`overlay_wallpaper=1`, `show_overlay=1`, as `nanoRaiseOverlay` does) instead of lowering it, in Nano's overlay mode once the overlay has run. This covers an app that dies under the CPU menu: the framework's raise waits while `rescue_active` is set, and a lowered summon would cancel it.

### 2.1 The row

`buildQuickMenuItems()` (`nano/NanoMenuPS3Menu.cpp:1908`) puts it **first**, ahead of Kiosk Mode (ON) and Power, replacing *Close Current App*:

```
const nanofocus::Focus f = mRaiseFocus;   // resolved once per raise (2.0)
if (f.kind != nanofocus::FocusKind::None)
    out.push_back(quickActionItem(nanoclose::label(f), QA_CLOSE_APP, 83));
```

- Shown only when an app or game has focus (`nanofocus::resolve` is not None, section 2.0), whether Nano launched it or not. It is never shown at the cold-boot DRM home, at the overlay as launcher (wallpaper mode), in ES-DE's pushed copy of the Quick Menu at the home, or in Nano Settings > Quick Menu.
- Label: `nanoclose::label(focus)` in a new `NanoCloseLabel.h` gives **"Close Game"** for Game and NativeGame, and **"Close App"** for App. The ROM-launch signals count only while the ROM's own package has focus (rule 4 in 2.0). So:
  - RetroArch opened from its own icon (no ROM) is "Close App", and a ROM in it is "Close Game";
  - a browser a game opened is "Close App", and the dialog names the browser.
- Selection (D11): today every Quick Menu raise puts the cursor on **row 0**: `overlayPrepareXmb` (`nano/NanoMenuOverlay.cpp:662-672`) and `toggleQuickMenu` (`nano/NanoMenuPS3Menu.cpp:2205`) both set `mPs3ItemIdx = 0`. Only the power-hold path (`openQuickPowerMenu`) searches for the Power row. With Close at the top, row 0 would put the cursor on Close Game, and one reflex **A** would end the game. Both raises therefore start on the **first row after Close** (a new helper, `quickMenuLandingRow()`, used by all three paths), and Close is one press of Up away. The confirmation dialog (section 2.2, D12) is the main guard; the landing row is the second. The CPU menu (section 4) lands on Close instead, because there the stuck app is the reason it opened, and its dialog still asks.
- `quickMenuRefresh()` and the Kiosk Mode row logic search rows by label and action code, so the new first row needs no special case there (checked: `:2033-2061`).

### 2.2 The confirmation dialog

Choosing the row (`QA_CLOSE_APP` in the `ps3XmbSelect` dispatch, `nano/NanoMenuPS3Menu.cpp:7289`) no longer acts. It opens a confirm dialog with the XMB's existing two-button dialog chrome. This is the same shape as `gsOpenClearArtConfirm()` (`nano/NanoMenuPS3Menu.cpp:5642-5654`), which opens with Cancel selected (`mPs3DlgSel = 0`) and commits through its theme key in the dialog dispatch.

```
            Close Game?
  Super Mario World will be closed.
  Anything you haven't saved will be lost.

           [ No ]     Yes
```

- A new `overlayOpenCloseConfirm()`. It sets the title "Close Game?" or "Close App?" (from `nanoclose::label`). The body is "%s will be closed. Anything you haven't saved will be lost." The name is the game's name as Nano shows it in the game list (from `launch_rom`), else the app's label from the Applications view, else the package name. The options are **No** (index 0, selected) and **Yes** (index 1). It uses a new dialog theme key, `kDlgCloseApp`, with the power icon (83) the row uses.
- The package to close is captured when the dialog opens (`mCloseConfirmPkg`). Yes closes that package, never whatever has focus later.
- Input: Left/Right (and Up/Down, as the XMB's confirm dialogs allow) move between No and Yes. **A** commits the selection. **B** or the function button means No. With the default on No, A, A means No.
- Only **Yes** runs `overlayCloseFocusedApp()` (section 2.3). No closes the dialog and returns to the Quick Menu with the cursor on the Close row; the app stays suspended.
- The dialog closes as No by itself when:
  - the overlay is dismissed;
  - the app exits on its own while the dialog is up (`fg_pkg` changes, or its pids are gone). The Close row then disappears on the next refresh.
  - the CPU fallback takes over (`rescue_active=1`). The rescue asks again in its own dialog.
- The yes/no state machine is a pure header, `NanoConfirm.h` (default selection, moves, A/B/function-button handling, auto-cancel events). The GPU dialog and the CPU menu both use it, so both behave the same and one test covers both.

### 2.3 What Yes does

A new `overlayCloseFocusedApp()` replaces `overlayQuitToHome()` for this row only:
1. Clears `mOverlayPausedPkg` and sets `sys.gammaos.nano.killing=1` (as the launch hand-off does, so the framework's app-death hook doesn't treat the death as a crash).
2. Sends TERMINATE for the focused package on the suspend client's worker. If system_server gives no answer (the call fails on the way, the service is missing or fails inside, or nothing comes back within 1.5 s), it runs `am force-stop` (the old path). An explicit answer (refused, denied, a later request won) is final: nothing else is tried (`nanoappctl::closeFallbackAllowed`). For a NativeGame (drastic-nano), it thaws it and SIGKILLs the drastic-nano process. That is "terminate at once" (D1), not the `drastic_nano.quit` save-and-quit, which the hotkey and Power Off paths keep using.
3. Then the same home transition as `overlayQuitToHome()`: with overlay-home, wallpaper mode plus `app_launched=0` plus `esdeReturnHome()`. Otherwise `show_overlay=0` and the DRM home restart.

The other callers of `overlayQuitToHome()` (the Quit Game hotkey, Back long-press, `keepApp` launches) are unchanged (D1).

### 2.4 Strings

New: "Close Game", "Close App", "Close Game?", "Close App?", "%s will be closed. Anything you haven't saved will be lost.", "No", "Yes" (if not already translated), "Restart?", "Power Off?", plus section 4's and section 5's strings, in all 21 `nano/ps3xmb/i18n/*.json`. `nano/test/i18n_check.py` must pass. "Close Current App" is dropped from the files when nothing uses it any more.

---

## 3. Responsiveness

### 3.1 A dedicated input and summon thread

New `nano/NanoInputThread.{h,cpp}`, started by `threadLoop` in the overlay process:
- One `epoll` on the evdev fds plus the `/dev/input` inotify fd. It is the only reader of the devices. Hotplug moves here from `checkInputHotplug()`, and so does the once-a-second sweep. It also does `__system_property_wait` on `show_overlay` / `qs_summon`, using a second small thread, because the property wait can't join an epoll set.
- Events are timestamped and pushed into a fixed-size single-producer/single-consumer ring. The render thread is woken through the existing `FrameFlag` eventfd (`nano/NanoFrameFlag.h`). `pollInput()` drains the ring instead of `read()`ing fds, so the processing code (`ssReleaseTaken`, the chords, the nav dispatch) stays as it is.
- On a summon it starts the SUSPEND (section 1.4) and wakes the render thread at once, so neither waits on the other.
- It runs at SCHED_FIFO 3 (one above the render thread's 2) with `mlock`ed memory. It does no allocation in the loop and no GL.
- Input arriving during a long frame is no longer delayed or dropped, and press and release ordering is kept by the timestamps.

### 3.2 Nothing blocking on the raise path

- `overlayShow()`: `overlayResolveForegroundPkg()` (`dumpsys | grep | sed`, ~100-300 ms) is replaced by the `fg_pkg` read (section 1.4). The `dumpsys` version stays only as an off-thread cross-check that is logged on mismatch.
- An audit of everything reachable from `overlayShow` / `overlayHide` / `overlayPoll` for `popen`, `system`, `dumpsys`, `am`, `cmd` and file I/O. Each one moves to a worker or is replaced by a property. Known so far: the foreground lookup, `overlayHasForegroundService` (quit only, already on a thread in overlay-home), and the `selectNanoIme` call (already detached).
- A raise-latency log line: summon (input thread timestamp) to the first frame queued and to the first frame presented (the SF present fence). It goes in `logcat -s GammaOSNano`, so the gain can be measured on the device (section 9). Target: under 100 ms to the first presented frame over a running 3D game.

### 3.3 Scheduling

- The render thread runs SCHED_FIFO 2 while shown, as today. Two changes: it is set **at the start** of the raise (from the input thread's wake, before `overlayShow` does any work), and `sched_setattr` gives it `SCHED_FLAG_UTIL_CLAMP_MIN` (uclamp.min 1024) while shown, so it runs on the big cores at high frequency rather than waiting for the governor. Both are dropped on hide.
- The GPU side: the overlay context is already HIGH priority (`nano/NanoMenu.cpp:864-878`). Most of the gain comes from §1: with the app frozen, it submits no new GPU work, so the overlay's jobs don't queue behind a game's frames.
- `nano-rescue` (section 4) uses SCHED_FIFO 4 for its input and detector thread, so a busy overlay can't starve it.

### 3.4 The controller view

It gets all of the above: the suspend (it is a user-summoned raise, `qs_summon=3`), the input thread, and the raise path without blocking calls. Its "map alone" raise (`overlayraise::mapOnly`) already skips building the XMB, so it shows faster once the app is frozen and the GPU is free. During a GPU stall it is replaced by the CPU Quick Menu (D9).

---

## 4. CPU fallback: `nano-rescue`

### 4.1 Shape

A new small `cc_binary`, `nano-rescue` (`nano/rescue/nano_rescue.cpp` plus the shared pure modules below), in `nano/Android.bp` next to `nano-powerwatch`. It links libgui, libui, libbinder, libutils, libcutils, liblog and libfreetype. It links **no** libEGL or libGLESv2.

```
nano/rescue/nano_rescue.cpp      main: threads, SF surface, binder client, init glue
nano/NanoRescueShm.h             layout of the shared heartbeat block (overlay writes, rescue reads)
nano/NanoGpuStall.h              stall detector, pure (clock injected)
nano/NanoRescueMenu.h            CPU menu model, pure: rows by context, nav, actions
nano/NanoCpuRaster.{h,cpp}       CPU drawing: fills, glyph blits, rotation, dirty rects
nano/NanoBitmapFont.h            embedded 8x16 Latin-1 font (from Noto Sans Mono, OFL 1.1), the D10 fallback
nano/NanoRescueCore.{h,cpp}      ties them together behind small interfaces (clock, input, surface,
                                 app control), so the host end-to-end test runs the real logic
```

Init (`nano/gammaos-nano.rc`):
- `service nano-rescue /system/bin/nano-rescue`, `class core animation`, `user root`, `group root graphics input readproc package_info system`, `capabilities SYS_NICE IPC_LOCK KILL`, `rlimit rtprio 99 99`, `rlimit memlock` 64 MiB, `ioprio rt 0`. It is started with the overlay (`on property:sys.boot_completed=1 && persist.gammaos.nano.overlay=1`) and restarted if it dies (not oneshot). It runs in the default mount namespace (not Nano's bootstrap one), so `/proc` enumerates other processes for the SIGKILL fallback.
- `mkdir /dev/nano 0770 root graphics` for the shared block, `/dev/nano/overlay_hb` (64 bytes on tmpfs). Phase 0 checks that the overlay, in the bootstrap namespace, sees the same `/dev`.
- sepolicy: the same domain as `nano-powerwatch`, plus `service_contexts` for `thimsy_app_control`, with find allowed for Nano's domain (`bootanim`) and the rescue domain. The RG Cube boots permissive, but the rules are written for enforcing devices (`multi_device_plan.md`).

Memory: `mlockall(MCL_CURRENT|MCL_FUTURE)` after start-up, so a stalled, swapping system can't page it out. The two buffers are allocated once at start-up and kept: an opaque RGBX_8888 double buffer at the panel's size (640x480 is 2.4 MB, 720x720 is 4 MB, 1080p is 16 MB; the 1080p devices have 4 GB or more). The label atlas is under 1 MB. Idle CPU is about 0: it blocks in epoll and property waits.

### 4.2 The shared heartbeat

`NanoRescueShm.h` (the overlay maps it read-write, the rescue read-only):

```
struct OverlayHeartbeat {           // 64 bytes, one writer
    uint32_t version, pid;
    uint32_t state;                 // HIDDEN, RAISING, SHOWN, GPU_UNAVAILABLE
    uint32_t summonSeq;             // bumped when a raise is taken
    uint64_t frameSeq;              // bumped after every eglSwapBuffers returns
    uint64_t gpuOpStartNs;          // CLOCK_MONOTONIC when the current GPU section began, 0 when none
    uint64_t lastPresentNs;         // last frame queued
    uint64_t raiseStartNs;          // when the current raise began
};
```

The overlay brackets each frame's GL section (from the first GL call of `render()` to the return of `eglSwapBuffers`) and the other GL calls the watchdog comment names (park and unpark, video teardown) with `gpuOpStartNs`. These are plain atomic stores, with no syscall per frame. `GPU_UNAVAILABLE` is written when EGL init fails (the `NO_INIT` returns in `readyToRun`) or the SF surface control never appears (`overlayInitLayer`'s give-up path).

`displayChangeNs` (the last 8 bytes, test 47) marks a display change under way (`nanorescue::markDisplayChange`): a monitor or dock connecting or leaving, or the overlay moving to another display or rebuilding its surface. The overlay's render loop writes it at the top of each iteration, before the frame, while `mDisplaySettleUntilMs` lasts: 15 s after the dock look (`usbguard::DockSettle`, once a second on the USB-C thread) sees the dock, the DisplayPort alternate mode or the DisplayPort link change (`kDockSettleMs`), and 3 s after `followDisplay0` moves to another display, its layer stack or its monitor/panel target changes, the screens go off or come back, dual screen turns on or off, or `resizeFlingerSurface` rebuilds the surface (`displayMoved`, which also marks at once). A new overlay process starts with none.

The `Launcher` flag says the overlay is up as Nano's home (the wallpaper, no app behind it). The overlay sets it with each presentation mode (`overlayApplyPresentMode`) and clears it on hide. While it is set and the overlay is not hidden (`nanorescue::shownAsHome`), nano-rescue counts Nano's menus as having focus (`nanoShownAsHome`), whatever `fg_pkg` still names, but only while the overlay that wrote it still runs (`Env::overlayRunning`: init has `gammaos-nano-overlay` running with the heartbeat's pid, and the pid is alive) and no drastic-nano session is live (its pid alive). The heartbeat outlives the overlay: the DRM hand-off to drastic-nano and a stop (SIGTERM) end it without a hide, so both now clear the state first (`nanorescue::writerGone`: Hidden, no flags, no GPU section), and a kill or a crash, which write nothing, are caught by the pid.

The `UiOnPanel` flag (dual screen) follows where the overlay's UI draws (`swapUiSurface`, `nanodisplay::uiOnPanel`): set while it is on the panel beside the monitor. It counts only while the overlay is up (`nanorescue::uiOnPanel`: not hidden) and its pid alive; the CPU Quick Menu then goes on the same panel (section 4.4).

### 4.3 When the CPU menu takes over

`NanoGpuStall.h` decides, every 50 ms while a raise is pending or shown, and otherwise only on a summon:

| Condition | Verdict |
|---|---|
| A Quick Menu summon (`show_overlay` 0→1 with `qs_summon`=1; the controller view, 3, stays on the GPU) and `persist.gammaos.nano.rescue.always=1` | **Rescue at once.** The overlay ignores that summon (section 5). |
| A summon, and the overlay's `frameSeq` hasn't advanced within **800 ms** of it | Stall: rescue |
| Shown, and `gpuOpStartNs` older than **750 ms** | Stall: rescue |
| `state == GPU_UNAVAILABLE`, or the overlay pid is dead or not running, at a summon or while it is up | Rescue at once |
| Function button held **2 s** and `show_overlay` unchanged in that time (system_server isn't raising anything) | Rescue at once (D5) |
| Screen off, or `sys.gammaos.nano.setup_active` | Never. A summon that came meanwhile waits for its frame from the moment that ends |
| The GPU section, or the summon's wait for a frame, began within **2 s** after a display-change mark, or one came during it (`kDisplayChangeWindowMs`) | The 750 / 800 ms above become **5 s** (`kDisplayChangeCapMs`), counted from the section's or the summon's own start |

**A display change is a pause, not a stall** (test 47). With the overlay up, a monitor connected at the wake: the dock's USB came up at once, but the DisplayPort link trained 7 s later and held the panel's frames for 1.5 s, and the CPU menu opened for that (`stall`) on a panel that went off half a second later. The marks the rescue counts: the overlay's (`displayChangeNs`, section 4.2), the displays its own layer saw change (`AsyncSurface::displayChanges`: one added or gone, a layer stack moved), and the screen coming on (`sys.gammaos.nano.screenoff` 1→0: the panel's power-on can take 0.7 s). Marks never stretch the 5 s, since it counts from the section's start: a GPU locked during a monitor connect is still caught 5 s after the frame began. The rescue logs `nano-rescue: the display is changing` once per change.

The thresholds are constants in the header, chosen above the overlay's slowest normal raise (the cold XMB build on first raise is excluded: `state` stays `RAISING`, `frameSeq` still advances while it builds because the build bumps the heartbeat) and well under "the device is frozen". They are tuned on the device in Phase 0/6 from the raise-latency log (section 3.2).

The rescue stays up until the user closes it, even if the overlay recovers underneath. The UI is never swapped while someone is using it. While it is up, `sys.gammaos.nano.rescue_active=1`, the overlay doesn't raise or read input, and `drop_input=1` keeps the pad away from the app.

### 4.4 Drawing without the GPU

- A SurfaceControl named `GammaOSNanoRescue`, created hidden at start-up: opaque, full screen on the main screen (the same choice as the overlay, through `NanoDisplayTarget`), Z `0x7FFFFFFF`, the top: above the overlay's `0x7FFFFFF0`, every app, the system UI and Nano's other layers. Frames are drawn with `Surface::lock` / `unlockAndPost` (CPU usage `SW_WRITE_OFTEN`). Gralloc and BufferQueue never touch the GPU.
- **The screen that shows** (test 47: the layer sat on layer stack 4294967295 from the sleep until a 10 s check 8 s after the wake, and the menu opened on the panel, which went off half a second later when the monitor took the main screen). The render thread looks at the displays every second while hidden, four times a second while shown, and as the layer shows (`SfBackend::follow`, after the show so a slow answer never holds the menu back). `nanodisplay::rescuePlace` picks the layer stack: the target's (the monitor while it has display 0, docked or dual screen; the panel otherwise; in mirror mode the panel's, which the monitor shows too), never a blanked one (`kBlankLayerStack`). While the target shows nothing (asleep, blanked half way through a switch) the layer stays where it is; one on no screen yet goes on layer stack 0, which the next main screen shows. A move makes a new layer at the new size, fills its buffers dark, and in one transaction shows it (when the menu is up) and removes the old one; the core then lays the menu out for the new size and paints it again, the dialog too.
- Nano's own Quick Menu (the overlay, Z `0x7FFFFFF0`) follows the main screen through `followDisplay0` (every 250 ms while shown). In dual screen mode over a game it draws on the panel beside the game (`uiOnPanel`); that panel layer now has the overlay's Z too (it had the home's `0x40000001`).
- **Both Quick Menus on one screen.** In dual screen with the monitor as the main screen, while the overlay is up with its UI on the panel (the heartbeat's `UiOnPanel`, section 4.2), `rescuePlace` puts the CPU Quick Menu on the panel too, above the overlay's frozen frame there, so the pads never drive a menu on the other screen. With the panel blanked, or the overlay hidden or dead, the main screen as above. The render thread reads the flag at each look at the displays, so the layer moves within a quarter of a second when the UI does.
- **No GPU in composition either**, on the normal modes. The layer is opaque and covers the whole display, so SurfaceFlinger culls everything under it, and the one visible layer goes to the composer as a DEVICE layer, scanned out by the display controller. Phase 0 checks this in `dumpsys SurfaceFlinger`. Thimsy's global shader and pixel-grid filters must leave this layer alone: they force CLIENT (`layerFEState->thimsySurfaceFilter`, patch Output.cpp). The layer is excluded the same way Nano's own layer is (to confirm in `LayerFE` / `Layer.cpp`, and add the name to that check if it goes by name).
- Known limit: the 4:2:0 monitor mode and DPU1 bypass (`GammaDpuBypass.h`, wider than 1920) compose every layer on the GPU (`setThimsySingleLayer`). There the CPU menu can only appear once the GPU comes back, so the SIGKILL path (section 4.7) and the blind mode below carry it.
- **SurfaceFlinger calls stay off the recovery loop.** The loop that reads the controller, watches the overlay and closes the app paints into a frame of its own memory, and a render thread (`NanoRescueAsyncSurface.h`, SCHED_FIFO just below the loop) alone calls `Surface::lock`, `unlockAndPost`, the show and hide transactions, the frame timestamps and the display checks. When the display is stuck in a buffer call (a dequeue that never gets a buffer back, a post that never returns), only that thread waits: the loop keeps taking input, the present check below runs, and Close still works. The host end-to-end test sticks a fake SurfaceFlinger inside each buffer call.
- Present check: after the first paint (or the attempt, when no buffer could be had), the rescue waits up to 1 s for the frame's present fence (`Surface` frame timestamps). If none arrives (SurfaceFlinger wedged), it goes **blind**: it keeps taking input with the same fixed layout and logs `nano-rescue: blind`. Close is preselected and its dialog still opens on No, so the blind sequence is fixed: **A** (open the dialog), **Right** (Yes), **A** (close). A stray A, or A, A, still does nothing. `HOTKEYS.md` documents the sequence. A blind close is the one way out when SurfaceFlinger itself is stuck behind the app's GPU work.

`NanoCpuRaster`:
- Primitives: an opaque fill, a 50% darken for the selected row's band, a 1-pixel frame, and alpha-blended glyph runs from the atlas. Everything is integer and row-major. There is no per-pixel float.
- **Layout scale**: `s = clamp(min(W, H) / 240, 2, 4)` (after rotation): 640x480 gives 2, 720x720 gives 3, 1080p gives 4. The row height is `18*s`, the text is `16*s` pixels tall, and the margins are `8*s`. A 5-row menu with a title and a status line needs `8 * 18 * s` = 288 px at s=2 (it fits 480), 432 at s=3 (720) and 576 at s=4 (1080). It is centred.
- **Rotation**: drawing goes through a transform for the panel's mount and the current rotation (0/90/180/270, from `sys.gammaos.rotate.state` and the display's install orientation, as `NanoMenuDrm`'s `drmPanelMountRotationDeg` does). The buffer is written in scan-out order, so the composer never has to rotate (portrait panels: RG556, RG405V, the A133P panels).
- **Dirty rectangles**: the first frame draws everything (a full RGBX fill of 1080p is about 8 MB of stores, a few ms on an A55). A move redraws only the two rows that changed in the loop's frame; the render thread copies the whole frame into the layer's buffer.
- Text: at start-up and on a locale change (`persist.sys.locale`), `NanoRescueMenu`'s strings are translated (the shipped i18n JSON, through `NanoI18n`, which is CPU-only) and rasterised once with FreeType from `/system/etc/gammaos-nano/fonts` (the XMB font, plus its CJK and Thai fallbacks) into an 8-bit alpha atlas at the current `s`. Right-to-left labels go through `NanoBidi` first. If FreeType or a font fails, it uses the 8x16 bitmap font scaled by `s` and English strings (D10). Nothing is read from disk during a stall.

### 4.5 The CPU Quick Menu

```
  Quick Menu
  The game isn't responding.            (or: Graphics aren't available. / CPU Quick Menu is on.)
> Close Game                            (Close App; only when an app or game has focus)
  Resume
  Restart
  Power Off
```

- Rows come from `NanoRescueMenu::rows(ctx)`. The Close row uses `nanoclose::label` (section 2.1) and appears under the same rule as the GPU menu's row: `nanofocus::resolve` (section 2.0), computed by the rescue from the same properties. It shows whenever an app or game has focus, launched by Nano or not, and never in Nano's menus. In forced mode at Nano's home, the menu has Resume (meaning "close this menu"), Restart and Power Off. An app that is not running when the menu opens (its package has no process, or the drastic-nano pid is gone) is not the app in front: no Close row, nothing suspended.
- The selection starts on Close when it is shown, otherwise on Resume.
- D-pad and left stick up/down move with wrap. **A** chooses, **B** or the function button means Resume.
- **Close Game/App, Restart and Power Off each open a confirm dialog** drawn by `NanoCpuRaster` over the menu, driven by `NanoConfirm.h` (D12):

```
  Close Game?
  Super Mario World will be closed.
  Anything you haven't saved will be lost.
  [ No ]   Yes
```

  It opens with **No** selected. Left/Right or Up/Down move between the two, A commits, and B or the function button means No. Only Yes acts (section 4.7). No returns to the menu with the cursor on the row that opened it. The name in the body is rasterised when the dialog opens: FreeType, else the bitmap font. The dialog box sits inside the same layout bounds as the menu (section 4.4: at s=2 it is 6 rows, 216 px), so it fits every resolution the menu does.

### 4.6 Input

- The rescue opens the evdev devices itself (`O_RDONLY|O_NONBLOCK`, no grab, like `nano-powerwatch`) and keeps them open, idling in epoll. Device and key names come from `mods/device-keys.json` through `NanoDeviceKeys` (function button, face buttons, ABXY swap).
- It acts on events only while its menu is up or the function button is held (D5). Before showing it sets `drop_input=1`. With SUSPEND (section 4.7), the app gets nothing either way.

### 4.7 Actions, and getting past the stuck app

On showing, the rescue sends SUSPEND for the focused app (its own death token) with a 300 ms timeout. A timeout stops the wait but can't cancel the binder call, so a SUSPEND with no answer counts as maybe frozen: Resume is still sent when the menu goes (the overlay's request queue does the same). Every SUSPEND, RESUME and TERMINATE carries when its caller made it (CLOCK_BOOTTIME), and `thimsy_app_control` carries out only the latest request for a package (`NanoAppSuspendPolicy.Ordering`, checked under `mAm`): a SUSPEND that reaches system_server after the RESUME made to undo it is dropped as `SUPERSEDED` instead of freezing the app again.

Each row below acts only after **Yes** in its confirm dialog (section 4.5), except Resume, which acts at once.

| Row | First try | If system_server doesn't answer within 1 s |
|---|---|---|
| Close Game/App | TERMINATE through `thimsy_app_control`. For a drastic-nano session: thaw, then SIGKILL the drastic-nano process directly. | SIGKILL the package's own processes. The uid comes from `/data/system/packages.list`, and the pids from a `/proc` scan (the `readproc` group); on a uid other packages share (`sharedUserId`), only the processes named `pkg` or `pkg:…` (`NanoRescueProcs.h`). Only when there was no answer: a refusal is final, nothing is killed and the menu stays up. |
| Resume | RESUME, hide the layer, `drop_input=0`. Over Nano's home (opened with the overlay up as the home, or up as the home now) only the layer goes: `show_overlay` and `drop_input` are left to the home, which stays up. With no app to go back to (it exited, before the menu or under it) in Nano's overlay mode, the overlay is raised as the home (`overlay_wallpaper=1`, `show_overlay=1`) and `drop_input` is left set for it. | Undo the binder freeze (`IPCThreadState::freeze(pid, false)`), then write `0` to `cgroup.freeze`, for the package's processes, then hide. The RESUME (made at the thaw) is sent again every second until system_server answers, so its freezer state (the frozen flag and stickiness) follows; a SUSPEND made later wins over it. |
| Restart / Power Off | `sys.powerctl` `reboot` / `shutdown` through init, after setting `sys.gammaos.power_hold=1` as `nano-powerwatch` does (so the display crash guard doesn't take it for a clean end) | The same. It needs neither system_server nor Nano. |

After a Close:
- Killing the app closes its GPU context. Mali, PowerVR and Adreno drivers then stop that context's jobs, which releases a GPU the app was holding. The overlay's blocked GL call returns.
- The rescue watches the overlay's `frameSeq` for 5 s. If it still doesn't advance, it restarts the overlay service (`ctl.restart gammaos-nano-overlay`) and gives the new process 10 s. Meanwhile the CPU menu doesn't open by itself (`show_overlay` is still up and the blocked GPU call still old, so it would come back the moment it was closed); a new summon opens it. If the overlay isn't back after that, the menu opens again, for Restart and Power Off. Init SIGKILLs a process that ignores SIGTERM, so a process stuck in the driver goes away once the driver lets go. The overlay's existing start-up path then raises the home.
- `killing=1` and the launch properties are cleared the same way as in section 2.3, so the home comes back rather than a crash prompt.
- The rescue clears `qs_summon`, so an overlay that leaves Quick Menu summons to it (section 5) raises the home. `show_overlay` is the framework's to raise; when system_server didn't answer the close and the overlay was down, the rescue raises the home itself, as Resume does.

After a Resume over a home that crashed (the overlay's process is gone, or a new one has not written the heartbeat yet), init is starting it again: the new process gets the same 10 s before the menu opens by itself again. The heartbeat still there is the dead process's, often with the GPU section it died in left open.

### 4.8 The overlay's own watchdog

The overlay watchdog stays exempt while `app_launched=1` (an external GPU wedge must not kill Nano and the app). The rescue now covers that case: it is the one that restarts the overlay, and only after the app has been closed and the overlay still hasn't recovered.

---

## 5. Settings: CPU Quick Menu

- **Settings > System Settings > CPU Quick Menu**, Off/On, `persist.gammaos.nano.rescue.always` (default 0). Description: "Opens the simple Quick Menu, drawn without the graphics chip, every time. For testing the menu used when a game locks up the graphics."
- XMB: a row in `kSystemSettingsCh` (`nano/NanoMenuPS3Data.h:110`) plus its `kPs3Bindings` entry (`nano/NanoMenuPS3Menu.cpp` near `:9980-10300`). Legacy tree: `b.toggle("rescue_always", "CPU Quick Menu", SettingSource::kProp, "persist.gammaos.nano.rescue.always", "0")` under System (`nano/NanoMenuSettingsTree.cpp:711`), in the same shape as *Show Display Names* (`:680-681`).
- While it is on, the overlay **ignores** `qs_summon=1` raises (it clears the request and stays hidden), and `nano-rescue` takes them, at the home as well as over apps. The Applications view and the controller view stay on the GPU.
- A test-only fault injection, honoured only when `ro.debuggable=1` or `persist.gammaos.nano.dev=1`: `sys.gammaos.nano.inject_gpu_stall=1` makes the overlay's render thread block inside its bracketed GPU section (before `eglSwapBuffers`) until it is cleared. It is a deterministic "GPU lock" for the device checks, independent of how a given driver treats a hung job.

---

## 6. GPU Lock Test app

`tools/gpu-lock-test/` (package `org.thimsy.gpulocktest`), built by `scripts/build_gpu_lock_test.sh` the way `scripts/build_android_games.sh` builds Android Games (javac, d8, aapt2, zipalign, apksigner; Java with `GLSurfaceView` and GLES 3.0, no NDK). It is **not** shipped in the image. It is installed with `adb install -r out/gpu-lock-test.apk`.

A full-screen activity with five buttons (the fifth, `probe`, measures how long the driver lets a draw run), also selectable by intent (`adb shell am start -n org.thimsy.gpulocktest/.Main --es mode hog`). The activity is exported (it is the launcher's), so any app could send a mode: an intent's mode only starts after **Start** on the device, with Cancel focused. The buttons and the keys 1 to 5 start at once.

| Mode | What it does | What it shows |
|---|---|---|
| `hog` | Every frame draws a full-screen quad whose fragment shader loops N times. N is a uniform, auto-tuned up so one draw takes about 300 ms. It submits without waiting, so the GPU queue is always full. | GPU contention. The overlay must still raise and run smoothly (the freeze takes the app's work off the queue). |
| `hang` | A shader whose loop bound is a uniform set to 2^31 - 1 with a data-dependent exit the compiler can't remove. The job runs until the driver's hard-stop or reset. On context loss it creates a new context and does it again. | A GPU that stays wedged or keeps resetting. The CPU menu must appear and Close must end it. On the RG Cube (test 47) the `hang` and `stall` draws ended within milliseconds and Nano's own Quick Menu opened over them, so they did not reach the CPU menu. That app's loop counter could be 16 bits wide, so the loop itself may have been short: measure again with a newer build, where `probe` shows where a draw stops (tools/gpu-lock-test/README.md). |
| `stall` | After a `hang` draw, the GL thread waits on `glClientWaitSync(…, GL_TIMEOUT_IGNORED)`, and the UI thread waits on the GL thread (`queueEvent` plus a latch). | An app that never answers, with its GL thread stuck. |
| `ui-freeze` | The UI thread sleeps forever. No GPU. | The baseline "unresponsive app". The GPU overlay must handle it with the suspend, and Close must end it. |
| `probe` | Offscreen (64x64), one draw per frame with a loop bound that doubles from 1024 up to 2^31 - 1. Each draw is waited on and read back: how long it took and how many of its pixels it wrote. A draw that writes fewer of its pixels, or a context reset, was cut short: the probe stops there and logs it. A draw still running after 30 s is a real lock, and the GL thread keeps waiting on it. | How long the driver lets one draw run before it ends the job, so `hang` can be made to outlast it. Not a lock-up by itself unless a draw passes 30 s. |

It shows the mode, the frame counter and the per-draw time while it can still draw. It logs under `GpuLockTest`.

---

## 7. Tests

### 7.1 Host C++ (`tests/unit/test_nano_units.py`, g++ against `tests/fixtures/nano_gtest`)

New entries in `PROGRAMS` / `PLAIN`, with their tests under `nano/test/unit/`, also added to `gammaos_nano_unit_tests` in `nano/Android.bp` for Soong:

| Program | Covers |
|---|---|
| `gpustall` (`NanoGpuStall_test.cpp`) | Healthy frames give no stall. A frame stuck past 750 ms gives a stall. A summon with no frame in 800 ms gives a stall, and with one frame at 790 ms it doesn't. A slow first-raise XMB build whose heartbeat keeps moving doesn't stall. `GPU_UNAVAILABLE` and a dead overlay pid rescue at once. Forced mode rescues at once. Screen off and setup are never. The function button held 2 s with no `show_overlay` change rescues, and a hold that PhoneWindowManager answers doesn't. Once rescued, it stays up until closed. A frame that waits 1.5 s on a monitor connecting is no stall, a GPU lock during one still is at 5 s however long the marks go on, a mark during the section counts, an old one gives no grace, and a summon during a change waits 5 s for its frame. |
| `rescuemenu` (`NanoRescueMenu_test.cpp`) | Rows by context: a game gives Close Game first, an app gives Close App first, Nano's home gives no Close row. Initial selection. Wraparound. A, B and the function button. A on Close, Restart or Power Off opens the confirm dialog rather than acting. |
| `confirm` (`NanoConfirm_test.cpp`) | D12: it opens on No. A alone, A then A, and B each give No with no action. Right then A gives Yes. Left/Right and Up/Down toggle without wrapping past the two options. The function button and every auto-cancel event (overlay dismissed, app gone, rescue took over) give No. The package captured at open is the one in the Yes result, even if focus changed since. |
| `focus` (`NanoFocus_test.cpp`) | Section 2.0's table. A game Nano launched has focus: Game. That game opens a browser: App, with the browser as the package. An app started outside Nano while `app_launched=0`: App. The cold-boot home and the overlay already up as the launcher: None, even with a stale `fg_pkg`. A drastic-nano session: NativeGame. `fg_pkg` naming SystemUI, `android`, the Android launcher or ShaderControl (the Nano Keyboard): None. RetroArch from its icon: App. A ROM in RetroArch: Game. A stale `launch_rom` from an earlier launch with a different focused package: App. `frontPkg`: the launched app stands in only before `fg_pkg` is published. `appToReturnTo`: never onto the home or with no task left, back to a game still there or to another app that came up, not to an app that left the front, Nano's pause activity counts as the game, drastic-nano and the standalone PSP clock keep their own lowering. |
| `closelabel` (`NanoCloseLabel_test.cpp`) | Each focus kind against "Close Game" / "Close App", and the name the dialog shows (the game's list name, the app's label, else the package). The landing row (D11) is the row after Close when Close is shown, and row 0 when it isn't. |
| `cpuraster` (`NanoCpuRaster_test.cpp`) | 640x480, 720x720, 960x720, 1024x768, 1280x720, 1920x1080, 480x640, 1080x1920, each at 0/90/180/270. Every row fits on screen, rows don't overlap, scale is 2, 3 or 4 as in section 4.4, text isn't clipped, the selected row's pixels differ from the others, a move redraws only two rows' worth of dirty area, and the output for a rotated panel equals the unrotated output rotated. Timing: a full 1920x1080 frame under 50 ms on the host (a loose guard against an accidental per-pixel slow path). |
| `suspendplan` (`NanoSuspendPlan_test.cpp`) | Section 1.4's table, with focus coming from `nanofocus::resolve`: an app started outside Nano is suspended on a Quick Menu raise; a drastic-nano session takes the native freeze path, not the binder service; which raises suspend, OSK and pop-ups never suspend, hide resumes, close terminates without a resume, `ensureRunning` before a launch, power off or orientation change, requests stay in order (a resume can't overtake its suspend), and repeated raises don't double-suspend. |
| `rescue_e2e` (`test/e2e/NanoRescue_e2e_test.cpp`) | **The GPU-lock case end to end**, below. |

`NanoRescue_e2e_test`, the use case this work is for, with a fake clock, fake input, a memory surface and a recording app-control:
1. A fake overlay render thread maps a real `OverlayHeartbeat` (a temp file), draws frames (bumps `frameSeq`), then enters a GPU section and **blocks on a condition variable it never gets**: the GPU lock.
2. A summon arrives (`show_overlay=1`, `qs_summon=1`, focus `com.retroarch.aarch64` with a ROM).
3. The real `NanoRescueCore` detects the stall at 750 to 800 ms (not before), sends SUSPEND, and draws the CPU menu into the memory surface. The test reads the surface: the top row, highlighted, rasterises "Close Game".
4. Injected **A** opens the confirm dialog: the surface shows "Close Game?" with No highlighted, and nothing is terminated. Injected **A** again gives No: still nothing terminated, back on the menu. Then **A**, **Right**, **A** sends TERMINATE for `com.retroarch.aarch64`. The fake app control then "kills" it, which releases the condition variable. The fake overlay's frames resume, and the rescue sees `frameSeq` advance and doesn't restart the overlay.
5. Variant: the app control never answers (system_server stuck), so after Yes and 1 s the SIGKILL fallback is called with the app's pids (from a fake `/proc` and `packages.list`).
6. Variant: the overlay doesn't recover within 5 s after the close, so the overlay restart is requested.
7. Variant: present fences never arrive, so blind mode. A, A terminates nothing; A, Right, A terminates.
8. Variant: forced mode (`rescue.always=1`) with a healthy overlay, so the menu shows at once, and with no app behind it there is no Close row.
9. Variant: the stuck app is a browser a game opened (`fg_pkg` is the browser, `launch_rom` still set from the game). The row reads "Close App", the dialog names the browser, and Yes terminates the browser, not the game's package.
10. Variant (test 47): the app named by `fg_pkg` is not running. No Close row, nothing suspended. With the overlay's heartbeat saying it is up as Nano's home, no app has focus either, and Resume leaves `show_overlay` and `drop_input` to the home and does not reopen the menu; over an app, Resume clears both. A heartbeat left saying Launcher by an overlay that ended (a dead pid) is not the home: a DS game held by the function button gets its Close Game row and freeze, and an app in front keeps its focus; a live DS session is in front of a home the heartbeat still shows. The app dying under the open menu (the framework sets `show_overlay=1`, `app_launched=0`), or gone before it opened with `fg_pkg` still naming it: Resume raises the home and lowers nothing; over a live app in overlay mode Resume still lowers.
11. Variant (test 47, the screens): the overlay marked a display change and its frame waits 1.5 s: no CPU menu, and none after; a GPU lock during the change opens it at 5 s. The rescue's own marks (its surface saw the displays change, the screen came on) count the same. The menu up when the monitor takes the main screen moves there (through `AsyncSurface` over a fake SurfaceFlinger whose screen switches), laid out for 1920x1080, the dialog too; the screens changed while hidden are looked at as it shows. `NanoDisplayTarget_test` has `rescuePlace` (docked, half way through the switch, dual screen either way, mirror, asleep, never a blanked stack, and the panel beside the monitor while Nano's UI is there); `NanoUsbGuard_test` the dock look's changes; `NanoRescueShm_test` the mark, `writerGone` and the `UiOnPanel` flag.

### 7.2 Host Java (the `tests/unit/test_thimsy_prompt.py` pattern: javac on the pure classes)

`tests/unit/test_nano_app_control.py` runs `NanoAppSuspendPolicy`:
- what may be suspended (D7) and what is refused
- caller validation by uid and cmdline
- auto-resume on caller death
- the sync-while-frozen decision (D6: resume and log)

### 7.3 Repo checks

- `nano/test/i18n_check.py` covers the new strings in all 21 languages.
- A new check in `tests/unit/test_small_scripts.py`'s style that `gammaos-nano.rc` declares `nano-rescue` with its groups, caps, `rtprio` and `memlock`, that it starts with the overlay, and that `nano-rescue`'s `Android.bp` entry doesn't link libEGL or libGLESv2 (the fallback must not be able to call the GPU).
- The existing suites (`tests/run.sh quick`) stay green.

---

## 8. Files

Nano (`nano/`):
- Changed:
  - `NanoMenuOverlay.cpp`: the suspend client in place of SIGSTOP and the marker, `fg_pkg` in place of `dumpsys`, `overlayCloseFocusedApp`, the heartbeat writes, forced-mode routing, `rescue_active`
  - `NanoMenu.cpp`: start the input thread, the GPU-section brackets, fault injection
  - `NanoMenuInput.cpp`: drain the ring
  - `NanoMenuPS3Menu.cpp`: the Close row, `QA_CLOSE_APP`, the binding
  - `NanoMenuPS3Data.h`
  - `NanoMenuSettingsTree.cpp`
  - `NanoMenu.h`
  - `gammaos-nano.rc`
  - `Android.bp`
  - `ps3xmb/i18n/*.json` (21 files)
- New:
  - `NanoAppSuspendClient.{h,cpp}`
  - `NanoSuspendPlan.h`
  - `NanoFocus.h` (who has focus, section 2.0)
  - `NanoCloseLabel.h`
  - `NanoConfirm.h` (the yes/no dialog logic shared by the GPU and CPU menus)
  - `NanoInputThread.{h,cpp}`
  - `NanoRescueShm.h`
  - `NanoGpuStall.h`
  - `NanoRescueMenu.h`
  - `NanoCpuRaster.{h,cpp}`
  - `NanoBitmapFont.h`
  - `NanoRescueCore.{h,cpp}`
  - `rescue/nano_rescue.cpp`
  - tests under `test/unit` and `test/e2e`

Framework:
- New: `gammaos/NanoAppControlService.java`, `gammaos/NanoAppSuspendPolicy.java`
- Changed:
  - `am/CachedAppOptimizer.java`: `thimsySuspendLSP`, `thimsyResumeLSP`
  - `am/ProcessErrorStateRecord.java`: the ANR guard
  - `services/java/com/android/server/SystemServer.java`: registration in Nano mode
  - `system/sepolicy/private/`: `service_contexts`, the service type, find rules for Nano and the rescue

This repo:
- `tests/unit/test_nano_units.py` (new programs) and `tests/unit/test_nano_app_control.py`
- `tools/gpu-lock-test/` and `scripts/build_gpu_lock_test.sh`
- `HOTKEYS.md` (the function button held 2 s opens the CPU Quick Menu when the system is stuck; A, Right, A closes the stuck app even when the screen can't show the menu)
- `README.md` (Close Game/App, the suspend, CPU Quick Menu)
- `patches/thimsy/0001-thimsy.patch`, regenerated

---

## 9. Device checks (RG Cube first, then one Mali-G52, one PowerVR and one 640x480 device when available)

Phase 0 facts (before writing code that depends on them):
1. Freezer: `/sys/fs/cgroup/uid_*/pid_*/cgroup.freeze` exists, and `CachedAppOptimizer.isFreezerSupported()` is true (`dumpsys activity settings | grep freezer`). `am freeze --sticky com.retroarch.aarch64` then `am unfreeze --sticky` on a running game resumes it cleanly. This is a quick proof of binder freeze plus cgroup freeze on this kernel before Phase 1.
2. The Mali driver's hang handling: the `js_*` / `reset_timeout` values under `/sys/class/misc/mali0/device/`, and what `gpu-lock-test hang` does to the overlay today (blocks? for how long?).
3. Composition: with an opaque full-screen RGBX layer on top, `dumpsys SurfaceFlinger` lists it as DEVICE, with global shaders on and off.
4. `/dev/nano` made by init is visible to the overlay in Nano's bootstrap mount namespace.
5. With Nano's menus showing and nothing launched (`app_launched=0`), start an app from outside: `adb shell am start` on Brave, and a USB-attach intent if one is handy. Record whether it appears above the overlay home's opaque layer. Then record whether a Quick Menu summon (the function button) raises the overlay over it at all: several of PhoneWindowManager's summon and Home paths check `app_launched` (e.g. `nanoFunctionHome`, patch line ~203089). If it doesn't raise, phase 2 also changes those checks to the same focus rule, through a shared Java copy of `NanoFocus`'s rules in `NanoAppSuspendPolicy`, host-tested against the same cases.
6. In a RetroArch game, open a link or another app from inside it, then summon the Quick Menu. Record `fg_pkg`, `launched_pkg` and `launch_rom` at that moment: the label rule in 2.0 relies on them.
7. drastic-nano: a `cgroup.freeze` write on its pid pauses it (frame counter and audio stop) and a thaw resumes it cleanly. Record which cgroup its process is in.

Acceptance (each with `logcat -s GammaOSNano nano-rescue GpuLockTest ActivityManager`):
1. Over RetroArch with a 3D core, PPSSPP, Brave and the GPU Lock Test (`hog`): raise the Quick Menu and the controller view. The app's frame counter and audio stop while it is up (`am` STATE shows frozen), and it resumes exactly where it was on close. No ANR dialog after 2 minutes in the menu. The raise-latency line is better than before.
2. Close Game over a RetroArch ROM, Close App over Brave and over `gpu-lock-test ui-freeze`: the dialog opens on No; A, A and B leave the app suspended and back on the menu; Yes closes it (`pidof` is empty) and the home comes back. The row is absent at the cold-boot home, the overlay launcher and ES-DE's home Quick Menu.
3. The OSK over an app's text field still types (the app isn't frozen).
3a. Focus from outside Nano's launcher: in a RetroArch game, open a browser from inside it, raise the Quick Menu. It reads "Close App", the dialog names the browser, and Yes closes the browser while RetroArch stays. At Nano's home, `adb shell am start` an app and raise over it: it is suspended and has a Close App row. A drastic-nano game reads "Close Game", freezes while the menu is up, and Yes ends it.
4. `gpu-lock-test hang` and `stall`, and the fault injection: the CPU Quick Menu appears within about 1 s of the summon. Close opens its dialog on No, and Yes ends the app. The XMB is usable again within 5 s, or after the overlay restart.
5. CPU Quick Menu On: every Quick Menu summon shows the CPU menu, at the home too (no Close row there). Text is readable at 640x480 and at 1080p on a monitor, and right side up on a rotated panel.
6. Kill the overlay while an app is suspended (`kill -9 $(pidof gammaos-nano)` for the overlay instance): the app resumes by itself.
7. system_server stuck (simulated with `kill -STOP $(pidof system_server)` on a test unit): holding the function button for 2 s shows the CPU menu, and Close SIGKILLs the app. Then `kill -CONT`.

---

## 10. Phases

| Phase | Work | Done when |
|---|---|---|
| 0 | Sync `~/aosp-gammaos` to the current patch. Section 9's facts 1-7. | Facts recorded at the top of this file, and thresholds adjusted if needed. |
| 1 | `NanoAppControlService`, `NanoAppSuspendPolicy`, `CachedAppOptimizer` hooks, the ANR guard, sepolicy, the Java host test. | `service call thimsy_app_control` suspends and resumes a game from `adb shell`, and the test passes. |
| 2 | `NanoFocus.h` (and PhoneWindowManager's checks if Phase 0 fact 5 needs it), `NanoAppSuspendClient`, `NanoSuspendPlan.h`, the drastic-nano freeze, removing SIGSTOP and the marker, the Close row and `NanoCloseLabel.h`, the confirm dialog and `NanoConfirm.h`, `overlayCloseFocusedApp`, i18n. | Acceptance 1 (suspend part), 2, 3, 3a and 6. Unit tests pass. |
| 3 | `NanoInputThread`, the raise path without blocking calls, `fg_pkg`, scheduling, the latency log. | Raise latency measured before and after, and no input regressions (chords, OSK, button map navigation, touch). |
| 4 | `nano-rescue`: the shared block, detector, raster, fonts, menu, input, actions, rc. | Acceptance 4 and 7, and the e2e test passes. |
| 5 | CPU Quick Menu setting, fault injection, GPU Lock Test app. | Acceptance 5. |
| 6 | Remaining tests, docs, the regenerated patch, and the device run on more than one GPU family where available. | `tests/run.sh all` is green, and section 9 is done. |

## 11. Risks

- **Binder freeze on a TOP app.** Android freezes cached apps, not the top one. Something might make a sync call into the focused app that matters (for example a provider query from the overlay's own `am`/`cmd` helpers). Mitigation: those calls fail fast instead of hanging, D6 doesn't kill, and acceptance 1 runs the common emulators and Brave for minutes in the menu.
- **SurfaceFlinger stuck on the GPU.** If the app's work blocks SurfaceFlinger's own composition (the GPU-composed monitor modes, or a driver that serialises everything), no layer can be shown until the GPU frees up. Blind mode and the SIGKILL of the app are the way out. The fallback doesn't depend on seeing the menu to work.
- **A driver that never lets go.** If killing the app doesn't free the GPU (a hard GPU hang without reset), only a restart helps. Power Off and Restart in the CPU menu go through init, and `nano-powerwatch`'s 12 s power hold still works.
- **Input thread migration.** Moving every evdev read to one thread touches chords, the OSK and touch. Phase 3 is kept separate so it can be tested on its own.

## 12. As implemented: where it differs from the plan above

- **The service** is `com.android.server.am.ThimsyAppControlService` (in `am`, beside `CachedAppOptimizer`, whose
  locks and freezer calls it needs), registered as `thimsy_app_control` in SystemServer's Nano-mode block. Its
  pure decisions are `com.android.server.gammaos.NanoAppSuspendPolicy` (host-tested by
  `tests/unit/test_nano_app_control.py`).
- **Callers:** root only (`callerAllowed`). The overlay and nano-rescue run as root and could already stop or kill
  any process, so the service gives them nothing new and gives apps nothing at all; no per-uid allowlist.
- **The function-button hold (D5)** opens the CPU Quick Menu only when system_server also fails a ping (500 ms
  timeout, `systemStuck`). On a healthy system PhoneWindowManager raises the Quick Menu on the release and goes
  Home at 3 s, so a hold alone would have opened the CPU menu over a working overlay.
- **The first raise's build:** instead of "frameSeq still advances while it builds", the overlay sets the
  heartbeat's Building flag while it builds the XMB on the CPU, and the detector allows up to 6 s
  (`kBuildCapMs`) while no GPU section is open. The GPU upload at the end of the build is a bracketed GPU section,
  so a GPU lock during it is still caught at 750 ms.
- **PhoneWindowManager** now summons the Quick Menu over any app with focus (`NanoAppSuspendPolicy.appHasFocus`:
  `app_launched`, or a real app on top with the overlay running and the cold-boot home not), and not while the
  CPU Quick Menu is up (`rescue_active`).
- **No dumpsys cross-check:** the raise path reads `sys.gammaos.gamepad.fg_pkg` only; the planned off-thread
  dumpsys comparison was left out (it would only log).
- **Section 3.1's input thread was not built.** The overlay's idle wait (`NanoMenu::idleWait`) already wakes at
  once on input from any device and on any property change (so on a summon), and the summon path no longer
  makes blocking calls (no dumpsys). What is left of 3.1 is input arriving during a long frame, which with the
  app frozen and its GPU work stopped (section 1) is rare; moving every evdev read to a new thread touches chords,
  the OSK and touch (risk 4), and could not be tested on a device here. The overlay keeps its own dedicated render
  thread at SCHED_FIFO 2 (uclamp.min 1024 while shown); nano-rescue is a separate process at SCHED_FIFO 4.
- **Fonts:** nano-rescue loads `/system/etc/nano_xmb/fonts/ps3-rodin-regular.ttf` and Roboto, plus the locale's
  Noto face (CJK, Arabic, Hebrew or Thai) from `/system/fonts`, into locked memory at start-up and on a locale
  change while hidden. There is no `/system/etc/gammaos-nano/fonts`.
- **Rotation:** the layer asks for the display's inverse transform and the CPU draws turned by the panel's mount
  (`ro.surface_flinger.primary_display_orientation`) plus SurfaceFlinger's display orientation.
  `persist.gammaos.nano.rescue.rotate` (0/90/180/270) adds to it for a panel this gets wrong (section 9).
- **No heartbeat, no stall verdict:** when nano-rescue cannot map `/dev/nano/overlay_hb` (the overlay never ran,
  or a different `/dev`), it acts only on the setting, a dead overlay and the hold, never on "no frame".
- **Host tests:** `tests/unit/test_nano_rescue.py` builds every new module's AOSP test with g++ from the patch
  (`NanoFocus`, `NanoCloseLabel`, `NanoConfirm`, `NanoSuspendPlan`, `NanoRescueShm`, `NanoGpuStall`,
  `NanoRescueMenu`, `NanoRescueInput`, `NanoCpuRaster`, and the GPU-lock end-to-end test) and checks the wiring;
  Soong builds the same tests as `gammaos_nano_unit_tests` and `gammaos_nano_rescue_e2e_tests`.

