// Packet layout tests for sync and master handoff packets.
#include "prolink/test_hooks.h"

#include <gtest/gtest.h>

#include <cmath>

namespace {

constexpr uint8_t kHeader[] = {
    0x51, 0x73, 0x70, 0x74, 0x31, 0x57, 0x6d, 0x4a, 0x4f, 0x4c,
};

void ExpectHeader(const std::vector<uint8_t>& packet) {
  ASSERT_GE(packet.size(), sizeof(kHeader));
  for (size_t i = 0; i < sizeof(kHeader); ++i) {
    EXPECT_EQ(packet[i], kHeader[i]);
  }
}

void ExpectDeviceName(const std::vector<uint8_t>& packet,
                      const std::string& name) {
  ASSERT_GE(packet.size(), 0x1f);
  for (size_t i = 0; i < name.size(); ++i) {
    EXPECT_EQ(packet[0x0b + i], static_cast<uint8_t>(name[i]));
  }
  for (size_t i = name.size(); i < 20; ++i) {
    EXPECT_EQ(packet[0x0b + i], 0x00);
  }
}

}  // namespace

TEST(PacketLayoutTest, SyncControlPacketOffsets) {
  const uint8_t device = 0x03;
  const std::string name = "test-device";
  const auto packet = prolink::test::BuildSyncControlPacket(
      device, name, prolink::SyncCommand::kEnableSync);

  EXPECT_EQ(packet.size(), 0x2c);
  ExpectHeader(packet);
  ExpectDeviceName(packet, name);
  EXPECT_EQ(packet[0x0a], 0x2a);
  EXPECT_EQ(packet[0x1f], 0x01);
  EXPECT_EQ(packet[0x20], 0x00);
  EXPECT_EQ(packet[0x21], device);
  EXPECT_EQ(packet[0x22], 0x00);
  EXPECT_EQ(packet[0x23], 0x08);
  EXPECT_EQ(packet[0x27], device);
  EXPECT_EQ(packet[0x2b], static_cast<uint8_t>(prolink::SyncCommand::kEnableSync));
}

TEST(PacketLayoutTest, MasterHandoffRequestOffsets) {
  const uint8_t device = 0x04;
  const std::string name = "handoff";
  const auto packet = prolink::test::BuildMasterHandoffRequestPacket(device, name);

  EXPECT_EQ(packet.size(), 0x28);
  ExpectHeader(packet);
  ExpectDeviceName(packet, name);
  EXPECT_EQ(packet[0x0a], 0x26);
  EXPECT_EQ(packet[0x1f], 0x01);
  EXPECT_EQ(packet[0x20], 0x00);
  EXPECT_EQ(packet[0x21], device);
  EXPECT_EQ(packet[0x22], 0x00);
  EXPECT_EQ(packet[0x23], 0x04);
  EXPECT_EQ(packet[0x27], device);
}

TEST(PacketLayoutTest, MasterHandoffResponseOffsets) {
  const uint8_t device = 0x02;
  const std::string name = "responder";
  const auto packet =
      prolink::test::BuildMasterHandoffResponsePacket(device, name, true);

  EXPECT_EQ(packet.size(), 0x2c);
  ExpectHeader(packet);
  ExpectDeviceName(packet, name);
  EXPECT_EQ(packet[0x0a], 0x27);
  EXPECT_EQ(packet[0x1f], 0x01);
  EXPECT_EQ(packet[0x20], 0x00);
  EXPECT_EQ(packet[0x21], device);
  EXPECT_EQ(packet[0x22], 0x00);
  EXPECT_EQ(packet[0x23], 0x08);
  EXPECT_EQ(packet[0x27], device);
  EXPECT_EQ(packet[0x2b], 0x01);
}

// The bytes that no field overwrites must match a beat packet captured from a CDJ-3000:
// 0x40-0x53 are 0xff padding, 0x54 is the high byte of the pitch, 0x58-0x59 and 0x5d-0x5e
// are zero.
TEST(PacketLayoutTest, BeatPacketFixedBytesMatchACdj3000) {
  const uint8_t device = 0x03;
  const auto packet = prolink::test::BuildBeatPacket(device, "CDJ-3000", 12801, 0x0fe353, 1,
                                                     469, 1877);

  ASSERT_EQ(packet.size(), 0x60);
  ExpectHeader(packet);
  EXPECT_EQ(packet[0x0a], 0x28);
  EXPECT_EQ(packet[0x1f], 0x01);
  EXPECT_EQ(packet[0x20], 0x00);
  EXPECT_EQ(packet[0x21], device);
  EXPECT_EQ(packet[0x22], 0x00);
  EXPECT_EQ(packet[0x23], 0x3c);
  for (size_t i = 0x40; i <= 0x53; ++i) {
    EXPECT_EQ(packet[i], 0xff) << "offset 0x" << std::hex << i;
  }
  EXPECT_EQ(packet[0x54], 0x00);
  EXPECT_EQ(packet[0x58], 0x00);
  EXPECT_EQ(packet[0x59], 0x00);
  EXPECT_EQ(packet[0x5d], 0x00);
  EXPECT_EQ(packet[0x5e], 0x00);
  EXPECT_EQ(packet[0x5f], device);
}

