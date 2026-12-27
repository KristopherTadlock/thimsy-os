// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The agent's key formats (core/Protocol.h): the values Nano's wizard reads and writes.
#include <string>

#include "core/Protocol.h"
#include "gtest/gtest.h"

using namespace thimsy::btagent;

TEST(Protocol, MacsAndPaths) {
    EXPECT_TRUE(validMac("AA:BB:CC:DD:EE:FF"));
    EXPECT_TRUE(validMac("aa:bb:cc:dd:ee:0f"));
    EXPECT_FALSE(validMac("AA:BB:CC:DD:EE"));
    EXPECT_FALSE(validMac("AA-BB-CC-DD-EE-FF"));
    EXPECT_FALSE(validMac("AA:BB:CC:DD:EE:FG"));
    EXPECT_EQ(macOfPath("/org/bluez/hci0/dev_AA_BB_CC_DD_EE_0F"), "AA:BB:CC:DD:EE:0F");
    EXPECT_EQ(macOfPath("/org/bluez/hci0/dev_aa_bb_cc_dd_ee_0f"), "AA:BB:CC:DD:EE:0F");
    EXPECT_EQ(macOfPath("/org/bluez/hci0"), "");
    EXPECT_EQ(macOfPath("/org/bluez/hci0/dev_AA_BB"), "");
}

TEST(Protocol, Passkeys) {
    EXPECT_EQ(passkeyText(1234), "001234");
    EXPECT_EQ(passkeyText(999999), "999999");
    uint32_t pk = 0;
    EXPECT_TRUE(parsePasskey("012345", &pk));
    EXPECT_EQ(pk, 12345u);
    EXPECT_FALSE(parsePasskey("1234567", &pk));
    EXPECT_FALSE(parsePasskey("12a4", &pk));
    EXPECT_FALSE(parsePasskey("", &pk));
    EXPECT_TRUE(validPin("0000"));
    EXPECT_TRUE(validPin("Ab1!Ab1!Ab1!Ab1!"));
    EXPECT_FALSE(validPin(""));
    EXPECT_FALSE(validPin("Ab1!Ab1!Ab1!Ab1!x"));   // 17
    EXPECT_FALSE(validPin("12 34"));
    EXPECT_FALSE(validPin("12\t34"));
}

TEST(Protocol, PairCommand) {
    PairCmd c;
    ASSERT_TRUE(parsePairCmd("7\taa:bb:cc:dd:ee:ff\task", &c));
    EXPECT_EQ(c.seq, 7u);
    EXPECT_EQ(c.mac, "AA:BB:CC:DD:EE:FF");
    EXPECT_EQ(c.mode, "ask");
    ASSERT_TRUE(parsePairCmd("8\tAA:BB:CC:DD:EE:FF\tpin\t1234", &c));
    EXPECT_EQ(c.pin, "1234");
    EXPECT_EQ(formatPairCmd(c), "8\tAA:BB:CC:DD:EE:FF\tpin\t1234");
    ASSERT_TRUE(parsePairCmd("9\tAA:BB:CC:DD:EE:FF\tauto", &c));
    EXPECT_EQ(formatPairCmd(c), "9\tAA:BB:CC:DD:EE:FF\tauto");
    EXPECT_FALSE(parsePairCmd("0\tAA:BB:CC:DD:EE:FF\tauto", &c));       // no sequence 0
    EXPECT_FALSE(parsePairCmd("x\tAA:BB:CC:DD:EE:FF\tauto", &c));
    EXPECT_FALSE(parsePairCmd("1\tAA:BB:CC:DD:EE\tauto", &c));
    EXPECT_FALSE(parsePairCmd("1\tAA:BB:CC:DD:EE:FF\tpin", &c));        // a PIN mode needs its PIN
    EXPECT_FALSE(parsePairCmd("1\tAA:BB:CC:DD:EE:FF\tpin\t12 34", &c));
    EXPECT_FALSE(parsePairCmd("1\tAA:BB:CC:DD:EE:FF\tauto\t1234", &c));
    EXPECT_FALSE(parsePairCmd("1\tAA:BB:CC:DD:EE:FF\treboot", &c));
}

