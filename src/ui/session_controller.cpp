// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/session_controller.hpp"

#include "lina/model/command.hpp"
#include "lina/ui/appearance.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/placement.hpp"
#include "lina/ui/track_selection.hpp"
#include "lina/ui/transport_controller.hpp"

#include <QLineF>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace lina::ui {

namespace {

constexpr double notch = 120.0;
constexpr double notchPixels = 48.0;

struct Place {
  int track{-1};
  int scene{-1};
};

/// Where a slot is in the grid, or nowhere.
Place placeOf(const model::Project &project, model::SlotId slot) {
  for (std::size_t track = 0; track < project.tracks.size(); ++track) {
    const auto &slots = project.tracks.at(track).slots;
    const auto found = std::ranges::find(slots, slot, &model::Slot::id);
    if (found != slots.end()) {
      return {
          .track = static_cast<int>(track),
          .scene = static_cast<int>(found - slots.begin()),
      };
    }
  }
  return {};
}

} // namespace

SessionController::SessionController(DocumentController &document,
                                     TransportController &transport,
                                     bridge::Playback &playback,
                                     const Appearance &appearance,
                                     QObject *parent)
    : QObject(parent), document_(&document), transport_(&transport),
      playback_(&playback), appearance_(&appearance) {
  connect(document_, &DocumentController::projectChanged, this,
          &SessionController::follow);
  connect(document_, &DocumentController::gestureEnded, this,
          &SessionController::dropDrag);
  connect(document_, &DocumentController::projectReset, this, [this] {
    cancelDrag();
    clearSelection();
    scrollX_ = 0.0;
    scrollY_ = 0.0;
    poll();
    Q_EMIT viewChanged();
  });
  connect(transport_, &TransportController::positionChanged, this,
          [this] { poll(); });
  connect(transport_, &TransportController::playingChanged, this,
          [this] { poll(); });
  connect(&appearance, &Appearance::scaleChanged, this, [this] {
    clampScroll();
    Q_EMIT viewChanged();
  });
  poll();
}

const model::Project &SessionController::project() const {
  return document_->project();
}

// --- Layout ---

double SessionController::headerHeight() const {
  return std::round(headerUnits * appearance_->unit());
}

double SessionController::footerHeight() const {
  return std::round(footerUnits * appearance_->unit());
}

double SessionController::sceneWidth() const {
  return std::round(sceneUnits * appearance_->unit());
}

double SessionController::columnWidth() const {
  return std::round(columnUnits * appearance_->unit());
}

double SessionController::rowHeight() const {
  return std::round(rowUnits * appearance_->unit());
}

double SessionController::contentWidth() const {
  return static_cast<double>(columnsOf(project()).size()) * columnWidth();
}

double SessionController::contentHeight() const {
  return static_cast<double>(project().scenes.size()) * rowHeight();
}

void SessionController::setViewport(QSizeF size) {
  if (size == viewport_) {
    return;
  }
  viewport_ = size;
  clampScroll();
  Q_EMIT viewChanged();
}

void SessionController::clampScroll() {
  const double width = viewport_.width() - sceneWidth();
  const double height = viewport_.height() - headerHeight() - footerHeight();
  scrollX_ = std::clamp(scrollX_, 0.0, std::max(0.0, contentWidth() - width));
  scrollY_ = std::clamp(scrollY_, 0.0, std::max(0.0, contentHeight() - height));
}

void SessionController::scrollBy(double dx, double dy) {
  scrollX_ += dx;
  scrollY_ += dy;
  clampScroll();
  Q_EMIT viewChanged();
}

void SessionController::wheel(QPointF angleDelta,
                              Qt::KeyboardModifiers modifiers) {
  double dx = -angleDelta.x() / notch * notchPixels;
  double dy = -angleDelta.y() / notch * notchPixels;
  if (modifiers.testFlag(Qt::ShiftModifier)) {
    std::swap(dx, dy);
  }
  scrollBy(dx, dy);
}

double SessionController::columnLeft(int track) const {
  return sceneWidth() + (track * columnWidth()) - scrollX_;
}

