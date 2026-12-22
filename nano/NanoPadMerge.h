// Merge Controllers and player numbers: which player every controller is.
// player_slots_plan.md §5 (owner56-1, req 6/7/8/13, Q6/Q7/Q8), extending the
// linux-next OA-76/OA-77 planner. Header only and plain C++, so Nano (the
// External Controllers screen), thimsy-padd on Linux and gammapad on Android
// share one rule, held to the same cases (test/fixtures/players/cases.json,
// T-M1..T-M19 and T-M22 in §20.1).
//
// The rule (§5):
//   - 16 players. The built-in controls are always player 1 (req 13): they
//     join slot 1 on arrival in both Merge modes, whatever else is there,
//     are never waiting and never remembered, and assign() naming them
//     changes nothing. The Merge toggle moves only external controllers.
//   - Merge Controllers on (the default): one automatic external controller
//     joins slot 1 with the built-in controls (the merged pad); every other
//     external is its own player, 2 and up. Merge off: the built-in
//     controls are player 1 alone (plus any controller set to Player 1 by
//     hand) and externals are numbered from 2.
//   - An arriving external takes, in order: its remembered number from
//     earlier in this boot (below); slot 1 if isFree(1); else the lowest
//     free number in 2..16; else it waits (player 0, Q8). Adding a
//     controller never moves anyone else. A departure frees only its own
//     number: nobody is renumbered, and the earliest waiting controller
//     takes the lowest free number at once.
//   - Remembered numbers (Q6/Q7), per controller key, until the handheld
//     restarts (newBoot() forgets them; a gammapad restart re-seeds them
//     from the slots file's `seen` lines via remember()): a hand-set number
//     is taken back even if another controller has it now (they share it)
//     and stays manual; an automatic number is taken back only if free
//     (isFree), else the arrival falls through to the lowest free number.
//     Either way the entry is consumed. At most kMaxRemembered (64) keys
//     are kept, oldest forgotten first (T-M19). A waiting controller's
//     departure remembers nothing, and neither does the built-in member's.
//     An empty key is never remembered (the caller could not tell two such
//     controllers apart on return).
//   - Reassignment by hand (assign, externals only): Player 1..16 in both
//     Merge modes, overlap allowed (anyone already there stays; no swap),
//     marked manual. Player 0 is "Automatic": the manual mark drops and the
//     controller takes the lowest free number now, counting its own number
//     as free only if nobody else shares it (so it may keep its number, or
//     wait if every number is taken by someone else). Assigning the number
//     a controller already has emits no Change but still marks it manual.
//     Numbers outside 0..16, unknown ids and the built-in member change
//     nothing. A waiting controller can be given any number by hand.
//   - Merge toggled (OA-77, §5.6): On -> Off, the merged pad (the automatic
//     external in slot 1) takes the lowest free number from 2, or waits if
//     2..16 are all taken; hand-set Player 1 controllers stay. Off -> On,
//     the pad that was merged when Merge went off, if still connected and
//     still automatic, else the earliest connected automatic external,
//     joins slot 1 and frees its number (a waiting controller may then
//     take the freed number). Nobody else moves either way.
//   - Defensive (§5.10, T-M5): if no built-in member is present, isFree(1)
//     counts slot 1 as free while it has no member at all, in both Merge
//     modes, so the first external takes slot 1 alone; the Merge toggle
//     then moves nobody into or out of slot 1. When the built-in member
//     does arrive under Merge Off, an automatic external in slot 1 is
//     displaced to the lowest free number from 2 (or waits), as on
//     Merge On -> Off; a hand-set Player 1 external stays, and under
//     Merge On the automatic external simply becomes the merged pad. This is a fault state (a
//     profile that does not name its built-in pad), not a configuration.
//   - Boot (§5.8): arriveBoot() plans the built-in member first, then
//     externals sorted by (bus: USB before Bluetooth, phys, uniq), so the
//     plan is the same on every boot whatever readdir order was.
//   - A gammapad restart within one boot (§5.8) restores present
//     controllers exactly with restore() (player and manual mark as
//     published, built-in forced to slot 1) and departed ones' numbers
//     with remember(); a slots file from an earlier boot is ignored by
//     the caller, which is newBoot() here. A full reload of gammapad, in
//     which every controller leaves and comes straight back, restores them
//     the same way from the plan as it was (comeBack()).
//   - Change replaces OA-77's Mirror/Unmirror/Merge/Unmerge with Join and
//     Part of a player (a slot is a per-player device any number of
//     members can feed) and Wait for a controller with no number. A move
//     is Part of the old player then Join of the new one (or Wait); a
//     departure is Part (player 0 for a waiting controller).
//
// The Merge Controllers setting is kMergeKey, on unless set to 0 (OA-77 F3).
// Until that key is stored (non-empty), readers fall back to the older
// persist.gammaos.gamepad.merge (design section 14), so a stored Off from an
// older build carries over; gammapad copies old to new at start (phase 6,
// not in this header). A non-empty new key wins even when unrecognised
// (then the default applies), because it has been stored.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace android {
namespace padmerge {

// Merge Controllers ("1" on, "0" off; unset: on). Name proposed (OA-77 F3),
// after the External Controllers sub-section it lives in.
inline constexpr const char* kMergeKey = "persist.gammaos.gamepad.merge_external";
inline constexpr const char* kMergeOldKey = "persist.gammaos.gamepad.merge";
inline constexpr bool kMergeDefault = true;
// Players 1..16 (owner56-1 req 6; was 8). A 17th controller waits (Q8).
inline constexpr int kMaxPlayers = 16;
// Remembered controller keys kept per boot, oldest forgotten first (T-M19).
inline constexpr std::size_t kMaxRemembered = 64;
// Member::bus values, in boot-arrival order (§5.8: USB before Bluetooth).
inline constexpr int kBusUsb = 0;
inline constexpr int kBusBluetooth = 1;
inline constexpr int kBusOther = 2;

// A stored switch: 1/0, true/false, on/off, yes/no, y/n; anything else
// (unset) is def.
inline bool boolValue(std::string_view v, bool def) {
    if (v == "0" || v == "n" || v == "no" || v == "false" || v == "off") return false;
    if (v == "1" || v == "y" || v == "yes" || v == "true" || v == "on") return true;
    return def;
}

// The stored Merge value, the one reader of the two keys: the new key, else
// (while it is unset) the older one; "" when neither is stored. get: a store
// read (the key's value, "" when unset).
template <class Get>
std::string mergeStored(Get&& get) {
    std::string v(get(std::string(kMergeKey)));
    if (v.empty()) v = std::string(get(std::string(kMergeOldKey)));
    return v;
}

// Whether the pads merge now.
template <class Get>
bool mergeOn(Get&& get) {
    return boolValue(mergeStored(get), kMergeDefault);
}

// What a settings row for Merge Controllers shows and toggles from: "1" or "0"
// by the same rule as mergeOn (so a stored Off of the old key reads Off before
// gammapad has copied it, and "true"/"false" of an older writer read as 1/0),
// def ("1" unless the row says otherwise) when neither key is stored.
template <class Get>
std::string mergeSetting(Get&& get, const std::string& def) {
    const std::string v = mergeStored(get);
    if (v.empty()) return def;
    return boolValue(v, boolValue(def, kMergeDefault)) ? "1" : "0";
}


// One connected controller (all of its nodes are one member; the caller
// groups companions, §5.9). arrive() ignores player/manual and computes
// them; restore() trusts them (clamped to 0..kMaxPlayers, built-in to 1).
struct Member {
    int id = -1;              // caller's handle; never reused while the service runs
    std::string key;          // controller key (uniq, else vid:pid:name:usb-path)
    bool builtIn = false;     // the device profile's built-in pad / key-only companion
    int64_t arrivedMs = 0;    // monotonic arrival time (boot pads: see bus/phys/uniq)
    int player = 0;           // 1..16; 0 = waiting
    bool manual = false;      // number set by hand in External Controllers
    int bus = kBusOther;      // kBusUsb / kBusBluetooth / kBusOther (boot order)
    std::string phys;         // boot order (§5.8)
    std::string uniq;         // boot order (§5.8)
};

// A departed external's number, kept until restart (§5.4).
struct Remembered {
    int player = 0;     // its number when it left (1..16)
    bool manual = false;  // hand-set: taken back even if taken (Q6);
                          // automatic: only if free (Q7)
};

// Boot arrival order (§5.8): built-in first, then externals by
// (bus, phys, uniq), arrival time and id breaking any remaining tie, so
// shuffled readdir order plans identically (T-M15).
inline std::vector<Member> bootOrder(std::vector<Member> members) {
    std::stable_sort(members.begin(), members.end(), [](const Member& a, const Member& b) {
        if (a.builtIn != b.builtIn) return a.builtIn;
        if (a.bus != b.bus) return a.bus < b.bus;
        if (a.phys != b.phys) return a.phys < b.phys;
        if (a.uniq != b.uniq) return a.uniq < b.uniq;
        if (a.arrivedMs != b.arrivedMs) return a.arrivedMs < b.arrivedMs;
        return a.id < b.id;
    });
    return members;
}

// The players of the controllers, as they come, go, are reassigned and the
// Merge switch changes. Pure: no I/O, no clock.
class PlayerPlan {
 public:
    static constexpr int kBuiltIn = 1;  // the built-in controls' number, always

