#include "prolink/remotedb.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>

namespace prolink {
namespace {

constexpr uint32_t kRemoteDbMagic = 0x872349ae;
constexpr int kTimeoutMs = 10000;  // 10s — CDJs can be slow to render menu items
constexpr uint16_t kPortDiscoveryPort = 12523;

// Field type tags used in the 12-byte argument type list within messages.
// These differ from the wire encoding type bytes.
constexpr uint8_t kArgTypeUInt32 = 0x06;
constexpr uint8_t kArgTypeString = 0x02;
constexpr uint8_t kArgTypeBinary = 0x03;

// Wire field encoding type bytes (leading byte of each serialized field).
constexpr uint8_t kFieldUInt8 = 0x0f;
constexpr uint8_t kFieldUInt16 = 0x10;
constexpr uint8_t kFieldUInt32 = 0x11;
constexpr uint8_t kFieldBinary = 0x14;
constexpr uint8_t kFieldString = 0x26;

// Message types.
constexpr uint16_t kMsgIntroduction = 0x0000;
constexpr uint16_t kMsgSetupMetadata = 0x2002;
constexpr uint16_t kMsgSetupArtwork = 0x2003;
constexpr uint16_t kMsgRenderMenu = 0x3000;
constexpr uint16_t kMsgSuccess = 0x4000;
constexpr uint16_t kMsgMenuHeader = 0x4001;
constexpr uint16_t kMsgMenuItem = 0x4101;
constexpr uint16_t kMsgMenuFooter = 0x4201;
constexpr uint16_t kMsgArtwork = 0x4002;

// Menu item types (from TypeScript ItemType enum).
constexpr uint32_t kItemTrack = 0x0004;
constexpr uint32_t kItemArtist = 0x0007;
constexpr uint32_t kItemAlbum = 0x0002;
constexpr uint32_t kItemGenre = 0x0006;
constexpr uint32_t kItemKey = 0x000f;
constexpr uint32_t kItemDuration = 0x000b;
constexpr uint32_t kItemTempo = 0x000d;

// ---------- Low-level helpers ----------

void WriteBe32(std::vector<uint8_t>& buf, uint32_t val) {
  buf.push_back(static_cast<uint8_t>((val >> 24) & 0xff));
  buf.push_back(static_cast<uint8_t>((val >> 16) & 0xff));
  buf.push_back(static_cast<uint8_t>((val >> 8) & 0xff));
  buf.push_back(static_cast<uint8_t>(val & 0xff));
}

void WriteBe16(std::vector<uint8_t>& buf, uint16_t val) {
  buf.push_back(static_cast<uint8_t>((val >> 8) & 0xff));
  buf.push_back(static_cast<uint8_t>(val & 0xff));
}

uint32_t ReadBe32(const uint8_t* data, size_t offset) {
  return (static_cast<uint32_t>(data[offset]) << 24) |
         (static_cast<uint32_t>(data[offset + 1]) << 16) |
         (static_cast<uint32_t>(data[offset + 2]) << 8) |
         static_cast<uint32_t>(data[offset + 3]);
}

uint16_t ReadBe16(const uint8_t* data, size_t offset) {
  return static_cast<uint16_t>((data[offset] << 8) | data[offset + 1]);
}

// ---------- Wire field encoding ----------

// Encode a UInt8 field: type(1) + value(1)
void WriteFieldUInt8(std::vector<uint8_t>& buf, uint8_t val) {
  buf.push_back(kFieldUInt8);
  buf.push_back(val);
}

// Encode a UInt16 field: type(1) + value(2 BE)
void WriteFieldUInt16(std::vector<uint8_t>& buf, uint16_t val) {
  buf.push_back(kFieldUInt16);
  WriteBe16(buf, val);
}

// Encode a UInt32 field: type(1) + value(4 BE)
void WriteFieldUInt32(std::vector<uint8_t>& buf, uint32_t val) {
  buf.push_back(kFieldUInt32);
  WriteBe32(buf, val);
}

// Encode a Binary field: type(1) + length(4 BE) + data
void WriteFieldBinary(std::vector<uint8_t>& buf, const uint8_t* data, size_t len) {
  buf.push_back(kFieldBinary);
  WriteBe32(buf, static_cast<uint32_t>(len));
  buf.insert(buf.end(), data, data + len);
}

// Encode a String field: type(1) + char_count(4 BE) + UTF-16BE data
void WriteFieldString(std::vector<uint8_t>& buf, const std::string& val) {
  buf.push_back(kFieldString);
  uint32_t char_count = static_cast<uint32_t>(val.size() + 1);  // include NUL
  WriteBe32(buf, char_count);
  for (char c : val) {
    buf.push_back(0x00);
    buf.push_back(static_cast<uint8_t>(c));
  }
  buf.push_back(0x00);
  buf.push_back(0x00);
}

// ---------- Socket helpers ----------

class TcpSocket {
 public:
  TcpSocket() = default;
  ~TcpSocket() { Close(); }
  TcpSocket(const TcpSocket&) = delete;
  TcpSocket& operator=(const TcpSocket&) = delete;

