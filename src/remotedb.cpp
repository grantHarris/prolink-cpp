#include "prolink/remotedb.h"

#include "remotedb_wire.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <limits>
#include <vector>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace prolink {

// ---------- Wire format (remotedb_wire.h) ----------

namespace detail {
namespace {

// Wire field encoding type bytes (leading byte of each serialized field).
constexpr uint8_t kFieldUInt8 = 0x0f;
constexpr uint8_t kFieldUInt16 = 0x10;
constexpr uint8_t kFieldUInt32 = 0x11;
constexpr uint8_t kFieldBinary = 0x14;
constexpr uint8_t kFieldString = 0x26;

constexpr uint32_t kRemoteDbMagic = 0x872349ae;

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

uint32_t ReadBe32(const uint8_t* data) {
  return (static_cast<uint32_t>(data[0]) << 24) | (static_cast<uint32_t>(data[1]) << 16) |
         (static_cast<uint32_t>(data[2]) << 8) | static_cast<uint32_t>(data[3]);
}

uint16_t ReadBe16(const uint8_t* data) {
  return static_cast<uint16_t>((data[0] << 8) | data[1]);
}

void WriteFieldUInt8(std::vector<uint8_t>& buf, uint8_t val) {
  buf.push_back(kFieldUInt8);
  buf.push_back(val);
}

void WriteFieldUInt16(std::vector<uint8_t>& buf, uint16_t val) {
  buf.push_back(kFieldUInt16);
  WriteBe16(buf, val);
}

void WriteFieldUInt32(std::vector<uint8_t>& buf, uint32_t val) {
  buf.push_back(kFieldUInt32);
  WriteBe32(buf, val);
}

void WriteFieldBinary(std::vector<uint8_t>& buf, const uint8_t* data, size_t len) {
  buf.push_back(kFieldBinary);
  WriteBe32(buf, static_cast<uint32_t>(len));
  buf.insert(buf.end(), data, data + len);
}

void AppendUtf8(std::string& out, uint32_t cp) {
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  } else {
    out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
  }
}

bool ReadTag(ByteSource& src, uint8_t expected, const char* what, std::string* error) {
  uint8_t tag = 0;
  if (!src.ReadExact(&tag, 1)) {
    *error = std::string("connection ended before the ") + what;
    return false;
  }
  if (tag != expected) {
    *error = std::string("unexpected field type for the ") + what;
    return false;
  }
  return true;
}

bool ReadFieldUInt32(ByteSource& src, uint32_t* out, const char* what, std::string* error) {
  uint8_t buf[4];
  if (!ReadTag(src, kFieldUInt32, what, error)) return false;
  if (!src.ReadExact(buf, 4)) {
    *error = std::string("connection ended in the ") + what;
    return false;
  }
  *out = ReadBe32(buf);
  return true;
}

// Reads at most this many bytes at a time into a field's buffer.
constexpr size_t kReadChunk = 64 * 1024;

// Takes `len` bytes from what is left of a message's kMaxMessageBytes; false when they do not fit.
bool TakeFromBudget(size_t len, size_t* budget, std::string* error) {
  if (len > *budget) {
    *error = "message too large: its fields pass " + std::to_string(kMaxMessageBytes) + " bytes";
    return false;
  }
  *budget -= len;
  return true;
}

// Reads `len` bytes into `out`, which grows as the bytes arrive: a length that the peer announces
// but does not send costs at most one chunk, not the whole length.
bool ReadPayload(ByteSource& src, size_t len, std::vector<uint8_t>* out) {
  out->clear();
  while (out->size() < len) {
    const size_t got = out->size();
    const size_t n = std::min(kReadChunk, len - got);
    if (out->capacity() < got + n) out->reserve(std::min(len, std::max(got * 2, got + n)));
    out->resize(got + n);
    if (!src.ReadExact(out->data() + got, n)) return false;
  }
  return true;
}

// The bytes of a binary field after its type byte: a length, then that many bytes.
bool ReadBinaryBody(ByteSource& src, std::vector<uint8_t>* out, std::string* error,
                    uint32_t max_bytes, size_t* budget) {
  uint8_t buf[4];
  if (!src.ReadExact(buf, 4)) {
    *error = "connection ended in a binary length";
    return false;
  }
  const uint32_t len = ReadBe32(buf);
  if (len > max_bytes) {
    *error = "binary field too large: " + std::to_string(len) + " bytes";
    return false;
  }
  if (!TakeFromBudget(len, budget, error)) return false;
  if (!ReadPayload(src, len, out)) {
    *error = "connection ended in a binary field";
    return false;
  }
  return true;
}

bool ReadArgField(ByteSource& src, FieldValue* out, std::string* error, size_t* budget) {
  uint8_t tag = 0;
  if (!src.ReadExact(&tag, 1)) {
    *error = "connection ended before an argument";
    return false;
  }
  uint8_t buf[4];
  switch (tag) {
    case kFieldUInt32:
      if (!src.ReadExact(buf, 4)) {
        *error = "connection ended in a number argument";
        return false;
      }
      out->arg_type = kArgTypeUInt32;
      out->uint_val = ReadBe32(buf);
      return true;
    case kFieldString: {
      if (!src.ReadExact(buf, 4)) {
        *error = "connection ended in a string length";
        return false;
      }
      const uint32_t chars = ReadBe32(buf);
      if (chars > kMaxStringChars) {
        *error = "string field too large: " + std::to_string(chars) + " characters";
        return false;
      }
      const size_t len = static_cast<size_t>(chars) * 2;
      if (!TakeFromBudget(len, budget, error)) return false;
      std::vector<uint8_t> bytes;
      if (!ReadPayload(src, len, &bytes)) {
        *error = "connection ended in a string";
        return false;
      }
      out->arg_type = kArgTypeString;
      out->str_val = DecodeUtf16Be(bytes.data(), bytes.size());
      return true;
    }
    case kFieldBinary:
      out->arg_type = kArgTypeBinary;
      return ReadBinaryBody(src, &out->bin_val, error, kMaxBinaryBytes, budget);
    default:
      *error = "unknown argument field type";
      return false;
  }
}

}  // namespace

