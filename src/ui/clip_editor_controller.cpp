// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/clip_editor_controller.hpp"

#include "lina/ui/appearance.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/placement.hpp"
#include "lina/ui/units.hpp"

#include <QLineF>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace lina::ui {

namespace {

constexpr double notch = 120.0;
constexpr double notchPixels = 48.0;
constexpr int highest = ClipEditorController::pitches - 1;
constexpr int maxVelocity = 127;
/// Where the view starts: C5 near the top.
constexpr int firstTopPitch = 84;
/// A velocity bar is at least this wide, and no wider than the note.
constexpr double barPixels = 6.0;

const std::vector<model::Note> &noNotes() {
  static const std::vector<model::Note> empty;
  return empty;
}

} // namespace

ClipEditorController::ClipEditorController(DocumentController &document,
                                           const Appearance &appearance,
                                           QObject *parent)
    : QObject(parent), document_(&document), appearance_(&appearance),
      scrollY_((highest - firstTopPitch) * keyHeight()) {
  connect(document_, &DocumentController::projectChanged, this,
          &ClipEditorController::follow);
  connect(document_, &DocumentController::gestureEnded, this,
          &ClipEditorController::dropDrag);
  connect(document_, &DocumentController::projectReset, this,
          [this] { open({}); });
  connect(&appearance, &Appearance::scaleChanged, this, [this] {
    clampScroll();
    Q_EMIT viewChanged();
  });
}

// --- The clip ---

void ClipEditorController::open(model::ClipId clip) {
  cancelDrag();
  const bool same = clip == clip_;
  clip_ = clip;
  if (!same) {
    selection_.clear();
    Q_EMIT selectionChanged();
  }
  Q_EMIT clipChanged();
  Q_EMIT notesChanged();
  Q_EMIT snapChanged();
}

const model::Clip *ClipEditorController::clip() const {
  return clip_.assigned() ? model::findClip(document_->project(), clip_).clip
                          : nullptr;
}

bool ClipEditorController::midi() const {
  const model::Clip *shown = clip();
  return shown != nullptr &&
         std::holds_alternative<model::MidiContent>(shown->content);
}

QString ClipEditorController::clipName() const {
  const model::Clip *shown = clip();
  return shown == nullptr ? QString() : QString::fromStdString(shown->name);
}

const std::vector<model::Note> &ClipEditorController::notes() const {
  const model::Clip *shown = clip();
  if (shown == nullptr) {
    return noNotes();
  }
  const auto *content = std::get_if<model::MidiContent>(&shown->content);
  return content == nullptr ? noNotes() : content->notes;
}

void ClipEditorController::follow(const model::ChangeSet &changes) {
  if (!clip_.assigned()) {
    return;
  }
  // A clip that is gone shows nothing, and its notes leave the selection;
  // the editor keeps it, so that it shows again when a drag that covered it
  // moves on or is taken back.
  const model::ObjectRef shown(clip_);
  const bool touched = std::ranges::any_of(
      changes.changes(), [shown](const model::Change &change) {
        return change.object == shown || change.parent == shown ||
               change.object == model::projectRef;
      });
  if (losesObjects(changes)) {
    std::vector<model::NoteId> present;
    for (const model::Note &note : notes()) {
      present.push_back(note.id);
    }
    std::ranges::sort(present);
    if (drag_ && !document_->inGesture()) {
      // A rubber band would bring them back. In a gesture they may come back
      // themselves.
      std::erase_if(drag_->before, [&present](model::NoteId id) {
        return !std::ranges::binary_search(present, id);
      });
    }
    std::vector<model::NoteId> kept;
    std::ranges::set_intersection(selection_, present,
                                  std::back_inserter(kept));
    select(std::move(kept));
  }
  if (touched) {
    Q_EMIT clipChanged();
    Q_EMIT notesChanged();
  }
}

// --- Layout ---

double ClipEditorController::keyboardWidth() const {
  return std::round(keyboardUnits * appearance_->unit());
}

double ClipEditorController::rulerHeight() const {
  return std::round(rulerUnits * appearance_->unit());
}

double ClipEditorController::laneHeight() const {
  return std::round(laneUnits * appearance_->unit());
}

double ClipEditorController::keyHeight() const {
  return std::round(keyUnits * appearance_->unit());
}

double ClipEditorController::notesBottom() const {
  return viewport_.height() - laneHeight();
}