double SessionController::rowTop(int scene) const {
  return headerHeight() + (scene * rowHeight()) - scrollY_;
}

std::pair<int, int> SessionController::visibleTracks() const {
  return visibleAmong(project().tracks.size());
}

std::pair<int, int> SessionController::visibleColumns() const {
  return visibleAmong(columnsOf(project()).size());
}

std::pair<int, int> SessionController::visibleAmong(std::size_t among) const {
  const auto count = static_cast<int>(among);
  const int first =
      std::clamp(static_cast<int>(scrollX_ / columnWidth()), 0, count);
  const int last = std::clamp(
      static_cast<int>(std::ceil((scrollX_ + viewport_.width() - sceneWidth()) /
                                 columnWidth())),
      first, count);
  return {first, last};
}

std::pair<int, int> SessionController::visibleScenes() const {
  const auto count = static_cast<int>(project().scenes.size());
  const int first =
      std::clamp(static_cast<int>(scrollY_ / rowHeight()), 0, count);
  const int last =
      std::clamp(static_cast<int>(std::ceil((scrollY_ + viewport_.height() -
                                             headerHeight() - footerHeight()) /
                                            rowHeight())),
                 first, count);
  return {first, last};
}

SessionController::Hit SessionController::hitAt(QPointF point) const {
  Hit hit;
  const auto tracks = static_cast<int>(project().tracks.size());
  const auto scenes = static_cast<int>(project().scenes.size());
  const bool header = point.y() < headerHeight();
  const bool footer = point.y() >= viewport_.height() - footerHeight();
  const int scene = static_cast<int>(
      std::floor((point.y() - headerHeight() + scrollY_) / rowHeight()));
  // Below the header the scene counts from zero.
  const bool onScene = !header && !footer && scene < scenes;
  if (point.x() < sceneWidth()) {
    if (footer) {
      hit.area = Hit::Area::StopAll;
    } else if (onScene) {
      hit.area = Hit::Area::Scene;
      hit.scene = scene;
      hit.launch = point.x() < rowHeight();
    }
    return hit;
  }
  const int track = static_cast<int>(
      std::floor((point.x() - sceneWidth() + scrollX_) / columnWidth()));
  if (header) {
    if (std::cmp_less(track, columnsOf(project()).size())) {
      hit.track = track;
      hit.area = Hit::Area::Header;
      hit.back = suspended(track) && point.y() >= headerHeight() / 2;
    }
    return hit;
  }
  if (track >= tracks) {
    return hit;
  }
  hit.track = track;
  if (footer) {
    hit.area = Hit::Area::Stop;
  } else if (onScene) {
    hit.area = Hit::Area::Slot;
    hit.scene = scene;
    hit.launch = point.x() - columnLeft(track) < rowHeight();
  } else {
    hit.track = -1;
  }
  return hit;
}

// --- What the engine plays ---

bridge::SlotView SessionController::slotState(int track, int scene) const {
  if (track < 0 || static_cast<std::size_t>(track) >= state_.tracks.size()) {
    return {};
  }
  const auto &slots = state_.tracks.at(static_cast<std::size_t>(track)).slots;
  if (scene < 0 || static_cast<std::size_t>(scene) >= slots.size()) {
    return {};
  }
  return slots.at(static_cast<std::size_t>(scene));
}

bool SessionController::suspended(int track) const {
  return track >= 0 && static_cast<std::size_t>(track) < state_.tracks.size() &&
         state_.tracks.at(static_cast<std::size_t>(track)).suspended;
}

std::set<model::TrackId> SessionController::suspendedTracks() const {
  std::set<model::TrackId> tracks;
  for (const bridge::TrackSessionView &track : state_.tracks) {
    if (track.suspended) {
      tracks.insert(track.track);
    }
  }
  return tracks;
}

void SessionController::poll() {
  bridge::SessionView now = playback_->session(project());
  if (now == state_) {
    return;
  }
  state_ = std::move(now);
  Q_EMIT stateChanged();
}

