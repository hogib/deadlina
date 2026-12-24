// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where the session's scheduler starts and ends recordings
// (session_lane.hpp, "Recording"; docs/design/05, "Recording into slots";
// 06, "Recording into the arrangement"), without an engine. Boundaries are
// worked out here from the definitions: at 120 beats per minute and 48 kHz a
// quarter note is 24,000 frames and 15,120 ticks.

#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/session_lane.hpp"

#include <cstdint>
#include <optional>
#include <ranges>
#include <tuple>
#include <vector>

using namespace lina::engine::internal;
using namespace lina::model;

namespace {

/// Two record events are the same event.
bool same(const RecordEvent &one, const RecordEvent &other) {
  return std::tie(one.kind, one.frame, one.tick, one.slot, one.thenPlay,
                  one.atStop) == std::tie(other.kind, other.frame, other.tick,
                                          other.slot, other.thenPlay,
                                          other.atStop);
}

constexpr std::int64_t quarter = 24'000;
constexpr std::int64_t bar = 4 * quarter;
constexpr std::int64_t barTicks = 4 * ticksPerQuarter;

const SlotId slotA{21};
const SlotId slotB{22};
const ClipId recorded{31};
const ClipId other{32};

/// Blocks through one lane, keeping every record event and the source of
/// every frame range.
class Recorder {
public:
  void post(LaneAction action, SlotId slot = SlotId(), ClipId clip = ClipId(),
            std::int64_t grid = barTicks, bool forNextStart = false) {
    intent_ = LaneIntent{
        .serial = ++serial_,
        .action = action,
        .clip = clip,
        .slot = slot,
        .gridTicks = grid,
        .forNextStart = forNextStart,
    };
  }

  void start(std::int64_t frame, std::optional<std::int64_t> tick) {
    frame_ = frame;
    starting_ = true;
    startTick_ = tick;
  }

  /// Plays blocks up to `until`, or runs one stopped block.
  void play(std::int64_t until, bool playing = true) {
    while (frame_ < until || !playing) {
      const std::int64_t length = std::min<std::int64_t>(512, until - frame_);
      const LanePlan &plan = lane_.advance(intent_ ? &*intent_ : nullptr,
                                           {
                                               .start = frame_,
                                               .length = length,
                                               .playing = playing,
                                               .starting = starting_,
                                               .armed = armed_,
                                               .arrangementRecord = record_,
                                               .startTick = startTick_,
                                           },
                                           time_, clips_);
      starting_ = false;
      for (const RecordEvent &event : plan.recordEvents()) {
        events_.push_back(event);
      }
      for (const LaneSegment &segment : plan.view()) {
        sources_.push_back(segment);
      }
      if (playing) {
        frame_ += length;
      } else {
        // A stopped transport does not move.
        return;
      }
    }
  }

  /// The source the lane planned for `frame`.
  [[nodiscard]] LaneSource sourceAt(std::int64_t frame) const {
    for (const auto &source : std::views::reverse(sources_)) {
      if (source.from <= frame && frame < source.to) {
        return source.source;
      }
    }
    return LaneSource::Silence;
  }

  [[nodiscard]] LaneState state() const { return lane_.state(); }

