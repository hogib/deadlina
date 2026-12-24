// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/recorder.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>

namespace lina::engine::internal {

namespace {

std::size_t audioChunks(bool audio, double sampleRate) {
  if (!audio) {
    return 1;
  }
  return static_cast<std::size_t>(
      std::ceil(TakeRecorder::ringSeconds * sampleRate /
                static_cast<double>(AudioChunk::maxFrames)));
}

} // namespace

TakeRecorder::TakeRecorder(model::TrackId track, bool audio, double sampleRate)
    : audioRing_(audioChunks(audio, sampleRate)),
      midiRing_(audio ? 1 : midiCapacity), track_(track), audio_(audio),
      sampleRate_(sampleRate) {}

void TakeCapture::begin(TakeRecorder *recorder, const Block &block,
                        std::span<const RecordEvent> events,
                        std::int64_t latency, std::uint32_t channels,
                        const TimeMap &time) noexcept [[clang::nonblocking]] {
  if (recorder == nullptr) {
    return;
  }
  time_ = time;
  if (recorder != recorder_) {
    // Takes of other rings (made for another rate) cannot go on in these.
    takes_ = {};
    recorder_ = recorder;
  }
  for (const RecordEvent &event : events) {
    if (event.kind == RecordEvent::Kind::End) {
      endNewest(block, event);
    } else {
      startTake(*recorder, block, event, latency, channels);
    }
  }
}

void TakeCapture::endNewest(const Block &block,
                            const RecordEvent &event) noexcept
    [[clang::nonblocking]] {
  // The lane ends one recording before it starts the next: at most one
  // take is open.
  auto *const ending = std::ranges::find_if(
      takes_, [](const Take &take) { return take.used && take.end == open; });
  if (ending == takes_.end()) {
    return;
  }
  const std::int64_t end =
      event.atStop ? playedTo_
                   : event.frame + block.deviceStart - block.timelineStart;
  ending->end = std::max(end, ending->start);
  ending->endTick = event.tick;
  ending->thenPlay = event.thenPlay;
}

void TakeCapture::startTake(TakeRecorder &recorder, const Block &block,
                            const RecordEvent &event, std::int64_t latency,
                            std::uint32_t channels) noexcept
    [[clang::nonblocking]] {
  auto *const free = std::ranges::find(takes_, false, &Take::used);
  if (free == takes_.end()) {
    return;
  }
  *free = Take{
      .used = true,
      .number = nextNumber_++,
      .start = event.frame + block.deviceStart - block.timelineStart,
      .end = open,
      .latency = latency,
      .timelineStart = event.frame,
      .endTick = 0,
      .thenPlay = false,
      .channels = std::min<std::uint32_t>(channels, AudioChunk::maxChannels),
      .captured = 0,
      .lost = 0,
      .chunk = {},
  };
  free->chunk.take = free->number;
  const bool marked = recorder.marks().push({
      .kind = TakeMark::Kind::Start,
      .take = free->number,
      .tick = event.tick,
      .slot = event.slot,
      .channels = free->channels,
      .sampleRate = recorder.sampleRate(),
      .tempo = time_.tempo().hundredths(),
      .thenPlay = false,
      .count = 0,
      .lost = 0,
  });
  if (!marked) {
    // The writer cannot know of the take: it is not followed.
    free->used = false;
  }
}

void TakeCapture::captureAudio(TakeRecorder &recorder, const Block &block,
                               std::span<const float *const> channels) noexcept
    [[clang::nonblocking]] {
  if (channels.empty()) {
    return;
  }
  const std::int64_t blockEnd = block.deviceStart + block.length;
  const auto length = static_cast<std::size_t>(block.length);
  for (Take &take : takes_) {
    if (!take.used || take.channels == 0) {
      continue;
    }
    const std::int64_t from =
        std::max(take.start + take.latency, block.deviceStart);
    const std::int64_t to = take.end == open
                                ? blockEnd
                                : std::min(take.end + take.latency, blockEnd);
    for (std::int64_t frame = from; frame < to; ++frame) {
      const auto index = static_cast<std::size_t>(frame - block.deviceStart);
      const std::size_t base =
          static_cast<std::size_t>(take.chunk.frames) * take.channels;
      for (std::size_t channel = 0; channel < take.channels; ++channel) {
        // One channel given for two: on both.
        const float *source =
            *std::next(channels.begin(), static_cast<std::ptrdiff_t>(std::min(
                                             channel, channels.size() - 1)));
        take.chunk.samples.at(base + channel) =
            *std::next(std::span(source, length).begin(),
                       static_cast<std::ptrdiff_t>(index));
      }
      ++take.chunk.frames;
      if (take.chunk.frames == AudioChunk::maxFrames) {
        flushChunk(recorder, take);
      }
    }
  }
}

void TakeCapture::flushChunk(TakeRecorder &recorder, Take &take) noexcept
    [[clang::nonblocking]] {
  if (take.chunk.frames == 0 && take.silence == 0) {
    return;
  }
  // Frames lost before these are silence in their place.
  take.chunk.silenceBefore = take.silence;
  if (recorder.audio().push(take.chunk)) {
    take.captured += take.silence + take.chunk.frames;
    take.silence = 0;
  } else {
    take.lost += take.chunk.frames;
    take.silence += take.chunk.frames;
  }
  take.chunk.frames = 0;
}

void TakeCapture::captureMidi(TakeRecorder &recorder, const TimeMap &time,
                              std::int64_t deviceFrame,
                              const std::array<std::uint8_t, 3> &bytes) noexcept
    [[clang::nonblocking]] {
  for (Take &take : takes_) {
    if (!take.used || take.channels != 0) {
      continue;
    }
    const std::int64_t moment = deviceFrame - take.latency;
    if (moment < take.start || moment >= take.end) {
      continue;
    }
    const std::int64_t tick =
        time.firstTickFrom(take.timelineStart + (moment - take.start));
    if (recorder.midi().push(
            {.take = take.number, .tick = tick, .bytes = bytes})) {
      ++take.captured;
    } else {
      ++take.lost;
    }
  }
}

void TakeCapture::finish(TakeRecorder &recorder, const Block &block) noexcept
    [[clang::nonblocking]] {
  const std::int64_t blockEnd = block.deviceStart + block.length;
  if (block.playing) {
    playedTo_ = blockEnd;
  }
  for (Take &take : takes_) {
    if (!take.used || take.end == open || blockEnd < take.end + take.latency) {
      continue;
    }
    // A mark that does not fit is said again after the next block.
    if (end(recorder, take, false)) {
      take.used = false;
    }
  }
}

bool TakeCapture::end(TakeRecorder &recorder, Take &take,
                      bool cutShort) noexcept [[clang::nonblocking]] {
  flushChunk(recorder, take);
  // Silence still owed goes on its own; if it does not fit either, the take
  // is that much shorter.
  flushChunk(recorder, take);
  return recorder.marks().push({
      .kind = TakeMark::Kind::End,
      .take = take.number,
      .tick = take.endTick,
      .slot = model::SlotId(),
      .channels = take.channels,
      .sampleRate = recorder.sampleRate(),
      .thenPlay = take.thenPlay,
      .count = take.captured,
      .lost = take.lost,
      .cutShort = cutShort,
  });
}

void TakeCapture::abort(TakeRecorder *current) noexcept {
  if (recorder_ != nullptr && recorder_ == current) {
    for (Take &take : takes_) {
      if (!take.used) {
        continue;
      }
      // What was played, as far as it arrived: audio as captured, MIDI up to
      // the last block played less the delay.
      const std::int64_t arrived =
          take.channels != 0
              ? static_cast<std::int64_t>(take.captured + take.silence +
                                          take.chunk.frames)
              : playedTo_ - take.latency - take.start;
      const std::int64_t meant =
          take.end == open ? INT64_MAX : take.end - take.start;
      // A take ends here only before it would have ended by itself.
      const std::int64_t played = std::clamp<std::int64_t>(arrived, 0, meant);
      take.endTick = time_.firstTickFrom(take.timelineStart + played);
      take.thenPlay = false;
      std::ignore = end(*current, take, true);
    }
  }
  takes_ = {};
  recorder_ = nullptr;
}

std::size_t TakeCapture::active() const noexcept [[clang::nonblocking]] {
  return static_cast<std::size_t>(
      std::ranges::count(takes_, true, &Take::used));
}

} // namespace lina::engine::internal
