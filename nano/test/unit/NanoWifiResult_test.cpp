// How a Wi-Fi connect attempt ended (NanoWifiResult.h): the reason Android gives for a saved
// network in `dumpsys wifi`, the verdict from what the watch saw, the words, and the Wireless
// Debugging switch's network check.

#include <gtest/gtest.h>

#include <string>

#include "NanoWifiResult.h"

using namespace nanowifi;

namespace {

// One network entry as `dumpsys wifi` prints it (WifiConfiguration#toString).
std::string entry(int id, const std::string& ssid, const std::string& reason, bool everConnected,
                  const std::string& counters = "") {
    std::string s = "ID: " + std::to_string(id) + " SSID: \"" + ssid + "\" PROVIDER-NAME: null BSSID: null\n"
                    " NetworkSelectionStatus " + (reason.empty() ? "NETWORK_SELECTION_ENABLED" : "NETWORK_SELECTION_PERMANENTLY_DISABLED") + "\n";
    if (!reason.empty()) {
        s += " mNetworkSelectionDisableReason " + reason + "\n";
        s += counters;
    }
    s += std::string(" hasEverConnected: ") + (everConnected ? "true" : "false") + "\n"
         " hasNeverDetectedCaptivePortal: true\n\n";
    return s;
}

}  // namespace

TEST(WifiResult, AWrongPasswordIsRead) {
    const std::string dump = entry(0, "Home", "NETWORK_SELECTION_DISABLED_BY_WRONG_PASSWORD", false,
                                   "NETWORK_SELECTION_DISABLED_BY_WRONG_PASSWORD counter:1\n");
    const NetBlock b = parseDump(dump, "Home");
    EXPECT_TRUE(b.found);
    EXPECT_EQ(b.reason, Fail::WrongPassword);
    EXPECT_FALSE(b.everConnected);
}

TEST(WifiResult, EveryReasonAndroidGivesMapsToOneCause) {
    struct Row { const char* token; Fail want; };
    const Row rows[] = {
        {"NETWORK_SELECTION_DISABLED_BY_WRONG_PASSWORD", Fail::WrongPassword},
        {"NETWORK_SELECTION_DISABLED_AUTHENTICATION_FAILURE", Fail::WrongPassword},
        {"NETWORK_SELECTION_DISABLED_AUTHENTICATION_NO_CREDENTIALS", Fail::WrongPassword},
        {"NETWORK_SELECTION_DISABLED_NETWORK_NOT_FOUND", Fail::NotFound},
        {"NETWORK_SELECTION_DISABLED_ASSOCIATION_REJECTION", Fail::AssocRejected},
        {"NETWORK_SELECTION_DISABLED_DHCP_FAILURE", Fail::Dhcp},
        {"NETWORK_SELECTION_DISABLED_CONSECUTIVE_FAILURES", Fail::Unknown},
        {"NETWORK_SELECTION_DISABLED_BY_WIFI_MANAGER", Fail::Unknown},
    };
    for (const Row& r : rows) {
        EXPECT_EQ(parseDump(entry(3, "Net", r.token, true), "Net").reason, r.want) << r.token;
    }
}

TEST(WifiResult, AnEnabledNetworkHasNoReason) {
    const NetBlock b = parseDump(entry(1, "Home", "", true), "Home");
    EXPECT_TRUE(b.found);
    EXPECT_EQ(b.reason, Fail::None);
    EXPECT_TRUE(b.everConnected);
}

TEST(WifiResult, ANetworkMissingFromTheDumpIsNotFound) {
    const std::string dump = entry(0, "Other", "NETWORK_SELECTION_DISABLED_BY_WRONG_PASSWORD", false);
    const NetBlock b = parseDump(dump, "Home");
    EXPECT_FALSE(b.found);
    EXPECT_EQ(b.reason, Fail::None);
    EXPECT_FALSE(parseDump(dump, "").found);
}

TEST(WifiResult, AnotherNetworksFailureIsNotThisOnes) {
    // Two saved networks: Cafe is refused its key, Home is fine. Reading Home must not see Cafe's
    // reason, whichever comes first, and the counter rows are history, not a reason.
    const std::string cafe = entry(0, "Cafe", "NETWORK_SELECTION_DISABLED_BY_WRONG_PASSWORD", false,
                                   "NETWORK_SELECTION_DISABLED_BY_WRONG_PASSWORD counter:1\n");
    const std::string home = entry(1, "Home", "", true);
    EXPECT_EQ(parseDump(cafe + home, "Home").reason, Fail::None);
    EXPECT_EQ(parseDump(home + cafe, "Home").reason, Fail::None);
    EXPECT_EQ(parseDump(cafe + home, "Cafe").reason, Fail::WrongPassword);
    EXPECT_TRUE(parseDump(cafe + home, "Home").everConnected);
    EXPECT_FALSE(parseDump(cafe + home, "Cafe").everConnected);
}

