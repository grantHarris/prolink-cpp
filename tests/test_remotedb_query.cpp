// Tests for the remotedb queries against a fake player on the loopback interface. Port discovery
// is fixed at TCP 12523, so the fake player listens on 127.0.0.1:12523, and a test skips when
// that port is in use.
#include "../src/remotedb_wire.h"
#include "prolink/remotedb.h"

#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <thread>

namespace prolink {
namespace {

using detail::BuildMessage;
using detail::MakeUInt32;
using detail::ParsedMessage;

constexpr uint16_t kDiscoveryPort = 12523;

// A listening socket on 127.0.0.1:`want` (0: any port), close-on-exec; -1 when the port is in use.
int ListenOn(uint16_t want, uint16_t* port) {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return -1;
  fcntl(fd, F_SETFD, FD_CLOEXEC);
  int on = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = htons(want);
  if (::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(fd, 4) != 0) {
    ::close(fd);
    return -1;
  }
  socklen_t len = sizeof a;
  getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len);
  *port = ntohs(a.sin_port);
  return fd;
}

class FdSource : public detail::ByteSource {
 public:
  explicit FdSource(int fd) : fd_(fd) {}
  bool ReadExact(uint8_t* out, size_t len) override {
    size_t got = 0;
    while (got < len) {
      const ssize_t n = ::recv(fd_, out + got, len - got, 0);
      if (n <= 0) return false;
      got += static_cast<size_t>(n);
    }
    return true;
  }

 private:
  int fd_;
};

// The FD flags of each socket of this process whose peer is the loopback port `port`.
std::vector<int> FdFlagsOfSocketsTo(uint16_t port) {
  std::vector<int> out;
  for (int fd = 0; fd < 1024; ++fd) {
    sockaddr_in a{};
    socklen_t len = sizeof a;
    if (getpeername(fd, reinterpret_cast<sockaddr*>(&a), &len) != 0) continue;
    if (a.sin_family != AF_INET || ntohs(a.sin_port) != port) continue;
    out.push_back(fcntl(fd, F_GETFD));
  }
  return out;
}

using Respond = std::function<std::vector<uint8_t>(const ParsedMessage&)>;

struct PlayerConfig {
  Respond respond;              // the answer to each request; empty: say nothing (a stall)
  uint16_t port_reply = 0;      // what port discovery answers; 0: the dbserver's own port
  int trickle_ms = 0;           // > 0: send each reply one byte at a time, this far apart
  bool stall_discovery = false;  // accept the discovery connection and say nothing
  std::function<void()> on_discovery;  // runs when the discovery request has arrived
};

// A player for one query: port discovery on 127.0.0.1:12523, then a dbserver on a free port.
class FakePlayer {
 public:
  explicit FakePlayer(PlayerConfig config) : config_(std::move(config)) {
    uint16_t ignored = 0;
    discovery_fd_ = ListenOn(kDiscoveryPort, &ignored);
    if (discovery_fd_ < 0) return;
    db_fd_ = ListenOn(0, &db_port_);
    if (config_.port_reply == 0) config_.port_reply = db_port_;
    thread_ = std::thread([this] { Run(); });
  }
  explicit FakePlayer(Respond respond) : FakePlayer(Config(std::move(respond))) {}
  FakePlayer(const FakePlayer&) = delete;
  FakePlayer& operator=(const FakePlayer&) = delete;
  ~FakePlayer() {
    stop_ = true;
    {
      std::lock_guard l(mu_);
      for (int fd : open_) ::shutdown(fd, SHUT_RDWR);
    }
    if (thread_.joinable()) thread_.join();
    if (discovery_fd_ >= 0) ::close(discovery_fd_);
    if (db_fd_ >= 0) ::close(db_fd_);
  }
  static PlayerConfig Config(Respond respond) {
    PlayerConfig config;
    config.respond = std::move(respond);
    return config;
  }
  // False when 127.0.0.1:12523 is in use: the test skips.
  bool ok() const { return discovery_fd_ >= 0 && db_fd_ >= 0; }
  uint16_t db_port() const { return db_port_; }
  std::vector<ParsedMessage> requests() {
    std::lock_guard l(mu_);
    return requests_;
  }

