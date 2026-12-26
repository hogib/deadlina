// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/automation.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <ranges>
#include <utility>

namespace lina::engine::internal {

namespace {

using Point = AutomationCurve::Point;

/// The value at `frame` on the line from `from` to `to`, which lie on
/// different frames.
double onLine(const Point &from, const Point &to, std::int64_t frame)
    [[clang::nonblocking]] {
  const double share = static_cast<double>(frame - from.frame) /
                       static_cast<double>(to.frame - from.frame);
  return from.value + ((to.value - from.value) * share);
}

/// The points with every segment shorter than `shortest` frames that changes
/// the value made a step on its first frame, which the declicking then takes
/// over: no level moves faster than a step does. The price: such a segment
/// is over at once, so that the value of its last point is reached (but for
/// the declicking) up to `shortest` frames, 5 ms, before that point.
AutomationCurve withoutHaste(const AutomationCurve &curve,
                             std::int64_t shortest) {
  std::vector<Point> points;
  for (const Point &point : curve.points()) {
    if (!points.empty() && point.value != points.back().value &&
        point.frame - points.back().frame < shortest) {
      points.push_back({.frame = points.back().frame, .value = point.value});
    }
    points.push_back(point);
  }
  return {std::move(points), curve.stepped()};
}

StereoGain gainsOf(double volumeDb, double pan) [[clang::nonblocking]] {
  model::MixerStrip strip;
  strip.volumeDb = volumeDb;
  strip.pan = pan;
  return stripGains(strip, true);
}

} // namespace

AutomationCurve::AutomationCurve(std::vector<Point> points, bool stepped)
    : points_(std::move(points)), stepped_(stepped) {}

AutomationCurve
AutomationCurve::fromPoints(std::span<const model::AutomationPoint> points,
                            const TimeMap &time, bool stepped) {
  std::vector<Point> placed;
  placed.reserve(points.size());
  for (const model::AutomationPoint &point : points) {
    placed.push_back(
        {.frame = time.frame(point.time.ticks), .value = point.value});
  }
  return {std::move(placed), stepped};
}

double AutomationCurve::at(std::int64_t frame) const [[clang::nonblocking]] {
  const auto next = std::ranges::upper_bound(points_, frame, {}, &Point::frame);
  if (next == points_.begin()) {
    return next->value;
  }
  const Point &previous = *std::prev(next);
  return next == points_.end() || stepped_ ? previous.value
                                           : onLine(previous, *next, frame);
}

double AutomationCurve::before(std::int64_t frame) const
    [[clang::nonblocking]] {
  const auto next = std::ranges::lower_bound(points_, frame, {}, &Point::frame);
  if (next == points_.begin()) {
    return next->value;
  }
  const Point &previous = *std::prev(next);
  return next == points_.end() || stepped_ ? previous.value
                                           : onLine(previous, *next, frame);
}

std::int64_t AutomationCurve::pointAfter(std::int64_t frame) const
    [[clang::nonblocking]] {
  const auto next = std::ranges::upper_bound(points_, frame, {}, &Point::frame);
  return next == points_.end() ? INT64_MAX : next->frame;
}

std::int64_t AutomationCurve::pointUpTo(std::int64_t frame) const
    [[clang::nonblocking]] {
  const auto next = std::ranges::upper_bound(points_, frame, {}, &Point::frame);
  return next == points_.begin() ? INT64_MIN : std::prev(next)->frame;
}

bool AutomationCurve::movesFrom(std::int64_t frame) const
    [[clang::nonblocking]] {
  const auto next = std::ranges::upper_bound(points_, frame, {}, &Point::frame);
  return !stepped_ && next != points_.begin() && next != points_.end() &&
         std::prev(next)->value != next->value;
}

GainAutomation::GainAutomation(std::uint64_t serial, const TimeMap &time,
                               const AutomationCurve &volume,
                               const AutomationCurve &pan)
    : serial_(serial), time_(time),
      declickFrames_(std::max<std::int64_t>(
          1, std::llround(time.sampleRate() * declickSeconds))),
      volume_(withoutHaste(volume, declickFrames_)),
      pan_(withoutHaste(pan, declickFrames_)) {
  std::vector<std::int64_t> frames;
  for (const AutomationCurve *curve : {&volume_, &pan_}) {
    for (const Point &point : curve->points()) {
      if (curve->before(point.frame) != curve->at(point.frame)) {
        frames.push_back(point.frame);
      }
    }
  }
  std::ranges::sort(frames);
  const auto repeated = std::ranges::unique(frames);
  frames.erase(repeated.begin(), repeated.end());
  for (const std::int64_t frame : frames) {
    const StereoGain from = exactBefore(frame);
    const StereoGain to = exact(frame);
    steps_.push_back({
        .frame = frame,
        .rest = {.left = from.left - to.left, .right = from.right - to.right},
    });
  }
}

StereoGain GainAutomation::exact(std::int64_t frame) const
    [[clang::nonblocking]] {
  return gainsOf(volume_.at(frame), pan_.at(frame));
}

StereoGain GainAutomation::exactBefore(std::int64_t frame) const
    [[clang::nonblocking]] {
  return gainsOf(volume_.before(frame), pan_.before(frame));
}

StereoGain GainAutomation::at(std::int64_t frame) const [[clang::nonblocking]] {
  StereoGain gain;
  fill(frame, std::span(&gain.left, 1), std::span(&gain.right, 1));
  return gain;
}

void GainAutomation::fill(std::int64_t frame, std::span<float> left,
                          std::span<float> right) const [[clang::nonblocking]] {
  const auto count = static_cast<std::int64_t>(left.size());
  const auto each = [&](std::int64_t from, std::int64_t to, const auto &apply) {
    const auto first = static_cast<std::size_t>(from - frame);
    const auto size = static_cast<std::size_t>(to - from);
    std::int64_t at = from;
    for (auto [leftGain, rightGain] : std::views::zip(
             left.subspan(first, size), right.subspan(first, size))) {
      apply(at, leftGain, rightGain);
      ++at;
    }
  };
  const std::int64_t end = frame + count;
  for (std::int64_t from = frame; from < end;) {
    // The stretch between two frames whose gains are worked out exactly.
    const std::int64_t grid = gridFloor(from, gainGrid);
    const std::int64_t low =
        std::max({grid, volume_.pointUpTo(from), pan_.pointUpTo(from)});
    const std::int64_t high = std::min(
        {grid + gainGrid, volume_.pointAfter(from), pan_.pointAfter(from)});
    const StereoGain first = exact(low);
    const StereoGain last = exactBefore(high);
    const auto length = static_cast<float>(high - low);
    const std::int64_t to = std::min(high, end);
    each(from, to, [&](std::int64_t at, float &l, float &r) {
      const float share = static_cast<float>(at - low) / length;
      l = first.left + ((last.left - first.left) * share);
      r = first.right + ((last.right - first.right) * share);
    });
    from = to;
  }
  // What the steps not long past have left over.
  auto step = std::ranges::upper_bound(steps_, frame - declickFrames_, {},
                                       &Step::frame);
  for (; step != steps_.end() && step->frame < end; ++step) {
    const std::int64_t over = step->frame + declickFrames_;
    each(std::max(step->frame, frame), std::min(over, end),
         [&](std::int64_t at, float &l, float &r) {
           const float share = static_cast<float>(over - at) /
                               static_cast<float>(declickFrames_);
           l += step->rest.left * share;
           r += step->rest.right * share;
         });
  }
}

std::int64_t partEnd(std::span<const AutomationCurve> curves,
                     std::int64_t frame, std::int64_t end)
    [[clang::nonblocking]] {
  for (const AutomationCurve &curve : curves) {
    end = std::min(end, curve.pointAfter(frame));
    if (curve.movesFrom(frame)) {
      end = std::min(end, gridFloor(frame, parameterGrid) + parameterGrid);
    }
  }
  return end;
}

double heldValue(const AutomationCurve &curve, std::int64_t frame)
    [[clang::nonblocking]] {
  return curve.at(
      std::max(gridFloor(frame, parameterGrid), curve.pointUpTo(frame)));
}

} // namespace lina::engine::internal