TEST(WifiResult, ACounterRowAloneIsNoReason) {
    // An old failure left only its counter (the reason now cleared): the network is enabled.
    const std::string dump = "ID: 0 SSID: \"Home\" PROVIDER-NAME: null\n"
                             " NetworkSelectionStatus NETWORK_SELECTION_ENABLED\n"
                             "NETWORK_SELECTION_DISABLED_BY_WRONG_PASSWORD counter:2\n"
                             " hasEverConnected: false\n\n";
    EXPECT_EQ(parseDump(dump, "Home").reason, Fail::None);
}

TEST(WifiResult, AScanResultOrStatusLineIsNoEntry) {
    // The name also appears in a status line and the scan results, with no "ID: <n>" before it.
    const std::string dump = "Wifi is connected to SSID: \"Home\" BSSID: aa:bb\n"
                             "  ScanResult SSID: \"Home\" capabilities [WPA2] mNetworkSelectionDisableReason X\n";
    EXPECT_FALSE(parseDump(dump, "Home").found);
}

TEST(WifiResult, TheSecondCopyOfANetworkIsRead) {
    // The first copy shows nothing, a later copy carries the reason and the history.
    const std::string dump = entry(0, "Home", "", false) +
                             entry(0, "Home", "NETWORK_SELECTION_DISABLED_BY_WRONG_PASSWORD", true);
    const NetBlock b = parseDump(dump, "Home");
    EXPECT_EQ(b.reason, Fail::WrongPassword);
    EXPECT_TRUE(b.everConnected);
}

TEST(WifiResult, ANameWithQuotesAndSpacesIsMatchedWhole) {
    const std::string dump = entry(0, "Home 2", "NETWORK_SELECTION_DISABLED_DHCP_FAILURE", false);
    EXPECT_EQ(parseDump(dump, "Home 2").reason, Fail::Dhcp);
    EXPECT_FALSE(parseDump(dump, "Home").found);   // "Home" is not "Home 2"
}

TEST(WifiResult, ConnectedWinsOverAStaleReason) {
    Observation o;
    o.connected = true;
    o.block.reason = Fail::WrongPassword;
    EXPECT_EQ(classify(o).state, Verdict::Connected);
}

TEST(WifiResult, AReasonEndsTheWaitAtOnce) {
    Observation o;
    o.block.found = true;
    o.block.reason = Fail::WrongPassword;
    o.elapsedMs = 800;
    const Verdict v = classify(o);
    EXPECT_EQ(v.state, Verdict::Failed);
    EXPECT_EQ(v.fail, Fail::WrongPassword);
}

TEST(WifiResult, NothingYetKeepsWaiting) {
    Observation o;
    o.block.found = true;
    o.elapsedMs = kBudgetNewMs - 1;
    EXPECT_EQ(classify(o).state, Verdict::Waiting);
}

TEST(WifiResult, ASilentSystemTimesOut) {
    Observation o;
    o.block.found = true;
    o.elapsedMs = kBudgetNewMs;
    o.visible = 1;
    const Verdict v = classify(o);
    EXPECT_EQ(v.state, Verdict::Failed);
    EXPECT_EQ(v.fail, Fail::Timeout);
}

TEST(WifiResult, ANetworkOutOfRangeIsNotFoundAtTheEnd) {
    Observation o;
    o.elapsedMs = kBudgetNewMs;
    o.visible = 0;
    EXPECT_EQ(classify(o).fail, Fail::NotFound);
    o.visible = -1;   // the scan results could not be read: only a timeout is known
    EXPECT_EQ(classify(o).fail, Fail::Timeout);
}

TEST(WifiResult, ARefusedConnectCommandIsCouldNotConnect) {
    Observation o;
    o.elapsedMs = kBudgetNewMs;
    o.visible = 1;
    o.connectCmdFailed = true;
    EXPECT_EQ(classify(o).fail, Fail::Unknown);
}