void SessionController::request() {
  transport_->followEngine();
  poll();
}

void SessionController::launchClip(int track, int scene) {
  const model::Slot *slot = slotAt(track, scene);
  if (slot == nullptr || !slot->clip) {
    return;
  }
  playback_->launchClip(project(), slot->clip->id);
  request();
}

void SessionController::launchScene(int scene) {
  if (scene < 0 || static_cast<std::size_t>(scene) >= project().scenes.size()) {
    return;
  }
  playback_->launchScene(
      project(), project().scenes.at(static_cast<std::size_t>(scene)).id);
  request();
  const auto next = static_cast<std::size_t>(scene) + 1;
  if (next < project().scenes.size()) {
    selectScene(project().scenes.at(next).id);
  }
}

void SessionController::stopTrack(int track) {
  if (track < 0 || static_cast<std::size_t>(track) >= project().tracks.size()) {
    return;
  }
  playback_->stopTrack(project(),
                       project().tracks.at(static_cast<std::size_t>(track)).id);
  request();
}

void SessionController::stopAllClips() {
  playback_->stopAllClips(project());
  request();
}

void SessionController::backToArrangement(int track) {
  if (std::cmp_greater_equal(track, project().tracks.size())) {
    return;
  }
  playback_->backToArrangement(
      project(),
      track < 0 ? std::nullopt
                : std::optional{
                      project().tracks.at(static_cast<std::size_t>(track)).id});
  request();
}

void SessionController::launchSelection() {
  if (scene_) {
    const auto &scenes = project().scenes;
    const auto found = std::ranges::find(scenes, *scene_, &model::Scene::id);
    launchScene(static_cast<int>(found - scenes.begin()));
    return;
  }
  if (selection_.empty()) {
    return;
  }
  const Place place = placeOf(project(), selection_.front());
  launchClip(place.track, place.scene);
}

void SessionController::stopSelection() {
  std::vector<int> tracks;
  tracks.reserve(selection_.size());
  for (const model::SlotId slot : selection_) {
    tracks.push_back(placeOf(project(), slot).track);
  }
  std::ranges::sort(tracks);
  const auto [first, last] = std::ranges::unique(tracks);
  tracks.erase(first, last);
  for (const int track : tracks) {
    stopTrack(track);
  }
}

void SessionController::moveSelection(int tracks, int scenes) {
  const auto trackCount = static_cast<int>(project().tracks.size());
  const auto sceneCount = static_cast<int>(project().scenes.size());
  if (trackCount == 0 || sceneCount == 0) {
    return;
  }
  Place from{.track = 0, .scene = 0};
  if (!selection_.empty()) {
    from = placeOf(project(), selection_.front());
  } else {
    // From a scene, or from nothing: its first slot, or the first of all,
    // without moving on.
    if (scene_) {
      from.scene = static_cast<int>(
          std::ranges::find(project().scenes, *scene_, &model::Scene::id) -
          project().scenes.begin());
    }
    tracks = 0;
    scenes = 0;
  }
  const int track = std::clamp(from.track + tracks, 0, trackCount - 1);
  const int scene = std::clamp(from.scene + scenes, 0, sceneCount - 1);
  select({slotAt(track, scene)->id});
  // Into sight.
  scrollToColumn(track);
  const double top = rowTop(scene);
  const double bottom = top + rowHeight();
  if (top < headerHeight()) {
    scrollBy(0.0, top - headerHeight());
  } else if (bottom > viewport_.height() - footerHeight()) {
    scrollBy(0.0, bottom - (viewport_.height() - footerHeight()));
  }
}

void SessionController::scrollToColumn(int column) {
  const double left = columnLeft(column);
  const double right = left + columnWidth();
  if (left < sceneWidth()) {
    scrollBy(left - sceneWidth(), 0.0);
  } else if (right > viewport_.width()) {
    scrollBy(right - viewport_.width(), 0.0);
  }
}

void SessionController::reveal(model::TrackId track) {
  const auto columns = columnsOf(project());
  const auto at = std::ranges::find(columns, track, &model::Track::id);
  if (at != columns.end()) {
    scrollToColumn(static_cast<int>(at - columns.begin()));
  }
}

