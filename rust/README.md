# Thimsy's Rust

The Cargo workspace for Thimsy's own code in Rust, for the Android and the Linux image. The installer keeps its own
in `installer/engine`: it runs on PCs and has other dependencies.

| Path | What |
|---|---|
| `crates/nano-core` | Nano's shared logic, for both images: a module for each of nano/'s that is Rust, without `unsafe` |
| `crates/nano-ffi` | everything of Nano's that is Rust, as one static library, `libnano_ffi.a`, which Nano's C++ links, and all the `unsafe` code between the two (`bridge.rs`). `nano/NanoFfi.h` is its interface |
| `crates/nano-rules` | rules that Nano has in C++ headers and the image's Rust programs follow too: the swap plan, the low-memory rule and others. `tests/headers.rs` calls both with the same inputs |
| `crates/thimsy-base` | what the Linux image's programs share: the config store, crash-safe files, the store's watcher, uevents, a small JSON, the display's calls, processes, epoll, sockets. The `unsafe` calls into C are in it, but for a few that one program alone makes, in one file of its crate |
| `crates/thimsy-ffi` | `thimsy-base` for the programs in C++, as one static library, `libthimsy_ffi.a`. `libthimsy/`'s headers are its interface: their C++ is a thin layer over `libthimsy/src/ffi.h` |
| `crates/nano-ffi-linux` | Nano's library on Linux, where Nano uses libthimsy too: `nano-ffi` and `thimsy-ffi` as one `libnano_ffi.a` |
| `crates/thimsy-tools` | `thimsy-prop`, `thimsy-readfile` and `thimsy-readahead` |
| `crates/thimsy-update` | System Update from a file on storage media (`linux/docs/update.md`), a library and its program |
| `crates/thimsy-start` | `/init` of the small system that writes an update between two starts; static |
| `crates/thimsy-init` | the init scripts' programs, `ssh-gate`, `thimsy-ssh-passwd` and `first-boot`, and what they share with the scripts: `lib.sh`'s paths, tools, log, properties and boot disk (`linux/docs/init.md`) |
| `crates/thimsy-net` | a network's address, routes, name servers and proxy: `wpa-action`, `wired-action` and `udhcpc.script` as one program (`linux/docs/init.md`) |
| `crates/thimsy-sharefs` | WebDAV and FTP network shares as a file system, over libcurl and libfuse3 (`linux/src/thimsy-sharefs/README.md`) |
| `crates/thimsy-btagent` | the Bluetooth pairing agent and the media player of a remote's buttons, over libdbus (`linux/src/thimsy-btagent/README.md`) |
| `crates/thimsy-charge` | the charge screen of a device that is off (`linux/src/thimsy-charge/README.md`) |
| `crates/thimsy-session` | the session manager: Nano, the games, the drives, the system keys, sleep (`linux/src/thimsy-session/README.md`); and `thimsy-program`, one command with a program from the games drive in place (`linux/docs/programs.md`) |
| `crates/thimsy-stage` | the supervisor of a running game (`linux/src/thimsy-stage/README.md`) |
| `crates/thimsy-swap` | compressed memory and the swap file on the games drive (`linux/docs/session.md`); a library too, for what thimsy-session shares with it |
| `toolchain.sh` | downloads the one compiler version, by hash, and prints where it is |
| `build.sh` | builds libraries and programs for a target |
| `nano-ffi.sh` | `build.sh` for `libnano_ffi.a` alone |
| `abi.sh` | holds what a crate declares itself of a C library or the kernel (numbers, structs) against their headers |
| `libthimsy.mk` | `libthimsy_ffi.a` for the host Makefiles of the programs in C++ |

## How it reaches the images

- **Android.** `scripts/aosp/system.sh` runs `nano-ffi.sh aarch64-linux-android` before Android's own build and puts the
  library at `frameworks/base/cmds/gammaos-nano/prebuilt/` in the tree, where Nano's `Android.bp` has it as a prebuilt
  library. Android's own Rust (1.73 to 1.75) is not used. The library's source is not in the patch, so
  `manifest.txt` beside the system image names it too (`rust <sha256>`), and `scripts/build.sh` refuses an image
  made from another.