    // What the caller does, in the order given: Join feeds the member into
    // that player's slot, Part takes it out, Wait leaves it with no number
    // (grabbed, silent, listed as Waiting).
    struct Change {
        enum class Kind { Join, Part, Wait };
        Kind kind = Kind::Wait;
        int id = -1;
        int player = 0;  // Join/Part: the player; Wait: 0
        bool operator==(const Change& o) const {
            return kind == o.kind && id == o.id && player == o.player;
        }
    };

    PlayerPlan() = default;
    explicit PlayerPlan(bool merge) : merge_(merge) {}

    bool merge() const { return merge_; }
    bool has(int id) const { return find(id) != members_.end(); }
    // Connected members, earliest arrival first.
    const std::vector<Member>& members() const { return members_; }
    std::optional<Member> member(int id) const {
        auto it = find(id);
        if (it == members_.end()) return std::nullopt;
        return *it;
    }
    // The connected ids, earliest first.
    std::vector<int> order() const {
        std::vector<int> out;
        for (const Member& m : members_) out.push_back(m.id);
        return out;
    }
    // Every connected member's player (id to number, 0 = waiting), the
    // built-in member included.
    std::map<int, int> players() const {
        std::map<int, int> out;
        for (const Member& m : members_) out[m.id] = m.player;
        return out;
    }
    // A member's player: 1..16, 0 waiting or unknown (has() tells apart).
    // Always 1 for the built-in member while it exists (req 13).
    int playerOf(int id) const {
        auto it = find(id);
        return it == members_.end() ? 0 : it->player;
    }
    bool manualOf(int id) const {
        auto it = find(id);
        return it != members_.end() && it->manual;
    }
    bool isWaiting(int id) const {
        auto it = find(id);
        return it != members_.end() && !it->builtIn && it->player == 0;
    }
    // The waiting ids, earliest arrival first (the promotion order).
    std::vector<int> waiting() const {
        std::vector<int> out;
        for (const Member& m : members_)
            if (!m.builtIn && m.player == 0) out.push_back(m.id);
        return out;
    }
    // The members of a player, earliest first; several = shared (overlap).
    std::vector<int> membersOf(int player) const {
        std::vector<int> out;
        for (const Member& m : members_)
            if (m.player == player) out.push_back(m.id);
        return out;
    }
    bool hasBuiltIn() const {
        for (const Member& m : members_)
            if (m.builtIn) return true;
        return false;
    }
    std::optional<int> builtInId() const {
        for (const Member& m : members_)
            if (m.builtIn) return m.id;
        return std::nullopt;
    }
    // The merged pad: the automatic external in slot 1, if any.
    std::optional<int> merged() const {
        for (const Member& m : members_)
            if (!m.builtIn && !m.manual && m.player == kBuiltIn) return m.id;
        return std::nullopt;
    }
    // May an arriving external take this number? (§5.2, §5.10) Slot 1: with
    // a built-in member, Merge on and no external member there (the
    // built-in controls do not make it taken); with none, no member at
    // all, in both modes. 2..16: no member.
    bool isFree(int player) const { return isFreeExcluding(player, /*excludeId=*/-1, false); }
    // The lowest number an arriving external would take, or 0 if it waits.
    int lowestFree() const {
        for (int n = 1; n <= kMaxPlayers; ++n)
            if (isFree(n)) return n;
        return 0;
    }
    // Departed externals' remembered numbers, by controller key (§5.4);
    // gammapad publishes these as the slots file's `seen` lines (§7.8).
    const std::map<std::string, Remembered>& remembered() const { return remembered_; }

