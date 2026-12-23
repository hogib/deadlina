// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/audio_plan.hpp"

#include "lina/engine/internal/wide_math.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace lina::engine::internal {

namespace {

std::int64_t narrowed(Wide value) {
  constexpr Wide low = std::numeric_limits<std::int64_t>::min();
  constexpr Wide high = std::numeric_limits<std::int64_t>::max();
  return static_cast<std::int64_t>(std::clamp(value, low, high));
}

/// True for a device rate that is a whole number of frames per second, as
/// every real one is.
bool whole(double sampleRate) { return sampleRate == std::floor(sampleRate); }

/// File frames per output frame; whether that is exactly one; and whether
/// the file plays at its own speed, which is the same where the file's rate
/// is the device's.
struct Rate {
  double value{1.0};
  bool one{false};
  bool ownSpeed{false};
};

Rate rateOf(const AudioClipContent &clip, const TimeMap &time) {
  const double deviceRate = time.sampleRate();
  if (!clip.audio.followTempo) {
    const auto fileRate = static_cast<double>(clip.fileSampleRate);
    return {
        .value = fileRate / deviceRate,
        .one = fileRate == deviceRate,
        .ownSpeed = true,
    };
  }
  // Samples over ticks, over frames per tick, where a tick lasts
  // 60 * 100 / (hundredths * ticksPerQuarter) seconds.
  const auto &markers = clip.audio.warp.markers;
  const Wide samples = markers.back().sample - markers.front().sample;
  const Wide ticks = markers.back().tick.ticks - markers.front().tick.ticks;
  const Wide hundredths = time.tempo().hundredths();
  const Wide numerator = samples * hundredths * model::ticksPerQuarter;
  const double value = static_cast<double>(numerator) /
                       (static_cast<double>(ticks) * deviceRate * 6'000.0);
  const bool one = whole(deviceRate) &&
                   numerator == ticks * static_cast<Wide>(deviceRate) * 6'000;
  const bool ownSpeed = numerator == ticks * Wide{clip.fileSampleRate} * 6'000;
  return {.value = value, .one = one, .ownSpeed = ownSpeed};
}

double clampedRate(double rate) {
  return std::clamp(rate, 1.0 / maxPlaybackRate, maxPlaybackRate);
}

} // namespace

std::int64_t sampleAt(const model::WarpMap &warp, model::TickPosition content) {
  const auto &markers = warp.markers;
  // The segment that holds the position, or the nearest one when it lies
  // outside all of them.
  auto after = std::ranges::upper_bound(
      markers, content.ticks, {},
      [](const model::WarpMarker &marker) { return marker.tick.ticks; });
  after = std::clamp(after, markers.begin() + 1, markers.end() - 1);
  const model::WarpMarker &from = *(after - 1);
  const model::WarpMarker &to = *after;
  const Wide offset =
      Wide{content.ticks - from.tick.ticks} * Wide{to.sample - from.sample};
  return narrowed(
      Wide{from.sample} +
      roundedQuotient(offset, Wide{to.tick.ticks - from.tick.ticks}));
}

namespace {

/// The exact place a warp map pins a content position to, as a fraction of
/// file frames, held inside the region.
struct ExactSample {
  Wide numerator{0};
  Wide denominator{1};
};

ExactSample exactSampleAt(const model::WarpMap &warp,
                          model::TickPosition content,
                          const model::SampleRange &region) {
  const auto &markers = warp.markers;
  auto after = std::ranges::upper_bound(
      markers, content.ticks, {},
      [](const model::WarpMarker &marker) { return marker.tick.ticks; });
  after = std::clamp(after, markers.begin() + 1, markers.end() - 1);
  const model::WarpMarker &from = *(after - 1);
  const model::WarpMarker &to = *after;
  const Wide span = to.tick.ticks - from.tick.ticks;
  const Wide numerator =
      (Wide{from.sample} * span) +
      (Wide{content.ticks - from.tick.ticks} * Wide{to.sample - from.sample});
  if (numerator < Wide{region.start} * span) {
    return {.numerator = region.start, .denominator = 1};
  }
  if (numerator > Wide{region.end} * span) {
    return {.numerator = region.end, .denominator = 1};
  }
  return {.numerator = numerator, .denominator = span};
}

/// Of two numbers that are not negative.
Wide greatestDivisor(Wide a, Wide b) {
  while (b != 0) {
    const Wide rest = a % b;
    a = b;
    b = rest;
  }
  return a;
}

} // namespace

StreamTap locate(const ClipStream &stream, std::int64_t index) noexcept {
  const std::int64_t straight = stream.first + index;
  if (!stream.looped()) {
    return {
        .frame = straight,
        .tail = -1,
        .intoJoin = -1,
        .run = stream.regionEnd - straight,
    };
  }
  const std::int64_t lead = stream.loopEnd - stream.first;
  if (index < lead) {
    return {
        .frame = straight,
        .tail = -1,
        .intoJoin = -1,
        .run = stream.loopEnd - straight,
    };
  }
  // The repetition the frame is in: the last one that starts at or before
  // it. The estimate, rounded down, starts no later than the frame (a start
  // is its place rounded to the nearest frame, and that place is no later),
  // and is off by one at most.
  // A stream without the loop's exact place loops its whole frames.
  const bool exact = stream.loopLength > 0;
  const Wide scale = exact ? stream.loopScale : 1;
  const Wide length =
      exact ? stream.loopLength : Wide{stream.loopEnd - stream.loopStart};
  const Wide leadScaled = exact ? stream.loopLead : Wide{lead};
  const auto startOf = [&](Wide repetition) {
    return static_cast<std::int64_t>(
        roundedQuotient(leadScaled + (repetition * length), scale));
  };
  Wide repetition =
      std::max<Wide>(((Wide{index} * scale) - leadScaled) / length, 0);
  while (startOf(repetition + 1) <= index) {
    ++repetition;
  }
  const std::int64_t into = index - startOf(repetition);
  const std::int64_t next = startOf(repetition + 1);
  // A repetition one frame longer than the loop's frames plays on into the
  // frame after them, or holds the last frame of the region.
  const std::int64_t frame =
      std::min(stream.loopStart + into, stream.regionEnd - 1);
  if (into < stream.crossfade) {
    const std::int64_t tail = stream.loopEnd + into;
    return {
        .frame = frame,
        .tail = tail < stream.regionEnd ? tail : -1,
        .intoJoin = into,
        // A tail that runs out of the region part-way starts a new piece.
        .run = tail < stream.regionEnd
                   ? std::min(stream.crossfade,
                              stream.regionEnd - stream.loopEnd) -
                         into
                   : stream.crossfade - into,
    };
  }
  return {
      .frame = frame,
      .tail = -1,
      .intoJoin = -1,
      .run = std::min(next - index, stream.regionEnd - frame),
  };
}

JoinGains joinGains(std::int64_t into, std::int64_t crossfade) noexcept {
  const double where = (static_cast<double>(into) + 0.5) /
                       static_cast<double>(crossfade) * std::numbers::pi / 2.0;
  return {
      .in = static_cast<float>(std::sin(where)),
      .out = static_cast<float>(std::cos(where)),
  };
}

Playback playbackFor(const AudioClipContent &clip, const TimeMap &time) {
  Playback playback;
  const double db = clip.audio.gainDb;
  playback.gain = db <= model::silenceDb
                      ? 0.0F
                      : static_cast<float>(std::pow(10.0, db / 20.0));
  const Rate rate = rateOf(clip, time);
  playback.rate = clampedRate(rate.value);
  const bool stretch = clip.audio.stretchMode == model::StretchMode::Stretch;
  const std::int32_t cents = stretch ? clip.audio.transposeCents : 0;
  if (cents == 0 && rate.one) {
    playback.rendering = Rendering::Direct;
    playback.rate = 1.0;
    return playback;
  }
  // Repitch mode, and a file at its own speed but another rate than the
  // device: speed and pitch move together.
  if (!stretch || (cents == 0 && rate.ownSpeed)) {
    playback.rendering = Rendering::Resampled;
    return playback;
  }
  playback.rendering = Rendering::Stretched;
  const auto fileRate = static_cast<double>(clip.fileSampleRate);
  playback.pitchRatio =
      cents == 0 && fileRate == time.sampleRate()
          ? 1.0
          : clampedRate(std::pow(2.0, static_cast<double>(cents) / 1'200.0) *
                        fileRate / time.sampleRate());
  playback.stretchTempo = std::clamp(playback.rate / playback.pitchRatio,
                                     1.0 / maxStretchTempo, maxStretchTempo);
  return playback;
}

std::optional<ClipPlan> planClip(model::ClipId id, const AudioClipContent &clip,
                                 const TimeMap &time, bool inSlot,
                                 const JoinCheck &joins) {
  ClipPlan plan;
  plan.clip = id;
  plan.inSlot = inSlot;
  const model::SampleRange region = clip.audio.region;
  const auto inRegion = [&](model::TickPosition content) {
    return std::clamp(sampleAt(clip.audio.warp, content), region.start,
                      region.end);
  };
  ClipStream &stream = plan.stream;
  stream.first = inRegion(clip.extent.contentStart);
  stream.regionEnd = region.end;
  if (stream.first >= region.end) {
    return std::nullopt;
  }
  // The clip loops when the session's scheduler says it does (clipTiming,
  // session_pattern.hpp): its loop is on, has a length, and its content
  // starts before the loop's end, in ticks.
  const model::TickPosition loopEndTick = clip.loop.start + clip.loop.length;
  if (clip.loop.enabled && clip.loop.length.ticks > 0 &&
      clip.extent.contentStart.ticks < loopEndTick.ticks) {
    const ExactSample start =
        exactSampleAt(clip.audio.warp, clip.loop.start, region);
    const ExactSample end = exactSampleAt(clip.audio.warp, loopEndTick, region);
    // A loop wholly outside the region has nothing to repeat but silence,
    // which the stream gives once the region has run out.
    const bool outside =
        start.numerator == Wide{region.end} * start.denominator ||
        end.numerator == Wide{region.start} * end.denominator;
    if (!outside) {
      // To the nearest frames, and one frame at least: a loop shorter than
      // a frame repeats the frame it is in, or the region's last.
      std::int64_t loopStart = inRegion(clip.loop.start);
      std::int64_t loopEnd = inRegion(loopEndTick);
      if (loopEnd <= loopStart) {
        loopEnd = std::min(loopStart + 1, region.end);
        loopStart = loopEnd - 1;
      }
      stream.loopStart = loopStart;
      stream.loopEnd = loopEnd;
      // Over one denominator when both ends lie in one segment of the map.
      const Wide scale = start.denominator == end.denominator
                             ? start.denominator
                             : start.denominator * end.denominator;
      const Wide startScaled = start.numerator * (scale / start.denominator);
      const Wide endScaled = end.numerator * (scale / end.denominator);
      // The exact place where the loop lasts a frame or more; a shorter one
      // is played as its frame (ClipStream, with no length).
      if (endScaled - startScaled >= scale) {
        const Wide common = greatestDivisor(
            greatestDivisor(endScaled - startScaled, endScaled), scale);
        stream.loopScale = scale / common;
        stream.loopLength = (endScaled - startScaled) / common;
        stream.loopLead =
            (endScaled / common) - (Wide{stream.first} * stream.loopScale);
      }
      if (!joins(loopStart, loopEnd)) {
        stream.crossfade = std::min<std::int64_t>(
            std::llround(loopCrossfadeSeconds *
                         static_cast<double>(clip.fileSampleRate)),
            (loopEnd - loopStart) / 2);
      }
    }
  }

  if (inSlot) {
    plan.startFrame = 0;
    plan.endFrame =
        clip.loop.enabled && stream.looped()
            ? endless
            : std::max<std::int64_t>(time.frame(clip.extent.length.ticks), 1);
  } else {
    const std::int64_t position = clip.extent.position.ticks;
    plan.startFrame = time.frame(position);
    plan.endFrame = std::min(time.frame(position + clip.extent.length.ticks),
                             time.horizonFrame());
    if (plan.startFrame >= plan.endFrame) {
      return std::nullopt;
    }
  }
  plan.playback = playbackFor(clip, time);
  plan.fadeFrames = std::max<std::int64_t>(
      std::llround(edgeFadeSeconds * time.sampleRate()), 1);
  return plan;
}

} // namespace lina::engine::internal