void ClipEditorController::setViewport(QSizeF size) {
  if (size == viewport_) {
    return;
  }
  viewport_ = size;
  clampScroll();
  Q_EMIT viewChanged();
}

void ClipEditorController::clampScroll() {
  const double visible = notesBottom() - rulerHeight();
  scrollY_ = std::clamp(scrollY_, 0.0,
                        std::max(0.0, (pitches * keyHeight()) - visible));
}

double ClipEditorController::xOf(model::TickPosition position) const {
  return keyboardWidth() + scale_.x(position);
}

double ClipEditorController::yOf(int pitch) const {
  return rulerHeight() + ((highest - pitch) * keyHeight()) - scrollY_;
}

int ClipEditorController::pitchAt(double y) const {
  return highest - static_cast<int>(std::floor((y - rulerHeight() + scrollY_) /
                                               keyHeight()));
}

std::pair<int, int> ClipEditorController::visiblePitches() const {
  const int low = std::clamp(pitchAt(notesBottom()), 0, pitches);
  const int high = std::clamp(pitchAt(rulerHeight()) + 1, low, pitches);
  return {low, high};
}

ClipEditorController::Hit ClipEditorController::hitAt(QPointF point) const {
  Hit hit;
  if (point.y() < rulerHeight()) {
    hit.area = Hit::Area::Ruler;
    return hit;
  }
  if (point.x() < keyboardWidth()) {
    if (point.y() < notesBottom()) {
      hit.area = Hit::Area::Keyboard;
      hit.pitch = pitchAt(point.y());
    }
    return hit;
  }
  const double ticks = scale_.ticksAt(point.x() - keyboardWidth());
  const auto &all = notes();
  if (point.y() >= notesBottom()) {
    hit.area = Hit::Area::Lane;
    // The latest note whose bar is under the pointer.
    for (const model::Note &note : all) {
      const double left = xOf(note.start);
      if (point.x() >= left && point.x() < left + barPixels) {
        hit.note = note.id;
      }
    }
    return hit;
  }
  hit.area = Hit::Area::Notes;
  hit.pitch = pitchAt(point.y());
  for (const model::Note &note : all) {
    if (std::cmp_not_equal(note.pitch, hit.pitch) ||
        static_cast<double>(note.start.ticks) > ticks ||
        static_cast<double>((note.start + note.length).ticks) <= ticks) {
      continue;
    }
    hit.note = note.id;
    const double left = xOf(note.start);
    const double right = xOf(note.start + note.length);
    const double edge = std::min(edgePixels, (right - left) / 3);
    if (point.x() < left + edge) {
      hit.zone = Hit::Zone::Start;
    } else if (point.x() > right - edge) {
      hit.zone = Hit::Zone::End;
    } else {
      hit.zone = Hit::Zone::Body;
    }
  }
  return hit;
}

Qt::CursorShape ClipEditorController::cursorAt(QPointF point) const {
  const Hit hit = hitAt(point);
  if (hit.area == Hit::Area::Lane) {
    return hit.note.assigned() ? Qt::SizeVerCursor : Qt::ArrowCursor;
  }
  if (hit.zone == Hit::Zone::None) {
    return Qt::ArrowCursor;
  }
  return hit.zone == Hit::Zone::Body ? Qt::OpenHandCursor : Qt::SizeHorCursor;
}

void ClipEditorController::zoomIn() {
  scale_.zoom(zoomStep, (viewport_.width() - keyboardWidth()) / 2);
  Q_EMIT viewChanged();
  Q_EMIT snapChanged();
}

void ClipEditorController::zoomOut() {
  scale_.zoom(1.0 / zoomStep, (viewport_.width() - keyboardWidth()) / 2);
  Q_EMIT viewChanged();
  Q_EMIT snapChanged();
}

void ClipEditorController::scrollBy(double dx, double dy) {
  scale_.scroll(dx);
  scrollY_ += dy;
  clampScroll();
  Q_EMIT viewChanged();
}

void ClipEditorController::wheel(QPointF angleDelta, QPointF position,
                                 Qt::KeyboardModifiers modifiers) {
  if (modifiers.testFlag(Qt::ControlModifier)) {
    scale_.zoom(std::pow(zoomStep, angleDelta.y() / notch),
                position.x() - keyboardWidth());
    Q_EMIT viewChanged();
    Q_EMIT snapChanged();
    return;
  }
  double dx = -angleDelta.x() / notch * notchPixels;
  double dy = -angleDelta.y() / notch * notchPixels;
  if (modifiers.testFlag(Qt::ShiftModifier)) {
    std::swap(dx, dy);
  }
  scrollBy(dx, dy);
}

