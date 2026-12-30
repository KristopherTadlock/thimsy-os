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

// How values cross between Nano's C++ and its Rust: written one after another into one run of bytes, which the other side
// reads in the same order. rust/crates/nano-core/src/wire.rs is the Rust half and has the same kinds.
//
// Each value has a byte in front that says its kind, so that two sides that differ stop at once: the difference is a fault
// in this repository, not an input's, and ends the program.
//
// What crosses: bool, whole numbers, float and double, enums (as their number), std::string, std::vector, std::map,
// std::optional, std::pair and std::tuple of them, and a struct that names its fields, in the order of its Rust twin's wire_struct!:
//
//     template <class W> void wire(W& w, Place& p) { w(p.row, p.name); }   // beside the struct, or in its layer
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace android {
namespace nanoffi {

// Bytes that a pointer leads to, as an argument.
inline std::string_view bytes(const void* data, size_t size) { return {static_cast<const char*>(data), size}; }

enum Kind : uint8_t { kBool = 1, kInt, kFloat, kBytes, kList, kNothing, kSomething };

class Out {
public:
    Out() { mBytes.reserve(240); }   // a short call's values in one piece of memory
    template <class... T>
    void operator()(const T&... value) { (put(value), ...); }

    // The head of a list: `count` elements follow.
    void list(size_t count) { word(kList, count); }

    const uint8_t* data() const { return reinterpret_cast<const uint8_t*>(mBytes.data()); }
    size_t size() const { return mBytes.size(); }

private:
    void word(Kind kind, uint64_t word) {
        char one[9] = {(char)kind};
        memcpy(one + 1, &word, sizeof(word));   // both sides are little-endian
        mBytes.append(one, sizeof(one));
    }
    void put(bool v) { const char one[2] = {kBool, v}; mBytes.append(one, sizeof(one)); }
    void put(const std::string& v) { word(kBytes, v.size()); mBytes += v; }
    void put(const std::vector<uint8_t>& v) {
        word(kBytes, v.size());
        if (!v.empty()) mBytes.append(reinterpret_cast<const char*>(v.data()), v.size());
    }
    // Bytes that are in no std::string yet.
    void put(std::string_view v) {
        word(kBytes, v.size());
        if (!v.empty()) mBytes.append(v.data(), v.size());
    }
    // No char*: it would become a bool.
    void put(const char* v) { put(std::string(v)); }
    template <class T>
    void put(const std::vector<T>& v) {
        list(v.size());
        for (const T& one : v) put(one);
    }
    template <class T>
    void put(const std::optional<T>& v) {
        mBytes.push_back(v ? kSomething : kNothing);
        if (v) put(*v);
    }
    template <class A, class B>
    void put(const std::pair<A, B>& v) { put(v.first); put(v.second); }
    template <class A, class B>
    void put(const std::map<A, B>& v) {
        list(v.size());
        for (const auto& one : v) put(one);
    }
    template <class... T>
    void put(const std::tuple<T...>& v) { std::apply([this](const T&... one) { (put(one), ...); }, v); }
    template <class T>
    void put(const T& v) {
        if constexpr (std::is_enum_v<T>) {
            put(static_cast<std::underlying_type_t<T>>(v));
        } else if constexpr (std::is_integral_v<T>) {
            word(kInt, (uint64_t)(int64_t)v);
        } else if constexpr (std::is_floating_point_v<T>) {
            const double d = v;
            uint64_t bits;
            memcpy(&bits, &d, sizeof(bits));
            word(kFloat, bits);
        } else {
            wire(*this, const_cast<T&>(v));   // reads it only
        }
    }

    std::string mBytes;
};

class In {
public:
    In(const uint8_t* data, size_t size) : mAt(data), mLeft(size) {}

    template <class... T>
    void operator()(T&... value) { (get(value), ...); }
    template <class T>
    T take() {
        T value{};
        get(value);
        return value;
    }
    size_t list() { return word(kList); }
    void end() const { check(mLeft == 0); }

private:
    // Not an assert: those are off in a release.
    static void check(bool same) { if (!same) abort(); }
    const uint8_t* bytes(size_t count) {
        check(count <= mLeft);
        const uint8_t* at = mAt;
        mAt += count;
        mLeft -= count;
        return at;
    }
    uint8_t kind() { return *bytes(1); }
    uint64_t word(Kind want) {
        check(kind() == want);
        uint64_t word;
        memcpy(&word, bytes(sizeof(word)), sizeof(word));
        return word;
    }
    void get(bool& v) { check(kind() == kBool); v = kind() != 0; }
    void get(std::string& v) {
        const size_t n = word(kBytes);
        v.assign(reinterpret_cast<const char*>(bytes(n)), n);
    }
    void get(std::vector<uint8_t>& v) {
        const size_t n = word(kBytes);
        const uint8_t* at = bytes(n);
        v.assign(at, at + n);
    }
    template <class T>
    void get(std::vector<T>& v) {
        const size_t n = list();
        v.clear();
        for (size_t i = 0; i < n; i++) v.push_back(take<T>());
    }
    template <class T>
    void get(std::optional<T>& v) {
        const uint8_t k = kind();
        check(k == kNothing || k == kSomething);
        v.reset();
        if (k == kSomething) v = take<T>();
    }
    template <class A, class B>
    void get(std::pair<A, B>& v) { get(v.first); get(v.second); }
    template <class A, class B>
    void get(std::map<A, B>& v) {
        const size_t n = list();
        v.clear();
        for (size_t i = 0; i < n; i++) v.insert(take<std::pair<A, B>>());
    }
    template <class... T>
    void get(std::tuple<T...>& v) { std::apply([this](T&... one) { (get(one), ...); }, v); }
    template <class T>
    void get(T& v) {
        if constexpr (std::is_enum_v<T>) {
            v = static_cast<T>(take<std::underlying_type_t<T>>());
        } else if constexpr (std::is_integral_v<T>) {
            const int64_t w = (int64_t)word(kInt);
            v = (T)w;
            check((int64_t)v == w);
        } else if constexpr (std::is_floating_point_v<T>) {
            const uint64_t bits = word(kFloat);
            double d;
            memcpy(&d, &bits, sizeof(d));
            v = (T)d;
        } else {
            wire(*this, v);
        }
    }

    const uint8_t* mAt;
    size_t mLeft;
};

}  // namespace nanoffi
}  // namespace android