    // A controller connected (§5.2). The built-in member joins slot 1 at
    // once; an external takes its remembered number (Q6/Q7), else the
    // lowest free number, else waits. An id already known changes nothing.
    std::vector<Change> arrive(Member m) {
        std::vector<Change> out;
        if (has(m.id)) return out;
        if (m.builtIn) {
            m.player = kBuiltIn;
            m.manual = false;
            members_.push_back(std::move(m));
            out.push_back({Change::Kind::Join, members_.back().id, kBuiltIn});
            if (!merge_) {
                // Defensive return under Merge Off (M1): an automatic external
                // that took slot 1 while no built-in member was present may
                // not keep sharing it; only a hand-set Player 1 external may.
                // Displace it exactly as Merge On -> Off does, and remember
                // it as the merged pad so Merge On can bring it back.
                auto it = std::find_if(members_.begin(), members_.end(), [](const Member& x) {
                    return !x.builtIn && !x.manual && x.player == kBuiltIn;
                });
                if (it != members_.end()) {
                    lastMerged_ = it->id;
                    int target = 0;
                    for (int n = kBuiltIn + 1; n <= kMaxPlayers; ++n) {
                        if (isFree(n)) { target = n; break; }
                    }
                    move(it, target, out);
                }
            }
            promoteWaiting(out);
            return out;
        }
        // A waiting controller has first claim on any free number (in
        // normal running there is none while one waits; restore() can
        // leave that state behind).
        promoteWaiting(out);
        m.player = 0;
        m.manual = false;
        int target = 0;
        if (std::optional<Remembered> rem = takeRemembered(m.key)) {
            if (rem->manual) {
                target = rem->player;  // taken back even if taken (Q6)
                m.manual = true;
            } else if (isFree(rem->player)) {
                target = rem->player;  // its old number, if free (Q7)
            }
        }
        if (target == 0) target = lowestFree();
        m.player = target;
        const int id = m.id;
        members_.push_back(std::move(m));
        out.push_back(target > 0 ? Change{Change::Kind::Join, id, target}
                                 : Change{Change::Kind::Wait, id, 0});
        return out;
    }