// --- Snapping ---

std::optional<model::TickDuration> ClipEditorController::snapGrid() const {
  return snap_.grid(scale_, document_->project().timeSignature);
}

QString ClipEditorController::snapText() const {
  const auto grid = snapGrid();
  if (!grid) {
    return tr("Snap off");
  }
  const QString length =
      formatGridLength(*grid, document_->project().timeSignature);
  return snap_.mode == Snap::Mode::FollowZoom
             ? tr("Snap %1, following the zoom").arg(length)
             : tr("Snap %1").arg(length);
}

void ClipEditorController::snapFollowZoom() {
  snap_.mode = Snap::Mode::FollowZoom;
  Q_EMIT snapChanged();
}

void ClipEditorController::snapOff() {
  snap_.mode = Snap::Mode::Off;
  Q_EMIT snapChanged();
}

void ClipEditorController::snapFiner() {
  snap_.finer(scale_, document_->project().timeSignature);
  Q_EMIT snapChanged();
}

void ClipEditorController::snapCoarser() {
  snap_.coarser(scale_, document_->project().timeSignature);
  Q_EMIT snapChanged();
}

std::optional<model::TickDuration>
ClipEditorController::gridFor(Qt::KeyboardModifiers modifiers) const {
  return modifiers.testFlag(Qt::AltModifier) ? std::nullopt : snapGrid();
}

model::TickDuration ClipEditorController::step() const {
  return snapGrid().value_or(model::TickDuration{model::ticksPerQuarter / 4});
}

// --- Selection ---

bool ClipEditorController::isSelected(model::NoteId note) const {
  return std::ranges::binary_search(selection_, note);
}

void ClipEditorController::select(std::vector<model::NoteId> notes) {
  std::ranges::sort(notes);
  const auto [first, last] = std::ranges::unique(notes);
  notes.erase(first, last);
  if (notes == selection_) {
    return;
  }
  selection_ = std::move(notes);
  Q_EMIT selectionChanged();
  checkPress();
}

void ClipEditorController::selectAll() {
  std::vector<model::NoteId> all;
  for (const model::Note &note : notes()) {
    all.push_back(note.id);
  }
  select(std::move(all));
}

void ClipEditorController::clearSelection() { select({}); }

std::vector<model::Note> ClipEditorController::selectedNotes() const {
  std::vector<model::Note> chosen;
  for (const model::Note &note : notes()) {
    if (isSelected(note.id)) {
      chosen.push_back(note);
    }
  }
  return chosen;
}

// --- Pointer ---

void ClipEditorController::press(QPointF point, Qt::KeyboardModifiers modifiers,
                                 int clicks) {
  cancelDrag();
  if (!midi()) {
    return;
  }
  const Hit hit = hitAt(point);
  if (hit.area != Hit::Area::Notes && hit.area != Hit::Area::Lane) {
    return;
  }
  if (clicks >= 2) {
    if (hit.area == Hit::Area::Notes && !hit.note.assigned()) {
      drawNote(point, modifiers);
    }
    return;
  }
  const bool ctrl = modifiers.testFlag(Qt::ControlModifier);
  const bool shift = modifiers.testFlag(Qt::ShiftModifier);
  Drag drag;
  drag.from = point;
  drag.to = point;
  drag.fromScroll = scrollY_;
  drag.before = selection_;
  drag.grabbed = hit.note;
  if (hit.note.assigned()) {
    if (!isSelected(hit.note)) {
      std::vector<model::NoteId> next =
          ctrl || shift ? selection_ : std::vector<model::NoteId>{};
      next.push_back(hit.note);
      select(std::move(next));
    } else {
      drag.deselectOnClick = ctrl;
      drag.selectAloneOnClick = !ctrl && !shift;
    }
    if (hit.area == Hit::Area::Lane) {
      drag.intent = Drag::Kind::Velocity;
    } else if (hit.zone == Hit::Zone::Start) {
      drag.intent = Drag::Kind::Start;
    } else if (hit.zone == Hit::Zone::End) {
      drag.intent = Drag::Kind::End;
    } else {
      drag.intent = ctrl ? Drag::Kind::Copy : Drag::Kind::Move;
    }
  } else if (hit.area == Hit::Area::Lane) {
    return;
  }
  drag_ = std::move(drag);
  Q_EMIT draggingChanged();
}

