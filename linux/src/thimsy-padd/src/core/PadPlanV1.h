// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Thimsy OS contributors
//
// padd's player plan as it was before the player slots (OA-76 Q1, OA-77): NanoPadMerge.h's first
// version, kept here because that header now holds the owner's owner56-1 plan (Join/Part/Wait, 16
// players, overlap, remembered numbers), which gammapad and Nano follow and the Router does not yet:
// it makes one mirror per pad, not one device per player. To be deleted when the Router moves to
// android::padmerge::PlayerPlan (docs/linux/DECISIONS.md CU-SYNC57-6, "padd's planner"); its cases
// are tests/traces/players/plan_v1_cases.json. The Merge Controllers key and its reading are the
// shared header's already.
//
// The owner (OA-76 Q1): "only the first controller is player 1 along with the built in controls. The
// rest are players 2 - N." And (OA-77): "The numbers should be assigned once", "Merging happens any
// time a controller is attached", and the numbers can be reassigned in an External Controllers
// sub-section of the Quick Menu's controller section. So:
//   - Merge Controllers on (the default, in every display mode: handheld, Docked, Dual Screen and
//     Mirror alike): the built-in controls and one external controller together are player 1 (both
//     drive player 1's one pad); every other external controller is its own player, 2 and up.
//   - Merge Controllers off: the built-in controls are player 1 alone, and every external controller
//     is its own player from 2.
//   - Numbers are assigned once: a controller takes its number when it connects and keeps it until it
//     disconnects. Nothing renumbers on its own: unplugging player 1's controller promotes nobody, and
//     unplugging any other leaves a gap. A freed number stays free until a controller connects, which
//     takes the lowest free number: 1 too, with merge on and no external controller holding it (so a
//     pad plugged back in returns to player 1), else the lowest of 2 or more.
//   - Reassignment (the External Controllers sub-section; reassigned and PlayerPlan::assign): the
//     player gives a controller any number from 1 (merge on) or 2 (merge off) to kMaxPlayers. A
//     number another controller holds is swapped: that one takes the chosen controller's old number.
//     It lasts while the controller stays connected; a controller that reconnects is a new arrival.
//   - Merge turned off: the controller that was player 1 takes the lowest free number of 2 or more;
//     nobody else moves. Merge turned on: the controller that was player 1 when it was turned off, if
//     it is still connected, else the earliest connected one, joins player 1, and its own number is
//     freed; nobody else moves.
//   - A moved controller is an Unmirror (or Unmerge) of its old place then a Mirror (or Merge) of its
//     new one, so the caller recreates its own device (padd: its mirror, with the number in its phys;
//     gammapad, after the AOSP job: its virtual device). Every place is given up before any is taken,
//     so a Mirror's number is always free when it comes.
#pragma once

#include <algorithm>
#include <map>
#include <optional>
#include <vector>

#include "NanoPadMerge.h"

namespace padd {
namespace plan1 {

using android::padmerge::kMergeDefault;

// The highest number padd takes in sys.thimsy.padd.assign: it publishes this many players' keys
// (thimsy/padd_protocol.h's kMaxPublishedPlayers, which the Router checks it against). A
// controller that arrives past it still takes the next number.
inline constexpr int kMaxPlayers = 8;

// The lowest number the External Controllers sub-section offers: 1 with merge on (joined with the
// built-in controls), 2 with it off (the built-in controls are player 1 alone).
inline int firstChoice(bool merge) { return merge ? 1 : 2; }

// A reassignment: players holds every connected external controller's number (its id, the caller's
// handle, to its number; 1 for the one joined with the built-in controls). Returns the numbers after
// `id` takes `player`, the controller that held `player` (if any) taking id's old number. Nothing
// (no change) for an unknown id, a number outside firstChoice(merge) to kMaxPlayers, or the number
// it has. Pure: PlayerPlan::assign makes its changes from it, and Nano shows its answer at once.
inline std::optional<std::map<int, int>> reassigned(const std::map<int, int>& players, int id, int player,
                                                     bool merge) {
    auto self = players.find(id);
    if (self == players.end() || player < firstChoice(merge) || player > kMaxPlayers) return std::nullopt;
    const int old = self->second;
    if (old == player) return std::nullopt;
    std::map<int, int> out = players;
    for (auto& p : out) {
        if (p.second == player) p.second = old;
    }
    out[id] = player;
    return out;
}

// The players of the external pads, as pads come, go, are reassigned and the switch changes. An
// external pad is known by the caller's id (any int; padd: its slot, gammapad: its fd). Pure.
class PlayerPlan {
 public:
    static constexpr int kBuiltIn = 1;  // the built-in pad's number, and the merged pad's

    // What the caller does, in the order given: Mirror gives the pad its own player (padd: its mirror,
    // with the number in its phys); Unmirror takes it away; Merge feeds the pad into player 1's pad
    // (padd: Thimsy Gamepad; gammapad: its virtual pad); Unmerge takes it out again.
    struct Change {
        enum class Kind { Mirror, Unmirror, Merge, Unmerge };
        Kind kind = Kind::Mirror;
        int id = -1;
        int player = 0;  // Mirror, Unmirror: the pad's own number; Merge, Unmerge: kBuiltIn
        bool operator==(const Change& o) const { return kind == o.kind && id == o.id && player == o.player; }
    };

