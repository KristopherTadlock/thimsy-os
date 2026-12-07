// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include <string>

#include "core/AudioRoute.h"
#include "gtest/gtest.h"

using namespace thimsy::session;

namespace {

// The ARCs' cards (board/rk3566/common/README.md): HDMI card 0, the RK817 codec card 1.
AudioCards arc() {
    AudioCards c;
    c.builtin = "1";
    c.hdmi = "0";
    return c;
}

AudioFacts docked(const std::string& value) {
    AudioFacts f;
    f.value = value;
    f.hdmiConnected = true;
    f.docked = true;
    f.hdmiCardFound = true;
    f.hdmiCardId = "hdmisound";
    return f;
}

bool toHdmi(const AudioRoute& r) { return r.out == AudioOut::Hdmi; }

}  // namespace

TEST(AudioRoute, MonitorIsTheDefaultAndAnyOtherValue) {
    // Android's GammaosMonitorAudio: unset, empty, unknown and "monitor" all play on the monitor.
    for (const char* v : {"monitor", "", "tv", "Monitor", "speaker"}) {
        AudioRoute r = chooseAudioRoute(arc(), docked(v));
        EXPECT_TRUE(toHdmi(r)) << v;
        EXPECT_EQ(r.card, std::string("0")) << v;
    }
}

TEST(AudioRoute, SpeakersKeepsTheBuiltInCard) {
    AudioRoute r = chooseAudioRoute(arc(), docked("speakers"));
    EXPECT_FALSE(toHdmi(r));
    EXPECT_EQ(r.card, std::string("1"));
    EXPECT_NE(r.why.find("Built-in Speakers"), std::string::npos);
    // Trimmed as Android's value.trim() (GammaosMonitorAudioCheck pins the first two).
    for (const char* v : {" speakers", "speakers\n", "\tspeakers\r\n"}) {
        AudioRoute t = chooseAudioRoute(arc(), docked(v));
        EXPECT_FALSE(toHdmi(t)) << v;
        EXPECT_EQ(t.card, std::string("1")) << v;
    }
}

TEST(AudioRoute, AMonitorWithNoPictureGetsNoSound) {
    // HDMI connected, but Linux does not show Nano there (Docked, D-2, not written): the built-in card.
    AudioFacts f = docked("monitor");
    f.docked = false;
    AudioRoute r = chooseAudioRoute(arc(), f);
    EXPECT_FALSE(toHdmi(r));
    EXPECT_EQ(r.card, std::string("1"));
    EXPECT_NE(r.why.find("no picture"), std::string::npos);
}

TEST(AudioRoute, TrimLikeJava) {
    EXPECT_EQ(trimLikeJava(" \t speakers \r\n"), "speakers");
    EXPECT_EQ(trimLikeJava("\x01speakers\x1f"), "speakers");
    EXPECT_EQ(trimLikeJava("spea kers"), "spea kers");
    EXPECT_EQ(trimLikeJava("  "), "");
    EXPECT_EQ(trimLikeJava(""), "");
}

TEST(AudioRoute, NoMonitorMeansTheBuiltInCard) {
    AudioFacts f = docked("monitor");
    f.hdmiConnected = false;
    AudioRoute r = chooseAudioRoute(arc(), f);
    EXPECT_FALSE(toHdmi(r));
    EXPECT_EQ(r.card, std::string("1"));
    EXPECT_NE(r.why.find("connected"), std::string::npos);
}

TEST(AudioRoute, ADeviceWithoutAnHdmiCardAlwaysUsesItsOwn) {
    AudioCards c = arc();
    c.hdmi.clear();
    EXPECT_EQ(chooseAudioRoute(c, docked("monitor")).card, std::string("1"));
    // A device.json naming the built-in card as the HDMI one is no HDMI card.
    c.hdmi = "1";
    AudioRoute r = chooseAudioRoute(c, docked("monitor"));
    EXPECT_FALSE(toHdmi(r));
    EXPECT_EQ(r.card, std::string("1"));
    // No card_index at all: card 0, as the session and D20sound default.
    AudioCards none;
    EXPECT_EQ(chooseAudioRoute(none, docked("monitor")).card, std::string("0"));
    none.builtin.clear();
    EXPECT_EQ(chooseAudioRoute(none, docked("speakers")).card, std::string("0"));
}

TEST(AudioRoute, AnHdmiCardThatIsNotThereFallsBack) {
    AudioFacts f = docked("monitor");
    f.hdmiCardFound = false;
    AudioRoute r = chooseAudioRoute(arc(), f);
    EXPECT_FALSE(toHdmi(r));
    EXPECT_EQ(r.card, std::string("1"));
    EXPECT_NE(r.why.find("not there"), std::string::npos);
}

TEST(AudioRoute, ANamedHdmiCardMustMatchItsId) {
    AudioCards c = arc();
    c.hdmiName = "hdmi_sound";
    EXPECT_TRUE(toHdmi(chooseAudioRoute(c, docked("monitor"))));
    AudioFacts f = docked("monitor");
    f.hdmiCardId = "rk817ext";   // the order differs on this kernel
    AudioRoute r = chooseAudioRoute(c, f);
    EXPECT_FALSE(toHdmi(r));
    EXPECT_EQ(r.card, std::string("1"));
    EXPECT_NE(r.why.find("rk817ext"), std::string::npos);
    f.hdmiCardId.clear();   // id unreadable
    EXPECT_FALSE(toHdmi(chooseAudioRoute(c, f)));
    // Without a name, the index alone decides.
    c.hdmiName.clear();
    EXPECT_TRUE(toHdmi(chooseAudioRoute(c, f)));
}

TEST(AudioRoute, HdmiConnectorNames) {
    EXPECT_TRUE(isHdmiConnector("card0-HDMI-A-1"));
    EXPECT_TRUE(isHdmiConnector("card1-HDMI-A-2"));
    EXPECT_FALSE(isHdmiConnector("card0"));
    EXPECT_FALSE(isHdmiConnector("card0-DSI-1"));
    EXPECT_FALSE(isHdmiConnector("card0-eDP-1"));
    EXPECT_FALSE(isHdmiConnector("card0-DP-1"));
    EXPECT_FALSE(isHdmiConnector("renderD128"));
    EXPECT_FALSE(isHdmiConnector("version"));
    EXPECT_FALSE(isHdmiConnector("card0-"));
    EXPECT_FALSE(isHdmiConnector(""));
}

TEST(AudioRoute, ConnectorStatus) {
    EXPECT_TRUE(connectorConnected("connected"));
    EXPECT_TRUE(connectorConnected("connected\n"));
    EXPECT_FALSE(connectorConnected("disconnected"));
    EXPECT_FALSE(connectorConnected("unknown"));
    EXPECT_FALSE(connectorConnected(""));
}

TEST(AudioRoute, AlsaCardIds) {
    EXPECT_EQ(alsaCardId("rk817_ext"), std::string("rk817ext"));
    EXPECT_EQ(alsaCardId("hdmi-sound"), std::string("hdmisound"));
    EXPECT_EQ(alsaCardId("HDMI"), std::string("HDMI"));
    EXPECT_EQ(alsaCardId("a_very-long_card_name_indeed"), std::string("averylongcardna"));
    EXPECT_EQ(alsaCardId(""), std::string());
}