void ClipEditorController::move(QPointF point,
                                Qt::KeyboardModifiers modifiers) {
  if (!drag_) {
    return;
  }
  Drag &drag = *drag_;
  drag.to = point;
  if (drag.kind == Drag::Kind::Pending) {
    if (QLineF(drag.from, point).length() < dragThreshold) {
      return;
    }
    if (!startDrag(drag, modifiers)) {
      return;
    }
  }
  dragTo(drag, point, modifiers);
}

bool ClipEditorController::startDrag(Drag &drag,
                                     Qt::KeyboardModifiers modifiers) {
  drag.kind = drag.intent;
  if (drag.kind == Drag::Kind::Band) {
    if (!modifiers.testFlag(Qt::ControlModifier) &&
        !modifiers.testFlag(Qt::ShiftModifier)) {
      drag.before.clear();
    }
    return true;
  }
  drag.origin = selectedNotes();
  QString name;
  switch (drag.kind) {
  case Drag::Kind::Copy:
    name = tr("Copy Notes");
    break;
  case Drag::Kind::Start:
  case Drag::Kind::End:
    name = tr("Change Note Length");
    break;
  case Drag::Kind::Velocity:
    name = tr("Change Velocity");
    break;
  default:
    name = tr("Move Notes");
    break;
  }
  if (document_->beginGesture(name)) {
    return true;
  }
  drag_.reset();
  Q_EMIT draggingChanged();
  return false;
}

void ClipEditorController::bandTo(const Drag &drag) {
  const QRectF band = bandOf(drag);
  const int top = pitchAt(band.top());
  const int bottom = pitchAt(band.bottom());
  const double from = scale_.ticksAt(band.left() - keyboardWidth());
  const double to = scale_.ticksAt(band.right() - keyboardWidth());
  std::vector<model::NoteId> chosen = drag.before;
  for (const model::Note &note : notes()) {
    if (std::cmp_less_equal(note.pitch, top) &&
        std::cmp_greater_equal(note.pitch, bottom) &&
        static_cast<double>((note.start + note.length).ticks) > from &&
        static_cast<double>(note.start.ticks) < to) {
      chosen.push_back(note.id);
    }
  }
  select(std::move(chosen));
  Q_EMIT draggingChanged();
}

void ClipEditorController::moveNotes(const Drag &drag, QPointF point,
                                     double moved,
                                     std::optional<model::TickDuration> grid,
                                     std::vector<model::Note> &notes) const {
  const auto grabbed =
      std::ranges::find(drag.origin, drag.grabbed, &model::Note::id);
  const model::TickPosition anchor = grabbed->start;
  std::int64_t delta =
      (snapped({anchor.ticks + std::llround(moved)}, grid) - anchor).ticks;
  int semitones =
      pitchAt(point.y()) - pitchAt(drag.from.y()) +
      static_cast<int>(std::lround((scrollY_ - drag.fromScroll) / keyHeight()));
  for (const model::Note &note : drag.origin) {
    delta = std::max(delta, -note.start.ticks);
    semitones = std::clamp(semitones, -note.pitch, highest - note.pitch);
  }
  for (model::Note &note : notes) {
    note.start.ticks += delta;
    note.pitch = static_cast<std::uint8_t>(note.pitch + semitones);
  }
}

void ClipEditorController::lengthenNotes(
    const Drag &drag, double moved, std::optional<model::TickDuration> grid,
    std::vector<model::Note> &notes) {
  const auto grabbed =
      std::ranges::find(drag.origin, drag.grabbed, &model::Note::id);
  const std::int64_t shortest =
      std::max<std::int64_t>(grid.value_or(model::TickDuration{1}).ticks, 1);
  if (drag.kind == Drag::Kind::End) {
    const model::TickPosition end = grabbed->start + grabbed->length;
    const std::int64_t delta =
        (snapped({end.ticks + std::llround(moved)}, grid) - end).ticks;
    for (model::Note &note : notes) {
      note.length = {std::max(note.length.ticks + delta, shortest)};
    }
    return;
  }
  const std::int64_t delta =
      (snapped({grabbed->start.ticks + std::llround(moved)}, grid) -
       grabbed->start)
          .ticks;
  for (model::Note &note : notes) {
    const std::int64_t end = (note.start + note.length).ticks;
    const std::int64_t start =
        std::clamp(note.start.ticks + delta, std::int64_t{0},
                   std::max(end - shortest, note.start.ticks));
    note.start = {start};
    note.length = {end - start};
  }
}

