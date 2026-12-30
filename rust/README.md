# Thimsy's Rust

The Cargo workspace for Thimsy's own code in Rust, for the Android and the Linux image. The installer keeps its own
in `installer/engine`: it runs on PCs and has other dependencies.

| Path | What |
|---|---|
| `crates/nano-ffi` | everything of Nano's that is Rust, as one static library, `libnano_ffi.a`, which Nano's C++ links. `nano/NanoFfi.h` is its interface |
| `toolchain.sh` | downloads the one compiler version, by hash, and prints where it is |
| `nano-ffi.sh` | builds `libnano_ffi.a` for a target |

So far the library has one function, which gives the version that Nano logs at its start.

## How it reaches the images

- **Android.** `scripts/aosp/system.sh` runs `nano-ffi.sh aarch64-linux-android` before Android's own build and puts the
  library at `frameworks/base/cmds/gammaos-nano/prebuilt/` in the tree, where Nano's `Android.bp` has it as a prebuilt
  library. Android's own Rust (1.73 to 1.75) is not used. The library's source is not in the patch, so
  `manifest.txt` beside the system image names it too (`rust <sha256>`), and `scripts/build.sh` refuses an image
  made from another.
- **Linux.** `linux/build.sh` packs this folder as it packs `nano/`, and Buildroot's package `thimsy-nano-ffi` builds it
  with Buildroot's `rust-bin`. `thimsy-nano` depends on it. Nothing of the package is in the image by itself.

One version of the compiler for both: `toolchain.sh` has it for Android and the tests, Buildroot for the Linux image, and
the package stops the build when the two differ.

## Rules

- **One Rust library in a program.** Each brings its own copy of the standard library, and two do not link. A new crate
  of Nano's is a dependency of `nano-ffi`, not a library of its own.
- **A panic ends the program.** It must never unwind into C++ (`panic = "abort"`).
- **No outside crates yet.** Buildroot builds without a network. The first one needs its source packed for Buildroot and
  its licence checked; `tests/unit/test_rust.py` fails until then.
- **A crate that `nano-ffi` uses** goes into `THIMSY_RUST_ANDROID` in `tools/nano-tree/patch_series.sh`, so that a change to
  it makes Android's image build again. One that only the Linux image has does not.

## Tests

`tests/run.sh rust`: format, clippy, the tests here, `NanoFfi.h` called from C++, and the library compiled for both images. It
is part of `image-android`, `image-linux` and `image-both`, so a failure stops an image build, and GitHub runs it on every pull
request. The compiler is downloaded the first time (about 210 MB, 925 MB on disk, in `~/.cache/thimsy/rust`).

With a Rust of your own: `cd rust && cargo test`.
