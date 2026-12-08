# padd_settings.d

The padd settings a package adds, without editing `thimsy/padd_protocol.h`
(CU-REG-BUILD, docs/linux/DECISIONS.md). One file per package:
`xform.inc` (PADD-XFORM), `chords.inc` (PADD-CHORDS), `router.inc`
(PADD-ROUTER), `mouse.inc` (PADD-MOUSE), `actions.inc` (PADD-ACTIONS),
`display.inc` (DUAL-2), `leds.inc` (RGB-LED). `fragments.inc` takes each in by `__has_include`.

A fragment holds only these lines, and no include guard (the header reads it
three times):

```c++
// SPDX-License-Identifier: MIT
THIMSY_PADD_KEY(kInvertLeftXKey, "persist.gammaos.gamepad.invert_lx")
THIMSY_PADD_SETTING(kInvertLeftXKey)
THIMSY_PADD_WATCH("sys.thimsy.dock.")
```

- `THIMSY_PADD_KEY(name, value)` declares `thimsy::padd::name`.
- `THIMSY_PADD_SETTING(key)` adds a setting padd reads and Nano's Settings
  row writes: it joins `kPaddSettings`, so Nano's Linux Settings supports it.
- `THIMSY_PADD_WATCH(key)` adds a key, or a prefix ending in `.`, whose change
  wakes padd's loop: it joins `kWatchedKeys`.

The tables' order means nothing: look keys up with `isPaddSetting()` and
`isWatched()`. The header's `static_assert`s refuse a key listed twice and a
setting padd would not hear change. `tools/nano-tree/tests/test_controls_linux.py`
reads the fragments too (padd reads every setting, padd reads no controls key
the tables lack).
