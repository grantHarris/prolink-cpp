// No remote packet may change the state of a session that does not act as a player, a session
// must not take its own packets for another device, and a command goes only to the device it is
// for.
#include "prolink/test_hooks.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

TEST(ListenSafetyTest, ASessionThatSendsNoStatusIgnoresARemoteBecomeMasterCommand) {
  prolink::Config config;
  config.send_status = false;
  prolink::Session session{config};
  prolink::test::InjectPacket(
      session,
      prolink::test::BuildSyncControlPacket(3, "CDJ-3000", prolink::SyncCommand::kBecomeMaster),
      "169.254.20.3");
  EXPECT_FALSE(prolink::test::IsLocalMaster(session));
}

TEST(ListenSafetyTest, OurOwnPacketsAreNotADevice) {
  prolink::Config config;
  config.device_number = 7;
  config.device_ip = "169.254.20.7";
  prolink::Session session{config};
  prolink::test::InjectPacket(
      session,
      prolink::test::BuildStatusPacket(7, "prolink-cpp", 12000, prolink::kNeutralPitch, 1, 1,
                                       false, false, false, 0xff),
      "169.254.20.7");
  EXPECT_EQ(prolink::test::GetDeviceRecordCount(session), 0u);
  // The same device number from another host is a real device (rekordbox, another tool).
  prolink::test::InjectPacket(
      session,
      prolink::test::BuildStatusPacket(7, "other", 12000, prolink::kNeutralPitch, 1, 1, false,
                                       false, false, 0xff),
      "169.254.20.9");
  EXPECT_EQ(prolink::test::GetDeviceRecordCount(session), 1u);
}

TEST(ListenSafetyTest, ASyncCommandToAPlayerWithNoKnownAddressIsNotBroadcast) {
  std::vector<std::string> log;
  prolink::Config config;
  config.log_callback = [&](const std::string& line) { log.push_back(line); };
  prolink::Session session{config};
  session.SendSyncControl(3, prolink::SyncCommand::kEnableSync);
  const auto metrics = session.GetMetrics();
  EXPECT_EQ(metrics.packets_sent, 0u);
  EXPECT_EQ(metrics.send_errors, 0u);  // not attempted at all
  bool said_why = false;
  for (const auto& line : log) said_why |= line.find("no known address") != std::string::npos;
  EXPECT_TRUE(said_why);
}

}  // namespace

namespace {

// With share_ports off, a second session on this host must fail to start instead of silently
// taking a share of the players' unicast status packets. Linux lets two UDP sockets bind one port
// when both set SO_REUSEADDR, so that option must follow share_ports too.
TEST(ListenSafetyTest, ASecondSessionCannotShareThePorts) {
  prolink::Config config;
  config.send_beats = config.send_status = config.send_announces = false;  // send nothing
  config.log_callback = [](const std::string&) {};
  prolink::Session first{config};
  if (!first.Start()) {
    GTEST_SKIP() << "ports 50000-50002 are in use on this host: " << first.GetLastError();
  }
  prolink::Session second{config};
  EXPECT_FALSE(second.Start());
  second.Stop();
  first.Stop();
}

}  // namespace
