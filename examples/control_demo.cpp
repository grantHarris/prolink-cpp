// Example: discover devices. With --control <device-number> it also turns sync on and off on that
// player and requests the tempo master role. Those commands change a live player: use them only on
// an isolated test network, never at a gig.
#include "prolink/prolink.h"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

int main(int argc, char** argv) {
  int control_target = 0;
  if (argc == 3 && std::string(argv[1]) == "--control") {
    control_target = std::atoi(argv[2]);
  } else if (argc != 1) {
    std::cerr << "Usage: prolink_control_demo [--control <device-number>]\n";
    return 1;
  }

  prolink::Config config;
  config.send_beats = false;
  config.send_status = false;
  config.send_announces = false;

  prolink::Session session(config);
  session.SetDeviceEventCallback([](const prolink::DeviceEvent& event) {
    const auto& device = event.device;
    const char* type = "seen";
    switch (event.type) {
      case prolink::DeviceEventType::kSeen:
        type = "seen";
        break;
      case prolink::DeviceEventType::kUpdated:
        type = "updated";
        break;
      case prolink::DeviceEventType::kExpired:
        type = "expired";
        break;
    }
    std::cout << "device " << type << ": " << device.device_name << " ("
              << +device.device_number << ") ip=" << device.ip_address << "\n";
  });

  if (!session.Start()) {
    std::cerr << "Failed to start session: " << session.GetLastError() << std::endl;
    return 1;
  }

  std::cout << "Waiting for devices (5s)..." << std::endl;
  std::this_thread::sleep_for(std::chrono::seconds(5));

  const auto devices = session.GetDevices();
  std::cout << "Discovered devices: " << devices.size() << std::endl;
  for (const auto& device : devices) {
    std::cout << " - " << device.device_name << " (" << +device.device_number
              << ") ip=" << device.ip_address << std::endl;
  }

  if (control_target != 0) {
    const auto target = static_cast<uint8_t>(control_target);
    std::cout << "Sending sync ON to device " << +target << std::endl;
    session.SendSyncControl(target, prolink::SyncCommand::kEnableSync);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    std::cout << "Sending sync OFF to device " << +target << std::endl;
    session.SendSyncControl(target, prolink::SyncCommand::kDisableSync);
    std::cout << "Requesting master role" << std::endl;
    session.RequestMasterRole();
  }

  std::cout << "Press Enter to stop." << std::endl;
  std::string line;
  std::getline(std::cin, line);
  session.Stop();
  return 0;
}