  bool Connect(const std::string& ip, uint16_t port) {
    fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd_ < 0) return false;

    int flags = fcntl(fd_, F_GETFL, 0);
    fcntl(fd_, F_SETFL, flags | O_NONBLOCK);

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) != 1) {
      Close();
      return false;
    }

    int rc = ::connect(fd_, reinterpret_cast<struct sockaddr*>(&addr),
                       sizeof(addr));
    if (rc < 0 && errno != EINPROGRESS) {
      Close();
      return false;
    }

    if (rc < 0) {
      struct pollfd pfd{};
      pfd.fd = fd_;
      pfd.events = POLLOUT;
      int pr = ::poll(&pfd, 1, kTimeoutMs);
      if (pr <= 0) {
        Close();
        return false;
      }
      int err = 0;
      socklen_t errlen = sizeof(err);
      getsockopt(fd_, SOL_SOCKET, SO_ERROR, &err, &errlen);
      if (err != 0) {
        Close();
        return false;
      }
    }

    fcntl(fd_, F_SETFL, flags);

    struct timeval tv{};
    tv.tv_sec = kTimeoutMs / 1000;
    tv.tv_usec = (kTimeoutMs % 1000) * 1000;
    setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    return true;
  }

  bool SendAll(const uint8_t* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
      ssize_t n = ::send(fd_, data + sent, len - sent, 0);
      if (n <= 0) return false;
      sent += static_cast<size_t>(n);
    }
    return true;
  }

  bool SendAll(const std::vector<uint8_t>& data) {
    return SendAll(data.data(), data.size());
  }

  bool RecvAll(uint8_t* buf, size_t len) {
    size_t got = 0;
    while (got < len) {
      ssize_t n = ::recv(fd_, buf + got, len - got, 0);
      if (n <= 0) return false;
      got += static_cast<size_t>(n);
    }
    return true;
  }

  bool RecvAll(std::vector<uint8_t>& buf, size_t len) {
    buf.resize(len);
    return RecvAll(buf.data(), len);
  }

  void Close() {
    if (fd_ >= 0) {
      ::close(fd_);
      fd_ = -1;
    }
  }

  int fd() const { return fd_; }

 private:
  int fd_ = -1;
};

// ---------- Port discovery ----------

