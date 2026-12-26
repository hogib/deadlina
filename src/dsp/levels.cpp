// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/dsp/levels.hpp"

#include <cmath>
#include <numbers>

namespace lina::dsp {

double gainFromDb(double db) [[clang::nonblocking]] {
  constexpr double decibelsPerDecade = 20.0;
  return db <= silenceDb ? 0.0 : std::pow(10.0, db / decibelsPerDecade);
}

Balance constantPowerBalance(double pan) [[clang::nonblocking]] {
  // Stated, not computed: the cosine of a quarter turn is not exactly 0 in
  // floating point, and the centre must be exactly unity.
  if (pan == 0.0) {
    return {.left = 1.0, .right = 1.0};
  }
  if (pan <= -1.0) {
    return {.left = std::numbers::sqrt2, .right = 0.0};
  }
  if (pan >= 1.0) {
    return {.left = 0.0, .right = std::numbers::sqrt2};
  }
  const double angle = (pan + 1.0) * std::numbers::pi / 4.0;
  return {
      .left = std::numbers::sqrt2 * std::cos(angle),
      .right = std::numbers::sqrt2 * std::sin(angle),
  };
}

} // namespace lina::dsp