namespace {

uint32_t Be(const std::vector<uint8_t>& p, size_t offset, size_t width) {
  uint32_t value = 0;
  for (size_t i = 0; i < width; ++i) value = (value << 8) | p[offset + i];
  return value;
}

// The status packet a session sends must have the layout of a real player's: an NXS2-size packet
// (0x11c bytes, lenr 0xf8) whose fixed bytes sit where a CDJ-3000 capture has them.
void ExpectCdjStatusLayout(const std::vector<uint8_t>& p) {
  ASSERT_EQ(p.size(), 0x11cu);
  EXPECT_EQ(p.size(), 0x24u + Be(p, 0x22, 2)) << "lenr disagrees with the length";
  EXPECT_EQ(p[0x68], 0x01);
  EXPECT_EQ(p[0x6a], 0x04);  // USB activity: none
  EXPECT_EQ(p[0x6b], 0x04);  // SD activity: none
  EXPECT_EQ(p[0x6f], 0x04);  // USB: not loaded
  EXPECT_EQ(p[0x73], 0x04);  // SD: not loaded
  EXPECT_EQ(p[0x7d], 0x2e);  // '.' of the firmware version
  EXPECT_EQ(p[0x8a], 0xff);
  EXPECT_EQ(Be(p, 0x90, 2), 0x8000u);  // Mv: players accept a master's tempo only when 8000
  EXPECT_EQ(Be(p, 0x94, 4), 0x7fffffffu);  // Mslip, BPMslip: not slipping
  EXPECT_EQ(Be(p, 0xa4, 2), 0x01ffu);  // no cue point near
  EXPECT_EQ(p[0xb6], 0x01);
  EXPECT_EQ(p[0xb9], 0x00);  // SD card not ejected unsafely
  EXPECT_EQ(p[0xcc], 0x0f);  // nx: nexus player
  EXPECT_EQ(Be(p, 0xd0, 4), 0x12345678u);
  // All four pitch fields carry the pitch.
  EXPECT_EQ(Be(p, 0x98, 4), Be(p, 0x8c, 4));
  EXPECT_EQ(Be(p, 0xc0, 4), Be(p, 0x8c, 4));
  EXPECT_EQ(Be(p, 0xc4, 4), Be(p, 0x8c, 4));
}

}  // namespace

TEST(PacketLayoutTest, TheSentStatusPacketHasACdjLayout) {
  prolink::Config config;
  config.device_number = 3;
  config.playing = true;
  config.master = true;
  config.synced = true;
  config.tempo_bpm = 127.88;
  config.pitch_percent = 2.5;
  prolink::Session session{config};
  const auto p = prolink::test::SessionStatusPacket(session);
  ExpectCdjStatusLayout(p);
  if (p.size() < 0x11c) return;
  EXPECT_EQ(p[0x0a], 0x0a);
  EXPECT_EQ(p[0x21], 3);
  EXPECT_EQ(p[0x24], 3);
  EXPECT_EQ(p[0x89] & 0x70, 0x70);  // playing, master, synced
  EXPECT_EQ(Be(p, 0x92, 2), 12788u);
  EXPECT_GT(Be(p, 0x8c, 4), prolink::kNeutralPitch);  // +2.5 %
  EXPECT_EQ(p[0x9e], 0x01);  // master
}

// The test builder must build the same layout, so tests that parse its packets parse real ones.
TEST(PacketLayoutTest, TheStatusTestBuilderHasTheSameLayout) {
  ExpectCdjStatusLayout(prolink::test::BuildStatusPacket(2, "CDJ-3000", 12800,
                                                         prolink::kNeutralPitch, 10, 2, false,
                                                         true, true, 0xff));
}

