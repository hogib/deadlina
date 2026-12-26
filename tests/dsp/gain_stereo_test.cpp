// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the gain and stereo tool does, against its formulas
// (docs/design/17, tier 1, 7; docs/design/09, "The mixer strip", 2). The
// input is noise, different on the two sides.
#include <catch2/catch_test_macros.hpp>

#include "lina/dsp/devices.hpp"
#include "lina/dsp/testing/device_testing.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <numbers>
#include <ranges>
#include <string_view>
#include <utility>
#include <vector>

using namespace lina::dsp;
using namespace lina::dsp::testing;

namespace {

struct Setting {
  std::string_view id;
  double real;
};

const Stereo &input() {
  static const Stereo noise = busy(gainStereo(), 2'000, 7).input;
  return noise;
}

Stereo through(std::initializer_list<Setting> settings) {
  Performance performance{.input = input()};
  performance.values = defaultValues(gainStereo());
  const DeviceDescription &description = gainStereo().description();
  for (const auto &[id, real] : settings) {
    const std::size_t index = description.indexOf(id).value_or(99);
    performance.values.at(index) =
        description.parameters.subspan(index).front().toNormalised(real);
  }
  return play(gainStereo(), performance).output;
}

/// The largest difference between `audio` and what `expected(l, r)` makes of
/// the input.
template <class Expected>
double error(const Stereo &audio, const Expected &expected) {
  double largest = 0.0;
  for (const auto &[l, r, left, right] :
       std::views::zip(input().left, input().right, audio.left, audio.right)) {
    const auto [wantedLeft, wantedRight] =
        expected(static_cast<double>(l), static_cast<double>(r));
    largest = std::max(
        {largest, std::abs(wantedLeft - left), std::abs(wantedRight - right)});
  }
  return largest;
}

using Pair = std::pair<double, double>;

} // namespace

TEST_CASE("the gain and stereo tool changes nothing at its defaults",
          "[dsp][gain-stereo]") {
  CHECK(through({}) == input());
  CHECK(gainStereo().latencyFrames(48'000.0) == 0);
  CHECK(gainStereo().tailSeconds() == 0.0);
}

TEST_CASE("gain is 10 to the power of a twentieth of the decibels",
          "[dsp][gain-stereo]") {
  for (const double db : {-60.0, -6.0, 3.0, 24.0}) {
    const double gain = std::pow(10.0, db / 20.0);
    // Tolerance: a few units in the last place of a float.
    CHECK(error(through({{"gain", db}}), [gain](double l, double r) {
            return Pair{gain * l, gain * r};
          }) < gain * 3e-7);
  }
  CHECK(peak(through({{"gain", -96.0}})) == 0.0F);
}

TEST_CASE("pan is a constant-power balance", "[dsp][gain-stereo]") {
  for (const double pan : {-0.9, -0.5, 0.25, 0.7}) {
    const double angle = (pan + 1.0) * std::numbers::pi / 4.0;
    CHECK(error(through({{"pan", pan}}), [angle](double l, double r) {
            return Pair{std::numbers::sqrt2 * std::cos(angle) * l,
                        std::numbers::sqrt2 * std::sin(angle) * r};
          }) < 5e-7);
  }
  const Stereo left = through({{.id = "pan", .real = -1.0}});
  CHECK(std::ranges::all_of(left.right, [](float s) { return s == 0.0F; }));
  CHECK(error(left, [](double l, double) {
          return Pair{std::numbers::sqrt2 * l, 0.0};
        }) < 5e-7);
  const Stereo right = through({{.id = "pan", .real = 1.0}});
  CHECK(std::ranges::all_of(right.left, [](float s) { return s == 0.0F; }));
}

TEST_CASE("width scales the difference of the sides", "[dsp][gain-stereo]") {
  for (const double width : {0.0, 40.0, 130.0, 200.0}) {
    CHECK(error(through({{"width", width}}), [width](double l, double r) {
            const double middle = (l + r) / 2.0;
            const double side = width / 100.0 * (l - r) / 2.0;
            return Pair{middle + side, middle - side};
          }) < 5e-7);
  }
}

TEST_CASE("mono is width 0, whatever the width is", "[dsp][gain-stereo]") {
  const Stereo mono = through({{.id = "mono", .real = 1.0}});
  CHECK(mono.left == mono.right);
  CHECK(mono == through({{"width", 0.0}}));
  CHECK(mono == through({{"width", 170.0}, {"mono", 1.0}}));
}

TEST_CASE("inverting and swapping are exact", "[dsp][gain-stereo]") {
  const auto negated = [](std::vector<float> samples) {
    for (float &sample : samples) {
      sample = -sample;
    }
    return samples;
  };
  const Stereo &in = input();
  CHECK(through({{"invert-left", 1.0}}) ==
        Stereo{.left = negated(in.left), .right = in.right});
  CHECK(through({{"invert-right", 1.0}}) ==
        Stereo{.left = in.left, .right = negated(in.right)});
  CHECK(through({{"swap", 1.0}}) == Stereo{.left = in.right, .right = in.left});
}

TEST_CASE("the parts act in their order: invert, swap, width, pan, gain",
          "[dsp][gain-stereo]") {
  // Inverted before the sides meet: the difference of the inputs.
  CHECK(error(through({{"invert-right", 1.0}, {"mono", 1.0}}),
              [](double l, double r) {
                return Pair{(l - r) / 2.0, (l - r) / 2.0};
              }) < 5e-7);
  // Swapped before the pan: hard left keeps the right input.
  CHECK(error(through({{"swap", 1.0}, {"pan", -1.0}}), [](double, double r) {
          return Pair{std::numbers::sqrt2 * r, 0.0};
        }) < 5e-7);
  // The channel that is inverted is the input's, wherever it ends up.
  CHECK(error(through({{"swap", 1.0},
                       {"invert-left", 1.0},
                       {"width", 50.0},
                       {"gain", 6.0}}),
              [](double l, double r) {
                const double gain = std::pow(10.0, 0.3);
                const double left = r;
                const double right = -l;
                const double middle = (left + right) / 2.0;
                const double side = (left - right) / 4.0;
                return Pair{gain * (middle + side), gain * (middle - side)};
              }) < 1e-6);
}

TEST_CASE("a change of gain is a straight ramp of 10 ms",
          "[dsp][gain-stereo]") {
  Performance performance{
      .input =
          {
              .left = std::vector<float>(2'000, 1.0F),
              .right = std::vector<float>(2'000, 1.0F),
          },
  };
  performance.events.push_back(
      {.frame = 1'000, .body = ParameterChange{.parameter = 0, .value = 0.0}});
  const Stereo audio = play(gainStereo(), performance).output;
  CHECK(audio.left.at(999) == 1.0F);
  CHECK(std::abs(audio.left.at(1'000) - (479.0F / 480.0F)) < 1e-6F);
  CHECK(std::abs(audio.left.at(1'239) - 0.5F) < 1e-6F);
  CHECK(audio.left.at(1'479) == 0.0F);
}
