// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/sinc_kernel.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace lina::engine::internal {

namespace {

/// The modified Bessel function of the first kind, order zero, by its
/// series.
double besselI0(double x) {
  double sum = 1.0;
  double term = 1.0;
  const double quarter = x * x / 4.0;
  // Forty terms reach full precision for the window's arguments (up to
  // kaiserBeta).
  for (int k = 1; k < 40; ++k) {
    term *= quarter / (static_cast<double>(k) * static_cast<double>(k));
    sum += term;
  }
  return sum;
}

double widening(double rate) noexcept {
  return std::clamp(rate, 1.0, SincKernel::maxWidening);
}

} // namespace

SincKernel::SincKernel() {
  const int points = (halfWidth * resolution) + 2;
  table_.resize(static_cast<std::size_t>(points));
  const double norm = besselI0(kaiserBeta);
  for (int index = 0; index < points; ++index) {
    const double x = static_cast<double>(index) / resolution;
    if (x >= halfWidth) {
      table_.at(static_cast<std::size_t>(index)) = 0.0F;
      continue;
    }
    const double sinc =
        index == 0 ? 1.0
                   : std::sin(std::numbers::pi * x) / (std::numbers::pi * x);
    const double ratio = x / halfWidth;
    const double window =
        besselI0(kaiserBeta * std::sqrt(1.0 - (ratio * ratio))) / norm;
    table_.at(static_cast<std::size_t>(index)) =
        static_cast<float>(sinc * window);
  }
}

int SincKernel::reach(double rate) noexcept {
  return static_cast<int>(std::ceil(halfWidth * widening(rate)));
}

float SincKernel::lookup(double distance) const noexcept
    [[clang::nonblocking]] {
  const double scaled = std::abs(distance) * resolution;
  const auto index = static_cast<std::size_t>(scaled);
  if (index + 1 >= table_.size()) {
    return 0.0F;
  }
  const auto fraction = static_cast<float>(scaled - static_cast<double>(index));
  const float low = table_.at(index);
  const float high = table_.at(index + 1);
  return low + ((high - low) * fraction);
}

float SincKernel::at(std::span<const float> samples, std::int64_t base,
                     double position, double rate) const noexcept
    [[clang::nonblocking]] {
  const double scale = 1.0 / widening(rate);
  const auto whole = static_cast<std::int64_t>(std::floor(position));
  const double fraction = position - static_cast<double>(whole);
  const int span = reach(rate);
  double sum = 0.0;
  for (int k = 1 - span; k <= span; ++k) {
    const double distance = (static_cast<double>(k) - fraction) * scale;
    const std::int64_t at = whole + k - base;
    sum += static_cast<double>(
               samples.subspan(static_cast<std::size_t>(at), 1).front()) *
           static_cast<double>(lookup(distance));
  }
  return static_cast<float>(sum * scale);
}

} // namespace lina::engine::internal
