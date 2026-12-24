// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/session_control.hpp"

#include <algorithm>

namespace lina::engine::internal {

namespace {

// The words of a lane's published state.
constexpr std::size_t serialWord = 0;
constexpr std::size_t flagsWord = 1;
constexpr std::size_t playingWord = 2;
constexpr std::size_t launchWord = 3;
constexpr std::size_t queuedWord = 4;
constexpr std::size_t boundaryWord = 5;
constexpr std::size_t rememberedWord = 6;
constexpr std::size_t seenWord = 7;
constexpr std::size_t queuedSlotWord = 8;
constexpr std::size_t recordNextWord = 9;
constexpr std::size_t recordingSlotWord = 10;
constexpr std::size_t recordingSinceWord = 11;
constexpr std::size_t awaitingWord = 12;

constexpr std::uint64_t playingFlag = 1U << 0U;
constexpr std::uint64_t launchFlag = 1U << 1U;
constexpr std::uint64_t stopFlag = 1U << 2U;
constexpr std::uint64_t boundaryFlag = 1U << 3U;
constexpr std::uint64_t suspendedFlag = 1U << 4U;
constexpr std::uint64_t rememberedFlag = 1U << 5U;
constexpr std::uint64_t recordFlag = 1U << 6U;
constexpr std::uint64_t endRecordFlag = 1U << 7U;
constexpr std::uint64_t recordNextFlag = 1U << 8U;
constexpr std::uint64_t recordingSlotFlag = 1U << 9U;
constexpr std::uint64_t recordingArrangementFlag = 1U << 10U;
constexpr std::uint64_t awaitingFlag = 1U << 11U;

bool has(std::uint64_t flags, std::uint64_t flag) {
  return (flags & flag) != 0;
}

} // namespace

std::uint64_t SessionControl::post(std::span<const Post> posts) {
  if (posts.empty()) {
    return serial_;
  }
  auto table = std::make_unique<Table>();
  if (!tables_.empty()) {
    table->lanes = tables_.back()->lanes;
  }
  table->serial = serial_ + posts.size();
  for (const Post &post : posts) {
    LaneIntent intent = post.intent;
    intent.serial = ++serial_;
    const auto found = std::ranges::lower_bound(
        table->lanes, post.track.value, {},
        [](const auto &lane) { return lane.first.value; });
    if (found != table->lanes.end() && found->first == post.track) {
      found->second = intent;
    } else {
      table->lanes.insert(found, {post.track, intent});
    }
  }
  publish(std::move(table));
  return serial_;
}

void SessionControl::forget(std::span<const model::TrackId> tracks) {
  if (tables_.empty() || tracks.empty()) {
    return;
  }
  auto table = std::make_unique<Table>(*tables_.back());
  std::erase_if(table->lanes, [&](const auto &lane) {
    return std::ranges::find(tracks, lane.first) != tracks.end();
  });
  publish(std::move(table));
}

void SessionControl::clear() {
  auto table = std::make_unique<Table>();
  table->serial = serial_;
  publish(std::move(table));
}

void SessionControl::publish(std::unique_ptr<Table> table) {
  const Table *raw = table.get();
  tables_.push_back(std::move(table));
  current_.store(raw);
  retire();
}

void SessionControl::retire() {
  // Stored before this is loaded, in one total order with the device
  // thread's store of the mark and its second load (beginBlock()).
  const Table *used = inUse_.load();
  // Called after a post: there is a newest table.
  const Table *newest = tables_.back().get();
  std::erase_if(tables_, [newest, used](const std::unique_ptr<const Table> &t) {
    return t.get() != newest && t.get() != used;
  });
}

void SessionControl::beginBlock() [[clang::nonblocking]] {
  const Table *latest = current_.load();
  for (;;) {
    inUse_.store(latest);
    const Table *again = current_.load();
    if (again == latest) {
      break;
    }
    latest = again;
  }
  block_.store(latest, std::memory_order_release);
}

const LaneIntent *SessionControl::intentFor(model::TrackId track) const
    [[clang::nonblocking]] {
  const Table *table = block_.load(std::memory_order_acquire);
  if (table == nullptr) {
    return nullptr;
  }
  const auto found = std::ranges::lower_bound(
      table->lanes, track.value, {},
      [](const auto &lane) { return lane.first.value; });
  return found != table->lanes.end() && found->first == track ? &found->second
                                                              : nullptr;
}

std::uint64_t SessionControl::blockSerial() const [[clang::nonblocking]] {
  const Table *table = block_.load(std::memory_order_acquire);
  return table == nullptr ? 0 : table->serial;
}

const LanePlan &LaneDriver::advance(const LaneBlock &block, const TimeMap &time,
                                    std::span<const SlotClipTiming> clips)
    [[clang::nonblocking]] {
  if (control_ != nullptr && control_->rendering()) {
    // A render plays the arrangement alone and leaves the lane as it was.
    renderPlan_.playing = block.playing;
    renderPlan_.count = 1;
    renderPlan_.recordCount = 0;
    renderPlan_.segments.at(0) = {
        .from = block.start,
        .to = block.start + block.length,
        // Read only while the plan plays.
        .source = LaneSource::Arrangement,
        .clip = model::ClipId(),
        .clipIndex = 0,
        .launchTick = 0,
        .begins = block.starting,
    };
    return renderPlan_;
  }
  const LaneIntent *intent =
      control_ == nullptr ? nullptr : control_->intentFor(track_);
  const LanePlan &plan = lane_.advance(intent, block, time, clips);
  const LaneState state = lane_.state();
  std::uint64_t flags = state.suspended ? suspendedFlag : 0;
  flags |= state.playing ? playingFlag : 0;
  flags |= state.queued == LaneState::Queued::Launch ? launchFlag : 0;
  flags |= state.queued == LaneState::Queued::Stop ? stopFlag : 0;
  flags |= state.queued == LaneState::Queued::Record ? recordFlag : 0;
  flags |= state.queued == LaneState::Queued::EndRecord ? endRecordFlag : 0;
  flags |= state.boundaryTick ? boundaryFlag : 0;
  flags |= state.remembered ? rememberedFlag : 0;
  flags |= state.recordNext ? recordNextFlag : 0;
  flags |= state.recordingSlot ? recordingSlotFlag : 0;
  flags |= state.recordingArrangement ? recordingArrangementFlag : 0;
  flags |= state.awaiting ? awaitingFlag : 0;
  published_.store({
      state.serial,
      flags,
      state.playing.value_or(model::ClipId{}).value,
      static_cast<std::uint64_t>(state.launchTick),
      state.queuedClip.value,
      static_cast<std::uint64_t>(state.boundaryTick.value_or(0)),
      state.remembered.value_or(model::ClipId{}).value,
      control_ == nullptr ? 0 : control_->blockSerial(),
      state.queuedSlot.value,
      state.recordNext.value_or(model::SlotId{}).value,
      state.recordingSlot.value_or(model::SlotId{}).value,
      static_cast<std::uint64_t>(state.recordingSince),
      state.awaiting.value_or(model::SlotId{}).value,
  });
  return plan;
}

LaneState LaneDriver::state() const {
  const auto words = published_.load();
  const std::uint64_t flags = words.at(flagsWord);
  LaneState state{
      .serial = words.at(serialWord),
      .suspended = has(flags, suspendedFlag),
      .playing = std::nullopt,
      .launchTick = static_cast<std::int64_t>(words.at(launchWord)),
      .queued = LaneState::Queued::None,
      .queuedSlot = model::SlotId{words.at(queuedSlotWord)},
      .queuedClip = model::ClipId{words.at(queuedWord)},
      .boundaryTick = std::nullopt,
      .remembered = std::nullopt,
      .recordNext = std::nullopt,
      .recordingSlot = std::nullopt,
      .recordingArrangement = has(flags, recordingArrangementFlag),
      .recordingSince = static_cast<std::int64_t>(words.at(recordingSinceWord)),
      .awaiting = std::nullopt,
      .seen = words.at(seenWord),
  };
  if (has(flags, playingFlag)) {
    state.playing = model::ClipId{words.at(playingWord)};
  }
  if (has(flags, launchFlag)) {
    state.queued = LaneState::Queued::Launch;
  } else if (has(flags, stopFlag)) {
    state.queued = LaneState::Queued::Stop;
  } else if (has(flags, recordFlag)) {
    state.queued = LaneState::Queued::Record;
  } else if (has(flags, endRecordFlag)) {
    state.queued = LaneState::Queued::EndRecord;
  }
  if (has(flags, boundaryFlag)) {
    state.boundaryTick = static_cast<std::int64_t>(words.at(boundaryWord));
  }
  if (has(flags, rememberedFlag)) {
    state.remembered = model::ClipId{words.at(rememberedWord)};
  }
  if (has(flags, recordNextFlag)) {
    state.recordNext = model::SlotId{words.at(recordNextWord)};
  }
  if (has(flags, recordingSlotFlag)) {
    state.recordingSlot = model::SlotId{words.at(recordingSlotWord)};
  }
  if (has(flags, awaitingFlag)) {
    state.awaiting = model::SlotId{words.at(awaitingWord)};
  }
  return state;
}

} // namespace lina::engine::internal
