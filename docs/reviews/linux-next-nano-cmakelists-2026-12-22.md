# Adversarial review: `nano/CMakeLists.txt`

Reviewed at queue base `373eaef6` (704 lines). Byte-identical at current
linux-next `b7f38abd` and on PR #164 (`af0ddc04`), so every finding stands at
tip and survives #164. Review only; no fixes.

Evidence: full read of the file, `nano/cmake/{sources,androidbp_flags,
features,deps,stubgen,unit_data}.cmake`, all seven `features.d` fragments,
`sources.txt` sections, Android.bp's gammaos-nano/scrape cflags, and the
unit-closure (117 programs, 50 production sources, no object-name collision
today); CMake 3.28.3 probes in a scratch project (directory defines leaking
into a subdirectory, `-O3` surviving a Debug build, link-line shape for the
rescue group). No nano configure/build was run: the VM checkout is not at
base and its content tripped an execution-risk check, so the file and its
modules were read as plain text via the GitHub connector. Deduped, cited not
re-raised: the stale "written, not configured" header (`:17-19`, main review /
test_nano_cmake review), feature ON-paths and CI's single configuration,
recipe/deps.d reading, and census blind spots (test_nano_cmake and
include_census reviews); imagedecoder's own format/version findings.

## Verdict

The shape is right — one list source (`sources.txt`), flags read from
Android.bp rather than copied, feature switches as fragments, missing
platform pieces refused at configure — but the scoping is directory-wide
where it should be target-wide, and several "small, separate program"
claims (rescue, pad-shell, scraper) are not what the link lines say. The
build a given switch produces also depends on which other platforms share
the configure, which is exactly the shared-core/platform-seam line this
file is supposed to hold.

## Medium-high

### 1. `thimsy-rescue` is the one executable with no `--wrap` set, and links the whole platform/core group

Every other executable gets the shell gate: thimsy-nano (`:475`),
thimsy-pad-shell (`:504`), thimsy-nano-scrape (`:562`), nano-headless
(`:541`). thimsy-rescue (`:488-491`) links `nano_rescue` plus the
`nano_platform_linux`/`nano_core` archive group and gets no `nano_wrap`
call at all. So any `system`/`popen`/`execv*` reference in an object the
group pulls in resolves to libc, not `__wrap_*` in ShellGate.cpp — the
gate is a property of four of the five programs that link Nano code, not
of linking Nano. The same link undermines the comment at `:479-480`
("calls no EGL, GLES or GBM, so a GPU the game wedged cannot stop it"):
`nano_platform_linux` carries `nano::gbm/egl/glesv2/drm/alsa` PUBLIC
(`:462-464`) and `nano_core` carries curl/png/freetype/tinyxml2 PUBLIC
(`:399-402`), so rescue's link line names all of them; whether they land
in `DT_NEEDED` depends on the linker's `--as-needed` default, which the
file neither sets nor checks. rescue_main.cpp's own header claims "It
links no EGL, GLES or GBM" — as written, that is a hope about archive
member selection, not a property of the target.

### 2. Feature defines and language standards are directory-scope, and leak into libthimsy and every small program

`include(features)` (`:83`) runs before the options are even declared
(`:91-111`), and features.cmake ends its declare phase with
`add_compile_definitions(${NANO_FEATURE_DEFINES})` — directory scope.
Probe-verified with CMake 3.28.3: a subdirectory added afterwards sees
the defines. In this file that means `NANO_FEATURE_*`/`NANO_MEDIA_FFMPEG`
are defined for nano_compat, nano_stubs, the scraper, thimsy-pad-shell
("system() through the gate and nothing else", `:494`), the generated
stub TUs, every unit-test object, and libthimsy itself when it is built
from `../libthimsy` or `NANO_LIBTHIMSY_SOURCE_DIR` (`:240-245`, both
after the include). The same applies to the unconditional
`CMAKE_CXX_STANDARD 17` / `CMAKE_INTERPROCEDURAL_OPTIMIZATION OFF`
(`:131-137`): a parent project that set C++20 or LTO gets both silently
overridden for nano and for the libthimsy subdirectory. Capability
defines are supposed to be read by Capabilities.cpp's rules; nothing
scopes them to the targets that contain it, so a future
`#ifdef NANO_FEATURE_MEDIA` in compat, the scraper or libthimsy changes
behaviour based on a switch meant for the menu. The declare-before-options
ordering also forces pdf.cmake to guess the platform (`if(NOT
NANO_PLATFORM …)` means linux) because `NANO_PLATFORM` is not set until
`:91`, after the fragments have already read it.

