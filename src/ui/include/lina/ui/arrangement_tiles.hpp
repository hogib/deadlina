// SPDX-License-Identifier: GPL-3.0-or-later
//
// The retained geometry of the arrangement (docs/design/13-architecture.md,
// "The interface", item 2): content is built in tiles of a band of tracks by
// one stretch of time, so that scrolling builds only the tiles that come
// into sight and an edit rebuilds only the tiles of the band it touched. A
// band is as many tracks as make up about bandHeight pixels: one or a few
// at the usual heights, many when the tracks are made small to see all of
// them, so that the number of tiles stays small at any height.
#ifndef LINA_UI_ARRANGEMENT_TILES_HPP
#define LINA_UI_ARRANGEMENT_TILES_HPP

#include "lina/model/project.hpp"
#include "lina/ui/mesh.hpp"
#include "lina/ui/scene_text.hpp"

#include <QColor>

#include <compare>
#include <cstdint>
#include <functional>
#include <set>
#include <span>
#include <vector>

namespace lina::ui {

class TextLayouts;
class Waveform;

/// One tile: a band of tracks (counted from the first track), and a column
/// of `tileWidth` pixels counted from position zero at the zoom it was
/// built for.
struct TileKey {
  std::int64_t band{0};
  std::int64_t column{0};

  friend auto operator<=>(const TileKey &, const TileKey &) = default;
};

/// The width of a tile in logical pixels.
inline constexpr double tileWidth = 1'024.0;
/// About how tall a band of tracks is.
inline constexpr double bandHeight = 256.0;

/// How many tracks of `rowHeight` make a band: at least one.
[[nodiscard]] int tracksPerBand(double rowHeight);

/// The colours tiles are drawn in.
struct TilePalette {
  QColor outline;
  QColor selected;
  QColor darkText;
  QColor lightText;
};

/// What a tile shows, in its own coordinates: x from the tile's left edge,
/// y from the top of the band's first row.
struct TileContent {
  Mesh mesh;
  std::vector<Label> labels;
  /// Clips with a part in the tile, for statistics.
  int clips{0};
};

/// What building a tile needs to know besides the track.
struct TileInput {
  const model::Project *project{nullptr};
  double pixelsPerTick{0.0};
  double rowHeight{0.0};
  /// The width of a frame line.
  double line{1.0};
  TilePalette palette;
  std::function<bool(model::ClipId)> selected;
  /// The waveform of a media reference, or null.
  std::function<const Waveform *(model::MediaId)> waveform;
  /// For clip names.
  const TextLayouts *text{nullptr};
};

/// Builds the tile `column` of a band of `tracks`, whose rows are `tops`
/// down from the tile's top: each clip with a part in it as a body in its
/// colour, framed (thicker in the selection colour when selected, so that
/// selection is not shown by colour alone), with its name where there is room
/// (rows too short for a line of text have none), and audio clips with their
/// waveform where it has arrived. Frames are drawn only at the clip's own ends,
/// never where the tile cuts it.
void buildArrangementTile(const TileInput &input,
                          std::span<const model::Track> tracks,
                          std::span<const double> tops, std::int64_t column,
                          TileContent &out);

/// The text colour that reads best on a clip colour.
[[nodiscard]] QColor textOn(const QColor &background,
                            const TilePalette &palette);

} // namespace lina::ui

#endif // LINA_UI_ARRANGEMENT_TILES_HPP