TEST(Protocol, PairReply) {
    PairReply r;
    ASSERT_TRUE(parsePairReply("cancel", &r));
    EXPECT_TRUE(r.plainCancel);
    ASSERT_TRUE(parsePairReply("3 confirm", &r));
    EXPECT_FALSE(r.plainCancel);
    EXPECT_EQ(r.seq, 3u);
    EXPECT_EQ(r.verb, "confirm");
    ASSERT_TRUE(parsePairReply("4 pin 0000", &r));
    EXPECT_EQ(r.verb, "pin");
    EXPECT_EQ(r.pin, "0000");
    ASSERT_TRUE(parsePairReply("5 cancel", &r));
    EXPECT_EQ(r.verb, "cancel");
    EXPECT_FALSE(parsePairReply("confirm", &r));
    EXPECT_FALSE(parsePairReply("5 maybe", &r));
    EXPECT_FALSE(parsePairReply("", &r));
}

TEST(Protocol, RequestsForTheWizard) {
    // NanoMenuPS3Menu.cpp reads "<seq>\t<variant>\t<key>" and "<mac>\t<name>\t<variant>\t<passkey>".
    EXPECT_EQ(formatPairRequest(2, variant::kConfirm, "012345"), "2\t2\t012345");
    EXPECT_EQ(formatInbound("AA:BB:CC:DD:EE:FF", "Pad\tPro\n", variant::kConsent, ""),
              "AA:BB:CC:DD:EE:FF\tPad Pro \t3\t");
    // A long name is cut so the value fits 91 bytes, never inside a UTF-8 character.
    std::string name;
    for (int i = 0; i < 40; i++) name += "\xc3\xa9";   // é, two bytes each
    const std::string v = formatInbound("AA:BB:CC:DD:EE:FF", name, variant::kConfirm, "123456");
    EXPECT_LE(v.size(), 91u);
    const size_t t1 = v.find('\t'), t2 = v.find('\t', t1 + 1);
    const std::string cut = v.substr(t1 + 1, t2 - t1 - 1);
    EXPECT_EQ(cut.size() % 2, 0u);
    EXPECT_EQ(v.substr(t2), "\t2\t123456");
}

TEST(Protocol, InboundReply) {
    std::string mac;
    bool accept = false;
    ASSERT_TRUE(parseInboundReply("aa:bb:cc:dd:ee:ff accept", &mac, &accept));
    EXPECT_EQ(mac, "AA:BB:CC:DD:EE:FF");
    EXPECT_TRUE(accept);
    ASSERT_TRUE(parseInboundReply("AA:BB:CC:DD:EE:FF reject", &mac, &accept));
    EXPECT_FALSE(accept);
    EXPECT_FALSE(parseInboundReply("AA:BB:CC:DD:EE:FF", &mac, &accept));
    EXPECT_FALSE(parseInboundReply("AA:BB:CC:DD:EE:FF yes", &mac, &accept));
}

TEST(Protocol, Errors) {
    EXPECT_EQ(shortError("org.bluez.Error.AuthenticationFailed"), "AuthenticationFailed");
    EXPECT_EQ(shortError("NoDots"), "NoDots");
    EXPECT_EQ(shortError(""), "Failed");
    uint64_t seq = 0;
    std::string rest;
    EXPECT_TRUE(splitSeq("12 ok", &seq, &rest));
    EXPECT_EQ(seq, 12u);
    EXPECT_EQ(rest, "ok");
    EXPECT_FALSE(splitSeq("ok", &seq, &rest));
}

// The other ends write these names out themselves: Nano's wizard and its Linux Network, and
// thimsy-session's BtSleep. A name that differs here would end every registration without a word.
TEST(Protocol, TheKeysNanoAndTheSessionUse) {
    EXPECT_STREQ(keys::kPairRequest, "sys.gammaos.bt.pair_request");
    EXPECT_STREQ(keys::kPairReply, "sys.gammaos.bt.pair_reply");
    EXPECT_STREQ(keys::kInboundOpen, "sys.gammaos.bt.inbound_open");
    EXPECT_STREQ(keys::kInbound, "sys.gammaos.bt.inbound");
    EXPECT_STREQ(keys::kPasskey, "sys.gammaos.bt.passkey");
    EXPECT_STREQ(keys::kPkVariant, "sys.gammaos.bt.pk_variant");
    EXPECT_STREQ(keys::kReady, "sys.thimsy.btagent.ready");
    EXPECT_STREQ(keys::kPairCmd, "sys.thimsy.bt.pair_cmd");
    EXPECT_STREQ(keys::kPairResult, "sys.thimsy.bt.pair_result");
    EXPECT_STREQ(keys::kInboundReply, "sys.thimsy.bt.inbound_reply");
    EXPECT_STREQ(keys::kResume, "sys.thimsy.bt.resume");
    EXPECT_STREQ(keys::kPowerState, "sys.thimsy.power.state");
}
