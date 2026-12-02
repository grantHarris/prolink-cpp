#pragma once
// Internal: the dbserver wire format, kept apart from the socket so tests can parse byte buffers.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "prolink/remotedb.h"

namespace prolink::detail {

// Arg type tags in the 12-byte type list of a message.
constexpr uint8_t kArgTypeUInt32 = 0x06;
constexpr uint8_t kArgTypeString = 0x02;
constexpr uint8_t kArgTypeBinary = 0x03;

// Limits on lengths that come from the network. Album art is about 100 KB and the largest analysis
// blobs (detailed waveforms) a few MB, so these are generous but keep a bad length from asking for
// gigabytes. kMaxMessageBytes is for the strings and binaries of one message's arguments
// together.
constexpr uint32_t kMaxBinaryBytes = 16u * 1024 * 1024;
constexpr uint32_t kMaxStringChars = 64u * 1024;
constexpr uint32_t kMaxMessageBytes = 16u * 1024 * 1024;
constexpr uint8_t kMaxArgs = 12;  // the type list has 12 entries

// The limit for each wait when RemoteDbOptions::timeout_ms is 0 or less.
constexpr int kDefaultTimeoutMs = 10000;

// RemoteDbOptions::timeout_ms as a query uses it: kDefaultTimeoutMs for 0 or less.
int WaitLimitMs(int timeout_ms);

struct FieldValue {
  uint8_t arg_type = 0;  // kArgTypeUInt32, kArgTypeString or kArgTypeBinary
  uint32_t uint_val = 0;
  std::string str_val;
  std::vector<uint8_t> bin_val;
};

struct ParsedMessage {
  uint32_t txid = 0;
  uint16_t type = 0;
  std::vector<FieldValue> args;
};

// Where message bytes come from: a TCP socket, or a buffer in tests.
class ByteSource {
 public:
  virtual ~ByteSource() = default;
  virtual bool ReadExact(uint8_t* out, size_t len) = 0;
};

FieldValue MakeUInt32(uint32_t val);
std::vector<uint8_t> BuildMessage(uint32_t txid, uint16_t type,
                                  const std::vector<FieldValue>& args);

// Reads one message. On failure returns false and says why in `error`. The argument type list
// must be 12 bytes. A field longer than its limit, or one that takes the message past
// kMaxMessageBytes, is refused before its bytes are read; a field's buffer grows as its bytes
// arrive.
bool ReadMessage(ByteSource& src, ParsedMessage* out, std::string* error);

// UTF-16BE to UTF-8. Reads at most `byte_len` bytes, stops at the first NUL, combines surrogate
// pairs and writes U+FFFD for a lone surrogate.
std::string DecodeUtf16Be(const uint8_t* data, size_t byte_len);

// The metadata request for a track: 0x2002 for a rekordbox track, 0x2202 for an unanalyzed file or
// an audio CD. None when there is no track or the player streams it (Beatport LINK), because the
// dbserver has nothing to say about those.
std::optional<uint16_t> MetadataRequestFor(uint8_t track_slot, uint8_t track_type);

// Reads the items of a metadata menu (after its header) into `out`: at most `available` items of
// transaction `txid`, then the footer. A read that fails after some items keeps them: a player
// that drops the connection before the footer still gave us a title. False when no item was
// read, or when the menu breaks its framing: a message of another transaction, more items than
// announced, or a message that is neither an item nor the footer.
bool ReadMetadataMenu(ByteSource& src, uint32_t available, uint32_t txid, TrackMetadata* out,
                      std::string* error);

// A send to a peer that has gone must fail, not raise SIGPIPE and kill the host process. False
// when the socket option cannot be set (macOS; Linux sends with MSG_NOSIGNAL instead).
bool ConfigureNoSigPipe(int fd);
bool SendAll(int fd, const uint8_t* data, size_t len);

}  // namespace prolink::detail