// --- Selection ---

const model::Slot *SessionController::slotAt(int track, int scene) const {
  if (track < 0 || static_cast<std::size_t>(track) >= project().tracks.size()) {
    return nullptr;
  }
  const auto &slots =
      project().tracks.at(static_cast<std::size_t>(track)).slots;
  if (scene < 0 || static_cast<std::size_t>(scene) >= slots.size()) {
    return nullptr;
  }
  return &slots.at(static_cast<std::size_t>(scene));
}

bool SessionController::isSelected(model::SlotId slot) const {
  return std::ranges::binary_search(selection_, slot);
}

void SessionController::select(std::vector<model::SlotId> slots) {
  std::ranges::sort(slots);
  const auto [first, last] = std::ranges::unique(slots);
  slots.erase(first, last);
  // A selected scene comes with no selected slots, so an unchanged
  // selection of slots leaves the scene as it is too.
  if (slots == selection_) {
    return;
  }
  if (!slots.empty()) {
    scene_.reset();
  }
  selection_ = std::move(slots);
  Q_EMIT selectionChanged();
  checkPress();
}

void SessionController::selectScene(std::optional<model::SceneId> scene) {
  if (scene == scene_) {
    return;
  }
  scene_ = scene;
  if (scene) {
    selection_.clear();
  }
  Q_EMIT selectionChanged();
  checkPress();
}

void SessionController::selectAll() {
  std::vector<model::SlotId> slots;
  for (const model::Track &track : project().tracks) {
    for (const model::Slot &slot : track.slots) {
      if (slot.clip) {
        slots.push_back(slot.id);
      }
    }
  }
  select(std::move(slots));
}

void SessionController::clearSelection() {
  selectScene(std::nullopt);
  select({});
}

std::vector<model::ClipId> SessionController::selectedClips() const {
  std::vector<model::ClipId> clips;
  for (const model::SlotId slot : selection_) {
    const model::SlotLocation found = model::findSlot(project(), slot);
    if (found.slot != nullptr && found.slot->clip) {
      clips.push_back(found.slot->clip->id);
    }
  }
  return clips;
}

void SessionController::follow(const model::ChangeSet &changes) {
  if (losesObjects(changes)) {
    std::vector<model::SlotId> present;
    for (const model::Track &track : project().tracks) {
      for (const model::Slot &slot : track.slots) {
        present.push_back(slot.id);
      }
    }
    std::ranges::sort(present);
    if (drag_ && !document_->inGesture()) {
      // A rubber band would bring them back. In a gesture they may come back
      // themselves.
      std::erase_if(drag_->before, [&present](model::SlotId id) {
        return !std::ranges::binary_search(present, id);
      });
    }
    std::vector<model::SlotId> kept;
    std::ranges::set_intersection(selection_, present,
                                  std::back_inserter(kept));
    if (scene_ && model::findScene(project(), *scene_) == nullptr) {
      selectScene(std::nullopt);
    }
    select(std::move(kept));
    // A slot stays when its clip goes.
    checkPress();
  }
  clampScroll();
  const bool layout =
      std::ranges::any_of(changes.changes(), [](const model::Change &change) {
        return change.object.kind == model::ObjectKind::Project ||
               change.object.kind == model::ObjectKind::Scene ||
               change.object.kind == model::ObjectKind::Track;
      });
  if (layout) {
    Q_EMIT viewChanged();
  }
  poll();
}

// --- Pointer ---