bool DiscoverPort(const std::string& ip, uint16_t* out_port) {
  TcpSocket sock;
  fprintf(stderr, "[remotedb] Connecting to %s:%u for port discovery...\n",
          ip.c_str(), kPortDiscoveryPort);
  if (!sock.Connect(ip, kPortDiscoveryPort)) {
    fprintf(stderr, "[remotedb] TCP connect to %s:%u FAILED (errno=%d)\n",
            ip.c_str(), kPortDiscoveryPort, errno);
    return false;
  }

  // Send discovery request: 4-byte BE length (0x0f = 15) + "RemoteDBServer\0".
  // This matches the TypeScript: [0x00, 0x00, 0x00, 0x0f, ...ascii, 0x00]
  const char* name = "RemoteDBServer";
  size_t name_len = std::strlen(name) + 1;  // include NUL = 15
  std::vector<uint8_t> req;
  WriteBe32(req, static_cast<uint32_t>(name_len));
  req.insert(req.end(), reinterpret_cast<const uint8_t*>(name),
             reinterpret_cast<const uint8_t*>(name) + name_len);

  fprintf(stderr, "[remotedb] Sending port discovery request (%zu bytes)...\n",
          req.size());
  if (!sock.SendAll(req)) {
    fprintf(stderr, "[remotedb] Failed to send port discovery request\n");
    return false;
  }

  // Read 2-byte BE port number response.
  uint8_t resp[2];
  if (!sock.RecvAll(resp, 2)) {
    fprintf(stderr, "[remotedb] Failed to read port discovery response\n");
    return false;
  }
  *out_port = ReadBe16(resp, 0);
  fprintf(stderr, "[remotedb] Port discovery response: %u\n", *out_port);
  return *out_port != 0;
}

// ---------- Message arg types ----------

struct FieldValue {
  uint8_t arg_type = 0;  // kArgTypeUInt32, kArgTypeString, or kArgTypeBinary
  uint32_t uint_val = 0;
  std::string str_val;
  std::vector<uint8_t> bin_val;
};

FieldValue MakeUInt32(uint32_t val) {
  FieldValue f;
  f.arg_type = kArgTypeUInt32;
  f.uint_val = val;
  return f;
}

FieldValue MakeString(const std::string& val) {
  FieldValue f;
  f.arg_type = kArgTypeString;
  f.str_val = val;
  return f;
}

// Encode a single arg field onto the wire.
void EncodeArgField(const FieldValue& f, std::vector<uint8_t>& out) {
  switch (f.arg_type) {
    case kArgTypeUInt32:
      WriteFieldUInt32(out, f.uint_val);
      break;
    case kArgTypeString:
      WriteFieldString(out, f.str_val);
      break;
    case kArgTypeBinary:
      WriteFieldBinary(out, f.bin_val.data(), f.bin_val.size());
      break;
    default:
      break;
  }
}

// Build a complete remotedb message using typed fields throughout.
//
// Wire format (each item is a typed field with its type byte prefix):
//   UInt32: magic (0x872349ae)
//   UInt32: transaction ID
//   UInt16: message type
//   UInt8:  arg count
//   Binary: 12-byte arg type array (padded with 0x00)
//   [arg fields...]
std::vector<uint8_t> BuildMessage(uint32_t txid, uint16_t type,
                                  const std::vector<FieldValue>& args) {
  std::vector<uint8_t> msg;

  // Magic as UInt32 field.
  WriteFieldUInt32(msg, kRemoteDbMagic);
  // Transaction ID as UInt32 field.
  WriteFieldUInt32(msg, txid);
  // Message type as UInt16 field.
  WriteFieldUInt16(msg, type);
  // Arg count as UInt8 field.
  WriteFieldUInt8(msg, static_cast<uint8_t>(args.size()));
  // Arg type list as Binary field (always 12 bytes).
  uint8_t arg_types[12] = {};
  for (size_t i = 0; i < args.size() && i < 12; ++i) {
    arg_types[i] = args[i].arg_type;
  }
  WriteFieldBinary(msg, arg_types, 12);
  // Encoded arg fields.
  for (const auto& arg : args) {
    EncodeArgField(arg, msg);
  }
  return msg;
}

// ---------- Message decoding ----------

