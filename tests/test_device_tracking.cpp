// Tests for device discovery tracking and expiry.
#include "prolink/test_hooks.h"

#include <gtest/gtest.h>

#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

TEST(DeviceTrackingTest, SeenAndUpdatedEvents) {
  prolink::Config config;
  prolink::Session session(config);

  std::vector<prolink::DeviceEvent> events;
  session.SetDeviceEventCallback([&](const prolink::DeviceEvent& event) {
    events.push_back(event);
  });

  const std::array<uint8_t, 6> mac = {0, 1, 2, 3, 4, 5};
  prolink::test::InjectKeepAlive(session, 1, 0x01, "CDJ-1", "192.168.0.2", mac);

  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].type, prolink::DeviceEventType::kSeen);
  EXPECT_EQ(events[0].device.device_number, 1);
  EXPECT_EQ(events[0].device.device_name, "CDJ-1");

  prolink::test::InjectKeepAlive(session, 1, 0x01, "CDJ-1B", "192.168.0.2", mac);

  ASSERT_EQ(events.size(), 2u);
  EXPECT_EQ(events[1].type, prolink::DeviceEventType::kUpdated);
  EXPECT_EQ(events[1].device.device_name, "CDJ-1B");
}

TEST(DeviceTrackingTest, ExpiredDevicesPruned) {
  prolink::Config config;
  config.device_timeout = std::chrono::milliseconds(100);
  prolink::Session session(config);

  std::vector<prolink::DeviceEvent> events;
  session.SetDeviceEventCallback([&](const prolink::DeviceEvent& event) {
    events.push_back(event);
  });

  const std::array<uint8_t, 6> mac = {9, 8, 7, 6, 5, 4};
  prolink::test::InjectKeepAlive(session, 2, 0x01, "CDJ-2", "192.168.0.3", mac);
  ASSERT_EQ(session.GetDevices().size(), 1u);

  const auto now = std::chrono::steady_clock::now();
  prolink::test::SetDeviceLastSeen(session, 2,
                                   now - config.device_timeout - std::chrono::milliseconds(1));
  prolink::test::PruneDevices(session, now);

  ASSERT_FALSE(events.empty());
  EXPECT_EQ(events.back().type, prolink::DeviceEventType::kExpired);
  EXPECT_TRUE(session.GetDevices().empty());

  prolink::test::SetDeviceLastSeen(session, 2,
                                   now - (config.device_timeout * 11));
  prolink::test::PruneDevices(session, now);
  EXPECT_EQ(prolink::test::GetDeviceRecordCount(session), 0u);
}

// A CDJ-3000 can send a second keep-alive as an NXS-GW gateway (device 25). It is a presence
// signal, not a device.
TEST(DeviceTrackingTest, AnNxsGwKeepAliveIsNotADevice) {
  prolink::Config config;
  prolink::Session session(config);

  std::vector<prolink::DeviceEvent> events;
  session.SetDeviceEventCallback([&](const prolink::DeviceEvent& event) {
    events.push_back(event);
  });

  const std::array<uint8_t, 6> mac = {0, 1, 2, 3, 4, 5};
  prolink::test::InjectKeepAlive(session, 0x19, 0x01, "NXS-GW", "192.168.0.2", mac);

  EXPECT_TRUE(events.empty());
  EXPECT_EQ(prolink::test::GetDeviceRecordCount(session), 0u);
}

namespace {

// kExpired comes from the prune thread, kSeen from the receive thread. A keep-alive that came while
// the prune thread was about to report a device as expired made kSeen come first, then the stale
// kExpired: the listener then showed a listed device as gone. Events now come in order.
TEST(DeviceTrackingTest, DeviceEventsComeInOrder) {
  prolink::Config config;
  config.send_beats = config.send_status = config.send_announces = false;
  prolink::Session session{config};
  prolink::test::InjectKeepAlive(session, 2, 1, "CDJ-A", "", {1, 1, 1, 1, 1, 1});
  prolink::test::InjectKeepAlive(session, 3, 1, "CDJ-B", "", {2, 2, 2, 2, 2, 2});
  std::mutex m;
  std::vector<std::pair<int, prolink::DeviceEventType>> events;
  int revived = 0;
  std::thread receiver;
  session.SetDeviceEventCallback([&](const prolink::DeviceEvent& e) {
    {
      std::lock_guard<std::mutex> lock(m);
      events.push_back({e.device.device_number, e.type});
      if (e.type != prolink::DeviceEventType::kExpired || revived != 0) return;
      revived = e.device.device_number == 2 ? 3 : 2;  // the one not reported yet
    }
    // Its keep-alive comes in now, on another thread.
    receiver = std::thread([&session, number = revived] {
      prolink::test::InjectKeepAlive(session, static_cast<uint8_t>(number), 1, "CDJ", "",
                                     {9, 9, 9, 9, 9, 9});
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  });
  prolink::test::PruneDevices(session, std::chrono::steady_clock::now() + std::chrono::seconds(20));
  if (receiver.joinable()) receiver.join();
  ASSERT_NE(revived, 0);
  std::lock_guard<std::mutex> lock(m);
  std::string sequence;
  prolink::DeviceEventType last{};
  for (const auto& [number, type] : events) {
    sequence += std::to_string(number) +
                (type == prolink::DeviceEventType::kExpired ? ":expired " : ":seen ");
    if (number == revived) last = type;
  }
  bool listed = false;
  for (const auto& device : session.GetDevices()) listed |= device.device_number == revived;
  EXPECT_TRUE(listed);
  EXPECT_NE(last, prolink::DeviceEventType::kExpired) << sequence;
}

}  // namespace
