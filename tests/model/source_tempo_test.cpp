// SPDX-License-Identifier: GPL-3.0-or-later
//
// The source tempo of an audio clip as a view of its warp map
// (docs/design/07-audio-clips-and-tempo-sync.md, "Source tempo").

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lina/model/document.hpp"
#include "lina/model/source_tempo.hpp"
#include "support/builders.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <variant>
#include <vector>

using namespace lina::model;
using lina::model::testing::beat;
using lina::model::testing::beats;
using lina::model::testing::makeAudioClip;
using lina::model::testing::makeFixture;

namespace {

/// The value a test needs to go on with, which must be there.
template <class Holder> auto required(const Holder &holder) {
  using Value = Holder::value_type;
  REQUIRE(holder.has_value());
  return holder.value_or(Value{});
}

constexpr std::uint32_t rate = 48'000;

WarpMap twoMarkers(std::int64_t samples, std::int64_t ticks,
                   SourceTempoOrigin origin = SourceTempoOrigin::Guessed) {
  return warpForRegion({.start = 0, .end = samples}, TickDuration{ticks},
                       origin);
}

TimeSignature signature(std::int32_t numerator, std::int32_t denominator) {
  return required(TimeSignature::make(numerator, denominator));
}

Tempo tempo(std::int32_t hundredths) {
  return required(Tempo::fromHundredths(hundredths));
}

} // namespace

