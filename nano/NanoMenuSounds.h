// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// What the menu's sounds do next (NanoMenuPS3Boot.cpp plays them): the DSi home's Menu Music, whose stream
// is opened on a thread because that can take seconds, and an ES-DE theme's own sounds. No Android code:
// host tested.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>

namespace menusounds {

// The Menu Music's player, which one thread at a time may touch: the one that opens it from Open to opened() or
// closed(), the render thread otherwise.
class Music {
 public:
    enum class Do {
        Nothing,
        Open,   // on a thread: open and play, then opened()
        Loop,   // it plays: start again at its end
        Stop,
    };

    // After an open that failed. While Android starts, the services it needs are not there for some
    // seconds, and a new try with every frame took time from them.
    static constexpr int64_t kRetryMs = 500;

    // Render thread, with every frame of the home.
    Do tick(bool wanted, int64_t nowMs) {
        if (!wanted && cancelOpen()) return Do::Nothing;
        const State s = mState.load();
        if (s == State::Opening || s == State::Cancelled) return Do::Nothing;   // the thread has the player
        if (!wanted) {
            if (s != State::Playing) return Do::Nothing;
            mState.store(State::Stopped);
            return Do::Stop;
        }
        if (s == State::Playing) return Do::Loop;
        if (nowMs < mRetryAtMs.load()) return Do::Nothing;
        mState.store(State::Opening);
        return Do::Open;
    }

    // Render thread, where the ticks end while the music may play: the screen goes dark, a game or app takes
    // the screen, Nano ends. True: close the player now. An open still under way is closed by its thread.
    bool rest() {
        if (cancelOpen()) return false;
        const State s = mState.load();
        if (s == State::Closed || s == State::Cancelled) return false;
        mState.store(State::Closed);
        return true;
    }

    // The thread, once it has opened the player and started it. False: nobody wants it any more, or it did not
    // open. The thread closes the player then and calls closed().
    bool opened(bool ok, int64_t nowMs) {
        if (!ok) {
            mRetryAtMs.store(nowMs + kRetryMs);
            return false;
        }
        State s = State::Opening;
        return mState.compare_exchange_strong(s, State::Playing);
    }
    void closed() { mState.store(State::Closed); }

 private:
    enum class State { Closed, Opening, Cancelled, Playing, Stopped };

    bool cancelOpen() {
        State s = State::Opening;
        return mState.compare_exchange_strong(s, State::Cancelled);
    }

    std::atomic<State> mState{State::Closed};
    std::atomic<int64_t> mRetryAtMs{0};
};

// One sound of an ES-DE theme. The file is the theme's, so it may be missing or of a kind Nano does not play:
// it is read once, not again with every press.
class ThemeClip {
 public:
    enum class Do {
        Nothing,
        Play,
        Load,   // on a thread, then loaded()
    };

    // Render thread.
    Do press(const std::string& path) {
        if (path.empty() || mLoading.load()) return Do::Nothing;   // the thread writes the two below
        if (path == mPath) return mPlayable ? Do::Play : Do::Nothing;
        mLoading.store(true);
        return Do::Load;
    }

    // The thread.
    void loaded(const std::string& path, bool ok) {
        mPath = path;
        mPlayable = ok;
        mLoading.store(false);
    }

    // Render thread: a theme was loaded, perhaps the same one with other files.
    void forget() {
        if (!mLoading.load()) mPath.clear();
    }

 private:
    std::atomic<bool> mLoading{false};
    std::string mPath;
    bool mPlayable = false;
};

}  // namespace menusounds
