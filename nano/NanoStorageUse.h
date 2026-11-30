// Which storage device Nano uses for settings and playlists (per_device_config_plan.md §4.1 and
// §4.4; OA-56, OA-60 Q33, OA-64 A2 and A54). Pure: the caller (the attach prompt, phase 3's
// NanoEmuSets) says what is attached and what is remembered, and acts on the decision. Written,
// not compiled yet (OA-36); nothing calls it until phase 3.
//
// A2: Nano remembers the storage device last used, by its volume id, in
// persist.gammaos.nano.storage_last (name proposed; device only). At start, and when it is put
// back, it is used at once, with no prompt. Another device asks "Use the files on this storage
// device?"; "Yes" switches to it and remembers it; "No" changes nothing and is not remembered.
// A54: clones of one card share its volume id, so they are that card. Of clones attached at once,
// the one used is the one attached first, or at start the one in the lower slot; the others are
// ignored. On Linux thimsy-session already leaves the others unmounted ("duplicate").
// Not here: whether Thimsy is set up for external storage (the caller passes it), the Linux boot
// card (always in use and never listed, OA-58), and what "use" does (§4.2, §5.1).
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace nanostorage {

// One storage device attached.
struct Attached {
    std::string id;              // its volume id: FAT/exFAT "XXXX-XXXX", or an ext4 UUID
    int slot = 0;                // its slot, lower first (Linux: /sys/class/block name order)
    uint64_t seq = 0;            // when it was attached, earlier lower; 0 for every one there at start
    bool holdsSettings = false;  // it has an emulator set, ES-DE/ or Thimsy/theme.json (§4.4)
};

// The remembered value is a volume id: letters, digits and '-', at most 64. Anything else (empty,
// a damaged value) is nothing remembered.
inline bool isVolumeId(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    for (char c : s) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-';
        if (!ok) return false;
    }
    return true;
}

// The property's value as read, spaces and line ends around it dropped.
inline std::string parseRemembered(const std::string& value) {
    const char* ws = " \t\r\n";
    const size_t a = value.find_first_not_of(ws);
    if (a == std::string::npos) return std::string();
    const size_t b = value.find_last_not_of(ws);
    const std::string id = value.substr(a, b - a + 1);
    return isVolumeId(id) ? id : std::string();
}

// Clones (A54): one device per volume id, the one used: attached first (lowest seq); among those
// there at start (the same seq), the lower slot. In slot order.
inline std::vector<Attached> oneOfEach(const std::vector<Attached>& all) {
    std::vector<Attached> out;
    for (const Attached& a : all) {
        if (!isVolumeId(a.id)) continue;
        auto it = std::find_if(out.begin(), out.end(), [&](const Attached& o) { return o.id == a.id; });
        if (it == out.end()) {
            out.push_back(a);
        } else if (a.seq < it->seq || (a.seq == it->seq && a.slot < it->slot)) {
            *it = a;
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const Attached& x, const Attached& y) { return x.slot < y.slot; });
    return out;
}

enum class Act {
    None,  // nothing to use and nothing to ask
    Use,   // use `id` at once, with no prompt: the remembered device, or a clone of it
    Ask,   // ask "Use the files on this storage device?" about `id`
    List,  // list `ids` (slot order) and let the user pick one, or none (OA-60 Q33)
};

struct Decision {
    Act act = Act::None;
    std::string id;                // Use, Ask
    std::vector<std::string> ids;  // List
};

// At start, or when the device in use has left (OA-60 Q33, §4.4): the remembered device is used at
// once when it is attached (or a clone of it), and then the others are not asked about (decided by
// the coordinator, for owner audit: a "No" is not remembered, so asking would come at every start).
// Without it, one device attached is asked about and several are listed. setUp: Thimsy is set up
// for external storage (§4.1); when it is not, nothing is used or asked (OA-60 Q32).
inline Decision atStart(bool setUp, const std::string& remembered, const std::vector<Attached>& attached) {
    Decision d;
    if (!setUp) return d;
    const std::vector<Attached> devs = oneOfEach(attached);
    for (const Attached& a : devs) {
        if (!remembered.empty() && a.id == remembered) {
            d.act = Act::Use;
            d.id = a.id;
            return d;
        }
    }
    if (devs.size() == 1) {
        d.act = Act::Ask;
        d.id = devs.front().id;
    } else if (devs.size() > 1) {
        d.act = Act::List;
        for (const Attached& a : devs) d.ids.push_back(a.id);
    }
    return d;
}

// The device in use left (removed, after the drive-out grace) while others are still attached:
// as at start, with what is still attached (§4.4).
inline Decision onInUseLeft(bool setUp, const std::string& remembered, const std::vector<Attached>& still) {
    return atStart(setUp, remembered, still);
}

// A device attached while Nano runs. inUse: the id of the device in use, or empty.
//   - a clone of the device in use: ignored (A54);
//   - the remembered device put back: used at once (A2);
//   - another, while one is in use: asked about only when it holds settings (§4.4);
//   - another, with none in use: asked about.
// A switch is never deferred (OA-64 A4): the caller asks, and acts on "Yes", during a game too.
inline Decision onAttach(bool setUp, const std::string& remembered, const std::string& inUse, const Attached& dev) {
    Decision d;
    if (!setUp || !isVolumeId(dev.id)) return d;
    if (!inUse.empty() && dev.id == inUse) return d;
    if (!remembered.empty() && dev.id == remembered) {
        d.act = Act::Use;
        d.id = dev.id;
        return d;
    }
    if (!inUse.empty() && !dev.holdsSettings) return d;
    d.act = Act::Ask;
    d.id = dev.id;
    return d;
}

// What is remembered after the user's answer about `id` (a prompt, or a pick from the list): "Yes"
// remembers it; "No", or "None" in the list, keeps what was remembered (not remembered itself).
inline std::string rememberAfter(const std::string& remembered, const std::string& id, bool yes) {
    return yes && isVolumeId(id) ? id : remembered;
}

}  // namespace nanostorage
