// No remote packet may change the state of a session that does not act as a player, a session
// must not take its own packets for another device, and a command goes only to the device it is
// for.
#include "prolink/test_hooks.h"

#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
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

namespace {

// Without device_ip, the session still knows its own packets: they come from one of this host's
// addresses with its device number. Our broadcasts loop back to our own sockets.
TEST(ListenSafetyTest, OurOwnPacketsAreNotADeviceWithoutDeviceIp) {
  prolink::Config config;
  config.device_number = 7;
  config.master = true;
  prolink::Session session{config};
  prolink::test::InjectPacket(
      session,
      prolink::test::BuildStatusPacket(7, "prolink-cpp", 12000, prolink::kNeutralPitch, 1, 1,
                                       /*is_master=*/true, false, true, 0xff),
      "127.0.0.1");
  EXPECT_EQ(prolink::test::GetDeviceRecordCount(session), 0u);
  EXPECT_FALSE(session.GetTempoMaster().has_value()) << "the session is its own tempo master";
}

std::string WriteCapture(const std::string& name, const std::vector<uint8_t>& packet) {
  const std::string path = testing::TempDir() + name;
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  const uint64_t timestamp = 1;
  const uint32_t length = static_cast<uint32_t>(packet.size());
  out.write(reinterpret_cast<const char*>(&timestamp), sizeof(timestamp));
  out.write(reinterpret_cast<const char*>(&length), sizeof(length));
  out.write(reinterpret_cast<const char*>(packet.data()), packet.size());
  return path;
}

// A replay never transmits: a keep-alive in the capture gives a device an address, but a command
// to that device must not be sent. The address is 127.0.0.1, so nothing leaves this host.
TEST(ListenSafetyTest, AReplaySendsNoCommands) {
  const auto path = WriteCapture(
      "prolink_replay_command.bin",
      prolink::test::BuildKeepAlivePacket(2, 1, "CDJ-3000", {1, 2, 3, 4, 5, 6}, "127.0.0.1"));
  std::mutex log_mutex;  // the replay thread logs too
  std::vector<std::string> log;
  prolink::Config config;
  config.replay_file = path;
  config.log_callback = [&](const std::string& line) {
    std::lock_guard<std::mutex> lock(log_mutex);
    log.push_back(line);
  };
  prolink::Session session{config};
  ASSERT_TRUE(session.Start());
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  ASSERT_EQ(session.GetDevices().size(), 1u);
  session.SendSyncControl(2, static_cast<prolink::SyncCommand>(0x00));  // not a real command
  session.RequestMasterRole();
  session.Stop();
  const auto metrics = session.GetMetrics();
  EXPECT_EQ(metrics.packets_sent, 0u);
  EXPECT_EQ(metrics.send_errors, 0u);
  std::lock_guard<std::mutex> lock(log_mutex);
  bool said_why = false;
  for (const auto& line : log) said_why |= line.find("replay") != std::string::npos &&
                                           line.find("not sent") != std::string::npos;
  EXPECT_TRUE(said_why);
}

// Keep-alives go by unicast only to active devices, and each send is counted. All addresses are
// 127.0.0.1: the session hears its own keep-alives, which it counts as received.
TEST(ListenSafetyTest, KeepAlivesAreNotUnicastToExpiredDevices) {
  prolink::Config config;
  config.send_beats = config.send_status = false;
  config.send_announces = true;
  config.announce_interval_ms = 100;
  config.bind_address = "127.0.0.1";
  config.device_ip = "127.0.0.1";
  config.announce_address = "127.0.0.1";
  config.broadcast_address = "127.0.0.1";
  config.log_callback = [](const std::string&) {};
  prolink::Session session{config};
  if (!session.Start()) GTEST_SKIP() << session.GetLastError();
  prolink::test::InjectKeepAlive(session, 2, 1, "CDJ-3000", "127.0.0.1", {1, 2, 3, 4, 5, 6});
  // Device 2 goes away: it expires, but its record stays for 10 x device_timeout.
  prolink::test::PruneDevices(session, std::chrono::steady_clock::now() + std::chrono::seconds(20));
  ASSERT_TRUE(session.GetDevices().empty());
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  const auto before = session.GetMetrics();
  std::this_thread::sleep_for(std::chrono::seconds(1));
  const auto after = session.GetMetrics();
  session.Stop();
  const auto sent = after.packets_sent - before.packets_sent;
  const auto heard = after.packets_received - before.packets_received;
  EXPECT_LE(heard, sent + 1) << "sent " << sent << ", heard " << heard;
}

}  // namespace

namespace {

double CpuSeconds() {
  rusage usage{};
  ::getrusage(RUSAGE_SELF, &usage);
  return usage.ru_utime.tv_sec + usage.ru_utime.tv_usec / 1e6 + usage.ru_stime.tv_sec +
         usage.ru_stime.tv_usec / 1e6;
}

// A host process can have more than FD_SETSIZE (1024) open files, so the session's sockets get
// higher numbers. select() cannot wait on those: the receive loop got nothing and used a whole
// core. Everything here is on 127.0.0.1.
TEST(ReceiveLoopTest, ASessionWithHighFileDescriptorsStillReceives) {
  rlimit limit{};
  ::getrlimit(RLIMIT_NOFILE, &limit);
  if (limit.rlim_cur < 1200) {
    limit.rlim_cur = limit.rlim_max < 1200 ? limit.rlim_max : 1200;
    ::setrlimit(RLIMIT_NOFILE, &limit);
  }
  std::vector<int> fillers;
  while (true) {
    const int fd = ::dup(0);
    if (fd < 0) break;
    fillers.push_back(fd);
    if (fd >= 1100) break;
  }
  const auto close_fillers = [&] {
    for (int fd : fillers) ::close(fd);
  };
  if (fillers.empty() || fillers.back() < 1100) {
    close_fillers();
    GTEST_SKIP() << "cannot open 1100 files";
  }
  prolink::Config config;
  config.send_beats = config.send_status = config.send_announces = false;
  config.bind_address = "127.0.0.1";
  config.log_callback = [](const std::string&) {};
  prolink::Session session{config};
  if (!session.Start()) {
    close_fillers();
    GTEST_SKIP() << session.GetLastError();
  }
  const double cpu_before = CpuSeconds();
  const int tx = ::socket(AF_INET, SOCK_DGRAM, 0);
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(prolink::kAnnouncePort);
  to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  const auto keep_alive =
      prolink::test::BuildKeepAlivePacket(2, 1, "CDJ-3000", {1, 2, 3, 4, 5, 6}, "127.0.0.2");
  ::sendto(tx, keep_alive.data(), keep_alive.size(), 0, reinterpret_cast<sockaddr*>(&to),
           sizeof(to));
  ::close(tx);
  std::this_thread::sleep_for(std::chrono::seconds(1));
  const double cpu = CpuSeconds() - cpu_before;
  const auto devices = session.GetDevices();
  session.Stop();
  close_fillers();
  EXPECT_EQ(devices.size(), 1u) << "the keep-alive was not received";
  EXPECT_LT(cpu, 0.2) << "the receive loop spins";
}

}  // namespace
