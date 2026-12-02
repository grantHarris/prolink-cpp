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
