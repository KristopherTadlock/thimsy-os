/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Libraries that thimsy-nano loads at their first use instead of at its start (BOOT-1S, step 2.7;
// docs/linux/DECISIONS.md CU-BOOT-1S-NANO). The dynamic linker reads and prepares every library a program
// names before its first line runs. Half of that work was for libraries the first picture does not need:
// libcurl with OpenSSL, libarchive, FFmpeg and the picture formats.
//
// How: thimsy-nano is linked with -Wl,--wrap=<function> for each function named in lazy/Lazy*.cpp, so a
// call of curl_easy_init in any Nano file reaches __wrap_curl_easy_init there. That finds the real function
// the first time, loading the library if nothing has yet, and afterwards costs one comparison and a call
// through a pointer, which is what a call into a shared library is anyway. Nano's other files, which Android
// compiles too, do not know of it. cmake/lazy_libs.py reads the functions' names from those files and the
// libraries' own names (libcurl.so.4) from the files the build links, and stops the build when thimsy-nano
// still names one of the libraries: some file then calls a function that is missing in the list.
//
// A library that cannot be loaded is said once in the log, with what does not work without it, and each of
// its functions answers as it does when it fails: every line below gives that answer. Nothing crashes, and
// what the user started says that it did not work.
#pragma once

#include <atomic>
#include <cstddef>
#include <tuple>
#include <type_traits>

// The libraries' names, NANO_LAZY_SONAME_<LIBRARY> each, which the build writes (cmake/lazy_libs.py). One
// without a name is not in this build, or is linked as usual (NANO_LAZY_LIBS=OFF): its functions then have no
// wrapper here.
#if __has_include("NanoLazySonames.gen.h")
#include "NanoLazySonames.gen.h"
#endif

namespace nanolinux {
namespace lazy {

enum class Lib { curl, crypto, archive, avutil, swresample, swscale, avcodec, avformat, jpeg, webp, webpdemux, gif, avif };

// The function `name` of the library, which is loaded first if need be; null when either is not there (said
// in the log once). Any thread.
void* find(Lib lib, const char* name);

// Loads every library not loaded yet, for the time after the menu's first picture, so that a first use finds
// it in memory. Returns how many could not be. Any thread.
int loadAll();

// Has the libraries' files in `dir` read into the page cache, and those of the libraries they need themselves,
// without loading any: a first use then waits for no card. Returns how many were found. Any thread.
int readAheadAll(const char* dir);

template <typename F>
struct Fn;
template <typename R, typename... A>
struct Fn<R(A...)> {
    using Ret = R;
    template <size_t N>
    using Arg = std::tuple_element_t<N, std::tuple<A...>>;
};
template <typename R, typename... A>
struct Fn<R(A...) noexcept> : Fn<R(A...)> {};

// The real function, found once.
template <typename F>
F* get(std::atomic<F*>& known, Lib lib, const char* name) {
    F* f = known.load(std::memory_order_acquire);
    if (__builtin_expect(f == nullptr, 0)) {
        f = reinterpret_cast<F*>(find(lib, name));
        if (f != nullptr) known.store(f, std::memory_order_release);
    }
    return f;
}

}  // namespace lazy
}  // namespace nanolinux

// NANO_LAZY<number of parameters>(library, function, answer without the library). The types are the
// library's header's own, so another version of the library needs no change here; a wrong number of
// parameters does not compile. The answer may use the parameters as a0, a1, ...; `void()` for none.
// One line each and nothing before the word: cmake/lazy_libs.py reads the names.
// GCC says that a header's hint such as "allocates a0 bytes" is not part of the type, which is all that is used.
#pragma GCC diagnostic ignored "-Wignored-attributes"
#define NANO_LAZY_T(fn, n) nanolinux::lazy::Fn<decltype(fn)>::Arg<n>
#define NANO_LAZY_GET(lib, fn)              \
    static std::atomic<decltype(fn)*> known{nullptr}; \
    auto* const real = nanolinux::lazy::get(known, nanolinux::lazy::Lib::lib, #fn)
#define NANO_LAZY_DEF(lib, fn, params, args, ...)                             \
    extern "C" nanolinux::lazy::Fn<decltype(fn)>::Ret __wrap_##fn params {    \
        static_assert(std::is_same<decltype(__wrap_##fn), decltype(fn)>::value, #fn ": another number of parameters"); \
        NANO_LAZY_GET(lib, fn);                                               \
        if (real == nullptr) return __VA_ARGS__;                              \
        return real args;                                                     \
    }
#define NANO_LAZY0(lib, fn, ...) NANO_LAZY_DEF(lib, fn, (), (), __VA_ARGS__)
#define NANO_LAZY1(lib, fn, ...) NANO_LAZY_DEF(lib, fn, (NANO_LAZY_T(fn, 0) a0), (a0), __VA_ARGS__)
#define NANO_LAZY2(lib, fn, ...) \
    NANO_LAZY_DEF(lib, fn, \
                  (NANO_LAZY_T(fn, 0) a0, NANO_LAZY_T(fn, 1) a1), \
                  (a0, a1), __VA_ARGS__)
#define NANO_LAZY3(lib, fn, ...) \
    NANO_LAZY_DEF(lib, fn, \
                  (NANO_LAZY_T(fn, 0) a0, NANO_LAZY_T(fn, 1) a1, NANO_LAZY_T(fn, 2) a2), \
                  (a0, a1, a2), __VA_ARGS__)
#define NANO_LAZY4(lib, fn, ...) \
    NANO_LAZY_DEF(lib, fn, \
                  (NANO_LAZY_T(fn, 0) a0, NANO_LAZY_T(fn, 1) a1, NANO_LAZY_T(fn, 2) a2, NANO_LAZY_T(fn, 3) a3), \
                  (a0, a1, a2, a3), __VA_ARGS__)
#define NANO_LAZY5(lib, fn, ...) \
    NANO_LAZY_DEF(lib, fn, \
                  (NANO_LAZY_T(fn, 0) a0, NANO_LAZY_T(fn, 1) a1, NANO_LAZY_T(fn, 2) a2, NANO_LAZY_T(fn, 3) a3, \
                   NANO_LAZY_T(fn, 4) a4), \
                  (a0, a1, a2, a3, a4), __VA_ARGS__)
#define NANO_LAZY6(lib, fn, ...) \
    NANO_LAZY_DEF(lib, fn, \
                  (NANO_LAZY_T(fn, 0) a0, NANO_LAZY_T(fn, 1) a1, NANO_LAZY_T(fn, 2) a2, NANO_LAZY_T(fn, 3) a3, \
                   NANO_LAZY_T(fn, 4) a4, NANO_LAZY_T(fn, 5) a5), \
                  (a0, a1, a2, a3, a4, a5), __VA_ARGS__)
#define NANO_LAZY7(lib, fn, ...) \
    NANO_LAZY_DEF(lib, fn, \
                  (NANO_LAZY_T(fn, 0) a0, NANO_LAZY_T(fn, 1) a1, NANO_LAZY_T(fn, 2) a2, NANO_LAZY_T(fn, 3) a3, \
                   NANO_LAZY_T(fn, 4) a4, NANO_LAZY_T(fn, 5) a5, NANO_LAZY_T(fn, 6) a6), \
                  (a0, a1, a2, a3, a4, a5, a6), __VA_ARGS__)
#define NANO_LAZY8(lib, fn, ...) \
    NANO_LAZY_DEF(lib, fn, \
                  (NANO_LAZY_T(fn, 0) a0, NANO_LAZY_T(fn, 1) a1, NANO_LAZY_T(fn, 2) a2, NANO_LAZY_T(fn, 3) a3, \
                   NANO_LAZY_T(fn, 4) a4, NANO_LAZY_T(fn, 5) a5, NANO_LAZY_T(fn, 6) a6, NANO_LAZY_T(fn, 7) a7), \
                  (a0, a1, a2, a3, a4, a5, a6, a7), __VA_ARGS__)
#define NANO_LAZY9(lib, fn, ...) \
    NANO_LAZY_DEF(lib, fn, \
                  (NANO_LAZY_T(fn, 0) a0, NANO_LAZY_T(fn, 1) a1, NANO_LAZY_T(fn, 2) a2, NANO_LAZY_T(fn, 3) a3, \
                   NANO_LAZY_T(fn, 4) a4, NANO_LAZY_T(fn, 5) a5, NANO_LAZY_T(fn, 6) a6, NANO_LAZY_T(fn, 7) a7, \
                   NANO_LAZY_T(fn, 8) a8), \
                  (a0, a1, a2, a3, a4, a5, a6, a7, a8), __VA_ARGS__)
#define NANO_LAZY10(lib, fn, ...) \
    NANO_LAZY_DEF(lib, fn, \
                  (NANO_LAZY_T(fn, 0) a0, NANO_LAZY_T(fn, 1) a1, NANO_LAZY_T(fn, 2) a2, NANO_LAZY_T(fn, 3) a3, \
                   NANO_LAZY_T(fn, 4) a4, NANO_LAZY_T(fn, 5) a5, NANO_LAZY_T(fn, 6) a6, NANO_LAZY_T(fn, 7) a7, \
                   NANO_LAZY_T(fn, 8) a8, NANO_LAZY_T(fn, 9) a9), \
                  (a0, a1, a2, a3, a4, a5, a6, a7, a8, a9), __VA_ARGS__)
#define NANO_LAZY11(lib, fn, ...) \
    NANO_LAZY_DEF(lib, fn, \
                  (NANO_LAZY_T(fn, 0) a0, NANO_LAZY_T(fn, 1) a1, NANO_LAZY_T(fn, 2) a2, NANO_LAZY_T(fn, 3) a3, \
                   NANO_LAZY_T(fn, 4) a4, NANO_LAZY_T(fn, 5) a5, NANO_LAZY_T(fn, 6) a6, NANO_LAZY_T(fn, 7) a7, \
                   NANO_LAZY_T(fn, 8) a8, NANO_LAZY_T(fn, 9) a9, NANO_LAZY_T(fn, 10) a10), \
                  (a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10), __VA_ARGS__)
#define NANO_LAZY12(lib, fn, ...) \
    NANO_LAZY_DEF(lib, fn, \
                  (NANO_LAZY_T(fn, 0) a0, NANO_LAZY_T(fn, 1) a1, NANO_LAZY_T(fn, 2) a2, NANO_LAZY_T(fn, 3) a3, \
                   NANO_LAZY_T(fn, 4) a4, NANO_LAZY_T(fn, 5) a5, NANO_LAZY_T(fn, 6) a6, NANO_LAZY_T(fn, 7) a7, \
                   NANO_LAZY_T(fn, 8) a8, NANO_LAZY_T(fn, 9) a9, NANO_LAZY_T(fn, 10) a10, NANO_LAZY_T(fn, 11) a11), \
                  (a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11), __VA_ARGS__)
// One written out by hand below its line (libcurl's two with "..."): its type is checked here.
#define NANO_LAZY_OWN(lib, fn) extern "C" decltype(fn) __wrap_##fn;