// A CDJ-3000-compatible keep-alive. 0x25 is 01 (02 only for the first device on the network),
// 0x30 counts the devices seen including this one, 0x34 is the device type, 0x35 is 0x64. A
// CDJ-3000 set to player 5 or 6 can drop off the network when 0x35 is wrong.
TEST(PacketLayoutTest, TheSentKeepAliveHasACdj3000Layout) {
  prolink::Config config;
  config.device_number = 5;
  config.device_type = 0x01;
  config.device_ip = "192.168.0.50";
  prolink::Session session{config};
  auto p = prolink::test::SessionKeepAlivePacket(session);
  ASSERT_EQ(p.size(), 0x36u);
  EXPECT_EQ(p[0x0a], 0x06);
  EXPECT_EQ(Be(p, 0x20, 2), 0x0102u);
  EXPECT_EQ(Be(p, 0x22, 2), 0x0036u);
  EXPECT_EQ(p[0x24], 5);
  EXPECT_EQ(p[0x25], 0x01);
  EXPECT_EQ(Be(p, 0x2c, 4), 0xc0a80032u);
  EXPECT_EQ(p[0x30], 1);  // only this device
  EXPECT_EQ(p[0x34], 0x01);
  EXPECT_EQ(p[0x35], 0x64);

  const std::array<uint8_t, 6> mac = {1, 2, 3, 4, 5, 6};
  prolink::test::InjectKeepAlive(session, 2, 0x01, "CDJ-3000", "192.168.0.2", mac);
  prolink::test::InjectKeepAlive(session, 33, 0x03, "DJM-900NXS2", "192.168.0.33", mac);
  p = prolink::test::SessionKeepAlivePacket(session);
  ASSERT_EQ(p.size(), 0x36u);
  EXPECT_EQ(p[0x30], 3);
}

TEST(PacketLayoutTest, TheKeepAliveTestBuilderHasTheSameLayout) {
  const std::array<uint8_t, 6> mac = {1, 2, 3, 4, 5, 6};
  const auto p = prolink::test::BuildKeepAlivePacket(3, 0x03, "DJM", mac, "192.168.0.3");
  ASSERT_EQ(p.size(), 0x36u);
  EXPECT_EQ(Be(p, 0x22, 2), 0x0036u);
  EXPECT_EQ(p[0x25], 0x01);
  EXPECT_EQ(p[0x34], 0x03);
  EXPECT_EQ(p[0x35], 0x64);
}

// The device type is byte 0x34. Byte 0x25 says whether the device was the first on the network.
TEST(PacketParsingKeepAlive, TheDeviceTypeComesFromByte0x34) {
  const std::array<uint8_t, 6> mac = {1, 2, 3, 4, 5, 6};
  auto p = prolink::test::BuildKeepAlivePacket(2, 0x01, "CDJ-3000", mac, "192.168.0.2");
  p[0x25] = 0x02;  // the first device on the network
  prolink::DeviceInfo info;
  ASSERT_TRUE(prolink::test::ParseKeepAlivePacket(p, &info));
  EXPECT_EQ(info.device_type, 0x01);
  p[0x34] = 0x03;
  ASSERT_TRUE(prolink::test::ParseKeepAlivePacket(p, &info));
  EXPECT_EQ(info.device_type, 0x03);
}

// A type 06 packet with another length (a media slot response is also type 06) is not a
// keep-alive: reading it as one gives a device with a junk address.
TEST(PacketParsingKeepAlive, ATypeSixPacketOfAnotherLengthIsNotAKeepAlive) {
  const std::array<uint8_t, 6> mac = {1, 2, 3, 4, 5, 6};
  auto p = prolink::test::BuildKeepAlivePacket(2, 0x01, "CDJ-3000", mac, "192.168.0.2");
  p[0x23] = 0x9c;
  prolink::DeviceInfo info;
  EXPECT_FALSE(prolink::test::ParseKeepAlivePacket(p, &info));
}

namespace {

uint32_t SentPitch(prolink::Session& session) {
  return Be(prolink::test::SessionStatusPacket(session), 0x8c, 4);
}

uint32_t SentBpmX100(prolink::Session& session) {
  return Be(prolink::test::SessionStatusPacket(session), 0x92, 2);
}

// A pitch field holds -100 % (0) to +100 % (0x200000). A pitch outside wrapped: -150 % was sent as
// +1452 %, and +1500 % as -100 % (stopped).
TEST(PacketRangeTest, APitchOutOfRangeIsClamped) {
  prolink::Config config;
  prolink::Session session{config};
  session.SetPitchPercent(-150.0);
  EXPECT_EQ(SentPitch(session), 0u);
  session.SetPitchPercent(1500.0);
  EXPECT_EQ(SentPitch(session), 2 * prolink::kNeutralPitch);
  session.SetPitchPercent(std::nan(""));
  EXPECT_EQ(SentPitch(session), prolink::kNeutralPitch);
}

// The BPM field holds BPM x 100 in 16 bits. 700 BPM was sent as 44.64, and a negative tempo as
// 645.36 while the beat clock used 120.
TEST(PacketRangeTest, ATempoOutOfRangeIsClampedOrIgnored) {
  prolink::Config config;
  config.tempo_bpm = 128.0;
  prolink::Session session{config};
  session.SetTempo(700.0);
  EXPECT_EQ(SentBpmX100(session), 65535u);
  session.SetTempo(128.0);
  session.SetTempo(-10.0);
  EXPECT_EQ(SentBpmX100(session), 12800u);  // ignored
  session.SetTempo(std::nan(""));
  EXPECT_EQ(SentBpmX100(session), 12800u);
}

}  // namespace