TEST(WifiResult, ANetworkThatConnectedBeforeGetsTheLongerWait) {
    // Android disables a known network only after three failed authentications.
    Observation o;
    o.block.found = true;
    o.block.everConnected = true;
    o.elapsedMs = kBudgetNewMs + 1000;
    EXPECT_EQ(classify(o).state, Verdict::Waiting);
    o.elapsedMs = kBudgetKnownMs;
    EXPECT_EQ(classify(o).fail, Fail::Timeout);
    EXPECT_LT(kBudgetNewMs, kBudgetKnownMs);
    EXPECT_GT(kPageHardLimitMs, kBudgetKnownMs);   // the page outlasts the longest watch
}

TEST(WifiResult, ThePageNeverWaitsForever) {
    EXPECT_FALSE(pageExpired(kPageHardLimitMs - 1));
    EXPECT_TRUE(pageExpired(kPageHardLimitMs));
    EXPECT_TRUE(pageExpired(10 * kPageHardLimitMs));
}

TEST(WifiResult, OnlyANewNetworkWithAWrongKeyIsForgotten) {
    EXPECT_TRUE(shouldForget(Fail::WrongPassword, false));
    EXPECT_FALSE(shouldForget(Fail::WrongPassword, true));    // only its key changed
    EXPECT_FALSE(shouldForget(Fail::NotFound, false));        // out of range now, may be fine later
    EXPECT_FALSE(shouldForget(Fail::Timeout, false));
    EXPECT_FALSE(shouldForget(Fail::AssocRejected, false));
    EXPECT_FALSE(shouldForget(Fail::None, false));
}

TEST(WifiResult, OnlyAKeyProblemAsksForThePasswordAgain) {
    EXPECT_TRUE(shouldReprompt(Fail::WrongPassword));
    EXPECT_TRUE(shouldReprompt(Fail::BadPassword));
    for (Fail f : {Fail::None, Fail::NotFound, Fail::AssocRejected, Fail::Dhcp, Fail::Timeout, Fail::Unknown})
        EXPECT_FALSE(shouldReprompt(f));
}

TEST(WifiResult, EveryFailureHasItsOwnWords) {
    EXPECT_STREQ(messageFor(Fail::WrongPassword, false), "Wrong password");
    EXPECT_STREQ(messageFor(Fail::WrongPassword, true), "Wrong password. The network was not saved.");
    EXPECT_STREQ(messageFor(Fail::NotFound, false), "Network not found");
    EXPECT_STREQ(messageFor(Fail::Timeout, false), "Connection timed out");
    EXPECT_STREQ(messageFor(Fail::Unknown, false), "Could not connect");
    EXPECT_STREQ(messageFor(Fail::Dhcp, false), "The network gave no address");
    EXPECT_STREQ(messageFor(Fail::AssocRejected, false), "The network refused the connection");
    EXPECT_STREQ(messageFor(Fail::BadPassword, false), "The password must be 8 to 63 characters");
    EXPECT_STREQ(nextStepFor(Fail::WrongPassword), "Press OK to enter the password again.");
    EXPECT_STREQ(nextStepFor(Fail::NotFound), "Press OK to try again.");
}

TEST(WifiResult, APasswordAndroidWouldRefuseIsCaughtBeforeTheTry) {
    EXPECT_TRUE(passwordRefused(kSecWpa2, ""));
    EXPECT_TRUE(passwordRefused(kSecWpa2, "short"));              // 5
    EXPECT_FALSE(passwordRefused(kSecWpa2, "12345678"));          // 8
    EXPECT_FALSE(passwordRefused(kSecWpa2, std::string(63, 'a')));
    EXPECT_TRUE(passwordRefused(kSecWpa2, std::string(64, 'z')));   // 64 must be hex
    EXPECT_FALSE(passwordRefused(kSecWpa2, std::string(64, 'f')));  // a raw key
    EXPECT_TRUE(passwordRefused(kSecWpa2, std::string(65, 'a')));
    EXPECT_TRUE(passwordRefused(kSecWpa3, ""));
    EXPECT_FALSE(passwordRefused(kSecWpa3, "abc"));                 // SAE takes any length up to 63
    EXPECT_TRUE(passwordRefused(kSecWpa3, std::string(64, 'a')));
    EXPECT_FALSE(passwordRefused(kSecOpen, ""));
    EXPECT_FALSE(passwordRefused(kSecOwe, ""));
    EXPECT_FALSE(passwordRefused(kSecWep, "12345"));
}

