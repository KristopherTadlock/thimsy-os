# AL-02: Build Nano's shared core for Android apps

- **Stage:** 1, Proof
- **Depends on:** none
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 4, 11 (R10)
- **Status:** design for review. No code yet; code follows in this pull request after the review.

## Goal
`nano/`'s shared code compiles as a native library with Android's NDK, for 64-bit ARM, without AOSP. No screen yet.

## Today
- `nano/CMakeLists.txt` builds the Linux and host platforms (`NANO_PLATFORM` is linux, host, all or none). Its comments already name the app as a later target.
- `nano/build/sources.txt` and `sources.d/*.txt` list each source once, by section: `[core]` is the shared part.
- `nano/compat` supplies what Linux lacks: Android's property calls, logging, threads, reference counting and image decoding, over `libthimsy`.
- In the first plan's Phase 0 test, 26 files compiled unchanged with the NDK and 17 more needed small header stand-ins.

## Design
1. `NANO_PLATFORM=android`, chosen when CMake runs with the NDK toolchain. API level 30, `arm64-v8a` only.
2. A new `[android]` section in the source lists for `nano/platform/android`, and an `[android-drop]` list for core files the app never needs: the DRM code, `DrasticRunner`, `DrasticGpu3d`, `LibretroRunner`, `FakeJNI`. DraStic files are being removed in open pull requests 164 and 169; whatever they remove leaves this list.
3. Header order matters. `compat` has stand-ins for `<android/log.h>` and similar headers. For the app, the NDK's own headers win, and only what the NDK lacks comes from `compat`. This is a separate include folder, not a change of order for Linux.
4. Properties go through the same `libthimsy` store as on Linux. The app never reads or writes Android system properties by these names.
5. Images decode with the NDK's `AImageDecoder` (API 30). Media stays off in this pull request.
6. Third-party libraries (FreeType, HarfBuzz, tinyxml2, libcurl with TLS) are built from pinned sources with checked hashes, in one CMake file. The licence of each goes into `NOTICE`.
7. `nano/platform/android` starts with a `createPlatform()` whose classes answer "not available", so that the library links.

## Files
- `nano/CMakeLists.txt`, `nano/cmake/android.cmake`
- `nano/build/sources.d/android.txt`
- `nano/compat/ndk/**`
- `nano/platform/android/**`
- `tools/nano-tree/upstream.json`: `platform/android/**` and `compat/ndk/**` join the fork-only list, so none of it enters the firmware patch

## Tests
- The library links with no undefined symbols allowed.
- A test that every `[core]` file is either built for the app or on the drop list with a reason.
- The Linux and host builds produce the same object list as before.

## Done when
- The NDK build passes on GitHub.
- Linux, host and firmware sources are unchanged in behaviour.

## Risks
- Files outside the drop list may still need SurfaceFlinger or binder headers. They get a stand-in only as a short-term step, and the list of stand-ins is counted so it can only shrink. Pull request 05 removes most of them.