### 3. One `nano_core` archive serves both platforms, so `all` is a third configuration

`NANO_BUILD_CORE` (`:371-374`) builds a single core archive that both
thimsy-nano and nano-headless link, with the directory-wide defines of
finding 2 baked in. The feature fragments already encode the resulting
compromises: NANO_WITH_MEDIA is refused with the host (`:126-128`)
because the core/compat objects cannot be both; NANO_WITH_PDF in an
`all` build drops `NANO_FEATURE_ARCHIVE_RAR` for the Linux program too
(pdf.cmake keys it on `NANO_PLATFORM STREQUAL "linux"`), so the shipped
Linux binary's .cbr support depends on whether the host program shared
its configure. Airplane/reset-radios defines likewise reach the host
program's core objects. Shared code is the architecture; a shared
*archive* with platform-conditional defines is where it breaks — the
seam is supposed to be nano_platform_linux/nano_platform_host, but the
defines cross it. (That CI never configures `all`/`host` is the
test_nano_cmake review's finding; this is what those configurations
would mean if run.)

## Medium

### 4. Android.bp's `-O3 -ffast-math` overrides the build type, and applies to a different set of files than on Android

`nano_flags` (`:204-205`) carries gammaos-nano's cflags verbatim,
including `-O3 -ffast-math -fno-math-errno -fno-trapping-math`, and is
linked PRIVATE into nano_core, nano_platform_linux/host, nano_shellgate,
nano_rescue, both mains, thimsy-nano, thimsy-rescue, thimsy-pad-shell
and nano-headless. Probe-verified: a `CMAKE_BUILD_TYPE=Debug` compile
line is `-g -std=gnu++17 -O3 -ffast-math` — target options come after
the config flags, so there is no build type that gives an unoptimized
Nano, and `-ffast-math` reaches ShellGate and the rescue CPU raster,
not just the render hot path the bp comment scopes it to. Conversely
nano_compat (imagedecoder included), nano_stubs, nano_nanosvg and every
unit-test production object compile *without* the bp flags — no
`-DGL_GLEXT_PROTOTYPES`/`-DEGL_EGLEXT_PROTOTYPES`, no fast-math — so the
unit tests exercise the same production files under different float
semantics and different GL/EGL prototype visibility than the device
build. On Android the cflags belong to the one binary; split across
libraries here, the flag scope no longer matches either build.

### 5. Image-format probing runs before dependency discovery, and its cache never rechecks

`nano_image_format` (`:276-313`) probes the header with
`check_include_files` using only the compiler's default search path,
*before* `nano_dep` runs — so a header that only the pkg-config module's
include dirs would supply (the normal Buildroot staging shape for
libavif/libwebp) reads as missing, and with `NANO_REQUIRE_IMAGE_LIBS=ON`
that is a configure fatal for a library that is in fact installed.
The probe result is an internal cache entry (`NANO_HAVE_HEADER_*`), so
installing libwebpdemux or changing sysroot and reconfiguring the same
build directory keeps the old answer; the demux pre-check (`:318`) has
the same property. Header and library are also never paired: the header
can come from one prefix and `nano_dep`'s library from another, with no
version check on either side (the libavif ≥1.0 floor is left to
imagedecoder.cpp, per `:330`). And PNG's optionality is illusory
whenever the core is built: compat may drop PNG for a missing header,
but `nano_dep_standard(png REQUIRED)` at `:381` then fails the configure
anyway — the graceful degradation only exists in scrape-only builds.