FieldValue MakeUInt32(uint32_t val) {
  FieldValue f;
  f.arg_type = kArgTypeUInt32;
  f.uint_val = val;
  return f;
}

// Wire format (each item is a typed field with its type byte prefix):
//   UInt32 magic, UInt32 transaction id, UInt16 message type, UInt8 arg count,
//   Binary 12-byte arg type list, then the args.
std::vector<uint8_t> BuildMessage(uint32_t txid, uint16_t type,
                                  const std::vector<FieldValue>& args) {
  std::vector<uint8_t> msg;
  WriteFieldUInt32(msg, kRemoteDbMagic);
  WriteFieldUInt32(msg, txid);
  WriteFieldUInt16(msg, type);
  WriteFieldUInt8(msg, static_cast<uint8_t>(args.size()));
  uint8_t arg_types[kMaxArgs] = {};
  for (size_t i = 0; i < args.size() && i < kMaxArgs; ++i) arg_types[i] = args[i].arg_type;
  WriteFieldBinary(msg, arg_types, kMaxArgs);
  for (const auto& arg : args) {
    switch (arg.arg_type) {
      case kArgTypeUInt32:
        WriteFieldUInt32(msg, arg.uint_val);
        break;
      case kArgTypeBinary:
        WriteFieldBinary(msg, arg.bin_val.data(), arg.bin_val.size());
        break;
      default:
        break;  // no request sends a string
    }
  }
  return msg;
}

