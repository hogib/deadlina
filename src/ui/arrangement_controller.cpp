// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/arrangement_controller.hpp"

#include "lina/model/command.hpp"
#include "lina/ui/appearance.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/transport_controller.hpp"
#include "lina/ui/units.hpp"
#include "lina/ui/waveform.hpp"

#include <QLineF>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <set>
#include <utility>

namespace lina::ui {

namespace {

/// Angle units of one notch of a wheel.
constexpr double notch = 120.0;
/// Pixels one notch scrolls.
constexpr double notchPixels = 48.0;
/// While following, the view turns a page when the playhead passes this
/// share of its width, and puts it this far in.
constexpr double followEdge = 0.9;
constexpr double followMargin = 0.1;

/// The copies among clips a copy added: the last `count` to be added, after
/// the pieces of clips it split (placeClips adds those first), and so the
/// ones with the highest identities.
std::vector<model::ClipId> newest(std::vector<model::ClipId> added,
                                  std::size_t count) {
  std::ranges::sort(added);
  added.erase(added.begin(), added.end() - static_cast<std::ptrdiff_t>(
                                               std::min(count, added.size())));
  return added;
}

bool sameKind(const model::Track &a, const model::Track &b) {
  return a.kind == b.kind;
}

} // namespace

ArrangementController::ArrangementController(DocumentController &document,
                                             TransportController &transport,
                                             AutomationController &automation,
                                             const Appearance &appearance,
                                             QObject *parent)
    : QObject(parent), document_(&document), transport_(&transport),
      appearance_(&appearance), lanes_(document, automation, *this),
      trackHeaders_(ArrangementHeaders::Kind::Tracks, document, automation,
                    *this),
      laneHeaders_(ArrangementHeaders::Kind::Lanes, document, automation,
                   *this) {
  connect(document_, &DocumentController::projectChanged, this,
          &ArrangementController::follow);
  connect(document_, &DocumentController::gestureEnded, this,
          &ArrangementController::dropDrag);
  connect(document_, &DocumentController::projectReset, this, [this] {
    cancelDrag();
    clearSelection();
    scale_ = TimeScale{};
    scrollY_ = 0.0;
    Q_EMIT viewChanged();
  });
  connect(&lanes_, &AutomationLanes::lanesChanged, this, [this] {
    clampScroll();
    Q_EMIT viewChanged();
  });
  connect(&lanes_, &AutomationLanes::draggingChanged, this,
          &ArrangementController::draggingChanged);
  connect(transport_, &TransportController::playingChanged, this,
          [this] { followPaused_ = false; });
  connect(transport_, &TransportController::positionChanged, this, [this] {
    if (transport_->playing()) {
      followTo(transport_->position());
    }
  });
  connect(&appearance, &Appearance::scaleChanged, this, [this] {
    clampScroll();
    Q_EMIT viewChanged();
  });
}

const model::Project &ArrangementController::project() const {
  return document_->project();
}

// --- View ---

double ArrangementController::trackHeight() const {
  return std::round(trackUnits_ * appearance_->unit());
}

double ArrangementController::laneHeight() const {
  // Lanes grow with the tracks, and stay usable when those are tiny.
  return std::round(std::max(trackUnits_, defaultTrackUnits) *
                    appearance_->unit());
}

ArrangementRows ArrangementController::rows() const {
  return {trackHeight(), laneHeight(), lanes_.laneCounts()};
}

double ArrangementController::rulerHeight() const {
  return std::round(rulerUnits * appearance_->unit());
}

double ArrangementController::contentHeight() const {
  return rows().contentHeight();
}

void ArrangementController::setViewport(QSizeF size) {
  if (size == viewport_) {
    return;
  }
  viewport_ = size;
  clampScroll();
  Q_EMIT viewChanged();
}

int ArrangementController::rowAt(double y) const {
  return rows().at(y + scrollY_).row;
}

double ArrangementController::rowTop(int row) const {
  return rows().top(row) - scrollY_;
}

std::pair<int, int> ArrangementController::visibleRows() const {
  return rows().between(scrollY_, scrollY_ + viewport_.height());
}

void ArrangementController::clampScroll() {
  scrollY_ = std::clamp(scrollY_, 0.0,
                        std::max(0.0, contentHeight() - viewport_.height()));
}

void ArrangementController::zoomAround(double factor, double x) {
  scale_.zoom(factor, x);
  Q_EMIT viewChanged();
  Q_EMIT snapChanged();
}

void ArrangementController::restoreView(double zoom, model::TickPosition left) {
  scale_ = TimeScale(TimeScale{}.pixelsPerQuarter() * zoom,
                     static_cast<double>(left.ticks));
  Q_EMIT viewChanged();
  Q_EMIT snapChanged();
}

void ArrangementController::zoomIn() {
  zoomAround(zoomStep, viewport_.width() / 2);
}

void ArrangementController::zoomOut() {
  zoomAround(1.0 / zoomStep, viewport_.width() / 2);
}

void ArrangementController::tallerTracks() {
  trackUnits_ = std::min(trackUnits_ + 1.0, maxTrackUnits);
  clampScroll();
  Q_EMIT viewChanged();
}

void ArrangementController::shorterTracks() {
  trackUnits_ = std::max(trackUnits_ - 1.0, minTrackUnits);
  clampScroll();
  Q_EMIT viewChanged();
}

void ArrangementController::scrollBy(double dx, double dy) {
  scale_.scroll(dx);
  scrollY_ += dy;
  clampScroll();
  if (dx != 0.0) {
    // A manual scroll pauses following until playback starts again
    // (doc 06, "Structure and navigation", rule 3).
    followPaused_ = true;
  }
  Q_EMIT viewChanged();
}

void ArrangementController::wheel(QPointF angleDelta, QPointF position,
                                  Qt::KeyboardModifiers modifiers) {
  if (modifiers.testFlag(Qt::ControlModifier)) {
    zoomAround(std::pow(zoomStep, angleDelta.y() / notch), position.x());
    return;
  }
  double dx = -angleDelta.x() / notch * notchPixels;
  double dy = -angleDelta.y() / notch * notchPixels;
  if (modifiers.testFlag(Qt::ShiftModifier)) {
    std::swap(dx, dy);
  }
  scrollBy(dx, dy);
}

void ArrangementController::setFollowPlayhead(bool follow) {
  followPaused_ = false;
  if (follow == follow_) {
    return;
  }
  follow_ = follow;
  Q_EMIT followChanged();
}

void ArrangementController::followTo(model::TickPosition playhead) {
  if (!follow_ || followPaused_) {
    return;
  }
  const double x = scale_.x(playhead);
  const double width = viewport_.width();
  if (x >= 0.0 && x <= width * followEdge) {
    return;
  }
  scale_.setLeft(scale_.ticksAt(x - (width * followMargin)));
  Q_EMIT viewChanged();
}

// --- Snapping ---

std::optional<model::TickDuration> ArrangementController::snapGrid() const {
  return snap_.grid(scale_, project().timeSignature);
}

QString ArrangementController::snapText() const {
  const auto grid = snapGrid();
  if (!grid) {
    return tr("Snap off");
  }
  const QString length = formatGridLength(*grid, project().timeSignature);
  return snap_.mode == Snap::Mode::FollowZoom
             ? tr("Snap %1, following the zoom").arg(length)
             : tr("Snap %1").arg(length);
}

void ArrangementController::snapFollowZoom() {
  snap_.mode = Snap::Mode::FollowZoom;
  Q_EMIT snapChanged();
}

void ArrangementController::snapOff() {
  snap_.mode = Snap::Mode::Off;
  Q_EMIT snapChanged();
}

void ArrangementController::snapFiner() {
  snap_.finer(scale_, project().timeSignature);
  Q_EMIT snapChanged();
}

void ArrangementController::snapCoarser() {
  snap_.coarser(scale_, project().timeSignature);
  Q_EMIT snapChanged();
}

std::optional<model::TickDuration>
ArrangementController::gridFor(Qt::KeyboardModifiers modifiers) const {
  if (modifiers.testFlag(Qt::AltModifier)) {
    return std::nullopt;
  }
  return snapGrid();
}

// --- Selection ---

bool ArrangementController::isSelected(model::ClipId clip) const {
  return std::ranges::binary_search(selection_, clip);
}

void ArrangementController::select(std::vector<model::ClipId> clips) {
  std::ranges::sort(clips);
  const auto [first, last] = std::ranges::unique(clips);
  clips.erase(first, last);
  if (clips == selection_) {
    return;
  }
  selection_ = std::move(clips);
  if (!selection_.empty()) {
    lanes_.clearSelection();
  }
  Q_EMIT selectionChanged();
  checkPress();
}

void ArrangementController::selectAll() {
  if (lanes_.selectedCount() > 0) {
    lanes_.selectAll();
    return;
  }
  std::vector<model::ClipId> all;
  for (const model::Track &track : project().tracks) {
    for (const model::Clip &clip : track.arrangement) {
      all.push_back(clip.id);
    }
  }
  select(std::move(all));
}

void ArrangementController::clearSelection() {
  select({});
  lanes_.clearSelection();
}

void ArrangementController::follow(const model::ChangeSet &changes) {
  if (losesObjects(changes)) {
    // A clip moved into a slot is no longer the arrangement's.
    std::vector<model::ClipId> present;
    for (const model::Track &track : project().tracks) {
      for (const model::Clip &clip : track.arrangement) {
        present.push_back(clip.id);
      }
    }
    std::ranges::sort(present);
    if (drag_ && !document_->inGesture()) {
      // A rubber band would bring them back. In a gesture they may come back
      // themselves.
      std::erase_if(drag_->before, [&present](model::ClipId id) {
        return !std::ranges::binary_search(present, id);
      });
    }
    std::vector<model::ClipId> kept;
    std::ranges::set_intersection(selection_, present,
                                  std::back_inserter(kept));
    select(std::move(kept));
  }
  const model::Change *whole = changes.find(model::projectRef);
  if (whole != nullptr &&
      whole->properties.contains(model::Property::TimeSignature)) {
    Q_EMIT snapChanged();
  }
  // Fewer tracks: the scroll is held inside them.
  const double scrolled = scrollY_;
  clampScroll();
  if (scrollY_ != scrolled) {
    Q_EMIT viewChanged();
  }
}

// --- Pointer ---

ArrangementController::Hit ArrangementController::hitAt(QPointF point) const {
  Hit hit;
  const ArrangementRows::Place place = rows().at(point.y() + scrollY_);
  hit.row = place.row;
  hit.lane = place.lane;
  if (hit.row < 0) {
    return hit;
  }
  const model::Track &track =
      project().tracks.at(static_cast<std::size_t>(hit.row));
  hit.track = track.id;
  if (hit.lane >= 0) {
    return hit;
  }
  const double ticks = scale_.ticksAt(point.x());
  // The first clip that ends after the point; clips are sorted and never
  // overlap.
  const auto found = std::ranges::upper_bound(
      track.arrangement, ticks, {}, [](const model::Clip &clip) {
        return static_cast<double>(clip.end().ticks);
      });
  if (found == track.arrangement.end() ||
      static_cast<double>(found->extent.position.ticks) > ticks) {
    return hit;
  }
  hit.clip = found->id;
  const double left = scale_.x(found->extent.position);
  const double right = scale_.x(found->end());
  const double edge = std::min(edgePixels, (right - left) / 3);
  if (point.x() < left + edge) {
    hit.zone = Hit::Zone::Start;
  } else if (point.x() > right - edge) {
    hit.zone = Hit::Zone::End;
  } else {
    hit.zone = Hit::Zone::Body;
  }
  return hit;
}

Qt::CursorShape ArrangementController::cursorAt(QPointF point) const {
  const Hit hit = hitAt(point);
  if (hit.lane >= 0) {
    return lanes_.cursorAt(point, {.row = hit.row, .lane = hit.lane});
  }
  const Hit::Zone zone = hit.zone;
  if (zone == Hit::Zone::None) {
    return Qt::ArrowCursor;
  }
  return zone == Hit::Zone::Body ? Qt::OpenHandCursor : Qt::SizeHorCursor;
}

std::vector<ClipTarget> ArrangementController::selectedTargets() const {
  std::vector<ClipTarget> targets;
  for (const model::ClipId clip : selection_) {
    const model::ClipLocation found = model::findClip(project(), clip);
    targets.push_back({
        .clip = clip,
        .track = found.track->id,
        .extent = found.clip->extent,
    });
  }
  return targets;
}

void ArrangementController::press(QPointF point,
                                  Qt::KeyboardModifiers modifiers, int clicks) {
  cancelDrag();
  const Hit hit = hitAt(point);
  if (hit.lane >= 0) {
    lanes_.press(point, {.row = hit.row, .lane = hit.lane}, modifiers, clicks);
    return;
  }
  if (clicks >= 2) {
    if (hit.clip.assigned()) {
      select({hit.clip});
      Q_EMIT clipOpened(hit.clip);
    } else if (hit.row >= 0 &&
               project().tracks.at(static_cast<std::size_t>(hit.row)).kind ==
                   model::TrackKind::Midi) {
      const model::TickPosition at = scale_.positionAt(point.x());
      const auto grid = gridFor(modifiers);
      const model::TickPosition start =
          grid ? model::floorToGrid(at, *grid).value_or(at) : at;
      newMidiClip(hit.track, start);
    }
    return;
  }
  Drag drag;
  drag.from = point;
  drag.to = point;
  drag.fromScroll = scrollY_;
  drag.modifiers = modifiers;
  drag.before = selection_;
  drag.grabbed = hit.clip;
  const bool ctrl = modifiers.testFlag(Qt::ControlModifier);
  const bool shift = modifiers.testFlag(Qt::ShiftModifier);
  if (hit.clip.assigned()) {
    const bool selected = isSelected(hit.clip);
    if (!selected) {
      std::vector<model::ClipId> next =
          ctrl || shift ? selection_ : std::vector<model::ClipId>{};
      next.push_back(hit.clip);
      select(std::move(next));
    } else {
      drag.deselectOnClick = ctrl;
      drag.selectAloneOnClick = !ctrl && !shift;
    }
    switch (hit.zone) {
    case Hit::Zone::Start:
      drag.intent = Drag::Kind::TrimStart;
      break;
    case Hit::Zone::End:
      drag.intent = Drag::Kind::TrimEnd;
      break;
    default:
      drag.intent = ctrl ? Drag::Kind::Copy : Drag::Kind::Move;
      break;
    }
  }
  drag_ = std::move(drag);
  Q_EMIT draggingChanged();
}

void ArrangementController::move(QPointF point,
                                 Qt::KeyboardModifiers modifiers) {
  lanes_.move(point, modifiers);
  if (!drag_) {
    return;
  }
  Drag &drag = *drag_;
  drag.to = point;
  drag.lastModifiers = modifiers;
  if (drag.kind == Drag::Kind::Pending) {
    if (QLineF(drag.from, point).length() < dragThreshold) {
      return;
    }
    if (!startDrag(drag, modifiers)) {
      return;
    }
  }
  if (drag.outside) {
    return;
  }
  dragTo(drag, point, modifiers);
}

bool ArrangementController::startDrag(Drag &drag,
                                      Qt::KeyboardModifiers modifiers) {
  bool begun = true;
  drag.kind = drag.intent;
  switch (drag.kind) {
  case Drag::Kind::Move:
  case Drag::Kind::Copy:
    drag.origin = selectedTargets();
    begun = document_->beginGesture(
        drag.kind == Drag::Kind::Copy ? tr("Copy Clips") : tr("Move Clips"));
    break;
  case Drag::Kind::TrimStart:
  case Drag::Kind::TrimEnd: {
    const model::ClipLocation found = model::findClip(project(), drag.grabbed);
    drag.origin = {
        {
            .clip = drag.grabbed,
            .track = found.track->id,
            .extent = found.clip->extent,
        },
    };
    begun = document_->beginGesture(tr("Trim Clip"));
    break;
  }
  default:
    if (!modifiers.testFlag(Qt::ControlModifier) &&
        !modifiers.testFlag(Qt::ShiftModifier)) {
      drag.before.clear();
    }
    break;
  }
  if (!begun) {
    drag_.reset();
    Q_EMIT draggingChanged();
  }
  return begun;
}

void ArrangementController::dragTo(Drag &drag, QPointF point,
                                   Qt::KeyboardModifiers modifiers) {
  switch (drag.kind) {
  case Drag::Kind::Move:
  case Drag::Kind::Copy:
    moveTo(drag, point, modifiers);
    break;
  case Drag::Kind::TrimStart:
  case Drag::Kind::TrimEnd:
    trimTo(drag, point, modifiers);
    break;
  default:
    bandTo(drag);
    break;
  }
}

void ArrangementController::moveTo(Drag &drag, QPointF point,
                                   Qt::KeyboardModifiers modifiers) {
  const auto grabbed =
      std::ranges::find(drag.origin, drag.grabbed, &ClipTarget::clip);
  const model::TickPosition anchor = grabbed->extent.position;
  const double moved =
      scale_.ticksAt(point.x()) - scale_.ticksAt(drag.from.x());
  const model::TickPosition wanted =
      snapped({anchor.ticks + std::llround(moved)}, gridFor(modifiers));
  std::int64_t delta = (wanted - anchor).ticks;
  for (const ClipTarget &target : drag.origin) {
    delta = std::max(delta, -target.extent.position.ticks);
  }

  // Rows move only as far as every clip lands on a track of its own kind.
  const auto &tracks = project().tracks;
  const auto rowOf = [&tracks](model::TrackId id) {
    return static_cast<int>(std::ranges::find(tracks, id, &model::Track::id) -
                            tracks.begin());
  };
  // The grabbed clip goes to the track its middle is over.
  const ArrangementRows layout = this->rows();
  const int grabbedRow = rowOf(grabbed->track);
  const int over =
      layout
          .at(layout.top(grabbedRow) + (trackHeight() / 2) + point.y() +
              scrollY_ - (drag.from.y() + drag.fromScroll))
          .row;
  const int rows = over - grabbedRow;
  const bool fits =
      over >= 0 &&
      std::ranges::all_of(drag.origin, [&](const ClipTarget &target) {
        const int from = rowOf(target.track);
        const int to = from + rows;
        return to >= 0 && std::cmp_less(to, tracks.size()) &&
               sameKind(tracks.at(static_cast<std::size_t>(from)),
                        tracks.at(static_cast<std::size_t>(to)));
      });
  if (fits) {
    drag.rows = rows;
  }

  std::vector<ClipTarget> targets;
  for (const ClipTarget &target : drag.origin) {
    ClipTarget next = target;
    const int row = rowOf(target.track) + drag.rows;
    next.track = tracks.at(static_cast<std::size_t>(row)).id;
    next.extent.position.ticks += delta;
    targets.push_back(next);
  }
  const Placement placement =
      drag.kind == Drag::Kind::Copy ? Placement::Copy : Placement::Move;
  document_->replaceGesture([&targets, placement](const model::Project &now) {
    return placeClips(now, targets, placement);
  });
}

void ArrangementController::trimTo(const Drag &drag, QPointF point,
                                   Qt::KeyboardModifiers modifiers) {
  const ClipTarget origin = drag.origin.front();
  const auto grid = gridFor(modifiers);
  const std::int64_t shortest =
      std::max<std::int64_t>(grid.value_or(model::TickDuration{1}).ticks, 1);
  const double moved =
      scale_.ticksAt(point.x()) - scale_.ticksAt(drag.from.x());
  const model::ClipExtent &was = origin.extent;
  ClipTarget target = origin;
  if (drag.kind == Drag::Kind::TrimEnd) {
    const model::TickPosition end = snapped(
        {(was.position + was.length).ticks + std::llround(moved)}, grid);
    target.extent.length = {std::max(end.ticks - was.position.ticks, shortest)};
    // An audio clip that does not loop has nothing to play past the end of
    // its region (doc 06, "Clips in the arrangement", rule 3).
    const model::Clip &clip = *model::findClip(project(), origin.clip).clip;
    const auto *audio = std::get_if<model::AudioContent>(&clip.content);
    if (audio != nullptr && !clip.loop.enabled) {
      const model::MediaReference &media =
          *model::findMedia(project(), audio->media);
      const auto room = static_cast<std::int64_t>(
          std::floor(contentTicksAt(*audio, media.sampleRate, project().tempo,
                                    static_cast<double>(audio->region.end)) -
                     static_cast<double>(was.contentStart.ticks)));
      target.extent.length = {
          std::max(std::min(target.extent.length.ticks, room), shortest),
      };
    }
  } else {
    const model::TickPosition end = was.position + was.length;
    const model::TickPosition wanted =
        snapped({was.position.ticks + std::llround(moved)}, grid);
    // No earlier than the content allows, no later than leaves the
    // shortest length.
    const std::int64_t start = std::clamp(
        wanted.ticks,
        std::max<std::int64_t>(was.position.ticks - was.contentStart.ticks, 0),
        std::max(end.ticks - shortest, was.position.ticks));
    const std::int64_t cut = start - was.position.ticks;
    if (cut >= 0) {
      // The clip as the drag found it: the gesture has changed its extent
      // since, and nothing else.
      const model::ClipLocation found = model::findClip(project(), origin.clip);
      model::Clip asFound = *found.clip;
      asFound.extent = was;
      target.extent = trimStart(asFound, {cut});
    } else {
      target.extent = {
          .position = {start},
          .length = was.length - model::TickDuration{cut},
          .contentStart = was.contentStart + model::TickDuration{cut},
      };
    }
  }
  document_->replaceGesture([&target](const model::Project &now) {
    return placeClips(now, std::span{&target, 1}, Placement::Move);
  });
}

void ArrangementController::bandTo(const Drag &drag) {
  const QRectF band = bandOf(drag);
  const double top = band.top() + scrollY_;
  const double bottom = band.bottom() + scrollY_;
  const double from = scale_.ticksAt(band.left());
  const double to = scale_.ticksAt(band.right());
  std::vector<model::ClipId> chosen = drag.before;
  const auto &tracks = project().tracks;
  const ArrangementRows layout = rows();
  for (std::size_t row = 0; row < tracks.size(); ++row) {
    const double rowTopY = layout.top(static_cast<int>(row));
    if (rowTopY + trackHeight() <= top || rowTopY >= bottom) {
      continue;
    }
    for (const model::Clip &clip : tracks.at(row).arrangement) {
      if (static_cast<double>(clip.end().ticks) > from &&
          static_cast<double>(clip.extent.position.ticks) < to) {
        chosen.push_back(clip.id);
      }
    }
  }
  select(std::move(chosen));
  Q_EMIT draggingChanged();
}

void ArrangementController::dragToSession(std::optional<model::SlotId> slot) {
  if (!drag_) {
    return;
  }
  Drag &drag = *drag_;
  if (drag.outside == slot ||
      (drag.intent != Drag::Kind::Move && drag.intent != Drag::Kind::Copy)) {
    return;
  }
  if (drag.kind == Drag::Kind::Pending && !startDrag(drag, drag.modifiers)) {
    return;
  }
  drag.outside = slot;
  if (!slot) {
    document_->renameGesture(drag.kind == Drag::Kind::Copy ? tr("Copy Clips")
                                                           : tr("Move Clips"));
    moveTo(drag, drag.to, drag.lastModifiers);
    return;
  }
  document_->renameGesture(tr("Copy Clip to Session"));
  const model::ClipId clip = drag.grabbed;
  document_->replaceGesture([clip, slot](const model::Project &found) {
    std::vector<model::Command> commands;
    const model::SlotLocation target = model::findSlot(found, *slot);
    const model::Clip &source = *model::findClip(found, clip).clip;
    const bool midi =
        std::holds_alternative<model::MidiContent>(source.content);
    if (target.track->kind !=
        (midi ? model::TrackKind::Midi : model::TrackKind::Audio)) {
      return commands;
    }
    if (target.slot->clip) {
      commands.emplace_back(model::RemoveClip{target.slot->clip->id});
    }
    model::Clip copy = copyOf(source);
    copy.extent.position = {};
    commands.emplace_back(
        model::AddClip{.container = *slot, .clip = std::move(copy)});
    return commands;
  });
  Q_EMIT draggingChanged();
}

std::optional<ArrangementController::SessionHint>
ArrangementController::sessionHint() const {
  if (!drag_ || !drag_->outside) {
    return std::nullopt;
  }
  const model::Clip &clip = *model::findClip(project(), drag_->grabbed).clip;
  const bool midi = std::holds_alternative<model::MidiContent>(clip.content);
  const model::SlotLocation slot = model::findSlot(project(), *drag_->outside);
  return SessionHint{
      .slot = *drag_->outside,
      .accepted = slot.track->kind ==
                  (midi ? model::TrackKind::Midi : model::TrackKind::Audio),
  };
}

std::optional<QRectF> ArrangementController::rubberBand() const {
  if (!drag_ || drag_->kind != Drag::Kind::Band) {
    return lanes_.rubberBand();
  }
  return bandOf(*drag_);
}

QRectF ArrangementController::bandOf(const Drag &drag) const {
  // The start stays where it was in the content when the view scrolls.
  const QPointF from(drag.from.x(), drag.from.y() + drag.fromScroll - scrollY_);
  return QRectF(from, drag.to).normalized();
}

void ArrangementController::release(QPointF point,
                                    Qt::KeyboardModifiers modifiers) {
  if (lanes_.release()) {
    // A click on an empty place of a lane, as on one of a track.
    clearSelectionUnless(modifiers);
    setStartMarker(point.x(), modifiers);
  }
  if (!drag_) {
    return;
  }
  const Drag drag = std::move(*drag_);
  drag_.reset();
  switch (drag.kind) {
  case Drag::Kind::Pending:
    endClick(drag, point, modifiers);
    break;
  case Drag::Kind::Copy: {
    if (drag.outside) {
      document_->endGesture();
      break;
    }
    std::vector<model::ClipId> added;
    for (const model::Change &change : document_->gestureChanges().changes()) {
      if (change.object.kind == model::ObjectKind::Clip &&
          change.kind == model::ChangeKind::Added) {
        added.push_back(model::ClipId{change.object.id});
      }
    }
    document_->endGesture();
    select(newest(std::move(added), drag.origin.size()));
    break;
  }
  case Drag::Kind::Band:
    break;
  default:
    document_->endGesture();
    break;
  }
  Q_EMIT draggingChanged();
}

void ArrangementController::endClick(const Drag &drag, QPointF point,
                                     Qt::KeyboardModifiers modifiers) {
  if (drag.grabbed.assigned()) {
    if (drag.deselectOnClick) {
      std::vector<model::ClipId> next = selection_;
      std::erase(next, drag.grabbed);
      select(std::move(next));
    } else if (drag.selectAloneOnClick) {
      select({drag.grabbed});
    }
    return;
  }
  clearSelectionUnless(modifiers);
  setStartMarker(point.x(), modifiers);
}

void ArrangementController::clearSelectionUnless(
    Qt::KeyboardModifiers modifiers) {
  if (!modifiers.testFlag(Qt::ControlModifier) &&
      !modifiers.testFlag(Qt::ShiftModifier)) {
    clearSelection();
  }
}

void ArrangementController::dropDrag() {
  // A press that has not moved and a rubber band have no gesture.
  if (drag_ && drag_->kind != Drag::Kind::Pending &&
      drag_->kind != Drag::Kind::Band) {
    drag_.reset();
    Q_EMIT draggingChanged();
  }
}

void ArrangementController::checkPress() {
  if (drag_ && drag_->kind == Drag::Kind::Pending &&
      drag_->grabbed.assigned() && !isSelected(drag_->grabbed)) {
    cancelDrag();
  }
}

void ArrangementController::cancelDrag() {
  lanes_.cancelDrag();
  if (!drag_) {
    return;
  }
  const Drag drag = std::move(*drag_);
  drag_.reset();
  if (drag.kind == Drag::Kind::Band) {
    select(drag.before);
  } else if (drag.kind != Drag::Kind::Pending) {
    document_->cancelGesture();
    if (drag.kind == Drag::Kind::Copy) {
      select(drag.before);
    }
  }
  Q_EMIT draggingChanged();
}

void ArrangementController::rulerPress(double x,
                                       Qt::KeyboardModifiers modifiers) {
  setStartMarker(x, modifiers);
}

void ArrangementController::setStartMarker(double x,
                                           Qt::KeyboardModifiers modifiers) {
  // View state: no undo step (transport_controller.hpp).
  transport_->setStartMarker(snapped(scale_.positionAt(x), gridFor(modifiers)));
}

// --- Commands ---

void ArrangementController::deleteSelection() {
  lanes_.deleteSelection();
  if (selection_.empty()) {
    return;
  }
  std::vector<model::Command> commands;
  commands.reserve(selection_.size());
  for (const model::ClipId clip : selection_) {
    commands.emplace_back(model::RemoveClip{clip});
  }
  document_->perform(selection_.size() == 1 ? tr("Delete Clip")
                                            : tr("Delete Clips"),
                     commands);
}

void ArrangementController::duplicateSelection() {
  lanes_.duplicateSelection();
  if (selection_.empty()) {
    return;
  }
  std::vector<ClipTarget> targets = selectedTargets();
  std::int64_t first = targets.front().extent.position.ticks;
  std::int64_t end = 0;
  for (const ClipTarget &target : targets) {
    first = std::min(first, target.extent.position.ticks);
    end = std::max(end, (target.extent.position + target.extent.length).ticks);
  }
  const std::int64_t span = end - first;
  for (ClipTarget &target : targets) {
    target.extent.position.ticks += span;
  }
  const auto commands = placeClips(project(), targets, Placement::Copy);
  const std::uint64_t firstNew = project().nextId;
  // Copies into the place just after the selection, which nothing refuses.
  document_->perform(tr("Duplicate Clips"), commands);
  std::vector<model::ClipId> added;
  for (const model::Track &track : project().tracks) {
    for (const model::Clip &clip : track.arrangement) {
      if (clip.id.value >= firstNew) {
        added.push_back(clip.id);
      }
    }
  }
  select(newest(std::move(added), targets.size()));
}

model::TickDuration ArrangementController::stepLength() const {
  return snapGrid().value_or(project().timeSignature.beatLength());
}

void ArrangementController::nudge(int steps) {
  lanes_.nudge(steps);
  if (selection_.empty() || steps == 0) {
    return;
  }
  const std::int64_t step = stepLength().ticks;
  std::vector<ClipTarget> targets = selectedTargets();
  std::int64_t delta = step * steps;
  for (const ClipTarget &target : targets) {
    delta = std::max(delta, -target.extent.position.ticks);
  }
  if (delta == 0) {
    return;
  }
  for (ClipTarget &target : targets) {
    target.extent.position.ticks += delta;
  }
  document_->perform(tr("Move Clips"),
                     placeClips(project(), targets, Placement::Move));
}

bool ArrangementController::newMidiClip(model::TrackId track,
                                        model::TickPosition position) {
  model::Clip clip;
  clip.name = tr("MIDI Clip").toStdString();
  clip.extent = {
      .position = position,
      .length = project().timeSignature.barLength(),
      .contentStart = {},
  };
  clip.loop = {
      .enabled = true,
      .start = {},
      .length = project().timeSignature.barLength(),
  };
  clip.content = model::MidiContent{};
  const std::uint64_t id = project().nextId;
  if (!document_->perform(tr("New MIDI Clip"),
                          placeNewClip(project(), track, std::move(clip)))) {
    return false;
  }
  // The first identity the step handed out is the new clip's, unless the
  // clip it covered was split, which hands out the next one first.
  for (const model::Clip &made :
       model::findTrack(project(), track)->arrangement) {
    if (made.id.value >= id && made.extent.position == position) {
      select({made.id});
    }
  }
  return true;
}

} // namespace lina::ui
