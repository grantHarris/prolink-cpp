// Session lifecycle: every way a session can stop must join its threads, and Stop() must not wait
// out a sleep. These run real sessions in replay mode, which binds no fixed ports.
#include "prolink/test_hooks.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

namespace {

// A capture file in the library's format: per packet, a host-order uint64 timestamp in
// microseconds, a host-order uint32 length, then the bytes.
std::string WriteCapture(const std::string& name,
                         const std::vector<std::pair<uint64_t, std::vector<uint8_t>>>& packets) {
  const std::string path = testing::TempDir() + name;
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  for (const auto& [timestamp, bytes] : packets) {
    const uint32_t length = static_cast<uint32_t>(bytes.size());
    out.write(reinterpret_cast<const char*>(&timestamp), sizeof(timestamp));
    out.write(reinterpret_cast<const char*>(&length), sizeof(length));
    out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  }
  return path;
}

std::vector<uint8_t> Beat() {
  return prolink::test::BuildBeatPacket(2, "CDJ-3000", 12800, prolink::kNeutralPitch, 1, 468,
                                        1875);
}

prolink::Config ReplayConfig(const std::string& path) {
  prolink::Config config;
  config.replay_file = path;
  config.send_beats = config.send_status = config.send_announces = false;
  config.log_callback = [](const std::string&) {};
  return config;
}

// The replay loop stops the session by itself when the file ends. Destroying the session then
// must join its threads, not call std::terminate.
TEST(LifecycleDeathTest, TheEndOfAReplayDoesNotAbort) {
  const auto path = WriteCapture("prolink_end_of_replay.bin", {{1, Beat()}});
  EXPECT_EXIT(
      {
        {
          prolink::Session session{ReplayConfig(path)};
          if (!session.Start()) std::exit(2);
          std::this_thread::sleep_for(std::chrono::milliseconds(300));  // the file ends
        }
        std::exit(0);
      },
      testing::ExitedWithCode(0), "");
}

// A callback that stops its own session runs on a worker thread, which cannot join itself.
TEST(LifecycleDeathTest, StopFromACallbackDoesNotAbort) {
  const auto path = WriteCapture("prolink_stop_in_callback.bin", {{1, Beat()}, {2, Beat()}});
  EXPECT_EXIT(
      {
        {
          prolink::Session session{ReplayConfig(path)};
          session.SetBeatCallback([&](const prolink::BeatInfo&) { session.Stop(); });
          if (!session.Start()) std::exit(2);
          std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }
        std::exit(0);
      },
      testing::ExitedWithCode(0), "");
}

TEST(LifecycleTest, ASessionStartsAgainAfterItsReplayEnds) {
  const auto path = WriteCapture("prolink_restart.bin", {{1, Beat()}});
  std::atomic<int> beats{0};
  prolink::Session session{ReplayConfig(path)};
  session.SetBeatCallback([&](const prolink::BeatInfo&) { ++beats; });
  ASSERT_TRUE(session.Start());
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  ASSERT_TRUE(session.Start());  // the first replay ended; this one runs the file again
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  session.Stop();
  EXPECT_EQ(beats.load(), 2);
}

// Stop() must not wait out a sleep: here the replay waits 10 s before its second packet.
TEST(LifecycleTest, StopDoesNotWaitOutASleep) {
  const auto path =
      WriteCapture("prolink_long_gap.bin", {{1, Beat()}, {10'000'001, Beat()}});
  prolink::Session session{ReplayConfig(path)};
  ASSERT_TRUE(session.Start());
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  const auto before = std::chrono::steady_clock::now();
  session.Stop();
  const auto took = std::chrono::steady_clock::now() - before;
  EXPECT_LT(took, std::chrono::milliseconds(500));
}

}  // namespace

namespace {

// A log callback may call Stop(), even while Start() reports a configuration error. Start() must
// log the error, and must not hold its lock while it logs, or that Stop() waits on it forever.
TEST(LifecycleDeathTest, ALogCallbackThatStopsDoesNotDeadlockStart) {
  EXPECT_EXIT(
      {
        alarm(5);  // a deadlock ends in SIGALRM instead of hanging the test run
        prolink::Config config;
        config.status_interval_ms = 0;  // invalid: Start() logs an error
        prolink::Session* self = nullptr;
        bool logged = false;
        config.log_callback = [&](const std::string&) {
          logged = true;
          if (self) self->Stop();
        };
        prolink::Session session{config};
        self = &session;
        if (session.Start()) std::exit(2);
        if (!logged) std::exit(3);  // the failure must reach the log callback
        std::exit(0);
      },
      testing::ExitedWithCode(0), "");
}

// Two threads may call Stop() at once. Run under ThreadSanitizer to see a race on the thread
// handles; in a normal build it checks that both calls return.
TEST(LifecycleTest, ConcurrentStopsAreSafe) {
  const auto path = WriteCapture("prolink_concurrent_stop.bin", {{1, Beat()}, {10'000'001, Beat()}});
  prolink::Session session{ReplayConfig(path)};
  ASSERT_TRUE(session.Start());
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  std::thread a([&] { session.Stop(); });
  std::thread b([&] { session.Stop(); });
  a.join();
  b.join();
  SUCCEED();
}

}  // namespace

