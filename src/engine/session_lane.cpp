// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/session_lane.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>

namespace lina::engine::internal {

std::optional<std::size_t> findSlotClip(std::span<const SlotClipTiming> clips,
                                        model::ClipId clip, model::SlotId slot)
    [[clang::nonblocking]] {
  const auto found = std::ranges::lower_bound(
      clips, clip.value, {},
      [](const SlotClipTiming &entry) { return entry.clip.value; });
  if (found == clips.end() || found->clip != clip ||
      (slot.assigned() && found->slot != slot)) {
    return std::nullopt;
  }
  return static_cast<std::size_t>(found - clips.begin());
}

std::optional<std::size_t> findClipInSlot(std::span<const SlotClipTiming> clips,
                                          model::SlotId slot)
    [[clang::nonblocking]] {
  const auto found = std::ranges::find(clips, slot, &SlotClipTiming::slot);
  if (found == clips.end()) {
    return std::nullopt;
  }
  return static_cast<std::size_t>(found - clips.begin());
}

const LanePlan &
SessionLane::advance(const LaneIntent *intent, const LaneBlock &block,
                     const TimeMap &time, std::span<const SlotClipTiming> clips)
    [[clang::nonblocking]] {
  plan_.count = 0;
  plan_.recordCount = 0;
  plan_.playing = block.playing;
  const std::int64_t end = block.start + block.length;
  bool fresh = intent != nullptr && intent->serial != serial_;
  if (fresh) {
    serial_ = intent->serial;
  }
  if (!block.playing) {
    if (wasPlaying_) {
      transportStopped(time);
    }
    wasPlaying_ = false;
    // Only what played is remembered: a launch made while playing that
    // reaches a stopped transport goes as a queued launch goes; so does a
    // record.
    if (fresh &&
        (intent->forNextStart || (intent->action != LaneAction::Launch &&
                                  intent->action != LaneAction::Record))) {
      takeWhileStopped(*intent);
    }
    // A track that is not armed records nothing when the transport starts.
    if (!block.armed) {
      recordNext_.reset();
    }
    push({
        .from = block.start,
        .to = end,
        .source = LaneSource::Silence,
        .clip = model::ClipId(),
        .clipIndex = 0,
        .launchTick = 0,
        .begins = false,
    });
    return plan_;
  }
  // A lane that meets playback under way (its track was made while
  // playing) does not take it for a start: nothing it holds is started.
  if (block.starting) {
    // Started again without a stopped block in between: the run before
    // ends here all the same.
    if (wasPlaying_) {
      transportStopped(time);
    }
    if (fresh && intent->forNextStart) {
      takeWhileStopped(*intent);
      fresh = false;
    }
    begins_ = true;
    if (recordNext_) {
      startRecordNext(block, time);
    } else if (remembered_) {
      queued_ = Queued{
          .action = Pending::Launch,
          .clip = *remembered_,
          .grid = 1,
          .boundary = std::nullopt,
      };
    }
    remembered_.reset();
  }
  wasPlaying_ = true;
  if (fresh) {
    takeWhilePlaying(*intent, block.start, time);
  }
  if (!block.armed) {
    disarmed(block.start, time);
  }
  followArrangementRecord(block, time);
  walk(block, end, time, clips);
  playedTo_ = end;
  return plan_;
}

void SessionLane::startRecordNext(const LaneBlock &block, const TimeMap &time)
    [[clang::nonblocking]] {
  // On the launch grid (doc 05, "Recording into slots", rules 2 and 3): at
  // once when the run starts on a boundary, else at the next one, so that
  // the recording is a whole number of intervals long.
  const std::int64_t tick =
      block.startTick.value_or(time.firstTickFrom(block.start));
  const std::int64_t grid = std::max<std::int64_t>(recordNextGrid_, 1);
  const std::int64_t boundary = (tick + grid - 1) / grid * grid;
  const model::SlotId slot = recordNext_.value_or(model::SlotId());
  recordNext_.reset();
  if (boundary == tick) {
    startRecording(slot, block.start, tick);
    suspended_ = true;
    return;
  }
  queued_ = Queued{
      .action = Pending::Record,
      .clip = model::ClipId(),
      .grid = grid,
      .boundary = boundary,
      .slot = slot,
  };
}

void SessionLane::abandon(model::SlotId slot) [[clang::nonblocking]] {
  // The recorded clip will not come: the slot stops, and the arrangement
  // takes the track back.
  if (playing_ && !playing_->clip.assigned() && playing_->slot == slot) {
    playing_.reset();
    suspended_ = false;
    begins_ = true;
  }
}

void SessionLane::disarmed(std::int64_t frame, const TimeMap &time)
    [[clang::nonblocking]] {
  // Disarming ends a slot recording at once, as it does the arrangement's,
  // and drops a record that waits (doc 05, "Recording into slots", rule 1).
  if (queued_ && (queued_->action == Pending::Record ||
                  queued_->action == Pending::EndRecord)) {
    queued_.reset();
  }
  if (recordingSlot()) {
    endRecording(frame, time.firstTickFrom(frame), false);
  }
}

void SessionLane::transportStopped(const TimeMap &time) [[clang::nonblocking]] {
  // A recording ends where the last block played ended, which is not where
  // the engine leaves its playhead.
  if (recording_) {
    endRecording(playedTo_, time.firstTickFrom(playedTo_), false);
    plan_.records.at(plan_.recordCount - 1).atStop = true;
  }
  const bool stopQueued =
      queued_.has_value() && queued_->action == Pending::Stop;
  if (playing_ && playing_->clip.assigned() && !stopQueued) {
    remembered_ = playing_->clip;
  } else {
    remembered_.reset();
  }
  playing_.reset();
  queued_.reset();
}

void SessionLane::takeWhileStopped(const LaneIntent &intent)
    [[clang::nonblocking]] {
  if (intent.action == LaneAction::Abandon) {
    abandon(intent.slot);
    return;
  }
  // Every request forgets what would start, and a launch or record names
  // another.
  remembered_.reset();
  recordNext_.reset();
  if (intent.action == LaneAction::Launch) {
    remembered_ = intent.clip;
  } else if (intent.action == LaneAction::Record) {
    recordNext_ = intent.slot;
    recordNextGrid_ = intent.gridTicks;
  } else if (intent.action == LaneAction::BackToArrangement) {
    suspended_ = false;
  }
}

void SessionLane::takeWhilePlaying(const LaneIntent &intent, std::int64_t frame,
                                   const TimeMap &time) [[clang::nonblocking]] {
  const std::int64_t grid = std::max<std::int64_t>(intent.gridTicks, 1);
  if (intent.action == LaneAction::Abandon) {
    abandon(intent.slot);
  } else if (intent.action == LaneAction::Launch) {
    const bool queuedAlready = queued_ && queued_->action == Pending::Launch &&
                               queued_->clip == intent.clip;
    if (!queuedAlready) {
      queued_ = Queued{
          .action = Pending::Launch,
          .clip = intent.clip,
          .grid = grid,
          .boundary = std::nullopt,
      };
    }
  } else if (intent.action == LaneAction::Record) {
    takeRecord(intent.slot, grid);
  } else if (intent.action == LaneAction::Stop) {
    if (!playing_ && !recordingSlot()) {
      queued_.reset();
    } else if (!queued_ || queued_->action != Pending::Stop) {
      queued_ = Queued{
          .action = Pending::Stop,
          .clip = model::ClipId(),
          .grid = grid,
          .boundary = std::nullopt,
      };
    }
  } else {
    // Back to arrangement. An arrangement that already plays goes on as it
    // was; a clip that plays, or a slot that records, is suspending it.
    if (suspended_) {
      begins_ = true;
    }
    if (recordingSlot()) {
      endRecording(frame, time.firstTickFrom(frame), false);
    }
    playing_.reset();
    queued_.reset();
    suspended_ = false;
  }
}

void SessionLane::takeRecord(model::SlotId slot, std::int64_t grid)
    [[clang::nonblocking]] {
  if (recording_ && recording_->slot.assigned() && recording_->slot == slot) {
    // The slot that records, again: its recording ends, and its clip plays.
    if (!queued_ || queued_->action != Pending::EndRecord) {
      queued_ = Queued{
          .action = Pending::EndRecord,
          .clip = model::ClipId(),
          .grid = grid,
          .boundary = std::nullopt,
          .slot = slot,
      };
    }
  } else if (!queued_ || queued_->action != Pending::Record ||
             queued_->slot != slot) {
    queued_ = Queued{
        .action = Pending::Record,
        .clip = model::ClipId(),
        .grid = grid,
        .boundary = std::nullopt,
        .slot = slot,
    };
  }
}

void SessionLane::followArrangementRecord(const LaneBlock &block,
                                          const TimeMap &time)
    [[clang::nonblocking]] {
  // A slot clip that plays, or a slot that records or waits for its clip,
  // suspends the arrangement.
  const bool wanted = block.armed && block.arrangementRecord && !suspended_;
  const bool recordingArrangement = recording_.has_value() && !recordingSlot();
  if (recordingArrangement && !wanted) {
    endRecording(block.start, time.firstTickFrom(block.start), false);
  } else if (!recording_ && wanted) {
    const std::int64_t tick = block.starting && block.startTick
                                  ? *block.startTick
                                  : time.firstTickFrom(block.start);
    startRecording(model::SlotId(), block.start, tick);
  }
}

void SessionLane::startRecording(model::SlotId slot, std::int64_t frame,
                                 std::int64_t tick) [[clang::nonblocking]] {
  recording_ = Recording{.slot = slot, .since = tick};
  record({
      .kind = RecordEvent::Kind::Start,
      .frame = frame,
      .tick = tick,
      .slot = slot,
      .thenPlay = false,
      .atStop = false,
  });
}

void SessionLane::endRecording(std::int64_t frame, std::int64_t tick,
                               bool thenPlay) [[clang::nonblocking]] {
  // Called while recording: the callers check.
  const Recording ended = recording_.value_or(Recording{});
  // A recording lasts a tick at least.
  record({
      .kind = RecordEvent::Kind::End,
      .frame = frame,
      .tick = std::max(tick, ended.since + 1),
      .slot = ended.slot,
      .thenPlay = thenPlay,
      .atStop = false,
  });
  recording_.reset();
}

void SessionLane::walk(const LaneBlock &block, std::int64_t end,
                       const TimeMap &time,
                       std::span<const SlotClipTiming> clips)
    [[clang::nonblocking]] {
  for (std::int64_t cursor = block.start;;) {
    const Changes changes = changesFrom(cursor, time, clips);
    const std::int64_t next = std::min(
        {end, changes.queuedAt.value_or(end), changes.endsAt.value_or(end)});
    if (next > cursor) {
      push(segment(cursor, next, changes.entry));
    }
    if (next >= end) {
      return;
    }
    if (changes.endsAt == next) {
      clipEnded();
    }
    // A stop queued for the clip that just ended went with it.
    if (changes.queuedAt == next && queued_) {
      const Queued queued = *queued_;
      queued_.reset();
      take(queued, next);
    }
    cursor = next;
  }
}

SessionLane::Changes
SessionLane::changesFrom(std::int64_t cursor, const TimeMap &time,
                         std::span<const SlotClipTiming> clips)
    [[clang::nonblocking]] {
  Changes changes;
  // A launch of a clip the track no longer has, or has moved to another
  // slot, goes at once.
  if (queued_ && queued_->action == Pending::Launch) {
    const auto at = findSlotClip(clips, queued_->clip, queued_->slot);
    if (!at) {
      queued_.reset();
    } else {
      queued_->slot =
          std::next(clips.begin(), static_cast<std::ptrdiff_t>(*at))->slot;
    }
  }
  if (queued_) {
    if (!queued_->boundary) {
      // The first boundary on this frame or after it.
      const std::int64_t tick = time.firstTickFrom(cursor);
      // A recording that this ends started before the block that asked, so
      // the boundary lies after the one it started on.
      queued_->boundary =
          (tick + queued_->grid - 1) / queued_->grid * queued_->grid;
    }
    changes.queuedAt = std::max(time.frame(*queued_->boundary), cursor);
  }
  if (playing_) {
    if (!playing_->clip.assigned()) {
      // Waiting for the recorded clip: it plays as launched on its
      // boundary once it is in the slot.
      const auto arrived = findClipInSlot(clips, playing_->slot);
      if (!arrived) {
        return changes;
      }
      playing_->clip =
          std::next(clips.begin(), static_cast<std::ptrdiff_t>(*arrived))->clip;
    }
    const auto entry = findSlotClip(clips, playing_->clip, playing_->slot);
    if (!entry) {
      // A clip the track no longer has ends on this very frame.
      changes.endsAt = cursor;
      return changes;
    }
    changes.entry = *entry;
    const ClipTiming &timing =
        std::next(clips.begin(), static_cast<std::ptrdiff_t>(*entry))->timing;
    if (!timing.loops()) {
      changes.endsAt =
          std::max(time.frame(playing_->launch + timing.introTicks), cursor);
    }
  }
  return changes;
}

LaneSegment SessionLane::segment(std::int64_t from, std::int64_t to,
                                 std::size_t entry) [[clang::nonblocking]] {
  LaneSegment made{
      .from = from,
      .to = to,
      .source = suspended_ ? LaneSource::Silence : LaneSource::Arrangement,
      .clip = model::ClipId(),
      .clipIndex = 0,
      .launchTick = 0,
      .begins = std::exchange(begins_, false),
  };
  if (recording_) {
    made.source = LaneSource::Record;
    made.launchTick = recording_->since;
  } else if (playing_ && playing_->clip.assigned()) {
    made.source = LaneSource::Clip;
    made.clip = playing_->clip;
    made.clipIndex = entry;
    made.launchTick = playing_->launch;
  } else if (playing_) {
    // The recorded clip has not arrived yet.
    made.source = LaneSource::Silence;
  }
  return made;
}

void SessionLane::clipEnded() [[clang::nonblocking]] {
  playing_.reset();
  // Nothing is left to stop.
  if (queued_ && queued_->action == Pending::Stop) {
    queued_.reset();
  }
}

void SessionLane::take(const Queued &queued, std::int64_t frame)
    [[clang::nonblocking]] {
  // The walk has given the request its boundary.
  const std::int64_t boundary = queued.boundary.value_or(0);
  switch (queued.action) {
  case Pending::Stop:
    if (recording_) {
      endRecording(frame, boundary, false);
    }
    playing_.reset();
    break;
  case Pending::EndRecord:
    // Queued only while the slot records, and dropped when it stops.
    endRecording(frame, boundary, true);
    playing_ = Playing{
        .clip = model::ClipId(),
        .slot = queued.slot,
        .launch = boundary,
    };
    suspended_ = true;
    begins_ = true;
    break;
  case Pending::Record:
    if (recording_) {
      endRecording(frame, boundary, false);
    }
    playing_.reset();
    startRecording(queued.slot, frame, boundary);
    suspended_ = true;
    begins_ = true;
    break;
  case Pending::Launch:
    // The clip is there (changesFrom()).
    if (recording_) {
      endRecording(frame, boundary, false);
    }
    playing_ = Playing{
        .clip = queued.clip,
        .slot = queued.slot,
        .launch = boundary,
    };
    suspended_ = true;
    begins_ = true;
    break;
  }
}

LaneState SessionLane::state() const [[clang::nonblocking]] {
  LaneState state{
      .serial = serial_,
      .suspended = suspended_,
      .playing = std::nullopt,
      .launchTick = 0,
      .queued = LaneState::Queued::None,
      .queuedSlot = model::SlotId(),
      .queuedClip = model::ClipId(),
      .boundaryTick = std::nullopt,
      .remembered = remembered_,
      .recordNext = recordNext_,
      .recordingSlot = std::nullopt,
      .recordingArrangement = false,
      .recordingSince = 0,
      .awaiting = std::nullopt,
      .seen = 0,
  };
  if (playing_ && playing_->clip.assigned()) {
    state.playing = playing_->clip;
    state.launchTick = playing_->launch;
  } else if (playing_) {
    state.awaiting = playing_->slot;
    state.launchTick = playing_->launch;
  }
  if (recording_) {
    if (recording_->slot.assigned()) {
      state.recordingSlot = recording_->slot;
    } else {
      state.recordingArrangement = true;
    }
    state.recordingSince = recording_->since;
  }
  if (queued_) {
    // In the order of Pending.
    constexpr std::array<LaneState::Queued, 4> shown{
        LaneState::Queued::Launch,
        LaneState::Queued::Stop,
        LaneState::Queued::Record,
        LaneState::Queued::EndRecord,
    };
    state.queued = shown.at(static_cast<std::size_t>(queued_->action));
    state.queuedClip = queued_->clip;
    state.queuedSlot = queued_->slot;
    state.boundaryTick = queued_->boundary;
  }
  return state;
}

} // namespace lina::engine::internal
