# Hardware video decoding on Linux (OA-64, A59)

Date: 2026-11-30; the media back end added 2026-12-08 (CU-MEDIA-CORE). Status: written, not built and not tested on a device. The C++ is uncompiled (OA-36).

Decision OA-64 (A59): the Linux build decodes video in hardware through the V4L2 request API, with software decoding only as the fallback. This note says what decodes in hardware on RK3566, which parts do it, and how the fallback works. The background research is `research/media-decode.md`.

## What decodes in hardware on RK3566

The RK3566 has two decoder blocks. Both are V4L2 *stateless* decoders: the kernel keeps no decoding state, and the player sends each frame's parsed headers with the data in a media request.

| Codec | Block, driver | Today (mainline) | Largest size | Bit depth |
|---|---|---|---|---|
| H.264 | VDPU2, `hantro_vpu` | hardware | 1920x1088 | 8 |
| MPEG-2 | VDPU2, `hantro_vpu` | hardware | 1920x1088 | 8 |
| VP8 | VDPU2, `hantro_vpu` | hardware | 3840x2160 | 8 |
| HEVC | VDPU346, `rkvdec` | hardware with our patches (CU-VP9), untested | 4096x2304 | 8 (10-bit in software) |
| VP9 | VDPU346, `rkvdec` | hardware with our patches (CU-VP9-9); decodes measured on an RG ARC-D | 4096x2304 | 8 (10-bit in software) |
| H.264 above 1080p | VDPU346, `rkvdec` | software; `rockchip_vdec.vdpu346_h264=1` offers it | 4096x2304 | 8 |
| MPEG-4 Part 2, DivX, MJPEG | none | software | | |
| AV1 | none | software, with dav1d | | 8, 10 |

Sources, read 2026-11-30: mainline `rockchip_vpu_hw.c` (`rk3568_vpu_variant` uses `rockchip_vdpu2_dec_fmts`: H.264 and MPEG-2 to `FMT_FHD` 1920x1088, VP8 to `FMT_UHD` 3840x2160, at least 48x48); mainline `rkvdec.c` matches rk3288, rk3328, rk3399, rk3588 and rk3576 only. The VDPU346 is not in mainline. Christian Hewitt's posted series (v3, January 2026, under review) adds H.264 and HEVC; VP9 comes from further patches (`vp9-vdpu346.md`). Both are in `linux/gpl/board/rk3566/linux/patches/` (DECISIONS.md CU-VP9), compiled and not run on a device.

So a game's video snap (usually H.264 in mp4, at most 640x480) and most theme videos decode on Hantro, and HEVC and VP9 files on `rkvdec` (on by default, CU-VP9-9).

