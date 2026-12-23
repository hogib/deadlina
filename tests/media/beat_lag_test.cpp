// SPDX-License-Identifier: GPL-3.0-or-later
//
// Picking the peak of a beat detector's correlation inside its window.
#include "beat_lag.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <vector>

using lina::media::internal::beatLag;

namespace {

/// A hump of height `height` and width `width` around `at`.
float hump(std::size_t lag, double at, double width, double height) {
  const double x = (static_cast<double>(lag) - at) / width;
  return static_cast<float>(height * std::exp(-x * x));
}

} // namespace

TEST_CASE("the beat lag is the middle of the correlation's highest hump",
          "[media][analysis]") {
  std::vector<float> values(1'000, 0.0F);
  for (std::size_t lag = 0; lag < values.size(); ++lag) {
    values.at(lag) = 0.1F + hump(lag, 500.0, 12.0, 1.0);
  }
  const auto lag = beatLag(values, 300);
  REQUIRE(lag.has_value());
  // Tolerance: the hump is symmetric; the cut and the sum are in single
  // precision.
  CHECK(std::abs(lag.value_or(0.0) - 500.0) < 0.01);
}

TEST_CASE("a hump at half the lag, nearly as high, is the beat",
          "[media][analysis]") {
  std::vector<float> values(1'000, 0.0F);
  for (std::size_t lag = 0; lag < values.size(); ++lag) {
    values.at(lag) = hump(lag, 800.0, 12.0, 1.0) + hump(lag, 401.0, 12.0, 0.9);
  }
  const auto lag = beatLag(values, 300);
  REQUIRE(lag.has_value());
  CHECK(std::abs(lag.value_or(0.0) - 401.0) < 0.01);
  // Too low a hump there is not taken.
  for (std::size_t lag = 0; lag < values.size(); ++lag) {
    values.at(lag) = hump(lag, 800.0, 12.0, 1.0) + hump(lag, 401.0, 12.0, 0.3);
  }
  const auto low = beatLag(values, 300);
  REQUIRE(low.has_value());
  CHECK(std::abs(low.value_or(0.0) - 800.0) < 0.01);
}

TEST_CASE("a correlation without a hump inside its window has no beat lag",
          "[media][analysis]") {
  std::vector<float> values(1'000, 0.0F);
  // Rising to the last value: SoundTouch's own picking reads past it.
  for (std::size_t lag = 0; lag < values.size(); ++lag) {
    values.at(lag) = static_cast<float>(lag) / 1'000.0F;
  }
  CHECK(!beatLag(values, 300).has_value());
  // Falling from the first.
  for (std::size_t lag = 0; lag < values.size(); ++lag) {
    values.at(lag) = 1.0F - (static_cast<float>(lag) / 1'000.0F);
  }
  CHECK(!beatLag(values, 300).has_value());
  // Flat: silence.
  std::ranges::fill(values, 0.0F);
  CHECK(!beatLag(values, 300).has_value());
  // A hump that rises inside but whose top half runs past the end.
  for (std::size_t lag = 0; lag < values.size(); ++lag) {
    values.at(lag) = hump(lag, 990.0, 40.0, 1.0);
  }
  CHECK(!beatLag(values, 300).has_value());
  // Too short a window.
  CHECK(!beatLag(std::span(values).first(302), 300).has_value());
}

TEST_CASE("a hump at a quarter of the lag but more than 4 % off, or cut off "
          "by the window, is not the beat",
          "[media][analysis]") {
  std::vector<float> values(1'000, 0.0F);
  // A quarter of 800 is 200; a hump at 191 is 4.5 % short of it.
  for (std::size_t lag = 0; lag < values.size(); ++lag) {
    values.at(lag) = hump(lag, 800.0, 12.0, 1.0) + hump(lag, 191.0, 3.0, 0.9);
  }
  const auto offPlace = beatLag(values, 100);
  REQUIRE(offPlace.has_value());
  CHECK(std::abs(offPlace.value_or(0.0) - 800.0) < 0.01);
  // A hump at half the lag whose lower side the window cuts off: its middle
  // cannot be found.
  for (std::size_t lag = 0; lag < values.size(); ++lag) {
    values.at(lag) = hump(lag, 800.0, 30.0, 1.0) + hump(lag, 400.0, 30.0, 0.9);
  }
  const auto cutOff = beatLag(values, 395);
  REQUIRE(cutOff.has_value());
  CHECK(std::abs(cutOff.value_or(0.0) - 800.0) < 0.01);
}

TEST_CASE("a hump too faint to weigh has no beat lag", "[media][analysis]") {
  std::vector<float> values(1'000, 0.0F);
  for (std::size_t lag = 0; lag < values.size(); ++lag) {
    values.at(lag) = hump(lag, 500.0, 12.0, 1e-9);
  }
  CHECK(!beatLag(values, 300).has_value());
}