void SessionController::press(QPointF point, Qt::KeyboardModifiers modifiers,
                              int clicks) {
  cancelDrag();
  const Hit hit = hitAt(point);
  switch (hit.area) {
  case Hit::Area::Header:
    if (hit.back) {
      backToArrangement(hit.track);
    } else {
      Q_EMIT trackPressed(
          columnsOf(project()).at(static_cast<std::size_t>(hit.track))->id,
          clicks);
    }
    return;
  case Hit::Area::Stop:
    stopTrack(hit.track);
    return;
  case Hit::Area::StopAll:
    stopAllClips();
    return;
  case Hit::Area::Scene:
    if (hit.launch) {
      launchScene(hit.scene);
    } else {
      selectScene(project().scenes.at(static_cast<std::size_t>(hit.scene)).id);
    }
    return;
  case Hit::Area::None:
    clearSelection();
    return;
  case Hit::Area::Slot:
    break;
  }
  const model::Slot &slot = *slotAt(hit.track, hit.scene);
  if (hit.launch && slot.clip) {
    launchClip(hit.track, hit.scene);
    return;
  }
  if (clicks >= 2) {
    if (slot.clip) {
      select({slot.id});
      Q_EMIT clipOpened(slot.clip->id);
    } else if (project().tracks.at(static_cast<std::size_t>(hit.track)).kind ==
               model::TrackKind::Midi) {
      newMidiClipIn(slot.id, tr("New MIDI Clip"));
    }
    return;
  }
  const bool ctrl = modifiers.testFlag(Qt::ControlModifier);
  const bool shift = modifiers.testFlag(Qt::ShiftModifier);
  Drag drag;
  drag.from = point;
  drag.track = hit.track;
  drag.scene = hit.scene;
  drag.grabbed = slot.id;
  drag.copy = ctrl;
  drag.before = selection_;
  // From an empty slot a drag draws a rubber band.
  drag.band = !slot.clip.has_value();
  drag.fromScroll = {scrollX_, scrollY_};
  if (!isSelected(slot.id)) {
    std::vector<model::SlotId> next =
        ctrl || shift ? selection_ : std::vector<model::SlotId>{};
    next.push_back(slot.id);
    select(std::move(next));
  } else {
    drag.deselectOnClick = ctrl;
    drag.selectAloneOnClick = !ctrl && !shift;
  }
  drag_ = std::move(drag);
  Q_EMIT draggingChanged();
}

void SessionController::move(QPointF point, Qt::KeyboardModifiers modifiers) {
  if (!drag_) {
    return;
  }
  Drag &drag = *drag_;
  drag.to = point;
  if (drag.band) {
    if (drag.started || QLineF(drag.from, point).length() >= dragThreshold) {
      drag.started = true;
      bandTo(drag, modifiers);
    }
    return;
  }
  if (!drag.started) {
    // A press on a clip has selected it: there is something to move.
    if (QLineF(drag.from, point).length() < dragThreshold) {
      return;
    }
    if (!startDrag(drag)) {
      return;
    }
  }
  dragTo(drag, point);
}

bool SessionController::startDrag(Drag &drag) {
  drag.started =
      document_->beginGesture(drag.copy ? tr("Copy Clips") : tr("Move Clips"));
  if (drag.started) {
    return true;
  }
  drag_.reset();
  Q_EMIT draggingChanged();
  return false;
}

QRectF SessionController::bandOf(const Drag &drag) const {
  // The start stays where it was in the grid when the view scrolls.
  const QPointF from =
      drag.from + drag.fromScroll - QPointF(scrollX_, scrollY_);
  return QRectF(from, drag.to).normalized();
}

std::optional<QRectF> SessionController::rubberBand() const {
  if (!drag_ || !drag_->band || !drag_->started) {
    return std::nullopt;
  }
  return bandOf(*drag_);
}

void SessionController::bandTo(const Drag &drag,
                               Qt::KeyboardModifiers modifiers) {
  const QRectF band = bandOf(drag);
  std::vector<model::SlotId> chosen;
  if (modifiers.testFlag(Qt::ControlModifier) ||
      modifiers.testFlag(Qt::ShiftModifier)) {
    chosen = drag.before;
  }
  const auto &tracks = project().tracks;
  for (std::size_t track = 0; track < tracks.size(); ++track) {
    const double left = columnLeft(static_cast<int>(track));
    if (left + columnWidth() <= band.left() || left >= band.right()) {
      continue;
    }
    const auto &slots = tracks.at(track).slots;
    for (std::size_t scene = 0; scene < slots.size(); ++scene) {
      const double top = rowTop(static_cast<int>(scene));
      if (top + rowHeight() > band.top() && top < band.bottom()) {
        chosen.push_back(slots.at(scene).id);
      }
    }
  }
  select(std::move(chosen));
  Q_EMIT draggingChanged();
}

