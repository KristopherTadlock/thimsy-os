# AL-02: Build Nano's shared core for Android apps

- **Stage:** 1, Proof
- **Depends on:** none
- **Main design:** [android_launcher_design.md](../../android_launcher_design.md), sections 4, 11 (R10)
- **Status:** built. The library compiles, links with nothing undefined and passes its checks on GitHub. It has not been loaded or run on a device; pull request 05 does that. "As built" below lists what differs from the design.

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
6. Third-party libraries (FreeType, tinyxml2, libpng, libcurl with TLS) are built from pinned sources with checked hashes, in one CMake file. The licence of each goes into `NOTICE`.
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

## As built
Workflow: `.github/workflows/android-core.yml`. It builds the libraries, then Nano with `ninja -k 0`, so that one run names every file that fails, and then runs `tools/nano-tree/android_build.py`.

| What | Count |
| --- | --- |
| `[core]` files | 136 |
| of these, compiled for the app | 132 |
| of these, left out with a feature that is off (AC-3, zip and 7z, update check, PDF) | 4 |
| files on the drop list, each with its reason | 11 |
| files in `platform/android` | 3 |
| generated stubs for functions and variables of the 15 files not built | 91 |
| stand-in headers used from `compat` | 66 |

The names of the stubs and stand-in headers are in `nano/build/android-build.json`. The build fails on a new one, and on one that is no longer needed, so the lists only shrink. Three more kinds of stand-in are written by hand and are not in that file:

- `compat/ndk/src/gui.cpp`: `BufferQueue`, `GLConsumer` and `Surface`, which video code names. They refuse.
- `compat/ndk/src/platform_only.cpp`: `AServiceManager_checkService`, which Android does not offer to apps. It returns nothing.
- `platform/android/DrmState.cpp`: six variables of `NanoMenuDrm.cpp`. The generated stubs are all zeros, which is wrong for `sDrmFd` (0 is a real file), `sVsyncEnabled` and the rotation matrix. The other three are arrays, which the generator does not make.

Differences from the design:

- **HarfBuzz is not built.** No Nano file uses it. **libpng is**, because shared code reads PNG files with it. TLS is OpenSSL, as on Linux. zlib is the NDK's.
- **Header order** is done with `-idirafter`: `compat` is searched after the whole NDK. `compat/ndk` holds only a header that every file reads first, and the few functions above.
- **Properties.** libc has functions with the same names as Nano's, so that header renames Nano's. A check fails if any Nano file calls Android's. The compiler's own runtime does call `__system_property_get` once, to read the processor's type.
- **Functions newer than Android 11** (moving pictures' later frames, performance hints) are looked up when used. On Android 11 a moving picture shows its first frame.
- **DraStic, libretro and `main.cpp`** were never in `[core]`. They are on the drop list because shared code still names them. Of the 91 stubs, 24 are for DraStic and libretro, 17 for the features that are off, and most of the other 50 are the DRM drawing code.

What later pull requests must know:

- Nothing is exported from `libnano_app.so`. Pull request 08, which has the first Kotlin code, adds the entry points to `nano/cmake/nano_app.map`.
- libcurl has no certificates yet, so every HTTPS request fails until the app gives it a certificate file.
- `nanoTargetViewport` and the other drawing helpers of `NanoMenuDrm.cpp` do nothing here. Pull request 05 has to replace them before anything can be drawn.
- Shared code still has 38 calls to `system()` or `popen()`. They compile, and nothing stops them yet in the app.