std::string DecodeUtf16Be(const uint8_t* data, uint32_t char_count) {
  std::string result;
  uint32_t actual = (char_count > 0) ? char_count - 1 : 0;
  for (uint32_t i = 0; i < actual; ++i) {
    uint8_t hi = data[i * 2];
    uint8_t lo = data[i * 2 + 1];
    if (hi == 0) {
      result.push_back(static_cast<char>(lo));
    } else {
      uint16_t cp = (static_cast<uint16_t>(hi) << 8) | lo;
      if (cp < 0x80) {
        result.push_back(static_cast<char>(cp));
      } else if (cp < 0x800) {
        result.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        result.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
      } else {
        result.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        result.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        result.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
      }
    }
  }
  return result;
}

// Read a single typed field from the socket.
// Returns false on read error or unexpected type.
bool ReadFieldUInt8(TcpSocket& sock, uint8_t* out) {
  uint8_t hdr;
  if (!sock.RecvAll(&hdr, 1)) return false;
  if (hdr != kFieldUInt8) {
    fprintf(stderr, "[remotedb] Expected UInt8 field (0x%02x), got 0x%02x\n",
            kFieldUInt8, hdr);
    return false;
  }
  return sock.RecvAll(out, 1);
}

bool ReadFieldUInt16(TcpSocket& sock, uint16_t* out) {
  uint8_t hdr;
  if (!sock.RecvAll(&hdr, 1)) return false;
  if (hdr != kFieldUInt16) {
    fprintf(stderr, "[remotedb] Expected UInt16 field (0x%02x), got 0x%02x\n",
            kFieldUInt16, hdr);
    return false;
  }
  uint8_t buf[2];
  if (!sock.RecvAll(buf, 2)) return false;
  *out = ReadBe16(buf, 0);
  return true;
}

bool ReadFieldUInt32(TcpSocket& sock, uint32_t* out) {
  uint8_t hdr;
  if (!sock.RecvAll(&hdr, 1)) return false;
  if (hdr != kFieldUInt32) {
    fprintf(stderr, "[remotedb] Expected UInt32 field (0x%02x), got 0x%02x\n",
            kFieldUInt32, hdr);
    return false;
  }
  uint8_t buf[4];
  if (!sock.RecvAll(buf, 4)) return false;
  *out = ReadBe32(buf, 0);
  return true;
}

bool ReadFieldBinary(TcpSocket& sock, std::vector<uint8_t>* out) {
  uint8_t hdr;
  if (!sock.RecvAll(&hdr, 1)) return false;
  if (hdr != kFieldBinary) {
    fprintf(stderr, "[remotedb] Expected Binary field (0x%02x), got 0x%02x\n",
            kFieldBinary, hdr);
    return false;
  }
  uint8_t len_buf[4];
  if (!sock.RecvAll(len_buf, 4)) return false;
  uint32_t len = ReadBe32(len_buf, 0);
  out->resize(len);
  if (len > 0 && !sock.RecvAll(out->data(), len)) return false;
  return true;
}

// Read any single arg field based on its arg type tag.
bool ReadArgField(TcpSocket& sock, uint8_t arg_type, FieldValue* out) {
  uint8_t hdr;
  if (!sock.RecvAll(&hdr, 1)) return false;

  out->arg_type = arg_type;

  switch (hdr) {
    case kFieldUInt32: {
      uint8_t buf[4];
      if (!sock.RecvAll(buf, 4)) return false;
      out->arg_type = kArgTypeUInt32;
      out->uint_val = ReadBe32(buf, 0);
      return true;
    }
    case kFieldString: {
      uint8_t buf[4];
      if (!sock.RecvAll(buf, 4)) return false;
      uint32_t char_count = ReadBe32(buf, 0);
      size_t byte_count = static_cast<size_t>(char_count) * 2;
      std::vector<uint8_t> str_data(byte_count);
      if (byte_count > 0 && !sock.RecvAll(str_data.data(), byte_count))
        return false;
      out->arg_type = kArgTypeString;
      out->str_val = DecodeUtf16Be(str_data.data(), char_count);
      return true;
    }
    case kFieldBinary: {
      uint8_t buf[4];
      if (!sock.RecvAll(buf, 4)) return false;
      uint32_t bin_len = ReadBe32(buf, 0);
      out->arg_type = kArgTypeBinary;
      out->bin_val.resize(bin_len);
      if (bin_len > 0 && !sock.RecvAll(out->bin_val.data(), bin_len))
        return false;
      return true;
    }
    default:
      fprintf(stderr, "[remotedb] Unknown field encoding type: 0x%02x\n", hdr);
      return false;
  }
}