    // The controllers present at boot, planned in boot order (§5.8).
    std::vector<Change> arriveBoot(std::vector<Member> members) {
        std::vector<Change> out;
        for (Member& m : bootOrder(std::move(members))) {
            std::vector<Change> cs = arrive(std::move(m));
            out.insert(out.end(), cs.begin(), cs.end());
        }
        return out;
    }

    // A controller present across a gammapad restart, restored exactly as
    // published (§5.8): its player (0 = waiting) and manual mark stand,
    // the built-in member is forced to slot 1 whatever the file said.
    // Consumes no remembered entry and promotes nobody.
    std::vector<Change> restore(Member m) {
        std::vector<Change> out;
        if (has(m.id)) return out;
        if (m.builtIn) {
            m.player = kBuiltIn;
            m.manual = false;
        } else if (m.player < 0 || m.player > kMaxPlayers) {
            m.player = 0;
        }
        const int id = m.id;
        const int player = m.player;
        members_.push_back(std::move(m));
        out.push_back(player > 0 ? Change{Change::Kind::Join, id, player}
                                 : Change{Change::Kind::Wait, id, 0});
        return out;
    }

    // Controllers that all left and came straight back, planned together
    // (gammapad's full reload, §5.8). BEFORE is the plan as it was: each
    // external whose key it had gets its number and manual mark back
    // exactly, shared numbers and waiting included, whatever id it has now
    // and whatever order they come in; the entry leave() just remembered
    // for it is dropped. The rest arrive as at boot. One that does not come
    // back keeps its remembered number. As after restore(), the caller
    // calls promoteWaiting() once.
    std::vector<Change> comeBack(const PlayerPlan& before, std::vector<Member> members) {
        std::vector<Change> out;
        // In the old arrival order: the earliest waiting controller stays
        // the earliest, and Merge On finds the same one.
        for (const Member& was : before.members_) {
            if (was.builtIn || was.key.empty()) continue;
            auto it = std::find_if(members.begin(), members.end(), [&was](const Member& m) {
                return !m.builtIn && m.key == was.key;
            });
            if (it == members.end()) continue;
            Member m = std::move(*it);
            members.erase(it);
            m.player = was.player;
            m.manual = was.manual;
            takeRemembered(m.key);
            if (before.lastMerged_ && *before.lastMerged_ == was.id) lastMerged_ = m.id;
            const std::vector<Change> cs = restore(std::move(m));
            out.insert(out.end(), cs.begin(), cs.end());
        }
        const std::vector<Change> cs = arriveBoot(std::move(members));
        out.insert(out.end(), cs.begin(), cs.end());
        return out;
    }

