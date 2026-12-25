// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/session_view.hpp"

#include "lina/ui/arrangement_controller.hpp"
#include "lina/ui/session_controller.hpp"
#include "lina/ui/sg_nodes.hpp"
#include "lina/ui/timeline.hpp"
#include "lina/ui/track_list_model.hpp"
#include "lina/ui/track_selection.hpp"

#include <QQuickWindow>
#include <QSGClipNode>
#include <QSGGeometryNode>
#include <QSGTextNode>
#include <QSGTransformNode>

#include <algorithm>
#include <cmath>
#include <utility>

namespace lina::ui {

namespace {

constexpr double padding = 4.0;
/// The glyph of a launch control, as a share of the row height.
constexpr double glyphShare = 0.4;
constexpr double progressHeight = 3.0;
constexpr double selectedWidth = 2.0;

QColor colourOf(const model::Colour &colour) {
  return QColor::fromRgb(static_cast<QRgb>(colour.rgb));
}

/// A centred square of `size` inside `area`.
QRectF centred(const QRectF &area, double size) {
  return {area.center().x() - (size / 2), area.center().y() - (size / 2), size,
          size};
}

} // namespace

void buildSessionColumn(const model::Track &track, double columnWidth,
                        double rowHeight, const TilePalette &palette,
                        const QColor &cell, const TextLayouts &text,
                        TileContent &out) {
  out.mesh.clear();
  out.labels.clear();
  out.clips = 0;
  const Rgba outline = Rgba::from(palette.outline);
  for (std::size_t scene = 0; scene < track.slots.size(); ++scene) {
    const QRectF area(1.0, (static_cast<double>(scene) * rowHeight) + 1.0,
                      columnWidth - 2.0, rowHeight - 2.0);
    const model::Slot &slot = track.slots.at(scene);
    if (!slot.clip) {
      out.mesh.rect(area, Rgba::from(cell));
      continue;
    }
    ++out.clips;
    const QColor body = colourOf(slot.clip->colour);
    out.mesh.rect(area, Rgba::from(body));
    out.mesh.frame(area, 1.0, outline);
    const double left = area.left() + rowHeight;
    const QString name = text.elided(QString::fromStdString(slot.clip->name),
                                     area.right() - left - padding);
    if (!name.isEmpty()) {
      out.labels.push_back({
          .position = {left, area.center().y() - (text.lineHeight() / 2)},
          .text = name,
          .colour = textOn(body, palette),
      });
    }
  }
}

double clipProgress(const model::Clip &clip, model::TickPosition position) {
  const bool loop = clip.loop.enabled && clip.loop.length.ticks > 0;
  const std::int64_t start =
      loop ? clip.loop.start.ticks : clip.extent.contentStart.ticks;
  const std::int64_t length =
      loop ? clip.loop.length.ticks : clip.extent.length.ticks;
  if (length <= 0) {
    return 0.0;
  }
  return std::clamp(static_cast<double>(position.ticks - start) /
                        static_cast<double>(length),
                    0.0, 1.0);
}

void drawSlotState(const bridge::SlotView &state, const model::Clip *clip,
                   const QRectF &cell, Rgba ink, Rgba active, Rgba record,
                   Mesh &mesh) {
  using bridge::SlotState;
  const bool recording = state.state == SlotState::RecordQueued ||
                         state.state == SlotState::Recording;
  // A slot that records has no clip until the take is in.
  if (state.state == SlotState::Empty || (clip == nullptr && !recording)) {
    return;
  }
  const QRectF control(cell.left(), cell.top(), cell.height(), cell.height());
  const double size = cell.height() * glyphShare;
  const QRectF glyph = centred(control, size);
  const bool boxed = state.state == SlotState::Queued ||
                     state.state == SlotState::RecordQueued;
  const bool sounding = state.state == SlotState::Playing ||
                        state.state == SlotState::Stopping ||
                        state.state == SlotState::Recording;
  Rgba colour = sounding ? active : ink;
  if (recording) {
    colour = record;
  }
  if (state.state == SlotState::Stopping) {
    mesh.rect(glyph, colour);
  } else if (recording) {
    mesh.diamond(glyph, colour);
  } else {
    mesh.triangle(glyph, colour);
  }
  if (boxed) {
    mesh.frame(centred(control, size * 1.8), 1.0, colour);
  }
  if (sounding && clip != nullptr && state.position) {
    const double share = clipProgress(*clip, *state.position);
    mesh.rect({cell.left(), cell.bottom() - progressHeight,
               cell.width() * share, progressHeight},
              colour);
  }
}

SessionGridView::SessionGridView(QQuickItem *parent) : QQuickItem(parent) {
  setFlag(ItemHasContents);
  setAcceptedMouseButtons(Qt::LeftButton);
  setClip(true);
}

SessionGridView::~SessionGridView() = default;

void SessionGridView::setShell(Shell *shell) {
  if (shell == shell_) {
    return;
  }
  for (const auto &connection : connections_) {
    disconnect(connection);
  }
  connections_.clear();
  shell_ = shell;
  if (shell_ != nullptr) {
    SessionController *session = shell_->session();
    connections_ = {
        connect(shell_->document(), &DocumentController::projectChanged, this,
                &SessionGridView::changed),
        connect(shell_->document(), &DocumentController::projectReset, this,
                &SessionGridView::invalidateAll),
        connect(session, &SessionController::viewChanged, this,
                &SessionGridView::refresh),
        connect(session, &SessionController::stateChanged, this,
                &SessionGridView::stateChanged),
        connect(session, &SessionController::selectionChanged, this,
                &SessionGridView::refresh),
        connect(session, &SessionController::draggingChanged, this,
                &SessionGridView::refresh),
        connect(shell_->selection(), &TrackSelection::changed, this,
                &SessionGridView::refresh),
        // A clip dragged here from the arrangement: where it would go.
        connect(shell_->arrangement(), &ArrangementController::draggingChanged,
                this, &SessionGridView::refresh),
        connect(shell_->appearance(), &Appearance::coloursChanged, this,
                &SessionGridView::invalidateAll),
        connect(shell_->appearance(), &Appearance::scaleChanged, this,
                &SessionGridView::invalidateAll),
    };
    session->setViewport(size());
  }
  invalidateAll();
  Q_EMIT shellChanged();
}

const TileContent *SessionGridView::tile(model::TrackId track) const {
  const auto found = tiles_.find(track.value);
  return found == tiles_.end() ? nullptr : &found->second.content;
}

void SessionGridView::changed(const model::ChangeSet &changes) {
  for (const model::Change &change : changes.changes()) {
    if (change.object.kind == model::ObjectKind::Scene ||
        (change.object.kind == model::ObjectKind::Project &&
         change.properties.contains(model::Property::SceneOrder))) {
      allDirty_ = true;
    }
    if (change.object.kind == model::ObjectKind::Track) {
      dirtyTracks_.insert(change.object.id);
    }
    if (change.object.kind == model::ObjectKind::Clip ||
        change.object.kind == model::ObjectKind::Slot) {
      for (const model::ObjectRef parent :
           {change.parent, change.previousParent}) {
        if (parent.kind == model::ObjectKind::Slot) {
          const model::SlotLocation slot = model::findSlot(
              shell_->document()->project(), model::SlotId{parent.id});
          if (slot.track != nullptr) {
            dirtyTracks_.insert(slot.track->id.value);
          } else {
            allDirty_ = true;
          }
        } else if (parent.kind == model::ObjectKind::Track) {
          dirtyTracks_.insert(parent.id);
        }
      }
    }
  }
  frameCommit_ = true;
  polish();
}

void SessionGridView::invalidateAll() {
  allDirty_ = true;
  frameCommit_ = true;
  polish();
}

void SessionGridView::stateChanged() {
  // While playing the state changes every frame with the clips' progress,
  // which only the overlay shows; the header shows which tracks are
  // suspended.
  std::vector<bool> suspension;
  for (const auto &track : shell_->session()->state().tracks) {
    suspension.push_back(track.suspended);
  }
  if (suspension != shownSuspension_) {
    shownSuspension_ = std::move(suspension);
    frameCommit_ = true;
  }
  polish();
}

void SessionGridView::refresh() {
  frameCommit_ = true;
  polish();
}

TilePalette SessionGridView::palette() const {
  const Appearance &look = *shell_->appearance();
  QColor outline = look.text();
  outline.setAlphaF(0.5F);
  return {
      .outline = outline,
      .selected = look.focus(),
      .darkText = lightColours().text,
      .lightText = darkColours().text,
  };
}

void SessionGridView::updatePolish() {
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
  if (frameCommit_) {
    buildFrame();
  }
  buildOverlay();
  // Every label a scene graph made anew would fill again.
  std::vector<const std::vector<Label> *> shown;
  shown.reserve(tiles_.size() + 2);
  for (const auto &entry : tiles_) {
    shown.push_back(&entry.second.content.labels);
  }
  shown.push_back(&frameLabels_);
  shown.push_back(&sceneLabels_);
  text_.trim(shown);
  update();
  Q_EMIT statsChanged();
}

void SessionGridView::buildTiles() {
  const SessionController &session = *shell_->session();
  const model::Project &project = shell_->document()->project();
  // Column widths and row heights both follow the size of everything.
  if (session.rowHeight() != builtRow_) {
    allDirty_ = true;
  }
  if (allDirty_) {
    for (const auto &[track, tile] : tiles_) {
      dirtyTracks_.insert(track);
    }
    builtRow_ = session.rowHeight();
    allDirty_ = false;
  }
  const auto [first, last] = session.visibleTracks();
  const int from = std::max(first - 1, 0);
  const int to = std::min(last + 1, static_cast<int>(project.tracks.size()));
  std::set<std::uint64_t> wanted;
  const TilePalette colours = palette();
  for (int index = from; index < to; ++index) {
    const model::Track &track =
        project.tracks.at(static_cast<std::size_t>(index));
    wanted.insert(track.id.value);
    auto [found, made] = tiles_.try_emplace(track.id.value);
    Tile &tile = found->second;
    if (made || dirtyTracks_.contains(track.id.value)) {
      buildSessionColumn(track, session.columnWidth(), session.rowHeight(),
                         colours, shell_->appearance()->raised(), text_,
                         tile.content);
      text_.prepare(tile.content.labels);
      tile.commit = true;
      ++tilesBuilt_;
    }
    tile.origin = {session.columnLeft(index), session.rowTop(0)};
  }
  dirtyTracks_.clear();
  for (auto tile = tiles_.begin(); tile != tiles_.end();) {
    if (wanted.contains(tile->first)) {
      ++tile;
      continue;
    }
    if (tile->second.node != nullptr) {
      doomed_.push_back(tile->second.node);
    }
    tile = tiles_.erase(tile);
  }
}

void SessionGridView::buildFrame() {
  const SessionController &session = *shell_->session();
  const Appearance &look = *shell_->appearance();
  const model::Project &project = shell_->document()->project();
  frame_.clear();
  frameLabels_.clear();
  side_.clear();
  sceneLabels_.clear();
  const double header = session.headerHeight();
  const double footer = session.footerHeight();
  const double bottom = height() - footer;
  const double column = session.columnWidth();
  const Rgba raised = Rgba::from(look.raised());
  const Rgba divider = Rgba::from(look.divider());
  const Rgba ink = Rgba::from(look.text());
  const Rgba warning = Rgba::from(look.warning());
  const double line = text_.lineHeight();

  // The header row and the stop row, scrolled with the columns.
  frame_.rect({0.0, 0.0, width(), header}, raised);
  frame_.rect({0.0, bottom, width(), footer}, raised);
  const auto columns = columnsOf(project);
  const auto [first, last] = session.visibleColumns();
  for (int index = first; index < last; ++index) {
    const model::Track &track = *columns.at(static_cast<std::size_t>(index));
    const double left = session.columnLeft(index);
    frame_.rect({left, 0.0, 4.0, header}, Rgba::from(colourOf(track.colour)));
    frame_.rect({left + column - 1.0, 0.0, 1.0, height()}, divider);
    const QString name = text_.elided(QString::fromStdString(track.name),
                                      column - (3 * padding));
    if (!name.isEmpty()) {
      frameLabels_.push_back({
          .position = {left + (2 * padding), padding},
          .text = name,
          .colour = look.text(),
      });
    }
    if (session.suspended(index)) {
      // Not by colour alone: a striped band and the words.
      const QRectF band(left + padding, header / 2, column - (2 * padding),
                        (header / 2) - padding);
      frame_.frame(band, 1.0, warning);
      const auto stripes = static_cast<int>(band.height() / 4.0);
      for (int stripe = 0; stripe < stripes; ++stripe) {
        frame_.rect({band.left() + 2.0 + (4.0 * stripe), band.top() + 1.0, 2.0,
                     band.height() - 2.0},
                    warning);
      }
      const QString back = text_.elided(tr("Back to arrangement"),
                                        band.width() - band.height() - padding);
      frameLabels_.push_back({
          .position =
              {
                  band.left() + band.height(),
                  band.center().y() - (line / 2),
              },
          .text = back,
          .colour = look.text(),
      });
    } else if (const QString problem =
                   text_.elided(trackProblem(track), column - (3 * padding));
               !problem.isEmpty()) {
      frameLabels_.push_back({
          .position = {left + (2 * padding), (header * 3 / 4) - (line / 2)},
          .text = problem,
          .colour = look.warning(),
      });
    }
    if (track.id == shell_->selection()->track()) {
      frame_.frame({left, 0.0, column - 1.0, header - 1.0}, selectedWidth,
                   Rgba::from(look.focus()));
    }
    // The track's stop control: a square. Return tracks and the master play
    // no clips.
    if (std::cmp_less(index, project.tracks.size())) {
      const QRectF stop(left, bottom, column, footer);
      frame_.rect(centred(stop, footer * glyphShare), ink);
    }
  }
  frame_.rect({0.0, header - 1.0, width(), 1.0}, divider);
  frame_.rect({0.0, bottom, width(), 1.0}, divider);

  // The scene column, scrolled with the rows, and "stop all clips".
  side_.rect({0.0, header, session.sceneWidth(), bottom - header}, raised);
  const auto [firstScene, lastScene] = session.visibleScenes();
  const double row = session.rowHeight();
  for (int scene = firstScene; scene < lastScene; ++scene) {
    const model::Scene &each =
        project.scenes.at(static_cast<std::size_t>(scene));
    const double top = session.rowTop(scene);
    const QRectF area(0.0, top, session.sceneWidth(), row);
    side_.triangle(centred({0.0, top, row, row}, row * glyphShare), ink);
    if (session.selectedScene() == each.id) {
      side_.frame(area.adjusted(1.0, 1.0, -1.0, -1.0), selectedWidth,
                  Rgba::from(look.focus()));
    }
    side_.rect({0.0, top + row - 1.0, session.sceneWidth(), 1.0}, divider);
    const QString name = text_.elided(QString::fromStdString(each.name),
                                      session.sceneWidth() - row - padding);
    if (!name.isEmpty()) {
      sceneLabels_.push_back({
          .position = {row, area.center().y() - (line / 2)},
          .text = name,
          .colour = look.text(),
      });
    }
  }
  side_.rect({0.0, 0.0, session.sceneWidth(), header}, raised);
  side_.rect({0.0, bottom, session.sceneWidth(), footer}, raised);
  side_.rect(centred({0.0, bottom, footer, footer}, footer * glyphShare), ink);
  const QString all =
      text_.elided(tr("Stop all clips"), session.sceneWidth() - footer);
  sceneLabels_.push_back({
      .position = {footer, bottom + (footer / 2) - (line / 2)},
      .text = all,
      .colour = look.text(),
  });
  side_.rect({session.sceneWidth() - 1.0, 0.0, 1.0, height()}, divider);
  text_.prepare(frameLabels_);
  text_.prepare(sceneLabels_);
}

void SessionGridView::buildOverlay() {
  const SessionController &session = *shell_->session();
  const Appearance &look = *shell_->appearance();
  const model::Project &project = shell_->document()->project();
  overlay_.clear();
  const auto [first, last] = session.visibleTracks();
  const auto [firstScene, lastScene] = session.visibleScenes();
  const double column = session.columnWidth();
  const double row = session.rowHeight();
  const Rgba ink = Rgba::from(look.text());
  const Rgba active = Rgba::from(look.accent());
  const Rgba record = Rgba::from(look.error());
  const Rgba focus = Rgba::from(look.focus());
  for (int track = first; track < last; ++track) {
    const auto &slots =
        project.tracks.at(static_cast<std::size_t>(track)).slots;
    for (int scene = firstScene; scene < lastScene; ++scene) {
      const model::Slot &slot = slots.at(static_cast<std::size_t>(scene));
      const QRectF cell(session.columnLeft(track) + 1.0,
                        session.rowTop(scene) + 1.0, column - 2.0, row - 2.0);
      drawSlotState(session.slotState(track, scene),
                    slot.clip ? &*slot.clip : nullptr, cell, ink, active,
                    record, overlay_);
      if (session.isSelected(slot.id)) {
        overlay_.frame(cell, selectedWidth, focus);
      }
    }
  }
  if (const auto band = session.rubberBand()) {
    QColor fill = look.focus();
    fill.setAlphaF(0.15F);
    overlay_.rect(*band, Rgba::from(fill));
    overlay_.frame(*band, 1.0, focus);
  }
  // Where a dragged clip would go, framed; where it cannot, crossed out
  // (doc 12, principle 7).
  const auto mark = [&](int track, int scene, bool accepted) {
    const QRectF cell(session.columnLeft(track), session.rowTop(scene), column,
                      row);
    overlay_.frame(cell, selectedWidth, accepted ? active : record);
    if (!accepted) {
      overlay_.cross(centred(cell, row * glyphShare * 2), selectedWidth,
                     record);
    }
  };
  if (const auto hint = shell_->arrangement()->sessionHint()) {
    const auto &tracks = project.tracks;
    for (std::size_t track = 0; track < tracks.size(); ++track) {
      const auto &slots = tracks.at(track).slots;
      const auto found = std::ranges::find(slots, hint->slot, &model::Slot::id);
      if (found != slots.end()) {
        mark(static_cast<int>(track), static_cast<int>(found - slots.begin()),
             hint->accepted);
      }
    }
  }
  if (const auto refused = session.refusedTarget()) {
    mark(refused->first, refused->second, false);
  }
  if (const auto target = session.dropTarget()) {
    const QRectF cell(session.columnLeft(target->first),
                      session.rowTop(target->second), column, row);
    overlay_.frame(cell, selectedWidth, Rgba::from(look.accent()));
  }
}

QSGNode *SessionGridView::updatePaintNode(QSGNode *old,
                                          UpdatePaintNodeData * /*data*/) {
  if (shell_ == nullptr) {
    return old;
  }
  auto *root = dynamic_cast<ViewNodes *>(old);
  if (root == nullptr) {
    root = makeViewNodes(*window()).release();
    for (auto &[track, tile] : tiles_) {
      tile.node = nullptr;
      tile.commit = true;
    }
    doomed_.clear();
    frameCommit_ = true;
  }
  const SessionController &session = *shell_->session();
  for (QSGNode *node : doomed_) {
    destroyChild(*root->content, node);
  }
  doomed_.clear();
  setClipRect(*root->clip, QRectF(session.sceneWidth(), session.headerHeight(),
                                  std::max(width() - session.sceneWidth(), 0.0),
                                  std::max(height() - session.headerHeight() -
                                               session.footerHeight(),
                                           0.0)));
  for (auto &[track, tile] : tiles_) {
    if (tile.node == nullptr) {
      auto node = std::make_unique<QSGTransformNode>();
      auto geometry = makeMeshNode();
      tile.geometry = geometry.get();
      node->appendChildNode(geometry.release());
      tile.text = window()->createTextNode();
      node->appendChildNode(tile.text);
      tile.node = node.get();
      root->content->appendChildNode(node.release());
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
    }
  }
  overlay_.commit(*root->overlay);
  if (frameCommit_) {
    frame_.commit(*root->ruler);
    text_.fill(*root->rulerText, frameLabels_);
    side_.commit(*root->side);
    text_.fill(*root->sideText, sceneLabels_);
    frameCommit_ = false;
  }
  return root;
}

void SessionGridView::geometryChange(const QRectF &newGeometry,
                                     const QRectF &oldGeometry) {
  QQuickItem::geometryChange(newGeometry, oldGeometry);
  if (shell_ != nullptr) {
    shell_->session()->setViewport(newGeometry.size());
  }
  refresh();
}

void SessionGridView::mousePressEvent(QMouseEvent *event) {
  pointerPress(event, 1);
}

void SessionGridView::mouseDoubleClickEvent(QMouseEvent *event) {
  pointerPress(event, 2);
}

void SessionGridView::pointerPress(QMouseEvent *event, int clicks) {
  if (shell_ == nullptr) {
    event->ignore();
    return;
  }
  forceActiveFocus(Qt::MouseFocusReason);
  shell_->session()->press(event->position(), event->modifiers(), clicks);
  event->accept();
}

void SessionGridView::setArrangementView(QQuickItem *view) {
  if (view == arrangementView_) {
    return;
  }
  arrangementView_ = view;
  Q_EMIT arrangementViewChanged();
}

std::optional<std::pair<model::TrackId, model::TickPosition>>
SessionGridView::arrangementTarget(QPointF scene,
                                   Qt::KeyboardModifiers modifiers) const {
  if (arrangementView_ == nullptr || !arrangementView_->isVisible()) {
    return std::nullopt;
  }
  const QPointF local = arrangementView_->mapFromScene(scene);
  const ArrangementController &arrangement = *shell_->arrangement();
  if (!arrangementView_->contains(local) ||
      local.y() < arrangement.rulerHeight()) {
    return std::nullopt;
  }
  const QPointF lane(local.x(), local.y() - arrangement.rulerHeight());
  const auto hit = arrangement.hitAt(lane);
  if (hit.row < 0) {
    return std::nullopt;
  }
  const auto grid = modifiers.testFlag(Qt::AltModifier)
                        ? std::nullopt
                        : arrangement.snapGrid();
  return std::pair{hit.track,
                   snapped(arrangement.scale().positionAt(lane.x()), grid)};
}

void SessionGridView::mouseMoveEvent(QMouseEvent *event) {
  SessionController &session = *shell_->session();
  const auto target =
      arrangementTarget(event->scenePosition(), event->modifiers());
  // Without a drag (after Escape) these do nothing.
  session.dragToArrangement(target);
  if (!target) {
    session.move(event->position(), event->modifiers());
  }
}

void SessionGridView::mouseReleaseEvent(QMouseEvent *event) {
  shell_->session()->release(event->position(), event->modifiers());
}

void SessionGridView::mouseUngrabEvent() {
  if (shell_ != nullptr) {
    shell_->session()->cancelDrag();
  }
}

void SessionGridView::wheelEvent(QWheelEvent *event) {
  if (shell_ == nullptr) {
    event->ignore();
    return;
  }
  shell_->session()->wheel(event->angleDelta(), event->modifiers());
  event->accept();
}

} // namespace lina::ui
