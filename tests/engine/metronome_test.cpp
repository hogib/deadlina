// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where the metronome's clicks fall (metronome.hpp; docs/design/04,
// "Metronome"), without an engine: on every beat of the time signature, the
// first of each bar accented, the same however the stream is cut into blocks.

#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/metronome.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

using namespace lina::engine::internal;
using namespace lina::model;

namespace {

ClickPlan plan(TimeSignature signature) {
  return {
      .time = TimeMap(Tempo{}, 48'000.0),
      .signature = signature,
      .enabled = true,
      .sounds = std::make_shared<const ClickSounds>(48'000.0),
  };
}

/// `frames` frames from `from`, in blocks of `block`.
std::vector<float> clicks(const ClickPlan &made, std::int64_t from,
                          std::int64_t frames, std::int64_t block,
                          std::int64_t endTicks = INT64_MAX) {
  std::vector<float> left(static_cast<std::size_t>(frames));
  std::vector<float> right(static_cast<std::size_t>(frames));
  for (std::int64_t done = 0; done < frames; done += block) {
    const std::int64_t count = std::min(block, frames - done);
    const std::array<float *, 2> channels{
        std::span(left).subspan(static_cast<std::size_t>(done)).data(),
        std::span(right).subspan(static_cast<std::size_t>(done)).data(),
    };
    addClicks(made, channels, count, from + done, 0, 0, endTicks);
  }
  CHECK(left == right);
  return left;
}

} // namespace

TEST_CASE("a click falls on every beat, accented on the first of the bar",
          "[metronome]") {
  const ClickPlan made = plan(TimeSignature{});
  const ClickSounds &sounds = *made.sounds;
  REQUIRE(sounds.accent.size() == 1'440);
  REQUIRE(sounds.beat.size() == 1'440);
  // At 120 beats per minute, a beat (a quarter note in 4/4) is 24,000
  // frames.
  const auto heard = clicks(made, 0, std::int64_t{5} * 24'000, 512);
  for (std::int64_t beat = 0; beat < 5; ++beat) {
    const auto &sound = beat % 4 == 0 ? sounds.accent : sounds.beat;
    for (std::size_t index = 0; index < sound.size(); ++index) {
      REQUIRE(heard.at(static_cast<std::size_t>(beat * 24'000) + index) ==
              sound.at(index));
    }
    // Silence between clicks.
    REQUIRE(heard.at(static_cast<std::size_t>(beat * 24'000) + 2'000) == 0.0F);
  }
  // The first sample of a click is silent (a sine from zero); the next is
  // not.
  CHECK(sounds.accent.at(1) > 0.0F);
  CHECK(sounds.accent.at(1) > sounds.beat.at(1));
}

TEST_CASE("clicks do not depend on how the stream is cut into blocks",
          "[metronome]") {
  const ClickPlan made = plan(TimeSignature{});
  const auto whole = clicks(made, 23'000, 30'000, 30'000);
  CHECK(clicks(made, 23'000, 30'000, 64) == whole);
  CHECK(clicks(made, 23'000, 30'000, 1'023) == whole);
  // A stretch that begins inside a click goes on with it.
  CHECK(whole.at(1'000) == made.sounds->beat.at(0));
  CHECK(whole.at(1'001) == made.sounds->beat.at(1));
}

TEST_CASE("the beat is the signature's own, and a count-in has its bars",
          "[metronome]") {
  const auto six = TimeSignature::make(6, 8);
  REQUIRE(six.has_value());
  const ClickPlan made = plan(six.value_or(TimeSignature{}));
  // An eighth note is 12,000 frames; the bar has six of them.
  const auto heard = clicks(made, 0, std::int64_t{7} * 12'000, 512);
  CHECK(heard.at(1) == made.sounds->accent.at(1));
  CHECK(heard.at(12'001) == made.sounds->beat.at(1));
  CHECK(heard.at(72'001) == made.sounds->accent.at(1));
  CHECK(countInFrames(made, 2) == 2 * 72'000);
  CHECK(countInFrames(plan(TimeSignature{}), 1) == 96'000);
  // Only the beats asked for: a count-in of one bar of 4/4 has four.
  const auto counted =
      clicks(plan(TimeSignature{}), 0, std::int64_t{5} * 24'000, 512,
             4 * ticksPerQuarter);
  CHECK(counted.at((3 * 24'000) + 1) != 0.0F);
  CHECK(counted.at((4 * 24'000) + 1) == 0.0F);
  // Nothing for no frames, and a channel the device does not have is left
  // alone.
  std::vector<float> one(10);
  const std::array<float *, 2> half{one.data(), nullptr};
  addClicks(made, half, 0, 0, 0, 0, INT64_MAX);
  CHECK(one == std::vector<float>(10));
  addClicks(made, half, 10, 0, 0, 0, INT64_MAX);
  CHECK(one.at(1) == made.sounds->accent.at(1));
  // Without sounds there is nothing to add.
  ClickPlan silent = made;
  silent.sounds = nullptr;
  CHECK(clicks(silent, 0, 1'000, 512) == std::vector<float>(1'000));
}

TEST_CASE("a stretch that starts inside a bar accents its bar lines",
          "[metronome]") {
  const ClickPlan made = plan(TimeSignature{});
  // A bar of count-in before the second beat of a bar: it starts a beat
  // into its bar, so its bar line is three beats in.
  constexpr std::int64_t frames = std::int64_t{4} * 24'000;
  std::vector<float> left(static_cast<std::size_t>(frames));
  std::vector<float> right(static_cast<std::size_t>(frames));
  const std::array<float *, 2> channels{left.data(), right.data()};
  addClicks(made, channels, frames, 0, 0, ticksPerQuarter, 4 * ticksPerQuarter);
  CHECK(left.at(1) == made.sounds->beat.at(1));
  CHECK(left.at((3 * 24'000) + 1) == made.sounds->accent.at(1));
  // A phase between beats puts the first beat where the grid has it.
  std::ranges::fill(left, 0.0F);
  addClicks(made, channels, frames, 0, 0, ticksPerQuarter / 2,
            4 * ticksPerQuarter);
  CHECK(left.at(1) == 0.0F);
  CHECK(left.at(12'000 + 1) == made.sounds->beat.at(1));
}
