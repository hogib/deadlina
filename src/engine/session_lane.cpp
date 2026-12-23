// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/session_lane.hpp"

#include <algorithm>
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

const LanePlan &
SessionLane::advance(const LaneIntent *intent, const LaneBlock &block,
                     const TimeMap &time, std::span<const SlotClipTiming> clips)
    [[clang::nonblocking]] {
  plan_.count = 0;
  plan_.playing = block.playing;
  const std::int64_t end = block.start + block.length;
  bool fresh = intent != nullptr && intent->serial != serial_;
  if (fresh) {
    serial_ = intent->serial;
  }
  if (!block.playing) {
    if (wasPlaying_) {
      transportStopped();
    }
    wasPlaying_ = false;
    // Only what played is remembered: a launch made while playing that
    // reaches a stopped transport goes as a queued launch goes.
    if (fresh &&
        (intent->forNextStart || intent->action != LaneAction::Launch)) {
      takeWhileStopped(*intent);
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
      transportStopped();
    }
    if (fresh && intent->forNextStart) {
      takeWhileStopped(*intent);
      fresh = false;
    }
    begins_ = true;
    if (remembered_) {
      queued_ = Queued{
          .action = LaneAction::Launch,
          .clip = *remembered_,
          .grid = 1,
          .boundary = std::nullopt,
      };
      remembered_.reset();
    }
  }
  wasPlaying_ = true;
  if (fresh) {
    takeWhilePlaying(*intent);
  }
  walk(block.start, end, time, clips);
  return plan_;
}

void SessionLane::transportStopped() [[clang::nonblocking]] {
  const bool stopQueued =
      queued_.has_value() && queued_->action == LaneAction::Stop;
  if (playing_ && !stopQueued) {
    remembered_ = playing_->clip;
  } else {
    remembered_.reset();
  }
  playing_.reset();
  queued_.reset();
}

void SessionLane::takeWhileStopped(const LaneIntent &intent)
    [[clang::nonblocking]] {
  // Every request forgets the clip that would start, and a launch names
  // another.
  remembered_.reset();
  if (intent.action == LaneAction::Launch) {
    remembered_ = intent.clip;
  } else if (intent.action == LaneAction::BackToArrangement) {
    suspended_ = false;
  }
}

void SessionLane::takeWhilePlaying(const LaneIntent &intent)
    [[clang::nonblocking]] {
  const std::int64_t grid = std::max<std::int64_t>(intent.gridTicks, 1);
  if (intent.action == LaneAction::Launch) {
    const bool queuedAlready = queued_ &&
                               queued_->action == LaneAction::Launch &&
                               queued_->clip == intent.clip;
    if (!queuedAlready) {
      queued_ = Queued{
          .action = LaneAction::Launch,
          .clip = intent.clip,
          .grid = grid,
          .boundary = std::nullopt,
      };
    }
  } else if (intent.action == LaneAction::Stop) {
    if (!playing_) {
      queued_.reset();
    } else if (!queued_ || queued_->action != LaneAction::Stop) {
      queued_ = Queued{
          .action = LaneAction::Stop,
          .clip = model::ClipId(),
          .grid = grid,
          .boundary = std::nullopt,
      };
    }
  } else {
    // Back to arrangement. An arrangement that already plays goes on as it
    // was; a clip that plays is suspending it.
    if (suspended_) {
      begins_ = true;
    }
    playing_.reset();
    queued_.reset();
    suspended_ = false;
  }
}

void SessionLane::walk(std::int64_t start, std::int64_t end,
                       const TimeMap &time,
                       std::span<const SlotClipTiming> clips)
    [[clang::nonblocking]] {
  for (std::int64_t cursor = start;;) {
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
      take(*queued_);
      queued_.reset();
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
  if (queued_ && queued_->action == LaneAction::Launch) {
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
      queued_->boundary =
          (tick + queued_->grid - 1) / queued_->grid * queued_->grid;
    }
    changes.queuedAt = std::max(time.frame(*queued_->boundary), cursor);
  }
  if (playing_) {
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
  if (playing_) {
    made.source = LaneSource::Clip;
    made.clip = playing_->clip;
    made.clipIndex = entry;
    made.launchTick = playing_->launch;
  }
  return made;
}

void SessionLane::clipEnded() [[clang::nonblocking]] {
  playing_.reset();
  // Nothing is left to stop.
  if (queued_ && queued_->action == LaneAction::Stop) {
    queued_.reset();
  }
}

void SessionLane::take(const Queued &queued) [[clang::nonblocking]] {
  if (queued.action == LaneAction::Stop) {
    playing_.reset();
  } else {
    // The clip is there (changesFrom()), and the walk has given the request
    // its boundary.
    playing_ = Playing{
        .clip = queued.clip,
        .slot = queued.slot,
        .launch = queued.boundary.value_or(0),
    };
    suspended_ = true;
    begins_ = true;
  }
}

LaneState SessionLane::state() const [[clang::nonblocking]] {
  LaneState state{
      .serial = serial_,
      .suspended = suspended_,
      .playing = std::nullopt,
      .launchTick = 0,
      .queued = LaneState::Queued::None,
      .queuedClip = model::ClipId(),
      .boundaryTick = std::nullopt,
      .remembered = remembered_,
      .seen = 0,
  };
  if (playing_) {
    state.playing = playing_->clip;
    state.launchTick = playing_->launch;
  }
  if (queued_) {
    state.queued = queued_->action == LaneAction::Stop
                       ? LaneState::Queued::Stop
                       : LaneState::Queued::Launch;
    state.queuedClip = queued_->clip;
    state.boundaryTick = queued_->boundary;
  }
  return state;
}

} // namespace lina::engine::internal