struct ParsedMessage {
  uint32_t txid = 0;
  uint16_t type = 0;
  std::vector<FieldValue> args;
};

// Read and parse one complete message from the socket.
// The wire format uses typed fields for every part of the header.
bool ReadMessage(TcpSocket& sock, ParsedMessage* out) {
  // 1. Read magic (UInt32 field).
  uint32_t magic = 0;
  if (!ReadFieldUInt32(sock, &magic)) {
    fprintf(stderr, "[remotedb] Failed to read magic field\n");
    return false;
  }
  if (magic != kRemoteDbMagic) {
    fprintf(stderr, "[remotedb] Bad magic: 0x%08x (expected 0x%08x)\n",
            magic, kRemoteDbMagic);
    return false;
  }

  // 2. Read transaction ID (UInt32 field).
  if (!ReadFieldUInt32(sock, &out->txid)) {
    fprintf(stderr, "[remotedb] Failed to read txid field\n");
    return false;
  }

  // 3. Read message type (UInt16 field).
  if (!ReadFieldUInt16(sock, &out->type)) {
    fprintf(stderr, "[remotedb] Failed to read message type field\n");
    return false;
  }

  // 4. Read arg count (UInt8 field).
  uint8_t arg_count = 0;
  if (!ReadFieldUInt8(sock, &arg_count)) {
    fprintf(stderr, "[remotedb] Failed to read arg count field\n");
    return false;
  }

  // 5. Read arg type list (Binary field, always 12 bytes).
  std::vector<uint8_t> arg_type_list;
  if (!ReadFieldBinary(sock, &arg_type_list)) {
    fprintf(stderr, "[remotedb] Failed to read arg type list\n");
    return false;
  }

  // 6. Read each arg field.
  out->args.clear();
  out->args.resize(arg_count);
  for (uint8_t i = 0; i < arg_count; ++i) {
    uint8_t expected_arg_type = (i < arg_type_list.size()) ? arg_type_list[i] : 0;

    // Quirk: if arg type is Binary and the previous arg was UInt32 with value 0,
    // the binary field is empty and not sent on the wire.
    if (expected_arg_type == kArgTypeBinary && i > 0 &&
        out->args[i - 1].arg_type == kArgTypeUInt32 &&
        out->args[i - 1].uint_val == 0) {
      out->args[i].arg_type = kArgTypeBinary;
      out->args[i].bin_val.clear();
      continue;
    }

    if (!ReadArgField(sock, expected_arg_type, &out->args[i])) {
      fprintf(stderr, "[remotedb] Failed to read arg %d/%d (type 0x%02x)\n",
              i, arg_count, expected_arg_type);
      return false;
    }
  }
  return true;
}

// ---------- Protocol sequence helpers ----------

bool DoHandshake(TcpSocket& sock) {
  // Send a UInt32 field with value 0x01 as the preamble.
  // Wire bytes: [0x11, 0x00, 0x00, 0x00, 0x01]
  std::vector<uint8_t> preamble;
  WriteFieldUInt32(preamble, 0x01);
  fprintf(stderr, "[remotedb] Sending handshake preamble (%zu bytes)...\n",
          preamble.size());
  if (!sock.SendAll(preamble)) {
    fprintf(stderr, "[remotedb] Failed to send handshake\n");
    return false;
  }

  // Read response: should be a UInt32 field with value 0x01.
  uint32_t resp_val = 0;
  if (!ReadFieldUInt32(sock, &resp_val)) {
    fprintf(stderr, "[remotedb] Failed to read handshake response\n");
    return false;
  }
  fprintf(stderr, "[remotedb] Handshake response value: 0x%08x\n", resp_val);
  if (resp_val != 0x01) {
    fprintf(stderr, "[remotedb] Unexpected handshake response (expected 0x01)\n");
    return false;
  }
  return true;
}