bool ReadMessage(ByteSource& src, ParsedMessage* out, std::string* error) {
  uint32_t magic = 0;
  if (!ReadFieldUInt32(src, &magic, "magic", error)) return false;
  if (magic != kRemoteDbMagic) {
    *error = "bad magic";
    return false;
  }
  if (!ReadFieldUInt32(src, &out->txid, "transaction id", error)) return false;

  uint8_t buf[2];
  if (!ReadTag(src, kFieldUInt16, "message type", error)) return false;
  if (!src.ReadExact(buf, 2)) {
    *error = "connection ended in the message type";
    return false;
  }
  out->type = ReadBe16(buf);

  uint8_t arg_count = 0;
  if (!ReadTag(src, kFieldUInt8, "argument count", error)) return false;
  if (!src.ReadExact(&arg_count, 1)) {
    *error = "connection ended in the argument count";
    return false;
  }
  if (arg_count > kMaxArgs) {
    *error = "too many arguments: " + std::to_string(arg_count);
    return false;
  }

  std::vector<uint8_t> arg_types;
  size_t list_budget = kMaxArgs;
  if (!ReadTag(src, kFieldBinary, "argument type list", error)) return false;
  if (!ReadBinaryBody(src, &arg_types, error, kMaxArgs, &list_budget)) return false;
  if (arg_types.size() != kMaxArgs) {
    *error = "an argument type list of " + std::to_string(arg_types.size()) + " bytes";
    return false;
  }

  size_t budget = kMaxMessageBytes;  // the strings and binaries of the arguments together

  out->args.assign(arg_count, FieldValue{});
  for (uint8_t i = 0; i < arg_count; ++i) {
    const uint8_t expected = arg_types[i];
    // Quirk: a binary arg after a UInt32 of 0 is empty and is not sent on the wire.
    if (expected == kArgTypeBinary && i > 0 && out->args[i - 1].arg_type == kArgTypeUInt32 &&
        out->args[i - 1].uint_val == 0) {
      out->args[i].arg_type = kArgTypeBinary;
      continue;
    }
    if (!ReadArgField(src, &out->args[i], error, &budget)) {
      *error = "argument " + std::to_string(i) + ": " + *error;
      return false;
    }
  }
  return true;
}

std::string DecodeUtf16Be(const uint8_t* data, size_t byte_len) {
  std::string out;
  const size_t units = byte_len / 2;
  for (size_t i = 0; i < units; ++i) {
    const uint32_t u = (static_cast<uint32_t>(data[i * 2]) << 8) | data[i * 2 + 1];
    if (u == 0) break;  // dbserver strings end with a NUL
    if (u >= 0xd800 && u <= 0xdbff && i + 1 < units) {
      const uint32_t lo = (static_cast<uint32_t>(data[i * 2 + 2]) << 8) | data[i * 2 + 3];
      if (lo >= 0xdc00 && lo <= 0xdfff) {
        AppendUtf8(out, 0x10000 + ((u - 0xd800) << 10) + (lo - 0xdc00));
        ++i;
        continue;
      }
    }
    AppendUtf8(out, (u >= 0xd800 && u <= 0xdfff) ? 0xfffd : u);
  }
  return out;
}

std::optional<uint16_t> MetadataRequestFor(uint8_t track_slot, uint8_t track_type) {
  // Slots: 1 CD, 2 SD, 3 USB, 4 rekordbox collection, 7 second USB; 9 and 14 are Beatport LINK
  // streams. Types: 1 rekordbox, 2 unanalyzed, 5 audio CD.
  const bool local = track_slot == 1 || track_slot == 2 || track_slot == 3 || track_slot == 4 ||
                     track_slot == 7;
  if (!local) return std::nullopt;
  if (track_type == 1) return 0x2002;
  if (track_type == 2 || track_type == 5) return 0x2202;
  return std::nullopt;
}

int WaitLimitMs(int timeout_ms) { return timeout_ms > 0 ? timeout_ms : kDefaultTimeoutMs; }

bool ConfigureNoSigPipe(int fd) {
#ifdef SO_NOSIGPIPE
  int on = 1;
  return setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on)) == 0;
#else
  (void)fd;  // Linux: SendAll passes MSG_NOSIGNAL instead
  return true;
#endif
}

bool SendAll(int fd, const uint8_t* data, size_t len) {
#ifdef MSG_NOSIGNAL
  constexpr int kFlags = MSG_NOSIGNAL;
#else
  constexpr int kFlags = 0;
#endif
  size_t sent = 0;
  while (sent < len) {
    const ssize_t n = ::send(fd, data + sent, len - sent, kFlags);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return false;
    sent += static_cast<size_t>(n);
  }
  return true;
}

