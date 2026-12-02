// The tempo master: which device the session takes as master, and how it follows one. No session
// here is started, so nothing is sent.
#include "prolink/test_hooks.h"

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <thread>
#include <vector>

namespace {

using prolink::test::BuildStatusPacket;
using prolink::test::InjectPacket;

prolink::Config Quiet() {
  prolink::Config config;
  config.send_beats = config.send_status = config.send_announces = false;
  config.log_callback = [](const std::string&) {};
  return config;
}

std::vector<uint8_t> Status(uint8_t device, bool is_master, uint32_t beat = 10, uint8_t bwb = 2,
                            uint8_t handoff_to = 0xff) {
  return BuildStatusPacket(device, "CDJ-3000", 12000, prolink::kNeutralPitch, beat, bwb, is_master,
                           /*is_synced=*/true, /*is_playing=*/true, handoff_to);
}

// The master is switched off. Its record expires, so it is no longer the master, and
// RequestMasterRole() takes the role instead of asking a device that is gone.
TEST(MasterTest, AMasterThatLeftIsNoLongerTheMaster) {
  prolink::Session session{Quiet()};
  InjectPacket(session, Status(2, true), "");
  ASSERT_TRUE(session.GetTempoMaster().has_value());
  prolink::test::PruneDevices(session, std::chrono::steady_clock::now() + std::chrono::hours(1));
  ASSERT_EQ(prolink::test::GetDeviceRecordCount(session), 0u);
  EXPECT_FALSE(session.GetTempoMaster().has_value());
  session.RequestMasterRole();
  EXPECT_TRUE(prolink::test::IsLocalMaster(session));
}

// Device 2 hands the role to us, then says it is not master. We give the role up; nobody is
// master, so RequestMasterRole() takes it instead of asking device 2.
TEST(MasterTest, AMasterThatSaysItIsNotMasterIsNoLongerTheMaster) {
  prolink::Session session{Quiet()};
  InjectPacket(session, Status(2, true, 10, 2, /*handoff_to=*/7), "");
  ASSERT_TRUE(prolink::test::IsLocalMaster(session));
  InjectPacket(session, Status(2, false, 11, 3), "");
  EXPECT_FALSE(session.GetTempoMaster().has_value());
  session.SetMaster(false);
  session.RequestMasterRole();
  EXPECT_TRUE(prolink::test::IsLocalMaster(session));
}

}  // namespace

namespace {

std::vector<uint8_t> MasterStatus(uint32_t beat, uint8_t bwb, uint16_t bpm = 12000,
                                  uint32_t pitch = prolink::kNeutralPitch) {
  return BuildStatusPacket(2, "CDJ-3000", bpm, pitch, beat, bwb, /*is_master=*/true,
                           /*is_synced=*/true, /*is_playing=*/true, 0xff);
}

std::vector<uint8_t> MasterBeat(uint8_t bwb) {
  return prolink::test::BuildBeatPacket(2, "CDJ-3000", 12000, prolink::kNeutralPitch, bwb, 500,
                                        2000);
}

uint32_t Be(const std::vector<uint8_t>& p, size_t offset, size_t width) {
  uint32_t value = 0;
  for (size_t i = 0; i < width; ++i) value = (value << 8) | p[offset + i];
  return value;
}

// A status packet says which beat is playing, not when it started. Only the master's beat packets
// set the phase: a status 300 ms into a beat must not make that beat start again.
TEST(FollowMasterTest, AStatusPacketDoesNotMoveTheBeatPhase) {
  prolink::Config config = Quiet();
  config.follow_master = true;
  config.playing = true;
  prolink::Session session{config};
  InjectPacket(session, MasterStatus(10, 2), "");  // device 2 is master, 120 BPM, in beat 10
  InjectPacket(session, MasterBeat(3), "");        // t0: beat 11 starts
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  InjectPacket(session, MasterStatus(11, 3), "");  // still in beat 11
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  EXPECT_EQ(prolink::test::LocalBeatNumber(session), 12u);  // t0 + 600 ms: beat 12
}

// The master plays a 120 BPM track at +10 %: it plays at 132 BPM, and so does the follower.
TEST(FollowMasterTest, TheFollowerTakesTheMastersEffectiveTempo) {
  prolink::Config config = Quiet();
  config.follow_master = true;
  config.playing = true;
  prolink::Session session{config};
  const uint32_t plus_ten_percent = prolink::kNeutralPitch + prolink::kNeutralPitch / 10;
  InjectPacket(session, MasterStatus(10, 2, 12000, plus_ten_percent), "");
  const auto p = prolink::test::SessionStatusPacket(session);
  ASSERT_GE(p.size(), 0x94u);
  const double effective = Be(p, 0x92, 2) / 100.0 * Be(p, 0x8c, 4) / prolink::kNeutralPitch;
  EXPECT_NEAR(effective, 132.0, 0.05);
}

}  // namespace
