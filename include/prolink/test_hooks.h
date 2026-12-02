#pragma once

#include "prolink/prolink.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace prolink {

#ifdef PROLINK_TESTING
namespace test {

struct BeatClockSnapshot {
  uint32_t beat = 1;
  uint8_t beat_within_bar = 1;
  double tempo_bpm = 120.0;
  double beat_interval_ms = 500.0;
  double bar_interval_ms = 2000.0;
};

class BeatClockTester {
 public:
  explicit BeatClockTester(int beats_per_bar);
  ~BeatClockTester();

  BeatClockTester(const BeatClockTester&) = delete;
  BeatClockTester& operator=(const BeatClockTester&) = delete;

  void SetTempo(double bpm);
  void SetPlaying(bool playing);
  // The same, at a given time.
  void SetTempo(double bpm, std::chrono::steady_clock::time_point now);
  void SetPlaying(bool playing, std::chrono::steady_clock::time_point now);
  void AlignToBeatNumber(uint32_t beat, uint8_t beat_within_bar,
                         std::chrono::steady_clock::time_point when);
  void AlignToBeatWithinBar(uint8_t beat_within_bar,
                            std::chrono::steady_clock::time_point when);
  void AlignToBeat(std::chrono::steady_clock::time_point when);
  BeatClockSnapshot Snapshot(std::chrono::steady_clock::time_point now) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

std::vector<uint8_t> BuildSyncControlPacket(uint8_t device_number,
                                            const std::string& device_name,
                                            SyncCommand command);

std::vector<uint8_t> BuildMasterHandoffRequestPacket(uint8_t device_number,
                                                     const std::string& device_name);

std::vector<uint8_t> BuildMasterHandoffResponsePacket(uint8_t device_number,
                                                      const std::string& device_name,
                                                      bool accepted);

std::vector<uint8_t> BuildBeatPacket(uint8_t device_number,
                                     const std::string& device_name,
                                     uint32_t bpm,
                                     uint32_t pitch,
                                     uint8_t beat_within_bar,
                                     uint32_t next_beat_ms,
                                     uint32_t next_bar_ms);

std::vector<uint8_t> BuildStatusPacket(uint8_t device_number,
                                       const std::string& device_name,
                                       uint32_t bpm,
                                       uint32_t pitch,
                                       uint32_t beat_number,
                                       uint8_t beat_within_bar,
                                       bool is_master,
                                       bool is_synced,
                                       bool is_playing,
                                       uint8_t master_handoff_to);

std::vector<uint8_t> BuildKeepAlivePacket(uint8_t device_number,
                                          uint8_t device_type,
                                          const std::string& device_name,
                                          const std::array<uint8_t, 6>& mac_address,
                                          const std::string& ip_address);

bool ParseBeatPacket(const std::vector<uint8_t>& data, BeatInfo* out);
bool ParseStatusPacket(const std::vector<uint8_t>& data, StatusInfo* out);
bool ParseKeepAlivePacket(const std::vector<uint8_t>& data, DeviceInfo* out);

void InjectKeepAlive(Session& session,
                     uint8_t device_number,
                     uint8_t device_type,
                     const std::string& device_name,
                     const std::string& ip_address,
                     const std::array<uint8_t, 6>& mac_address);

void SetDeviceLastSeen(Session& session,
                       uint8_t device_number,
                       std::chrono::steady_clock::time_point when);

void PruneDevices(Session& session,
                  std::chrono::steady_clock::time_point now);

size_t GetDeviceRecordCount(Session& session);
// Hands `data` to the session as if it arrived from `from_ip`.
void InjectPacket(Session& session, const std::vector<uint8_t>& data, const std::string& from_ip);
// The same, as if it arrived on `port` (50000, 50001 or 50002).
void InjectPacketOnPort(Session& session, const std::vector<uint8_t>& data,
                        const std::string& from_ip, uint16_t port);
// Whether the session currently reports itself as tempo master.
bool IsLocalMaster(Session& session);
// The status packet the session would send now (it sends nothing).
std::vector<uint8_t> SessionStatusPacket(Session& session);

// The keep-alive packet the session would send now (it sends nothing).
std::vector<uint8_t> SessionKeepAlivePacket(Session& session);

// The session's local beat clock: the beat number now.
uint32_t LocalBeatNumber(Session& session);

}  // namespace test
#endif

}  // namespace prolink