bool ReadMetadataMenu(ByteSource& src, uint32_t available, uint32_t txid, TrackMetadata* out,
                      std::string* error) {
  constexpr uint16_t kMenuItem = 0x4101;
  constexpr uint16_t kMenuFooter = 0x4201;
  // Menu item types.
  constexpr uint32_t kItemTrack = 0x0004;
  constexpr uint32_t kItemArtist = 0x0007;
  constexpr uint32_t kItemAlbum = 0x0002;
  constexpr uint32_t kItemGenre = 0x0006;
  constexpr uint32_t kItemKey = 0x000f;
  constexpr uint32_t kItemDuration = 0x000b;

  bool any = false;
  ParsedMessage msg;
  for (uint32_t i = 0; i <= available; ++i) {  // the items, then the footer
    if (!ReadMessage(src, &msg, error)) break;  // keep what we have
    if (msg.txid != txid) {
      *error = "a menu message of another transaction (" + std::to_string(msg.txid) + ")";
      return false;
    }
    if (msg.type == kMenuFooter) break;
    if (i == available) {
      *error = msg.type == kMenuItem
                   ? "more items than the " + std::to_string(available) + " announced"
                   : "the menu did not end with a footer";
      return false;
    }
    if (msg.type != kMenuItem) {
      *error = "unexpected message in the menu";
      return false;
    }
    // Menu item: [1] main id, [3] label, [6] item type, [8] artwork id.
    if (msg.args.size() < 12) continue;
    const uint32_t item_type = msg.args[6].uint_val & 0xffff;  // CDJ-3000 sets high bits
    const std::string& label = msg.args[3].str_val;
    any = true;
    switch (item_type) {
      case kItemTrack:
        out->title = label;
        out->artwork_id = msg.args[8].uint_val;
        break;
      case kItemArtist:
        out->artist = label;
        break;
      case kItemAlbum:
        out->album = label;
        break;
      case kItemGenre:
        out->genre = label;
        break;
      case kItemKey:
        out->key = label;
        break;
      case kItemDuration:
        out->duration_seconds = msg.args[1].uint_val;
        break;
      default:
        break;
    }
  }
  if (!any && error->empty()) *error = "the menu had no items";
  return any;
}

}  // namespace detail

namespace {

using detail::FieldValue;
using detail::MakeUInt32;
using detail::ParsedMessage;

constexpr uint16_t kPortDiscoveryPort = 12523;

// Message types.
constexpr uint16_t kMsgIntroduction = 0x0000;
constexpr uint16_t kMsgSetupArtwork = 0x2003;
constexpr uint16_t kMsgRenderMenu = 0x3000;
constexpr uint16_t kMsgSuccess = 0x4000;
constexpr uint16_t kMsgMenuHeader = 0x4001;
constexpr uint16_t kMsgArtwork = 0x4002;

// "No results available" in a success reply's item count (a stale id, or the media was ejected).
constexpr uint32_t kNoResults = 0xffffffff;
// A metadata menu has about a dozen items; more than this is a reply we do not understand.
constexpr uint32_t kMaxMetadataItems = 64;

// A TCP socket that a child process does not inherit: a process that the host starts during a
// query would keep the player's dbserver session open. -1 with errno on failure.
int OpenTcpSocket() {
#ifdef SOCK_CLOEXEC
  return ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
#else
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd >= 0 && fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
    const int err = errno;
    ::close(fd);
    errno = err;
    return -1;
  }
  return fd;
#endif
}

using Clock = std::chrono::steady_clock;

// One query's limits: a deadline for the whole query and a limit for each wait. Made once at the
// start of each query, so the options' values of 0 or less are read in one place.
struct Limits {
  Clock::time_point deadline = Clock::time_point::max();
  int step_ms = detail::kDefaultTimeoutMs;

  static Limits From(const RemoteDbOptions& o) {
    Limits l;
    if (o.total_timeout_ms > 0) {
      l.deadline = Clock::now() + std::chrono::milliseconds(o.total_timeout_ms);
    }
    l.step_ms = detail::WaitLimitMs(o.timeout_ms);
    return l;
  }
};

// A non-blocking TCP socket whose every wait obeys the Limits.
class TcpSocket : public detail::ByteSource {
 public:
  explicit TcpSocket(const Limits& limits) : limits_(limits) {}
  ~TcpSocket() override { Close(); }
  TcpSocket(const TcpSocket&) = delete;
  TcpSocket& operator=(const TcpSocket&) = delete;