TEST_CASE("the source tempo is what the outer warp markers span",
          "[model][source-tempo]") {
  // Two seconds holding four quarter notes: 120 beats per minute.
  CHECK(sourceTempo(twoMarkers(96'000, 4 * ticksPerQuarter), rate) ==
        Catch::Approx(120.0));
  // Markers that do not start at zero count from the first one.
  WarpMap offset = twoMarkers(96'000, 4 * ticksPerQuarter);
  offset.markers = {
      {.sample = 1'000, .tick = beat(1)},
      {.sample = 25'000, .tick = beat(2)},
      {.sample = 49'000, .tick = beat(3)},
  };
  CHECK(sourceTempo(offset, rate) == Catch::Approx(120.0));
  CHECK(warpSpan(offset) == WarpSpan{.samples = 48'000, .ticks = beats(2)});
}

TEST_CASE("a tempo becomes the ticks its samples span, to the nearest tick",
          "[model][source-tempo]") {
  CHECK(spanAtTempo(96'000, rate, 120.0) == beats(4));
  // 100 bpm over two seconds: 3.333... quarter notes.
  CHECK(spanAtTempo(96'000, rate, 100.0) == TickDuration{50'400});
  CHECK(spanAtTempo(96'000, rate, 100.0001) == TickDuration{50'400});
  CHECK(!spanAtTempo(0, rate, 120.0).has_value());
  CHECK(!spanAtTempo(96'000, 0, 120.0).has_value());
  CHECK(!spanAtTempo(96'000, rate, 0.0).has_value());
  CHECK(!spanAtTempo(96'000, rate, -3.0).has_value());
  CHECK(!spanAtTempo(96'000, rate, std::numeric_limits<double>::quiet_NaN())
             .has_value());
  CHECK(!spanAtTempo(96'000, rate, std::numeric_limits<double>::infinity())
             .has_value());
  // Too short to make a tick.
  CHECK(!spanAtTempo(1, rate, 1e-3).has_value());
  // Too long to store.
  CHECK(!spanAtTempo(96'000, rate, 1e15).has_value());
}

TEST_CASE("a count of beats in the file is exact and wins over its tempo",
          "[model][source-tempo]") {
  CHECK(spanFromFile({.beats = 8, .beatsPerMinute = 97.0}, 96'000, rate) ==
        beats(8));
  CHECK(spanFromFile({.beats = 0, .beatsPerMinute = 120.0}, 96'000, rate) ==
        beats(4));
  CHECK(!spanFromFile({}, 96'000, rate).has_value());
  // A count that cannot be stored falls back to the tempo.
  CHECK(spanFromFile({.beats = std::numeric_limits<std::int64_t>::max(),
                      .beatsPerMinute = 120.0},
                     96'000, rate) == beats(4));
}

TEST_CASE("without a better estimate, the source tempo is the whole number of "
          "bars nearest the project tempo",
          "[model][source-tempo]") {
  // Two seconds at 120 bpm in 4/4 is exactly one bar.
  CHECK(guessedSpan(96'000, rate, tempo(12'000), {}) ==
        TickDuration{ticksPerWholeNote});
  // 4.1 seconds at 120 bpm is 2.05 bars: two bars, at 117.07 bpm.
  CHECK(guessedSpan(196'800, rate, tempo(12'000), {}) ==
        TickDuration{2 * ticksPerWholeNote});
  // 4.9 seconds: 2.45 bars; two bars (97.96 bpm) are 22 bpm away, three bars
  // (146.94 bpm) 27 bpm away.
  CHECK(guessedSpan(235'200, rate, tempo(12'000), {}) ==
        TickDuration{2 * ticksPerWholeNote});
  // 5.6 seconds: 2.8 bars; three bars it is.
  CHECK(guessedSpan(268'800, rate, tempo(12'000), {}) ==
        TickDuration{3 * ticksPerWholeNote});
  // A one-shot far shorter than a bar still gets one bar.
  CHECK(guessedSpan(4'800, rate, tempo(12'000), {}) ==
        TickDuration{ticksPerWholeNote});
  // Bars follow the time signature: in 6/8 a bar is three quarter notes, so
  // three seconds at 120 bpm is two bars of 6/8.
  CHECK(guessedSpan(144'000, rate, tempo(12'000), signature(6, 8)) ==
        signature(6, 8).barLength() * 2);
  // Exactly between two counts of bars, the slower wins: 4 s holding a bar of
  // 2/4 is 30 bpm per bar; the project at 45 bpm lies between one bar (30) and
  // two (60).
  CHECK(guessedSpan(192'000, rate, tempo(4'500), signature(2, 4)) ==
        signature(2, 4).barLength());
}

TEST_CASE("retiming scales every marker about the first",
          "[model][source-tempo]") {
  WarpMap warp;
  warp.markers = {
      {.sample = 0, .tick = beat(1)},
      {.sample = 10, .tick = beat(2)},
      {.sample = 30, .tick = beat(5)},
  };
  const auto twice =
      required(retimed(warp, beats(8), SourceTempoOrigin::Manual));
  CHECK(twice.origin == SourceTempoOrigin::Manual);
  CHECK(twice.markers.at(0).tick == beat(1));
  CHECK(twice.markers.at(1).tick == beat(3));
  CHECK(twice.markers.at(2).tick == beat(9));
  CHECK(twice.markers.at(1).sample == 10);
  // Markers that would land on one tick.
  CHECK(!retimed(warp, TickDuration{1}, SourceTempoOrigin::Manual).has_value());
  CHECK(!retimed(warp, TickDuration{0}, SourceTempoOrigin::Manual).has_value());
  // Past the end of storable time.
  WarpMap late = twoMarkers(10, 10);
  late.markers.front().tick = TickPosition{maxTicks - 20};
  late.markers.back().tick = TickPosition{maxTicks - 10};
  CHECK(
      !retimed(late, TickDuration{100}, SourceTempoOrigin::Manual).has_value());
}

TEST_CASE("setting the source tempo by hand, as a tempo or as a length",
          "[model][source-tempo]") {
  const WarpMap guessed = twoMarkers(96'000, 4 * ticksPerQuarter);
  const auto slower = required(withSourceTempo(guessed, rate, 90.0));
  CHECK(slower.origin == SourceTempoOrigin::Manual);
  CHECK(sourceTempo(slower, rate) == Catch::Approx(90.0));
  CHECK(!withSourceTempo(guessed, rate, 0.0).has_value());

  // "The region is two bars": the other view of the same number.
  const auto twoBars =
      required(withSourceLength(guessed, TickDuration{2 * ticksPerWholeNote}));
  CHECK(sourceTempo(twoBars, rate) == Catch::Approx(240.0));
  CHECK(twoBars.origin == SourceTempoOrigin::Manual);
}

TEST_CASE("halve and double correct an estimate by a factor of two, by hand",
          "[model][source-tempo]") {
  const WarpMap detected =
      twoMarkers(96'000, 4 * ticksPerQuarter, SourceTempoOrigin::Detected);
  const auto half = required(halvedTempo(detected));
  CHECK(sourceTempo(half, rate) == Catch::Approx(60.0));
  CHECK(half.origin == SourceTempoOrigin::Manual);
  const auto twice = required(doubledTempo(detected));
  CHECK(sourceTempo(twice, rate) == Catch::Approx(240.0));
  // Halving and doubling come back exactly.
  const auto back = required(doubledTempo(half));
  CHECK(back.markers == detected.markers);
  // An odd span rounds up when halved; one tick cannot be halved further.
  const auto odd = required(halvedTempo(twoMarkers(100, 3)));
  CHECK(warpSpan(odd).ticks == TickDuration{2});
  const auto least = required(halvedTempo(twoMarkers(100, 1)));
  CHECK(warpSpan(least).ticks == TickDuration{1});
  CHECK(!doubledTempo(twoMarkers(100, maxTicks - 1)).has_value());
}

TEST_CASE("a detected tempo replaces a guess but nothing from the file or "
          "set by hand",
          "[model][source-tempo]") {
  auto fixture = makeFixture();
  Document &document = fixture.document;
  const auto clipWith = [&](TickPosition position, SourceTempoOrigin origin) {
    Clip clip = makeAudioClip(fixture.media, position, beats(4));
    std::get<AudioContent>(clip.content).warp.origin = origin;
    clip.loop = {.enabled = true, .start = beat(0), .length = beats(4)};
    const auto changes = required(document.perform(
        "add", AddClip{.container = fixture.audio, .clip = clip}));
    return changes.firstAdded<ObjectKind::Clip>().value_or(ClipId{});
  };
  const ClipId guessed = clipWith(beat(0), SourceTempoOrigin::Guessed);
  const ClipId fromFile = clipWith(beat(16), SourceTempoOrigin::File);
  const ClipId byHand = clipWith(beat(32), SourceTempoOrigin::Manual);
  const ClipId detectedBefore = clipWith(beat(48), SourceTempoOrigin::Detected);
  // A guessed clip whose next neighbour leaves no room to grow.
  const ClipId crowded = clipWith(beat(64), SourceTempoOrigin::Guessed);
  clipWith(beat(68), SourceTempoOrigin::File);
  // And one in a slot, where there is always room.
  const Clip inSlot = makeAudioClip(fixture.media, beat(0), beats(4));
  const auto slotChanges = required(document.perform(
      "add slot", AddClip{
                      .container = fixture.slot(fixture.audio, fixture.sceneA),
                      .clip = inSlot,
                  }));
  const ClipId slotted =
      slotChanges.firstAdded<ObjectKind::Clip>().value_or(ClipId{});

  // The file is two seconds of four beats at 120 bpm; the estimate says 96,
  // which makes the region 3.2 beats long.
  const auto commands =
      detectedTempoCommands(document.project(), fixture.media, 96.0);
  std::ignore = required(document.perform("detected", commands));

  const auto audioOf = [&](ClipId id) -> const Clip & {
    const Clip *clip = findClip(document.project(), id).clip;
    REQUIRE(clip != nullptr);
    return *clip;
  };
  const TickDuration estimated{48'384};
  for (const ClipId changed : {guessed, crowded, slotted}) {
    CAPTURE(changed.value);
    const auto &warp = std::get<AudioContent>(audioOf(changed).content).warp;
    CHECK(warp.origin == SourceTempoOrigin::Detected);
    CHECK(warpSpan(warp).ticks == estimated);
  }
  // Extent and loop follow where they covered the region exactly, unless
  // that would run into the next clip.
  CHECK(audioOf(guessed).extent.length == estimated);
  CHECK(audioOf(guessed).loop.length == estimated);
  CHECK(audioOf(slotted).extent.length == estimated);
  CHECK(audioOf(crowded).loop.length == estimated);
  // 3.2 beats fit before the next clip at beat 68.
  CHECK(audioOf(crowded).extent.length == estimated);
  for (const ClipId kept : {fromFile, byHand, detectedBefore}) {
    CAPTURE(kept.value);
    const auto &warp = std::get<AudioContent>(audioOf(kept).content).warp;
    CHECK(warpSpan(warp).ticks == beats(4));
  }
  // Undo takes the estimate back in one step.
  REQUIRE(document.undo().has_value());
  CHECK(std::get<AudioContent>(audioOf(guessed).content).warp.origin ==
        SourceTempoOrigin::Guessed);

  // An estimate that makes the region longer than the room before the next
  // clip changes the tempo only.
  const auto slower =
      detectedTempoCommands(document.project(), fixture.media, 240.0);
  REQUIRE(document.perform("slower", slower).has_value());
  CHECK(audioOf(crowded).extent.length == beats(4));
  CHECK(warpSpan(std::get<AudioContent>(audioOf(crowded).content).warp).ticks ==
        beats(8));

  // Nothing to say for an estimate that cannot be stored, or for a
  // reference that is not there.
  CHECK(detectedTempoCommands(document.project(), fixture.media, 0.0).empty());
  CHECK(
      detectedTempoCommands(document.project(), MediaId{9'999}, 120.0).empty());
}

TEST_CASE("an estimate passes by what it is not for", "[model][source-tempo]") {
  auto fixture = makeFixture();
  Document &document = fixture.document;
  const auto add = [&](const ClipContainer &container, const Clip &clip) {
    const auto changes = required(
        document.perform("add", AddClip{.container = container, .clip = clip}));
    return changes.firstAdded<ObjectKind::Clip>().value_or(ClipId{});
  };
  // MIDI clips, in the arrangement and in a slot.
  add(fixture.midi, lina::model::testing::makeMidiClip(beat(0), beats(4), {}));
  add(fixture.slot(fixture.midi, fixture.sceneA),
      lina::model::testing::makeMidiClip(beat(0), beats(4), {}));
  // A clip of another file.
  const auto added = required(document.perform(
      "media", AddMedia{lina::model::testing::makeMedia("media/b.wav")}));
  const MediaId other =
      added.firstAdded<ObjectKind::Media>().value_or(MediaId{});
  const ClipId otherClip =
      add(fixture.audio, makeAudioClip(other, beat(0), beats(4)));
  // A guessed clip whose extent and loop are its own, not the region's.
  Clip own = makeAudioClip(fixture.media, beat(40), beats(3));
  own.loop = {.enabled = true, .start = beat(1), .length = beats(1)};
  const ClipId ownClip = add(fixture.audio, own);
  // One that starts inside its content, and one whose loop is shorter than
  // its region.
  Clip inside = makeAudioClip(fixture.media, beat(48), beats(4));
  inside.extent.contentStart = beat(1);
  const ClipId insideClip = add(fixture.audio, inside);
  Clip shortLoop = makeAudioClip(fixture.media, beat(56), beats(4));
  shortLoop.loop = {.enabled = true, .start = beat(0), .length = beats(1)};
  const ClipId shortClip = add(fixture.audio, shortLoop);
  // One that covers its region and is last on its track.
  const ClipId last =
      add(fixture.audio, makeAudioClip(fixture.media, beat(80), beats(4)));
  // One whose region has three markers, with no room for a tiny estimate.
  Clip three = makeAudioClip(fixture.media, beat(0), beats(4));
  std::get<AudioContent>(three.content).warp.markers = {
      {.sample = 0, .tick = beat(0)},
      {.sample = 10, .tick = beat(1)},
      {.sample = 96'000, .tick = beat(4)},
  };
  const ClipId threeClip =
      add(fixture.slot(fixture.audio, fixture.sceneA), three);
  // An estimate that cannot be stored says nothing for any clip.
  CHECK(detectedTempoCommands(document.project(), fixture.media, 0.0).empty());
  // A tiny one: one tick for the whole region.
  const auto commands =
      detectedTempoCommands(document.project(), fixture.media, 0.002);
  const auto addressed = [&commands](ClipId id, bool extent) {
    return std::ranges::any_of(commands, [&](const Command &command) {
      const auto *set = std::get_if<SetClipProperty>(&command);
      return set != nullptr && set->clip == id &&
             (!extent || std::holds_alternative<ExtentValue>(set->property));
    });
  };
  CHECK(!addressed(otherClip, false));
  CHECK(!addressed(threeClip, false));
  CHECK(addressed(ownClip, false));
  CHECK(!addressed(ownClip, true));
  CHECK(addressed(last, true));
  CHECK(!addressed(insideClip, true));
  CHECK(addressed(shortClip, true));
  REQUIRE(document.perform("tiny", commands).has_value());
}
