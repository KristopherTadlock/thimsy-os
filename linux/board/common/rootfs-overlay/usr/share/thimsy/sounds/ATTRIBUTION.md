# Sounds

thimsy-session's Sounds module (`linux/src/thimsy-session/src/modules/Sounds.h`) plays these
files with `aplay` (SESSION-POWER, `docs/linux/DECISIONS.md` CU-SESSION-POWER):

| File | Played | Source |
|---|---|---|
| `charging.wav` | outside power comes (Charging Sounds) | AOSP `frameworks/base/data/sounds/effects/ogg/ChargingStarted.ogg` |
| `lock.wav` | before the device sleeps (Screen Lock Sounds) | AOSP `frameworks/base/data/sounds/effects/ogg/Lock.ogg` |
| `unlock.wav` | after the wake, once the screen is lit (Screen Lock Sounds) | AOSP `frameworks/base/data/sounds/effects/ogg/Unlock.ogg` |

They are the sounds Android plays on the RG Cube (`/product/media/audio/ui/` on the device), from the
Android Open Source Project, Copyright (C) The Android Open Source Project, licensed under the
Apache License, Version 2.0 (http://www.apache.org/licenses/LICENSE-2.0). Each is converted to WAV,
16-bit, 48 kHz, stereo (the dmix's format), with no other change:

```
ffmpeg -i ChargingStarted.ogg -ac 2 -ar 48000 -sample_fmt s16 charging.wav
```

**Not imported yet.** The catch-up step that wrote the module could not download them (no downloads
in that step). Until they are here the module logs "no ... : nothing played" once per file, and the
feature markers stay out of the image (`/usr/share/thimsy/features/charging-sounds`, and
`lock-sounds` after the Cube check), so the Settings rows stay hidden (TODO.md, SESSION-POWER).
When they are imported: check the licence against the AOSP tree's NOTICE for that folder, add the
three files here, and add the `charging-sounds` marker.