TEST(WifiResult, WpaSupplicantEventsMapToTheSameCauses) {
    EXPECT_EQ(failFromWpaEvent("<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"Home\" auth_failures=1 duration=10 reason=WRONG_KEY"),
              Fail::WrongPassword);
    EXPECT_EQ(failFromWpaEvent("CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"Home\" auth_failures=2 duration=20 reason=AUTH_FAILED"),
              Fail::WrongPassword);
    EXPECT_EQ(failFromWpaEvent("CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"Home\" auth_failures=1 duration=10 reason=NO_IP"),
              Fail::Dhcp);
    EXPECT_EQ(failFromWpaEvent("CTRL-EVENT-SSID-TEMP-DISABLED id=0 reason=CONN_FAILED"), Fail::Unknown);
    EXPECT_EQ(failFromWpaEvent("CTRL-EVENT-NETWORK-NOT-FOUND"), Fail::NotFound);
    EXPECT_EQ(failFromWpaEvent("CTRL-EVENT-ASSOC-REJECT bssid=aa:bb status_code=17"), Fail::AssocRejected);
    EXPECT_EQ(failFromWpaEvent("CTRL-EVENT-CONNECTED - Connection to aa:bb completed"), Fail::None);
    EXPECT_EQ(failFromWpaEvent(""), Fail::None);
}

// PR 160: an access point with an address filter, or a full one, was called a wrong password, and the
// new network was forgotten.
TEST(WifiResult, AnAuthRejectIsAWrongPasswordOnlyWhenItProvesTheKey) {
    auto reject = [](const std::string& rest) { return failFromWpaEvent("CTRL-EVENT-AUTH-REJECT aa:bb" + rest); };
    // Open System (open, WPA2 and OWE networks): no key was used.
    EXPECT_EQ(reject(" auth_type=0 auth_transaction=2 status_code=1"), Fail::AssocRejected);    // address filter
    EXPECT_EQ(reject(" auth_type=0 auth_transaction=2 status_code=17"), Fail::AssocRejected);   // full
    // WPA3: the first step carries no proof of the key, the second does.
    EXPECT_EQ(reject(" auth_type=3 auth_transaction=1 status_code=1"), Fail::AssocRejected);
    EXPECT_EQ(reject(" auth_type=3 auth_transaction=1 status_code=17"), Fail::AssocRejected);
    EXPECT_EQ(reject(" auth_type=3 auth_transaction=2 status_code=15"), Fail::WrongPassword);
    EXPECT_EQ(reject(" auth_type=3 auth_transaction=2 status_code=1"), Fail::WrongPassword);
    EXPECT_EQ(reject(" auth_type=3 auth_transaction=2 status_code=17"), Fail::AssocRejected);
    // WEP's shared key: only the failed challenge.
    EXPECT_EQ(reject(" auth_type=1 auth_transaction=4 status_code=15"), Fail::WrongPassword);
    EXPECT_EQ(reject(" auth_type=1 auth_transaction=2 status_code=1"), Fail::AssocRejected);
    // A line that leaves a number out proves nothing.
    EXPECT_EQ(reject(""), Fail::AssocRejected);
    EXPECT_EQ(reject(" status_code=15"), Fail::AssocRejected);
    EXPECT_EQ(reject(" auth_type=3 status_code=15"), Fail::AssocRejected);
    EXPECT_EQ(reject(" auth_type=3 auth_transaction=2"), Fail::AssocRejected);
}

TEST(WifiResult, WirelessDebuggingNeedsANetworkToTurnOn) {
    EXPECT_FALSE(adbWifiToggleAllowed(true, false));   // on, no Wi-Fi: refused with a notice
    EXPECT_TRUE(adbWifiToggleAllowed(true, true));     // on, joined: written
    EXPECT_TRUE(adbWifiToggleAllowed(false, false));   // off is always allowed
    EXPECT_TRUE(adbWifiToggleAllowed(false, true));
}

TEST(WifiResult, AStartNeverTurnsOnARadioThePlayerTurnedOff) {
    EXPECT_FALSE(nanowifi::mayStartRadio("0\n", "0\n"));   // turned off
    EXPECT_TRUE(nanowifi::mayStartRadio("0\n", "1\n"));
    EXPECT_TRUE(nanowifi::mayStartRadio("null\n", "1\n"));   // Airplane Mode never used
    EXPECT_TRUE(nanowifi::mayStartRadio("0\n", "3\n"));    // was off for Airplane Mode only, which is over
    EXPECT_FALSE(nanowifi::mayStartRadio("1\n", "1\n"));   // Airplane Mode
    EXPECT_FALSE(nanowifi::mayStartRadio("", "1\n"));      // could not be read: left alone
    EXPECT_FALSE(nanowifi::mayStartRadio("0\n", ""));
    EXPECT_FALSE(nanowifi::mayStartRadio("0\n", "null\n"));
}