bool DoIntroduction(TcpSocket& sock, uint8_t device_number) {
  // Introduction: txid=0xfffffffe, type=0x0000, args=[UInt32(device_number)]
  std::vector<FieldValue> args = {MakeUInt32(device_number)};
  auto msg = BuildMessage(0xfffffffe, kMsgIntroduction, args);
  fprintf(stderr, "[remotedb] Sending introduction (device=%u, %zu bytes)...\n",
          device_number, msg.size());
  if (!sock.SendAll(msg)) {
    fprintf(stderr, "[remotedb] Failed to send introduction\n");
    return false;
  }

  ParsedMessage resp;
  if (!ReadMessage(sock, &resp)) {
    fprintf(stderr, "[remotedb] Failed to read introduction response\n");
    return false;
  }
  fprintf(stderr, "[remotedb] Introduction response type: 0x%04x\n", resp.type);
  return resp.type == kMsgSuccess;
}

// Build lookup descriptor: [device_id, menu_target(0x01), slot, type]
uint32_t MakeLookupDescriptor(uint8_t device_id, uint8_t slot, uint8_t type) {
  return (static_cast<uint32_t>(device_id) << 24) |
         (0x01u << 16) |  // MenuTarget.Main
         (static_cast<uint32_t>(slot) << 8) |
         static_cast<uint32_t>(type);
}

bool ConnectAndSetup(const std::string& device_ip, uint8_t device_number,
                     TcpSocket& sock, uint32_t& txid) {
  uint16_t port = 0;
  fprintf(stderr, "[remotedb] === Starting RemoteDB connection to %s ===\n",
          device_ip.c_str());
  if (!DiscoverPort(device_ip, &port)) {
    fprintf(stderr, "[remotedb] Port discovery FAILED for %s\n", device_ip.c_str());
    return false;
  }
  fprintf(stderr, "[remotedb] Discovered port %u, connecting...\n", port);
  if (!sock.Connect(device_ip, port)) {
    fprintf(stderr, "[remotedb] TCP connect to %s:%u FAILED\n",
            device_ip.c_str(), port);
    return false;
  }
  fprintf(stderr, "[remotedb] Connected to %s:%u, doing handshake...\n",
          device_ip.c_str(), port);
  if (!DoHandshake(sock)) {
    fprintf(stderr, "[remotedb] Handshake FAILED\n");
    return false;
  }
  fprintf(stderr, "[remotedb] Handshake OK, doing introduction...\n");
  if (!DoIntroduction(sock, device_number)) {
    fprintf(stderr, "[remotedb] Introduction FAILED\n");
    return false;
  }
  txid = 1;  // Start normal txid counter after the special introduction.
  fprintf(stderr, "[remotedb] Setup complete!\n");
  return true;
}

}  // namespace

// ---------- Public API ----------

