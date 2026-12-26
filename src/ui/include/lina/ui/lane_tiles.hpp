// SPDX-License-Identifier: GPL-3.0-or-later
//
// The retained geometry of automation lanes (docs/design/13-architecture.md,
// "The interface", item 2): like clips, envelopes are built in tiles of
// tileWidth pixels, one lane high.
#ifndef LINA_UI_LANE_TILES_HPP
#define LINA_UI_LANE_TILES_HPP

#include "lina/model/project.hpp"
#include "lina/ui/arrangement_tiles.hpp"
#include "lina/ui/automation_controller.hpp"

#include <QColor>

#include <cstdint>
#include <functional>
#include <optional>

namespace lina::ui {

/// How a parameter's values lie on the height of a lane, high values at the
/// top. Values in decibels have a knee: from knee up they take the upper
/// kneeShare of the lane, where the levels in use are, and what is below,
/// down to silence, the rest.
class LaneScale {
public:
  static constexpr double knee = -30.0;
  static constexpr double kneeShare = 0.8;
  /// Room kept free above the highest and below the lowest value.
  static constexpr double margin = 5.0;

  LaneScale(const AutomatableParameter &parameter, double height);

  [[nodiscard]] double y(double value) const;
  /// The value at a height, on the nearest value of a stepped parameter and
  /// always inside the parameter's range.
  [[nodiscard]] double valueAt(double y) const;
  /// Where a straight segment bends on the screen; none for most.
  [[nodiscard]] std::optional<double> bend() const {
    return bent_ ? std::optional(knee) : std::nullopt;
  }

private:
  double low_;
  double high_;
  int steps_;
  std::vector<double> choices_;
  double height_;
  bool bent_;
};

/// One tile of a lane: its track, its place under it, and a column as in
/// TileKey.
struct LaneTileKey {
  std::uint64_t track{0};
  int lane{0};
  std::int64_t column{0};

  friend auto operator<=>(const LaneTileKey &, const LaneTileKey &) = default;
};

struct LanePalette {
  QColor curve;
  QColor selected;
  /// The curve of an overridden parameter, and the value that stands.
  QColor faint;
  QColor stored;
};

struct LaneInput {
  double pixelsPerTick{0.0};
  LaneScale scale;
  bool stepped{false};
  /// Null while the parameter has no envelope.
  const model::Envelope *envelope{nullptr};
  bool overridden{false};
  /// The value the document stores, drawn as a level line when it is the
  /// one that holds.
  std::optional<double> stored;
  LanePalette palette;
  std::function<bool(const model::AutomationPoint &)> selected;
};

/// Above this many points in a tile it draws the span of the values in each
/// pixel column, and no points of their own.
inline constexpr std::size_t densePoints = 512;

/// Builds the tile `column` of a lane, y from the lane's top.
void buildLaneTile(const LaneInput &input, std::int64_t column,
                   TileContent &out);

} // namespace lina::ui

#endif // LINA_UI_LANE_TILES_HPP