void SessionController::dragTo(Drag &drag, QPointF point) {
  const int track = static_cast<int>(
      std::floor((point.x() - sceneWidth() + scrollX_) / columnWidth()));
  const int scene = static_cast<int>(
      std::floor((point.y() - headerHeight() + scrollY_) / rowHeight()));
  const int tracks = track - drag.track;
  const int scenes = scene - drag.scene;
  const bool copy = drag.copy;
  bool fits = false;
  document_->replaceGesture([&](const model::Project &found) {
    std::vector<model::Command> commands =
        moveCommands(found, tracks, scenes, copy);
    fits = !commands.empty() || (tracks == 0 && scenes == 0);
    if (!fits) {
      commands = moveCommands(found, drag.tracks, drag.scenes, copy);
    }
    return commands;
  });
  if (fits) {
    drag.tracks = tracks;
    drag.scenes = scenes;
  }
  // A slot of the grid the clips cannot go to is shown refused (doc 12,
  // principle 7).
  drag.refused = !fits && slotAt(track, scene) != nullptr
                     ? std::optional{std::pair{track, scene}}
                     : std::nullopt;
  Q_EMIT draggingChanged();
}

std::vector<model::Command>
SessionController::moveCommands(const model::Project &found, int tracks,
                                int scenes, bool copy) const {
  struct Move {
    Place from;
    Place to;
    const model::Clip *clip;
  };
  std::vector<Move> moves;
  for (const model::SlotId slot : selection_) {
    const Place from = placeOf(found, slot);
    const model::Slot &source =
        found.tracks.at(static_cast<std::size_t>(from.track))
            .slots.at(static_cast<std::size_t>(from.scene));
    if (!source.clip) {
      continue;
    }
    const model::Clip *clip = &*source.clip;
    const Place to{.track = from.track + tracks, .scene = from.scene + scenes};
    if (to.track < 0 || to.scene < 0 ||
        static_cast<std::size_t>(to.track) >= found.tracks.size() ||
        static_cast<std::size_t>(to.scene) >= found.scenes.size() ||
        found.tracks.at(static_cast<std::size_t>(to.track)).kind !=
            found.tracks.at(static_cast<std::size_t>(from.track)).kind) {
      return {};
    }
    moves.push_back({.from = from, .to = to, .clip = clip});
  }
  if (tracks == 0 && scenes == 0) {
    return {};
  }
  const auto slotOf = [&found](Place place) -> const model::Slot & {
    return found.tracks.at(static_cast<std::size_t>(place.track))
        .slots.at(static_cast<std::size_t>(place.scene));
  };
  const auto moving = [&](const model::Clip *clip) {
    return !copy && std::ranges::any_of(moves, [clip](const Move &each) {
      return each.clip == clip;
    });
  };
  std::vector<model::Command> commands;
  // What the targets hold goes first, unless it is moving away itself.
  for (const Move &each : moves) {
    const model::Slot &target = slotOf(each.to);
    if (target.clip && !moving(&*target.clip)) {
      commands.emplace_back(model::RemoveClip{target.clip->id});
    }
  }
  if (copy) {
    for (const Move &each : moves) {
      commands.emplace_back(model::AddClip{
          .container = slotOf(each.to).id,
          .clip = copyOf(*each.clip),
      });
    }
    return commands;
  }
  // A target may be where another moving clip is; that one goes first: the
  // one ahead in the direction of the move.
  std::ranges::sort(moves, [tracks, scenes](const Move &a, const Move &b) {
    if (a.from.scene != b.from.scene) {
      return scenes > 0 ? a.from.scene > b.from.scene
                        : a.from.scene < b.from.scene;
    }
    return tracks > 0 ? a.from.track > b.from.track
                      : a.from.track < b.from.track;
  });
  for (const Move &each : moves) {
    commands.emplace_back(model::MoveClip{
        .clip = each.clip->id,
        .container = slotOf(each.to).id,
        .position = {},
    });
  }
  return commands;
}

