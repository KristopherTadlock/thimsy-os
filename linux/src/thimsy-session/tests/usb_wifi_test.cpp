// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The driver of a USB Wi-Fi stick (core/UsbWifi.h): found by modules.alias, and never a module that is
// no USB Wi-Fi driver, whatever a plugged-in device says it is.
#include <string>
#include <vector>

#include "core/UsbWifi.h"
#include "gtest/gtest.h"

namespace usbwifi = thimsy::session::usbwifi;

namespace {

// As depmod writes it, with drivers no stick may load.
constexpr const char* kAliases =
    "# Aliases extracted from modules themselves.\n"
    "alias usb:v0BDApC811d*dc*dsc*dp*icFFiscFFipFFin* rtw88_8821cu\n"
    "alias usb:v0BDAp8179d*dc*dsc*dp*icFFiscFFipFFin* rtl8xxxu\n"
    "alias usb:v148Fp7601d*dc*dsc*dp*ic*isc*ip*in* mt7601u\n"
    "alias usb:v0BDAp8176d*dc*dsc*dp*icFFiscFFipFFin* rtl8192cu\n"
    "alias usb:v0BDAp8176d*dc*dsc*dp*icFFiscFFipFFin* rtl8xxxu\n"
    "alias usb:v0BDAp8176d*dc*dsc*dp*ic*isc*ip*in* rtl8xxxu\n"
    "alias usb:v*p*d*dc*dsc*dp*icE0isc01ip01in* btusb\n"
    "alias usb:v1234p5678d*dc*dsc*dp*ic*isc*ip*in* some_old_driver\n"
    "alias sdio:c*v024CdC821* rtw88_8821cs\n"
    "alias usb:v0BDApB832d*dc*dsc*dp*icFFiscFFipFFin* rtw89_8852bu\n"
    "alias pci:v000010ECd0000B852sv*sd*bc*sc*i* rtw89_8852be\n"
    "alias usb:broken\n";

std::vector<std::string> driversFor(const std::string& modalias) {
    return usbwifi::driversFor(usbwifi::parseAliases(kAliases), modalias);
}

using Names = std::vector<std::string>;

}  // namespace

TEST(UsbWifi, AStickGetsItsDriver) {
    EXPECT_EQ(driversFor("usb:v0BDApC811d0200dc00dsc00dp00icFFiscFFipFFin02"), Names{"rtw88_8821cu"});
    EXPECT_EQ(driversFor("usb:v148Fp7601d0000dc00dsc00dp00icFFiscFFipFFin00"), Names{"mt7601u"});
    EXPECT_EQ(driversFor("usb:v0BDApB832d0000dc00dsc00dp00icFFiscFFipFFin00"), Names{"rtw89_8852bu"});
}

TEST(UsbWifi, EachDriverOfOneIdOnce) {
    EXPECT_EQ(driversFor("usb:v0BDAp8176d0200dc00dsc00dp00icFFiscFFipFFin00"), (Names{"rtl8192cu", "rtl8xxxu"}));
}

// The Bluetooth half of a combined stick, and a device that names an old driver's id.
TEST(UsbWifi, NoOtherDriverIsLoaded) {
    EXPECT_EQ(driversFor("usb:v0BDApC811d0200dcEFdsc02dp01icE0isc01ip01in00"), Names{});
    EXPECT_EQ(driversFor("usb:v1234p5678d0100dc00dsc00dp00icFFiscFFipFFin00"), Names{});
    for (const usbwifi::Alias& a : usbwifi::parseAliases(kAliases)) {
        EXPECT_NE(a.module, "btusb");
        EXPECT_NE(a.module, "some_old_driver");
        EXPECT_NE(a.module, "rtw88_8821cs");
    }
}

TEST(UsbWifi, WhatIsNoModaliasOfAUsbInterfaceMatchesNothing) {
    EXPECT_FALSE(usbwifi::isUsbModalias(""));
    EXPECT_FALSE(usbwifi::isUsbModalias("sdio:c07v024CdC821"));
    EXPECT_FALSE(usbwifi::isUsbModalias("usb:v0BDApC811 -r"));
    EXPECT_FALSE(usbwifi::isUsbModalias("usb:v0BDApC811d0200dc00dsc00dp00ic*"));
    EXPECT_FALSE(usbwifi::isUsbModalias("usb:v" + std::string(200, '0')));
    EXPECT_EQ(driversFor("usb:v148Fp7601d0000dc00dsc00dp00icFFiscFFipFFin00/../x"), Names{});
}
