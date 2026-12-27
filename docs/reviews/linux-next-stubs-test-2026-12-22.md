# Adversarial review: `nano/compat/stubs/test/stubs_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (486 lines, 8 tests). At current
linux-next tip `3f3bc53d` the file is 482 lines: four includes
(`cutils/native_handle.h`, `ui/GraphicBufferMapper.h`,
`ui/GraphicTypes.h`, `vndk/hardware_buffer.h`) and their headers are
deleted there; everything else is unchanged and the findings stand at
tip. Deduped against PR #160: the `test_nano_stubs.py` review filed
the budget/declared-names ratchet and its skip shapes, the stubgen
review the generated-stub identity shapes, and the compat-properties
review the layer-1 property store — cited, not re-raised. Below is
this test program: what its eight tests actually pin about the
layer-2 stubs, and what they only appear to.

Evidence: built from a base extract (the test plus the stub sources,
compat `log`/`properties`/`RefBase`/`Thread`/`utils`/`file` and
libthimsy, `-Wall -Werror`, no sanitizers) and run: 8/8 passed. A
combined run of eleven disjoint subject mutations (below) also
passed 8/8. `--gtest_filter='Log.*'` fails, as noted. The real
`stubs.mk` build is ASan/UBSan; that was not reproduced here.

## Architecture verdict

