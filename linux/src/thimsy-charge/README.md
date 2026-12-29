# thimsy-charge

The charge screen of a device a charger switched on (FEATURE-GAPS Y-10; `docs/linux/DECISIONS.md`
CU-CHARGE-SCREEN). MIT, Thimsy's own code (I5). Written in C++, in Rust since 2026-12-29
(`rust/crates/thimsy-charge`, DECISIONS RUST-18). Not tried on a device yet.

## Where it fits

1. A charger is plugged into a switched-off device. The RK817 switches the SoC on.
2. U-Boot (`gpl/board/rk3566/uboot/patches/0900-*`) exports `boot_mode_raw` (0 only on the first boot
   since the power came on) and `pmic_on_source` (bit 6: a charger plug-in). `boot.cmd` adds
   `thimsy.boot_reason=charger` to the kernel command line when both say so.
3. `S00base` records it as the run key `sys.thimsy.boot.reason=charger`.
4. thimsy-session's `Charge` module (`src/modules/Charge.h`) holds Nano before it ever starts and runs
   `thimsy-charge` instead. The deferred services (`rcD`) wait too: they follow Nano's first frame.
5. `thimsy-charge` shows the battery and the level, and ends:
   - Power held 2 s: exit 0. The session starts Nano, without a restart, and the boot goes on.
   - The charger out for 10 s: exit 3. The session powers the device off.
   - No panel or no power key: exit 1. The session boots on. The same when every power key device
     fails later (one in error or gone is dropped from the poll, so the loop never spins on it).

## What it does

| | |
|---|---|
| Picture | A battery outline filled to the level (green, red at 15 % or under) and the level under it (`57%`), white on black, in a 5x7 bitmap font scaled to about an eighth of the height. `?` while the battery cannot be read (its driver may load after the start: the battery is looked for every second for a minute, as Thimsy's Android charger keeps looking). Turned by `--rotation`, `device.json`'s `panel.rotation`, so it reads upright. |
| Screen | On at the start, at a Power press, when the charger is plugged in or pulled, and when the battery is first read after a `?`. Off 8 s after the last of those (or after Power is let go): the CRTC is disabled and every backlight's `bl_power` set to 4. |
| Reads | `/sys/class/power_supply` at each `power_supply` uevent, every 30 s, and when the unplug's 10 s are up. |
| Power key | Every input device named `--power-key` (`device.json` `power.key.match.name`), else every one with `KEY_POWER`, opened and grabbed (`EVIOCGRAB`), so the session never sees a press: a short press would put the device to sleep, and its 7 s hold would power it off. A press made while the system came up, before the key was opened, counts: its 2 s run from the screen's start. A hold that began before the device went off does not: the RK817's driver reports only presses made after the kernel started. |
| Between | `poll()` on the keys and the uevent socket with a timeout to the next deadline. Nothing runs per frame; with the panel off it wakes every 30 s. With `--suspend` the device suspends instead, woken by the RTC alarm for the next read (off until Phase 0, `modules/Charge.h` `kChargeSuspend`). |

Times are Android's off-mode charger's where it has one (the 2 s hold, the 10 s unplug); the 8 s on
screen is a guess at its animation (DECISIONS.md CU-CHARGE-SCREEN-5).

## Command line

```
thimsy-charge [--rotation 0|90|180|270] [--power-key NAME] [--card /dev/dri/cardN]
              [--screen-ms N] [--hold-ms N] [--unplug-ms N] [--poll-ms N] [--suspend]
```

`THIMSY_ROOT` prefixes every path (the session passes it under `--root`). The log is the session's
`/run/thimsy/log/charge.log`.

## Files

In `rust/crates/thimsy-charge/src`:

| Path | |
|---|---|
| `core/charge.rs` | The rules: pure, a clock passed in. |
| `core/supply.rs` | The power supplies' reading. |
| `core/picture.rs` | The picture, the rotation, the font. |
| `core/args.rs` | The command line and the exit codes. |
| `core/tests/` | The core's tests. |
| `io/display.rs` | KMS: the panel's connector and CRTC, one dumb buffer. |
| `io/keys.rs` | The power key's devices, grabbed. |
| `io/uevents.rs` | The uevent socket (`thimsy-base`'s parser). |
| `io/power.rs` | `bl_power`, and the RTC alarm and suspend. |
| `io/sys.rs` | The kernel's calls that only this program makes: the dumb buffer's and evdev's. |
| `screen.rs`, `main.rs` | The loop, and the start. |

## Building and testing

`tests/run.sh rust` runs the core's tests; `rust/build.sh x86_64-unknown-linux-gnu OUT thimsy-charge` builds the
program for a PC. In the image it is one of the programs of `linux/package/thimsy-rust`, in every tier: it
costs nothing on any other boot, since the session reads one key at its start.
