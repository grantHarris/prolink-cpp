// Tests for the remotedb wire parser, fed from byte buffers instead of a socket.
#include "../src/remotedb_wire.h"
#include "prolink/remotedb.h"

#include <gtest/gtest.h>

#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <limits>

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

TEST(RemoteDbWire, TheArgumentTypeListIsTwelveBytes) {
  for (uint8_t len : {11, 13}) {
    std::vector<uint8_t> m = {0x11, 0x87, 0x23, 0x49, 0xae, 0x11, 0, 0, 0, 1,
                              0x10, 0x40, 0x00, 0x0f, 0, 0x14, 0, 0, 0, len};
    m.resize(m.size() + len, kArgTypeUInt32);
    BufferSource src(m);
    ParsedMessage msg;
    std::string error;
    EXPECT_FALSE(ReadMessage(src, &msg, &error)) << "a type list of " << int(len) << " bytes";
  }
}

// Serves a message header and then `count` binary fields of `len` bytes each, made as they are
// read, so a test can offer hundreds of megabytes without holding them.
class BinaryFieldsSource : public ByteSource {
 public:
  BinaryFieldsSource(std::vector<uint8_t> header, int count, uint32_t len)
      : header_(std::move(header)), count_(count), len_(len) {}
  bool ReadExact(uint8_t* out, size_t len) override {
    size_t done = 0;
    while (done < len) {
      const size_t n = Next(out + done, len - done);
      if (n == 0) return false;
      done += n;
    }
    served_ += len;
    return true;
  }
  size_t served() const { return served_; }

 private:
  // Writes up to `len` next bytes to `out`; 0 at the end.
  size_t Next(uint8_t* out, size_t len) {
    if (pos_ < header_.size()) {
      *out = header_[pos_++];
      return 1;
    }
    const uint64_t field = 5 + uint64_t{len_};
    const uint64_t at = pos_ - header_.size();
    if (at >= field * static_cast<uint64_t>(count_)) return 0;
    const uint64_t in_field = at % field;
    if (in_field == 0) {
      *out = 0x14;
    } else if (in_field < 5) {
      *out = static_cast<uint8_t>(len_ >> (8 * (4 - in_field)));
    } else {
      const size_t n = static_cast<size_t>(std::min<uint64_t>(len, field - in_field));
      std::memset(out, 0xab, n);
      pos_ += n;
      return n;
    }
    ++pos_;
    return 1;
  }

  std::vector<uint8_t> header_;
  int count_;
  uint32_t len_;
  uint64_t pos_ = 0;
  size_t served_ = 0;
};

// Each field may hold 16 MiB, but one message may not hold 12 of them (192 MiB).
TEST(RemoteDbWire, OneMessageHoldsAtMost16MiBOfFields) {
  BinaryFieldsSource src(Header(12, kArgTypeBinary), 12, kMaxBinaryBytes);
  ParsedMessage msg;
  std::string error;
  EXPECT_FALSE(ReadMessage(src, &msg, &error));
  EXPECT_NE(error.find("too large"), std::string::npos) << error;
  size_t held = 0;
  for (const auto& a : msg.args) held += a.bin_val.size();
  EXPECT_LE(held, size_t{kMaxBinaryBytes});
  EXPECT_LE(src.served(), size_t{kMaxBinaryBytes} + 1024);
}

TEST(RemoteDbWire, FieldsWithinTheMessageLimitAreRead) {
  BinaryFieldsSource src(Header(4, kArgTypeBinary), 4, kMaxBinaryBytes / 4 - 16);
  ParsedMessage msg;
  std::string error;
  ASSERT_TRUE(ReadMessage(src, &msg, &error)) << error;
  ASSERT_EQ(msg.args.size(), 4u);
  EXPECT_EQ(msg.args[3].bin_val.size(), kMaxBinaryBytes / 4 - 16);
  EXPECT_EQ(msg.args[3].bin_val.back(), 0xab);
}