    // A controller went away (§5.3): its number is free at once, nobody
    // else moves, the earliest waiting controller takes the lowest free
    // number, and an external's number is remembered for its return
    // (§5.4). The built-in member and a waiting controller remember
    // nothing. An unknown id changes nothing.
    std::vector<Change> leave(int id) {
        std::vector<Change> out;
        auto it = find(id);
        if (it == members_.end()) return out;
        const Member gone = *it;
        members_.erase(it);
        if (lastMerged_ && *lastMerged_ == id) lastMerged_.reset();
        if (!gone.builtIn && gone.player > 0) remember(gone.key, gone.player, gone.manual);
        out.push_back({Change::Kind::Part, id, gone.player});
        promoteWaiting(out);
        return out;
    }

    // The player gives external `id` the number `player` (§5.5): 1..16 in
    // both Merge modes, overlap allowed, marked manual; 0 = Automatic
    // (manual mark dropped, lowest free number now). The built-in member,
    // an unknown id and a number outside 0..16 change nothing.
    std::vector<Change> assign(int id, int player) {
        std::vector<Change> out;
        auto it = find(id);
        if (it == members_.end() || it->builtIn || player < 0 || player > kMaxPlayers)
            return out;
        if (player > 0) {
            it->manual = true;
            if (it->player == player) return out;
            move(it, player, out);
        } else {
            it->manual = false;
            int target = 0;
            for (int n = 1; n <= kMaxPlayers; ++n) {
                if (isFreeExcluding(n, id, true)) {
                    target = n;
                    break;
                }
            }
            if (target == it->player) return out;
            move(it, target, out);
        }
        promoteWaiting(out);
        return out;
    }

    // Merge Controllers turned on or off (§5.6). Externals only; with no
    // built-in member present nobody moves into or out of slot 1 (§5.10).
    std::vector<Change> setMerge(bool on) {
        std::vector<Change> out;
        if (on == merge_) return out;
        merge_ = on;
        if (!hasBuiltIn()) return out;
        if (!on) {
            auto it = std::find_if(members_.begin(), members_.end(), [](const Member& m) {
                return !m.builtIn && !m.manual && m.player == kBuiltIn;
            });
            if (it == members_.end()) return out;
            lastMerged_ = it->id;
            int target = 0;
            for (int n = kBuiltIn + 1; n <= kMaxPlayers; ++n) {
                if (isFree(n)) {
                    target = n;
                    break;
                }
            }
            move(it, target, out);  // waits if 2..16 are all taken
            return out;
        }
        if (merged()) return out;  // an automatic external is already in slot 1
        auto it = members_.end();
        if (lastMerged_) {
            auto cand = find(*lastMerged_);
            if (cand != members_.end() && !cand->builtIn && !cand->manual &&
                cand->player != kBuiltIn)
                it = cand;
        }
        if (it == members_.end()) {
            it = std::find_if(members_.begin(), members_.end(), [](const Member& m) {
                return !m.builtIn && !m.manual && m.player != kBuiltIn;
            });
        }
        lastMerged_.reset();
        if (it == members_.end()) return out;
        move(it, kBuiltIn, out);
        promoteWaiting(out);  // its old number is free
        return out;
    }

    // Waiting controllers take free numbers, earliest arrival first
    // (§5.7). Every operation that frees a number does this itself; the
    // caller calls it once after a bulk restore(), when a waiting
    // controller may face a number its fellow restorees did not take.
    std::vector<Change> promoteWaiting() {
        std::vector<Change> out;
        promoteWaiting(out);
        return out;
    }

    // Seed a remembered number (§5.4): leave() does this for a departing
    // external; gammapad does it from the slots file's `seen` lines after
    // a restart. Empty keys and numbers outside 1..16 are ignored. Past
    // kMaxRemembered keys the oldest is forgotten first.
    void remember(const std::string& key, int player, bool manual) {
        if (key.empty() || player < 1 || player > kMaxPlayers) return;
        auto it = remembered_.find(key);
        if (it != remembered_.end()) {
            rememberedOrder_.erase(
                std::remove(rememberedOrder_.begin(), rememberedOrder_.end(), key),
                rememberedOrder_.end());
        }
        remembered_[key] = Remembered{player, manual};
        rememberedOrder_.push_back(key);
        while (remembered_.size() > kMaxRemembered) {
            remembered_.erase(rememberedOrder_.front());
            rememberedOrder_.erase(rememberedOrder_.begin());
        }
    }

