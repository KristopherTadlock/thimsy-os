# NanoArchive's host tests

The catch-up's ARCHIVE package (`docs/linux/DECISIONS.md` CU-ARCHIVE). Linux builds
`NanoArchive.cpp` unchanged, on the libraries Android uses: AOSP's libziparchive and the LZMA SDK.
These targets run Android's archive tests and fuzzer on the host against the same library sources
and the same build files as the image (`linux/package/thimsy-ziparchive/build/Makefile`,
`linux/package/lzma-sdk/build/Makefile`). `archive.mk` holds the rules; `../Makefile` includes it.

| Target | Runs |
|---|---|
| `check-archive` | `nano_archive_test`: `test/archive/NanoArchive_test.cpp` over `NanoArchive.cpp` and `NanoManual.cpp` (Android's `gammaos_nano_archive_tests`), and `archive_caps_test`: `Cap::ArchiveBrowsing` with the switch's define |
| `check-archive-fuzz` | `nano_archive_fuzz`: `test/fuzz/archive_fuzzer.cpp` through `fuzz_replay.cpp`, the corpus in `test/fixtures/archive/`, three zips made in memory and seeded mutations of each |
| `check-archive-rar` | `nano_archive_rar_test` (CU-PDF-9): the same `NanoArchive_test.cpp` over `NanoArchive.cpp` and `NanoManual.cpp` built with `NANO_FEATURE_ARCHIVE_RAR`, linked with `platform/linux/ArchiveRar.cpp` on libarchive, as the image's Nano is: RAR through nanoarc, `comic.cbr`'s pages through `nanomanual::comicPages`, and `extract()`'s RAR refusal |

All three are heavy. They run the build guard as `check-unit` does, so not while an Android build may
run. Without what they need they print `SKIP <target>: missing ...` and build nothing.

## What they need

The sources are downloads, not part of this repository. Take them at the tag the packages pin:

```sh
git clone -b android-14.0.0_r1 --depth 1 https://android.googlesource.com/platform/system/libziparchive work/archive-src/libziparchive
git clone -b android-14.0.0_r1 --depth 1 https://android.googlesource.com/platform/external/lzma work/archive-src/lzma
```

`ZIPARCHIVE_SRC` and `LZMA_SDK_SRC` (external/lzma's `C` folder) point elsewhere.

libziparchive is C++20 (`<span>`), so the compiler must be GCC 10 or later. WSL's Ubuntu 20.04 has
g++ 9.4. Give the newer one to the whole run, with an output folder of its own, so the compat layer
this make builds uses the same compiler and one ASan runtime:

```sh
nice -n 19 make -C nano/test/host -j1 O=$HOME/.cache/thimsy/nano-host-gcc10 CXX=g++-10 CC=gcc-10 check-archive check-archive-fuzz check-archive-rar
```

zlib's header (`zlib1g-dev`) is the only other need of the first two. `check-archive-rar` also needs
libarchive's development files (`libarchive-dev`, found through `pkg-config libarchive`).

## The fuzz run

g++ has no libFuzzer, so `fuzz_replay.cpp` drives `LLVMFuzzerTestOneInput` itself: every corpus
input, then `ARCHIVE_FUZZ_RUNS` rounds (default 1000) of mutations from a fixed seed, for at most
`ARCHIVE_FUZZ_SECONDS` (default 200). It has no coverage guidance; ASan and UBSan stop it at the
first fault. Coverage-guided runs stay Soong's `gammaos_nano_archive_fuzzer` (`nano/test/README.md`).