// A binary that announces 16 MiB and sends 10 bytes must not cost 16 MiB of memory.
TEST(RemoteDbWire, ABinaryGrowsAsItsBytesArrive) {
  auto m = Header(1, kArgTypeBinary);
  m.insert(m.end(), {0x14, 0x01, 0x00, 0x00, 0x00});  // 16 MiB announced
  m.resize(m.size() + 10, 0xab);
  BufferSource src(m);
  ParsedMessage msg;
  std::string error;
  EXPECT_FALSE(ReadMessage(src, &msg, &error));
  ASSERT_EQ(msg.args.size(), 1u);
  EXPECT_LE(msg.args[0].bin_val.capacity(), size_t{1024 * 1024});
}

TEST(RemoteDbWire, ChoosesTheMetadataRequestByTrackType) {
  EXPECT_EQ(MetadataRequestFor(3, 1), 0x2002);  // rekordbox track on USB
  EXPECT_EQ(MetadataRequestFor(3, 2), 0x2202);  // unanalyzed file
  EXPECT_EQ(MetadataRequestFor(1, 5), 0x2202);  // audio CD
  EXPECT_FALSE(MetadataRequestFor(0, 0));       // no track
  EXPECT_FALSE(MetadataRequestFor(9, 1));       // Beatport LINK stream: no dbserver data
  EXPECT_FALSE(MetadataRequestFor(14, 1));
}

TEST(RemoteDbWire, ATimeoutOfZeroOrLessMeansTheDefault) {
  EXPECT_EQ(WaitLimitMs(0), 10000);
  EXPECT_EQ(WaitLimitMs(-1), 10000);
  EXPECT_EQ(WaitLimitMs(std::numeric_limits<int>::min()), 10000);
  EXPECT_EQ(WaitLimitMs(1), 1);
  EXPECT_EQ(WaitLimitMs(400), 400);
}

