// A monitor connected (NanoMonitor.h): the connector names and status text, and a scratch
// /sys/class/drm, as NanoDisplayTargetSf.h's monitorConnected reads them. Plain C++: also built and
// run on the host.

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <fstream>
#include <string>

#include "NanoMonitor.h"
#include "nano_test_fs.h"

using namespace android;

namespace {

void writeText(const std::string& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << text;
}

}  // namespace

TEST(Monitor, Connectors) {
    EXPECT_TRUE(nanomonitor::isMonitorConnector("card0-HDMI-A-1"));
    EXPECT_TRUE(nanomonitor::isMonitorConnector("card1-DP-1"));
    EXPECT_FALSE(nanomonitor::isMonitorConnector("card0-DSI-1"));
    EXPECT_FALSE(nanomonitor::isMonitorConnector("card0-eDP-1"));
    EXPECT_FALSE(nanomonitor::isMonitorConnector("card0"));
    EXPECT_FALSE(nanomonitor::isMonitorConnector("renderD128"));
    EXPECT_TRUE(nanomonitor::connectorConnected("connected\n"));
    EXPECT_TRUE(nanomonitor::connectorConnected("connected"));
    EXPECT_FALSE(nanomonitor::connectorConnected("disconnected\n"));
    EXPECT_FALSE(nanomonitor::connectorConnected("unknown\n"));
    EXPECT_FALSE(nanomonitor::connectorConnected(""));
}

TEST(Monitor, ReadsTheDrmDirectory) {
    nanotest::TempDir t("monitor");
    ASSERT_FALSE(t.path().empty());
    const std::string drm = t / "drm";
    EXPECT_FALSE(nanomonitor::monitorConnectedIn(drm));   // no directory
    ASSERT_EQ(mkdir(drm.c_str(), 0755), 0);
    for (const char* c : {"card0", "card0-DSI-1", "card0-HDMI-A-1"}) ASSERT_EQ(mkdir((drm + "/" + c).c_str(), 0755), 0);
    writeText(drm + "/card0-DSI-1/status", "connected\n");
    writeText(drm + "/card0-HDMI-A-1/status", "disconnected\n");
    EXPECT_FALSE(nanomonitor::monitorConnectedIn(drm));   // the panel is no monitor
    writeText(drm + "/card0-HDMI-A-1/status", "connected\n");
    EXPECT_TRUE(nanomonitor::monitorConnectedIn(drm));
}
