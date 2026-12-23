// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/model/source_tempo.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <variant>

namespace lina::model {

namespace {

constexpr double secondsPerMinute = 60.0;

// 128-bit integers are a compiler extension that both supported compilers
// have.
__extension__ using Wide = __int128;

// Ticks for a real number of them, when that is a storable duration.
std::optional<TickDuration> storableTicks(double ticks) {
  if (!std::isfinite(ticks) || ticks < 0.5 ||
      ticks >= static_cast<double>(maxTicks)) {
    return std::nullopt;
  }
  return TickDuration{std::llround(ticks)};
}

// Scales `ticks` by `to / from`, to the nearest tick, without overflow:
// both factors are at most 2^53.
std::int64_t scaled(std::int64_t ticks, std::int64_t to, std::int64_t from) {
  const Wide product = static_cast<Wide>(ticks) * to;
  const Wide half = from / 2;
  return static_cast<std::int64_t>((product + half) / from);
}

// Every audio clip of the project, with the track it is on and whether it
// lies in a slot.
template <class Each> void forEachAudioClip(const Project &project, Each each) {
  for (const Track &track : project.tracks) {
    for (const Slot &slot : track.slots) {
      if (slot.clip.has_value() &&
          std::holds_alternative<AudioContent>(slot.clip->content)) {
        each(track, *slot.clip, true);
      }
    }
    for (const Clip &clip : track.arrangement) {
      if (std::holds_alternative<AudioContent>(clip.content)) {
        each(track, clip, false);
      }
    }
  }
}

// Where the next clip on the arrangement of `track` begins after `clip`, or
// the end of storable time when none does.
std::int64_t nextClipStart(const Track &track, const Clip &clip) {
  for (const Clip &other : track.arrangement) {
    if (other.extent.position > clip.extent.position) {
      return other.extent.position.ticks;
    }
  }
  return maxTicks;
}

} // namespace

WarpSpan warpSpan(const WarpMap &warp) {
  const WarpMarker &first = warp.markers.front();
  const WarpMarker &last = warp.markers.back();
  return {
      .samples = last.sample - first.sample,
      .ticks = last.tick - first.tick,
  };
}

double sourceTempo(const WarpMap &warp, std::uint32_t sampleRate) {
  const WarpSpan span = warpSpan(warp);
  const double quarters = static_cast<double>(span.ticks.ticks) /
                          static_cast<double>(ticksPerQuarter);
  const double seconds =
      static_cast<double>(span.samples) / static_cast<double>(sampleRate);
  return quarters * secondsPerMinute / seconds;
}

std::optional<TickDuration> spanAtTempo(std::int64_t samples,
                                        std::uint32_t sampleRate,
                                        double beatsPerMinute) {
  if (samples <= 0 || sampleRate == 0 || !(beatsPerMinute > 0.0)) {
    return std::nullopt;
  }
  const double seconds =
      static_cast<double>(samples) / static_cast<double>(sampleRate);
  return storableTicks(seconds * beatsPerMinute / secondsPerMinute *
                       static_cast<double>(ticksPerQuarter));
}

std::optional<TickDuration> spanFromFile(const FileTempo &tempo,
                                         std::int64_t samples,
                                         std::uint32_t sampleRate) {
  constexpr std::int64_t mostBeats = maxTicks / ticksPerQuarter;
  if (tempo.beats > 0 && tempo.beats <= mostBeats) {
    return TickDuration{tempo.beats * ticksPerQuarter};
  }
  return spanAtTempo(samples, sampleRate, tempo.beatsPerMinute);
}

TickDuration guessedSpan(std::int64_t samples, std::uint32_t sampleRate,
                         Tempo projectTempo, TimeSignature signature) {
  const TickDuration bar = signature.barLength();
  const double barQuarters =
      static_cast<double>(bar.ticks) / static_cast<double>(ticksPerQuarter);
  const double seconds =
      static_cast<double>(std::max<std::int64_t>(samples, 1)) /
      static_cast<double>(std::max<std::uint32_t>(sampleRate, 1));
  // The tempo of n bars is n times the tempo of one; the best n is next to
  // the real number of bars the region lasts at the project tempo.
  const double barTempo = barQuarters * secondsPerMinute / seconds;
  const double ideal = projectTempo.beatsPerMinute() / barTempo;
  const std::int64_t mostBars = maxTicks / bar.ticks;
  const auto below = std::clamp<std::int64_t>(
      static_cast<std::int64_t>(std::floor(std::min(
          ideal,
          static_cast<double>(std::numeric_limits<std::int32_t>::max())))),
      1, mostBars);
  const std::int64_t above = std::min(below + 1, mostBars);
  const double belowDistance = std::abs(
      (static_cast<double>(below) * barTempo) - projectTempo.beatsPerMinute());
  const double aboveDistance = std::abs(
      (static_cast<double>(above) * barTempo) - projectTempo.beatsPerMinute());
  return bar * (aboveDistance < belowDistance ? above : below);
}

WarpMap warpForRegion(SampleRange region, TickDuration span,
                      SourceTempoOrigin origin) {
  return {
      .markers =
          {
              {.sample = region.start, .tick = {}},
              {.sample = region.end, .tick = TickPosition{span.ticks}},
          },
      .origin = origin,
  };
}

std::optional<WarpMap> retimed(const WarpMap &warp, TickDuration span,
                               SourceTempoOrigin origin) {
  const WarpSpan old = warpSpan(warp);
  if (!isStorable(span)) {
    return std::nullopt;
  }
  WarpMap result = warp;
  result.origin = origin;
  const std::int64_t first = warp.markers.front().tick.ticks;
  for (WarpMarker &marker : result.markers) {
    const std::int64_t offset =
        scaled(marker.tick.ticks - first, span.ticks, old.ticks.ticks);
    if (first + offset > maxTicks) {
      return std::nullopt;
    }
    marker.tick = TickPosition{first + offset};
  }
  for (std::size_t index = 1; index < result.markers.size(); ++index) {
    if (result.markers.at(index - 1).tick >= result.markers.at(index).tick) {
      return std::nullopt;
    }
  }
  return result;
}

std::optional<WarpMap> withSourceTempo(const WarpMap &warp,
                                       std::uint32_t sampleRate,
                                       double beatsPerMinute) {
  const std::optional<TickDuration> span =
      spanAtTempo(warpSpan(warp).samples, sampleRate, beatsPerMinute);
  if (!span.has_value()) {
    return std::nullopt;
  }
  return retimed(warp, *span, SourceTempoOrigin::Manual);
}

std::optional<WarpMap> withSourceLength(const WarpMap &warp,
                                        TickDuration span) {
  return retimed(warp, span, SourceTempoOrigin::Manual);
}

std::optional<WarpMap> halvedTempo(const WarpMap &warp) {
  const TickDuration span = warpSpan(warp).ticks;
  return retimed(warp, TickDuration{(span.ticks + 1) / 2},
                 SourceTempoOrigin::Manual);
}

std::optional<WarpMap> doubledTempo(const WarpMap &warp) {
  const TickDuration span = warpSpan(warp).ticks;
  if (span.ticks > maxTicks / 2) {
    return std::nullopt;
  }
  return retimed(warp, span * 2, SourceTempoOrigin::Manual);
}

std::vector<Command> detectedTempoCommands(const Project &project,
                                           MediaId media,
                                           double beatsPerMinute) {
  std::vector<Command> commands;
  const MediaReference *reference = findMedia(project, media);
  if (reference == nullptr) {
    return commands;
  }
  forEachAudioClip(project, [&](const Track &track, const Clip &clip,
                                bool inSlot) {
    const auto &audio = std::get<AudioContent>(clip.content);
    if (audio.media != media ||
        audio.warp.origin != SourceTempoOrigin::Guessed) {
      return;
    }
    const WarpSpan old = warpSpan(audio.warp);
    const std::optional<TickDuration> span =
        spanAtTempo(old.samples, reference->sampleRate, beatsPerMinute);
    if (!span.has_value()) {
      return;
    }
    const std::optional<WarpMap> warp =
        retimed(audio.warp, *span, SourceTempoOrigin::Detected);
    if (!warp.has_value()) {
      return;
    }
    commands.emplace_back(
        SetClipProperty{.clip = clip.id, .property = WarpValue{*warp}});

    const TickPosition first = audio.warp.markers.front().tick;
    if (clip.extent.contentStart == first && clip.extent.length == old.ticks) {
      // Clear of the next clip is inside storable time, and a slot clip sits
      // at zero.
      const bool clear = inSlot || clip.extent.position.ticks + span->ticks <=
                                       nextClipStart(track, clip);
      if (clear) {
        ClipExtent extent = clip.extent;
        extent.length = *span;
        commands.emplace_back(
            SetClipProperty{.clip = clip.id, .property = ExtentValue{extent}});
      }
    }
    if (clip.loop.start == first && clip.loop.length == old.ticks) {
      LoopSettings loop = clip.loop;
      loop.length = *span;
      commands.emplace_back(
          SetClipProperty{.clip = clip.id, .property = LoopValue{loop}});
    }
  });
  return commands;
}

} // namespace lina::model
