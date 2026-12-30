# Sounds

thimsy-session's Sounds module (`rust/crates/thimsy-session/src/modules/sounds.rs`) plays these
files with `aplay` (SESSION-POWER, `docs/linux/DECISIONS.md` CU-SESSION-POWER; parity-12,
CU-PARITY-12):

| File | Played | Source |
|---|---|---|
| `charging.wav` | outside power comes (Charging Sounds) | AOSP `frameworks/base/data/sounds/effects/ogg/ChargingStarted.ogg` |
| `lock.wav` | before the device sleeps (Screen Lock Sounds) | not imported: Android's Nano mode plays no lock sounds |
| `unlock.wav` | after the wake, once the screen is lit (Screen Lock Sounds) | not imported: Android's Nano mode plays no lock sounds |

`charging.wav` is imported from the Android Open Source Project at tag `android-15.0.0_r1`,
Copyright (C) The Android Open Source Project, licensed under the Apache License, Version 2.0
(http://www.apache.org/licenses/LICENSE-2.0); the licence was checked against AOSP's `NOTICE`
for `data/sounds` at that tag (the Android-specific code notice). `scripts/aosp_sounds.sh`
reproduces it: it fetches the pinned source, checks it, and converts it to WAV, 16-bit,
48 kHz, stereo (the dmix's format), with no other change:

```
ffmpeg -i ChargingStarted.ogg -map_metadata -1 -ac 2 -ar 48000 -sample_fmt s16 -bitexact charging.wav
```

- Source `ChargingStarted.ogg` sha256: `99675f07a622264b1943a2faa87e8aba8a38ebf94b9e9987a25708e3a6b18eb2`
- `charging.wav` sha256: `b10aacc71c7f3cd32e280c22905639e8377dd61650bd3b896c69748bbb6c2151`

The `charging-sounds` marker ships in the same overlay
(`/usr/share/thimsy/features/charging-sounds`), so the file and its marker never ship apart.
`Lock.ogg` and `Unlock.ogg` are not imported: in Android's Nano mode the keyguard is skipped
and SystemUI is never started, so nothing plays the lock or unlock sound there; Linux matches
Android (owner, 2026-12-20), ships no `lock-sounds` marker, and keeps the row hidden.