  // On failure returns false and says why in `error`.
  bool Connect(const std::string& ip, uint16_t port, std::string* error) {
    Close();
    wait_error_.clear();
    if (!WithinDeadline()) {
      *error = "connect: " + wait_error_;
      return false;
    }
    fd_ = OpenTcpSocket();
    if (fd_ < 0) return Fail("socket", error);
    if (!detail::ConfigureNoSigPipe(fd_)) return Fail("setsockopt", error);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) != 1) {
      Close();
      *error = "bad IP address " + ip;
      return false;
    }

    const int flags = fcntl(fd_, F_GETFL, 0);
    if (flags < 0 || fcntl(fd_, F_SETFL, flags | O_NONBLOCK) != 0) return Fail("fcntl", error);
    const int rc = ::connect(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    if (rc < 0 && errno != EINPROGRESS) return Fail("connect", error);
    if (rc < 0) {
      if (!Wait(POLLOUT)) {
        Close();
        *error = "connect: " + wait_error_;
        return false;
      }
      int err = 0;
      socklen_t errlen = sizeof(err);
      if (getsockopt(fd_, SOL_SOCKET, SO_ERROR, &err, &errlen) != 0) {
        return Fail("getsockopt", error);
      }
      if (err != 0) {
        errno = err;
        return Fail("connect", error);
      }
    }
    return true;
  }

  bool Send(const std::vector<uint8_t>& data) {
#ifdef MSG_NOSIGNAL
    constexpr int kFlags = MSG_NOSIGNAL;
#else
    constexpr int kFlags = 0;  // macOS: ConfigureNoSigPipe set SO_NOSIGPIPE
#endif
    size_t sent = 0;
    while (sent < data.size()) {
      if (!WithinDeadline()) return false;
      const ssize_t n = ::send(fd_, data.data() + sent, data.size() - sent, kFlags);
      if (n > 0) {
        sent += static_cast<size_t>(n);
      } else if (n < 0 && errno == EINTR) {
        continue;
      } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        if (!Wait(POLLOUT)) return false;
      } else {
        return false;
      }
    }
    return true;
  }

  bool ReadExact(uint8_t* out, size_t len) override {
    size_t got = 0;
    while (got < len) {
      if (!WithinDeadline()) return false;
      const ssize_t n = ::recv(fd_, out + got, len - got, 0);
      if (n > 0) {
        got += static_cast<size_t>(n);
      } else if (n < 0 && errno == EINTR) {
        continue;
      } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        if (!Wait(POLLIN)) return false;
      } else {
        return false;  // closed, or an error
      }
    }
    return true;
  }

  // Why the last send or read stopped on a limit ("timed out", "poll: ..."), or "".
  const std::string& wait_error() const { return wait_error_; }

 private:
  // False, with the reason in wait_error_, when the query's deadline has passed.
  bool WithinDeadline() {
    if (Clock::now() >= limits_.deadline) {
      wait_error_ = "timed out";
      return false;
    }
    return true;
  }

  // Waits until the socket is ready, at most the limit for each wait and the query's deadline.
  bool Wait(short events) {
    const auto end =
        std::min(Clock::now() + std::chrono::milliseconds(limits_.step_ms), limits_.deadline);
    for (;;) {
      const auto now = Clock::now();
      if (now >= end) {
        wait_error_ = "timed out";
        return false;
      }
      const long long left =
          std::chrono::duration_cast<std::chrono::milliseconds>(end - now).count() + 1;
      pollfd pfd{fd_, events, 0};
      const int rc =
          ::poll(&pfd, 1, static_cast<int>(std::min<long long>(left, std::numeric_limits<int>::max())));
      if (rc > 0) return true;
      if (rc < 0 && errno != EINTR) {
        wait_error_ = std::string("poll: ") + std::strerror(errno);
        return false;
      }
    }
  }

  bool Fail(const char* what, std::string* error) {
    *error = std::string(what) + ": " + std::strerror(errno);
    Close();
    return false;
  }

  void Close() {
    if (fd_ >= 0) {
      ::close(fd_);
      fd_ = -1;
    }
  }

  Limits limits_;
  int fd_ = -1;
  std::string wait_error_;
};

// What a failed send or read gives as the reason: the limit that stopped it, else `fallback`.
std::string WhyStopped(const TcpSocket& sock, const std::string& fallback) {
  return sock.wait_error().empty() ? fallback : sock.wait_error();
}

void Log(const RemoteDbOptions& options, const std::string& message) {
  if (options.log) options.log("[remotedb] " + message);
}