 private:
  int Accept(int fd) {
    while (!stop_) {
      pollfd p{fd, POLLIN, 0};
      if (::poll(&p, 1, 50) > 0) {
        const int c = ::accept(fd, nullptr, nullptr);
        if (c < 0) return -1;
        fcntl(c, F_SETFD, FD_CLOEXEC);
        detail::ConfigureNoSigPipe(c);
        std::lock_guard l(mu_);
        open_.push_back(c);
        return c;
      }
    }
    return -1;
  }
  bool SendReply(int c, const std::vector<uint8_t>& out) {
    if (config_.trickle_ms <= 0) return detail::SendAll(c, out.data(), out.size());
    for (uint8_t b : out) {
      if (stop_ || !detail::SendAll(c, &b, 1)) return false;
      // fixed-sleep: the slow sending is what the test is about
      std::this_thread::sleep_for(std::chrono::milliseconds(config_.trickle_ms));
    }
    return true;
  }
  void WaitForStop() {
    while (!stop_) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  void Run() {
    const int d = Accept(discovery_fd_);
    if (d < 0) return;
    uint8_t req[19];
    FdSource ds(d);
    if (ds.ReadExact(req, sizeof req)) {
      if (config_.on_discovery) config_.on_discovery();
      if (config_.stall_discovery) {
        WaitForStop();
        return;
      }
      const uint8_t reply[2] = {static_cast<uint8_t>(config_.port_reply >> 8),
                                static_cast<uint8_t>(config_.port_reply)};
      detail::SendAll(d, reply, 2);
    }
    const int c = Accept(db_fd_);
    if (c < 0) return;
    FdSource src(c);
    uint8_t greeting[5];
    if (!src.ReadExact(greeting, 5)) return;
    if (!SendReply(c, std::vector<uint8_t>(greeting, greeting + 5))) return;
    while (!stop_) {
      pollfd p{c, POLLIN, 0};
      if (::poll(&p, 1, 50) <= 0) continue;
      ParsedMessage m;
      std::string error;
      if (!detail::ReadMessage(src, &m, &error)) break;
      {
        std::lock_guard l(mu_);
        requests_.push_back(m);
      }
      const auto out = config_.respond(m);
      if (!out.empty() && !SendReply(c, out)) break;
    }
  }

  PlayerConfig config_;
  int discovery_fd_ = -1, db_fd_ = -1;
  uint16_t db_port_ = 0;
  std::atomic<bool> stop_{false};
  std::mutex mu_;
  std::vector<int> open_;  // accepted sockets, closed by the destructor
  std::vector<ParsedMessage> requests_;
  std::thread thread_;
};

#define SKIP_UNLESS_LISTENING(player) \
  if (!(player).ok()) GTEST_SKIP() << "127.0.0.1:12523 is in use"

// A string field by hand (BuildMessage writes no strings).
void PutString(std::vector<uint8_t>& m, const std::string& ascii) {
  const uint32_t n = static_cast<uint32_t>(ascii.size() + 1);
  m.push_back(0x26);
  for (int i = 3; i >= 0; --i) m.push_back(static_cast<uint8_t>(n >> (8 * i)));
  for (char c : ascii) {
    m.push_back(0);
    m.push_back(static_cast<uint8_t>(c));
  }
  m.push_back(0);
  m.push_back(0);
}

void PutU32(std::vector<uint8_t>& m, uint32_t v) {
  m.push_back(0x11);
  for (int i = 3; i >= 0; --i) m.push_back(static_cast<uint8_t>(v >> (8 * i)));
}

// A menu item (0x4101) with 12 args: [3] label (string), [5] "" (string), [6] item type.
std::vector<uint8_t> Item(uint32_t txid, uint32_t type, const std::string& label, uint32_t id = 0) {
  std::vector<uint8_t> m;
  PutU32(m, 0x872349ae);
  PutU32(m, txid);
  m.insert(m.end(), {0x10, 0x41, 0x01, 0x0f, 12, 0x14, 0, 0, 0, 12});
  const uint8_t types[12] = {6, 6, 6, 2, 6, 2, 6, 6, 6, 6, 6, 6};
  m.insert(m.end(), types, types + 12);
  PutU32(m, 0);
  PutU32(m, id);
  PutU32(m, static_cast<uint32_t>(label.size() + 1));
  PutString(m, label);
  PutU32(m, 1);
  PutString(m, "");
  PutU32(m, type);
  for (int i = 0; i < 5; ++i) PutU32(m, 0);
  return m;
}

std::vector<uint8_t> Cat(std::initializer_list<std::vector<uint8_t>> parts) {
  std::vector<uint8_t> out;
  for (const auto& p : parts) out.insert(out.end(), p.begin(), p.end());
  return out;
}

// A player with one rekordbox track: the introduction, the metadata request, the menu.
Respond Player() {
  return [](const ParsedMessage& m) -> std::vector<uint8_t> {
    if (m.type == 0x0000) return BuildMessage(m.txid, 0x4000, {MakeUInt32(0), MakeUInt32(0)});
    if (m.type == 0x2002) return BuildMessage(m.txid, 0x4000, {MakeUInt32(0x2002), MakeUInt32(2)});
    if (m.type == 0x3000) {
      return Cat({BuildMessage(m.txid, 0x4001, {}), Item(m.txid, 0x04, "Windowlicker", 7),
                  Item(m.txid, 0x07, "Aphex Twin"), BuildMessage(m.txid, 0x4201, {})});
    }
    return {};
  };
}

// A player that answers like Player(), with some replies changed by `change` (empty: no change).
Respond PlayerExcept(Respond change) {
  auto normal = Player();
  return [normal, change](const ParsedMessage& m) {
    auto out = change(m);
    return out.empty() ? normal(m) : out;
  };
}

RemoteDbOptions Options(std::string* log) {
  RemoteDbOptions o;
  o.timeout_ms = 2000;
  o.log = [log](const std::string& line) { *log = line; };
  return o;
}

TEST(RemoteDbQuery, AHealthyPlayerGivesTheMetadata) {
  FakePlayer player(Player());
  SKIP_UNLESS_LISTENING(player);
  std::string log;
  const auto md = QueryTrackMetadata("127.0.0.1", 1, 42, 3, 1, Options(&log));
  ASSERT_TRUE(md) << log;
  EXPECT_EQ(md->title, "Windowlicker");
  EXPECT_EQ(md->artist, "Aphex Twin");
}

// A child process that the host starts during a query must not inherit the connection: it would
// keep the player's session open after the query closes its socket.
TEST(RemoteDbQuery, EverySocketIsCloseOnExec) {
  std::vector<int> discovery_flags, db_flags;
  std::atomic<uint16_t> db_port{0};
  PlayerConfig config;
  config.on_discovery = [&] { discovery_flags = FdFlagsOfSocketsTo(kDiscoveryPort); };
  config.respond = [&, normal = Player()](const ParsedMessage& m) {
    if (m.type == 0x2002) db_flags = FdFlagsOfSocketsTo(db_port);
    return normal(m);
  };
  FakePlayer player(std::move(config));
  SKIP_UNLESS_LISTENING(player);
  db_port = player.db_port();
  std::string log;
  ASSERT_TRUE(QueryTrackMetadata("127.0.0.1", 1, 42, 3, 1, Options(&log))) << log;
  ASSERT_EQ(discovery_flags.size(), 1u);
  ASSERT_EQ(db_flags.size(), 1u);
  EXPECT_TRUE(discovery_flags[0] & FD_CLOEXEC) << "the port discovery socket";
  EXPECT_TRUE(db_flags[0] & FD_CLOEXEC) << "the dbserver socket";
}

// Port discovery must not send the client to a privileged port (22, 80, ...) of the player.
TEST(RemoteDbQuery, APrivilegedDbserverPortIsRefused) {
  PlayerConfig config;
  config.respond = Player();
  config.port_reply = 1000;  // nothing listens there; binding it needs root
  FakePlayer player(std::move(config));
  SKIP_UNLESS_LISTENING(player);
  std::string log;
  EXPECT_FALSE(QueryTrackMetadata("127.0.0.1", 1, 42, 3, 1, Options(&log)));
  EXPECT_NE(log.find("port 1000 is not allowed"), std::string::npos) << log;
}

// Each reply must carry its request's transaction id: a stale, interleaved or spoofed reply of
// another transaction must not fill in the track.
TEST(RemoteDbQuery, AReplyOfAnotherTransactionIsRefused) {
  FakePlayer player(PlayerExcept([](const ParsedMessage& m) -> std::vector<uint8_t> {
    if (m.type != 0x2002) return {};
    return BuildMessage(m.txid + 0x1000, 0x4000, {MakeUInt32(0x2002), MakeUInt32(2)});
  }));
  SKIP_UNLESS_LISTENING(player);
  std::string log;
  EXPECT_FALSE(QueryTrackMetadata("127.0.0.1", 1, 42, 3, 1, Options(&log)));
  EXPECT_NE(log.find("another transaction"), std::string::npos) << log;
}

TEST(RemoteDbQuery, AnIntroductionReplyOfAnotherTransactionIsRefused) {
  FakePlayer player(PlayerExcept([](const ParsedMessage& m) -> std::vector<uint8_t> {
    if (m.type != 0x0000) return {};
    return BuildMessage(1, 0x4000, {MakeUInt32(0), MakeUInt32(0)});
  }));
  SKIP_UNLESS_LISTENING(player);
  std::string log;
  EXPECT_FALSE(QueryTrackMetadata("127.0.0.1", 1, 42, 3, 1, Options(&log)));
  EXPECT_NE(log.find("introduction"), std::string::npos) << log;
}

TEST(RemoteDbQuery, MenuItemsOfAnotherTransactionAreRefused) {
  FakePlayer player(PlayerExcept([](const ParsedMessage& m) -> std::vector<uint8_t> {
    if (m.type != 0x3000) return {};
    const uint32_t other = m.txid + 0x1000;
    return Cat({BuildMessage(m.txid, 0x4001, {}), Item(other, 0x04, "Windowlicker"),
                Item(other, 0x07, "Aphex Twin"), BuildMessage(other, 0x4201, {})});
  }));
  SKIP_UNLESS_LISTENING(player);
  std::string log;
  EXPECT_FALSE(QueryTrackMetadata("127.0.0.1", 1, 42, 3, 1, Options(&log)));
  EXPECT_NE(log.find("another transaction"), std::string::npos) << log;
}

// A success reply to the metadata request echoes the request type in args[0].
TEST(RemoteDbQuery, AReplyThatEchoesAnotherRequestIsRefused) {
  FakePlayer player(PlayerExcept([](const ParsedMessage& m) -> std::vector<uint8_t> {
    if (m.type != 0x2002) return {};
    return BuildMessage(m.txid, 0x4000, {MakeUInt32(0x2202), MakeUInt32(2)});
  }));
  SKIP_UNLESS_LISTENING(player);
  std::string log;
  EXPECT_FALSE(QueryTrackMetadata("127.0.0.1", 1, 42, 3, 1, Options(&log)));
  EXPECT_NE(log.find("does not answer"), std::string::npos) << log;
}

double SecondsSince(std::chrono::steady_clock::time_point t0) {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

TEST(RemoteDbQuery, TheDefaultOverallLimitIs30Seconds) {
  EXPECT_EQ(RemoteDbOptions{}.total_timeout_ms, 30000);
}

// A player that sends one byte before each read limit ends would hold the query for one limit per
// byte; the overall limit stops it.
TEST(RemoteDbQuery, OneDeadlineBoundsATrickledReply) {
  PlayerConfig config;
  config.respond = Player();
  config.trickle_ms = 100;
  FakePlayer player(std::move(config));
  SKIP_UNLESS_LISTENING(player);
  std::string log;
  auto o = Options(&log);
  o.timeout_ms = 400;
  o.total_timeout_ms = 1000;
  const auto t0 = std::chrono::steady_clock::now();
  EXPECT_FALSE(QueryTrackMetadata("127.0.0.1", 1, 42, 3, 1, o));
  const double s = SecondsSince(t0);
  EXPECT_GE(s, 0.9);
  EXPECT_LT(s, 1.6);
  EXPECT_NE(log.find("timed out"), std::string::npos) << log;
}

TEST(RemoteDbQuery, OneDeadlineCoversPortDiscovery) {
  PlayerConfig config;
  config.respond = Player();
  config.stall_discovery = true;
  FakePlayer player(std::move(config));
  SKIP_UNLESS_LISTENING(player);
  std::string log;
  auto o = Options(&log);
  o.timeout_ms = 5000;
  o.total_timeout_ms = 300;
  const auto t0 = std::chrono::steady_clock::now();
  EXPECT_FALSE(QueryTrackMetadata("127.0.0.1", 1, 42, 3, 1, o));
  EXPECT_LT(SecondsSince(t0), 1.5);
  EXPECT_NE(log.find("port discovery: timed out"), std::string::npos) << log;
}

// 0 or less: no overall limit. Each wait still has timeout_ms.
TEST(RemoteDbQuery, NoOverallLimitWhenTheTotalIsZero) {
  PlayerConfig config;
  config.respond = [](const ParsedMessage& m) -> std::vector<uint8_t> {
    if (m.type == 0x0000) return BuildMessage(m.txid, 0x4000, {MakeUInt32(0), MakeUInt32(0)});
    return BuildMessage(m.txid, 0x4000, {MakeUInt32(0x2002), MakeUInt32(0xffffffff)});  // none
  };
  config.trickle_ms = 15;  // 89 bytes in all: about 1.3 s
  FakePlayer player(std::move(config));
  SKIP_UNLESS_LISTENING(player);
  std::string log;
  auto o = Options(&log);
  o.timeout_ms = 400;
  o.total_timeout_ms = 0;
  EXPECT_FALSE(QueryTrackMetadata("127.0.0.1", 1, 42, 3, 1, o));
  EXPECT_NE(log.find("has no metadata"), std::string::npos) << log;
}

TEST(RemoteDbQuery, ANegativeTotalIsNoOverallLimit) {
  FakePlayer player(Player());
  SKIP_UNLESS_LISTENING(player);
  std::string log;
  auto o = Options(&log);
  o.total_timeout_ms = -1;
  EXPECT_TRUE(QueryTrackMetadata("127.0.0.1", 1, 42, 3, 1, o)) << log;
}

// timeout_ms of 0 or less is the default, 10000 ms: not "no time at all", and not "no limit".
TEST(RemoteDbQuery, ATimeoutOfZeroOrLessStillReadsAHealthyPlayer) {
  for (int timeout_ms : {0, -1}) {
    FakePlayer player(Player());
    SKIP_UNLESS_LISTENING(player);
    std::string log;
    auto o = Options(&log);
    o.timeout_ms = timeout_ms;
    EXPECT_TRUE(QueryTrackMetadata("127.0.0.1", 1, 42, 3, 1, o)) << "timeout_ms " << timeout_ms
                                                                 << ": " << log;
  }
}

}  // namespace
}  // namespace prolink
