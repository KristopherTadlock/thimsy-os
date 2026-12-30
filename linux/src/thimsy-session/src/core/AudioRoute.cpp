// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/AudioRoute.h"

#include "core/DualScreen.h"  // kKeyDisplayMainNow, kMainMonitor
#include "io/Sysfs.h"
#include "thimsy/config.h"

namespace thimsy {
namespace session {
namespace {

bool isAlnum(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

AudioRoute builtin(const AudioCards& cards, const std::string& why) {
    AudioRoute r;
    r.out = AudioOut::Builtin;
    r.card = cards.builtin.empty() ? "0" : cards.builtin;
    r.why = why;
    return r;
}

}  // namespace

std::string_view trimLikeJava(std::string_view v) {
    while (!v.empty() && static_cast<unsigned char>(v.front()) <= ' ') v.remove_prefix(1);
    while (!v.empty() && static_cast<unsigned char>(v.back()) <= ' ') v.remove_suffix(1);
    return v;
}

namespace {

// External Display > Audio Output's rule (W38-audio): the built-in card or the HDMI card.
AudioRoute wiredRoute(const AudioCards& cards, const AudioFacts& facts);

// Why a connected Bluetooth sink is not used, or "" when it is.
std::string btRefusal(const AudioCards& cards, const AudioFacts& facts) {
    if (cards.bt.empty()) return "this device has no Bluetooth sound card";
    if (!facts.btForwarder) return "thimsy-btaudio is not running";
    if (!facts.btCardFound) return std::string("card ") + cards.bt + " is not " + kBtCardId;
    return "";
}

}  // namespace

AudioRoute chooseAudioRoute(const AudioCards& cards, const AudioFacts& facts) {
    if (!facts.btSink) return wiredRoute(cards, facts);
    const std::string refusal = btRefusal(cards, facts);
    if (refusal.empty()) {
        AudioRoute r;
        r.out = AudioOut::Bluetooth;
        r.card = cards.bt;
        r.why = "a Bluetooth sink is connected";
        return r;
    }
    AudioRoute r = wiredRoute(cards, facts);
    r.why = "Bluetooth sink not used (" + refusal + "); " + r.why;
    return r;
}

namespace {

AudioRoute wiredRoute(const AudioCards& cards, const AudioFacts& facts) {
    if (trimLikeJava(facts.value) == "speakers") return builtin(cards, "Audio Output is Built-in Speakers");
    if (!facts.hdmiConnected) return builtin(cards, "no HDMI connector is connected");
    if (!facts.docked && !facts.dualMonitor) {
        return builtin(cards, "the HDMI monitor shows no picture from Nano (Docked, D-2)");
    }
    if (cards.hdmi.empty()) return builtin(cards, "device.json names no HDMI sound card");
    if (cards.hdmi == cards.builtin) return builtin(cards, "device.json's HDMI sound card is the built-in one");
    if (!facts.hdmiCardFound) return builtin(cards, "HDMI sound card " + cards.hdmi + " is not there");
    if (!cards.hdmiName.empty() && facts.hdmiCardId != alsaCardId(cards.hdmiName)) {
        return builtin(cards, "card " + cards.hdmi + " is '" + facts.hdmiCardId + "', not device.json's HDMI card " +
                                  cards.hdmiName);
    }
    AudioRoute r;
    r.out = AudioOut::Hdmi;
    r.card = cards.hdmi;
    r.why = facts.docked ? "Audio Output is Monitor and Nano is docked on HDMI"
                         : "Audio Output is Monitor and HDMI is Dual Screen's main screen";
    return r;
}

// A pid file's pid: digits only, not 0.
bool pidFrom(const std::string& text, std::string* pid) {
    size_t e = text.size();
    while (e > 0 && static_cast<unsigned char>(text[e - 1]) <= ' ') --e;
    if (e == 0 || e > 10) return false;
    for (size_t i = 0; i < e; ++i) {
        if (text[i] < '0' || text[i] > '9') return false;
    }
    if (text.compare(0, e, std::string(e, '0')) == 0) return false;
    *pid = text.substr(0, e);
    return true;
}

}  // namespace

bool isHdmiConnector(std::string_view name) {
    // card<N>-<type>-<n>: the connector type follows the first '-'.
    size_t dash = name.find('-');
    if (dash == std::string_view::npos || name.compare(0, 4, "card") != 0) return false;
    return name.compare(dash + 1, 5, "HDMI-") == 0;
}

bool connectorConnected(std::string_view status) {
    while (!status.empty() && (status.back() == '\n' || status.back() == '\r' || status.back() == ' ' ||
                               status.back() == '\t')) {
        status.remove_suffix(1);
    }
    return status == "connected";
}

AudioCards audioCardsFromDevice(const json::Value& device) {
    AudioCards c;
    const json::Value& a = device["audio"];
    if (a["card_index"].isInt()) c.builtin = std::to_string(a["card_index"].asInt());
    if (a["hdmi_card_index"].isInt() && a["hdmi_card_index"].asInt() >= 0) {
        c.hdmi = std::to_string(a["hdmi_card_index"].asInt());
    }
    c.hdmiName = a["hdmi_card"].asString("");
    // AUDIO-BT: the loopback card D35bluetooth loads, on a device with Bluetooth only. A card that
    // is already the built-in or the HDMI one would mix the outputs: no Bluetooth card then.
    if (device["bluetooth"].asBool(false)) {
        int64_t bt = kDefaultBtCard;
        if (a["bt_card_index"].isInt()) bt = a["bt_card_index"].asInt();
        if (bt >= 0 && bt <= kMaxRouteCard) c.bt = std::to_string(bt);
        if (c.bt == c.builtin || c.bt == c.hdmi) c.bt.clear();
    }
    return c;
}

AudioFacts readAudioFacts(const ConfigStore& store, const Sysfs& fs, const AudioCards& cards) {
    AudioFacts f;
    f.value = store.get(kKeyDisplayAudio);
    f.docked = store.get(kKeyDisplayDocked) == "1";
    f.dualMonitor = store.get(kKeyDisplayMainNow) == kMainMonitor;
    for (const std::string& n : fs.list("/sys/class/drm")) {
        std::string status;
        if (isHdmiConnector(n) && fs.readLine("/sys/class/drm/" + n + "/status", &status) &&
            connectorConnected(status)) {
            f.hdmiConnected = true;
            break;
        }
    }
    if (!cards.hdmi.empty()) {
        const std::string dir = "/proc/asound/card" + cards.hdmi;
        f.hdmiCardFound = fs.exists(dir);
        if (f.hdmiCardFound) fs.readLine(dir + "/id", &f.hdmiCardId);
    }
    // AUDIO-BT: read only while the key says a sink is connected (a few small files, at a change).
    f.btSink = store.get(kKeyBtAudio) == "1";
    if (f.btSink && !cards.bt.empty()) {
        std::string text, pid, comm, id;
        f.btForwarder = fs.readLine(kBtAudioPidFile, &text) && pidFrom(text, &pid) &&
                        fs.readLine("/proc/" + pid + "/comm", &comm) && comm == kBtAudioComm;
        f.btCardFound = fs.readLine("/proc/asound/card" + cards.bt + "/id", &id) && id == kBtCardId;
    }
    return f;
}

RouteMode routeModeFrom(std::string_view value) {
    return trimLikeJava(value) == "launch" ? RouteMode::Launch : RouteMode::Live;
}

const char* routeModeName(RouteMode mode) { return mode == RouteMode::Launch ? "launch" : "live"; }

RouteMode effectiveRouteMode(RouteMode wanted, bool pluginPresent) {
    return pluginPresent ? wanted : RouteMode::Launch;
}

const char* routePluginFor(std::string_view abi) { return abi == "armhf" ? kRoutePlugin32 : kRoutePlugin64; }

bool routableCard(std::string_view card) {
    return card.size() == 1 && card[0] >= '0' && card[0] <= static_cast<char>('0' + kMaxRouteCard);
}

std::string alsaCardId(std::string_view name) {
    std::string id;
    for (char c : name) {
        if (id.size() >= 15) break;
        if (isAlnum(c)) id += c;
    }
    return id;
}

// ---- A volume per output --------------------------------------------------------------------

const char* volumeOutputName(VolumeOutput out) {
    switch (out) {
        case VolumeOutput::Speaker: return "speaker";
        case VolumeOutput::Headphones: return "headphones";
        case VolumeOutput::Hdmi: return "hdmi";
        case VolumeOutput::Bluetooth: return "a2dp";
    }
    return "speaker";
}

VolumeOutput volumeOutputFor(std::string_view card, const AudioCards& cards, std::string_view headphones) {
    card = trimLikeJava(card);
    if (!card.empty() && !cards.bt.empty() && card == cards.bt) return VolumeOutput::Bluetooth;
    if (!card.empty() && !cards.hdmi.empty() && cards.hdmi != cards.builtin && card == cards.hdmi) {
        return VolumeOutput::Hdmi;
    }
    return trimLikeJava(headphones) == "1" ? VolumeOutput::Headphones : VolumeOutput::Speaker;
}

bool androidBool(std::string_view value, bool def) {
    if (value == "1" || value == "y" || value == "yes" || value == "on" || value == "true") return true;
    if (value == "0" || value == "n" || value == "no" || value == "off" || value == "false") return false;
    return def;
}

std::string volumeKeyFor(VolumeOutput out, bool multiVolume) {
    if (!multiVolume) return kKeySharedVolume;
    switch (out) {
        case VolumeOutput::Speaker: return kKeyVolumeSpeaker;
        case VolumeOutput::Headphones: return kKeyVolumeHeadphones;
        case VolumeOutput::Hdmi: return kKeyVolumeHdmi;
        case VolumeOutput::Bluetooth: return kKeyVolumeA2dp;
    }
    return kKeySharedVolume;
}

bool volumeLevelStays(std::string_view keyWas, std::string_view keyNow, bool otherMixer) {
    return !otherMixer && (keyWas == kKeySharedVolume) != (keyNow == kKeySharedVolume);
}

bool volumeDueAfterRestore(std::string_view restore, bool deferredOver) {
    return restore == kRestoreLowest || (deferredOver && !restore.empty());
}

namespace {

// 0 to 100 from at most three digits, else -1.
int levelOf(std::string_view v) {
    v = trimLikeJava(v);
    if (v.empty() || v.size() > 3) return -1;
    int n = 0;
    for (char c : v) {
        if (c < '0' || c > '9') return -1;
        n = n * 10 + (c - '0');
    }
    return n <= 100 ? n : -1;
}

}  // namespace

int volumeLevelFrom(std::string_view own, std::string_view shared, int fallback) {
    int v = levelOf(own);
    if (v < 0) v = levelOf(shared);
    if (v < 0) v = fallback < 0 ? 0 : fallback > 100 ? 100 : fallback;
    return v;
}

VolumeMixer volumeMixerFor(VolumeOutput out, const AudioCards& cards, const std::string& builtinControl) {
    VolumeMixer m;
    if (out == VolumeOutput::Bluetooth) {
        m.device = {"-D", kBtMixerDevice};
        m.control = kBtMixerControl;
        return m;
    }
    // The speaker, the headphones and HDMI: the built-in card (W38-audio-3).
    m.device = {"-c", cards.builtin.empty() ? std::string("0") : cards.builtin};
    m.control = builtinControl.empty() ? std::string("Master") : builtinControl;
    return m;
}

std::vector<std::string> amixerArgv(const std::string& amixer, const VolumeMixer& mixer, int level) {
    std::vector<std::string> argv = {amixer, "-q"};
    argv.insert(argv.end(), mixer.device.begin(), mixer.device.end());
    // A card's register steps are not loudness: without -M, 60 on the RK817 is about -38 dB, near
    // silence (CU-FIRST-BOOT-18). bluez-alsa's control has its own loudness curve, so it stays raw.
    const bool card = !mixer.device.empty() && mixer.device.front() == "-c";
    if (card) argv.push_back("-M");
    argv.push_back("sset");
    argv.push_back(mixer.control);
    if (card) argv.push_back("playback");   // "Master" may be a capture control too
    argv.push_back(std::to_string(level < 0 ? 0 : level > 100 ? 100 : level) + "%");
    return argv;
}

}  // namespace session
}  // namespace thimsy
