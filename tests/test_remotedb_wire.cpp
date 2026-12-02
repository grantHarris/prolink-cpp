// Tests for the remotedb wire parser, fed from byte buffers instead of a socket.
#include "../src/remotedb_wire.h"

#include <gtest/gtest.h>

#include <sys/socket.h>
#include <unistd.h>

#include <cstring>

namespace prolink::detail {
namespace {

class BufferSource : public ByteSource {
 public:
  explicit BufferSource(std::vector<uint8_t> bytes) : bytes_(std::move(bytes)) {}
  bool ReadExact(uint8_t* out, size_t len) override {
    if (len > bytes_.size() - pos_) return false;
    std::memcpy(out, bytes_.data() + pos_, len);
    pos_ += len;
    return true;
  }

 private:
  std::vector<uint8_t> bytes_;
  size_t pos_ = 0;
};

std::vector<uint8_t> Utf16Be(std::initializer_list<uint16_t> units) {
  std::vector<uint8_t> out;
  for (uint16_t u : units) {
    out.push_back(static_cast<uint8_t>(u >> 8));
    out.push_back(static_cast<uint8_t>(u & 0xff));
  }
  return out;
}

// A message header (magic, txid, type, arg count, 12-byte type list) for one arg of `arg_type`.
std::vector<uint8_t> Header(uint8_t arg_count, uint8_t arg_type) {
  std::vector<uint8_t> m = {0x11, 0x87, 0x23, 0x49, 0xae, 0x11, 0, 0, 0, 1,
                            0x10, 0x40, 0x00, 0x0f, arg_count, 0x14, 0, 0, 0, 12};
  for (int i = 0; i < 12; ++i) m.push_back(i < arg_count ? arg_type : 0);
  return m;
}

TEST(RemoteDbWire, DecodesLatin1AsValidUtf8) {
  // "Kölsch" plus the NUL that dbserver strings carry.
  auto bytes = Utf16Be({'K', 0x00f6, 'l', 's', 'c', 'h', 0});
  EXPECT_EQ(DecodeUtf16Be(bytes.data(), bytes.size()), "K\xc3\xb6lsch");
}

TEST(RemoteDbWire, DecodesSurrogatePairsAndReplacesLoneOnes) {
  auto pair = Utf16Be({0xd83d, 0xde00, 0});  // U+1F600
  EXPECT_EQ(DecodeUtf16Be(pair.data(), pair.size()), "\xf0\x9f\x98\x80");
  auto lone = Utf16Be({'a', 0xdc00, 'b', 0});
  EXPECT_EQ(DecodeUtf16Be(lone.data(), lone.size()), "a\xef\xbf\xbd" "b");
}

TEST(RemoteDbWire, DecodeStopsAtTheBufferEnd) {
  auto bytes = Utf16Be({'a', 'b'});
  bytes.push_back('c');  // an odd trailing byte is ignored, never read past
  EXPECT_EQ(DecodeUtf16Be(bytes.data(), bytes.size()), "ab");
}

TEST(RemoteDbWire, ReadsAMessageThatBuildMessageWrote) {
  BufferSource src(BuildMessage(7, 0x4000, {MakeUInt32(0), MakeUInt32(42)}));
  ParsedMessage msg;
  std::string error;
  ASSERT_TRUE(ReadMessage(src, &msg, &error)) << error;
  EXPECT_EQ(msg.txid, 7u);
  EXPECT_EQ(msg.type, 0x4000);
  ASSERT_EQ(msg.args.size(), 2u);
  EXPECT_EQ(msg.args[1].uint_val, 42u);
}

TEST(RemoteDbWire, RefusesAHugeBinaryLength) {
  auto m = Header(1, kArgTypeBinary);
  m.insert(m.end(), {0x14, 0xff, 0xff, 0xff, 0xff});  // 4 GiB claimed, nothing sent
  BufferSource src(m);
  ParsedMessage msg;
  std::string error;
  EXPECT_FALSE(ReadMessage(src, &msg, &error));
  EXPECT_NE(error.find("too large"), std::string::npos) << error;
}

TEST(RemoteDbWire, RefusesAHugeStringLength) {
  auto m = Header(1, kArgTypeString);
  m.insert(m.end(), {0x26, 0x80, 0x00, 0x00, 0x01});  // wraps to 2 bytes on 32-bit size_t
  BufferSource src(m);
  ParsedMessage msg;
  std::string error;
  EXPECT_FALSE(ReadMessage(src, &msg, &error));
  EXPECT_NE(error.find("too large"), std::string::npos) << error;
}

TEST(RemoteDbWire, RefusesMoreArgsThanTheTypeListHolds) {
  BufferSource src(Header(13, kArgTypeUInt32));
  ParsedMessage msg;
  std::string error;
  EXPECT_FALSE(ReadMessage(src, &msg, &error));
}

TEST(RemoteDbWire, ChoosesTheMetadataRequestByTrackType) {
  EXPECT_EQ(MetadataRequestFor(3, 1), 0x2002);  // rekordbox track on USB
  EXPECT_EQ(MetadataRequestFor(3, 2), 0x2202);  // unanalyzed file
  EXPECT_EQ(MetadataRequestFor(1, 5), 0x2202);  // audio CD
  EXPECT_FALSE(MetadataRequestFor(0, 0));       // no track
  EXPECT_FALSE(MetadataRequestFor(9, 1));       // Beatport LINK stream: no dbserver data
  EXPECT_FALSE(MetadataRequestFor(14, 1));
}

TEST(RemoteDbWire, ASendToAClosedPeerFailsWithoutSigpipe) {
  int fds[2];
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
  ConfigureNoSigPipe(fds[0]);
  close(fds[1]);
  const uint8_t byte = 1;
  bool ok = true;
  for (int i = 0; i < 4 && ok; ++i) ok = SendAll(fds[0], &byte, 1);  // the process must survive
  EXPECT_FALSE(ok);
  close(fds[0]);
}

}  // namespace
}  // namespace prolink::detail