void SessionController::dragToArrangement(
    std::optional<std::pair<model::TrackId, model::TickPosition>> target) {
  if (!drag_) {
    return;
  }
  Drag &drag = *drag_;
  if (drag.band || drag.outside == target) {
    return;
  }
  // Not a band, so the drag began on a clip.
  if (!drag.started && !startDrag(drag)) {
    return;
  }
  drag.outside = target;
  if (!target) {
    document_->renameGesture(drag.copy ? tr("Copy Clips") : tr("Move Clips"));
    dragTo(drag, drag.from + QPointF(drag.tracks * columnWidth(),
                                     drag.scenes * rowHeight()));
    return;
  }
  document_->renameGesture(tr("Copy Clip to Arrangement"));
  const model::SlotId slot = drag.grabbed;
  const std::pair<model::TrackId, model::TickPosition> place = *target;
  document_->replaceGesture([slot, place](const model::Project &found) {
    const model::Clip &clip = *model::findSlot(found, slot).slot->clip;
    ClipTarget copy{
        .clip = clip.id,
        .track = place.first,
        .extent = clip.extent,
    };
    copy.extent.position = place.second;
    return placeClips(found, std::span{&copy, 1}, Placement::Copy);
  });
  Q_EMIT draggingChanged();
}

std::optional<SessionController::ArrangementHint>
SessionController::arrangementHint() const {
  if (!drag_ || !drag_->outside) {
    return std::nullopt;
  }
  const model::Slot &slot = *model::findSlot(project(), drag_->grabbed).slot;
  // The drag began on a clip.
  const bool midi =
      slot.clip
          .transform([](const model::Clip &clip) {
            return std::holds_alternative<model::MidiContent>(clip.content);
          })
          .value_or(false);
  const model::TrackId track =
      drag_->outside
          .value_or(std::pair{model::TrackId{}, model::TickPosition{}})
          .first;
  return ArrangementHint{
      .track = track,
      .accepted = model::findTrack(project(), track)->kind ==
                  (midi ? model::TrackKind::Midi : model::TrackKind::Audio),
  };
}

std::optional<std::pair<int, int>> SessionController::refusedTarget() const {
  if (!drag_ || !drag_->started || drag_->outside) {
    return std::nullopt;
  }
  return drag_->refused;
}

std::optional<std::pair<int, int>> SessionController::dropTarget() const {
  if (!drag_ || !drag_->started || drag_->outside) {
    return std::nullopt;
  }
  return std::pair{drag_->track + drag_->tracks, drag_->scene + drag_->scenes};
}

void SessionController::release(QPointF /*point*/,
                                Qt::KeyboardModifiers modifiers) {
  if (!drag_) {
    return;
  }
  const Drag drag = std::move(*drag_);
  drag_.reset();
  if (!drag.started) {
    endClick(drag, modifiers);
  } else if (drag.band) {
    // The band's selection stays.
  } else if (drag.outside) {
    document_->endGesture();
  } else {
    // The selection follows the clips to where they went.
    std::vector<model::SlotId> moved;
    const model::Project &now = project();
    for (const model::SlotId slot : selection_) {
      const Place from = placeOf(now, slot);
      const model::Slot *target =
          slotAt(from.track + drag.tracks, from.scene + drag.scenes);
      if (target != nullptr) {
        moved.push_back(target->id);
      }
    }
    document_->endGesture();
    select(std::move(moved));
  }
  Q_EMIT draggingChanged();
}

void SessionController::endClick(const Drag &drag,
                                 Qt::KeyboardModifiers /*modifiers*/) {
  if (drag.deselectOnClick) {
    std::vector<model::SlotId> next = selection_;
    std::erase(next, drag.grabbed);
    select(std::move(next));
  } else if (drag.selectAloneOnClick) {
    select({drag.grabbed});
  }
}