void ClipEditorController::dragTo(const Drag &drag, QPointF point,
                                  Qt::KeyboardModifiers modifiers) {
  if (drag.kind == Drag::Kind::Band) {
    bandTo(drag);
    return;
  }
  const double moved = scale_.ticksAt(point.x() - keyboardWidth()) -
                       scale_.ticksAt(drag.from.x() - keyboardWidth());
  const auto grid = gridFor(modifiers);
  std::vector<model::Note> edited = drag.origin;
  std::vector<model::Note> added;
  switch (drag.kind) {
  case Drag::Kind::Move:
    moveNotes(drag, point, moved, grid, edited);
    break;
  case Drag::Kind::Copy:
    moveNotes(drag, point, moved, grid, edited);
    added = std::exchange(edited, {});
    for (model::Note &note : added) {
      note.id = {};
    }
    break;
  case Drag::Kind::End:
  case Drag::Kind::Start:
    lengthenNotes(drag, moved, grid, edited);
    break;
  default: {
    const double room = std::max(laneHeight() - 4.0, 1.0);
    const auto change = static_cast<int>(
        std::lround(-(point.y() - drag.from.y()) / room * maxVelocity));
    for (model::Note &note : edited) {
      note.velocity = static_cast<std::uint8_t>(
          std::clamp(note.velocity + change, 1, maxVelocity));
    }
    break;
  }
  }
  const model::ClipId id = clip_;
  document_->replaceGesture([&](const model::Project &found) {
    return placeNotes(*model::findClip(found, id).clip, edited, added);
  });
}

std::optional<QRectF> ClipEditorController::rubberBand() const {
  if (!drag_ || drag_->kind != Drag::Kind::Band) {
    return std::nullopt;
  }
  return bandOf(*drag_);
}

QRectF ClipEditorController::bandOf(const Drag &drag) const {
  const QPointF from(drag.from.x(), drag.from.y() + drag.fromScroll - scrollY_);
  return QRectF(from, drag.to).normalized();
}

void ClipEditorController::release(QPointF /*point*/,
                                   Qt::KeyboardModifiers modifiers) {
  if (!drag_) {
    return;
  }
  const Drag drag = std::move(*drag_);
  drag_.reset();
  switch (drag.kind) {
  case Drag::Kind::Pending:
    endClick(drag, modifiers);
    break;
  case Drag::Kind::Band:
    break;
  case Drag::Kind::Copy:
    endCopy();
    break;
  default:
    document_->endGesture();
    break;
  }
  Q_EMIT draggingChanged();
}

void ClipEditorController::endClick(const Drag &drag,
                                    Qt::KeyboardModifiers modifiers) {
  if (drag.grabbed.assigned()) {
    if (drag.deselectOnClick) {
      std::vector<model::NoteId> next = selection_;
      std::erase(next, drag.grabbed);
      select(std::move(next));
    } else if (drag.selectAloneOnClick) {
      select({drag.grabbed});
    }
    return;
  }
  if (!modifiers.testFlag(Qt::ControlModifier) &&
      !modifiers.testFlag(Qt::ShiftModifier)) {
    clearSelection();
  }
}

void ClipEditorController::dropDrag() {
  // A press that has not moved and a rubber band have no gesture.
  if (drag_ && drag_->kind != Drag::Kind::Pending &&
      drag_->kind != Drag::Kind::Band) {
    drag_.reset();
    Q_EMIT draggingChanged();
  }
}

void ClipEditorController::checkPress() {
  if (drag_ && drag_->kind == Drag::Kind::Pending &&
      drag_->grabbed.assigned() && !isSelected(drag_->grabbed)) {
    cancelDrag();
  }
}

void ClipEditorController::cancelDrag() {
  if (!drag_) {
    return;
  }
  const Drag drag = std::move(*drag_);
  drag_.reset();
  if (drag.kind == Drag::Kind::Band) {
    select(drag.before);
  } else if (drag.kind != Drag::Kind::Pending) {
    document_->cancelGesture();
  }
  Q_EMIT draggingChanged();
}

