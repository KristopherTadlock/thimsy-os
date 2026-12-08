# PanVK on the RG Cube

PanVK is Mesa's open Vulkan driver for Mali GPUs. Thimsy ships the
[panvk-kbase-android](https://github.com/zenithblue-oss/panvk-kbase-android/tree/panvk-kbase-v26.3.1)
26.3.1 build. It talks to the vendor's `mali_kbase` kernel driver directly.

Until build 43, no game ran with it on the RG Cube. This note says why, and
what was changed. With the change, hakuX runs games with PanVK on the Cube
(2026-12-01: about 60 fps, no GPU faults).

## The device

| | RG Cube |
|---|---|
| SoC | Unisoc UMS9620 (T820) |
| GPU | Mali-G57 MC4, `gpu_id 0x90910010`, Valhall v9 (job manager) |
| Kernel | 5.4.233 |
| Kernel GPU driver | `mali_kbase` r40p0-01eac0, UK 11.36 (Arm's stock driver) |
| gralloc | Arm's reference gralloc4, HIDL `mapper@4.0-impl-arm` only |
| `/dev/mali0` | `crw-rw-rw-`, SELinux Permissive |

Upstream Mesa builds PanVK only for Bifrost v6/v7 and CSF Valhall v10 and
up. Valhall v9 (G57, G78) comes from the fork's `patches/jm-v9`. The fork
tested v9 on MediaTek devices only (Lenovo TB336FU, MT6835, kbase UK 11.38
with MediaTek changes; Pixel 6/6a in Firebase Test Lab).

## What failed

Captured on 2026-12-01: hakuX starting a game with PanVK 26.3.1 on a fresh
Thimsy install. The game ran with sound and a black screen.

PanVK itself started fine:

```
MESA: kbase: JM driver, uAPI version 11.36, page_size=4096
MESA: kbase: stock JM atom layout (stride 72 refused), stride 56
MESA: panvk: gpu_id 0x90910010 variant 0 arch v9 model Mali-G57 ...
hakuX-hle-back: vk: device "Mali-G57 MC4" api 1.3.363 ...
hakuX-hle-back: guest RAM imported zero-copy: 64 MiB ...
```

Every swapchain failed:

```
MESA: [P0A-V19-FULLPLANE] mapper load failed (1 candidate names, first=mediatek)
MESA: [P0A-V19-FULLPLANE] complete metadata unavailable rc=-95; refusing guessed layout
MESA: u_gralloc_get_buffer_basic_info failed
vulkan: vkCreateImage w/ native buffer failed: 3294895293
hakuX-hle-back: present: vkCreateSwapchainKHR 720x720: -1000072003
```

`-1000072003` is `VK_ERROR_INVALID_EXTERNAL_HANDLE`. It repeated about
4,600 times in 30 seconds.

## Why

hakuX and Dolphin load a custom driver through adrenotools. The driver then
sits under Android's own Vulkan loader. That loader makes the swapchain: it
takes buffers from the window and hands each one to the driver as a
`VkNativeBufferANDROID`. The driver must know each buffer's layout
(linear or compressed, stride, offset).

The fork reads the layout from the vendor's gralloc mapper. It can load the
new stable-C mapper (`mapper.<name>.so`, vendor API 34 and up), which
MediaTek devices have. The Cube's vendor image only has the older HIDL
mapper. An app can't load that one, so the fork's `android/016` patch
compiles that path out. With no mapper, the fork refuses to guess the
layout, so every buffer fails. Guessing could be wrong: Arm's gralloc may
compress buffers with AFBC.

So the GPU was never the problem. Nothing reached the screen.

Once the buffers worked, a second problem showed up: hakuX crashed in
`vkAcquireNextImageKHR` (`vk_common_AcquireImageANDROID` →
`vk_common_ImportSemaphoreFdKHR` → `vk_sync_create`, null pointer).
Android's loader hands the driver each buffer's fence as a sync file, and
wants one back after each frame. PanVK on kbase makes sync files through a
CSF queue (the fork's `csf-v11/075`). The G57 is a job-manager GPU, which
has no such queue, so PanVK turns sync file export off on v9. Mesa then
offers no semaphore type for sync files at all, and the acquire used a null
type. The fork's own tests never hit this: its apps load PanVK directly and
use PanVK's own swapchain, not Android's.

## The fix

A clone of the fork, branch `thimsy/g57-arm-gralloc` (not pushed yet),
patch `patches/arm-gralloc4/0001` (applied last by
`scripts/prepare-rc5-tree.sh`). It changes `src/vulkan/runtime/vk_android.c`.

**Buffer layout.** Arm's gralloc names, in two vendor properties, the usage
bits that turn AFBC off:

```
ro.vendor.arm.gralloc.no_afbc_usage_flags = 0x20000000
ro.vendor.arm.gralloc.no_afbc_usage_mask  = 0x60000000
```

1. When the device has no stable-C mapper (`mapper.<name>.so`), PanVK adds
   these bits to the usage it reports. Android 14's loader takes the
   swapchain's usage from the AHB usage query
   (`VkAndroidHardwareBufferUsageANDROID`); older loaders use
   `vkGetSwapchainGrallocUsage(2)ANDROID`. Both get the bits. The buffers
   are then allocated uncompressed and linear.
2. When the mapper path refuses a buffer, PanVK accepts it as linear at
   offset 0 with the buffer's stride. It does so only if the buffer's usage
   has the no-AFBC bits, the format is single-plane RGB, and the dma-buf is
   large enough. Every other buffer is still refused.

**Sync files.** Only when no sync type can export sync files:

3. The acquire imports the window's fence directly, as the temporary
   payload of the semaphore and fence. PanVK's sync type can import.
4. The present waits on the CPU for the frame's GPU work, then gives the
   compositor no fence (`-1`, ready). This costs some speed. A faster way is
   kbase's own JM fence atoms (`BASE_JD_REQ_SOFT_FENCE_TRIGGER`).

Devices with a stable-C mapper, or whose sync type exports sync files,
behave as before.

## Performance

**Per-submit cache clean.** On v9, PanVK cleans the CPU cache of every
host-visible buffer before each GPU submit (`PANVK_KBASE_IMPORT_SYNC`, on
by default for v9; the GPU is not IO-coherent). The cost grows with buffer
size. In hakuX's video scenes it took 180 to 195 ms of every second
(`present: ... the presenter's submits held it 193.1 ms/s`), and videos
hitched. With the clean off (`adb shell setprop
debug.mesa.panvk.kbase.import.sync 0`, then restart the game), submits took
2.6 ms/s, and videos played smoothly with a correct picture. That test does
not prove the clean is never needed: a game whose CPU writes sit in the
cache could show stale data. A real fix should clean only buffers the CPU
wrote, or map those buffers uncached.

**GPU time.** In a heavier scene, hakuX ran at about 22 fps with frames
late at the GPU (`GPU late: done 53 ms after the write`). Arm's own driver
does no better there: the same spot with MaliSX2 0.6.1 (Arm r44p1 repacked)
ran at 21.3 fps.

| Same spot, hakuX | fps | waits for GPU passes |
|---|---|---|
| PanVK thimsy3 (clean off) | 21.3 to 22.9 | 300 to 350 ms/s |
| MaliSX2 (Arm r44p1) | 21.3 | 340 to 380 ms/s |

So in that scene the G57 itself is the limit, and PanVK keeps up with Arm's
driver.

**Open: a stall at game start.** Halo 2 (title `4d530064`) hung after its
first frame on one start: the GPU idle with all work done, the emulated CPU
calling `NtYieldExecution` about 51,000 times a second. The next start
stalled for 7 seconds the same way (`vCPU starved`), then ran at a steady
30 fps. No driver errors either time. Later in the same run it stalled
again mid-game: the decoder waited on the game's GPU interrupt handler,
with all GPU work done. With MaliSX2, Halo 2 played without stalls, so
PanVK is involved. These runs had the per-submit clean off.

**Open: a lockup.** With the clean back on, Halo 2 on PanVK locked up the
whole Cube once and needed a forced restart. The restart went through
charger mode, which overwrote pstore, so nothing recorded the cause. (The
load average of 16 to 17 seen just before means nothing: the Cube sits at
about 18 when idle, from vendor kernel threads in D state.)

A repeat with logcat and `dmesg -w` streamed to the PC: the clean on,
videos hitched again, and Halo 2 got further. It still stalled twice and
recovered: 7.3 s (`decoder waited ... on the guest's GPU interrupt
handler`) and 13 s (`decoder waited 12757 ms for the flip (display)`).
During both the GPU had finished everything (`GPU 2033/2033`), hakuX's
render thread was idle, and its presents were not blocked. The kernel
logged no GPU faults, resets or hung jobs. So the clean is not the cause;
it changes how badly the stalls end. The link between PanVK and these
stalls inside hakuX's flip and interrupt path is not known yet.

A backtrace of every hakuX thread during a stall (`debuggerd -b`): the
emulated CPU was in hakuX's report gate (`rpt_access`,
`hw/xbox/hle/mem/barrier.c`), waiting for a visibility test's result; the
decoder waited at a trap for the game's interrupt handler; the render
thread was idle; only hakuX's timeline watcher was inside PanVK, in an
ordinary `poll()` for a job's completion. hakuX already sends unsent tests
to the GPU when its decoder stalls (`hle_pbd_idle`), and only 25 gate waits
timed out in the session, so the gate alone does not explain stalls of 7 to
13 s. Next: hakuX's counters for the same part of Halo 2 on MaliSX2 and on
PanVK, side by side.

**Video hitching, fixed (thimsy4 and thimsy5, tested).** PanVK allocated every
host-visible buffer from ION with `ION_FLAG_CACHED`, so the CPU's writes sat
in its cache and v9 cleaned every such buffer before each submit. thimsy4
allocates the HOST_COHERENT ones (no `WB_MMAP`) without `ION_FLAG_CACHED`:
ION maps them write-combined, CPU writes reach memory, and they leave the
per-submit clean list. A `dsb st` before each submit drains the CPU's write
buffers. The HOST_CACHED type keeps its flush and invalidate.
`PANVK_KBASE_ION_UNCACHED=0` brings back the old behaviour.

thimsy4 alone took submits from 190 to about 97 ms/s: PanVK still cleaned
one imported buffer in full before every submit, hakuX's 64 MiB guest RAM
(an AHB it imports). hakuX already cleans the pages the game dirtied
(`dc cvac`, `hw/xbox/hle/mem/barrier.c`), and an imported buffer is the
writer's to keep coherent. thimsy5 stops cleaning imported dma-bufs on JM
(`PANVK_KBASE_IMPORT_SYNC_EXTERNAL=1` cleans them again).

Halo 2 on the same Cube, one session each:

| | thimsy3, clean on | thimsy4 | thimsy5 |
|---|---|---|---|
| hakuX submits, ms of every second | 80 to 190 | 63 to 158 | 3 to 14 |
| report gate: waits, total time | 4,015, 34.9 s | | 145, 0.75 s |
| report gate timeouts | 25 | | 0 |
| fps in game / menus and video | 30 / hitching | 30 / small hitches | 30 / 46 to 60 |

The slow submits also made Halo 2's visibility-test results late, which is
what filled hakuX's report gate. With thimsy5 one short stall was left early
in the session (1.6 s, the decoder waiting on the game's interrupt
handler).

**Hitching from GPL, fixed (thimsy7).** With thimsy5, Conker (`4d530051`)
still hitched, while MaliSX2 did not, with equal submit time and MaliSX2
keeping hakuX waiting on the GPU longer. The difference was what each
driver offers: PanVK `gpl=1 eds3=1 m5=1`, MaliSX2 `gpl=0 eds3=0 m5=0`. With
GPL (`VK_EXT_graphics_pipeline_library`) hakuX links pipelines on its
render thread, counting on fast linking; on v9 PanVK's link is not fast,
so the render thread stalled, frames came late and the game waited.

| hakuX, after boot | GPL on (thimsy5) | GPL off (thimsy6/7) |
|---|---|---|
| Conker: stalls | 10 | 0 |
| Conker: `UI missed` frames | 10 | 2 |
| Conker: fps | 50 to 60 with dips | steady 60 |
| Halo 2: frame-200 interrupt stall | 1.6 s | 0.55 s |
| Doom 3 (`41560020`) | | 60 fps in menus, 30 in game; 6 short stalls, 2 at boot |

thimsy7 offers no GPL on v9 by default; hakuX then builds whole pipelines in
the background, as it does on Arm's driver, and caches them
(`hle_pipeline_cache`), so a game hitches the first time it meets a new
pipeline, less on later runs. Switches: `PANVK_GPL=1` (GPL on),
`PANVK_EDS3=0`, `PANVK_M5=0`; on Android also `debug.mesa.panvk.gpl`,
`.eds3`, `.m5`. Halo 2's remaining small hitches are mostly the game flipping
late (`guest flipped ... after its vblank`); not yet compared with MaliSX2.

**Not PanVK: Fable's long first load.** Fable (`4d5300d1`) paused for 40 s
and more after its intro, on PanVK and on MaliSX2 alike, with the GPU idle
and the game creating files in hakuX's hard-disk cache (`Partition3`). Game
Settings > Move Emulator Files to microSD had moved hakuX's `native` folder
(hard disk, save states, caches) to the card: exFAT mounted `dirsync`,
reached through FUSE, 94% full. Writes there are slow, and Xbox games fill
the cache partitions (X/Y/Z, `Partition3` to `5`) on first boot. A fresh
install without the move keeps the hard disk on internal storage and does
not pause. The cache is on the card on purpose, so it is shared (other
installs and devices reuse it); the slow fill is a first-boot cost, not a
driver fault.

Later Fable hung for minutes after frame ~70 with the hard disk on the card,
on PanVK and on MaliSX2 alike, also on a fresh disk (`debug.hakux.hdd`),
with no card I/O at all during the hang. With the hard disk on internal
storage it boots and runs at 30 fps. So it is a file behaviour of hakuX's
disk on exFAT through FUSE (last step before the hang: Fable sets
`graphics.big`'s size, writes it, reopens it), not PanVK. Followed up in the
microSD research.

**Fable slow and freezing, fixed (thimsy8).** With the hard disk on internal
storage, Fable ran at 13 to 25 fps on PanVK and froze after about 30 s (the
game's CPU spinning, nothing for the GPU). It runs thousands of visibility
tests a second, each one a GPU occlusion query, and hakuX's report gate gave
up on 88 results in one run. hakuX's live switches `debug.hakux.visoff=1`
and `debug.hakux.visall=1` (no GPU queries) brought it to its 30 fps cap.
The cause: on v9, `vkCmdEndQuery` closed the current batch, splitting the
render pass at every query end (fragment job, tile writeback and reload).
The fork already defers query ends on Bifrost v6/v7 (jm-v7 100, plus jm-v7
088 for `vkCmdBeginQuery`); thimsy8 turns both on for v9, with up to 256
deferred ends per batch.

| Fable on PanVK | thimsy7 | thimsy8 |
|---|---|---|
| fps | 13 to 25 | 30, a few dips to 26 |
| report gate | 3.8 s waiting, 88 timeouts | 0.77 s, 9 timeouts |
| freeze | after ~30 s | none in 2,400+ frames (568k visibility tests) |

The fork patch is now one file, `patches/arm-gralloc4/0001-anbernic-rg-cube-mali-g57.patch`
(commit `529e2c2b`), made against the series tip; it covers all six fixes.

## Building

The fork's scripts plus a Docker image (`docker/android-build/Dockerfile`
in the fork clone: Ubuntu 24.04, LLVM 18, meson 1.6, NDK r27c):

```
docker build -t panvk-android-build docker/android-build
docker run --rm -v <work>:/work -w /work/fork panvk-android-build \
  sh -c 'MESA=/work/mesa scripts/build-android.sh --profile g57-v9-jm'
```

`<work>` holds `mesa` (Mesa `5a07217f` prepared by
`scripts/prepare-rc5-tree.sh`) and `fork` (the fork clone). The first build
takes about 6 minutes on the laptop; later ones rebuild only what changed.

## Status

- [x] Test driver built (`Mesa-PanVK-26.3.1-thimsy8.zip`, all fixes)
- [x] hakuX game shows a picture on the Cube: about 60 fps, no GPU faults
- [ ] Picture checked for rendering errors over a longer play
- [x] Dolphin loads PanVK (thimsy8: its GPU driver setting, swapchain `LINEAR`, the sync fallbacks active). F-Zero GX renders wrongly there on every driver (PanVK, MaliSX2, Mali), so that is Dolphin 2609-197 or the game, not PanVK.
- [ ] Game Driver slot (`org.thimsy.panvk`) tested with an app
- [x] Build 44 ships thimsy8: `mods/added-apps.txt` (the zip) and
      `mods/48-panvk.sh` (its library, for the Game Driver slot)
- [x] thimsy8 published as a release of the owner's fork of
      panvk-kbase-android (tag `panvk-kbase-v26.3.1-thimsy8` at 529e2c2b,
      a pre-release, 2026-12-02), where the build downloads it. Test 44's
      build downloaded it and its sha256 checks passed.

### Shipping

The build downloads `Mesa-PanVK-26.3.1-thimsy8.zip` (sha256
`f1a80789b87baf9a5d7cab81eaba5361321d45cc04b0274f25cd6e00e6704aec`), the
only asset of release `panvk-kbase-v26.3.1-thimsy8` in the fork
`KristopherTadlock/panvk-kbase-android`. `mods/added-apps.txt` copies it to
`/sdcard/GPU Drivers`; `mods/48-panvk.sh` takes its `libvulkan_panfrost.so`
(sha256 `2139e04f1a0a05403de2aa8b8d98571b1ed9a31f0fff1ba42b8931a91589690f`)
for the Game Driver package. `mods/47-hakux-folder.sh` makes the zip
hakuX's driver in use at first boot on a Mali GPU (README), on both bases.
The library is built for the Cube (`PLATFORM=ums9620`, the fork's
`thimsy/g57-arm-gralloc` branch), but setup checks only for `/dev/mali0`:
another Mali device needs its own build or no PanVK default
(multi_device_plan.md).

The tag is commit `529e2c2b` on the fork's branch `thimsy/g57-arm-gralloc`:
the five Thimsy commits on panvk-kbase-android 26.3.1. They add
`patches/arm-gralloc4/0001-anbernic-rg-cube-mali-g57.patch`, which
`scripts/prepare-rc5-tree.sh` applies after the series, and the Docker image
in Building.

Test builds 1 and 2 are not worth keeping: build 1 still failed the
swapchain (the loader read the usage from the AHB query), and build 2
crashed in the acquire.

## Dolphin

Dolphin 2609-197 (commit 41799046) shows its GPU driver setting when
`/dev/kgsl-3d0` or `/dev/mali0` exists, so it can load PanVK on the Cube.
If the driver fails to load, Dolphin quietly uses the Mali driver. To see
which driver a running game uses:

```
$p = adb shell pidof org.dolphinemu.dolphinemu; adb shell "su -c 'cat /proc/$p/maps'" | Select-String 'vulkan|panfrost|GPUDriver|mali'
```

A `libvulkan_panfrost` path means PanVK. Only `/vendor/...` Mali libraries
means the fallback.