TEST(RemoteDbWire, AFailedNoSigPipeOptionIsReported) {
#ifdef SO_NOSIGPIPE
  EXPECT_FALSE(ConfigureNoSigPipe(-1));
#else
  GTEST_SKIP() << "no SO_NOSIGPIPE here: sends use MSG_NOSIGNAL";
#endif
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

namespace prolink::detail {
namespace {

void PutU32(std::vector<uint8_t>& m, uint32_t v) {
  m.insert(m.end(), {0x11, static_cast<uint8_t>(v >> 24), static_cast<uint8_t>(v >> 16),
                     static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v)});
}

void PutString(std::vector<uint8_t>& m, const std::string& ascii) {
  const uint32_t chars = static_cast<uint32_t>(ascii.size() + 1);
  m.insert(m.end(), {0x26, static_cast<uint8_t>(chars >> 24), static_cast<uint8_t>(chars >> 16),
                     static_cast<uint8_t>(chars >> 8), static_cast<uint8_t>(chars)});
  for (char c : ascii) m.insert(m.end(), {0, static_cast<uint8_t>(c)});
  m.insert(m.end(), {0, 0});
}

// A menu item (0x4101): [0] parent, [1] main id, [2] label length, [3] label, [4] length,
// [5] label 2, [6] item type, [7] flags, [8] artwork id, [9-11] unused.
std::vector<uint8_t> MenuItem(uint32_t item_type, const std::string& label, uint32_t main_id = 0) {
  std::vector<uint8_t> m = {0x11, 0x87, 0x23, 0x49, 0xae, 0x11, 0, 0, 0, 2,
                            0x10, 0x41, 0x01, 0x0f, 12, 0x14, 0, 0, 0, 12,
                            6, 6, 6, 2, 6, 2, 6, 6, 6, 6, 6, 6};
  PutU32(m, 0);
  PutU32(m, main_id);
  PutU32(m, static_cast<uint32_t>(label.size() + 1));
  PutString(m, label);
  PutU32(m, 1);
  PutString(m, "");
  PutU32(m, item_type);
  for (int i = 0; i < 5; ++i) PutU32(m, 0);
  return m;
}

// A player that sends usable items and then drops the connection (no footer) still gave us a
// title: keep it.
TEST(RemoteDbWire, KeepsTheItemsReadBeforeTheConnectionEnds) {
  auto bytes = MenuItem(0x04, "Windowlicker");
  const auto artist = MenuItem(0x07, "Aphex Twin");
  bytes.insert(bytes.end(), artist.begin(), artist.end());
  BufferSource src(bytes);  // two of three items, then the end
  TrackMetadata metadata;
  std::string error;
  EXPECT_TRUE(ReadMetadataMenu(src, 3, 2, &metadata, &error)) << error;
  EXPECT_EQ(metadata.title, "Windowlicker");
  EXPECT_EQ(metadata.artist, "Aphex Twin");
}

TEST(RemoteDbWire, AMenuWithNoItemsBeforeTheEndFails) {
  BufferSource src({});
  TrackMetadata metadata;
  std::string error;
  EXPECT_FALSE(ReadMetadataMenu(src, 3, 2, &metadata, &error));
}

std::vector<uint8_t> Cat(std::initializer_list<std::vector<uint8_t>> parts) {
  std::vector<uint8_t> out;
  for (const auto& p : parts) out.insert(out.end(), p.begin(), p.end());
  return out;
}

TEST(RemoteDbWire, AMenuEndsWithItsFooter) {
  BufferSource src(Cat({MenuItem(0x04, "Windowlicker"), MenuItem(0x07, "Aphex Twin"),
                        BuildMessage(2, 0x4201, {})}));
  TrackMetadata metadata;
  std::string error;
  EXPECT_TRUE(ReadMetadataMenu(src, 2, 2, &metadata, &error)) << error;
  EXPECT_EQ(metadata.title, "Windowlicker");
  EXPECT_EQ(metadata.artist, "Aphex Twin");
}

// The reply announced one item: a second one is not read as an item (it would replace the title).
TEST(RemoteDbWire, AMenuItemBeyondTheAnnouncedCountIsRefused) {
  BufferSource src(Cat({MenuItem(0x04, "Real title"), MenuItem(0x04, "Injected title"),
                        BuildMessage(2, 0x4201, {})}));
  TrackMetadata metadata;
  std::string error;
  EXPECT_FALSE(ReadMetadataMenu(src, 1, 2, &metadata, &error));
  EXPECT_NE(metadata.title, "Injected title");
  EXPECT_NE(error.find("more items than the 1 announced"), std::string::npos) << error;
}

TEST(RemoteDbWire, AMessageOtherThanTheFooterAfterTheItemsIsRefused) {
  BufferSource src(Cat({MenuItem(0x04, "Windowlicker"), BuildMessage(2, 0x4000, {})}));
  TrackMetadata metadata;
  std::string error;
  EXPECT_FALSE(ReadMetadataMenu(src, 1, 2, &metadata, &error));
  EXPECT_NE(error.find("footer"), std::string::npos) << error;
}

// Every announced item arrived, then the connection ended before the footer: keep the items.
TEST(RemoteDbWire, KeepsAllTheItemsWhenTheFooterDoesNotArrive) {
  BufferSource src(Cat({MenuItem(0x04, "Windowlicker"), MenuItem(0x07, "Aphex Twin")}));
  TrackMetadata metadata;
  std::string error;
  EXPECT_TRUE(ReadMetadataMenu(src, 2, 2, &metadata, &error)) << error;
  EXPECT_EQ(metadata.title, "Windowlicker");
}

}  // namespace
}  // namespace prolink::detail

// Players answer a query only from numbers 1-6 (tested on two CDJ-3000s), so a listener
// queries as a free one, and skips the query when 1-6 are all taken.
TEST(QueryNumber, TheLowestFreePlayerNumber) {
  auto with = [](std::initializer_list<uint8_t> numbers) {
    std::vector<prolink::DeviceInfo> devices;
    for (auto n : numbers) {
      devices.emplace_back();
      devices.back().device_number = n;
    }
    return prolink::QueryNumber(devices);
  };
  EXPECT_EQ(with({}), 1);
  EXPECT_EQ(with({1, 3, 33}), 2);
  EXPECT_EQ(with({1, 2, 3, 4, 7}), 5);
  EXPECT_EQ(with({1, 2, 3, 4, 5, 6}), std::nullopt);
}
