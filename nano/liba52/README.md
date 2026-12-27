# liba52 (vendored)

The AC-3 decoder of a52dec 0.7.4 (2002, http://liba52.sourceforge.net/), under the GNU General Public
License, version 2 or later (`COPYING`). Only `../NanoAc3.cpp` calls it. Android's Nano links it; Linux's
decodes with FFmpeg.

## Base and changes

The version is the one its importer named. No checksum of the release was recorded and the files were
never compared with it, so take a newer version by comparing with a52dec 0.7.4 first. Changed here:

- `include/config.h` is ours: float samples, plain C, no `memalign`.
- `liba52/parse.c`: `a52_init` clears the state, and `a52_frame` clears it for each frame but for the
  overlap samples and the dither. A frame whose first block reused what it had not sent used unset
  memory, or what an earlier frame, perhaps a damaged one, had left. Before that, `a52_frame` mixes the
  overlap samples down to the output's channels. Upstream took them for the new frame's channels: where a
  stream changed its channels (stereo to 5.1, mono to stereo), the first block had the last sound on the
  wrong side, or old sound in it. `a52_init` makes the transform's tables once per process, not again for
  each decoder: they are shared, and one that was playing got noise while they were made again.
- `liba52/bit_allocate.c`: `baptab` has more padding at both ends. Upstream's limits (-156 to 147) leave
  out the `lowcomp` of the first bands and `dbknee`; made-up frames read from -158 to 163.

## What the caller must do

liba52 is not told where a frame ends and reads as far as the frame's fields send it, up to 25 KB, and it
checks no checksum. `NanoAc3.cpp` gives it a copy with zeros after it and checks the checksum itself.

The cases are in `../platform/linux/tests/ac3decoder_test.cpp`.
