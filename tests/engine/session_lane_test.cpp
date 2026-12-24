// SPDX-License-Identifier: GPL-3.0-or-later
//
// The session's scheduler for one track (session_lane.hpp) and how requests
// and state pass between the threads (session_control.hpp), without an
// engine. Boundaries are worked out here from the definitions
// (docs/design/04-transport-and-musical-time.md, "Quantisation grids";
// docs/design/05-session-workflow.md), not with the engine's code.

#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/session_control.hpp"
#include "lina/engine/internal/session_lane.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <thread>
#include <vector>

using namespace lina::engine::internal;
using namespace lina::model;

namespace {

__extension__ using Wide = __int128;

/// The frame nearest to a tick at 48 kHz and `hundredths` of a beat per
/// minute, the later one on a tie.
std::int64_t frameAt(std::int64_t ticks, std::int32_t hundredths = 12'000) {
  const Wide unit = Wide{63} * hundredths;
  return static_cast<std::int64_t>(((Wide{ticks} * 25 * 48'000 * 2) + unit) /
                                   (2 * unit));
}

/// The first boundary of a `grid`-tick grid whose frame is `frame` or later.
std::int64_t boundaryFrom(std::int64_t frame, std::int64_t grid,
                          std::int32_t hundredths = 12'000) {
  std::int64_t tick = 0;
  while (frameAt(tick, hundredths) < frame) {
    tick += grid;
  }
  return tick;
}

constexpr std::int64_t quarter = 24'000;
constexpr std::int64_t barTicks = 4 * ticksPerQuarter;
constexpr std::int64_t bar = 4 * quarter;

const ClipId clipA{11};
const ClipId clipB{12};
const ClipId shortClip{13};

/// Plays blocks through a lane and keeps the plan as one timeline, with
/// segments that follow on merged.
class Run {
public:
  explicit Run(int blockSize = 512) : blockSize_(blockSize) {
    clips_ = {
        {
            .clip = clipA,
            .timing = {.introTicks = barTicks, .cycleTicks = barTicks},
            .slot = SlotId{1},
        },
        {
            .clip = clipB,
            .timing = {.introTicks = 2 * barTicks, .cycleTicks = barTicks},
            .slot = SlotId{2},
        },
        {
            .clip = shortClip,
            .timing = {.introTicks = barTicks / 2, .cycleTicks = 0},
            .slot = SlotId{3},
        },
    };
  }

  void post(LaneAction action, ClipId clip = ClipId(),
            std::int64_t grid = barTicks, bool forNextStart = false) {
    intent_ = LaneIntent{
        .serial = ++serial_,
        .action = action,
        .clip = clip,
        .gridTicks = grid,
        .forNextStart = forNextStart,
    };
  }

  /// Plays from `frame` (starting the transport there) or on.
  void start(std::int64_t frame) {
    frame_ = frame;
    starting_ = true;
  }

  void playUntil(std::int64_t until) {
    while (frame_ < until) {
      const std::int64_t length =
          std::min<std::int64_t>(blockSize_, until - frame_);
      const LanePlan &plan = lane_.advance(intent_ ? &*intent_ : nullptr,
                                           {
                                               .start = frame_,
                                               .length = length,
                                               .playing = true,
                                               .starting = starting_,
                                               .armed = false,
                                               .arrangementRecord = false,
                                               .startTick = std::nullopt,
                                           },
                                           time_, clips_);
      starting_ = false;
      REQUIRE(plan.playing);
      std::int64_t covered = frame_;
      for (const LaneSegment &segment : plan.view()) {
        REQUIRE(segment.from == covered);
        REQUIRE(segment.to > segment.from);
        covered = segment.to;
        append(segment);
      }
      REQUIRE(covered == frame_ + length);
      frame_ += length;
    }
  }

  /// Blocks of a stopped transport.
  void stoppedBlocks(int count) {
    for (int block = 0; block < count; ++block) {
      const LanePlan &plan = lane_.advance(intent_ ? &*intent_ : nullptr,
                                           {
                                               .start = frame_,
                                               .length = blockSize_,
                                               .playing = false,
                                               .starting = false,
                                               .armed = false,
                                               .arrangementRecord = false,
                                               .startTick = std::nullopt,
                                           },
                                           time_, clips_);
      REQUIRE(!plan.playing);
      REQUIRE(plan.count == 1);
      CHECK(plan.segments.at(0).source == LaneSource::Silence);
    }
  }

  void setTime(const TimeMap &time) { time_ = time; }
  void setFrame(std::int64_t frame) { frame_ = frame; }
  void removeClip(ClipId clip) {
    std::erase_if(clips_, [&](const SlotClipTiming &entry) {
      return entry.clip == clip;
    });
  }
  void moveClip(ClipId clip, SlotId slot) {
    for (SlotClipTiming &entry : clips_) {
      if (entry.clip == clip) {
        entry.slot = slot;
      }
    }
  }

  [[nodiscard]] const std::vector<LaneSegment> &timeline() const {
    return timeline_;
  }
  [[nodiscard]] LaneState state() const { return lane_.state(); }
  [[nodiscard]] std::int64_t frame() const { return frame_; }
  void forget() { timeline_.clear(); }

private:
  void append(const LaneSegment &segment) {
    if (!timeline_.empty() && !segment.begins) {
      LaneSegment &last = timeline_.back();
      if (last.to == segment.from && last.source == segment.source &&
          last.clip == segment.clip && last.launchTick == segment.launchTick) {
        last.to = segment.to;
        return;
      }
    }
    timeline_.push_back(segment);
  }

  int blockSize_;
  SessionLane lane_;
  TimeMap time_{Tempo{}, 48'000.0};
  std::vector<SlotClipTiming> clips_;
  std::optional<LaneIntent> intent_;
  std::uint64_t serial_{0};
  std::int64_t frame_{0};
  bool starting_{false};
  std::vector<LaneSegment> timeline_;
};

LaneSegment arrangement(std::int64_t from, std::int64_t to,
                        bool begins = false) {
  return {
      .from = from,
      .to = to,
      .source = LaneSource::Arrangement,
      .clip = ClipId(),
      .clipIndex = 0,
      .launchTick = 0,
      .begins = begins,
  };
}

/// Where a clip is in Run's list.
std::size_t indexOf(ClipId clip) {
  if (clip == clipB) {
    return 1;
  }
  return clip == shortClip ? 2 : 0;
}

/// A segment of a clip of Run's list, in which A, B and the short clip are
/// in that order.
LaneSegment clipSegment(std::int64_t from, std::int64_t to, ClipId clip,
                        std::int64_t launchTick) {
  return {
      .from = from,
      .to = to,
      .source = LaneSource::Clip,
      .clip = clip,
      .clipIndex = indexOf(clip),
      .launchTick = launchTick,
      .begins = true,
  };
}

LaneSegment silence(std::int64_t from, std::int64_t to, bool begins = false) {
  return {
      .from = from,
      .to = to,
      .source = LaneSource::Silence,
      .clip = ClipId(),
      .clipIndex = 0,
      .launchTick = 0,
      .begins = begins,
  };
}

LaneState state(std::uint64_t serial, bool suspended, std::uint64_t seen) {
  return {
      .serial = serial,
      .suspended = suspended,
      .playing = std::nullopt,
      .launchTick = 0,
      .queued = LaneState::Queued::None,
      .queuedClip = ClipId(),
      .boundaryTick = std::nullopt,
      .remembered = std::nullopt,
      .recordNext = std::nullopt,
      .recordingSlot = std::nullopt,
      .recordingArrangement = false,
      .recordingSince = 0,
      .awaiting = std::nullopt,
      .seen = seen,
  };
}

} // namespace

TEST_CASE("a launch takes effect on the first boundary of its grid at or "
          "after the block that takes it, sample-exact, at every quantisation",
          "[session-lane]") {
  // Launch quantisation in 4/4: 8, 4, 2 and 1 bars, 1/2 to 1/32, none.
  const std::array<std::int64_t, 10> grids{
      8 * barTicks,        4 * barTicks,
      2 * barTicks,        barTicks,
      ticksPerQuarter * 2, ticksPerQuarter,
      ticksPerQuarter / 2, ticksPerQuarter / 4,
      ticksPerQuarter / 8, 1,
  };
  for (const std::int64_t grid : grids) {
    for (const int blockSize : {512, 441, 64, 7}) {
      // Requested in the middle of a stretch, and exactly on a boundary
      // (doc 04, "Quantisation grids", rule 3).
      for (const std::int64_t request :
           {std::int64_t{100'003}, frameAt(8 * barTicks)}) {
        CAPTURE(grid, blockSize, request);
        Run run(blockSize);
        run.start(0);
        run.playUntil(request);
        run.post(LaneAction::Launch, clipA, grid);
        // Taken by the next block, which starts on `request` here: the
        // run plays up to it in whole blocks first.
        const std::int64_t taken = run.frame();
        const std::int64_t boundary = boundaryFrom(taken, grid);
        run.playUntil(frameAt(boundary) + (3 * bar));
        const std::vector<LaneSegment> expected{
            arrangement(0, frameAt(boundary), true),
            clipSegment(frameAt(boundary), run.frame(), clipA, boundary),
        };
        CHECK(run.timeline() == expected);
        CHECK(run.state().playing == clipA);
        CHECK(run.state().launchTick == boundary);
        CHECK(run.state().suspended);
      }
    }
  }
}

TEST_CASE("the plan is the same whatever the block size", "[session-lane]") {
  const auto script = [](int blockSize) {
    Run run(blockSize);
    run.start(0);
    run.playUntil(10'000);
    run.post(LaneAction::Launch, clipA, ticksPerQuarter / 3);
    run.playUntil(150'000);
    run.post(LaneAction::Launch, clipB, barTicks);
    run.playUntil(400'000);
    run.post(LaneAction::Stop, ClipId(), ticksPerQuarter);
    run.playUntil(500'000);
    run.post(LaneAction::BackToArrangement);
    run.playUntil(600'000);
    return run.timeline();
  };
  // The requests are made where no boundary lies within a block after them.
  const auto reference = script(1);
  CHECK(reference.size() == 5);
  for (const int blockSize : {7, 64, 441, 512}) {
    CAPTURE(blockSize);
    auto timeline = script(blockSize);
    // Back to arrangement takes effect on the first frame of the block
    // that takes it.
    REQUIRE(timeline.size() == reference.size());
    CHECK(std::ranges::equal(timeline.begin(), timeline.end() - 2,
                             reference.begin(), reference.end() - 2));
  }
}

TEST_CASE("a clip that replaces another starts on the frame the other stops "
          "on; launching it again restarts it on the next boundary",
          "[session-lane]") {
  Run run;
  run.start(0);
  run.post(LaneAction::Launch, clipA);
  run.playUntil(bar + 100);
  run.post(LaneAction::Launch, clipB);
  run.playUntil((2 * bar) + 100);
  run.post(LaneAction::Launch, clipB);
  run.playUntil((3 * bar) + 100);
  const std::vector<LaneSegment> expected{
      clipSegment(0, 2 * bar, clipA, 0),
      clipSegment(2 * bar, 3 * bar, clipB, 2 * barTicks),
      clipSegment(3 * bar, (3 * bar) + 100, clipB, 3 * barTicks),
  };
  CHECK(run.timeline() == expected);
}

TEST_CASE("a queued launch is cancelled by stopping the track, and launching "
          "it again before its boundary changes nothing",
          "[session-lane]") {
  Run run;
  run.start(0);
  run.playUntil(10'000);
  run.post(LaneAction::Launch, clipA);
  run.playUntil(20'000);
  CHECK(run.state().queued == LaneState::Queued::Launch);
  CHECK(run.state().queuedClip == clipA);
  CHECK(run.state().boundaryTick == barTicks);
  // Again, even on a finer grid: the boundary stays.
  run.post(LaneAction::Launch, clipA, 1);
  run.playUntil(30'000);
  CHECK(run.state().boundaryTick == barTicks);
  run.post(LaneAction::Stop);
  run.playUntil(30'512);
  CHECK(run.state().queued == LaneState::Queued::None);
  run.playUntil(2 * bar);
  CHECK(run.timeline() == std::vector{arrangement(0, 2 * bar, true)});
  CHECK(!run.state().suspended);
}

TEST_CASE("stopping a clip leaves its track silent; a clip that does not "
          "loop ends by itself",
          "[session-lane]") {
  Run run;
  run.start(0);
  run.post(LaneAction::Launch, clipA);
  run.playUntil(bar + 50'000);
  run.post(LaneAction::Stop);
  run.playUntil(bar + 60'000);
  CHECK(run.state().queued == LaneState::Queued::Stop);
  // Stopping again before the boundary keeps it, even on a finer grid.
  run.post(LaneAction::Stop, ClipId(), 1);
  run.playUntil(bar + 61'000);
  CHECK(run.state().queued == LaneState::Queued::Stop);
  CHECK(run.state().boundaryTick == 2 * barTicks);
  run.playUntil(3 * bar);
  CHECK(run.state().queued == LaneState::Queued::None);
  // Stopping again changes nothing.
  run.post(LaneAction::Stop);
  run.playUntil((3 * bar) + 512);
  run.post(LaneAction::Launch, shortClip);
  run.playUntil(6 * bar);
  const std::vector<LaneSegment> expected{
      clipSegment(0, 2 * bar, clipA, 0),
      silence(2 * bar, 4 * bar),
      clipSegment(4 * bar, (4 * bar) + (bar / 2), shortClip, 4 * barTicks),
      silence((4 * bar) + (bar / 2), 6 * bar),
  };
  CHECK(run.timeline() == expected);
  CHECK(run.state().suspended);
  CHECK(!run.state().playing.has_value());

  // A stop queued for a clip that ends before the boundary is dropped with
  // it.
  run.post(LaneAction::Launch, shortClip, ticksPerQuarter);
  run.playUntil((6 * bar) + 512);
  run.post(LaneAction::Stop, ClipId(), 4 * barTicks);
  run.playUntil((6 * bar) + 1'024);
  CHECK(run.state().queued == LaneState::Queued::Stop);
  run.playUntil(7 * bar);
  CHECK(run.state().queued == LaneState::Queued::None);
}

TEST_CASE("back to arrangement hands the track back on the first frame of "
          "the block that takes it",
          "[session-lane]") {
  Run run;
  run.start(0);
  run.post(LaneAction::Launch, clipA);
  run.playUntil(bar + 1'000);
  run.post(LaneAction::BackToArrangement);
  run.playUntil(bar + 2'000);
  // Back to an arrangement that plays already: it goes on.
  run.post(LaneAction::BackToArrangement);
  run.playUntil(bar + 3'000);
  const std::vector<LaneSegment> expected{
      clipSegment(0, bar + 1'000, clipA, 0),
      arrangement(bar + 1'000, bar + 3'000, true),
  };
  CHECK(run.timeline() == expected);
  CHECK(!run.state().suspended);
  // A queued launch goes too.
  run.post(LaneAction::Launch, clipB);
  run.playUntil(bar + 4'000);
  run.post(LaneAction::BackToArrangement);
  run.playUntil(3 * bar);
  CHECK(run.timeline().size() == 2);
  CHECK(run.state().queued == LaneState::Queued::None);
}

TEST_CASE("the transport remembers the clip that played when it stopped, "
          "starts it again from its start, and stop forgets it",
          "[session-lane]") {
  Run run;
  run.start(0);
  run.post(LaneAction::Launch, clipA);
  run.playUntil(bar + 1'000);
  // A launch queued when the transport stops is dropped.
  run.post(LaneAction::Launch, clipB);
  run.playUntil(bar + 2'000);
  run.stoppedBlocks(3);
  CHECK(run.state().remembered == clipA);
  CHECK(!run.state().playing.has_value());
  CHECK(run.state().queued == LaneState::Queued::None);
  run.forget();
  run.start(30'001);
  run.playUntil(60'000);
  const std::int64_t relaunch = boundaryFrom(30'001, 1);
  REQUIRE(frameAt(relaunch) > 30'001);
  CHECK(run.timeline() ==
        std::vector{silence(30'001, frameAt(relaunch), true),
                    clipSegment(frameAt(relaunch), 60'000, clipA, relaunch)});
  CHECK(!run.state().remembered.has_value());

  // Started again while playing (play() from elsewhere): the same.
  run.forget();
  run.start(0);
  run.playUntil(1'000);
  CHECK(run.timeline() == std::vector{clipSegment(0, 1'000, clipA, 0)});

  // Stop while stopped forgets it; so does a stop queued when the
  // transport stops.
  run.stoppedBlocks(1);
  CHECK(run.state().remembered == clipA);
  run.post(LaneAction::Stop);
  run.stoppedBlocks(1);
  CHECK(!run.state().remembered.has_value());
  run.forget();
  run.start(0);
  run.playUntil(1'000);
  CHECK(run.timeline() == std::vector{silence(0, 1'000, true)});
  run.post(LaneAction::Launch, clipA, 1);
  run.playUntil(2'000);
  run.post(LaneAction::Stop);
  run.playUntil(3'000);
  run.stoppedBlocks(1);
  CHECK(!run.state().remembered.has_value());
}

TEST_CASE("requests made while stopped are about the next start, also when "
          "the start is the first block to see them",
          "[session-lane]") {
  Run run;
  // Seen while stopped.
  run.post(LaneAction::Launch, clipA, barTicks, true);
  run.stoppedBlocks(1);
  CHECK(run.state().remembered == clipA);
  run.post(LaneAction::Launch, clipB, barTicks, true);
  run.stoppedBlocks(1);
  CHECK(run.state().remembered == clipB);
  // Seen by the start itself, as with a device driven by hand.
  run.post(LaneAction::Launch, clipA, barTicks, true);
  run.start(12'345);
  run.playUntil(20'000);
  // Nothing was launched before: the arrangement plays up to it.
  const std::int64_t at = boundaryFrom(12'345, 1);
  REQUIRE(frameAt(at) > 12'345);
  CHECK(run.timeline() ==
        std::vector{arrangement(12'345, frameAt(at), true),
                    clipSegment(frameAt(at), 20'000, clipA, at)});
  // Stop all while stopped: nothing starts again.
  run.stoppedBlocks(1);
  run.post(LaneAction::Stop, ClipId(), barTicks, true);
  run.forget();
  run.start(0);
  run.playUntil(1'000);
  CHECK(run.timeline() == std::vector{silence(0, 1'000, true)});
  // Back to arrangement while stopped ends the suspension.
  run.stoppedBlocks(1);
  run.post(LaneAction::BackToArrangement, ClipId(), 1, true);
  run.stoppedBlocks(1);
  CHECK(!run.state().suspended);
  // A launch made while playing and first seen stopped is dropped, as a
  // queued launch is when the transport stops: only
  // what played is remembered.
  run.forget();
  run.start(0);
  run.post(LaneAction::Launch, clipA, 1);
  run.playUntil(1'000);
  run.post(LaneAction::Launch, clipB);
  run.stoppedBlocks(1);
  CHECK(run.state().remembered == clipA);
  run.forget();
  run.start(0);
  run.playUntil(1'000);
  const std::int64_t first = boundaryFrom(0, 1);
  CHECK(run.timeline() == std::vector{clipSegment(0, 1'000, clipA, first)});
  // A stop made while playing and first seen stopped forgets what played.
  run.post(LaneAction::Stop);
  run.stoppedBlocks(1);
  CHECK(!run.state().remembered.has_value());
}

TEST_CASE("a queued boundary keeps its musical place when the tempo changes",
          "[session-lane]") {
  Run run;
  run.start(0);
  run.playUntil(20'000);
  run.post(LaneAction::Launch, clipA);
  run.playUntil(30'000);
  // 120 to 150 beats per minute at tick 18900 (frame 30000): the playhead
  // keeps its musical place, as the engine's does.
  const auto faster = Tempo::fromHundredths(15'000);
  REQUIRE(faster.has_value());
  run.setTime({faster.value_or(Tempo{}), 48'000.0});
  run.setFrame(frameAt(18'900, 15'000));
  run.forget();
  run.playUntil(2 * bar);
  REQUIRE(run.timeline().size() == 2);
  CHECK(run.timeline().at(1) ==
        clipSegment(frameAt(barTicks, 15'000), 2 * bar, clipA, barTicks));
}

TEST_CASE("a clip the track no longer has stops, and its launch is dropped",
          "[session-lane]") {
  Run run;
  run.start(0);
  run.post(LaneAction::Launch, clipA);
  run.playUntil(10'000);
  run.removeClip(clipA);
  run.playUntil(20'000);
  CHECK(run.timeline() ==
        std::vector{clipSegment(0, 10'000, clipA, 0), silence(10'000, 20'000)});
  run.post(LaneAction::Launch, clipB);
  run.playUntil(30'000);
  CHECK(run.state().queued == LaneState::Queued::Launch);
  run.removeClip(clipB);
  // Dropped on the next block, not at its boundary.
  run.playUntil(30'512);
  CHECK(run.state().queued == LaneState::Queued::None);
  run.playUntil(2 * bar);
  CHECK(!run.state().playing.has_value());
  CHECK(run.state().queued == LaneState::Queued::None);
  CHECK(run.timeline().back() == silence(10'000, 2 * bar));
}

TEST_CASE("requests reach every player of a block from one table, and the "
          "state comes back whole",
          "[session-lane][session-control]") {
  SessionControl control;
  const TrackId one{1};
  const TrackId two{2};
  // The driver of track two, there before any request.
  LaneDriver driver;
  driver.attach(control, two);
  CHECK(control.intentFor(one) == nullptr);
  CHECK(control.post({}) == 0);
  const std::array posts{
      SessionControl::Post{
          .track = two,
          .intent =
              {
                  .serial = 0,
                  .action = LaneAction::Launch,
                  .clip = clipA,
                  .gridTicks = barTicks,
                  .forNextStart = false,
              },
      },
      SessionControl::Post{
          .track = one,
          .intent =
              {
                  .serial = 0,
                  .action = LaneAction::Stop,
                  .clip = ClipId(),
                  .gridTicks = barTicks,
                  .forNextStart = true,
              },
      },
  };
  CHECK(control.post(posts) == 2);
  CHECK(control.latestSerial() == 2);
  // Not before the block takes the table.
  CHECK(control.intentFor(one) == nullptr);
  control.beginBlock();
  const LaneIntent *first = control.intentFor(two);
  REQUIRE(first != nullptr);
  CHECK(first->serial == 1);
  CHECK(first->clip == clipA);
  REQUIRE(control.intentFor(one) != nullptr);
  CHECK(control.intentFor(one)->serial == 2);
  CHECK(control.intentFor(TrackId{3}) == nullptr);
  CHECK(control.intentFor(TrackId{0}) == nullptr);

  // Later posts keep the table the block holds, and no more than it and the
  // newest.
  for (int count = 0; count < 5; ++count) {
    const std::array again{
        SessionControl::Post{
            .track = two,
            .intent =
                {
                    .serial = 0,
                    .action = LaneAction::Launch,
                    .clip = clipB,
                    .gridTicks = 1,
                    .forNextStart = false,
                },
        },
    };
    control.post(again);
    CHECK(control.tablesKept() <= 2);
  }
  CHECK(first->clip == clipA);
  CHECK(control.intentFor(two) == first);
  control.beginBlock();
  CHECK(control.intentFor(two)->serial == 7);
  CHECK(control.intentFor(one)->serial == 2);
  // The table the block held before goes with the next post.
  CHECK(control.tablesKept() == 2);

  // The driver plays the track's request and publishes what it leaves.
  CHECK(driver.track() == two);
  CHECK(driver.state() == state(0, false, 0));
  const std::array clips{
      SlotClipTiming{
          .clip = clipA,
          .timing = {.introTicks = barTicks, .cycleTicks = barTicks},
      },
      SlotClipTiming{
          .clip = clipB,
          .timing = {.introTicks = 1, .cycleTicks = 0},
      },
  };
  const TimeMap time(Tempo{}, 48'000.0);
  std::ignore = driver.advance(
      {
          .start = 0,
          .length = 64,
          .playing = true,
          .starting = true,
          .armed = false,
          .arrangementRecord = false,
          .startTick = std::nullopt,
      },
      time, clips);
  // The one-tick clip launched on frame 0 and ended on frame 2.
  CHECK(driver.state() == state(7, true, 7));
  const std::array queue{
      SessionControl::Post{
          .track = two,
          .intent =
              {
                  .serial = 0,
                  .action = LaneAction::Launch,
                  .clip = clipA,
                  .gridTicks = barTicks,
                  .forNextStart = false,
              },
      },
  };
  control.post(queue);
  control.beginBlock();
  std::ignore = driver.advance(
      {
          .start = 64,
          .length = 64,
          .playing = true,
          .starting = false,
          .armed = false,
          .arrangementRecord = false,
          .startTick = std::nullopt,
      },
      time, clips);
  CHECK(driver.state() == LaneState{.serial = 8,
                                    .suspended = true,
                                    .playing = std::nullopt,
                                    .launchTick = 0,
                                    .queued = LaneState::Queued::Launch,
                                    .queuedClip = clipA,
                                    .boundaryTick = barTicks,
                                    .remembered = std::nullopt,
                                    .recordNext = std::nullopt,
                                    .recordingSlot = std::nullopt,
                                    .recordingArrangement = false,
                                    .recordingSince = 0,
                                    .awaiting = std::nullopt,
                                    .seen = 8});
  std::ignore = driver.advance(
      {
          .start = 128,
          .length = 64,
          .playing = false,
          .starting = false,
          .armed = false,
          .arrangementRecord = false,
          .startTick = std::nullopt,
      },
      time, clips);
  CHECK(driver.state().queued == LaneState::Queued::None);

  // A driver made after the requests (a track added again by an undo) takes
  // none of them.
  LaneDriver later;
  later.attach(control, two);
  std::ignore = later.advance(
      {
          .start = 0,
          .length = 64,
          .playing = true,
          .starting = true,
          .armed = false,
          .arrangementRecord = false,
          .startTick = std::nullopt,
      },
      time, clips);
  CHECK(later.state() == state(8, false, 8));

  // Requests of tracks that are gone go from the table; clearing takes
  // them all.
  const std::array gone{two};
  control.forget(gone);
  control.forget({});
  control.beginBlock();
  CHECK(control.intentFor(two) == nullptr);
  CHECK(control.intentFor(one) != nullptr);
  CHECK(control.blockSerial() == 8);
  control.clear();
  control.beginBlock();
  CHECK(control.intentFor(one) == nullptr);
  CHECK(control.blockSerial() == 8);
  CHECK(control.tablesKept() <= 2);
  SessionControl empty;
  empty.forget(gone);
  empty.beginBlock();
  CHECK(empty.blockSerial() == 0);
}

TEST_CASE("a later launch replaces a queued one, and one queued for a clip "
          "that ends before it goes on waiting",
          "[session-lane]") {
  Run run;
  run.start(0);
  run.post(LaneAction::Launch, shortClip);
  run.playUntil(1'000);
  // A stop queued, then a launch: the launch.
  run.post(LaneAction::Stop);
  run.playUntil(2'000);
  CHECK(run.state().queued == LaneState::Queued::Stop);
  run.post(LaneAction::Launch, clipA, 2 * barTicks);
  run.playUntil(3'000);
  CHECK(run.state().queuedClip == clipA);
  // Another clip instead, on its own grid.
  run.post(LaneAction::Launch, clipB, 2 * barTicks);
  run.playUntil(4'000);
  CHECK(run.state().queuedClip == clipB);
  run.playUntil((2 * bar) + 10);
  const std::vector<LaneSegment> expected{
      clipSegment(0, bar / 2, shortClip, 0),
      silence(bar / 2, 2 * bar),
      clipSegment(2 * bar, (2 * bar) + 10, clipB, 2 * barTicks),
  };
  CHECK(run.timeline() == expected);

  // A stop queued for the very frame its clip ends on.
  run.post(LaneAction::Launch, shortClip, 1);
  run.playUntil(3 * bar);
  run.forget();
  run.post(LaneAction::Launch, shortClip);
  run.playUntil((3 * bar) + 10);
  run.post(LaneAction::Stop, ClipId(), barTicks / 2);
  run.playUntil(5 * bar);
  // Taken on bar 3 exactly, which is a boundary: launched there.
  CHECK(run.timeline() ==
        std::vector{clipSegment(3 * bar, (3 * bar) + (bar / 2), shortClip,
                                3 * barTicks),
                    silence((3 * bar) + (bar / 2), 5 * bar)});
  CHECK(run.state().queued == LaneState::Queued::None);

  // A clip that is not there at all is never launched.
  run.post(LaneAction::Launch, ClipId{99}, 1);
  run.playUntil((5 * bar) + 1'000);
  CHECK(!run.state().playing.has_value());
}

TEST_CASE("a driver with no requests plays the arrangement",
          "[session-lane][session-control]") {
  LaneDriver driver;
  const TimeMap time(Tempo{}, 48'000.0);
  const LanePlan &plan = driver.advance(
      {
          .start = 0,
          .length = 64,
          .playing = true,
          .starting = true,
          .armed = false,
          .arrangementRecord = false,
          .startTick = std::nullopt,
      },
      time, {});
  REQUIRE(plan.count == 1);
  CHECK(plan.segments.at(0) == arrangement(0, 64, true));
  CHECK(driver.state() == state(0, false, 0));
}

// Left out of the coverage run (CMakePresets.json, by this name): which
// retries of the lock-free exchange it reaches depends on timing.
namespace {

/// Random requests, the same every run.
std::mt19937 requestsFrom(std::uint32_t seed) { return std::mt19937(seed); }

} // namespace

TEST_CASE("the main thread publishes while the audio thread plays: session "
          "requests go one way and lane state the other",
          "[session-control][threads]") {
  // Aimed at ThreadSanitizer: the two threads meet only through the
  // control's and the driver's atomics.
  SessionControl control;
  const TrackId track{5};
  LaneDriver driver;
  driver.attach(control, track);
  const std::array clips{
      SlotClipTiming{
          .clip = clipA,
          .timing = {.introTicks = barTicks, .cycleTicks = barTicks},
      },
      SlotClipTiming{
          .clip = clipB,
          .timing = {.introTicks = barTicks, .cycleTicks = 0},
      },
  };
  const TimeMap time(Tempo{}, 48'000.0);
  std::atomic<bool> done{false};
  std::atomic<std::uint64_t> blocks{0};
  std::thread audio([&] {
    std::int64_t frame = 0;
    bool starting = true;
    while (!done.load()) {
      control.beginBlock();
      const LanePlan &plan = driver.advance(
          {
              .start = frame,
              .length = 64,
              .playing = true,
              .starting = starting,
              .armed = false,
              .arrangementRecord = false,
              .startTick = std::nullopt,
          },
          time, clips);
      starting = false;
      frame += plan.count > 0 ? 64 : 0;
      blocks.fetch_add(1);
    }
  });
  std::mt19937 random = requestsFrom(7);
  constexpr std::int64_t maxReads = 2'000'000'000;
  bool consistent = true;
  for (int request = 0; request < 300; ++request) {
    const bool launch = random() % 3 != 0;
    const std::array post{
        SessionControl::Post{
            .track = track,
            .intent =
                {
                    .serial = 0,
                    .action = launch ? LaneAction::Launch : LaneAction::Stop,
                    .clip = random() % 2 == 0 ? clipA : clipB,
                    .gridTicks =
                        static_cast<std::int64_t>(1 + (random() % 100)),
                    .forNextStart = false,
                },
        },
    };
    const std::uint64_t serial = control.post(post);
    std::int64_t reads = 0;
    LaneState state = driver.state();
    while (state.serial < serial && ++reads < maxReads) {
      state = driver.state();
    }
    // Whole: a queued stop never comes with a queued clip, a boundary only
    // with a queue.
    consistent = consistent && state.serial >= serial &&
                 (state.queued != LaneState::Queued::Stop ||
                  !state.queuedClip.assigned()) &&
                 (state.queued != LaneState::Queued::None ||
                  !state.boundaryTick.has_value());
  }
  done.store(true);
  audio.join();
  CHECK(consistent);
  CHECK(blocks.load() > 0);
  CHECK(control.tablesKept() <= 2);
}

TEST_CASE("a clip moved to another slot stops if it plays, and is dropped "
          "if it is queued",
          "[session-lane]") {
  Run run;
  run.start(0);
  run.post(LaneAction::Launch, clipA);
  run.playUntil(10'000);
  run.moveClip(clipA, SlotId{77});
  run.playUntil(20'000);
  CHECK(run.timeline() ==
        std::vector{clipSegment(0, 10'000, clipA, 0), silence(10'000, 20'000)});
  CHECK(!run.state().playing.has_value());
  // Queued, then moved before its boundary: dropped on the next block.
  run.post(LaneAction::Launch, clipB);
  run.playUntil(30'000);
  CHECK(run.state().queued == LaneState::Queued::Launch);
  run.moveClip(clipB, SlotId{78});
  run.playUntil(30'512);
  CHECK(run.state().queued == LaneState::Queued::None);
  // Launched where it is now, it plays from there.
  run.post(LaneAction::Launch, clipB, 1);
  run.playUntil(40'000);
  CHECK(run.state().playing == clipB);
}
