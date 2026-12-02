// Tests for beat clock alignment and timing.
#include "prolink/test_hooks.h"

#include <gtest/gtest.h>

TEST(BeatClockTest, CalculatesCorrectIntervals) {
  prolink::test::BeatClockTester clock(4);
  clock.SetTempo(120.0);
  clock.SetPlaying(false);

  const auto now = std::chrono::steady_clock::now();
  const auto snapshot = clock.Snapshot(now);
  EXPECT_NEAR(snapshot.beat_interval_ms, 500.0, 0.5);
  EXPECT_NEAR(snapshot.bar_interval_ms, 2000.0, 1.0);
}

TEST(BeatClockTest, AlignmentToBeatZeroBecomesOne) {
  prolink::test::BeatClockTester clock(4);
  const auto now = std::chrono::steady_clock::now();
  clock.AlignToBeatNumber(0, 0, now);

  const auto snapshot = clock.Snapshot(now);
  EXPECT_EQ(snapshot.beat, 1u);
  EXPECT_EQ(snapshot.beat_within_bar, 1);
}

TEST(BeatClockTest, PlayingAdvancesBeat) {
  prolink::test::BeatClockTester clock(4);
  clock.SetTempo(120.0);
  clock.SetPlaying(true);

  const auto start = std::chrono::steady_clock::now();
  clock.AlignToBeatNumber(1, 1, start);

  const auto later = start + std::chrono::milliseconds(500);
  const auto snapshot = clock.Snapshot(later);
  EXPECT_EQ(snapshot.beat, 2u);
  EXPECT_EQ(snapshot.beat_within_bar, 2);
}

TEST(BeatClockTest, AlignToBeatWithinBarWraps) {
  prolink::test::BeatClockTester clock(4);
  const auto now = std::chrono::steady_clock::now();
  clock.AlignToBeatNumber(1, 1, now);
  clock.AlignToBeatWithinBar(4, now);

  const auto snapshot = clock.Snapshot(now);
  EXPECT_EQ(snapshot.beat_within_bar, 4);
}

TEST(BeatClockTest, TempoZeroDefaultsTo120) {
  prolink::test::BeatClockTester clock(4);
  clock.SetTempo(0.0);
  clock.SetPlaying(false);

  const auto now = std::chrono::steady_clock::now();
  const auto snapshot = clock.Snapshot(now);
  EXPECT_NEAR(snapshot.tempo_bpm, 120.0, 0.1);
}

// A beat with no bar position (an unanalyzed track) still sets the phase: the clock counts on from
// the beat nearest to its arrival instead of free-running.
TEST(BeatClockTest, ABeatWithNoBarPositionStillSetsThePhase) {
  prolink::test::BeatClockTester clock(4);
  clock.SetTempo(120.0);  // 500 ms a beat
  clock.SetPlaying(true);
  const auto t0 = std::chrono::steady_clock::now();
  clock.AlignToBeatNumber(5, 1, t0);
  // The master's beat arrives 700 ms later: our clock was 200 ms behind.
  const auto t1 = t0 + std::chrono::milliseconds(700);
  clock.AlignToBeat(t1);
  // 350 ms after that beat we are still in it (beat 6). Free-running from t0 would say beat 7.
  const auto snapshot = clock.Snapshot(t1 + std::chrono::milliseconds(350));
  EXPECT_EQ(snapshot.beat, 6u);
  EXPECT_EQ(snapshot.beat_within_bar, 2);
}

namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;

// Pausing keeps the beat reached, and resuming goes on from it: the paused time is not played.
TEST(BeatClockTest, PauseKeepsTheBeatAndResumeGoesOnFromIt) {
  prolink::test::BeatClockTester clock(4);
  const auto t0 = std::chrono::steady_clock::now();
  clock.SetTempo(120.0, t0);
  clock.SetPlaying(true, t0);
  clock.AlignToBeatNumber(1, 1, t0);
  ASSERT_EQ(clock.Snapshot(t0 + seconds(10)).beat, 21u);
  clock.SetPlaying(false, t0 + seconds(10));
  EXPECT_EQ(clock.Snapshot(t0 + seconds(15)).beat, 21u);
  clock.SetPlaying(true, t0 + seconds(20));
  EXPECT_EQ(clock.Snapshot(t0 + seconds(20)).beat, 21u);
  EXPECT_EQ(clock.Snapshot(t0 + seconds(20) + milliseconds(500)).beat, 22u);
}

// A tempo change keeps the beat count and the phase in the current beat. Before, all the time
// since the anchor was divided by the new interval: slowing down moved the beat number back.
TEST(BeatClockTest, ATempoChangeKeepsTheBeatCountAndPhase) {
  prolink::test::BeatClockTester clock(4);
  const auto t0 = std::chrono::steady_clock::now();
  clock.SetTempo(120.0, t0);
  clock.SetPlaying(true, t0);
  clock.AlignToBeatNumber(1, 1, t0);
  const auto t1 = t0 + seconds(60) + milliseconds(250);  // half way through beat 121
  ASSERT_EQ(clock.Snapshot(t1).beat, 121u);
  clock.SetTempo(60.0, t1);  // 1 s a beat: half a beat is now 500 ms
  EXPECT_EQ(clock.Snapshot(t1).beat, 121u);
  EXPECT_EQ(clock.Snapshot(t1 + milliseconds(490)).beat, 121u);
  EXPECT_EQ(clock.Snapshot(t1 + milliseconds(510)).beat, 122u);
}

// A bar position from the master moves the bar, not the beat count: 10 s after the anchor, the
// clock stays near beat 21.
TEST(BeatClockTest, ABarPositionKeepsTheBeatsThatHavePassed) {
  prolink::test::BeatClockTester clock(4);
  const auto t0 = std::chrono::steady_clock::now();
  clock.SetTempo(120.0, t0);
  clock.SetPlaying(true, t0);
  clock.AlignToBeatNumber(1, 1, t0);
  clock.AlignToBeatWithinBar(2, t0 + seconds(10));
  const auto snapshot = clock.Snapshot(t0 + seconds(10));
  EXPECT_EQ(snapshot.beat, 21u);
  EXPECT_EQ(snapshot.beat_within_bar, 2);
  EXPECT_EQ(clock.Snapshot(t0 + seconds(10) + milliseconds(500)).beat_within_bar, 3);
}

// A beat grid need not start on a downbeat, so the bar position given with a beat number is kept.
TEST(BeatClockTest, TheGivenBarPositionIsKept) {
  prolink::test::BeatClockTester clock(4);
  const auto t0 = std::chrono::steady_clock::now();
  clock.SetTempo(120.0, t0);
  clock.SetPlaying(true, t0);
  clock.AlignToBeatNumber(10, 1, t0);
  EXPECT_EQ(clock.Snapshot(t0).beat_within_bar, 1);
  EXPECT_EQ(clock.Snapshot(t0 + milliseconds(500)).beat_within_bar, 2);
  EXPECT_EQ(clock.Snapshot(t0 + milliseconds(1500)).beat_within_bar, 4);
  EXPECT_EQ(clock.Snapshot(t0 + milliseconds(2000)).beat_within_bar, 1);
}

}  // namespace
