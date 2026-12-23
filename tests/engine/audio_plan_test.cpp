// SPDX-License-Identifier: GPL-3.0-or-later
//
// What an audio clip plays (audio_plan.hpp), worked out from the document,
// without an engine.

#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/audio_plan.hpp"
#include "lina/engine/internal/wide_math.hpp"
#include "support/builders.hpp"

#include <cstdint>
#include <optional>
#include <vector>

using namespace lina::engine::internal;
using namespace lina::model;
using lina::model::testing::beat;
using lina::model::testing::beats;

namespace {

/// The value a test needs to go on with, which must be there.
template <class Holder> auto required(const Holder &holder) {
  using Value = Holder::value_type;
  REQUIRE(holder.has_value());
  return holder.value_or(Value{});
}

/// 120 beats per minute at 48 kHz: 24000 frames to the quarter note.
TimeMap plainTime() { return {Tempo{}, 48'000.0}; }
constexpr std::int64_t quarter = 24'000;

/// A clip of a 48 kHz file whose samples 0 to 96000 are pinned to four
/// quarter notes: 24000 samples to the quarter note, as on the arrangement.
AudioClipContent clipOf(TickPosition position, TickDuration length) {
  AudioClipContent clip;
  clip.extent = {.position = position, .length = length, .contentStart = {}};
  clip.audio.region = {.start = 0, .end = 96'000};
  clip.audio.warp.markers = {
      {.sample = 0, .tick = {}},
      {.sample = 96'000, .tick = beat(4)},
  };
  clip.fileSampleRate = 48'000;
  return clip;
}

} // namespace

TEST_CASE("the warp map gives the sample at a content position",
          "[audio-plan]") {
  WarpMap warp;
  warp.markers = {
      {.sample = 1'000, .tick = beat(1)},
      {.sample = 49'000, .tick = beat(3)},
      {.sample = 50'000, .tick = beat(4)},
  };
  CHECK(sampleAt(warp, beat(1)) == 1'000);
  CHECK(sampleAt(warp, beat(2)) == 25'000);
  CHECK(sampleAt(warp, beat(3)) == 49'000);
  CHECK(sampleAt(warp, TickPosition{beat(3).ticks + (ticksPerQuarter / 2)}) ==
        49'500);
  CHECK(sampleAt(warp, beat(4)) == 50'000);
  // Outside the markers the outer segments carry on.
  CHECK(sampleAt(warp, beat(0)) == -23'000);
  CHECK(sampleAt(warp, beat(6)) == 52'000);
  // To the nearest sample: a tick is 100/63 of a sample in the first segment,
  // so 5 ticks are 7.94 samples and 6 ticks are 9.52.
  CHECK(sampleAt(warp, TickPosition{beat(1).ticks + 5}) == 1'008);
  CHECK(sampleAt(warp, TickPosition{beat(1).ticks + 6}) == 1'010);
  CHECK(sampleAt(warp, TickPosition{beat(1).ticks - 5}) == 992);
}

TEST_CASE("the sample at a position stays in range at the limits",
          "[audio-plan]") {
  constexpr std::int64_t twoToThe62 = 4'611'686'018'427'387'904;
  WarpMap steep;
  steep.markers = {
      {.sample = 0, .tick = {}},
      {.sample = twoToThe62, .tick = TickPosition{1}},
  };
  CHECK(sampleAt(steep, TickPosition{1}) == twoToThe62);
  // Far beyond what 64 bits hold: held at the largest value.
  CHECK(sampleAt(steep, TickPosition{maxTicks}) ==
        std::numeric_limits<std::int64_t>::max());
}

namespace {

/// Every join counts as clean, or none does.
const JoinCheck clean = [](std::int64_t, std::int64_t) { return true; };
const JoinCheck stepped = [](std::int64_t, std::int64_t) { return false; };

std::optional<ClipPlan> plan(const AudioClipContent &clip,
                             const TimeMap &time = plainTime(),
                             bool inSlot = false,
                             const JoinCheck &joins = clean) {
  return planClip(ClipId{7}, clip, time, inSlot, joins);
}

} // namespace

TEST_CASE("a clip's stream runs through its region from the content start",
          "[audio-plan]") {
  AudioClipContent clip = clipOf(beat(1), beats(4));
  clip.extent.contentStart = TickPosition{ticksPerQuarter / 2};
  clip.audio.region = {.start = 0, .end = 60'000};
  const auto planned = required(plan(clip));
  CHECK(planned.clip == ClipId{7});
  CHECK(!planned.inSlot);
  CHECK(planned.startFrame == quarter);
  CHECK(planned.endFrame == 5 * quarter);
  CHECK(planned.stream == ClipStream{.first = 12'000, .regionEnd = 60'000});
  CHECK(planned.stream.length() == 48'000);
  CHECK(!planned.stream.looped());
  // At 48 kHz, 2 ms of fade.
  CHECK(planned.fadeFrames == 96);
  CHECK(locate(planned.stream, 0) ==
        StreamTap{.frame = 12'000, .tail = -1, .intoJoin = -1, .run = 48'000});
  CHECK(locate(planned.stream, 47'999).run == 1);

  // A content start at or past the region's end plays nothing.
  clip.extent.contentStart = beat(3);
  CHECK(!plan(clip).has_value());
}

TEST_CASE("a looped stream repeats its loop, crossfading joins that step",
          "[audio-plan]") {
  AudioClipContent clip = clipOf(beat(0), beats(8));
  // Samples 24000 to 72000.
  clip.loop = {.enabled = true, .start = beat(1), .length = beats(2)};

  const auto smooth = required(plan(clip));
  const ClipStream &loop = smooth.stream;
  CHECK(loop.looped());
  CHECK(loop.length() == endless);
  CHECK(loop.loopStart == 24'000);
  CHECK(loop.loopEnd == 72'000);
  CHECK(loop.crossfade == 0);
  // The lead-in, then the loop over and over.
  CHECK(locate(loop, 0) ==
        StreamTap{.frame = 0, .tail = -1, .intoJoin = -1, .run = 72'000});
  CHECK(locate(loop, 72'000) ==
        StreamTap{.frame = 24'000, .tail = -1, .intoJoin = -1, .run = 48'000});
  CHECK(locate(loop, 72'000 + (5 * 48'000) + 17).frame == 24'017);

  const auto joined = required(plan(clip, plainTime(), false, stepped));
  const ClipStream &stream = joined.stream;
  // 4 ms at 48 kHz.
  CHECK(stream.crossfade == 192);
  CHECK(locate(stream, 72'000) ==
        StreamTap{.frame = 24'000, .tail = 72'000, .intoJoin = 0, .run = 192});
  CHECK(locate(stream, 72'000 + 191) ==
        StreamTap{.frame = 24'191, .tail = 72'191, .intoJoin = 191, .run = 1});
  CHECK(locate(stream, 72'000 + 192) ==
        StreamTap{.frame = 24'192, .tail = -1, .intoJoin = -1, .run = 47'808});
  // The first pass through the loop has no join.
  CHECK(locate(stream, 24'000).intoJoin == -1);

  // A tail that runs out of the region part-way: what lies past the region
  // is silence.
  clip.audio.region = {.start = 0, .end = 72'100};
  const auto cut = required(plan(clip, plainTime(), false, stepped));
  CHECK(locate(cut.stream, 72'000) ==
        StreamTap{.frame = 24'000, .tail = 72'000, .intoJoin = 0, .run = 100});
  CHECK(locate(cut.stream, 72'100) ==
        StreamTap{.frame = 24'100, .tail = -1, .intoJoin = 100, .run = 92});

  // A short loop gets at most half of it as crossfade.
  clip.loop = {.enabled = true, .start = beat(1), .length = TickDuration{63}};
  const auto tiny = required(plan(clip, plainTime(), false, stepped));
  CHECK(tiny.stream.loopEnd - tiny.stream.loopStart == 100);
  CHECK(tiny.stream.crossfade == 50);

  // Starting inside the loop, and a loop that ends before the start.
  clip = clipOf(beat(0), beats(8));
  clip.loop = {.enabled = true, .start = beat(1), .length = beats(2)};
  clip.extent.contentStart = beat(2);
  const auto inside = required(plan(clip));
  CHECK(locate(inside.stream, 0).frame == 48'000);
  CHECK(locate(inside.stream, 24'000).frame == 24'000);
  clip.extent.contentStart = beat(3);
  const auto after = required(plan(clip));
  CHECK(!after.stream.looped());
  // An empty loop is no loop.
  clip.extent.contentStart = {};
  clip.loop.length = TickDuration{0};
  const auto empty = required(plan(clip));
  CHECK(!empty.stream.looped());
}

TEST_CASE("the crossfade at a join keeps the power", "[audio-plan]") {
  for (const std::int64_t into : {0, 1, 50, 191}) {
    const JoinGains gains = joinGains(into, 192);
    CHECK(std::abs((gains.in * gains.in) + (gains.out * gains.out) - 1.0F) <
          1e-6F);
  }
  CHECK(joinGains(0, 192).in < 0.01F);
  CHECK(joinGains(191, 192).out < 0.01F);
}

TEST_CASE("a clip at its own speed plays directly, bit for bit",
          "[audio-plan]") {
  AudioClipContent clip = clipOf(beat(0), beats(4));
  // Following the tempo at the tempo its markers say: 96000 samples in four
  // beats at 120 bpm and 48 kHz.
  const Playback playback = playbackFor(clip, plainTime());
  CHECK(playback.rendering == Rendering::Direct);
  CHECK(playback.rate == 1.0);
  CHECK(playback.gain == 1.0F);
  // Not following, at the device's rate.
  clip.audio.followTempo = false;
  CHECK(playbackFor(clip,
                    {Tempo::fromHundredths(9'000).value_or(Tempo{}), 48'000.0})
            .rendering == Rendering::Direct);
  // Repitch mode changes nothing at the same speed, and transposition only
  // counts in stretch mode.
  clip.audio.followTempo = true;
  clip.audio.stretchMode = StretchMode::Repitch;
  clip.audio.transposeCents = 700;
  CHECK(playbackFor(clip, plainTime()).rendering == Rendering::Direct);
}

TEST_CASE("a clip that follows the tempo changes speed with it",
          "[audio-plan]") {
  AudioClipContent clip = clipOf(beat(0), beats(4));
  const TimeMap faster{Tempo::fromHundredths(15'000).value_or(Tempo{}),
                       48'000.0};
  SECTION("repitch: resampled at the ratio of the tempos") {
    clip.audio.stretchMode = StretchMode::Repitch;
    const Playback playback = playbackFor(clip, faster);
    CHECK(playback.rendering == Rendering::Resampled);
    CHECK(playback.rate == 1.25);
  }
  SECTION("stretch: the stretcher takes the speed, the pitch stays") {
    const Playback playback = playbackFor(clip, faster);
    CHECK(playback.rendering == Rendering::Stretched);
    CHECK(playback.rate == 1.25);
    CHECK(playback.stretchTempo == 1.25);
    CHECK(playback.pitchRatio == 1.0);
  }
  SECTION("stretch with transposition: the pitch moves on its own") {
    clip.audio.transposeCents = 1'200;
    const Playback playback = playbackFor(clip, faster);
    CHECK(playback.rendering == Rendering::Stretched);
    CHECK(playback.pitchRatio == 2.0);
    CHECK(playback.stretchTempo == 0.625);
    // At the clip's own tempo, transposition alone still stretches.
    const Playback still = playbackFor(clip, plainTime());
    CHECK(still.rendering == Rendering::Stretched);
    CHECK(still.stretchTempo == 0.5);
  }
  SECTION("not following: the file's own speed, whatever the tempo") {
    clip.audio.followTempo = false;
    CHECK(playbackFor(clip, faster).rendering == Rendering::Direct);
    // A 44.1 kHz file on a 48 kHz device is resampled, not stretched.
    clip.fileSampleRate = 44'100;
    const Playback converted = playbackFor(clip, faster);
    CHECK(converted.rendering == Rendering::Resampled);
    CHECK(converted.rate == 44'100.0 / 48'000.0);
    // Transposing it in stretch mode keeps its speed.
    clip.audio.transposeCents = 1'200;
    const Playback transposed = playbackFor(clip, faster);
    CHECK(transposed.rendering == Rendering::Stretched);
    CHECK(transposed.pitchRatio == 2.0 * 44'100.0 / 48'000.0);
    CHECK(transposed.stretchTempo == 0.5);
    clip.audio.stretchMode = StretchMode::Repitch;
    CHECK(playbackFor(clip, faster).rendering == Rendering::Resampled);
  }
  SECTION("on a device whose rate is not a whole number, nothing is exact") {
    clip.audio.stretchMode = StretchMode::Repitch;
    const Playback playback = playbackFor(clip, {Tempo{}, 48'000.5});
    CHECK(playback.rendering == Rendering::Resampled);
    CHECK(std::abs(playback.rate - (48'000.0 / 48'000.5)) < 1e-12);
  }
  SECTION("speeds past the player's limits are held there") {
    clip.audio.stretchMode = StretchMode::Repitch;
    clip.audio.warp.markers.back().tick = TickPosition{1};
    CHECK(playbackFor(clip, plainTime()).rate == maxPlaybackRate);
    clip.audio.stretchMode = StretchMode::Stretch;
    CHECK(playbackFor(clip, plainTime()).stretchTempo == maxStretchTempo);
  }
}

TEST_CASE("a clip's gain is a factor, exactly zero at silence",
          "[audio-plan]") {
  AudioClipContent clip = clipOf(beat(0), beats(4));
  clip.audio.gainDb = -6.0;
  CHECK(std::abs(playbackFor(clip, plainTime()).gain - 0.501187F) < 1e-6F);
  clip.audio.gainDb = silenceDb;
  CHECK(playbackFor(clip, plainTime()).gain == 0.0F);
}

TEST_CASE("a clip in a slot has a length but no place", "[audio-plan]") {
  AudioClipContent clip = clipOf(beat(40), beats(2));
  const auto once = required(plan(clip, plainTime(), true));
  CHECK(once.inSlot);
  CHECK(once.startFrame == 0);
  CHECK(once.endFrame == 2 * quarter);
  clip.loop = {.enabled = true, .start = beat(0), .length = beats(4)};
  const auto looped = required(plan(clip, plainTime(), true));
  CHECK(looped.endFrame == endless);
}

TEST_CASE("an audio clip behind the engine's horizon is not planned",
          "[audio-plan]") {
  CHECK(!plan(clipOf(beat(342'000), beats(4))).has_value());
  // One that crosses it is cut there.
  const auto cut = required(plan(clipOf(beat(341'999), beats(4))));
  CHECK(cut.startFrame == plainTime().horizonFrame() - quarter);
  CHECK(cut.endFrame == plainTime().horizonFrame());
}

TEST_CASE("a loop of a fractional number of samples keeps to the clip's time "
          "however often it repeats",
          "[audio-plan]") {
  // A file at 123.4 beats per minute, 48 kHz: 23338.74 samples to the beat.
  // A loop of the second beat. Each repetition starts on the stream frame
  // nearest to where it belongs, never drifting from it (before: half a
  // sample a repetition at most, 0.26 here).
  constexpr std::int64_t hundredBeats = 2'333'874;
  AudioClipContent clip;
  clip.extent = {
      .position = beat(0),
      .length = beats(8),
      .contentStart = beat(0),
  };
  clip.audio.region = {.start = 0, .end = hundredBeats};
  clip.audio.warp.markers = {
      {.sample = 0, .tick = {}},
      {.sample = hundredBeats, .tick = beat(100)},
  };
  clip.fileSampleRate = 48'000;
  clip.loop = {.enabled = true, .start = beat(1), .length = beats(1)};
  const auto planned = required(plan(clip));
  const ClipStream &stream = planned.stream;
  CHECK(stream.loopStart == 23'339);
  CHECK(stream.loopEnd == 46'677);
  for (const std::int64_t repetition : {
           std::int64_t{0},
           std::int64_t{1},
           std::int64_t{7},
           std::int64_t{1'000},
           std::int64_t{123'457},
           std::int64_t{10'000'000},
       }) {
    CAPTURE(repetition);
    // Stream frame (2 + k) * 23338.74, to the nearest.
    const auto start = static_cast<std::int64_t>(
        roundedQuotient(Wide{hundredBeats} * (2 + repetition), 100));
    const StreamTap first = locate(stream, start);
    CHECK(first.frame == 23'339);
    CHECK(locate(stream, start - 1).frame != 23'339);
    // It plays on to the next repetition.
    const auto next = static_cast<std::int64_t>(
        roundedQuotient(Wide{hundredBeats} * (3 + repetition), 100));
    CHECK(first.run == next - start);
    CHECK(locate(stream, next - 1).frame == 23'339 + (next - 1 - start));
  }
}

TEST_CASE("a loop is held inside the region, and a stream made by hand loops "
          "its whole frames",
          "[audio-plan]") {
  // The loop starts a beat before the region: it starts with the region.
  AudioClipContent clip = clipOf(beat(1), beats(4));
  clip.audio.region = {.start = 24'000, .end = 96'000};
  clip.extent.contentStart = beat(1);
  clip.loop = {.enabled = true, .start = beat(0), .length = beats(2)};
  const auto planned = required(plan(clip));
  CHECK(planned.stream.loopStart == 24'000);
  CHECK(planned.stream.loopEnd == 48'000);
  CHECK(locate(planned.stream, 24'000).frame == 24'000);
  CHECK(locate(planned.stream, 24'000 + 23'999).frame == 47'999);

  // Without the loop's exact place: its frames, over and over.
  const ClipStream byHand{
      .first = 0,
      .regionEnd = 96'000,
      .loopStart = 1'000,
      .loopEnd = 2'000,
  };
  CHECK(locate(byHand, 2'000).frame == 1'000);
  CHECK(locate(byHand, 2'000 + (7 * 1'000) + 5) ==
        StreamTap{.frame = 1'005, .tail = -1, .intoJoin = -1, .run = 995});
}

TEST_CASE("a loop shorter than a sample loops one sample, and one outside "
          "the region loops nothing",
          "[audio-plan]") {
  // 24000 samples to the beat, 63 ticks to 100 samples: one tick is 1.59
  // samples. A file pinned more slowly: 1000 samples over four beats, so a
  // tick is a sixtieth of a sample.
  AudioClipContent clip = clipOf(beat(0), beats(4));
  clip.audio.region = {.start = 0, .end = 1'000};
  clip.audio.warp.markers = {
      {.sample = 0, .tick = {}},
      {.sample = 1'000, .tick = beat(4)},
  };
  // Five ticks from the second beat: samples 250 to 250.08.
  clip.loop = {.enabled = true, .start = beat(1), .length = TickDuration{5}};
  const auto tiny = required(plan(clip, plainTime(), true));
  CHECK(tiny.stream.looped());
  CHECK(tiny.stream.loopStart == 250);
  CHECK(tiny.stream.loopEnd == 251);
  CHECK(tiny.endFrame == endless);
  CHECK(locate(tiny.stream, 251).frame == 250);
  CHECK(locate(tiny.stream, 251 + 1'000).frame == 250);
  // The same at the region's end: its last sample.
  clip.loop = {
      .enabled = true,
      .start = TickPosition{beat(4).ticks - 5},
      .length = TickDuration{4},
  };
  const auto last = required(plan(clip, plainTime(), true));
  CHECK(last.stream.loopStart == 999);
  CHECK(last.stream.loopEnd == 1'000);
  // Wholly past the region, or wholly before it: no loop to the stream,
  // whose end is silence.
  clip.loop = {.enabled = true, .start = beat(5), .length = beats(1)};
  CHECK(!required(plan(clip, plainTime(), true)).stream.looped());
  clip.audio.region = {.start = 500, .end = 1'000};
  clip.loop = {.enabled = true, .start = beat(0), .length = beats(1)};
  CHECK(!required(plan(clip, plainTime(), true)).stream.looped());
}
