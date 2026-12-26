// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/arrangement_tiles.hpp"

#include "lina/bridge/engine_playback.hpp"
#include "lina/ui/appearance.hpp"
#include "lina/ui/waveform.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>

namespace lina::ui {

namespace {

/// Room around a clip's name, and the narrowest clip that shows one.
constexpr double padding = 4.0;
constexpr double minLabelWidth = 24.0;
/// How opaque a waveform is over its clip's colour.
constexpr double waveAlpha = 0.55;

QColor colourOf(const model::Colour &colour) {
  return QColor::fromRgb(static_cast<QRgb>(colour.rgb));
}

/// The waveform of an audio clip, one column per pixel of `left` to
/// `right` (tile coordinates), between `top` and `bottom`.
void drawWaveform(const TileInput &input, const model::Clip &clip,
                  const model::AudioContent &audio, double clipX, double left,
                  double right, double top, double bottom, Rgba colour,
                  Mesh &mesh) {
  const Waveform *waveform = input.waveform(audio.media);
  if (waveform == nullptr) {
    return;
  }
  // An audio clip always refers to a media reference of its project.
  const model::MediaReference *media =
      model::findMedia(*input.project, audio.media);
  const double middle = (top + bottom) / 2;
  const double half = (bottom - top) / 2;
  const double ticksPerPixel = 1.0 / input.pixelsPerTick;
  const auto first = static_cast<std::int64_t>(std::floor(left));
  const auto last = static_cast<std::int64_t>(std::ceil(right));
  for (std::int64_t pixel = first; pixel < last; ++pixel) {
    const auto x = static_cast<double>(pixel);
    const auto elapsed =
        static_cast<std::int64_t>(std::floor((x - clipX) * ticksPerPixel));
    const auto content =
        static_cast<double>(bridge::clipPosition(clip, elapsed).ticks);
    const double from =
        frameAt(audio, media->sampleRate, input.project->tempo, content);
    const double to = frameAt(audio, media->sampleRate, input.project->tempo,
                              content + ticksPerPixel);
    // Only the clip's region is heard.
    const media::Peak peak =
        waveform->range(std::max(from, static_cast<double>(audio.region.start)),
                        std::min(to, static_cast<double>(audio.region.end)));
    if (peak.high <= peak.low) {
      continue;
    }
    const double column = std::max(x, left);
    mesh.rect({column, middle - (static_cast<double>(peak.high) * half),
               std::min(x + 1.0, right) - column,
               std::max(static_cast<double>(peak.high - peak.low) * half, 1.0)},
              colour);
  }
}

} // namespace

int tracksPerBand(double rowHeight) {
  return std::max(1, static_cast<int>(bandHeight / rowHeight));
}

QColor textOn(const QColor &background, const TilePalette &palette) {
  return contrastRatio(background, palette.darkText) >=
                 contrastRatio(background, palette.lightText)
             ? palette.darkText
             : palette.lightText;
}

namespace {

/// One track's clips in a tile, its row `top` pixels down the tile.
void appendTrack(const TileInput &input, const model::Track &track,
                 std::int64_t column, double rowTop, TileContent &out) {
  const double tileLeft = static_cast<double>(column) * tileWidth;
  const double ticksFrom = tileLeft / input.pixelsPerTick;
  const double ticksTo = (tileLeft + tileWidth) / input.pixelsPerTick;
  const auto first = std::ranges::upper_bound(
      track.arrangement, ticksFrom, {}, [](const model::Clip &clip) {
        return static_cast<double>(clip.end().ticks);
      });
  const double top = rowTop + input.line;
  const double bottom = rowTop + input.rowHeight - input.line;
  // Names only where a line of text fits.
  const bool named =
      input.rowHeight >= input.text->lineHeight() + (2 * padding);
  const Rgba outline = Rgba::from(input.palette.outline);
  const Rgba selection = Rgba::from(input.palette.selected);
  for (auto clip = first;
       clip != track.arrangement.end() &&
       static_cast<double>(clip->extent.position.ticks) < ticksTo;
       ++clip) {
    ++out.clips;
    const double clipX = (static_cast<double>(clip->extent.position.ticks) *
                          input.pixelsPerTick) -
                         tileLeft;
    const double clipRight =
        (static_cast<double>(clip->end().ticks) * input.pixelsPerTick) -
        tileLeft;
    const double left = std::max(clipX, 0.0);
    const double right = std::min(clipRight, tileWidth);
    const QColor body = colourOf(clip->colour);
    out.mesh.rect({left, top, right - left, bottom - top}, Rgba::from(body));

    if (const auto *audio = std::get_if<model::AudioContent>(&clip->content)) {
      drawWaveform(input, *clip, *audio, clipX, left, right, top, bottom,
                   Rgba::from(textOn(body, input.palette)).faded(waveAlpha),
                   out.mesh);
    }

    const bool selected = input.selected(clip->id);
    const double width = selected ? 2 * input.line : input.line;
    const Rgba frame = selected ? selection : outline;
    out.mesh.rect({left, top, right - left, width}, frame);
    out.mesh.rect({left, bottom - width, right - left, width}, frame);
    if (clipX >= 0.0) {
      out.mesh.rect({clipX, top, width, bottom - top}, frame);
    }
    if (clipRight <= tileWidth) {
      out.mesh.rect({clipRight - width, top, width, bottom - top}, frame);
    }

    if (named && clipX >= 0.0 && clipRight - clipX >= minLabelWidth) {
      const QString name =
          input.text->elided(QString::fromStdString(clip->name),
                             clipRight - clipX - (2 * padding));
      if (!name.isEmpty()) {
        out.labels.push_back({
            .position = {clipX + padding, top + padding},
            .text = name,
            .colour = textOn(body, input.palette),
        });
      }
    }
  }
}

} // namespace

void buildArrangementTile(const TileInput &input,
                          std::span<const model::Track> tracks,
                          std::span<const double> tops, std::int64_t column,
                          TileContent &out) {
  out.mesh.clear();
  out.labels.clear();
  out.clips = 0;
  for (const auto &[track, top] : std::views::zip(tracks, tops)) {
    appendTrack(input, track, column, top, out);
  }
}

} // namespace lina::ui
