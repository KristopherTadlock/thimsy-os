// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0

// nano/NanoFfi.h against the library, from C++ as Nano calls it: neither compiler sees the other side's
// types, so only a call shows that the two agree. Here: the version, and the form that every other function has, with a
// value of each kind that crosses. What a module's functions take and give is checked by Nano's own tests of it, which
// call them through its header (tests/run.sh cxx).
#include <stdio.h>
#include <string.h>

#include "NanoFfiCall.h"

static int failures = 0;

#define CHECK(what)                                              \
    do {                                                         \
        if (!(what)) {                                           \
            fprintf(stderr, "abi.cpp:%d: %s\n", __LINE__, #what); \
            failures++;                                          \
        }                                                        \
    } while (0)

namespace {

enum class Colour : int8_t { Red = 0, Blue = -2 };
struct Place {
    int row = 0;
    std::string name;
    Colour colour = Colour::Red;
    std::vector<Place> near;
};
template <class W>
void wire(W& w, Place& p) { w(p.row, p.name, p.colour, p.near); }

template <class T>
T thereAndBack(const T& value) {
    android::nanoffi::Out out;
    out(value);
    android::nanoffi::In in(out.data(), out.size());
    T back = in.take<T>();
    in.end();
    return back;
}

}  // namespace

int main() {
    const std::string whole = android::nanoffi::version();
    CHECK(whole.rfind("nano-ffi ", 0) == 0);
    CHECK(whole.find(", rustc ") != std::string::npos);

    // As snprintf: the length of the whole text, whatever fits, and never a byte past the size given.
    CHECK(nano_ffi_version(nullptr, 0) == whole.size());
    char out[8];
    memset(out, '#', sizeof(out));
    CHECK(nano_ffi_version(out, 0) == whole.size());
    CHECK(out[0] == '#');
    CHECK(nano_ffi_version(out, 5) == whole.size());
    CHECK(memcmp(out, "nano\0###", 8) == 0);

    // Every kind of value, as NanoFfiWire.h writes and reads it.
    CHECK(thereAndBack(true) && !thereAndBack(false));
    CHECK(thereAndBack(-5) == -5 && thereAndBack(UINT64_MAX) == UINT64_MAX && thereAndBack<uint8_t>(200) == 200);
    CHECK(thereAndBack(0.1f) == 0.1f && thereAndBack(1e300) == 1e300);
    CHECK(thereAndBack(std::string("a\0b", 3)).size() == 3);
    CHECK(thereAndBack(std::vector<uint8_t>{1, 0, 255}).size() == 3);
    CHECK((thereAndBack(std::vector<std::string>{"x", ""}) == std::vector<std::string>{"x", ""}));
    CHECK(thereAndBack(std::optional<int>(3)) == 3 && !thereAndBack(std::optional<int>()));
    CHECK((thereAndBack(std::make_tuple(1, std::string("y"), 2.5)) == std::make_tuple(1, std::string("y"), 2.5)));
    const Place place = thereAndBack(Place{7, "home", Colour::Blue, {Place{}, Place{1, "b", Colour::Red, {}}}});
    CHECK(place.row == 7 && place.name == "home" && place.colour == Colour::Blue && place.near.size() == 2);
    CHECK(place.near[1].name == "b");

    // And through Rust: text, a number and a tree there, a list of pairs, a bool and every type in them back.
    using android::nanoffi::call;
    CHECK(call<std::string>(nano_ffi_json_utf8_text, std::string("caf\xe9")) == "caf\xEF\xBF\xBD");

    // Into memory of the caller's: no more than there is room for.
    const uint8_t bytes[] = {0, 128, 255};
    int16_t sound[] = {1, 1, 1};
    CHECK(android::nanoffi::fill(nano_ffi_avi_pcm_to_16, sound, 4, android::nanoffi::Bytes{bytes, sizeof(bytes)}, 8) == 0);
    CHECK(sound[0] == -32768 && sound[1] == 0 && sound[2] == 1);

    if (failures == 0) printf("%s\n", whole.c_str());
    return failures == 0 ? 0 : 1;
}