// Asks the player which port its dbserver listens on.
bool DiscoverPort(const std::string& ip, const Limits& limits, uint16_t* out_port,
                  std::string* error) {
  TcpSocket sock(limits);
  if (!sock.Connect(ip, kPortDiscoveryPort, error)) {
    *error = "port discovery: " + *error;
    return false;
  }
  // A 4-byte length (15), then "RemoteDBServer" with its NUL.
  static const char kName[] = "RemoteDBServer";
  std::vector<uint8_t> req = {0, 0, 0, sizeof(kName)};
  req.insert(req.end(), kName, kName + sizeof(kName));
  uint8_t resp[2];
  if (!sock.Send(req) || !sock.ReadExact(resp, 2)) {
    *error = "port discovery: " + WhyStopped(sock, "no reply");
    return false;
  }
  *out_port = static_cast<uint16_t>((resp[0] << 8) | resp[1]);
  if (*out_port == 0) {
    *error = "port discovery: the player has no dbserver";
    return false;
  }
  // A dbserver listens on an unprivileged port (1051 on the players we know); a reply that names
  // a system service (ssh, http) is not one.
  if (*out_port < 1024) {
    *error = "port discovery: the dbserver port " + std::to_string(*out_port) + " is not allowed";
    return false;
  }
  return true;
}

// Sends a request and reads its reply; the reply must carry the request's transaction id.
bool Exchange(TcpSocket& sock, uint32_t txid, uint16_t type, const std::vector<FieldValue>& args,
              ParsedMessage* reply, std::string* error) {
  if (!sock.Send(detail::BuildMessage(txid, type, args))) {
    *error = "send: " + WhyStopped(sock, "failed");
    return false;
  }
  if (!detail::ReadMessage(sock, reply, error)) {
    *error = WhyStopped(sock, *error);
    return false;
  }
  if (reply->txid != txid) {
    *error = "a reply of another transaction (" + std::to_string(reply->txid) + ")";
    return false;
  }
  return true;
}

bool ConnectAndSetup(const std::string& device_ip, uint8_t device_number, const Limits& limits,
                     TcpSocket& sock, std::string* error) {
  uint16_t port = 0;
  if (!DiscoverPort(device_ip, limits, &port, error)) return false;
  if (!sock.Connect(device_ip, port, error)) return false;

  // The greeting: a UInt32 field of 1, answered with the same.
  const std::vector<uint8_t> greeting = {0x11, 0, 0, 0, 1};
  uint8_t reply[5];
  if (!sock.Send(greeting) || !sock.ReadExact(reply, 5)) {
    *error = "greeting: " + WhyStopped(sock, "no reply");
    return false;
  }
  if (!std::equal(greeting.begin(), greeting.end(), reply)) {
    *error = "greeting refused";
    return false;
  }

  // The introduction names the device number we query as.
  constexpr uint32_t kIntroTxid = 0xfffffffe;
  ParsedMessage resp;
  if (!Exchange(sock, kIntroTxid, kMsgIntroduction, {MakeUInt32(device_number)}, &resp, error)) {
    *error = "introduction: " + *error;
    return false;
  }
  if (resp.type != kMsgSuccess) {
    *error = "introduction refused";
    return false;
  }
  return true;
}

// Lookup descriptor: [device_id, menu_target(0x01 main), slot, type].
uint32_t MakeLookupDescriptor(uint8_t device_id, uint8_t slot, uint8_t type) {
  return (static_cast<uint32_t>(device_id) << 24) | (0x01u << 16) |
         (static_cast<uint32_t>(slot) << 8) | static_cast<uint32_t>(type);
}