### 6. compat/stubs are globbed, outside the partition the rest of the file is built on

The header (`:21-23`) says the lists come from `sources.txt` and "no file
list is written here", but nano_compat and nano_stubs are
`file(GLOB … compat/src/*.cpp)` / `compat/stubs/src/*.cpp` (`:257`,
`:361`) — no section, no census, no partition check. Any `.cpp` dropped
into those folders joins every consumer (device, host, scraper,
pad-shell, unit tests) at the next configure; a platform-specific or
test file there breaks or bloats all of them, and nothing records the
decision. The media back end's exclusion is by name pattern
(`ndk_media_*.cpp`, `imagereader_*.cpp`, `:261-262`): a new media file
that does not match either pattern lands in nano_compat — and therefore
in the scraper and pad-shell, with its FFmpeg references — instead of
nano_platform_linux. `CONFIGURE_DEPENDS` keeps the glob fresh; it does
not make the membership reviewed. nano_shellgate has the same shape in
miniature: defined whenever ShellGate.cpp is in `[linux]` (`:413`),
so host/none builds with the scraper off still compile the Linux gate
into ALL.

### 7. Switch/platform combinations that silently do nothing

Only one combination is refused (media+host, `:126-128`). With
`NANO_PLATFORM=none`, NANO_WITH_ARCHIVE/PDF/AC3=ON configure cleanly and
build nothing: the link phase that would find their libraries is only
called from inside `if(NANO_BUILD_CORE)` (`:404`), so the switches set
defines (finding 2) and left-out lists that no target consumes, and the
summary line (`:704`) does not mention them. NANO_WITH_MEDIA=ON with
`none` is the opposite: it links FFmpeg into nano_compat (`:336-341`),
so the scraper and pad-shell — the two programs whose comments stress
how little they link — gain libavformat/avcodec/swscale/avutil PUBLIC
through compat (`:271`, `:341`) in exactly the image configuration
(media ON) that ships. nano_compat's PUBLIC link surface generally
means pad-shell and the scraper depend on thimsy, threads, every image
library found, and FFmpeg, whatever their own objects reference;
`--as-needed` is again doing unacknowledged work.

### 8. Unit-test programs share one working directory and one TMPDIR, with no timeout or lock

