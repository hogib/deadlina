// SPDX-License-Identifier: GPL-3.0-or-later
//
// Musical time on a horizontal axis of pixels, shared by the arrangement and
// the note editor: zoom and scroll, the lines and bar numbers of the ruler,
// and edit snapping (docs/design/04-transport-and-musical-time.md,
// "Quantisation grids", rule 4; docs/design/06-arrangement-workflow.md,
// "Structure and navigation"). Plain values; nothing here draws.
#ifndef LINA_UI_TIMELINE_HPP
#define LINA_UI_TIMELINE_HPP

#include "lina/model/time.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace lina::ui {

/// Where musical time lies on the axis: how many pixels a tick is wide and
/// which tick is at the left edge. Positions on the axis are doubles; the
/// document's positions stay exact ticks, and a position is only ever
/// converted from pixels for a gesture, never back into stored time by way
/// of seconds.
class TimeScale {
public:
  /// The zoom range, in pixels per quarter note: from a whole hour of music
  /// at 120 beats per minute in a few thousand pixels to a 1/64 note many
  /// pixels wide.
  static constexpr double minPixelsPerQuarter = 0.02;
  static constexpr double maxPixelsPerQuarter = 4'000.0;

  TimeScale() = default;
  /// `pixelsPerQuarter` is held inside the zoom range; `left` at zero or
  /// later.
  TimeScale(double pixelsPerQuarter, double left);

  [[nodiscard]] double pixelsPerTick() const { return pixelsPerTick_; }
  [[nodiscard]] double pixelsPerQuarter() const;
  /// The tick at the left edge, as a fraction of a tick.
  [[nodiscard]] double left() const { return left_; }

  /// The axis position of a tick, from the left edge.
  [[nodiscard]] double x(model::TickPosition position) const;
  [[nodiscard]] double width(model::TickDuration length) const;
  /// The tick at an axis position, as a fraction of a tick.
  [[nodiscard]] double ticksAt(double x) const;
  /// The nearest whole tick at an axis position, never before zero.
  [[nodiscard]] model::TickPosition positionAt(double x) const;

  /// Zooms by `factor` (above one zooms in) keeping the tick under
  /// `anchorX` where it is, as far as the zoom range and the start of time
  /// allow.
  void zoom(double factor, double anchorX);
  /// Scrolls by pixels; positive moves later. Never before zero.
  void scroll(double pixels);
  /// Puts `ticks` at the left edge, never before zero.
  void setLeft(double ticks);

  friend bool operator==(const TimeScale &, const TimeScale &) = default;

private:
  double pixelsPerTick_{24.0 / static_cast<double>(model::ticksPerQuarter)};
  double left_{0.0};
};

/// The lengths a grid or a snap can have, shortest first: 1/64, 1/32, 1/16
/// and 1/8 notes where they are shorter than the beat, the beat of the time
/// signature, then one bar and 2, 4, 8, ... up to 1024 bars.
[[nodiscard]] std::vector<model::TickDuration>
gridSteps(model::TimeSignature signature);

/// The shortest grid step at least `minPixels` wide at this zoom; the
/// longest step when none is.
[[nodiscard]] model::TickDuration gridStepFor(const TimeScale &scale,
                                              model::TimeSignature signature,
                                              double minPixels);

struct GridLine {
  double x{0.0};
  /// On a bar line.
  bool bar{false};

  friend bool operator==(const GridLine &, const GridLine &) = default;
};

/// The grid lines between the left edge and `width` pixels from it, `step`
/// apart, counted from position zero.
[[nodiscard]] std::vector<GridLine> gridLines(const TimeScale &scale,
                                              model::TimeSignature signature,
                                              model::TickDuration step,
                                              double width);

struct BarLabel {
  double x{0.0};
  /// Counted from 1.
  std::int64_t bar{1};

  friend bool operator==(const BarLabel &, const BarLabel &) = default;
};

/// Bar numbers for the ruler, at least `minPixels` apart, in the visible
/// width.
[[nodiscard]] std::vector<BarLabel> barLabels(const TimeScale &scale,
                                              model::TimeSignature signature,
                                              double width, double minPixels);

/// Edit snapping of one editor view: following the zoom (the default), fixed
/// to a length, or off. It never touches launch quantisation.
struct Snap {
  enum class Mode : std::uint8_t { FollowZoom, Fixed, Off };

  /// How wide the snap is at least when it follows the zoom.
  static constexpr double followPixels = 12.0;

  Mode mode{Mode::FollowZoom};
  model::TickDuration fixed{model::ticksPerQuarter};

  /// The grid a gesture snaps to now; empty when off.
  [[nodiscard]] std::optional<model::TickDuration>
  grid(const TimeScale &scale, model::TimeSignature signature) const;

  /// Fixed at the next finer or coarser step than what snapping uses now.
  void finer(const TimeScale &scale, model::TimeSignature signature);
  void coarser(const TimeScale &scale, model::TimeSignature signature);

  friend bool operator==(const Snap &, const Snap &) = default;
};

/// `position` on the nearest line of `grid`, or unchanged without a grid.
/// Never before zero.
[[nodiscard]] model::TickPosition
snapped(model::TickPosition position, std::optional<model::TickDuration> grid);

} // namespace lina::ui

#endif // LINA_UI_TIMELINE_HPP