void SessionController::dropDrag() {
  // A press that has not moved and a rubber band have no gesture.
  if (drag_ && drag_->started && !drag_->band) {
    drag_.reset();
    Q_EMIT draggingChanged();
  }
}

void SessionController::checkPress() {
  if (drag_ && !drag_->started && !drag_->band &&
      (!isSelected(drag_->grabbed) ||
       !model::findSlot(project(), drag_->grabbed).slot->clip)) {
    cancelDrag();
  }
}

void SessionController::cancelDrag() {
  if (!drag_) {
    return;
  }
  const Drag drag = std::move(*drag_);
  drag_.reset();
  if (drag.band) {
    select(drag.before);
  } else if (drag.started) {
    document_->cancelGesture();
  }
  Q_EMIT draggingChanged();
}

// --- Commands ---

void SessionController::deleteSelection() {
  std::vector<model::Command> commands;
  for (const model::ClipId clip : selectedClips()) {
    commands.emplace_back(model::RemoveClip{clip});
  }
  if (commands.empty()) {
    return;
  }
  document_->perform(
      commands.size() == 1 ? tr("Delete Clip") : tr("Delete Clips"), commands);
}

void SessionController::duplicateSelection() {
  std::vector<model::Command> commands;
  std::vector<model::SlotId> taken;
  for (const model::SlotId slot : selection_) {
    const Place from = placeOf(project(), slot);
    const model::Slot *source = slotAt(from.track, from.scene);
    if (source == nullptr || !source->clip) {
      continue;
    }
    for (int scene = from.scene + 1;; ++scene) {
      const model::Slot *below = slotAt(from.track, scene);
      if (below == nullptr) {
        break;
      }
      if (!below->clip && std::ranges::find(taken, below->id) == taken.end()) {
        taken.push_back(below->id);
        commands.emplace_back(model::AddClip{
            .container = below->id,
            .clip = copyOf(*source->clip),
        });
        break;
      }
    }
  }
  if (commands.empty()) {
    document_->notify(tr("There is no empty slot below to duplicate into. Add "
                         "a scene first."),
                      false);
    return;
  }
  // Into empty slots, which nothing refuses.
  document_->perform(tr("Duplicate Clips"), commands);
  select(taken);
}

void SessionController::addScene() {
  const auto &scenes = project().scenes;
  std::size_t index = scenes.size();
  if (scene_) {
    index = static_cast<std::size_t>(
                std::ranges::find(scenes, *scene_, &model::Scene::id) -
                scenes.begin()) +
            1;
  }
  const QString name = tr("Scene %1").arg(scenes.size() + 1);
  // Inserting a scene inside the list is never refused.
  document_->perform(
      tr("Add Scene"),
      model::AddScene{.name = name.toStdString(), .index = index});
  selectScene(project().scenes.at(index).id);
}

void SessionController::deleteScene() {
  if (!scene_) {
    return;
  }
  document_->perform(tr("Delete Scene"), model::RemoveScene{*scene_});
}

void SessionController::newMidiClip() {
  const std::vector<model::SlotId> slots = selection_;
  for (const model::SlotId slot : slots) {
    const model::SlotLocation found = model::findSlot(project(), slot);
    if (!found.slot->clip && found.track->kind == model::TrackKind::Midi) {
      newMidiClipIn(slot, tr("New MIDI Clip"));
    }
  }
}

void SessionController::newMidiClipIn(model::SlotId slot, const QString &name) {
  model::Clip clip;
  clip.name = tr("MIDI Clip").toStdString();
  const model::TickDuration bar = project().timeSignature.barLength();
  clip.extent = {.position = {}, .length = bar, .contentStart = {}};
  clip.loop = {.enabled = true, .start = {}, .length = bar};
  clip.content = model::MidiContent{};
  // The slot is an empty one of a MIDI track: nothing refuses the clip.
  document_->perform(
      name, model::AddClip{.container = slot, .clip = std::move(clip)});
  select({slot});
}

} // namespace lina::ui
