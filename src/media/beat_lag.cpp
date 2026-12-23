// SPDX-License-Identifier: GPL-3.0-or-later
#include "beat_lag.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace lina::media::internal {

namespace {

/// The width of the moving average.
constexpr std::ptrdiff_t averaged = 15;
/// How far either way a harmonic's top is looked for.
constexpr std::ptrdiff_t topReach = 10;
/// Climbing for more than this many steps is the next hump.
constexpr int longestClimb = 5;
/// The share of the way from the ground to the top that bounds a hump.
constexpr float cutShare = 0.70F;
/// How far a harmonic may be from its expected lag, and how high it must be.
constexpr double harmonicReach = 0.04;
constexpr float harmonicHeight = 0.4F;

/// A view of values that counts from `first` to `end`.
struct Window {
  std::span<const float> values;
  std::ptrdiff_t first;
  std::ptrdiff_t end;

  [[nodiscard]] float at(std::ptrdiff_t lag) const {
    return values.subspan(static_cast<std::size_t>(lag), 1).front();
  }
};

/// The low point either side of a top, where the next hump starts.
std::ptrdiff_t ground(const Window &window, std::ptrdiff_t top,
                      std::ptrdiff_t direction) {
  std::ptrdiff_t low = top;
  float lowest = window.at(top);
  int climb = 0;
  for (std::ptrdiff_t lag = top + direction;
       lag >= window.first && lag < window.end; lag += direction) {
    if (window.at(lag) <= window.at(lag - direction)) {
      climb = std::max(climb - 1, 0);
      if (window.at(lag) < lowest) {
        low = lag;
        lowest = window.at(lag);
      }
    } else if (++climb > longestClimb) {
      break;
    }
  }
  return low;
}

/// The last lag from `top` towards `direction` still at `level` or above;
/// nothing when the window ends first.
std::optional<std::ptrdiff_t> lastAbove(const Window &window, float level,
                                        std::ptrdiff_t top,
                                        std::ptrdiff_t direction) {
  for (std::ptrdiff_t lag = top;; lag += direction) {
    const std::ptrdiff_t next = lag + direction;
    if (next < window.first || next >= window.end) {
      return std::nullopt;
    }
    if (window.at(next) < level) {
      return lag;
    }
  }
}

/// The middle of the hump around `top`: its centre of mass above the cut.
std::optional<double> centre(const Window &window, std::ptrdiff_t top) {
  const std::ptrdiff_t below = ground(window, top, -1);
  const std::ptrdiff_t above = ground(window, top, 1);
  const float peak = window.at(top);
  const float groundLevel = 0.5F * (window.at(below) + window.at(above));
  const float cut = (cutShare * peak) + ((1.0F - cutShare) * groundLevel);
  const auto from = lastAbove(window, cut, top, -1);
  const auto to = lastAbove(window, cut, top, 1);
  if (!from.has_value() || !to.has_value()) {
    return std::nullopt;
  }
  double sum = 0.0;
  double weight = 0.0;
  for (std::ptrdiff_t lag = *from; lag <= *to; ++lag) {
    sum += static_cast<double>(lag) * window.at(lag);
    weight += window.at(lag);
  }
  if (weight < 1e-6) {
    return std::nullopt;
  }
  return sum / weight;
}

/// The highest lag within `topReach` of `near`, when it is not at the edge
/// of that reach.
std::optional<std::ptrdiff_t> localTop(const Window &window,
                                       std::ptrdiff_t near) {
  const std::ptrdiff_t from = std::max(near - topReach, window.first);
  const std::ptrdiff_t to = std::min(near + topReach, window.end - 1);
  std::ptrdiff_t top = near;
  for (std::ptrdiff_t lag = from; lag <= to; ++lag) {
    if (window.at(lag) > window.at(top)) {
      top = lag;
    }
  }
  if (top == from || top == to) {
    return std::nullopt;
  }
  return top;
}

} // namespace

std::optional<double> beatLag(std::span<const float> correlation,
                              std::size_t first) {
  const auto end = static_cast<std::ptrdiff_t>(correlation.size());
  const auto start = static_cast<std::ptrdiff_t>(first);
  if (end - start < 3) {
    return std::nullopt;
  }
  std::vector<float> smooth(correlation.size(), 0.0F);
  for (std::ptrdiff_t lag = start; lag < end; ++lag) {
    const std::ptrdiff_t from = std::max(lag - (averaged / 2), start);
    const std::ptrdiff_t to = std::min(lag + (averaged / 2) + 1, end);
    double sum = 0.0;
    for (std::ptrdiff_t k = from; k < to; ++k) {
      sum += correlation.subspan(static_cast<std::size_t>(k), 1).front();
    }
    smooth.at(static_cast<std::size_t>(lag)) =
        static_cast<float>(sum / static_cast<double>(to - from));
  }
  const Window window{.values = smooth, .first = start, .end = end};

  std::ptrdiff_t highest = start;
  for (std::ptrdiff_t lag = start + 1; lag < end; ++lag) {
    if (window.at(lag) > window.at(highest)) {
      highest = lag;
    }
  }
  if (highest == start || highest == end - 1) {
    return std::nullopt;
  }
  const auto main = centre(window, highest);
  if (!main.has_value()) {
    return std::nullopt;
  }
  // The highest peak may be a multiple of the beat that is only a little
  // higher than the beat's own.
  double lag = *main;
  for (const double harmonic : {2.0, 4.0}) {
    const auto near =
        static_cast<std::ptrdiff_t>(std::lround(*main / harmonic));
    if (near < start) {
      break;
    }
    const auto top = localTop(window, near);
    if (!top.has_value()) {
      continue;
    }
    const auto candidate = centre(window, *top);
    if (!candidate.has_value() ||
        std::abs((harmonic * *candidate / *main) - 1.0) > harmonicReach) {
      continue;
    }
    if (window.at(std::lround(*candidate)) >=
        harmonicHeight * window.at(std::lround(*main))) {
      lag = *candidate;
    }
  }
  return lag;
}

} // namespace lina::media::internal
