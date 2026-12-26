// SPDX-License-Identifier: GPL-3.0-or-later
//
// Envelopes on the sample grid (docs/design/06, "Automation"): what a curve
// is worth on every frame, how levels run from point to point and over steps,
// and where the block of a device is split.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lina/dsp/levels.hpp"
#include "lina/engine/internal/automation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

using namespace lina::engine::internal;
using Catch::Approx;
using lina::model::AutomationPoint;
using lina::model::Tempo;

namespace {

/// 120 beats a minute at 48 kHz: 24,000 frames a beat of 15,120 ticks.
TimeMap time() { return {Tempo{}, 48'000.0}; }

std::vector<float> leftOf(const GainAutomation &gain, std::int64_t from,
                          std::size_t count, std::size_t block) {
  std::vector<float> all(count);
  std::vector<float> right(count);
  for (std::size_t done = 0; done < count; done += block) {
    const std::size_t size = std::min(block, count - done);
    gain.fill(from + static_cast<std::int64_t>(done),
              std::span(all).subspan(done, size),
              std::span(right).subspan(done, size));
  }
  return all;
}

/// The same value for all time.
AutomationCurve constant(double value) {
  return {{{.frame = 0, .value = value}}, false};
}

} // namespace

TEST_CASE("a curve joins its points by straight lines", "[automation]") {
  const AutomationCurve curve(
      {{.frame = 100, .value = 1.0}, {.frame = 300, .value = 2.0}}, false);
  CHECK(curve.at(-50) == 1.0);
  CHECK(curve.before(100) == 1.0);
  CHECK(curve.at(100) == 1.0);
  CHECK(curve.at(150) == 1.25);
  CHECK(curve.before(300) == 2.0);
  CHECK(curve.at(300) == 2.0);
  CHECK(curve.at(1'000) == 2.0);
  CHECK(!curve.movesFrom(99));
  CHECK(curve.movesFrom(100));
  CHECK(curve.movesFrom(299));
  CHECK(!curve.movesFrom(300));
  // Between two equal values nothing moves.
  const AutomationCurve flat(
      {{.frame = 0, .value = 1.0}, {.frame = 300, .value = 1.0}}, false);
  CHECK(!flat.movesFrom(100));
  CHECK(curve.pointAfter(100) == 300);
  CHECK(curve.pointAfter(300) == INT64_MAX);
  CHECK(curve.pointUpTo(99) == INT64_MIN);
  CHECK(curve.pointUpTo(299) == 100);
}

TEST_CASE("points at one time are a step, and a stepped curve holds each "
          "point's value",
          "[automation]") {
  const AutomationCurve step(
      {
          {.frame = 0, .value = 0.0},
          {.frame = 10, .value = 1.0},
          {.frame = 10, .value = 5.0},
          {.frame = 20, .value = 5.0},
      },
      false);
  CHECK(step.before(10) == 1.0);
  CHECK(step.at(10) == 5.0);
  CHECK(step.at(5) == 0.5);

  const AutomationCurve held(
      {{.frame = 10, .value = 0.25}, {.frame = 20, .value = 1.0}}, true);
  CHECK(held.at(0) == 0.25);
  CHECK(held.at(19) == 0.25);
  CHECK(held.before(20) == 0.25);
  CHECK(held.at(20) == 1.0);
  CHECK(!held.movesFrom(15));
}

TEST_CASE("an envelope's points land on the frames of their ticks",
          "[automation]") {
  const std::array points{
      AutomationPoint{.time = {0}, .value = 0.0},
      AutomationPoint{.time = {15'120}, .value = 1.0},
  };
  const auto at48 = AutomationCurve::fromPoints(points, time(), false);
  CHECK(at48.points().back().frame == 24'000);
  // The same envelope at another rate and tempo has the same value at the
  // same musical time.
  const TimeMap other(Tempo::fromHundredths(9'000).value_or(Tempo{}), 44'100.0);
  const auto at44 = AutomationCurve::fromPoints(points, other, false);
  CHECK(at44.at(other.frame(3'780)) == Approx(0.25).margin(1e-4));
  CHECK(at48.at(time().frame(3'780)) == Approx(0.25).margin(1e-4));
}

TEST_CASE("levels follow decibels exactly at the points and within a "
          "hundredth of a decibel between, however the stream is cut",
          "[automation]") {
  const AutomationCurve volume(
      {{.frame = 1'000, .value = 0.0}, {.frame = 25'000, .value = -48.0}},
      false);
  const GainAutomation gain(1, time(), volume, constant(0.0));
  const auto whole = leftOf(gain, 0, 30'000, 30'000);
  CHECK(whole.at(1'000) == 1.0F);
  CHECK(whole.at(25'000) == static_cast<float>(lina::dsp::gainFromDb(-48.0)));
  double worst = 0.0;
  for (std::size_t frame = 1'000; frame < 25'000; ++frame) {
    const double db = 20.0 * std::log10(static_cast<double>(whole.at(frame)));
    worst = std::max(
        worst, std::abs(db + (static_cast<double>(frame - 1'000) * 0.002)));
  }
  CHECK(worst < 0.01);
  // Tolerance: none. A gain is a function of its frame alone.
  CHECK(leftOf(gain, 0, 30'000, 64) == whole);
  CHECK(leftOf(gain, 0, 30'000, 37) == whole);
  CHECK(leftOf(gain, 0, 30'000, 1) == whole);
}

TEST_CASE("a step of a level starts on its frame and takes 5 ms",
          "[automation]") {
  // 240 frames at 48 kHz. The second is a segment too short to be heard as
  // anything but a click.
  for (const std::int64_t apart : {0, 3}) {
    CAPTURE(apart);
    const AutomationCurve volume(
        {
            {.frame = 1'000, .value = 0.0},
            {.frame = 1'000 + apart, .value = lina::model::silenceDb},
        },
        false);
    const GainAutomation gain(1, time(), volume, constant(0.0));
    const auto levels = leftOf(gain, 0, 2'000, 100);
    CHECK(levels.at(1'000) == 1.0F);
    CHECK(levels.at(1'120) == Approx(0.5));
    CHECK(levels.at(1'240) == 0.0F);
    float steepest = 0.0F;
    for (std::size_t frame = 1; frame < levels.size(); ++frame) {
      steepest =
          std::max(steepest, std::abs(levels.at(frame) - levels.at(frame - 1)));
    }
    CHECK(steepest < 1.01F / 240.0F);
    CHECK(gain.at(1'120).left == levels.at(1'120));
  }
}

TEST_CASE("an automated pan keeps the pan law", "[automation]") {
  const AutomationCurve pan(
      {{.frame = 0, .value = -1.0}, {.frame = 6'400, .value = 1.0}}, false);
  const GainAutomation gain(1, time(), constant(-6.0), pan);
  lina::model::MixerStrip strip;
  strip.volumeDb = -6.0;
  for (const std::int64_t frame : {0, 1'600, 3'200, 6'400, 9'000}) {
    CAPTURE(frame);
    strip.pan = std::min(1.0, -1.0 + (static_cast<double>(frame) / 3'200.0));
    CHECK(gain.at(frame) == stripGains(strip, true));
  }
}

TEST_CASE("a device's block is split at points and, while a parameter moves, "
          "on the grid",
          "[automation]") {
  const std::vector curves{
      AutomationCurve(
          {{.frame = 100, .value = 0.0}, {.frame = 200, .value = 1.0}}, false),
      AutomationCurve(
          {{.frame = 0, .value = 0.0}, {.frame = 110, .value = 1.0}}, true),
  };
  std::vector<std::int64_t> cuts;
  for (std::int64_t frame = 0; frame < 1'000;) {
    frame = partEnd(curves, frame, 1'000);
    cuts.push_back(frame);
  }
  CHECK(cuts == std::vector<std::int64_t>{100, 110, 128, 192, 200, 1'000});
  // The value of a part does not depend on where a block begins in it.
  CHECK(heldValue(curves.front(), 128) == 0.28);
  CHECK(heldValue(curves.front(), 191) == 0.28);
  CHECK(heldValue(curves.front(), 100) == 0.0);
  CHECK(heldValue(curves.front(), 200) == 1.0);
  CHECK(heldValue(curves.back(), 109) == 0.0);
  CHECK(heldValue(curves.back(), 110) == 1.0);
}