std::optional<TrackMetadata> QueryTrackMetadata(
    const std::string& device_ip,
    uint8_t device_number,
    uint32_t track_id,
    uint8_t track_slot,
    uint8_t track_type) {
  if (track_id == 0) return std::nullopt;

  TcpSocket sock;
  uint32_t txid = 0;
  if (!ConnectAndSetup(device_ip, device_number, sock, txid))
    return std::nullopt;

  // Setup metadata query (0x2002).
  // TypeScript sends: args=[fieldFromDescriptor(lookup), UInt32(trackId)]
  uint32_t lookup = MakeLookupDescriptor(device_number, track_slot, track_type);
  uint32_t items_available = 0;
  {
    std::vector<FieldValue> args = {
        MakeUInt32(lookup),
        MakeUInt32(track_id),
    };
    auto msg = BuildMessage(txid++, kMsgSetupMetadata, args);
    fprintf(stderr, "[remotedb] Sending metadata setup (track=%u, %zu bytes)...\n",
            track_id, msg.size());
    if (!sock.SendAll(msg)) {
      fprintf(stderr, "[remotedb] Failed to send metadata setup\n");
      return std::nullopt;
    }

    ParsedMessage resp;
    if (!ReadMessage(sock, &resp)) {
      fprintf(stderr, "[remotedb] Failed to read metadata setup response\n");
      return std::nullopt;
    }
    fprintf(stderr, "[remotedb] Metadata setup response type: 0x%04x\n", resp.type);
    if (resp.type != kMsgSuccess) {
      fprintf(stderr, "[remotedb] Metadata setup failed (type=0x%04x)\n", resp.type);
      return std::nullopt;
    }
    // Success response args[1] = items available count.
    if (resp.args.size() >= 2) {
      items_available = resp.args[1].uint_val;
    }
    fprintf(stderr, "[remotedb] Items available: %u\n", items_available);
  }

  if (items_available == 0) {
    fprintf(stderr, "[remotedb] No items available for track %u\n", track_id);
    return std::nullopt;
  }

  // Render menu (0x3000) to retrieve the items.
  // TypeScript sends: args=[descriptor, offset, count, 0, total, 0x0c]
  {
    uint32_t count = items_available;
    std::vector<FieldValue> args = {
        MakeUInt32(lookup),
        MakeUInt32(0),             // offset
        MakeUInt32(count),         // count
        MakeUInt32(0),             // unknown/unused
        MakeUInt32(count),         // total
        MakeUInt32(0x0c),          // sort type
    };
    auto msg = BuildMessage(txid++, kMsgRenderMenu, args);
    fprintf(stderr, "[remotedb] Sending render menu (count=%u, %zu bytes)...\n",
            count, msg.size());
    if (!sock.SendAll(msg)) {
      fprintf(stderr, "[remotedb] Failed to send render menu\n");
      return std::nullopt;
    }
  }

  // Read responses: expect MenuHeader, then MenuItem items, then MenuFooter.
  // First, read the MenuHeader.
  {
    ParsedMessage header;
    if (!ReadMessage(sock, &header)) {
      fprintf(stderr, "[remotedb] Failed to read menu header\n");
      return std::nullopt;
    }
    fprintf(stderr, "[remotedb] Got message type 0x%04x (expecting menu header 0x%04x)\n",
            header.type, kMsgMenuHeader);
  }

  TrackMetadata metadata;
  uint32_t items_read = 0;

  for (uint32_t i = 0; i < items_available; ++i) {
    ParsedMessage resp;
    if (!ReadMessage(sock, &resp)) {
      fprintf(stderr, "[remotedb] Failed to read menu item %u/%u\n",
              i, items_available);
      break;
    }

    if (resp.type == kMsgMenuFooter) {
      fprintf(stderr, "[remotedb] Got menu footer after %u items\n", items_read);
      break;
    }

    if (resp.type != kMsgMenuItem) {
      fprintf(stderr, "[remotedb] Unexpected message type 0x%04x while reading items\n",
              resp.type);
      continue;
    }

    items_read++;

    if (resp.args.size() < 12) {
      fprintf(stderr, "[remotedb] Menu item has only %zu args (expected 12)\n",
              resp.args.size());
      continue;
    }

    // Menu item layout (12 args):
    //   [0] parent_id  [1] main_id  [2] label1_len  [3] label1(string)
    //   [4] label2_len  [5] label2(string)  [6] item_type  [7] flags
    //   [8] artwork_id  [9] ?  [10] ?  [11] ?
    uint32_t item_type = resp.args[6].uint_val & 0xFFFF;  // CDJ-3000 compat
    const std::string& label1 = resp.args[3].str_val;
    uint32_t main_id = resp.args[1].uint_val;

    fprintf(stderr, "[remotedb] Item type=0x%04x label1=\"%s\"\n",
            item_type, label1.c_str());

    switch (item_type) {
      case kItemTrack:
        metadata.title = label1;
        metadata.artwork_id = resp.args[8].uint_val;
        break;
      case kItemArtist:
        metadata.artist = label1;
        break;
      case kItemAlbum:
        metadata.album = label1;
        break;
      case kItemGenre:
        metadata.genre = label1;
        break;
      case kItemKey:
        metadata.key = label1;
        break;
      case kItemDuration:
        metadata.duration_seconds = main_id;
        break;
      default:
        break;
    }
  }

  // Read the footer if we haven't already.
  if (items_read == items_available) {
    ParsedMessage footer;
    if (ReadMessage(sock, &footer)) {
      fprintf(stderr, "[remotedb] Final message type: 0x%04x\n", footer.type);
    }
  }

  if (metadata.title.empty()) {
    fprintf(stderr, "[remotedb] No title found in metadata\n");
    return std::nullopt;
  }

  fprintf(stderr, "[remotedb] Metadata result: title=\"%s\" artist=\"%s\"\n",
          metadata.title.c_str(), metadata.artist.c_str());
  return metadata;
}

