// NanoRelaxed and NanoStatusText: what one thread writes and another reads without a lock of its own
// (CU-NANO-HEAP). Header-only and free of Android dependencies so the host tests can exercise them.
#pragma once

#include <stdint.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <utility>

namespace android {

// A plain number, flag or enum of the render thread's that a worker reads too, or the other way
// round. Used as the plain type; every read and write is a relaxed atomic one, which is the same
// single load or store on arm64, so it costs a frame nothing. It orders nothing else: a flag that
// hands over other data is a std::atomic, or is under that data's mutex.
template <typename T>
class NanoRelaxed {
public:
    explicit NanoRelaxed(T v = T()) : mV(v) {}   // explicit: "c ? aRelaxed : aPlain" has one type then
    NanoRelaxed(const NanoRelaxed&) = delete;
    NanoRelaxed& operator=(const NanoRelaxed&) = delete;
    T operator=(T v) { mV.store(v, std::memory_order_relaxed); return v; }
    operator T() const { return mV.load(std::memory_order_relaxed); }
private:
    static_assert(std::atomic<T>::is_always_lock_free, "a NanoRelaxed is one plain load or store");
    std::atomic<T> mV;
};

// A line of text shown for a while ("Connecting..."), set by the render thread and by the workers
// that end what it speaks of. A bare std::string assigned by two threads, or while a frame draws it,
// writes to or reads freed memory.
class NanoStatusText {
public:
    static int64_t nowMs() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    void set(std::string text, int64_t forMs, int64_t now = nowMs()) {
        std::lock_guard<std::mutex> lk(mM);
        mText = std::move(text);
        mUntilMs = now + forMs;
    }
    void clear() { set(std::string(), 0); }
    // The text while its time runs, else "".
    std::string shown(int64_t now = nowMs()) const {
        std::lock_guard<std::mutex> lk(mM);
        return now < mUntilMs ? mText : std::string();
    }
private:
    mutable std::mutex mM;
    std::string mText;
    int64_t mUntilMs = 0;
};

}  // namespace android
