// The tempo master: which device the session takes as master, and how it follows one. No session
// here is started, so nothing is sent.
#include "prolink/test_hooks.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <iterator>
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


// A mixer status (type 0x29 on port 50002), as the published protocol analysis gives it: flags at
// 0x27 (0xf0 master, 0xd0 not), BPM * 100 at 0x2e, handoff target at 0x36. The packet is 0x38 bytes.
std::vector<uint8_t> MixerStatus(uint8_t device, bool is_master, uint8_t handoff_to = 0xff) {
  std::vector<uint8_t> p(0x38, 0);
  const uint8_t magic[] = {0x51, 0x73, 0x70, 0x74, 0x31, 0x57, 0x6d, 0x4a, 0x4f, 0x4c};
  std::copy(std::begin(magic), std::end(magic), p.begin());
  p[0x0a] = 0x29;
  const std::string name = "DJM-900NXS2";
  std::copy(name.begin(), name.end(), p.begin() + 0x0b);
  p[0x21] = device;
  p[0x27] = is_master ? 0xf0 : 0xd0;
  p[0x2e] = 12800 >> 8;  // 128.00 BPM
  p[0x2f] = 12800 & 0xff;
  p[0x36] = handoff_to;
  return p;
}

void InjectStatus(prolink::Session& session, const std::vector<uint8_t>& packet) {
  prolink::test::InjectPacketOnPort(session, packet, "", prolink::kStatusPort);
}

// Player 2 hands the role to the mixer. The mixer is then the tempo master: RequestMasterRole()
// must ask it, not take the role while the mixer has it.
TEST(MasterTest, TheMixerAsMasterIsAskedForTheRole) {
  prolink::Session session{Quiet()};
  InjectStatus(session, Status(2, true, 10, 2, /*handoff_to=*/0x21));
  InjectStatus(session, MixerStatus(0x21, true));
  InjectStatus(session, Status(2, false, 11, 3));
  const auto master = session.GetTempoMaster();
  session.RequestMasterRole();
  EXPECT_FALSE(prolink::test::IsLocalMaster(session)) << "took the role from the mixer";
  ASSERT_TRUE(master.has_value());
  EXPECT_EQ(master->device_number, 0x21);
}

// The mixer is master and names us at 0x36: the role is ours.
TEST(MasterTest, AHandoffFromTheMixerMakesUsMaster) {
  prolink::Session session{Quiet()};
  InjectStatus(session, MixerStatus(0x21, true));
  InjectStatus(session, MixerStatus(0x21, true, /*handoff_to=*/7));
  EXPECT_TRUE(prolink::test::IsLocalMaster(session));
}

// We are master and hand the role to the mixer. When the mixer says it is master, our role ends,
// so there is one master.
TEST(MasterTest, HandingTheRoleToTheMixerEndsOurs) {
  prolink::Config config = Quiet();
  config.send_status = true;  // a session that sends no status has no role to hand off
  prolink::Session session{config};  // not started: nothing is sent
  InjectStatus(session, Status(2, true, 10, 2, /*handoff_to=*/7));
  InjectStatus(session, Status(2, false, 11, 3));
  ASSERT_TRUE(prolink::test::IsLocalMaster(session));
  prolink::test::InjectPacketOnPort(
      session, prolink::test::BuildMasterHandoffRequestPacket(0x21, "DJM-900NXS2"), "",
      prolink::kBeatPort);
  InjectStatus(session, MixerStatus(0x21, true));
  EXPECT_FALSE(prolink::test::IsLocalMaster(session)) << "the mixer and the session were both master";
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

namespace {

// With the mixer as master, follow_master takes the beat phase from the mixer's beat packets (a
// mixer has no beat grid, so they give no bar position). At 60 BPM: the session's beat 1 starts at
// construction; the mixer's beat comes 400 ms later and starts our beat 1 again, so 700 ms after
// it we are still in beat 1. Without the mixer as master, we would be in beat 2.
TEST(FollowMasterTest, TheMixerAsMasterSetsTheBeatPhase) {
  prolink::Config config = Quiet();
  config.follow_master = true;
  config.playing = true;
  config.tempo_bpm = 60.0;
  prolink::Session session{config};
  InjectStatus(session, MixerStatus(0x21, true));
  std::this_thread::sleep_for(std::chrono::milliseconds(400));
  InjectPacket(session,
               prolink::test::BuildBeatPacket(0x21, "DJM-900NXS2", 6000, prolink::kNeutralPitch,
                                              0, 1000, 4000),
               "");
  std::this_thread::sleep_for(std::chrono::milliseconds(700));
  EXPECT_EQ(prolink::test::LocalBeatNumber(session), 1u);
}

}  // namespace
