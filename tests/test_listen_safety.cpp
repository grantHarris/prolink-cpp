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

namespace {

// A packet type means different things on different ports: 0x0a on 50000 is a startup hello, not
// a CDJ status. These 37 bytes are a DJM-900NXS2 hello, captured on port 50000.
TEST(PortDispatch, AHelloOnTheAnnouncePortIsNotAStatus) {
  const std::vector<uint8_t> hello = {
      0x51, 0x73, 0x70, 0x74, 0x31, 0x57, 0x6d, 0x4a, 0x4f, 0x4c, 0x0a, 0x00, 0x44,
      0x4a, 0x4d, 0x2d, 0x39, 0x30, 0x30, 0x4e, 0x58, 0x53, 0x32, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x00, 0x25, 0x03};
  prolink::Session session{prolink::Config{}};
  int statuses = 0;
  session.SetStatusCallback([&](const prolink::StatusInfo&) { ++statuses; });
  prolink::test::InjectPacketOnPort(session, hello, "169.254.28.50", 50000);
  EXPECT_EQ(statuses, 0);
  EXPECT_EQ(session.GetMetrics().parse_errors, 0u);
}

// A CDJ status still parses on its own port.
TEST(PortDispatch, AStatusOnTheStatusPortIsParsed) {
  prolink::Session session{prolink::Config{}};
  int statuses = 0;
  session.SetStatusCallback([&](const prolink::StatusInfo&) { ++statuses; });
  prolink::test::InjectPacketOnPort(
      session,
      prolink::test::BuildStatusPacket(2, "CDJ-3000", 12000, prolink::kNeutralPitch, 1, 1, false,
                                       false, true, 0xff),
      "169.254.20.2", 50002);
  EXPECT_EQ(statuses, 1);
}

}  // namespace
