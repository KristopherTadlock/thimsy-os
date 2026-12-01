// Merge Controllers (docs/linux/controls.md 4.7 and 4.11; the owner's OA-76 Q1): which pads are
// player 1, and which player every other pad is. Header only and plain C++, so Nano (the Settings
// and Quick Menu rows), thimsy-padd on Linux and gammapad on Android share one rule (OA-72, OA-73),
// held to the same cases (test/fixtures/players/cases.json).
//
// The owner: "If docked we need to merge", and "only the first controller is player 1 along with
// the built in controls. The rest are players 2 - N." So:
//   - Merge Controllers on: the built-in controls and the FIRST external controller together are
//     player 1 (both drive player 1's one pad); every further controller is its own player, 2 to N.
//   - Merge Controllers off: the built-in pad is player 1 and each external controller is its own
//     player from 2.
//   - Docked (a monitor connected, in Docked mode), Merge Controllers is on unless the player turned
//     it off; handheld it is off unless the player turned it on. The one Merge Controllers row shows
//     the value for the state the device is in and changes that state's key, so the choice is kept
//     for docked and for handheld play separately (kMergeDockedKey, kMergeHandheldKey).
//   - The first controller: of the external controllers connected now, the one connected earliest
//     (pads already there when the daemon starts count in their node order; a pad that reconnects is
//     a new arrival). When it goes, the next one in connection order becomes the merged one and gives
//     its own number back (promotion).
//   - "The rest are players 2 - N": whenever the merged controller changes (merge turned on or off,
//     or a promotion), the other controllers are numbered again 2 to N with no gap, in the order of
//     their numbers (player 3 becomes 2 when 2 is merged; renumber). Merge turned on merges the
//     earliest connected controller and closes the gap its number leaves; merge turned off closes the
//     gaps, then gives the controller that was merged the next number (N + 1).
//   - A controller that arrives takes the lowest free number, 2 or more. A controller that is not the
//     merged one going away only frees its number: the others keep theirs until the merged controller
//     next changes, and the next controller to arrive fills the gap. (Whether a plain unplug should
//     close the gap at once, renumbering the players after it mid-game, is for the owner to confirm:
//     docs/linux/controls.md 4.11.)
//   - A renumbered controller is an Unmirror of its old number then a Mirror of its new one, so the
//     caller recreates its own device (padd: its mirror, with the number in its phys; gammapad, after
//     the AOSP job: EventHub adds the pad's device again, so its lowest-free number follows). The
//     changes come lowest new number first, and numbers only move down, so a Mirror's number is always
//     free when it comes.
// persist.gammaos.gamepad.merge (the old Merge Controllers row, which gammapad only logged) is retired
// and read by nothing: a value left there from an older build must not count.
#pragma once

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace android {
namespace padmerge {

// Merge Controllers while docked, and while handheld ("1" on, "0" off; unset: the default below).
inline constexpr const char* kMergeDockedKey = "persist.gammaos.gamepad.merge.docked";
inline constexpr const char* kMergeHandheldKey = "persist.gammaos.gamepad.merge.handheld";
inline constexpr bool kMergeDockedDefault = true;
inline constexpr bool kMergeHandheldDefault = false;
// The external display mode (Settings > Display Settings > External Display): "docked" (also unset,
// and any value but these two), "dual" or "mirror". system_server reads it the same way.
inline constexpr const char* kDisplayModeKey = "persist.gammaos.display.mode";

// Docked, for merging: a monitor is connected and the display mode is Docked. Dual Screen and Mirror
// keep the built-in screen in use, so they count as handheld.
inline bool docked(bool monitorConnected, std::string_view displayMode) {
    return monitorConnected && displayMode != "dual" && displayMode != "mirror";
}

// The key the Merge Controllers row reads and writes in that state, and its default.
inline const char* mergeKeyFor(bool isDocked) { return isDocked ? kMergeDockedKey : kMergeHandheldKey; }
inline bool mergeDefaultFor(bool isDocked) { return isDocked ? kMergeDockedDefault : kMergeHandheldDefault; }
inline const char* mergeDefaultText(bool isDocked) { return mergeDefaultFor(isDocked) ? "1" : "0"; }

// A stored switch: 1/0, true/false, on/off, yes/no, y/n; anything else (unset) is def.
inline bool boolValue(std::string_view v, bool def) {
    if (v == "0" || v == "n" || v == "no" || v == "false" || v == "off") return false;
    if (v == "1" || v == "y" || v == "yes" || v == "true" || v == "on") return true;
    return def;
}

// Whether the pads merge now. get: a store read (the key's value, "" when unset).
template <class Get>
bool mergeOn(bool isDocked, Get&& get) {
    return boolValue(std::string(get(std::string(mergeKeyFor(isDocked)))), mergeDefaultFor(isDocked));
}

// The players of the built-in pad and the external pads, as pads come, go and the switch changes.
// An external pad is known by the caller's id (any int; padd: its slot, gammapad: its fd). Pure.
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

    // A pad connected. An id already known changes nothing.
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

    // A pad went away (unplugged, or its node failed). The merged pad going promotes the next one.
    std::vector<Change> leave(int id) {
        std::vector<Change> out;
        auto at = std::find(order_.begin(), order_.end(), id);
        if (at == order_.end()) return out;
        order_.erase(at);
        if (merged_ && *merged_ == id) {
            merged_.reset();
            out.push_back({Change::Kind::Unmerge, id, kBuiltIn});
            if (merge_) {
                promote(&out);
                renumber(&out);
            }
            return out;
        }
        auto it = number_.find(id);
        if (it != number_.end()) {
            out.push_back({Change::Kind::Unmirror, id, it->second});
            number_.erase(it);
        }
        return out;
    }

    // Merge Controllers turned on or off (the dock state changed, or the player's row). Either way the
    // other pads are numbered 2 to N again (renumber).
    std::vector<Change> setMerge(bool on) {
        std::vector<Change> out;
        if (on == merge_) return out;
        merge_ = on;
        if (on) {
            promote(&out);
            renumber(&out);
        } else if (merged_) {
            const int id = *merged_;
            merged_.reset();
            out.push_back({Change::Kind::Unmerge, id, kBuiltIn});
            renumber(&out);
            const int n = lowestFree();
            number_[id] = n;
            out.push_back({Change::Kind::Mirror, id, n});
        }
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
    // With merge on and no merged pad: the earliest connected pad gives its number back and merges.
    void promote(std::vector<Change>* out) {
        if (merged_ || order_.empty()) return;
        const int id = order_.front();
        auto it = number_.find(id);
        if (it != number_.end()) {
            out->push_back({Change::Kind::Unmirror, id, it->second});
            number_.erase(it);
        }
        merged_ = id;
        out->push_back({Change::Kind::Merge, id, kBuiltIn});
    }

    // The unmerged pads numbered 2 to N again, in the order of their numbers: each one whose number
    // changes is an Unmirror of the old and a Mirror of the new, lowest new number first.
    void renumber(std::vector<Change>* out) {
        std::vector<std::pair<int, int>> byNumber;  // (number, id)
        for (const auto& p : number_) byNumber.push_back({p.second, p.first});
        std::sort(byNumber.begin(), byNumber.end());
        int next = kBuiltIn + 1;
        for (const auto& p : byNumber) {
            const int id = p.second;
            if (p.first != next) {
                out->push_back({Change::Kind::Unmirror, id, p.first});
                number_[id] = next;
                out->push_back({Change::Kind::Mirror, id, next});
            }
            ++next;
        }
    }

    bool merge_ = false;
    std::vector<int> order_;     // connected pads, earliest first
    std::map<int, int> number_;  // an unmerged pad's own number (2 or more)
    std::optional<int> merged_;  // the pad merged into player 1, while merge_ is on
};

}  // namespace padmerge
}  // namespace android
