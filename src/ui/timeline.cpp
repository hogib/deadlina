// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/timeline.hpp"

#include <algorithm>
#include <cmath>

namespace lina::ui {

namespace {

constexpr double quarter = static_cast<double>(model::ticksPerQuarter);
constexpr std::int64_t largestBarStep = 1'024;

} // namespace

TimeScale::TimeScale(double pixelsPerQuarter, double left)
    : pixelsPerTick_(std::clamp(pixelsPerQuarter, minPixelsPerQuarter,
                                maxPixelsPerQuarter) /
                     quarter),
      left_(std::max(left, 0.0)) {}

double TimeScale::pixelsPerQuarter() const { return pixelsPerTick_ * quarter; }

double TimeScale::x(model::TickPosition position) const {
  return (static_cast<double>(position.ticks) - left_) * pixelsPerTick_;
}

double TimeScale::width(model::TickDuration length) const {
  return static_cast<double>(length.ticks) * pixelsPerTick_;
}

double TimeScale::ticksAt(double x) const {
  return left_ + (x / pixelsPerTick_);
}

model::TickPosition TimeScale::positionAt(double x) const {
  return {std::max<std::int64_t>(std::llround(ticksAt(x)), 0)};
}

void TimeScale::zoom(double factor, double anchorX) {
  const double anchor = ticksAt(anchorX);
  pixelsPerTick_ = std::clamp(pixelsPerQuarter() * factor, minPixelsPerQuarter,
                              maxPixelsPerQuarter) /
                   quarter;
  setLeft(anchor - (anchorX / pixelsPerTick_));
}

void TimeScale::scroll(double pixels) {
  setLeft(left_ + (pixels / pixelsPerTick_));
}

void TimeScale::setLeft(double ticks) { left_ = std::max(ticks, 0.0); }

std::vector<model::TickDuration> gridSteps(model::TimeSignature signature) {
  std::vector<model::TickDuration> steps;
  const model::TickDuration beat = signature.beatLength();
  for (const std::int64_t divisor : {64, 32, 16, 8}) {
    const model::TickDuration step{model::ticksPerWholeNote / divisor};
    if (step < beat) {
      steps.push_back(step);
    }
  }
  steps.push_back(beat);
  const model::TickDuration bar = signature.barLength();
  for (std::int64_t bars = 1; bars <= largestBarStep; bars *= 2) {
    if (bar * bars > beat) {
      steps.push_back(bar * bars);
    }
  }
  return steps;
}

model::TickDuration gridStepFor(const TimeScale &scale,
                                model::TimeSignature signature,
                                double minPixels) {
  const std::vector<model::TickDuration> steps = gridSteps(signature);
  const auto wide = std::ranges::find_if(steps, [&](model::TickDuration step) {
    return scale.width(step) >= minPixels;
  });
  return wide == steps.end() ? steps.back() : *wide;
}

std::vector<GridLine> gridLines(const TimeScale &scale,
                                model::TimeSignature signature,
                                model::TickDuration step, double width) {
  std::vector<GridLine> lines;
  const std::int64_t bar = signature.barLength().ticks;
  const auto first = static_cast<std::int64_t>(
      std::floor(scale.ticksAt(0.0) / static_cast<double>(step.ticks)));
  for (std::int64_t index = std::max<std::int64_t>(first, 0);; ++index) {
    const model::TickPosition position{index * step.ticks};
    const double x = scale.x(position);
    if (x > width) {
      break;
    }
    if (x >= 0.0) {
      lines.push_back({.x = x, .bar = position.ticks % bar == 0});
    }
  }
  return lines;
}

std::vector<BarLabel> barLabels(const TimeScale &scale,
                                model::TimeSignature signature, double width,
                                double minPixels) {
  const model::TickDuration bar = signature.barLength();
  std::int64_t every = 1;
  while (scale.width(bar * every) < minPixels && every < largestBarStep) {
    every *= 2;
  }
  std::vector<BarLabel> labels;
  for (const GridLine &line : gridLines(scale, signature, bar * every, width)) {
    labels.push_back({
        .x = line.x,
        .bar = std::llround(scale.ticksAt(line.x) /
                            static_cast<double>(bar.ticks)) +
               1,
    });
  }
  return labels;
}

std::optional<model::TickDuration>
Snap::grid(const TimeScale &scale, model::TimeSignature signature) const {
  if (mode == Mode::Off) {
    return std::nullopt;
  }
  return mode == Mode::Fixed ? fixed
                             : gridStepFor(scale, signature, followPixels);
}

void Snap::finer(const TimeScale &scale, model::TimeSignature signature) {
  const auto steps = gridSteps(signature);
  const auto now = grid(scale, signature)
                       .value_or(gridStepFor(scale, signature, followPixels));
  const auto below = std::ranges::find_last_if(
      steps, [now](model::TickDuration step) { return step < now; });
  fixed = below.empty() ? steps.front() : below.front();
  mode = Mode::Fixed;
}

void Snap::coarser(const TimeScale &scale, model::TimeSignature signature) {
  const auto steps = gridSteps(signature);
  const auto now = grid(scale, signature)
                       .value_or(gridStepFor(scale, signature, followPixels));
  const auto above = std::ranges::find_if(
      steps, [now](model::TickDuration step) { return step > now; });
  fixed = above == steps.end() ? steps.back() : *above;
  mode = Mode::Fixed;
}

model::TickPosition snapped(model::TickPosition position,
                            std::optional<model::TickDuration> grid) {
  if (!grid) {
    return {std::max<std::int64_t>(position.ticks, 0)};
  }
  return model::roundToGrid({std::max<std::int64_t>(position.ticks, 0)}, *grid)
      .value_or(position);
}

} // namespace lina::ui
