// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/lane_tiles.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <span>
#include <utility>
#include <variant>

namespace lina::ui {

namespace {

constexpr double curveWidth = 2.0;
/// The side of a point's square, and of a selected one's.
constexpr double pointSize = 6.0;
constexpr double selectedSize = 9.0;

/// Draws the envelope of one tile, coming from the left.
class Pen {
public:
  Pen(const LaneInput &input, Mesh &mesh, Rgba colour)
      : input_(&input), mesh_(&mesh), colour_(colour) {}

  /// The straight way from one value to another, as much of it as lies in
  /// the tile, bent where the scale bends. It starts left of the tile's end.
  void segment(double fromX, double from, double toX, double to) {
    if (toX <= 0.0) {
      return;
    }
    const auto valueAt = [&](double x) {
      return from + ((to - from) * (x - fromX) / (toX - fromX));
    };
    const double left = std::max(fromX, 0.0);
    const double right = std::min(toX, tileWidth);
    const double first = valueAt(left);
    const double last = valueAt(right);
    const auto bend = input_->scale.bend();
    if (bend && (first < *bend) != (last < *bend)) {
      const double x =
          left + ((right - left) * (*bend - first) / (last - first));
      stroke(left, first, x, *bend);
      stroke(x, *bend, right, last);
      return;
    }
    stroke(left, first, right, last);
  }

  /// A step at one place in time, not left of the tile.
  void step(double x, double from, double to) {
    if (x < tileWidth) {
      stroke(x, from, x, to);
    }
  }

private:
  void stroke(double fromX, double from, double toX, double to) {
    mesh_->line({fromX, input_->scale.y(from)}, {toX, input_->scale.y(to)},
                curveWidth, colour_);
  }

  const LaneInput *input_;
  Mesh *mesh_;
  Rgba colour_;
};

/// One bar per pixel column, from the lowest to the highest value in it.
void drawDense(const LaneInput &input, double tileLeft, Rgba colour,
               Mesh &mesh) {
  const auto &points = input.envelope->points;
  const auto ticksAt = [&](double x) {
    return model::TickPosition{
        std::llround((tileLeft + x) / input.pixelsPerTick),
    };
  };
  double before = envelopeValue(points, ticksAt(0.0), input.stepped);
  auto next = std::ranges::upper_bound(points, ticksAt(0.0), {},
                                       &model::AutomationPoint::time);
  for (int pixel = 0; pixel < static_cast<int>(tileWidth); ++pixel) {
    const model::TickPosition end = ticksAt(pixel + 1.0);
    double low = before;
    double high = before;
    for (; next != points.end() && next->time <= end; ++next) {
      low = std::min(low, next->value);
      high = std::max(high, next->value);
    }
    before = envelopeValue(points, end, input.stepped);
    low = std::min(low, before);
    high = std::max(high, before);
    const double top = input.scale.y(high) - (curveWidth / 2);
    const double bottom = input.scale.y(low) + (curveWidth / 2);
    mesh.rect({static_cast<double>(pixel), top, 1.0, bottom - top}, colour);
  }
}

} // namespace

LaneScale::LaneScale(const AutomatableParameter &parameter, double height)
    : low_(parameter.low), high_(parameter.high), steps_(parameter.steps),
      choices_(parameter.choices), height_(height),
      bent_(parameter.low == model::silenceDb) {}

double LaneScale::y(double value) const {
  double share = 0.0;
  if (!bent_) {
    // Above the last of the choices, that one holds.
    share = std::clamp((value - low_) / (high_ - low_), 0.0, 1.0);
  } else if (value >= knee) {
    share = 1.0 - (kneeShare * (high_ - value) / (high_ - knee));
  } else {
    share = (1.0 - kneeShare) * (value - low_) / (knee - low_);
  }
  return margin + ((1.0 - share) * (height_ - (2 * margin)));
}

double LaneScale::valueAt(double y) const {
  const double share =
      std::clamp(1.0 - ((y - margin) / (height_ - (2 * margin))), 0.0, 1.0);
  if (!choices_.empty()) {
    return choices_.at(
        nearestChoice(choices_, low_ + (share * (high_ - low_))));
  }
  if (!bent_) {
    if (steps_ > 1) {
      const double last = steps_ - 1;
      return low_ + ((high_ - low_) * std::round(share * last) / last);
    }
    return low_ + (share * (high_ - low_));
  }
  const double below = 1.0 - kneeShare;
  return share >= below ? high_ - ((1.0 - share) / kneeShare * (high_ - knee))
                        : low_ + (share / below * (knee - low_));
}

void buildLaneTile(const LaneInput &input, std::int64_t column,
                   TileContent &out) {
  out.mesh.clear();
  out.labels.clear();
  out.clips = 0;
  const bool held = input.envelope == nullptr || input.overridden;
  if (held && input.stored) {
    const double y = input.scale.y(*input.stored);
    out.mesh.rect({0.0, y - 0.5, tileWidth, 1.0},
                  Rgba::from(input.palette.stored));
  }
  if (input.envelope == nullptr) {
    return;
  }
  const std::span<const model::AutomationPoint> points(input.envelope->points);
  const double tileLeft = static_cast<double>(column) * tileWidth;
  const auto xOf = [&](const model::AutomationPoint &point) {
    return (static_cast<double>(point.time.ticks) * input.pixelsPerTick) -
           tileLeft;
  };
  const Rgba colour =
      Rgba::from(input.overridden ? input.palette.faint : input.palette.curve);
  const auto first = std::ranges::lower_bound(points, 0.0, {}, xOf);
  const auto last = std::ranges::lower_bound(points, tileWidth, {}, xOf);
  if (std::cmp_greater(last - first, densePoints)) {
    drawDense(input, tileLeft, colour, out.mesh);
    return;
  }

  Pen pen(input, out.mesh, colour);
  // From the point before the tile, or its left edge before the first one.
  double x = 0.0;
  double value = points.front().value;
  auto next = first;
  if (first != points.begin()) {
    x = xOf(*std::prev(first));
    value = std::prev(first)->value;
  }
  const auto stop = last == points.end() ? last : std::next(last);
  for (; next != stop; ++next) {
    const double nextX = xOf(*next);
    if (nextX > x) {
      const bool level = input.stepped || next == points.begin();
      pen.segment(x, value, nextX, level ? value : next->value);
      if (level) {
        pen.step(nextX, value, next->value);
      }
    } else {
      pen.step(nextX, value, next->value);
    }
    x = nextX;
    value = next->value;
  }
  if (last == points.end()) {
    pen.segment(x, value, std::max(x, tileWidth) + 1.0, value);
  }

  const Rgba selected = Rgba::from(input.palette.selected);
  for (auto point = first; point != last; ++point) {
    const bool chosen = input.selected(*point);
    const double size = chosen ? selectedSize : pointSize;
    out.mesh.rect({xOf(*point) - (size / 2),
                   input.scale.y(point->value) - (size / 2), size, size},
                  chosen ? selected : colour);
  }
}

} // namespace lina::ui