**Turning the VP9 and HEVC decoder off:** `thimsy-prop set persist.thimsy.video.vdpu346 off` and restart (or `rockchip_vdec.vdpu346=0` on the kernel's command line). They then decode in software.

**The browser** reaches the decoders by second nodes in `/dev/v4l` (`D25video`), which WebKit's sandbox binds.

A video the CPU cannot decode in time still plays, with no picture left out: each one is shown as soon as it is decoded and the sound goes on at its own speed, so the picture falls further and further behind the sound. That is the same for AV1, HEVC and VP9. Which sizes an RK3566 decodes in time is not measured yet.

## The parts

### Kernel: `linux/board/rk3566/linux.d/00-base.fragment`

`CONFIG_VIDEO_HANTRO=y` and `CONFIG_VIDEO_HANTRO_ROCKCHIP=y` (ROCKNIX has Hantro as a module, and the image loads only the modules `device.json` names), `CONFIG_VIDEO_ROCKCHIP_VDEC=y` (binds once the kernel knows the VDPU346), the media core they need (`MEDIA_SUPPORT`, `MEDIA_PLATFORM_SUPPORT`, `MEDIA_CONTROLLER`, `VIDEO_DEV`, `V4L_MEM2MEM_DRIVERS`), `ROCKCHIP_IOMMU`, and the DMA-BUF system heap. There is no request-API option to set: `MEDIA_CONTROLLER_REQUEST_API` left Kconfig in 2021, and the request code is part of the media core. `kernel-critical.conf` holds the decoder options for RK3566, so `thimsy-import`'s conformance check fails an import that loses them. `test_defconfig.py` checks the fragment.

### FFmpeg: `linux/gpl/package/thimsy-ffmpeg/`

- FFmpeg 9.0, as ROCKNIX builds it. Buildroot's own `ffmpeg` (6.1.5) is too old for the request-API series and is never selected with it.
- The patch: Jonas Karlman's V4L2 request API series, 13 patches (the `v4l2request` hwdevice, its media-device probe through libudev, the MPEG-2, H.264, HEVC, VP8, VP9 and AV1 hwaccels), as ROCKNIX carries it in one file, `packages/multimedia/ffmpeg/patches/v4l2-request/0001-v4l2-request.patch`, at ROCKNIX commit `1958e9c97f57e6873c31fbc3518d64843832d270`. The recipe downloads it at the first build (`THIMSY_FFMPEG_PATCH`); its hash goes into `thimsy-ffmpeg.hash` then. The same series is Karlman's branch `v4l2-request-n8.1` and FFmpeg's draft PR 20847, not merged upstream. Drop the patch when upstream FFmpeg has the hwaccels.
- An LGPL 2.1+ build (no `--enable-gpl`, `--enable-nonfree` or `--enable-version3`), with `--enable-v4l2-request --enable-libudev --enable-libdrm`, the hwaccels for H.264, HEVC, VP8, VP9 and MPEG-2, dav1d for AV1 (FFmpeg's own AV1 decoder needs hardware; the image has dav1d for AVIF pictures anyway), and only the decoders, demuxers, parsers and bitstream filters Nano's formats need (`h264_mp4toannexb` and `hevc_mp4toannexb`: Nano's extractor gives Annex B samples, as Android's does). The AC-3 and E-AC-3 decoders are Linux's `NanoAc3` (Android keeps liba52). libudev is libudev-zero (the image has no udev daemon).
- The tarball's hash is ROCKNIX's (`thimsy-ffmpeg.hash`); the patch and the licence files get theirs at the first download.
- In every tier's userland. Dev images also get the `ffmpeg` and `ffprobe` programs (`BR2_PACKAGE_THIMSY_FFMPEG_TOOLS`), for the checks below.

### Nano: `nano/platform/linux/media/`

Nano plays video itself, inside its own GL scene, so there is no player such as mpv to configure. Nano links FFmpeg's libraries (OA-24) behind the NDK media calls it makes on Android (CU-MEDIA-CORE), so `NanoVideo`, `NanoAudio` and `NanoMenuVideo` are the same code on both builds:

| File | What it does |
|---|---|
| `nano/compat/src/ndk_media_ffmpeg.cpp` | AMediaFormat, AMediaDataSource, AMediaExtractor (libavformat) and AMediaCodec (libavcodec, libswresample): the calls Nano makes, as Android's behave. Hardware decoding follows the policy below; audio comes out as 16-bit stereo at most |
| `nano/compat/src/imagereader_linux.cpp` | AImageReader and AImage: NanoVideo's YUV path (only with `persist.gammaos.nano.vid.yuv=1` on Linux) |
| `GlConsumerLinux.cpp` | BufferQueue, GLConsumer and Surface for NanoVideo's external texture: imports a hardware frame, or draws a frame in memory with `YuvCopy` |
| `YuvCopy.{h,cpp}`, `YuvLayout.{h,cpp}` | The copy path: NV12, P010, I420 and 10-bit I420 drawn by one shader into an RGBA texture that becomes the external texture's image. Host tests: `tests/yuvlayout_test.cpp`, and `tests/yuvcopy_test.cpp` with `GlConsumerLinux.cpp`, hardware frames included, over a stand-in EGL and GLES |
| `MediaSink.{h,cpp}` | The windows a codec can render into, and the copy to memory |
| `MediaMime`, `MediaCsd`, `Ac3Frame` | MIME types and codec names, Android's csd and FFmpeg's extradata, AC-3 frame headers. Host tests: `mediamime_test`, `mediacsd_test`, `ac3frame_test`; `media_test` decodes fixtures through the NDK calls where the host has FFmpeg 6.1 or later, as GitHub's runner does |
| `NanoAc3Ffmpeg.cpp` | `NanoAc3` on libavcodec's AC-3 and E-AC-3 decoder |

These files decide and do the hardware part:

| File | What it does |
|---|---|
| `HwDecode.{h,cpp}` | The policy: for each video, hardware (zero-copy or copied) or software, and the fallback counts. Host tests: `tests/hwdecode_test.cpp` |
| `V4l2Probe.cpp` | Once per run, at the first video, the V4L2 decoders the kernel offers (`/dev/video0` to `63`): their stateless formats, sizes, and request support, logged |
| `PrimeFrame.{h,cpp}` | A decoded frame's dma-bufs as EGL import attributes, with the colour space, range and chroma siting hints. Host tests: `tests/primeframe_test.cpp` |
| `PrimeImport.{h,cpp}` | The import: one EGLImage per frame, bound to a `GL_TEXTURE_EXTERNAL_OES` texture, the texture type `NanoVideo` already draws on Android |
| `HwDecodeFfmpeg.{h,cpp}` | FFmpeg glue: the shared `v4l2request` device, `get_format`, threads, `AVDRMFrameDescriptor` to `PrimeFrame`, the copy path. Built only with `NANO_MEDIA_FFMPEG` |

## How a video is decoded, and the fallback

1. Nano reads the stream's codec, size, bit depth and chroma format, and asks the policy.
2. The policy says **software** when `persist.thimsy.video.hwdec` is `off`, when no probed decoder lists the codec with the request API, when the stream is larger or smaller than the decoder takes, when its bit depth is more than the block decodes (8-bit for H.264, MPEG-2 and VP8; 10-bit for HEVC and VP9, but 8-bit only on `rkvdec`, whose NV15 output Nano cannot show yet), when it is not 4:2:0 or grey (x264 makes 4:4:4 from PNG or RGB frames unless told otherwise, and Hantro refuses it), or when hardware already failed for this codec in this run. Otherwise **hardware**.
3. Hardware: the decoder gets the `v4l2request` device and a `get_format` that takes `DRM_PRIME`. FFmpeg finds the decoder itself through libudev. If the device cannot be made, or the hwaccel does not start (FFmpeg then asks `get_format` again and gets a software format), the video reopens in software and the policy counts a failed start. After 2 failed starts for one codec, that codec stays in software until Nano restarts. A fed stream (a .ts, IPTV) can be opened before its format is known; when its first picture shows one the block does not take (10-bit, 4:4:4, too large), nothing is counted.
4. Each hardware frame is imported into GL with no copy. If the GPU refuses it, the frame is copied out instead (NV12 or P010, drawn by `YuvCopy`'s two-plane shader into the external texture's image), and every later video copies too. A video cropped at the left or top (black bars cut off without re-encoding, by the stream's crop fields) is never offered to the GPU, because the import has no offset for the crop: its frames are copied out and cropped on the decoder's thread, from the first one on, Nano is told the size without the crop, and the other videos stay without a copy. The usual crop at the bottom (1088 rows to 1080) needs none of this.
5. A decode error on the hardware path reopens the video in software from where it was. Software then gets the packets since the last key picture again. If it refuses one too, the file or the reception is damaged and nothing is counted; if it decodes past them, or the video is closed first, the policy counts a decode failure. After 3 for one codec, that codec stays in software. A hardware frame that cannot be copied to memory counts as one too, and the video reopens in software. A stream that did not tell its depth and turns out 10-bit on `rkvdec` reopens in software with nothing counted.
6. The counts are of failures in a row: once a video has had 100 pictures from hardware, both counts of its codec go back to 0. A block that dies after a few pictures never gets that far and is given up as above. A video that has gone to software stays there until it is opened again.

The setting: `persist.thimsy.video.hwdec` is unset by default (hardware where possible). `off`, `0`, `false` or `no` makes every video decode in software, for testing or if a device misbehaves. It is read once, at the first video after Nano starts.

## The media apps on the back end (CU-MEDIA-APPS)

The music, video, IPTV and radio players use the same NDK calls, so they need no Linux code of their own. Three things the back end does for them:

- **Tags and the cover.** The file format (`AMediaExtractor_getFileFormat`) has the title, artist, album, genre, year, track number and duration the music scanner reads, and Android's other keys (`albumartist`, `composer`, `discnum`, `compilation`, `date`) with the embedded cover's bytes as `albumart`. One key is not Android's: `thimsy-start-us`, the container's own time that the samples' times count from, by which Nano sets the times of the subtitles and chapters it reads from a Matroska file itself.
- **An audio seek lands on the target.** With only audio selected, the samples before the target are dropped after FFmpeg's seek, so the first sample holds it, as on Android. NanoAudio counts its position from the target. A video seek keeps FFmpeg's key frame.
- **Streams.** IPTV and radio play from NanoHls's custom data source: no size, so the extractor reads it forward only. NanoHls fetches through the Http seam (libcurl on Linux; `nano/NanoMediaFetch.h`).

Host tests: `nano/test/unit/media_apps/media_apps.mk` (`mediafetch_test`, `aacdec_test`, `hlsfetch_test`, and `media_apps_ffmpeg_test` where the host has FFmpeg 6.1 or later), run by `tests/run.sh` as the `nano-media-apps` suite. `media_apps_ffmpeg_test` also covers the DSi Menu Music's 16-bit WAV (`audio/raw`) and its loop by a seek to 0.

## Not done yet

Only the checks on a device below, and the build window: compile the files (OA-36), run the host tests, build `thimsy-ffmpeg` and record the patch's and licence files' hashes. Elsewhere: the other SoC families' decoder fragments are the FAMILIES package's (Cedrus on H700, Hantro and rkvdec on RK3326 and RK3399); FFmpeg and Nano need no change for them. The non-root Nano's node group is `/etc/mdev.d/video.conf` (`root:video 0660`), applied once OA-27's node policy exists.

## Checks on a device (TODO.md)

On a dev image on the ARC-D:

1. `dmesg | grep -i hantro` and `ls /dev/video* /dev/media*`: the Hantro decoder is there.
2. Nano's log at the first video: the probe lists `/dev/videoN (hantro-vpu, rockchip,rk3568-vpu-dec)` with `S264`, `MG2S` and `VP8F`, and their sizes.
3. `ffmpeg -hwaccel v4l2request -hwaccel_output_format drm_prime -i snap.mp4 -f null -` on an H.264 snap, a 720p and a 1080p H.264 file, an MPEG-2 file and a VP8 webm: it decodes with low CPU (`top`), and `-benchmark` against the same file without `-hwaccel`.
4. A 10-bit H.264 file and a 4K H.264 file: Nano's log says software, and they play.
5. HEVC and VP9 files: Nano's log says hardware, on `rkvdec`, and they play (TODO.md, CU-VP9, has the decoder's own tests).
6. Snaps and theme videos in Nano: colours right (NV12 import into Panfrost), no tearing, no stall after many videos in a row (the 32-buffer stall reported for the series), and memory flat over an hour of scrolling.
7. `persist.thimsy.video.hwdec=off`, restart Nano: everything plays in software.
8. With `rockchip_vdec.vdpu346_h264=1`: 4K H.264 moves to hardware.
9. The media apps (CU-MEDIA-APPS): a seek in a long MP3 and in an `.mka` lands where the bar says; an IPTV channel and a radio station play; the DSi Menu Music and a Video Wallpaper loop.