std::optional<TrackMetadata> QueryMetadata(const std::string& device_ip, uint8_t device_number,
                                           uint32_t track_id, uint8_t track_slot,
                                           uint8_t track_type, const RemoteDbOptions& options,
                                           std::string* error) {
  const auto request = detail::MetadataRequestFor(track_slot, track_type);
  if (track_id == 0 || !request) {
    *error = "no dbserver metadata for this track (slot " + std::to_string(track_slot) +
             ", type " + std::to_string(track_type) + ")";
    return std::nullopt;
  }
  const Limits limits = Limits::From(options);
  TcpSocket sock(limits);
  if (!ConnectAndSetup(device_ip, device_number, limits, sock, error)) return std::nullopt;

  const uint32_t lookup = MakeLookupDescriptor(device_number, track_slot, track_type);
  ParsedMessage resp;
  if (!Exchange(sock, 1, *request, {MakeUInt32(lookup), MakeUInt32(track_id)}, &resp, error)) {
    return std::nullopt;
  }
  if (resp.type != kMsgSuccess || resp.args.size() < 2) {
    *error = "metadata request refused";
    return std::nullopt;
  }
  // A success reply echoes the request type in args[0].
  if (resp.args[0].uint_val != *request) {
    *error = "the reply does not answer the metadata request";
    return std::nullopt;
  }
  const uint32_t available = resp.args[1].uint_val;
  if (available == 0 || available == kNoResults) {
    *error = "the player has no metadata for track " + std::to_string(track_id);
    return std::nullopt;
  }
  if (available > kMaxMetadataItems) {
    *error = "too many metadata items: " + std::to_string(available);
    return std::nullopt;
  }

  // Render the menu: [descriptor, offset, count, 0, total, 0x0c].
  constexpr uint32_t kMenuTxid = 2;
  if (!Exchange(sock, kMenuTxid, kMsgRenderMenu,
                {MakeUInt32(lookup), MakeUInt32(0), MakeUInt32(available), MakeUInt32(0),
                 MakeUInt32(available), MakeUInt32(0x0c)},
                &resp, error)) {
    return std::nullopt;
  }
  if (resp.type != kMsgMenuHeader) {
    *error = "the menu did not start with a header";
    return std::nullopt;
  }

  TrackMetadata metadata;
  if (!detail::ReadMetadataMenu(sock, available, kMenuTxid, &metadata, error)) {
    *error = "menu: " + WhyStopped(sock, *error);
    return std::nullopt;
  }
  return metadata;
}

std::vector<uint8_t> QueryArt(const std::string& device_ip, uint8_t device_number,
                              uint32_t artwork_id, uint8_t track_slot, uint8_t track_type,
                              const RemoteDbOptions& options, std::string* error) {
  if (artwork_id == 0) {
    *error = "no artwork id";
    return {};
  }
  const Limits limits = Limits::From(options);
  TcpSocket sock(limits);
  if (!ConnectAndSetup(device_ip, device_number, limits, sock, error)) return {};

  const uint32_t lookup = MakeLookupDescriptor(device_number, track_slot, track_type);
  ParsedMessage resp;
  if (!Exchange(sock, 1, kMsgSetupArtwork, {MakeUInt32(lookup), MakeUInt32(artwork_id)}, &resp,
                error)) {
    return {};
  }
  if (resp.type != kMsgArtwork) {
    *error = "artwork request refused";
    return {};
  }
  // The image is the binary in args[3].
  if (resp.args.size() > 3 && resp.args[3].arg_type == detail::kArgTypeBinary &&
      !resp.args[3].bin_val.empty()) {
    return std::move(resp.args[3].bin_val);
  }
  *error = "the reply had no image";
  return {};
}

}  // namespace

// ---------- Public API ----------

std::optional<uint8_t> QueryNumber(const std::vector<DeviceInfo>& devices) {
  for (uint8_t n = 1; n <= 6; ++n) {
    bool used = false;
    for (const auto& d : devices) used = used || d.device_number == n;
    if (!used) return n;
  }
  return std::nullopt;
}

std::optional<TrackMetadata> QueryTrackMetadata(const std::string& device_ip,
                                                uint8_t device_number, uint32_t track_id,
                                                uint8_t track_slot, uint8_t track_type,
                                                const RemoteDbOptions& options) {
  std::string error;
  auto metadata =
      QueryMetadata(device_ip, device_number, track_id, track_slot, track_type, options, &error);
  if (!metadata) Log(options, "metadata from " + device_ip + ": " + error);
  return metadata;
}

std::vector<uint8_t> QueryArtwork(const std::string& device_ip, uint8_t device_number,
                                  uint32_t artwork_id, uint8_t track_slot, uint8_t track_type,
                                  const RemoteDbOptions& options) {
  std::string error;
  auto art = QueryArt(device_ip, device_number, artwork_id, track_slot, track_type, options, &error);
  if (art.empty()) Log(options, "artwork from " + device_ip + ": " + error);
  return art;
}

}  // namespace prolink