namespace {

std::vector<uint8_t> MasterStatus(uint8_t device) {
  return prolink::test::BuildStatusPacket(device, "CDJ-3000", 12000, prolink::kNeutralPitch, 10,
                                          1, /*is_master=*/true, /*is_synced=*/true,
                                          /*is_playing=*/true, 0xff);
}

// The receive thread logs "Master changed during handoff request". A log callback that calls Stop()
// then must not find a session lock held.
TEST(LifecycleDeathTest, ALogCallbackThatStopsDuringAMasterChangeDoesNotDeadlock) {
  const auto path = WriteCapture("prolink_master_change.bin",
                                 {{1, MasterStatus(2)}, {300'001, MasterStatus(3)}});
  EXPECT_EXIT(
      {
        alarm(5);
        prolink::Config config = ReplayConfig(path);
        prolink::Session* self = nullptr;
        config.log_callback = [&](const std::string& line) {
          if (self && line.find("Master changed") != std::string::npos) self->Stop();
        };
        prolink::Session session{config};
        self = &session;
        if (!session.Start()) std::exit(2);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));  // device 2 is master
        session.RequestMasterRole();  // ask device 2 (no address known: nothing is sent)
        std::this_thread::sleep_for(std::chrono::milliseconds(600));  // device 3 becomes master
        session.Stop();
        std::exit(0);
      },
      testing::ExitedWithCode(0), "");
}

// Every other callback is caught when it throws. A log callback that throws on a worker thread
// (here at the end of the replay) must not end the process.
TEST(LifecycleDeathTest, ALogCallbackThatThrowsOnAWorkerDoesNotAbort) {
  const auto path = WriteCapture("prolink_log_throws.bin", {{1, Beat()}});
  EXPECT_EXIT(
      {
        prolink::Config config = ReplayConfig(path);
        config.log_callback = [](const std::string&) { throw std::runtime_error("log full"); };
        prolink::Session session{config};
        if (!session.Start()) std::exit(2);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        session.Stop();
        std::exit(session.GetMetrics().callback_exceptions > 0 ? 0 : 3);
      },
      testing::ExitedWithCode(0), "");
}

// Start() from a callback cannot work: the worker would join itself, or wait for the lock that
// the owner's Stop() holds while it joins that worker. It must fail with an error, not throw.
TEST(LifecycleTest, StartFromACallbackFailsWithAnError) {
  const auto path = WriteCapture("prolink_start_in_callback.bin", {{1, Beat()}, {2, Beat()}});
  prolink::Session session{ReplayConfig(path)};
  std::atomic<int> outcome{0};  // 1 true, 2 false, 3 threw
  session.SetBeatCallback([&](const prolink::BeatInfo&) {
    if (outcome != 0) return;
    session.Stop();
    try {
      outcome = session.Start() ? 1 : 2;
    } catch (...) {
      outcome = 3;
    }
  });
  ASSERT_TRUE(session.Start());
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  session.Stop();
  EXPECT_EQ(outcome.load(), 2);
  EXPECT_NE(session.GetLastError().find("callback"), std::string::npos) << session.GetLastError();
}

TEST(LifecycleDeathTest, StartFromACallbackDuringOwnerStopDoesNotDeadlock) {
  const auto path = WriteCapture("prolink_start_vs_stop.bin", {{1, Beat()}});
  EXPECT_EXIT(
      {
        alarm(5);
        prolink::Session session{ReplayConfig(path)};
        std::atomic<bool> entered{false};
        session.SetBeatCallback([&](const prolink::BeatInfo&) {
          entered = true;
          std::this_thread::sleep_for(std::chrono::milliseconds(200));  // the owner stops
          session.Start();
        });
        if (!session.Start()) std::exit(2);
        while (!entered) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        session.Stop();
        std::exit(0);
      },
      testing::ExitedWithCode(0), "");
}

}  // namespace

namespace {

// A corrupt capture can hold a gap of thousands of years between two packets. Converting it to a
// sleep overflowed (undefined behaviour; the next packet sometimes came at once). The gap is now
// capped, so the next packet does not come within the test.
TEST(LifecycleTest, AHugeReplayGapIsCapped) {
  const auto path =
      WriteCapture("prolink_replay_overflow.bin", {{1, Beat()}, {1 + (1ull << 62), Beat()}});
  std::atomic<int> beats{0};
  prolink::Session session{ReplayConfig(path)};
  session.SetBeatCallback([&](const prolink::BeatInfo&) { ++beats; });
  ASSERT_TRUE(session.Start());
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  session.Stop();
  EXPECT_EQ(beats.load(), 1);
}

// The receive thread read the handoff target without the state lock while SetMaster() wrote it.
// Run under ThreadSanitizer.
TEST(LifecycleTest, TheHandoffTargetIsReadUnderTheStateLock) {
  prolink::Config config;
  config.send_beats = config.send_status = config.send_announces = false;
  prolink::Session session{config};
  std::atomic<bool> done{false};
  std::thread receiver([&] {
    const auto packet = MasterStatus(3);
    while (!done) prolink::test::InjectPacket(session, packet, "");
  });
  for (int i = 0; i < 20000; ++i) session.SetMaster((i & 1) != 0);
  done = true;
  receiver.join();
  SUCCEED();
}

}  // namespace