- **Linux.** `linux/build.sh` packs this folder as it packs `nano/`, and Buildroot's package `thimsy-rust` builds it with
  Buildroot's `rust-bin`: the programs go into the image, the two libraries into staging, for `thimsy-nano` and
  `libthimsy`.

One version of the compiler for both: `toolchain.sh` has it for Android and the tests, Buildroot for the Linux image, and
the package stops the build when the two differ.

## Nano's modules

A module of `nano/` that is Rust keeps its header, so the C++ that uses it and its C++ tests do not change:

| Where | What |
|---|---|
| `nano/NanoJson.h` | as it was |
| `nano/NanoJson.cpp` | one call a function, through `nano/NanoFfiCall.h` |
| `nano/NanoFfi.h` | a line for each function of the library, `NANO_FFI_CALL(nano_ffi_json_parse);` |
| `crates/nano-ffi/src/json.rs` | the functions, in an `ffi!` block: what each takes and gives |
| `crates/nano-core/src/json.rs` | the code. One module of Rust uses another directly |

Every function has one form: its arguments are written one after another into bytes, and so is its answer
(`nano/NanoFfiWire.h`, `crates/nano-core/src/wire.rs`), each with its kind in front, so that two sides that differ stop at
once. A struct names its fields on both sides in one order (`wire`, `wire_struct!`). Where the code asks something of
its caller (a setting, a download, how far it is) or can be told to stop, the call takes a `Host`. What lives longer than
a call is an `Object`, whose memory is Rust's. What is large and wanted often (a piece of a film) goes straight into
memory of the caller's with a `fill` function (`NANO_FFI_FILL`), and several threads may be in those of one object at once.

A program with such a file links the library, with `--gc-sections`: Android's have `libnano_ffi_defaults`, CMake's
`nano::ffi`, the host tests' Makefiles get it with libthimsy (`libthimsy.mk`), and a Python test that calls g++ itself adds
`util.nano_rust()`.

## Rules

- **One Rust library in a program.** Each brings its own copy of the standard library, and two do not link. A new crate
  of Nano's is a dependency of `nano-ffi`, not a library of its own.
- **Text from files, the kernel and the store is bytes** (`&[u8]`), as it was in C++: a file's name need not be UTF-8.
- **A program's `main` begins with `sys::default_sigpipe()`.** Rust ignores SIGPIPE from the start, and what a program
  starts would inherit that.
- **A panic ends the program.** It must never unwind into C++ (`panic = "abort"`).
- **No outside crates yet.** Buildroot builds without a network. The first one needs its source packed for Buildroot and
  its licence checked; `tests/unit/test_rust.py` fails until then.
- **A rule of Nano's that Rust needs too** goes into `nano-rules`, and into its `tests/headers.rs` and `headers.cpp`,
  which compile the header and compare the two. A change to one side alone fails there. (Single numbers and names are
  held by `tests/unit/test_rust.py`.)
- **A C library's calls are declared in one file of the crate that makes them**, by hand, and `abi.sh` holds its numbers and
  structs against the library's headers, the PC's and the image's. Such a program is in the image only where the
  library is: it has an option of its own under `BR2_PACKAGE_THIMSY_RUST`.
- **A crate that `nano-ffi` uses** goes into `THIMSY_RUST_ANDROID` in `tools/nano-tree/patch_series.sh`, so that a change to
  it makes Android's image build again. One that only the Linux image has does not.

## Tests

`tests/run.sh rust`: format, clippy, the tests here, `NanoFfi.h` called from C++, and the libraries compiled for both images.
`thimsy-base` and the tools are tested from C++, by libthimsy's suite (`tests/run.sh cxx`), which calls them through its
headers and runs the tools; AddressSanitizer sees the C++ side alone.
A program with a crate of its own has its tests in the crate, and what runs the whole program stays in its folder under
`linux/src` (`tests/run.sh cxx`). A crate that links a C library is tested where its development files are installed
(`scripts/ci_host_libraries.sh`). `tests/run.sh rust` is part of `image-android`, `image-linux` and `image-both`, so a failure stops an image build, and GitHub runs it on every pull
request. The compiler is downloaded the first time (about 210 MB, 925 MB on disk, in `~/.cache/thimsy/rust`).

With a Rust of your own: `cd rust && cargo test`, with `--exclude thimsy-sharefs --workspace` where libcurl's or libfuse3's
development files are missing.