    // The handheld restarted (§5.8): every remembered number is forgotten,
    // hand-set ones included, so every controller starts fresh. Members
    // and the Merge setting are the caller's to rebuild; this forgets
    // only what a boot carries.
    void newBoot() {
        remembered_.clear();
        rememberedOrder_.clear();
        lastMerged_.reset();
    }

 private:
    using Members = std::vector<Member>;
    Members::iterator find(int id) {
        return std::find_if(members_.begin(), members_.end(),
                            [id](const Member& m) { return m.id == id; });
    }
    Members::const_iterator find(int id) const {
        return std::find_if(members_.begin(), members_.end(),
                            [id](const Member& m) { return m.id == id; });
    }

    // isFree, optionally ignoring one member (Automatic counts its own
    // number as free only if nobody else shares it).
    bool isFreeExcluding(int player, int excludeId, bool exclude) const {
        if (player < 1 || player > kMaxPlayers) return false;
        if (player > kBuiltIn) {
            for (const Member& m : members_)
                if (m.player == player && !(exclude && m.id == excludeId)) return false;
            return true;
        }
        bool builtIn = false;
        bool external = false;
        bool any = false;
        for (const Member& m : members_) {
            if (exclude && m.id == excludeId) continue;
            if (m.builtIn) builtIn = true;
            if (m.player == kBuiltIn) {
                any = true;
                if (!m.builtIn) external = true;
            }
        }
        if (!builtIn) return !any;             // defensive (§5.10)
        return merge_ && !external;            // the merged place (§5.2)
    }

    // Consume a key's remembered entry, if any (§5.4: used once).
    std::optional<Remembered> takeRemembered(const std::string& key) {
        if (key.empty()) return std::nullopt;
        auto it = remembered_.find(key);
        if (it == remembered_.end()) return std::nullopt;
        Remembered rem = it->second;
        remembered_.erase(it);
        rememberedOrder_.erase(
            std::remove(rememberedOrder_.begin(), rememberedOrder_.end(), key),
            rememberedOrder_.end());
        return rem;
    }

    void move(Members::iterator it, int target, std::vector<Change>& out) {
        const int old = it->player;
        if (old == target) return;
        if (old > 0) out.push_back({Change::Kind::Part, it->id, old});
        it->player = target;
        out.push_back(target > 0 ? Change{Change::Kind::Join, it->id, target}
                                 : Change{Change::Kind::Wait, it->id, 0});
    }

    // Waiting controllers take free numbers, earliest arrival first,
    // until none waits or no number is free (§5.7).
    void promoteWaiting(std::vector<Change>& out) {
        for (;;) {
            auto it = std::find_if(members_.begin(), members_.end(), [](const Member& m) {
                return !m.builtIn && m.player == 0;
            });
            if (it == members_.end()) return;
            const int target = lowestFree();
            if (target == 0) return;
            it->manual = false;
            move(it, target, out);
        }
    }

    bool merge_ = kMergeDefault;
    Members members_;  // connected, earliest arrival first
    std::optional<int> lastMerged_;  // merged when Merge last went off, while connected
    std::map<std::string, Remembered> remembered_;
    std::vector<std::string> rememberedOrder_;  // oldest first, for the cap
};

using Change = PlayerPlan::Change;

// The exact reassignment preview, from the connected members in arrival
// order (PlayerPlan::members()): the numbers after assign(id, player),
// waiting-pad promotion included, or nothing if the assignment changes no
// number. There is deliberately no map-only form: a bare id-to-player map
// cannot see arrival order (which waiting pad is earliest), manual marks,
// or whether slot 1 holds the built-in member or is defensively empty, so
// such a preview would be wrong in exactly those cases (M2).
inline std::optional<std::map<int, int>> reassigned(const std::vector<Member>& members, int id,
                                                     int player, bool merge) {
    PlayerPlan plan(merge);
    for (const Member& m : members) plan.restore(m);
    const std::map<int, int> before = plan.players();
    plan.assign(id, player);
    std::map<int, int> after = plan.players();
    if (after == before) return std::nullopt;
    return after;
}

}  // namespace padmerge
}  // namespace android