void ClipEditorController::drawNote(QPointF point,
                                    Qt::KeyboardModifiers modifiers) {
  const auto grid = gridFor(modifiers);
  const model::TickPosition at = scale_.positionAt(point.x() - keyboardWidth());
  const model::TickPosition start =
      grid ? model::floorToGrid(at, *grid).value_or(at) : at;
  model::Note note;
  note.pitch = static_cast<std::uint8_t>(pitchAt(point.y()));
  note.start = start;
  note.length = step();
  note.velocity = defaultVelocity;
  apply(tr("Draw Note"), {}, {note});
}

bool ClipEditorController::apply(const QString &name,
                                 const std::vector<model::Note> &edited,
                                 const std::vector<model::Note> &added) {
  const std::vector<model::Command> commands =
      placeNotes(*clip(), edited, added);
  // Identities are handed out in order: what the step adds has the next.
  const std::uint64_t firstNew = document_->project().nextId;
  if (!document_->perform(name, commands)) {
    return false;
  }
  // What the step edited and added, as far as it is still there: a
  // quantise can move two notes of one pitch onto one start, and one goes.
  std::vector<model::NoteId> edits;
  edits.reserve(edited.size());
  for (const model::Note &note : edited) {
    edits.push_back(note.id);
  }
  std::ranges::sort(edits);
  std::vector<model::NoteId> chosen;
  for (const model::Note &note : notes()) {
    if (note.id.value >= firstNew ||
        std::ranges::binary_search(edits, note.id)) {
      chosen.push_back(note.id);
    }
  }
  select(std::move(chosen));
  return true;
}

void ClipEditorController::endCopy() {
  const model::ChangeSet changes = document_->gestureChanges();
  document_->endGesture();
  // A copy of notes adds notes and changes nothing else but notes.
  std::vector<model::NoteId> also;
  for (const model::Change &change : changes.changes()) {
    if (change.kind == model::ChangeKind::Added) {
      also.push_back(model::NoteId{change.object.id});
    }
  }
  select(std::move(also));
}

// --- Commands ---

void ClipEditorController::deleteSelection() {
  // Only a MIDI clip's notes are ever selected.
  if (selection_.empty()) {
    return;
  }
  document_->perform(tr("Delete Notes"),
                     model::RemoveNotes{.clip = clip_, .notes = selection_});
}

void ClipEditorController::duplicateSelection() {
  std::vector<model::Note> chosen = selectedNotes();
  if (chosen.empty()) {
    return;
  }
  std::int64_t first = chosen.front().start.ticks;
  std::int64_t end = 0;
  for (const model::Note &note : chosen) {
    first = std::min(first, note.start.ticks);
    end = std::max(end, (note.start + note.length).ticks);
  }
  for (model::Note &note : chosen) {
    note.id = {};
    note.start.ticks += end - first;
  }
  apply(tr("Duplicate Notes"), {}, chosen);
}

void ClipEditorController::nudge(int steps) {
  std::vector<model::Note> chosen = selectedNotes();
  if (chosen.empty() || steps == 0) {
    return;
  }
  std::int64_t delta = step().ticks * steps;
  for (const model::Note &note : chosen) {
    delta = std::max(delta, -note.start.ticks);
  }
  for (model::Note &note : chosen) {
    note.start.ticks += delta;
  }
  apply(tr("Move Notes"), chosen, {});
}

void ClipEditorController::transpose(int semitones) {
  std::vector<model::Note> chosen = selectedNotes();
  if (chosen.empty() || semitones == 0) {
    return;
  }
  for (const model::Note &note : chosen) {
    semitones = std::clamp(semitones, -note.pitch, highest - note.pitch);
  }
  for (model::Note &note : chosen) {
    note.pitch = static_cast<std::uint8_t>(note.pitch + semitones);
  }
  apply(tr("Transpose Notes"), chosen, {});
}

void ClipEditorController::quantise() {
  std::vector<model::Note> chosen =
      selection_.empty() ? notes() : selectedNotes();
  if (chosen.empty()) {
    return;
  }
  for (model::Note &note : chosen) {
    note.start = snapped(note.start, step());
  }
  apply(tr("Quantise Notes"), chosen, {});
}

} // namespace lina::ui