  void setArmed(bool on) { armed_ = on; }
  void setRecord(bool on) { record_ = on; }
  void addClip(const SlotClipTiming &clip) { clips_.push_back(clip); }
  [[nodiscard]] const std::vector<RecordEvent> &events() const {
    return events_;
  }

private:
  bool armed_ = true;
  bool record_ = false;
  std::vector<SlotClipTiming> clips_;
  std::vector<RecordEvent> events_;
  std::vector<LaneSegment> sources_;
  SessionLane lane_;
  TimeMap time_{Tempo{}, 48'000.0};
  std::optional<LaneIntent> intent_;
  std::uint64_t serial_ = 0;
  std::int64_t frame_ = 0;
  bool starting_ = false;
  std::optional<std::int64_t> startTick_;
};

RecordEvent start(std::int64_t frame, std::int64_t tick, SlotId slot) {
  return {
      .kind = RecordEvent::Kind::Start,
      .frame = frame,
      .tick = tick,
      .slot = slot,
      .thenPlay = false,
  };
}

RecordEvent end(std::int64_t frame, std::int64_t tick, SlotId slot,
                bool thenPlay = false) {
  return {
      .kind = RecordEvent::Kind::End,
      .frame = frame,
      .tick = tick,
      .slot = slot,
      .thenPlay = thenPlay,
  };
}

} // namespace

TEST_CASE("a slot records from the next boundary until the one after it is "
          "recorded again, and then plays its clip",
          "[session][recording]") {
  Recorder run;
  run.start(0, 0);
  run.play(10'000);
  run.post(LaneAction::Record, slotA);
  run.play(10'240);
  CHECK(run.state().queued == LaneState::Queued::Record);
  CHECK(run.state().queuedSlot == slotA);
  CHECK(run.state().boundaryTick == barTicks);
  // The track plays its arrangement until recording starts.
  CHECK(run.sourceAt(bar - 1) != LaneSource::Record);
  run.play(bar + 1'000);
  CHECK(run.state().recordingSlot == slotA);
  CHECK(run.state().recordingSince == barTicks);
  CHECK(run.state().suspended);
  CHECK(run.sourceAt(bar) == LaneSource::Record);
  CHECK(run.sourceAt(bar - 1) == LaneSource::Arrangement);

  // Recording the slot again ends it on the next boundary: a whole number
  // of bars long.
  run.play(150'000);
  run.post(LaneAction::Record, slotA);
  run.play(150'512);
  CHECK(run.state().queued == LaneState::Queued::EndRecord);
  CHECK(run.state().boundaryTick == 2 * barTicks);
  run.play((2 * bar) + 100);
  REQUIRE(run.events().size() == 2);
  CHECK(same(run.events().at(0), start(bar, barTicks, slotA)));
  CHECK(same(run.events().at(1), end(2 * bar, 2 * barTicks, slotA, true)));
  CHECK(!same(run.events().at(0), run.events().at(1)));
  CHECK(run.state() == run.state());
  // Until its clip arrives, the slot waits, silent.
  CHECK(run.state().awaiting == slotA);
  CHECK(run.state().launchTick == 2 * barTicks);
  CHECK(run.sourceAt(2 * bar) == LaneSource::Silence);

  // The clip arrives in the slot: it plays as launched on that boundary.
  run.addClip({
      .clip = recorded,
      .timing = {.introTicks = barTicks, .cycleTicks = barTicks},
      .slot = slotA,
  });
  run.play((2 * bar) + 2'000);
  CHECK(run.state().playing == recorded);
  CHECK(run.state().launchTick == 2 * barTicks);
  CHECK(!run.state().awaiting.has_value());
  CHECK(run.sourceAt((2 * bar) + 1'500) == LaneSource::Clip);
}

TEST_CASE("stopping the track ends a recording on the next boundary, and "
          "cancels a queued one at once",
          "[session][recording]") {
  Recorder run;
  run.start(0, 0);
  run.play(512);
  run.post(LaneAction::Record, slotA);
  run.play(1'000);
  run.post(LaneAction::Stop);
  run.play(2'000);
  CHECK(run.state().queued == LaneState::Queued::None);
  run.play(2 * bar);
  CHECK(run.events().empty());

  run.post(LaneAction::Record, slotA);
  run.play((3 * bar) + 500);
  REQUIRE(run.events().size() == 1);
  run.post(LaneAction::Stop);
  run.play((3 * bar) + 1'000);
  CHECK(run.state().queued == LaneState::Queued::Stop);
  run.play(5 * bar);
  REQUIRE(run.events().size() == 2);
  CHECK(same(run.events().at(1), end(4 * bar, 4 * barTicks, slotA)));
  // Nothing plays after it, and the arrangement stays suspended.
  CHECK(!run.state().playing.has_value());
  CHECK(!run.state().awaiting.has_value());
  CHECK(run.sourceAt(4 * bar) == LaneSource::Silence);
}

TEST_CASE("a launch ends a recording on its boundary, back to arrangement "
          "at once",
          "[session][recording]") {
  Recorder run;
  run.addClip({
      .clip = other,
      .timing = {.introTicks = barTicks, .cycleTicks = barTicks},
      .slot = slotB,
  });
  run.start(0, 0);
  run.post(LaneAction::Record, slotA);
  run.play(bar + 100);
  run.post(LaneAction::Launch, SlotId(), other, ticksPerQuarter);
  run.play(2 * bar);
  REQUIRE(run.events().size() == 2);
  CHECK(same(run.events().at(1),
             end(bar + quarter, barTicks + ticksPerQuarter, slotA)));
  CHECK(run.state().playing == other);

  // Recording another slot, then back to arrangement, which also starts the
  // arrangement's recording when the switch is on.
  run.post(LaneAction::Record, slotA);
  run.play((3 * bar) + 600);
  REQUIRE(run.events().size() == 3);
  run.setRecord(true);
  run.post(LaneAction::BackToArrangement);
  run.play((3 * bar) + 1'536);
  REQUIRE(run.events().size() == 5);
  const std::int64_t at = (3 * bar) + 600;
  CHECK(run.events().at(3).kind == RecordEvent::Kind::End);
  CHECK(run.events().at(3).frame == at);
  CHECK(run.events().at(3).slot == slotA);
  CHECK(run.events().at(4).kind == RecordEvent::Kind::Start);
  CHECK(run.events().at(4).frame == at);
  CHECK(!run.events().at(4).slot.assigned());
  CHECK(run.state().recordingArrangement);
}

TEST_CASE("the arrangement records while armed, switched on and playing, "
          "from the run's start tick",
          "[session][recording]") {
  Recorder run;
  run.setRecord(true);
  run.start(4 * bar, 4 * barTicks);
  run.play(5 * bar);
  REQUIRE(run.events().size() == 1);
  CHECK(same(run.events().at(0), start(4 * bar, 4 * barTicks, SlotId())));
  CHECK(run.state().recordingArrangement);
  CHECK(run.state().recordingSince == 4 * barTicks);
  CHECK(run.sourceAt(4 * bar) == LaneSource::Record);
  // Disarmed: the recording ends on the next block's first frame.
  run.setArmed(false);
  run.play((5 * bar) + 512);
  REQUIRE(run.events().size() == 2);
  CHECK(run.events().at(1).kind == RecordEvent::Kind::End);
  CHECK(run.events().at(1).frame == 5 * bar);
  CHECK(run.events().at(1).tick == 5 * barTicks);
  CHECK(run.sourceAt(5 * bar) == LaneSource::Arrangement);
  // Armed again while playing: from the first tick of the block.
  run.setArmed(true);
  run.play((5 * bar) + 1'024);
  REQUIRE(run.events().size() == 3);
  CHECK(run.events().at(2).kind == RecordEvent::Kind::Start);
  CHECK(run.events().at(2).frame == (5 * bar) + 512);
  // Stopping the transport ends it where it stopped.
  run.play((5 * bar) + 2'048);
  run.play((5 * bar) + 2'048 + 512, false);
  REQUIRE(run.events().size() == 4);
  CHECK(run.events().at(3).kind == RecordEvent::Kind::End);
  CHECK(run.events().at(3).frame == (5 * bar) + 2'048);
  CHECK(!run.state().recordingArrangement);
}

TEST_CASE("a track that plays a slot clip does not record into the "
          "arrangement",
          "[session][recording]") {
  Recorder run;
  run.addClip({
      .clip = other,
      .timing = {.introTicks = barTicks, .cycleTicks = barTicks},
      .slot = slotB,
  });
  run.start(0, 0);
  run.post(LaneAction::Launch, SlotId(), other);
  run.play(bar + 512);
  run.setRecord(true);
  run.play(2 * bar);
  CHECK(run.events().empty());
  CHECK(!run.state().recordingArrangement);
  // Nor does a track that is not armed.
  Recorder unarmed;
  unarmed.setArmed(false);
  unarmed.setRecord(true);
  unarmed.start(0, 0);
  unarmed.play(bar);
  CHECK(unarmed.events().empty());
}

TEST_CASE("a record asked for while stopped starts with the transport, on "
          "the run's tick",
          "[session][recording]") {
  Recorder run;
  run.post(LaneAction::Record, slotA, ClipId(), barTicks, true);
  run.play(0, false);
  run.play(512, false);
  CHECK(run.state().recordNext == slotA);
  // A launch asked for while playing, seen first while stopped, goes as a
  // queued one goes; so does a record.
  run.start((2 * bar) + 7, 2 * barTicks);
  run.play((2 * bar) + 1'000);
  REQUIRE(run.events().size() == 1);
  CHECK(same(run.events().at(0), start((2 * bar) + 7, 2 * barTicks, slotA)));
  CHECK(!run.state().recordNext.has_value());
  // Stopping ends it on the frame the transport stopped on, and a queued
  // record goes.
  run.play((3 * bar) + 100);
  run.post(LaneAction::Record, slotB);
  run.play((3 * bar) + 612);
  CHECK(run.state().queued == LaneState::Queued::Record);
  run.play((3 * bar) + 1'024, false);
  REQUIRE(run.events().size() == 2);
  CHECK(run.events().at(1).kind == RecordEvent::Kind::End);
  CHECK(run.events().at(1).frame == (3 * bar) + 612);
  CHECK(run.state().queued == LaneState::Queued::None);

  Recorder dropped;
  dropped.start(0, 0);
  dropped.play(512);
  dropped.post(LaneAction::Record, slotA);
  dropped.play(1'024, false);
  CHECK(!dropped.state().recordNext.has_value());
  // A stop while stopped forgets the record.
  Recorder forgotten;
  forgotten.post(LaneAction::Record, slotA, ClipId(), barTicks, true);
  forgotten.play(0, false);
  forgotten.post(LaneAction::Stop, SlotId(), ClipId(), barTicks, true);
  forgotten.play(0, false);
  CHECK(!forgotten.state().recordNext.has_value());
}

TEST_CASE("one block can end a run's recording, start the one that waited "
          "for the start, end it and start the arrangement's",
          "[session][recording]") {
  Recorder run;
  run.post(LaneAction::Record, slotA, ClipId(), barTicks, true);
  run.play(0, false);
  // Playing without a start: the arrangement records, and the slot's
  // record waits for the transport to start.
  run.setRecord(true);
  run.play(512);
  REQUIRE(run.events().size() == 1);
  CHECK(same(run.events().at(0), start(0, 0, SlotId())));
  // Started again on a boundary, without a stopped block in between, and
  // back to arrangement at once: the most a block holds.
  run.start(bar, barTicks);
  run.post(LaneAction::BackToArrangement);
  run.play(bar + 512);
  REQUIRE(run.events().size() == 5);
  CHECK(run.events().at(1).kind == RecordEvent::Kind::End);
  CHECK(run.events().at(1).frame == 512);
  CHECK(!run.events().at(1).slot.assigned());
  CHECK(run.events().at(1).atStop);
  CHECK(same(run.events().at(2), start(bar, barTicks, slotA)));
  // A recording lasts a tick at least.
  CHECK(same(run.events().at(3), end(bar, barTicks + 1, slotA)));
  CHECK(same(run.events().at(4), start(bar, barTicks, SlotId())));
  CHECK(run.state().recordingArrangement);
}

TEST_CASE("recording another slot ends the one that records on the same "
          "boundary",
          "[session][recording]") {
  Recorder run;
  run.start(0, 0);
  run.play(512);
  run.post(LaneAction::Record, slotA, ClipId(), 1);
  run.play(1'000);
  // Launch quantisation none: at once, on the first tick of the block that
  // took the request. The first tick at or after frame 512 is 323, on frame
  // 513.
  REQUIRE(run.events().size() == 1);
  CHECK(run.events().at(0).frame == 513);
  CHECK(run.events().at(0).tick == 323);
  run.post(LaneAction::Record, slotB);
  run.play(2 * bar);
  REQUIRE(run.events().size() == 3);
  CHECK(same(run.events().at(1), end(bar, barTicks, slotA)));
  CHECK(same(run.events().at(2), start(bar, barTicks, slotB)));
  // Asking for the queued record again changes nothing.
  run.play((2 * bar) + 512);
  run.post(LaneAction::Record, slotA);
  run.play((2 * bar) + 1'024);
  run.post(LaneAction::Record, slotA);
  run.play((2 * bar) + 1'536);
  CHECK(run.state().queued == LaneState::Queued::Record);
  CHECK(run.state().boundaryTick == 3 * barTicks);
}

TEST_CASE("a slot that waits for its recorded clip is not remembered at a "
          "stop, and asking again changes nothing",
          "[session][recording]") {
  Recorder run;
  run.start(0, 0);
  run.play(512);
  run.post(LaneAction::Record, slotA);
  run.play(bar + 512);
  run.post(LaneAction::Record, slotA);
  run.play(bar + 1'024);
  // The end is queued already.
  run.post(LaneAction::Record, slotA);
  run.play(bar + 1'536);
  CHECK(run.state().queued == LaneState::Queued::EndRecord);
  run.play((2 * bar) + 512);
  CHECK(run.state().awaiting == slotA);
  run.play((2 * bar) + 1'024, false);
  CHECK(!run.state().remembered.has_value());
  CHECK(!run.state().awaiting.has_value());
}

TEST_CASE("a record replaces a queued launch, and the arrangement does not "
          "record while a slot does",
          "[session][recording]") {
  Recorder run;
  run.addClip({
      .clip = other,
      .timing = {.introTicks = barTicks, .cycleTicks = barTicks},
      .slot = slotB,
  });
  run.start(0, std::nullopt);
  run.play(512);
  run.post(LaneAction::Launch, SlotId(), other);
  run.play(1'024);
  run.post(LaneAction::Record, slotA);
  run.play(1'536);
  CHECK(run.state().queued == LaneState::Queued::Record);
  run.play(bar + 512);
  CHECK(run.state().recordingSlot == slotA);
  run.setRecord(true);
  run.play(bar + 1'024);
  CHECK(!run.state().recordingArrangement);
  REQUIRE(run.events().size() == 1);

  // A run that starts without a tick of its own records from the first
  // tick of its first block.
  Recorder untimed;
  untimed.setRecord(true);
  untimed.start(1'000, std::nullopt);
  untimed.play(1'512);
  REQUIRE(untimed.events().size() == 1);
  CHECK(untimed.events().front().tick ==
        TimeMap(Tempo{}, 48'000.0).firstTickFrom(1'000));
}

TEST_CASE("a slot recording takes over from the arrangement's, and its end "
          "replaces a queued launch",
          "[session][recording]") {
  Recorder run;
  run.addClip({
      .clip = other,
      .timing = {.introTicks = barTicks, .cycleTicks = barTicks},
      .slot = slotB,
  });
  run.setRecord(true);
  run.start(0, 0);
  run.play(512);
  CHECK(run.state().recordingArrangement);
  // Recording a slot while the arrangement records: queued, and on its
  // boundary the arrangement's recording ends and the slot's starts.
  run.post(LaneAction::Record, slotA);
  run.play(bar + 512);
  REQUIRE(run.events().size() == 3);
  CHECK(run.events().at(1).frame == bar);
  CHECK(!run.events().at(1).slot.assigned());
  CHECK(run.events().at(2).slot == slotA);
  // A launch queued while the slot records, then the slot recorded again:
  // the end of the recording replaces the launch.
  run.post(LaneAction::Launch, SlotId(), other);
  run.play(bar + 1'024);
  CHECK(run.state().queued == LaneState::Queued::Launch);
  run.post(LaneAction::Record, slotA);
  run.play(bar + 1'536);
  CHECK(run.state().queued == LaneState::Queued::EndRecord);
  // A record queued for one slot, then another: the other.
  Recorder twice;
  twice.start(0, 0);
  twice.play(512);
  twice.post(LaneAction::Record, slotA);
  twice.play(1'024);
  twice.post(LaneAction::Record, slotB);
  twice.play(1'536);
  CHECK(twice.state().queuedSlot == slotB);
}

TEST_CASE("only the slot that waits for its recorded clip is abandoned, and "
          "disarming drops the end of a recording",
          "[session][recording][review]") {
  Recorder run;
  run.start(0, 0);
  run.play(512);
  // Nothing waits: nothing changes.
  run.post(LaneAction::Abandon, slotA);
  run.play(1'024);
  CHECK(!run.state().suspended);
  run.post(LaneAction::Record, slotA);
  run.play(bar + 512);
  run.post(LaneAction::Record, slotA);
  run.play((2 * bar) + 512);
  CHECK(run.state().awaiting == slotA);
  // Another slot's: nothing.
  run.post(LaneAction::Abandon, slotB);
  run.play((2 * bar) + 1'024);
  CHECK(run.state().awaiting == slotA);
  run.post(LaneAction::Abandon, slotA);
  run.play((2 * bar) + 1'536);
  CHECK(!run.state().awaiting.has_value());
  CHECK(!run.state().suspended);
  CHECK(run.sourceAt((2 * bar) + 1'200) == LaneSource::Arrangement);
  // While stopped, an abandon forgets nothing else.
  run.post(LaneAction::Record, slotA, ClipId(), barTicks, true);
  run.play(0, false);
  run.post(LaneAction::Abandon, slotA, ClipId(), 1, true);
  run.play(0, false);
  CHECK(run.state().recordNext == slotA);

  // The end of a slot recording asked for, then the track disarmed: the
  // recording ends at once and nothing waits.
  Recorder ending;
  ending.start(0, 0);
  ending.play(512);
  ending.post(LaneAction::Record, slotA);
  ending.play(bar + 512);
  ending.post(LaneAction::Record, slotA);
  ending.play(bar + 1'024);
  CHECK(ending.state().queued == LaneState::Queued::EndRecord);
  ending.setArmed(false);
  ending.play(bar + 1'536);
  CHECK(ending.state().queued == LaneState::Queued::None);
  CHECK(!ending.state().recordingSlot.has_value());
  CHECK(!ending.state().awaiting.has_value());

  // A clip that plays is not waited for: abandoning its slot leaves it
  // playing.
  Recorder playing;
  playing.addClip({
      .clip = other,
      .timing = {.introTicks = barTicks, .cycleTicks = barTicks},
      .slot = slotB,
  });
  playing.start(0, 0);
  playing.post(LaneAction::Launch, SlotId(), other, 1);
  playing.play(512);
  REQUIRE(playing.state().playing == other);
  playing.post(LaneAction::Abandon, slotB);
  playing.play(1'024);
  CHECK(playing.state().playing == other);
  CHECK(playing.state().suspended);
  CHECK(playing.sourceAt(700) == LaneSource::Clip);
}
