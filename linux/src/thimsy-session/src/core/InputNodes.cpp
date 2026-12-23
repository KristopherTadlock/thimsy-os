// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/InputNodes.h"

#include <limits.h>
#include <stdlib.h>

#include <algorithm>
#include <iterator>

namespace thimsy {
namespace session {

const char* toString(NodeUse u) {
    switch (u) {
        case NodeUse::Read: return "read";
        case NodeUse::Pad: return "pad";
        case NodeUse::Foreign: return "a port's";
        case NodeUse::Later: return "later";
        case NodeUse::Unsure: return "a port's or padd's";
    }
    return "?";
}

InputNode inputNode(const Sysfs& sysfs, const std::string& event) {
    InputNode n;
    n.event = event;
    // /sys/class/input/event7 leads to /sys/devices/.../input/input12/event7.
    char real[PATH_MAX];
    if (!realpath(sysfs.path("/sys/class/input/" + event).c_str(), real)) return n;
    std::string path = real;
    n.isVirtual = path.find("/devices/virtual/input/") != std::string::npos;
    path.erase(path.rfind('/'));
    const std::string parent = path.substr(path.rfind('/') + 1);
    if (thimsy::padd::isInputName(parent)) n.input = parent;
    return n;
}

std::vector<InputNode> inputNodes(const Sysfs& sysfs) {
    std::vector<InputNode> out;
    for (const std::string& name : sysfs.list("/sys/class/input")) {
        if (name.compare(0, 5, "event") == 0) out.push_back(inputNode(sysfs, name));
    }
    return out;
}

void InputNodes::update(const std::vector<InputNode>& nodes, Ms now, bool settle) {
    std::set<std::string> there;
    for (const InputNode& n : nodes) there.insert(n.input);
    auto gone = [&there](const std::string& input) { return there.count(input) == 0; };
    for (auto it = waiting_.begin(); it != waiting_.end();) it = gone(it->first) ? waiting_.erase(it) : std::next(it);
    for (auto it = known_.begin(); it != known_.end();) it = gone(*it) ? known_.erase(it) : std::next(it);
    for (auto it = foreign_.begin(); it != foreign_.end();) it = gone(*it) ? foreign_.erase(it) : std::next(it);
    uses_.clear();
    for (const InputNode& n : nodes) uses_[n.event] = decide(n, now, settle);
}

NodeUse InputNodes::decide(const InputNode& n, Ms now, bool settle) {
    if (!n.isVirtual) return NodeUse::Read;
    const auto listed = listed_.find(n.input);
    if (listed != listed_.end()) {
        waiting_.erase(n.input);
        known_.erase(n.input);
        foreign_.erase(n.input);
        return listed->second == thimsy::padd::DeviceKind::Pad ? NodeUse::Pad : NodeUse::Read;
    }
    if (known_.count(n.input)) return NodeUse::Read;
    if (foreign_.count(n.input)) {
        if (portRuns_) return NodeUse::Foreign;
        foreign_.erase(n.input);   // it outlived every launched program: none of them made it
        known_.insert(n.input);
        return NodeUse::Read;
    }
    const auto since = waiting_.emplace(n.input, now).first;
    if (!settle && now - since->second < kListWaitMs) return portRuns_ ? NodeUse::Unsure : NodeUse::Later;
    waiting_.erase(since);
    if (portRuns_) {
        foreign_.insert(n.input);
        return NodeUse::Foreign;
    }
    known_.insert(n.input);
    return NodeUse::Read;
}

NodeUse InputNodes::use(const std::string& event) const {
    const auto it = uses_.find(event);
    return it == uses_.end() ? NodeUse::Later : it->second;
}

Ms InputNodes::nextDeadline() const {
    Ms at = kNever;
    for (const auto& w : waiting_) at = at == kNever ? w.second + kListWaitMs : std::min(at, w.second + kListWaitMs);
    return at;
}

bool InputNodes::actionFor(NodeUse use, gid_t uinputGid, NodeAction* action) {
    switch (use) {
        case NodeUse::Read: return true;
        case NodeUse::Pad: action->mode |= 0020; return true;
        case NodeUse::Foreign:
            action->gid = uinputGid;
            action->mode = uinputGid == 0 ? 0600 : 0660;
            return true;
        case NodeUse::Unsure:   // one of padd's reaches the session's keys: read, as those may be
            action->gid = uinputGid;
            action->mode = uinputGid == 0 ? 0600 : 0640;
            return true;
        case NodeUse::Later: return false;
    }
    return false;
}

}  // namespace session
}  // namespace thimsy