    bool merge() const { return merge_; }
    // The merged pad, if any.
    std::optional<int> merged() const { return merged_; }
    // A pad's player: kBuiltIn for the merged pad, its own number otherwise, 0 for an unknown id.
    int playerOf(int id) const {
        if (merged_ && *merged_ == id) return kBuiltIn;
        auto it = number_.find(id);
        return it == number_.end() ? 0 : it->second;
    }
    // The pads connected, earliest first.
    const std::vector<int>& order() const { return order_; }
    bool has(int id) const { return std::find(order_.begin(), order_.end(), id) != order_.end(); }
    // Every connected pad's player (id to number), as reassigned takes them.
    std::map<int, int> players() const {
        std::map<int, int> out = number_;
        if (merged_) out[*merged_] = kBuiltIn;
        return out;
    }

    // A pad connected: the lowest free number, player 1 included while merge is on and no pad is
    // merged. An id already known changes nothing.
    std::vector<Change> arrive(int id) {
        std::vector<Change> out;
        if (has(id)) return out;
        order_.push_back(id);
        if (merge_ && !merged_) {
            merged_ = id;
            out.push_back({Change::Kind::Merge, id, kBuiltIn});
        } else {
            const int n = lowestFree();
            number_[id] = n;
            out.push_back({Change::Kind::Mirror, id, n});
        }
        return out;
    }

    // A pad went away (unplugged, or its node failed): its place is free. Nobody else moves.
    std::vector<Change> leave(int id) {
        std::vector<Change> out;
        auto at = std::find(order_.begin(), order_.end(), id);
        if (at == order_.end()) return out;
        order_.erase(at);
        if (lastMerged_ && *lastMerged_ == id) lastMerged_.reset();
        if (merged_ && *merged_ == id) {
            merged_.reset();
            out.push_back({Change::Kind::Unmerge, id, kBuiltIn});
            return out;
        }
        auto it = number_.find(id);
        if (it != number_.end()) {
            out.push_back({Change::Kind::Unmirror, id, it->second});
            number_.erase(it);
        }
        return out;
    }

    // Merge Controllers turned on or off (the player's row). Off: the merged pad takes the lowest free
    // number of 2 or more. On: the pad that was merged when it was turned off, if still connected,
    // else the earliest connected pad, is merged and frees its number. Nobody else moves.
    std::vector<Change> setMerge(bool on) {
        std::vector<Change> out;
        if (on == merge_) return out;
        merge_ = on;
        if (on) {
            if (order_.empty()) return out;
            const int id = lastMerged_ && has(*lastMerged_) ? *lastMerged_ : order_.front();
            lastMerged_.reset();
            auto it = number_.find(id);
            if (it != number_.end()) {
                out.push_back({Change::Kind::Unmirror, id, it->second});
                number_.erase(it);
            }
            merged_ = id;
            out.push_back({Change::Kind::Merge, id, kBuiltIn});
        } else if (merged_) {
            const int id = *merged_;
            merged_.reset();
            lastMerged_ = id;
            out.push_back({Change::Kind::Unmerge, id, kBuiltIn});
            const int n = lowestFree();
            number_[id] = n;
            out.push_back({Change::Kind::Mirror, id, n});
        }
        return out;
    }

    // The player gives pad `id` the number `player` (reassigned's rule): the pad that held it takes
    // id's old number. Both give up their places first (id's first), then take their new ones (id's
    // first). Nothing for a reassignment the rule refuses.
    std::vector<Change> assign(int id, int player) {
        std::vector<Change> out;
        const std::map<int, int> before = players();
        if (!reassigned(before, id, player, merge_)) return out;
        const int old = before.at(id);
        std::optional<int> other;  // the pad that held `player`
        for (const auto& p : before) {
            if (p.first != id && p.second == player) other = p.first;
        }
        auto giveUp = [&](int pad, int number) {
            if (number == kBuiltIn) {
                merged_.reset();
                out.push_back({Change::Kind::Unmerge, pad, kBuiltIn});
            } else {
                number_.erase(pad);
                out.push_back({Change::Kind::Unmirror, pad, number});
            }
        };
        auto take = [&](int pad, int number) {
            if (number == kBuiltIn) {
                merged_ = pad;
                out.push_back({Change::Kind::Merge, pad, kBuiltIn});
            } else {
                number_[pad] = number;
                out.push_back({Change::Kind::Mirror, pad, number});
            }
        };
        giveUp(id, old);
        if (other) giveUp(*other, player);
        take(id, player);
        if (other) take(*other, old);
        return out;
    }

    // The lowest number of 2 or more no pad has.
    int lowestFree() const {
        int n = kBuiltIn + 1;
        for (;;) {
            bool taken = false;
            for (const auto& p : number_) taken = taken || p.second == n;
            if (!taken) return n;
            ++n;
        }
    }

 private:
    bool merge_ = kMergeDefault;
    std::vector<int> order_;         // connected pads, earliest first
    std::map<int, int> number_;      // an unmerged pad's own number (2 or more)
    std::optional<int> merged_;      // the pad merged into player 1, while merge_ is on
    std::optional<int> lastMerged_;  // the pad merged when merge was last turned off, while connected
};

}  // namespace plan1
}  // namespace padd