The centre is right and the intent is stated where it is implemented:
every stub header in one translation unit with the compat shims, call
blocks copied from named `[core]` call sites, and the runtime contract
asserted in the shape callers depend on — factories and lookups fail
null, queries fail with defaults a caller can read, out-pointers for
the image reader are nulled even when pre-seeded with a sentinel, the
transform matrix is identity, `AMediaFormat` key strings for mime and
channel-count match Android's. It runs in the full suite
(`tests/run.sh`'s `nano-stubs` suite → `check-stubs`), and
`stubs.mk`'s per-header alone-compile plus `c_headers.c` cover the
self-containment this one-TU file cannot. Weaknesses are coverage
identity: the file's own header promises "every header compiles …
and each stubbed function logs once", but the assertions name a
subset of the headers, a subset of the functions, four of the log
lines, and almost none of the constant values — so the stubs can
drift in exactly the dimensions shared `[core]` code cannot see,
because on Linux both sides of every comparison are the stub.

## Medium-high

### 1. "Each stubbed function logs once" is asserted for four functions, and is not true of the rest

The Log test names four needles (`AMediaCodec_createDecoderByType`,
`getPhysicalDisplayIds`, `IServiceManager::checkService`,
`AServiceManager_checkService`) and then asserts
`logLinesWith("nanostub: ") == logLinesWith("inert stub")` — an
equality between two substrings of the same log format, which holds
however many or few lines were logged, including a stub logging on
every call. Everything else is unpinned: deleting `NANOSTUB_ONCE()`
from `createSurface` stayed green in the mutation run, and the same
holds by construction for the other ~75 expansion sites. Worse, the
promise is not the implementation's shape: only 16 sites in the
headers log at all (eight in `SurfaceComposerClient.h`, one each in
eight other headers); every `Transaction` setter routes through a
silent `noop()`, `getPhysicalDisplayToken`/`getDisplayState`/
`getActiveDisplayMode`/`getStaticDisplayInfo`/`setDisplayPowerMode`/
`destroyDisplay` are silent, `BufferItemConsumer`'s setters and
`releaseBuffer`/`abandon` are silent, `GraphicBuffer::unlock` and
the getters are silent, and the delete functions in `ndk_media.cpp`
are silent. That may be the right design — a Transaction chain
logging thirteen times would be noise — but then the one test whose
name is `EachStubLogsOnce` should pin which functions log and which
are silent, because "a stub reached at run time is visible in Nano's
log" (`nanostub/stub.h`) is the mechanism that tells the owner a
firmware path was taken on Linux. A factory that stops logging, or a
query that starts, is currently invisible to the suite. The capture
also discards the priority, so the warn-in-debug/debug-in-release
split in `stub_log.cpp` is unpinned in either build flavour.

### 2. The Log test is order-dependent and borrows its evidence from earlier tests

`Log.EachStubLogsOnce` itself calls only
`AMediaCodec_createDecoderByType` and `getPhysicalDisplayIds`; the
`checkService` and `AServiceManager_checkService` counts of 1 are
evidence left in the never-cleared `gLog` by the Binder and Hals
tests. Run alone (`--gtest_filter='Log.*'`, probe-verified) it fails
with both counts 0; run after a future test that calls either
function first, it still passes, because once-only is a property of
the stub's static, not of anything this test did. So the test neither
stands alone nor proves the three-calls-one-line shape for the two
borrowed names — it proves the suite ran in declaration order with
those tests present. Deleting the Binder test, or filtering the
suite in CI, turns this red for a reason unrelated to logging; and
the runner in `stubs.mk` greps only `^[0-9]+ tests, 0 failed$` with
no floor and no name pins anywhere, so deleting a whole test (this
one included) is green at 7 tests. The count floor is `stubs.mk`'s
to fix, but this file is where the borrowed-evidence shape lives:
each needle should be called by the test that counts it.

### 3. Declared functions the test never calls, including ones Nano calls

Of the 70 C-style names the stub headers declare, 12 never appear in
the test: `AMediaCodec_flush`, `AMediaCodec_getOutputBuffer`,
`AMediaCodec_queueInputBuffer`, `AMediaCodec_releaseOutputBuffer`,
`AMediaExtractor_selectTrack`, `AMediaExtractor_readSampleData`,
`AMediaExtractor_getSampleTime`, `AImage_getWidth`, `AImage_getHeight`,
`AImage_getPlanePixelStride`, `AImage_getPlaneRowStride`, and
`AHardwareBuffer_describe`. Making `AMediaCodec_flush` and
`AMediaExtractor_selectTrack` return `AMEDIA_OK` stayed green in the
mutation run; the rest are the same shape — a stub that starts
succeeding (or writing through its out-pointer) is unobserved, and
these are precisely the calls a decode loop makes after the creates
this file does assert fail, so a caller that ignores a failed create
meets them with a null object. `AHardwareBuffer_describe` is the
declared-only sibling of the three functions whose types are
`static_assert`ed: its signature can drift from the DRM back end
that defines it and this file still compiles. On the C++ side,
`SurfaceControl` is only ever null here, so `getSurface()`,
`getHandle()`, `isValid()` and `updateDefaultBufferSize()` — all
called from `[core]` (`NanoMenu.cpp`, `NanoMenuPS3Clock.cpp`,
`NanoMenuRender.cpp`, `NanoMenuOverlay.cpp`) — are never copied as
call patterns despite the file's stated method, and
`BufferItemConsumer::abandon()`, the method the stub budget was
raised 404→405 to admit, is never called. Making `isValid()` return
true stayed green. The `[core]` compile catches signature drift in
those four; nothing catches their runtime answers changing.

### 4. Constant values are almost entirely unpinned, and both sides of every comparison are the stub

The test pins `AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM == 1`,
`LayerStack::fromValue` round-tripping, two of the eighteen
`AMEDIAFORMAT_KEY_*` strings, and little else. Changing
`BatteryStatus::FULL` 5→99, `ASENSOR_TYPE_ACCELEROMETER` 1→42,
`LightType::BACKLIGHT` 0→7 and the `AMEDIAFORMAT_KEY_DURATION`
string `"durationUs"`→`"duration"` all stayed green in the mutation
run. The same holds by construction for the pixel formats, usage
bits, rotations, layer flags (`eOpaque`, `eLayerOpaque`), frame-rate
compatibility constants, seek modes, image formats, looper flags and
the remaining sixteen key strings — which exist in a second copy in
`compat/src/ndk_media_ffmpeg.cpp`, tied to this copy by nothing.
This matters because the values are the one part of a stub that
shared code can carry across the seam: a `[core]` file that stores a
`BatteryStatus`, compares a pixel format against a Linux back end's,
or passes a usage bit to the DRM buffer code gets the stub's number
on Linux and Android's on firmware, and no test on either side
compares them. The budget ratchet counts declared names; nothing
counts or pins their values. A table of `static_assert`s against
Android's published values is the obvious shape, and this file —
which already does it for three function types and two key strings —
is where it belongs.

### 5. Failure shapes are asserted as "not success", and several out-parameters are never pre-seeded

Most status assertions are `EXPECT_NE(..., NO_ERROR)` /
`EXPECT_NE(..., AMEDIA_OK)`, so any error value passes, including
one a caller would treat differently — the dequeue-output test is
the honourable exception, excluding
`AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED` and
`AMEDIACODEC_INFO_TRY_AGAIN_LATER` by name, but still accepting any
other negative. Out-parameter discipline is asserted where the
author remembered to pre-seed a sentinel (image reader, window,
image, plane data, graphic-buffer lock, input-buffer size, format
string) and unasserted where they did not: `AMediaFormat_getInt32`/
`getInt64` writing 12345 through the out-pointer while returning
false, and `AImage_getCropRect` filling the rect with 9s while
failing, both stayed green. `BufferQueue::createBufferQueue` is
asserted only on the producer; the consumer is default-constructed
null before the call, so deleting the stub's `outConsumer->clear()`
stayed green — a caller reusing a consumer variable across a
recreate keeps the stale one. `DisplayState`/`DisplayMode`/
`StaticDisplayInfo` are asserted on two or three fields each
(layer stack, orientation, connection type, product info); the
resolution the surface is then created with is whatever the default
mode carries, and `Rect(0,0,0,0).getWidth() == -1` is pinned as a
consequence rather than as a stated contract. `BufferItem`'s fields
other than `mGraphicBuffer`, the `AMediaCodecBufferInfo` the dequeue
fills (passed uninitialised), the sensor event, and
`PhysicalDisplayId::value` are all read by nobody.

## Medium

### 6. The header list is hand-maintained and already a subset

The file includes 51 of the 66 stub headers at base; 15 are absent
(`android/binder_auto_utils.h`, `android/binder_ibinder.h`,
`android/hardware/health/1.0/types.h`, `binder/Status.h`,
`gui/ISurfaceComposerClient.h`, `gui/ScreenCaptureResults.h`,
`gui/SpHash.h`, `hidl/Status.h`, `media/NdkMediaError.h`,
`nanostubs/stub.h`, `system/window.h`, `ui/DisplayId.h`,
`ui/FenceResult.h`, `ui/Rotation.h`, `ui/Size.h`), most arriving
transitively. `stubs.mk`'s alone-compile covers each header's
self-containment, so what is lost is only this file's two other
claims for those headers: that they compile *together* in one TU
with the compat shims in Nano's include order, and that their call
patterns are copied. A new stub header joins the alone-check
automatically (`find`) and this file only if someone remembers; a
removed include here is invisible while a transitive path remains.
The include order is also fixed and alphabetical-ish, where Nano's
files include in their own orders — macro or namespace leakage that
only bites in another order is the alone-check's to catch, and it
compiles each header twice in isolation, never after a sibling.

### 7. Call patterns are hand copies tied to nothing

Each block names its call site in a comment, but nothing checks the
copy against the site: if `NanoMenu.cpp` changes how it calls
`createSurface`, or a new `[core]` file starts calling a stub
differently, this file keeps passing on the old shape. The real
guard is the `[core]` compile against the stubs (syntax-core /
headless), which catches signature drift; what this file adds beyond
that is runtime inertness, and that addition is only as current as
the hand copies. The dead branches are the visible symptom: the
`if (hal)`, `if (hidl != nullptr)` and sensor/perf-hint bodies
compile but never run, so the HAL method shapes are compile-checked
here and their runtime behaviour is asserted nowhere — correct for
inert stubs, but it means `getLights`/`setLightState`/`getCapacity`
returning garbage is unobservable by construction, and a reader
counting lines overestimates the runtime coverage by those blocks.

### 8. The variant that ships on Linux is not the variant tested

`stubs.mk` builds this program without `NANO_MEDIA_FFMPEG`, so the
inert `ndk_media.cpp` definitions are what run. The Linux image
links `compat/src/ndk_media_ffmpeg.cpp`,
`compat/src/imagereader_linux.cpp` and
`platform/linux/media/GlConsumerLinux.cpp` instead — same declared
names, real behaviour. Nothing here is wrong for the stub variant,
but the expectations that look like contract (producer null,
`updateTexImage` fails, identity transform, format keys) are
stub-only facts, and the file does not say so; a reader adding a
call pattern for a media function cannot tell from this file
whether they are pinning the stub, the back end, or both. The media
back end has its own tests elsewhere; the gap is only that this
file's header claims the layer-2 contract without naming the
variant boundary its own subject file (`ndk_media.cpp`) states in
its first comment.

### 9. Smaller items

- `captureLog` installs the sink from a static initializer and
  never restores it; `gLog` grows unbounded and is never cleared,
  which is what makes finding 2's borrowing possible. A stub called
  during another TU's static initialization, before this TU's
  initializer runs, would log to the default sink and be missed —
  none does today, and nothing would notice if one started.
- `FakeMenu` is never run and `binderDied` is never delivered;
  `linkToComposerDeath` failing is asserted, but death-recipient
  registration/unregistration shapes are absent. `Thread` itself is
  layer-1 compat, not a stub, so this is call-pattern coverage only.
- `EXPECT_FALSE(info.connectionType != ui::DisplayConnectionType::Internal)`
  pins the default by double negative; the other
  `StaticDisplayInfo` fields a caller reads (density, supported
  modes) are unasserted.
- The chained-temporary `Transaction` block discards `apply()`'s
  result, matching the overlay call site; the first transaction's
  `apply` failure is asserted, the temporary's is not, so the two
  shapes the file copies have different assertion strength.
- `listener->wait(1, res)` asserts no callback within 1 ms; a stub
  that called back asynchronously just after would pass here and
  then write into `res` after the test moved on. Nothing in the
  stub does this; the assertion is a timing sample, not a contract.

## Cleared

- The centre: factories/lookups null, queries failing with readable
  defaults, image-reader out-pointers nulled against sentinels,
  identity transform matrix, `defaultServiceManager` identity and
  stability, HAL `fromBinder`/`getService` null on both AIDL and
  HIDL shapes, sensor/looper/perf-hint creation failing, and the
  three declared-only `AHardwareBuffer` function types.
- One-TU compilation of the 51 included headers with the compat
  shims under `-Wall -Werror`, including the `Surface*`-as-`void*`
  EGL window shape.
- The suite wiring: `check-stubs` runs this program under
  ASan/UBSan with leak detection and requires the summary line and
  exit 0; `tests/run.sh` includes it in the full suite. The missing
  floor is finding 2's runner half, not a wiring absence.
- Tip delta: the four deleted headers/includes at `3f3bc53d` remove
  dead surface; no finding above depends on them.

## Refactors, in leverage order

1. Pin the log contract as a table: which stub functions log once,
   which are silent, called and counted by the test that asserts
   them, with the priority asserted. This replaces the borrowed
   counts and the format equality, and makes the header's promise
   checkable.
2. Add the missing call patterns and runtime assertions for the 12
   uncalled C functions, `AHardwareBuffer_describe`'s type, and
   `SurfaceControl`/`abandon` — or state in the file why each is
   compile-only. Pre-seed every out-parameter the way the image
   reader block already does.
3. `static_assert` the constant values against Android's (enums,
   formats, usage bits, flags, all eighteen format keys), so value
   drift — the one stub property shared code can carry across the
   seam — fails here instead of on a device.
4. Generate or check the include list against
   `nano/compat/stubs/include` so a new header cannot join the
   alone-check without joining this file, and give `stubs.mk` a
   test-count floor (its file, noted here because this program's
   tests are what it counts).

## Gaps

Static review plus a base-extract build/run without sanitizers (the
real `check-stubs` build is ASan/UBSan; leak/refcount behaviour
under it was not reproduced). Mutation evidence is one combined run
of eleven disjoint mutations, not each isolated. No Android build
was available to compare constant values or call shapes against the
real headers; Android values cited are the ones the stub headers
themselves state or the test pins. Whether syntax-core/headless
compiles every `[core]` call site named here in CI was assessed
from the makefiles, not observed in a CI run. Tip assessed by diff.