Every `nano_unit_<prog>` test runs with
`WORKING_DIRECTORY ${NANO_UNIT_DIR}/run` and `TMPDIR=${NANO_UNIT_DIR}/tmp`
(`:679-683`), created once at configure (`:629`). Under `ctest -j` all
117 programs share both directories with no `RESOURCE_LOCK`, so any test
that writes a fixed-name file in its cwd or TMPDIR races the others —
the failure mode is intermittent and order-dependent, and nothing in
the closure records which programs write. There is also no `TIMEOUT`
property, so one hung program hangs the suite until an outer CI timeout
kills it without naming the test. Smaller, same block: the object-library
name is `MAKE_C_IDENTIFIER` of the source path (`:666`), so `a/b.cpp`
and `a_b.cpp` in one closure would silently share the first file's
object (no collision in today's 50 sources, checked); a program skipped
for a missing header is a STATUS line and a smaller ctest count, with no
option to require the full set; and the sanitizer flags
(`:584-600`) instrument the test and production objects but not
nano_compat/nano_stubs/libthimsy, which the tests link through
`nano_unit_flags` (`:607`) — UB or leaks inside the compat layer are
outside the sanitized region the option advertises.

## Low

- libthimsy resolution (`:238-252`) prefers any installed `thimsy`
  package over the repository's `../libthimsy`, with no version
  constraint on `find_package(thimsy CONFIG QUIET)` (`:242`): a stale
  install in the prefix silently wins over the checkout in a dev build.
  Same shape for GTest (`:573`, no version; a system GTest without a
  `gtest_main` target falls back to the stand-in while its headers may
  still be the ones included).
- Empty-section shapes fail cryptically rather than by the file's own
  refusals: an empty `[scrape]`/`[rescue]` or an empty compat glob
  reaches `add_executable`/`add_library` with no sources, despite the
  header's "a target whose sources are not in the tree yet is not
  defined, and says so" (`:25`) — in fact missing linux/host pieces are
  FATAL (`:428-444`, `:510-517`), so the header describes a policy the
  code does not follow.
- The summary line (`:697-704`) omits thimsy-pad-shell (and nano_a52
  when AC3 is on), so the one configure-time statement of what will be
  built is incomplete in the default Linux configuration.
- `NANO_DATA`'s default is baked into the cache from
  `../work/nano-composed` existing at first configure (`:103-109`);
  deleting or moving the composed tree afterwards leaves asset tests
  enabled against a path that no longer exists, rather than DISABLED.
- `find_package(Python3 … REQUIRED)` sits inside `if(NANO_BUILD_CORE)`
  (`:409`) although stubgen is its only consumer and is called from the
  linux/host blocks; correct today only because both imply core, and
  nothing states that coupling where stubgen is included (`:85`).

## Checked / cleared

Platform validation and the media+host refusal; feature files checked
against `[core]` membership (`:149-158`); linker-wraps.txt required to
hold the C.2 shell list (`:223-227`); missing main/GBM/EGL-wrap/shellgate
refused at configure for Linux, missing host main/GL stub for host;
bp-cflags read sanity-checked against `-DGL_GLEXT_PROTOTYPES`/`-Wall`
(`:185-188`); `-Werror` removal honouring NANO_WERROR for both flag sets;
left-out files stubbed via the same stubgen path as `[dropped-linux]`;
install rules for the four Linux executables; unit closure programs,
sources and header deps consumed without a second list; no
object-name collision in the current closure; CMake 3.16 floor is
honest for the commands used (`list(JOIN)`, `TRANSFORM PREPEND`,
`CONFIGURE_DEPENDS`, `check_include_files … LANGUAGE` since 3.11).

## Refactors, leverage order

1. Scope the defines: move feature defines onto nano_core (and the
   platform libraries) with `target_compile_definitions`, declare the
   options before `include(features)`, and set language standards only
   if the parent has not. This closes findings 2 and half of 3.
2. Give thimsy-rescue the wrap set (or a stated exemption with a link
   check that no `system`/`exec*` is referenced), and narrow its link
   to the objects it uses so "links no EGL/GLES/GBM" is a target
   property. Same narrowing for pad-shell/scraper via a compat split
   (imagedecoder/FFmpeg out of the base compat archive).
3. Decide what `all` means: either two core archives (one per platform
   configuration) or refuse feature switches whose defines differ by
   platform in an `all` build, instead of silently shipping the
   compromise configuration.
4. Probe image formats through the dependency (pkg-config include dirs
   first, header+library+version together), and key the probe cache on
   the sysroot/prefix so reconfigure rechecks.
5. Put compat/stubs membership in `sources.txt` sections like everything
   else, with the media files named there rather than excluded by glob
   pattern.
6. Per-test run/tmp directories (or RESOURCE_LOCK + TIMEOUT), and a
   require-all option for the unit programs so a skipped program can
   fail CI instead of shrinking it.

## Gaps

Static review plus scratch CMake probes; no nano configure or build in
any configuration (VM checkout not at base, execution-risk check on its
content), no Buildroot/image build, no device run. Link-line claims are
from the target graph as written; which shared libraries survive into
`DT_NEEDED` under Buildroot's linker defaults was not measured.
