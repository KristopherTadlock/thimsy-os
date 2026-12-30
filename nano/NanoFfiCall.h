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

// Calling Nano's Rust (NanoFfi.h) from the .cpp file of a module that is Rust: that file and its header keep the module's
// C++ interface, and each function in it is one call.
//
//     std::string utf8Text(const std::string& s) { return nanoffi::call<std::string>(nano_ffi_json_utf8_text, s); }
//
// Where the Rust asks something of its caller, or is told to stop:
//
//     nanoffi::Host host([&](uint32_t which, nanoffi::In& in, nanoffi::Out& out) { ... }, &cancel);
//     nanoffi::call<bool>(nano_ffi_job_run, host, from, to);
//
// An object: nanoffi::Object keeps what a _new function made and gives it to its _free.
//
// What is large and wanted often goes into memory of the caller's (a vector resized before), without a copy between:
//
//     const int64_t got = nanoffi::fill(nano_ffi_read_at, buf.data(), buf.size(), fd, at);
#pragma once

#include <errno.h>

#include <atomic>
#include <functional>
#include <utility>

#include "NanoFfi.h"
#include "NanoFfiWire.h"

namespace android {
namespace nanoffi {

// The answer to a question. One that takes much gets it in pieces first, which are not copied, as often as there are any;
// false: the Rust wants no more. A piece can lead to another question.
class Reply : public Out {
public:
    explicit Reply(void* to) : mTo(to) {}
    bool piece(const void* data, size_t size) const {
        return nano_ffi_piece(mTo, static_cast<const uint8_t*>(data), size);
    }

private:
    void* mTo;
};

// Takes the answer as an Out& or, for its pieces, a Reply&.
using Ask = std::function<void(uint32_t which, In& in, Reply& out)>;

// What a call may ask back, and the flag that ends it early (null: none). It stays where it is for as long as the call, or
// the object that got it, lives.
class Host {
public:
    explicit Host(Ask ask, const std::atomic<bool>* stopped = nullptr) : mAsk(std::move(ask)) {
        mC = {this, &Host::asked, stopped};
    }
    explicit Host(const std::atomic<bool>* stopped) : Host(nullptr, stopped) {}
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;
    const NanoFfiHost* c() const { return &mC; }

private:
    static void asked(void* context, uint32_t which, const uint8_t* data, size_t size, void* to) {
        In in(data, size);
        Reply out(to);
        static_cast<Host*>(context)->mAsk(which, in, out);
        in.end();
        nano_ffi_answer(to, out.data(), out.size());
    }
    Ask mAsk;
    NanoFfiHost mC;
};

template <class R>
R answered(NanoFfiAnswer answer) {
    In in(answer.data, answer.size);
    if constexpr (std::is_void_v<R>) {
        in.end();
        nano_ffi_free(answer);
    } else {
        R value = in.take<R>();
        in.end();
        nano_ffi_free(answer);
        return value;
    }
}

template <class R, class... T>
R callOn(NanoFfiFunction function, void* self, const NanoFfiHost* host, const T&... argument) {
    Out out;
    out(argument...);
    return answered<R>(function(self, host, out.data(), out.size()));
}

template <class R, class... T>
R call(NanoFfiFunction function, const T&... argument) { return callOn<R>(function, nullptr, nullptr, argument...); }
template <class R, class... T>
R call(NanoFfiFunction function, const Host& host, const T&... argument) {
    return callOn<R>(function, nullptr, host.c(), argument...);
}

template <class... T>
int64_t fill(NanoFfiFill function, void* to, size_t room, const T&... argument) {
    Out out;
    out(argument...);
    return function(nullptr, out.data(), out.size(), static_cast<uint8_t*>(to), room);
}

// The answer of a call that gives C's error number, 0 for none: whether it worked, with errno set where it did not.
inline bool done(int error) {
    if (error != 0) errno = error;
    return error == 0;
}
// The same of a call that opens a file, which gives its descriptor or the error number below zero: the descriptor, or -1.
inline int opened(int answer) {
    if (answer < 0) errno = -answer;
    return answer < 0 ? -1 : answer;
}

// An object of the Rust's. Two threads do not use it at once, but for fill(): any number may, while none calls it.
class Object {
public:
    Object() = default;
    template <class... T>
    Object(NanoFfiNew make, NanoFfiDrop drop, const Host* host, const T&... argument) : mDrop(drop) {
        Out out;
        out(argument...);
        mSelf = make(host ? host->c() : nullptr, out.data(), out.size());
    }
    Object(Object&& o) noexcept : mSelf(std::exchange(o.mSelf, nullptr)), mDrop(o.mDrop) {}
    Object& operator=(Object&& o) noexcept {
        std::swap(mSelf, o.mSelf);
        std::swap(mDrop, o.mDrop);
        return *this;
    }
    ~Object() { if (mSelf) mDrop(mSelf); }
    explicit operator bool() const { return mSelf != nullptr; }

    template <class R, class... T>
    R call(NanoFfiFunction function, const T&... argument) const { return callOn<R>(function, mSelf, nullptr, argument...); }
    template <class R, class... T>
    R call(NanoFfiFunction function, const Host& host, const T&... argument) const {
        return callOn<R>(function, mSelf, host.c(), argument...);
    }
    template <class... T>
    int64_t fill(NanoFfiFill function, void* to, size_t room, const T&... argument) const {
        Out out;
        out(argument...);
        return function(mSelf, out.data(), out.size(), static_cast<uint8_t*>(to), room);
    }

private:
    void* mSelf = nullptr;
    NanoFfiDrop mDrop = nullptr;
};

}  // namespace nanoffi
}  // namespace android