std::vector<uint8_t> QueryArtwork(
    const std::string& device_ip,
    uint8_t device_number,
    uint32_t artwork_id,
    uint8_t track_slot,
    uint8_t track_type) {
  if (artwork_id == 0) return {};

  TcpSocket sock;
  uint32_t txid = 0;
  if (!ConnectAndSetup(device_ip, device_number, sock, txid))
    return {};

  // Artwork query (0x2003).
  // TypeScript sends: args=[fieldFromDescriptor(lookup), UInt32(artworkId)]
  uint32_t lookup = MakeLookupDescriptor(device_number, track_slot, track_type);
  {
    std::vector<FieldValue> args = {
        MakeUInt32(lookup),
        MakeUInt32(artwork_id),
    };
    auto msg = BuildMessage(txid++, kMsgSetupArtwork, args);
    fprintf(stderr, "[remotedb] Sending artwork query (id=%u, %zu bytes)...\n",
            artwork_id, msg.size());
    if (!sock.SendAll(msg)) {
      fprintf(stderr, "[remotedb] Failed to send artwork query\n");
      return {};
    }
  }

  // Read artwork response (type 0x4002).
  ParsedMessage resp;
  if (!ReadMessage(sock, &resp)) {
    fprintf(stderr, "[remotedb] Failed to read artwork response\n");
    return {};
  }
  fprintf(stderr, "[remotedb] Artwork response type: 0x%04x, args: %zu\n",
          resp.type, resp.args.size());

  if (resp.type != kMsgArtwork) {
    fprintf(stderr, "[remotedb] Expected artwork response (0x%04x), got 0x%04x\n",
            kMsgArtwork, resp.type);
    return {};
  }

  // Artwork data is in args[3] (binary field).
  if (resp.args.size() > 3 && resp.args[3].arg_type == kArgTypeBinary &&
      !resp.args[3].bin_val.empty()) {
    fprintf(stderr, "[remotedb] Got artwork: %zu bytes\n",
            resp.args[3].bin_val.size());
    return resp.args[3].bin_val;
  }

  // Fallback: look for any binary field.
  for (const auto& arg : resp.args) {
    if (arg.arg_type == kArgTypeBinary && !arg.bin_val.empty()) {
      fprintf(stderr, "[remotedb] Got artwork (fallback): %zu bytes\n",
              arg.bin_val.size());
      return arg.bin_val;
    }
  }

  fprintf(stderr, "[remotedb] No artwork data found in response\n");
  return {};
}

}  // namespace prolink
