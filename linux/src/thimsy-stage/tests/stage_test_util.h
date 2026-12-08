// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Helpers for thimsy-stage's core tests: counting and finding actions.
#pragma once

#include <string>

#include "core/Types.h"

namespace stagetest {

using thimsy::stage::Act;
using thimsy::stage::ActKind;
using thimsy::stage::Acts;

inline int count(const Acts& acts, ActKind k) {
    int n = 0;
    for (const Act& a : acts) {
        if (a.kind == k) ++n;
    }
    return n;
}

// Actions of kind k with num (a signal, a freeze value, an exit status).
inline int count(const Acts& acts, ActKind k, int num) {
    int n = 0;
    for (const Act& a : acts) {
        if (a.kind == k && a.num == num) ++n;
    }
    return n;
}

// Actions of kind k with text (a RetroArch command, a key, a channel packet).
inline int count(const Acts& acts, ActKind k, const std::string& text) {
    int n = 0;
    for (const Act& a : acts) {
        if (a.kind == k && a.text == text) ++n;
    }
    return n;
}

// The index of the first action of kind k (and text, when given); -1 when none.
inline int indexOf(const Acts& acts, ActKind k, const std::string& text = std::string()) {
    for (size_t i = 0; i < acts.size(); ++i) {
        if (acts[i].kind == k && (text.empty() || acts[i].text == text)) return static_cast<int>(i);
    }
    return -1;
}

// Every action that is not a log line.
inline Acts effects(const Acts& acts) {
    Acts out;
    for (const Act& a : acts) {
        if (a.kind != ActKind::Log) out.push_back(a);
    }
    return out;
}

}  // namespace stagetest
