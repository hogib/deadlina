// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/arrangement_view.hpp"

#include "lina/ui/arrangement_controller.hpp"
#include "lina/ui/lane_tiles.hpp"
#include "lina/ui/sg_nodes.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/timeline.hpp"
#include "lina/ui/waveform.hpp"

#include <QCursor>
#include <QFontMetricsF>
#include <QQuickWindow>
#include <QSGClipNode>
#include <QSGGeometryNode>
#include <QSGTextNode>
#include <QSGTransformNode>

#include <algorithm>
#include <cmath>

namespace lina::ui {

namespace {

/// Bar numbers are at least this far apart.
constexpr double labelSpacing = 48.0;
/// How faint lines inside a bar are against bar lines.
constexpr double beatLineAlpha = 0.45;
constexpr double loopAlpha = 0.35;
/// The largest cross over a track that refuses a clip.
constexpr double crossSize = 24.0;
/// Room around a clip's name, as in the tiles.
constexpr double labelPadding = 4.0;
/// How far from the pointer the place of a dragged point is written.
constexpr double dragTextDistance = 12.0;
/// The width of the playhead and start marker lines.
constexpr double markerWidth = 2.0;

} // namespace

ArrangementView::ArrangementView(QQuickItem *parent) : QQuickItem(parent) {
  setFlag(ItemHasContents);
  setAcceptedMouseButtons(Qt::LeftButton);
  setAcceptHoverEvents(true);
  setClip(true);
}

ArrangementView::~ArrangementView() = default;

void ArrangementView::setShell(Shell *shell) {
  if (shell == shell_) {
    return;
  }
  for (const auto &connection : connections_) {
    disconnect(connection);
  }
  connections_.clear();
  shell_ = shell;
  connectShell();
  invalidateAll();
  Q_EMIT shellChanged();
}

void ArrangementView::connectShell() {
  if (shell_ == nullptr) {
    return;
  }
  ArrangementController *arrangement = shell_->arrangement();
  connections_ = {
      connect(shell_->document(), &DocumentController::projectChanged, this,
              &ArrangementView::changed),
      connect(shell_->document(), &DocumentController::projectReset, this,
              &ArrangementView::invalidateAll),
      connect(arrangement, &ArrangementController::viewChanged, this,
              &ArrangementView::viewChanged),
      connect(arrangement, &ArrangementController::selectionChanged, this,
              &ArrangementView::selectionChanged),
      connect(arrangement, &ArrangementController::draggingChanged, this,
              [this] {
                overlayCommit_ = true;
                polish();
              }),
      connect(arrangement->lanes(), &AutomationLanes::lanesChanged, this,
              &ArrangementView::invalidateAll),
      connect(arrangement->lanes(), &AutomationLanes::selectionChanged, this,
              &ArrangementView::pointSelectionChanged),
      connect(shell_->automation(), &AutomationController::overridesChanged,
              this,
              [this] {
                allLanesDirty_ = true;
                polish();
              }),
      // A clip dragged here from the session: where it would go.
      connect(shell_->session(), &SessionController::draggingChanged, this,
              [this] { polish(); }),
      connect(shell_->appearance(), &Appearance::coloursChanged, this,
              &ArrangementView::invalidateAll),
      connect(shell_->appearance(), &Appearance::scaleChanged, this,
              &ArrangementView::invalidateAll),
      connect(shell_->transport(), &TransportController::positionChanged, this,
              [this] { update(); }),
      connect(shell_->transport(), &TransportController::startMarkerChanged,
              this, &ArrangementView::viewChanged),
      // A waveform that arrives is drawn on the audio tracks.
      connect(shell_->waveforms(), &WaveformStore::arrived, this,
              [this] {
                for (const model::Track &track :
                     shell_->document()->project().tracks) {
                  if (track.kind == model::TrackKind::Audio) {
                    invalidateTrack(track.id.value);
                  }
                }
              }),
  };
  arrangement->setViewport(
      {width(), std::max(height() - arrangement->rulerHeight(), 0.0)});
}

int ArrangementView::clipsShown() const {
  int clips = 0;
  for (const auto &[key, tile] : tiles_) {
    clips += tile.content.clips;
  }
  return clips;
}

int ArrangementView::labelCount() const {
  std::size_t labels = rulerLabels_.size();
  for (const auto &[key, tile] : tiles_) {
    labels += tile.content.labels.size();
  }
  return static_cast<int>(labels);
}

const TileContent *ArrangementView::tile(TileKey key) const {
  const auto found = tiles_.find(key);
  return found == tiles_.end() ? nullptr : &found->second.content;
}

const TileContent *ArrangementView::laneTile(const LaneTileKey &key) const {
  const auto found = laneTiles_.find(key);
  return found == laneTiles_.end() ? nullptr : &found->second.content;
}

double ArrangementView::playheadX() const {
  return shell_->arrangement()->scale().x(shell_->transport()->position());
}

// --- What changed ---

void ArrangementView::changed(const model::ChangeSet &changes) {
  for (const model::Change &change : changes.changes()) {
    switch (change.object.kind) {
    case model::ObjectKind::Project:
      // Audio clips that keep their own speed change length on screen, and
      // reordered tracks change which band holds which.
      if (change.properties.contains(model::Property::Tempo) ||
          change.properties.contains(model::Property::TrackOrder)) {
        invalidateAll();
      }
      viewDirty_ = true;
      break;
    case model::ObjectKind::Track:
      // A track that comes or goes moves every row below it.
      if (change.kind == model::ChangeKind::Changed) {
        invalidateTrack(change.object.id);
        // Lanes show the value of a parameter that is set.
        dirtyLanes_.insert(change.object.id);
      } else {
        invalidateAll();
      }
      viewDirty_ = true;
      break;
    case model::ObjectKind::Clip:
      for (const model::ObjectRef parent :
           {change.parent, change.previousParent}) {
        if (parent.kind == model::ObjectKind::Track) {
          invalidateTrack(parent.id);
        }
      }
      break;
    case model::ObjectKind::Envelope:
    case model::ObjectKind::Device:
      dirtyLanes_.insert(change.parent.id);
      break;
    case model::ObjectKind::Media:
      invalidateAll();
      break;
    default:
      break;
    }
  }
  polish();
}

void ArrangementView::invalidateTrack(std::uint64_t track) {
  dirtyTracks_.insert(track);
  polish();
}

void ArrangementView::invalidateAll() {
  allDirty_ = true;
  viewDirty_ = true;
  polish();
}

void ArrangementView::viewChanged() {
  viewDirty_ = true;
  polish();
}

void ArrangementView::selectionChanged() {
  const auto &now = shell_->arrangement()->selection();
  std::vector<model::ClipId> differ;
  std::ranges::set_symmetric_difference(shownSelection_, now,
                                        std::back_inserter(differ));
  const model::Project &project = shell_->document()->project();
  for (const model::ClipId clip : differ) {
    const model::ClipLocation found = model::findClip(project, clip);
    if (found.track != nullptr) {
      invalidateTrack(found.track->id.value);
    }
  }
  shownSelection_ = now;
  polish();
}

void ArrangementView::pointSelectionChanged() {
  const AutomationLanes::Selection &now =
      shell_->arrangement()->lanes()->selection();
  const model::Project &project = shell_->document()->project();
  const auto invalidate = [&](const AutomationLanes::Selection &from,
                              const AutomationLanes::Selection &other) {
    for (const auto &[id, points] : from) {
      const auto same = other.find(id);
      const model::Track *track = model::findEnvelope(project, id).track;
      if (track != nullptr && (same == other.end() || same->second != points)) {
        dirtyLanes_.insert(track->id.value);
      }
    }
  };
  invalidate(shownPoints_, now);
  invalidate(now, shownPoints_);
  shownPoints_ = now;
  polish();
}

// --- Building, on the main thread ---

TileInput ArrangementView::tileInput() const {
  const Appearance &look = *shell_->appearance();
  QColor outline = look.text();
  outline.setAlphaF(0.5F);
  ArrangementController const *arrangement = shell_->arrangement();
  WaveformStore *waveforms = shell_->waveforms();
  return {
      .project = &shell_->document()->project(),
      .pixelsPerTick = arrangement->scale().pixelsPerTick(),
      .rowHeight = arrangement->trackHeight(),
      .line = 1.0,
      .palette =
          {
              .outline = outline,
              .selected = look.focus(),
              .darkText = lightColours().text,
              .lightText = darkColours().text,
          },
      .selected =
          [arrangement](model::ClipId clip) {
            return arrangement->isSelected(clip);
          },
      .waveform =
          [waveforms](model::MediaId media) { return waveforms->find(media); },
      .text = &text_,
  };
}

void ArrangementView::updatePolish() {
  if (shell_ == nullptr) {
    return;
  }
  QFont font = QGuiApplication::font();
  font.setPointSizeF(shell_->appearance()->fontPointSize());
  if (font != text_.font()) {
    text_.setFont(font);
    allDirty_ = true;
  }
  buildTiles();
  buildLaneTiles();
  if (viewDirty_) {
    buildBackground();
    buildRuler();
    viewDirty_ = false;
  }
  buildOverlay();
  buildPinned();
  buildDragText();
  // Every label a scene graph made anew would fill again.
  std::vector<const std::vector<Label> *> shown;
  shown.reserve(tiles_.size() + 2);
  for (const auto &entry : tiles_) {
    shown.push_back(&entry.second.content.labels);
  }
  shown.push_back(&rulerLabels_);
  shown.push_back(&pinnedLabels_);
  text_.trim(shown);
  update();
  Q_EMIT statsChanged();
}

void ArrangementView::buildTiles() {
  ArrangementController const &arrangement = *shell_->arrangement();
  const model::Project &project = shell_->document()->project();
  const double ppt = arrangement.scale().pixelsPerTick();
  if (ppt != builtPixelsPerTick_ ||
      arrangement.trackHeight() != builtRowHeight_) {
    allDirty_ = true;
  }
  const bool rebuildAll = allDirty_;
  if (allDirty_) {
    allLanesDirty_ = true;
    builtPixelsPerTick_ = ppt;
    builtRowHeight_ = arrangement.trackHeight();
    allDirty_ = false;
  }
  // The bands whose tracks changed.
  const int perBand = tracksPerBand(arrangement.trackHeight());
  std::set<std::int64_t> dirtyBands;
  for (std::size_t row = 0; row < project.tracks.size(); ++row) {
    if (dirtyTracks_.contains(project.tracks.at(row).id.value)) {
      dirtyBands.insert(static_cast<std::int64_t>(row) / perBand);
    }
  }
  dirtyTracks_.clear();

  // Tiles in sight, and one more all round so that a small scroll finds
  // them built.
  const auto [firstRow, lastRow] = arrangement.visibleRows();
  const double scrolled = arrangement.scale().left() * ppt;
  const auto [firstColumn, lastColumn] = wantedColumns();
  const int rowFrom = std::max(firstRow - 1, 0);
  const int rowTo =
      std::min(lastRow + 1, static_cast<int>(project.tracks.size()));

  std::set<TileKey> wanted;
  const TileInput input = tileInput();
  const std::span<const model::Track> tracks(project.tracks);
  const ArrangementRows rows = arrangement.rows();
  std::vector<double> tops;
  for (int band = rowFrom / perBand; band * perBand < rowTo; ++band) {
    const int bandRow = band * perBand;
    const auto first = static_cast<std::size_t>(bandRow);
    const std::size_t count =
        std::min(static_cast<std::size_t>(perBand), tracks.size() - first);
    tops.clear();
    for (std::size_t row = 0; row < count; ++row) {
      tops.push_back(rows.top(bandRow + static_cast<int>(row)) -
                     rows.top(bandRow));
    }
    for (std::int64_t column = firstColumn; column <= lastColumn; ++column) {
      const TileKey key{.band = band, .column = column};
      wanted.insert(key);
      auto [found, made] = tiles_.try_emplace(key);
      Tile &tile = found->second;
      if (made || rebuildAll || dirtyBands.contains(band)) {
        buildArrangementTile(input, tracks.subspan(first, count), tops, column,
                             tile.content);
        text_.prepare(tile.content.labels);
        tile.commit = true;
        ++tilesBuilt_;
      }
      tile.origin = {(static_cast<double>(column) * tileWidth) - scrolled,
                     arrangement.rowTop(bandRow) + arrangement.rulerHeight()};
    }
  }
  keepOnly(tiles_, wanted);
}

std::pair<std::int64_t, std::int64_t> ArrangementView::wantedColumns() const {
  const TimeScale &scale = shell_->arrangement()->scale();
  const double scrolled = scale.left() * scale.pixelsPerTick();
  const auto first =
      static_cast<std::int64_t>(std::floor(scrolled / tileWidth)) - 1;
  const auto last = static_cast<std::int64_t>(
      std::floor((scrolled + width()) / tileWidth) + 1);
  return {std::max<std::int64_t>(first, 0), last};
}

template <class Key>
void ArrangementView::keepOnly(std::map<Key, Tile> &tiles,
                               const std::set<Key> &wanted) {
  for (auto tile = tiles.begin(); tile != tiles.end();) {
    if (wanted.contains(tile->first)) {
      ++tile;
      continue;
    }
    if (tile->second.node != nullptr) {
      doomed_.push_back(tile->second.node);
      doomed_.push_back(tile->second.labelNode);
    }
    tile = tiles.erase(tile);
  }
}

void ArrangementView::buildLaneTiles() {
  const ArrangementController &arrangement = *shell_->arrangement();
  const AutomationLanes &lanes = *arrangement.lanes();
  const auto &tracks = shell_->document()->project().tracks;
  const Appearance &look = *shell_->appearance();
  const LanePalette palette{
      .curve = look.accent(),
      .selected = look.focus(),
      .faint = look.mutedText(),
      .stored = look.text(),
  };
  const ArrangementRows rows = arrangement.rows();
  const double scrolled =
      arrangement.scale().left() * arrangement.scale().pixelsPerTick();
  const auto [firstColumn, lastColumn] = wantedColumns();
  const auto [firstRow, lastRow] = arrangement.visibleRows();
  std::set<LaneTileKey> wanted;
  for (int row = firstRow; row < lastRow; ++row) {
    const model::TrackId track = tracks.at(static_cast<std::size_t>(row)).id;
    const bool dirty = allLanesDirty_ || dirtyLanes_.contains(track.value);
    for (int lane = 0; lane < lanes.laneCount(track); ++lane) {
      const double top = rows.laneTop(row, lane) - arrangement.scrollY();
      if (top + rows.laneHeight() <= 0.0 || top >= height()) {
        continue;
      }
      LaneInput input = lanes.input(track, lane, rows.laneHeight());
      input.palette = palette;
      for (std::int64_t column = firstColumn; column <= lastColumn; ++column) {
        const LaneTileKey key{
            .track = track.value,
            .lane = lane,
            .column = column,
        };
        wanted.insert(key);
        auto [found, made] = laneTiles_.try_emplace(key);
        Tile &tile = found->second;
        if (made || dirty) {
          buildLaneTile(input, column, tile.content);
          tile.commit = true;
          ++tilesBuilt_;
        }
        tile.origin = {(static_cast<double>(column) * tileWidth) - scrolled,
                       top + arrangement.rulerHeight()};
      }
    }
  }
  allLanesDirty_ = false;
  dirtyLanes_.clear();
  keepOnly(laneTiles_, wanted);
}

void ArrangementView::buildBackground() {
  const ArrangementController &arrangement = *shell_->arrangement();
  const Appearance &look = *shell_->appearance();
  const model::Project &project = shell_->document()->project();
  background_.clear();
  const double top = arrangement.rulerHeight();
  const auto [firstRow, lastRow] = arrangement.visibleRows();
  const ArrangementRows rows = arrangement.rows();
  for (int row = firstRow; row < lastRow; ++row) {
    background_.rect({0.0, top + arrangement.rowTop(row), width(),
                      arrangement.trackHeight()},
                     Rgba::from(row % 2 == 0 ? look.surface() : look.raised()));
    const double lanes = rows.top(row + 1) - rows.top(row) - rows.trackHeight();
    background_.rect({0.0, top + arrangement.rowTop(row) + rows.trackHeight(),
                      width(), lanes},
                     Rgba::from(look.window()));
  }
  const double lanesBottom = std::min(
      height(), top + arrangement.contentHeight() - arrangement.scrollY());
  const model::TickDuration step = gridStepFor(
      arrangement.scale(), project.timeSignature, Snap::followPixels);
  const Rgba bar = Rgba::from(look.divider());
  const Rgba beat = bar.faded(beatLineAlpha);
  for (const GridLine &line :
       gridLines(arrangement.scale(), project.timeSignature, step, width())) {
    background_.rect({line.x, top, 1.0, lanesBottom - top},
                     line.bar ? bar : beat);
  }
  for (int row = firstRow; row < lastRow; ++row) {
    const double under = top + arrangement.rowTop(row) + rows.trackHeight();
    const double bottom = top + arrangement.rowTop(row + 1);
    const auto lanes = std::lround((bottom - under) / rows.laneHeight());
    for (long lane = 0; lane < lanes; ++lane) {
      const double laneTop =
          under + (static_cast<double>(lane) * rows.laneHeight());
      background_.rect({0.0, laneTop - 1.0, width(), 1.0}, beat);
    }
    background_.rect({0.0, bottom - 1.0, width(), 1.0}, bar);
  }
  backgroundCommit_ = true;
}

void ArrangementView::buildRuler() {
  const ArrangementController &arrangement = *shell_->arrangement();
  const Appearance &look = *shell_->appearance();
  const model::Project &project = shell_->document()->project();
  const TimeScale &scale = arrangement.scale();
  const double height = arrangement.rulerHeight();
  ruler_.clear();
  rulerLabels_.clear();
  ruler_.rect({0.0, 0.0, width(), height}, Rgba::from(look.raised()));
  if (project.loop.enabled) {
    QColor loop = look.accent();
    loop.setAlphaF(static_cast<float>(loopAlpha));
    const double left = scale.x(project.loop.start);
    ruler_.rect(
        {left, height / 2, scale.width(project.loop.length), height / 2},
        Rgba::from(loop));
  }
  const Rgba tick = Rgba::from(look.mutedText());
  for (const BarLabel &label :
       barLabels(scale, project.timeSignature, width(), labelSpacing)) {
    ruler_.rect({label.x, height / 2, 1.0, height / 2}, tick);
    rulerLabels_.push_back({
        .position = {label.x + 3.0, 1.0},
        .text = QString::number(label.bar),
        .colour = look.text(),
    });
  }
  ruler_.rect({0.0, height - 1.0, width(), 1.0}, Rgba::from(look.divider()));
  // The start marker: a triangle pointing down onto its place.
  const double marker = scale.x(shell_->transport()->startMarker());
  const double size = height / 2;
  ruler_.triangleDown({marker - (size / 2), height - size, size, size},
                      Rgba::from(look.accent()));
  text_.prepare(rulerLabels_);
}

void ArrangementView::buildOverlay() {
  const ArrangementController &arrangement = *shell_->arrangement();
  overlay_.clear();
  if (const auto band = arrangement.rubberBand()) {
    QColor fill = shell_->appearance()->focus();
    fill.setAlphaF(0.15F);
    const QRectF area = band->translated(0.0, arrangement.rulerHeight());
    overlay_.rect(area, Rgba::from(fill));
    overlay_.frame(area, 1.0, Rgba::from(shell_->appearance()->focus()));
  }
  // The track a clip dragged from the session would land on: framed when it
  // takes it, crossed out when it is of another kind (doc 12, principle 7).
  if (const auto hint = shell_->session()->arrangementHint()) {
    const auto &tracks = shell_->document()->project().tracks;
    const auto row = static_cast<int>(
        std::ranges::find(tracks, hint->track, &model::Track::id) -
        tracks.begin());
    const QRectF lane(0.0, arrangement.rulerHeight() + arrangement.rowTop(row),
                      width(), arrangement.trackHeight());
    const Appearance &look = *shell_->appearance();
    overlay_.frame(lane, 2.0,
                   Rgba::from(hint->accepted ? look.accent() : look.error()));
    if (!hint->accepted) {
      const double size = std::min(lane.height(), crossSize);
      overlay_.cross({lane.center().x() - (size / 2),
                      lane.center().y() - (size / 2), size, size},
                     2.0, Rgba::from(look.error()));
    }
  }
  overlayCommit_ = true;
}

void ArrangementView::buildPinned() {
  const ArrangementController &arrangement = *shell_->arrangement();
  const model::Project &project = shell_->document()->project();
  pinned_.clear();
  pinnedLabels_.clear();
  const double line = text_.lineHeight();
  const double row = arrangement.trackHeight();
  if (row < line + (2 * labelPadding)) {
    return;
  }
  // The clip under the left edge of each track in sight, whose own name has
  // scrolled away: its name is shown at the edge, over its colour.
  const double edge = arrangement.scale().ticksAt(0.0);
  const TilePalette colours = tileInput().palette;
  const auto [firstRow, lastRow] = arrangement.visibleRows();
  for (int index = firstRow; index < lastRow; ++index) {
    const auto &clips =
        project.tracks.at(static_cast<std::size_t>(index)).arrangement;
    const auto clip =
        std::ranges::upper_bound(clips, edge, {}, [](const model::Clip &each) {
          return static_cast<double>(each.end().ticks);
        });
    if (clip == clips.end() ||
        arrangement.scale().x(clip->extent.position) + labelPadding >= 0.0) {
      continue;
    }
    const double right = arrangement.scale().x(clip->end());
    const QString name = text_.elided(QString::fromStdString(clip->name),
                                      right - (2 * labelPadding));
    if (name.isEmpty()) {
      continue;
    }
    const double top =
        arrangement.rulerHeight() + arrangement.rowTop(index) + 1.0;
    const QColor body = QColor::fromRgb(static_cast<QRgb>(clip->colour.rgb));
    const double width = QFontMetricsF(text_.font()).horizontalAdvance(name);
    pinned_.rect({0.0, top + 1.0, width + (2 * labelPadding),
                  line + (2 * labelPadding) - 2.0},
                 Rgba::from(body));
    pinnedLabels_.push_back({
        .position = {labelPadding, top + labelPadding},
        .text = name,
        .colour = textOn(body, colours),
    });
  }
  text_.prepare(pinnedLabels_);
}

void ArrangementView::buildDragText() {
  const ArrangementController &arrangement = *shell_->arrangement();
  const QString text = arrangement.lanes()->dragText();
  if (text.isEmpty()) {
    return;
  }
  // Above the pointer to its right, and always inside the view.
  const Appearance &look = *shell_->appearance();
  const QSizeF size(QFontMetricsF(text_.font()).horizontalAdvance(text) +
                        (2 * labelPadding),
                    text_.lineHeight() + (2 * labelPadding));
  const QPointF pointer = arrangement.lanes()->dragPoint() +
                          QPointF(0.0, arrangement.rulerHeight());
  const QPointF at(std::clamp(pointer.x() + dragTextDistance, 0.0,
                              std::max(width() - size.width(), 0.0)),
                   std::clamp(pointer.y() - dragTextDistance - size.height(),
                              arrangement.rulerHeight(),
                              std::max(height() - size.height(),
                                       arrangement.rulerHeight())));
  pinned_.rect({at, size}, Rgba::from(look.raised()));
  pinned_.frame({at, size}, 1.0, Rgba::from(look.divider()));
  pinnedLabels_.push_back({
      .position = at + QPointF(labelPadding, labelPadding),
      .text = text,
      .colour = look.text(),
  });
  text_.prepare(pinnedLabels_);
}

// --- Synchronisation, main thread blocked ---

void ArrangementView::synchronise(Tile &tile, ViewNodes &nodes) {
  if (tile.node == nullptr) {
    auto node = std::make_unique<QSGTransformNode>();
    auto geometry = makeMeshNode();
    tile.geometry = geometry.get();
    node->appendChildNode(geometry.release());
    tile.node = node.get();
    nodes.content->appendChildNode(node.release());
    // Labels go above every tile's body, so that a name running on past
    // its tile's edge is not covered by the next tile.
    auto labels = std::make_unique<QSGTransformNode>();
    tile.text = window()->createTextNode();
    labels->appendChildNode(tile.text);
    tile.labelNode = labels.get();
    nodes.labels->appendChildNode(labels.release());
  }
  if (tile.commit) {
    tile.content.mesh.commit(*tile.geometry);
    text_.fill(*tile.text, tile.content.labels);
    tile.commit = false;
  }
  QMatrix4x4 matrix;
  matrix.translate(static_cast<float>(tile.origin.x()),
                   static_cast<float>(tile.origin.y()));
  if (tile.node->matrix() != matrix) {
    tile.node->setMatrix(matrix);
    tile.labelNode->setMatrix(matrix);
  }
}

QSGNode *ArrangementView::updatePaintNode(QSGNode *old,
                                          UpdatePaintNodeData * /*data*/) {
  if (shell_ == nullptr) {
    return old;
  }
  auto *root = dynamic_cast<ViewNodes *>(old);
  if (root == nullptr) {
    root = makeViewNodes(*window()).release();
    // A new scene graph: every tile's nodes are to be made.
    const auto forget = [](auto &tiles) {
      for (auto &[key, tile] : tiles) {
        tile.node = nullptr;
        tile.commit = true;
      }
    };
    forget(tiles_);
    forget(laneTiles_);
    doomed_.clear();
    backgroundCommit_ = true;
    overlayCommit_ = true;
  }
  const ArrangementController &arrangement = *shell_->arrangement();
  for (QSGNode *node : doomed_) {
    destroyChild(*node->parent(), node);
  }
  doomed_.clear();
  setClipRect(*root->clip,
              QRectF(0.0, arrangement.rulerHeight(), width(),
                     std::max(height() - arrangement.rulerHeight(), 0.0)));
  for (auto &[key, tile] : tiles_) {
    synchronise(tile, *root);
  }
  for (auto &[key, tile] : laneTiles_) {
    synchronise(tile, *root);
  }
  const bool backgroundCommitted = backgroundCommit_;
  if (backgroundCommit_) {
    background_.commit(*root->background);
    ruler_.commit(*root->ruler);
    text_.fill(*root->rulerText, rulerLabels_);
    backgroundCommit_ = false;
  }
  if (overlayCommit_) {
    overlay_.commit(*root->overlay);
    pinned_.commit(*root->pinned);
    text_.fill(*root->pinnedText, pinnedLabels_);
    overlayCommit_ = false;
  }
  if (root->playheadHeight != height() || backgroundCommitted) {
    Mesh playhead;
    playhead.rect({-markerWidth / 2, 0.0, markerWidth, height()},
                  Rgba::from(shell_->appearance()->text()));
    playhead.commit(*root->playhead);
    root->playheadHeight = height();
  }
  QMatrix4x4 matrix;
  matrix.translate(static_cast<float>(playheadX()), 0.0F);
  root->playheadMove->setMatrix(matrix);
  return root;
}

void ArrangementView::geometryChange(const QRectF &newGeometry,
                                     const QRectF &oldGeometry) {
  QQuickItem::geometryChange(newGeometry, oldGeometry);
  if (shell_ != nullptr) {
    ArrangementController *arrangement = shell_->arrangement();
    arrangement->setViewport(
        {newGeometry.width(),
         std::max(newGeometry.height() - arrangement->rulerHeight(), 0.0)});
  }
  viewChanged();
}

// --- Pointer ---

QPointF ArrangementView::lanePoint(QPointF point) const {
  return {point.x(), point.y() - shell_->arrangement()->rulerHeight()};
}

void ArrangementView::mousePressEvent(QMouseEvent *event) {
  pointerPress(event, 1);
}

void ArrangementView::mouseDoubleClickEvent(QMouseEvent *event) {
  pointerPress(event, 2);
}

void ArrangementView::pointerPress(QMouseEvent *event, int clicks) {
  if (shell_ == nullptr) {
    event->ignore();
    return;
  }
  forceActiveFocus(Qt::MouseFocusReason);
  ArrangementController *arrangement = shell_->arrangement();
  if (event->position().y() >= arrangement->rulerHeight()) {
    arrangement->press(lanePoint(event->position()), event->modifiers(),
                       clicks);
  } else if (clicks == 1) {
    arrangement->rulerPress(event->position().x(), event->modifiers());
  }
  event->accept();
}

void ArrangementView::setSessionView(QQuickItem *view) {
  if (view == sessionView_) {
    return;
  }
  sessionView_ = view;
  Q_EMIT sessionViewChanged();
}

std::optional<model::SlotId>
ArrangementView::sessionTarget(QPointF scene) const {
  if (sessionView_ == nullptr || !sessionView_->isVisible()) {
    return std::nullopt;
  }
  const QPointF local = sessionView_->mapFromScene(scene);
  if (!sessionView_->contains(local)) {
    return std::nullopt;
  }
  const SessionController &session = *shell_->session();
  const auto hit = session.hitAt(local);
  if (hit.area != SessionController::Hit::Area::Slot) {
    return std::nullopt;
  }
  return shell_->document()
      ->project()
      .tracks.at(static_cast<std::size_t>(hit.track))
      .slots.at(static_cast<std::size_t>(hit.scene))
      .id;
}

void ArrangementView::mouseMoveEvent(QMouseEvent *event) {
  ArrangementController &arrangement = *shell_->arrangement();
  // After Escape the pointer goes on moving with no drag.
  if (!arrangement.dragging()) {
    return;
  }
  arrangement.dragToSession(sessionTarget(event->scenePosition()));
  arrangement.move(lanePoint(event->position()), event->modifiers());
  buildOverlay();
  update();
}

void ArrangementView::mouseReleaseEvent(QMouseEvent *event) {
  shell_->arrangement()->release(lanePoint(event->position()),
                                 event->modifiers());
}

void ArrangementView::mouseUngrabEvent() {
  // A drag whose grab is taken away is cancelled, never kept.
  if (shell_ != nullptr) {
    shell_->arrangement()->cancelDrag();
  }
}

void ArrangementView::hoverMoveEvent(QHoverEvent *event) {
  if (shell_ == nullptr) {
    return;
  }
  const QPointF point = event->position();
  setCursor(point.y() < shell_->arrangement()->rulerHeight()
                ? Qt::ArrowCursor
                : shell_->arrangement()->cursorAt(lanePoint(point)));
}

void ArrangementView::wheelEvent(QWheelEvent *event) {
  if (shell_ == nullptr) {
    event->ignore();
    return;
  }
  shell_->arrangement()->wheel(
      event->angleDelta(), lanePoint(event->position()), event->modifiers());
  event->accept();
}

} // namespace lina::ui
