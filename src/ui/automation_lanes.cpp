// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/automation_lanes.hpp"

#include "lina/ui/arrangement_controller.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/units.hpp"

#include <QLineF>
#include <QScopedValueRollback>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <utility>

namespace lina::ui {

namespace {

using Points = std::vector<model::AutomationPoint>;

/// In order of time, points at one time in order of value: how selected
/// points are kept.
std::pair<model::TickPosition, double>
orderOf(const model::AutomationPoint &point) {
  return {point.time, point.value};
}

/// The place in `points`, which are in order of time, of a point that is not
/// `taken` yet, or nothing.
std::optional<std::size_t> placeOf(const Points &points,
                                   const model::AutomationPoint &wanted,
                                   const std::vector<bool> &taken = {}) {
  const auto [first, last] = std::ranges::equal_range(
      points, wanted.time, {}, &model::AutomationPoint::time);
  for (auto each = first; each != last; ++each) {
    const auto place = static_cast<std::size_t>(each - points.begin());
    if (*each == wanted && (taken.empty() || !taken.at(place))) {
      return place;
    }
  }
  return std::nullopt;
}

/// The points of an envelope when its points `chosen` go to `next`, one for
/// one, or are left where they are and copied there; one that is not there
/// is passed over. In order of time; of points at one time, first the ones
/// that were there first, so that a step keeps its direction when one side
/// of it is moved up or down.
Points rearranged(const Points &points, const Points &chosen,
                  const Points &next, bool copy) {
  struct Placed {
    model::AutomationPoint point;
    std::size_t rank{0};
  };
  std::vector<Placed> all;
  all.reserve(points.size() + next.size());
  for (const model::AutomationPoint &point : points) {
    all.push_back({.point = point, .rank = all.size()});
  }
  std::vector<bool> taken(points.size(), false);
  for (std::size_t index = 0; index < chosen.size(); ++index) {
    if (copy) {
      all.push_back({.point = next.at(index), .rank = all.size()});
    } else if (const auto place = placeOf(points, chosen.at(index), taken)) {
      taken.at(*place) = true;
      all.at(*place).point = next.at(index);
    }
  }
  std::ranges::sort(all, {}, [](const Placed &placed) {
    return std::pair(placed.point.time, placed.rank);
  });
  Points result;
  result.reserve(all.size());
  for (const Placed &placed : all) {
    result.push_back(placed.point);
  }
  return result;
}

const model::AutomationTarget &targetOf(const AutomationLanes::Lane &lane) {
  return lane.parameter.target;
}

} // namespace

AutomationLanes::AutomationLanes(DocumentController &document,
                                 AutomationController &automation,
                                 ArrangementController &arrangement)
    : document_(&document), automation_(&automation),
      arrangement_(&arrangement) {
  connect(document_, &DocumentController::projectChanged, this,
          &AutomationLanes::follow);
  connect(document_, &DocumentController::projectReset, this, [this] {
    drag_.reset();
    selection_.clear();
    shown_.clear();
    Q_EMIT draggingChanged();
    Q_EMIT selectionChanged();
    Q_EMIT lanesChanged();
  });
  // What ended the step ended the drag: a save, a question, another project.
  // The points stay where they were last.
  connect(document_, &DocumentController::gestureEnded, this, [this] {
    if (drag_ &&
        (drag_->kind == Drag::Kind::Move || drag_->kind == Drag::Kind::Copy)) {
      drag_.reset();
      Q_EMIT draggingChanged();
    }
  });
}

const model::Project &AutomationLanes::project() const {
  return document_->project();
}

const model::Track *AutomationLanes::trackAt(int row) const {
  const auto &tracks = project().tracks;
  return row >= 0 && std::cmp_less(row, tracks.size())
             ? &tracks.at(static_cast<std::size_t>(row))
             : nullptr;
}

// --- Which lanes are shown ---

const std::vector<AutomationLanes::Lane> &
AutomationLanes::lanes(model::TrackId track) const {
  static const std::vector<Lane> none;
  const auto found = shown_.find(track);
  return found == shown_.end() ? none : found->second;
}

std::vector<int> AutomationLanes::laneCounts() const {
  std::vector<int> counts;
  counts.reserve(project().tracks.size());
  for (const model::Track &track : project().tracks) {
    counts.push_back(shown_.empty() ? 0 : laneCount(track.id));
  }
  return counts;
}

AutomationLanes::Lane *AutomationLanes::laneAt(int row, int lane) {
  const model::Track *track = trackAt(row);
  if (track == nullptr) {
    return nullptr;
  }
  const auto found = shown_.find(track->id);
  return found != shown_.end() && lane >= 0 &&
                 std::cmp_less(lane, found->second.size())
             ? &found->second.at(static_cast<std::size_t>(lane))
             : nullptr;
}

void AutomationLanes::toggle(int row) {
  const model::Track *track = trackAt(row);
  if (track == nullptr) {
    return;
  }
  cancelDrag();
  if (shown_.erase(track->id) == 0) {
    std::vector<Lane> lanes;
    lanes.reserve(track->automation.size());
    for (const model::Envelope &envelope : track->automation) {
      lanes.push_back({
          describeParameter(project(), *track, envelope.target,
                            automation_->playback()),
      });
    }
    if (lanes.empty()) {
      lanes.push_back({
          describeParameter(project(), *track,
                            model::MixerTarget{model::MixerParameter::Volume},
                            automation_->playback()),
      });
    }
    shown_.emplace(track->id, std::move(lanes));
  } else {
    clearSelection();
  }
  Q_EMIT lanesChanged();
}

void AutomationLanes::toggleAll() {
  const bool hide = anyShown();
  for (int row = 0; std::cmp_less(row, project().tracks.size()); ++row) {
    if (hide == (laneCount(trackAt(row)->id) > 0)) {
      toggle(row);
    }
  }
}

void AutomationLanes::addLane(int row) {
  const model::Track *track = trackAt(row);
  if (track == nullptr) {
    return;
  }
  const std::vector<Lane> &shown = lanes(track->id);
  for (const AutomatableParameter &parameter :
       automatableParameters(project(), *track, automation_->playback())) {
    if (std::ranges::none_of(shown, [&parameter](const Lane &lane) {
          return lane.parameter.target == parameter.target;
        })) {
      cancelDrag();
      shown_[track->id].push_back({parameter});
      Q_EMIT lanesChanged();
      return;
    }
  }
}

void AutomationLanes::removeLane(int row, int lane) {
  if (laneAt(row, lane) == nullptr) {
    return;
  }
  cancelDrag();
  clearSelection();
  const auto found = shown_.find(trackAt(row)->id);
  found->second.erase(found->second.begin() + lane);
  if (found->second.empty()) {
    shown_.erase(found);
  }
  Q_EMIT lanesChanged();
}

QStringList AutomationLanes::parameterNames(int row) const {
  QStringList names;
  if (const model::Track *track = trackAt(row)) {
    for (const AutomatableParameter &parameter :
         automatableParameters(project(), *track, automation_->playback())) {
      names.append(parameter.name);
    }
  }
  return names;
}

int AutomationLanes::parameterIndex(int row, int lane) const {
  const model::Track *track = trackAt(row);
  if (track == nullptr || lane < 0 || lane >= laneCount(track->id)) {
    return -1;
  }
  const auto parameters =
      automatableParameters(project(), *track, automation_->playback());
  const auto &shown = lanes(track->id).at(static_cast<std::size_t>(lane));
  const auto found = std::ranges::find(parameters, shown.parameter.target,
                                       &AutomatableParameter::target);
  return found == parameters.end()
             ? -1
             : static_cast<int>(found - parameters.begin());
}

void AutomationLanes::chooseParameter(int row, int lane, int index) {
  Lane *shown = laneAt(row, lane);
  if (shown == nullptr || index < 0) {
    return;
  }
  const auto parameters =
      automatableParameters(project(), *trackAt(row), automation_->playback());
  if (std::cmp_greater_equal(index, parameters.size()) ||
      shown->parameter == parameters.at(static_cast<std::size_t>(index))) {
    return;
  }
  cancelDrag();
  clearSelection();
  shown->parameter = parameters.at(static_cast<std::size_t>(index));
  Q_EMIT lanesChanged();
}

void AutomationLanes::showParameter(model::TrackId track,
                                    const model::AutomationTarget &target) {
  const auto &tracks = project().tracks;
  const auto found = std::ranges::find(tracks, track, &model::Track::id);
  if (found == tracks.end() ||
      std::ranges::any_of(lanes(track), [&target](const Lane &lane) {
        return lane.parameter.target == target;
      })) {
    return;
  }
  cancelDrag();
  shown_[track].push_back(
      {describeParameter(project(), *found, target, automation_->playback())});
  Q_EMIT lanesChanged();
}

void AutomationLanes::reenable(int row, int lane) {
  if (const Lane *shown = laneAt(row, lane)) {
    automation_->reenable(trackAt(row)->id, shown->parameter.target);
  }
}

void AutomationLanes::follow(const model::ChangeSet &changes) {
  bool structure = false;
  bool points = false;
  for (const model::Change &change : changes.changes()) {
    const auto kind = change.object.kind;
    // A name shown in a lane may be a return track's or a device's. Moving
    // a control is no reason to look the parameters up again.
    structure = structure ||
                ((kind == model::ObjectKind::Track ||
                  kind == model::ObjectKind::Device) &&
                 (change.kind != model::ChangeKind::Changed ||
                  change.properties.contains(model::Property::Name) ||
                  change.properties.contains(model::Property::DeviceOrder)));
    points = points || kind == model::ObjectKind::Envelope;
  }
  if (structure && anyShown()) {
    refresh();
  }
  if ((structure || points) && !moving_) {
    if (drag_) {
      // Of points it is not, whose open step keeps other edits out. A rubber
      // band goes on, and must not bring points back that went.
      drag_->before = present(drag_->before);
    }
    select(present(selection_));
  }
}

AutomationLanes::Selection
AutomationLanes::present(const Selection &selection) const {
  Selection kept;
  for (const auto &[id, chosen] : selection) {
    // Points without a lane that shows them are let go of too: their
    // device may have gone to another track.
    const model::EnvelopeLocation found = model::findEnvelope(project(), id);
    if (found.envelope == nullptr ||
        !std::ranges::contains(lanes(found.track->id), found.envelope->target,
                               targetOf)) {
      continue;
    }
    Points there;
    std::ranges::copy_if(
        chosen, std::back_inserter(there),
        [&found](const model::AutomationPoint &point) {
          return placeOf(found.envelope->points, point).has_value();
        });
    if (!there.empty()) {
      kept.emplace(id, std::move(there));
    }
  }
  return kept;
}

void AutomationLanes::refresh() {
  // Lanes whose track, device or return track went go too, and names are
  // read again.
  std::map<model::TrackId, std::vector<Lane>> next;
  for (const auto &[id, lanes] : shown_) {
    const auto track =
        std::ranges::find(project().tracks, id, &model::Track::id);
    if (track == project().tracks.end()) {
      continue;
    }
    std::vector<Lane> kept;
    for (const Lane &lane : lanes) {
      const auto &target = lane.parameter.target;
      const auto *device = std::get_if<model::DeviceParameterTarget>(&target);
      const auto *send = std::get_if<model::SendTarget>(&target);
      const bool there =
          device != nullptr
              ? std::ranges::contains(track->devices, device->device,
                                      &model::Device::id)
              : send == nullptr ||
                    std::ranges::contains(track->mixer.sends, send->target,
                                          &model::Send::target);
      if (there) {
        kept.push_back({
            describeParameter(project(), *track, target,
                              automation_->playback()),
        });
      }
    }
    if (!kept.empty()) {
      next.emplace(id, std::move(kept));
    }
  }
  if (next != shown_) {
    shown_ = std::move(next);
    Q_EMIT lanesChanged();
  }
}

// --- For drawing ---

const model::Envelope *AutomationLanes::envelope(model::TrackId track,
                                                 int lane) const {
  const model::Track *holder = model::findTrack(project(), track);
  if (holder == nullptr) {
    // Asked between an edit that took the track away and refresh().
    return nullptr;
  }
  const auto &target =
      lanes(track).at(static_cast<std::size_t>(lane)).parameter.target;
  const auto &automation = holder->automation;
  const auto found =
      std::ranges::find(automation, target, &model::Envelope::target);
  return found == automation.end() || found->points.empty() ? nullptr : &*found;
}

bool AutomationLanes::isSelected(model::EnvelopeId envelope,
                                 const model::AutomationPoint &point) const {
  const auto found = selection_.find(envelope);
  return found != selection_.end() &&
         std::ranges::binary_search(found->second, orderOf(point), {}, orderOf);
}

LaneInput AutomationLanes::input(model::TrackId track, int lane,
                                 double height) const {
  const AutomatableParameter &parameter =
      lanes(track).at(static_cast<std::size_t>(lane)).parameter;
  const model::Envelope *shown = envelope(track, lane);
  return {
      .pixelsPerTick = arrangement_->scale().pixelsPerTick(),
      .scale = LaneScale(parameter, height),
      .stepped = parameter.steps > 0,
      .envelope = shown,
      .overridden = shown != nullptr && automation_->isOverridden(shown->id),
      .stored =
          storedValue(*model::findTrack(project(), track), parameter.target),
      .palette = {},
      .selected =
          [this, shown](const model::AutomationPoint &point) {
            return isSelected(shown->id, point);
          },
  };
}

// --- Points ---

int AutomationLanes::selectedCount() const {
  std::size_t count = 0;
  for (const auto &[id, points] : selection_) {
    count += points.size();
  }
  return static_cast<int>(count);
}

void AutomationLanes::select(Selection selection) {
  for (auto &[id, points] : selection) {
    std::ranges::sort(points, {}, orderOf);
  }
  if (selection == selection_) {
    return;
  }
  selection_ = std::move(selection);
  if (!selection_.empty()) {
    arrangement_->clearClipSelection();
  }
  Q_EMIT selectionChanged();
  // A press that has not moved yet has nothing left to drag when what it
  // took hold of is gone or no longer selected.
  if (drag_ && drag_->kind == Drag::Kind::Pending &&
      drag_->grabbedIn.assigned() &&
      !isSelected(drag_->grabbedIn, drag_->grabbed)) {
    cancelDrag();
  }
}

void AutomationLanes::clearSelection() { select({}); }

model::TrackId AutomationLanes::selectedTrack() const {
  return selection_.empty()
             ? model::TrackId{}
             : model::findEnvelope(project(), selection_.begin()->first)
                   .track->id;
}

void AutomationLanes::selectAll() {
  Selection all;
  for (const auto &[track, lanes] : shown_) {
    for (int lane = 0; std::cmp_less(lane, lanes.size()); ++lane) {
      if (const model::Envelope *shown = envelope(track, lane)) {
        all.emplace(shown->id, shown->points);
      }
    }
  }
  select(std::move(all));
}

void AutomationLanes::deleteSelection() {
  std::vector<model::Command> commands;
  for (const auto &[id, points] : selection_) {
    Points left = model::findEnvelope(project(), id).envelope->points;
    std::erase_if(left, [&points](const model::AutomationPoint &point) {
      return std::ranges::binary_search(points, orderOf(point), {}, orderOf);
    });
    if (left.empty()) {
      commands.emplace_back(model::RemoveEnvelope{id});
    } else {
      commands.emplace_back(
          model::SetEnvelopePoints{.envelope = id, .points = std::move(left)});
    }
  }
  if (!commands.empty()) {
    document_->perform(tr("Delete Automation Points"), commands);
  }
}

std::vector<model::Command> AutomationLanes::shifted(const Selection &points,
                                                     model::TickDuration delta,
                                                     bool copy,
                                                     Selection &moved) const {
  std::vector<model::Command> commands;
  for (const auto &[id, chosen] : points) {
    const Points &found = model::findEnvelope(project(), id).envelope->points;
    Points next = chosen;
    for (model::AutomationPoint &point : next) {
      point.time = point.time + delta;
    }
    commands.emplace_back(model::SetEnvelopePoints{
        .envelope = id,
        .points = rearranged(found, chosen, next, copy),
    });
    moved.emplace(id, std::move(next));
  }
  return commands;
}

void AutomationLanes::duplicateSelection() {
  if (selection_.empty()) {
    return;
  }
  std::int64_t first = std::numeric_limits<std::int64_t>::max();
  std::int64_t last = 0;
  for (const auto &[id, points] : selection_) {
    for (const model::AutomationPoint &point : points) {
      first = std::min(first, point.time.ticks);
      last = std::max(last, point.time.ticks);
    }
  }
  // One step past the last point, so that the first copy is not on it.
  const std::int64_t step = arrangement_->stepLength().ticks;
  const std::int64_t span = (((last - first) / step) + 1) * step;
  Selection moved;
  const auto commands = shifted(selection_, {span}, true, moved);
  if (document_->perform(tr("Duplicate Automation Points"), commands)) {
    select(std::move(moved));
  }
}

void AutomationLanes::nudge(int steps) {
  std::int64_t delta = arrangement_->stepLength().ticks * steps;
  for (const auto &[id, points] : selection_) {
    for (const model::AutomationPoint &point : points) {
      delta = std::max(delta, -point.time.ticks);
    }
  }
  if (selection_.empty() || delta == 0) {
    return;
  }
  Selection moved;
  const auto commands = shifted(selection_, {delta}, false, moved);
  if (document_->perform(tr("Move Automation Points"), commands)) {
    select(std::move(moved));
  }
}

// --- Pointer ---

LaneScale
AutomationLanes::scaleOf(const AutomatableParameter &parameter) const {
  return {parameter, arrangement_->laneHeight()};
}

AutomatableParameter
AutomationLanes::parameterOf(model::EnvelopeId envelope) const {
  const model::EnvelopeLocation found =
      model::findEnvelope(project(), envelope);
  // Only points in a lane that is shown can be selected.
  return std::ranges::find(lanes(found.track->id), found.envelope->target,
                           targetOf)
      ->parameter;
}

std::optional<AutomationLanes::Hit>
AutomationLanes::hitAt(QPointF point, ArrangementRows::Place place) const {
  const model::TrackId track = trackAt(place.row)->id;
  const model::Envelope *shown = envelope(track, place.lane);
  if (shown == nullptr) {
    return std::nullopt;
  }
  const LaneScale scale =
      scaleOf(lanes(track).at(static_cast<std::size_t>(place.lane)).parameter);
  const TimeScale &time = arrangement_->scale();
  const double top = arrangement_->rows().laneTop(place.row, place.lane) -
                     arrangement_->scrollY();
  // Of the points in reach, the nearest; of those as near, the last, which
  // is drawn on top.
  std::optional<Hit> best;
  double nearest = grabPixels;
  const auto from = std::ranges::lower_bound(
      shown->points, time.positionAt(point.x() - grabPixels), {},
      &model::AutomationPoint::time);
  for (auto each = from; each != shown->points.end(); ++each) {
    const QPointF at(time.x(each->time), top + scale.y(each->value));
    if (at.x() > point.x() + grabPixels) {
      break;
    }
    const double distance = QLineF(at, point).length();
    if (distance <= nearest) {
      nearest = distance;
      best = Hit{.envelope = shown, .point = *each};
    }
  }
  return best;
}

Qt::CursorShape AutomationLanes::cursorAt(QPointF point,
                                          ArrangementRows::Place place) const {
  return hitAt(point, place) ? Qt::OpenHandCursor : Qt::ArrowCursor;
}

void AutomationLanes::createPoint(QPointF point, ArrangementRows::Place place,
                                  Qt::KeyboardModifiers modifiers) {
  const model::Track &track = *trackAt(place.row);
  const AutomatableParameter &parameter =
      lanes(track.id).at(static_cast<std::size_t>(place.lane)).parameter;
  const double top = arrangement_->rows().laneTop(place.row, place.lane) -
                     arrangement_->scrollY();
  const model::AutomationPoint made{
      .time = snapped(arrangement_->scale().positionAt(point.x()),
                      arrangement_->gridFor(modifiers)),
      .value = scaleOf(parameter).valueAt(point.y() - top),
  };
  const QString name = tr("Add Automation Point");
  if (const model::Envelope *shown = envelope(track.id, place.lane)) {
    const model::EnvelopeId id = shown->id;
    if (document_->perform(
            name, model::SetEnvelopePoints{
                      .envelope = id,
                      .points = rearranged(shown->points, {made}, {made}, true),
                  })) {
      select({{id, {made}}});
    }
    return;
  }
  std::vector<model::Command> commands;
  // What the parameter goes back to without the automation is the
  // document's from now on: the plugin's own state will hold whatever the
  // automation gave it last.
  if (const auto *device =
          std::get_if<model::DeviceParameterTarget>(&parameter.target);
      device != nullptr && !storedValue(track, parameter.target)) {
    const auto listed =
        automation_->playback().deviceParameters(device->device);
    const auto found = std::ranges::find(listed, device->parameter,
                                         &engine::DeviceParameter::id);
    if (found != listed.end()) {
      commands.emplace_back(model::SetDeviceProperty{
          .device = device->device,
          .property =
              model::ParameterSettingValue{
                  {
                      .id = found->id,
                      .value = found->restValue,
                  },
              },
      });
    }
  }
  commands.emplace_back(model::AddEnvelope{
      .track = track.id,
      .envelope =
          {
              .id = {},
              .target = parameter.target,
              .points = {made},
          },
  });
  if (document_->perform(name, commands)) {
    const model::TrackId on = trackAt(place.row)->id;
    select({{envelope(on, place.lane)->id, {made}}});
  }
}

void AutomationLanes::press(QPointF point, ArrangementRows::Place place,
                            Qt::KeyboardModifiers modifiers, int clicks) {
  cancelDrag();
  const std::optional<Hit> hit = hitAt(point, place);
  if (clicks >= 2) {
    if (hit) {
      select({{hit->envelope->id, {hit->point}}});
    } else {
      createPoint(point, place, modifiers);
    }
    return;
  }
  const bool ctrl = modifiers.testFlag(Qt::ControlModifier);
  const bool shift = modifiers.testFlag(Qt::ShiftModifier);
  Drag drag;
  drag.from = point;
  drag.to = point;
  drag.fromScroll = arrangement_->scrollY();
  drag.adds = ctrl || shift;
  drag.before = selection_;
  if (hit) {
    drag.intent = ctrl ? Drag::Kind::Copy : Drag::Kind::Move;
    drag.grabbedIn = hit->envelope->id;
    drag.grabbed = hit->point;
    drag.now = hit->point;
    drag.parameter = parameterOf(drag.grabbedIn);
    if (isSelected(drag.grabbedIn, drag.grabbed)) {
      drag.deselectOnClick = ctrl;
      drag.selectAloneOnClick = !drag.adds;
    } else {
      Selection next = drag.adds ? selection_ : Selection{};
      next[drag.grabbedIn].push_back(drag.grabbed);
      select(std::move(next));
    }
  }
  drag_ = std::move(drag);
  Q_EMIT draggingChanged();
}

void AutomationLanes::move(QPointF point, Qt::KeyboardModifiers modifiers) {
  if (!drag_) {
    return;
  }
  Drag &drag = *drag_;
  drag.to = point;
  if (drag.kind == Drag::Kind::Pending) {
    if (QLineF(drag.from, point).length() <
        ArrangementController::dragThreshold) {
      return;
    }
    if (!startDrag(drag)) {
      // Another gesture is under way, and its step is not ours to change.
      drag_.reset();
      Q_EMIT draggingChanged();
      return;
    }
  }
  if (drag.kind == Drag::Kind::Band) {
    bandTo(drag);
  } else {
    moveTo(drag, modifiers);
  }
  Q_EMIT draggingChanged();
}

bool AutomationLanes::startDrag(Drag &drag) {
  drag.kind = drag.intent;
  if (drag.kind == Drag::Kind::Band) {
    return true;
  }
  drag.origin = selection_;
  const QScopedValueRollback moving(moving_, true);
  return document_->beginGesture(drag.kind == Drag::Kind::Copy
                                     ? tr("Copy Automation Points")
                                     : tr("Move Automation Points"));
}

void AutomationLanes::moveTo(Drag &drag, Qt::KeyboardModifiers modifiers) {
  const TimeScale &time = arrangement_->scale();
  // Besides the grid, the point's own old place and value draw it, so that
  // a drag along one of the two leaves the other as it was.
  const auto grid = arrangement_->gridFor(modifiers);
  const std::int64_t moved =
      std::llround(time.ticksAt(drag.to.x()) - time.ticksAt(drag.from.x()));
  std::int64_t delta =
      (snapped({drag.grabbed.time.ticks + moved}, grid) - drag.grabbed.time)
          .ticks;
  if (grid && std::abs(moved) <= std::abs(delta - moved)) {
    delta = 0;
  }
  for (const auto &[id, points] : drag.origin) {
    for (const model::AutomationPoint &point : points) {
      delta = std::clamp(delta, -point.time.ticks,
                         model::maxTicks - point.time.ticks);
    }
  }
  double down =
      drag.to.y() + arrangement_->scrollY() - drag.from.y() - drag.fromScroll;
  if (!modifiers.testFlag(Qt::AltModifier) &&
      std::abs(down) < ArrangementController::dragThreshold) {
    down = 0.0;
  }

  // Every point goes as far down the screen as the pointer; the values are
  // worked out from where the drag found them, so that points held at the
  // end of the range come back in their old shape.
  Selection next;
  for (const auto &[id, points] : drag.origin) {
    const LaneScale scale = scaleOf(parameterOf(id));
    for (const model::AutomationPoint &point : points) {
      next[id].push_back({
          .time = {point.time.ticks + delta},
          .value = down == 0.0 ? point.value
                               : scale.valueAt(scale.y(point.value) + down),
      });
    }
  }
  drag.now = {
      .time = {drag.grabbed.time.ticks + delta},
      .value =
          down == 0.0
              ? drag.grabbed.value
              : scaleOf(drag.parameter)
                    .valueAt(scaleOf(drag.parameter).y(drag.grabbed.value) +
                             down),
  };
  const bool copy = drag.kind == Drag::Kind::Copy;
  {
    const QScopedValueRollback moving(moving_, true);
    document_->replaceGesture([&](const model::Project &found) {
      std::vector<model::Command> commands;
      for (const auto &[id, points] : next) {
        const Points &were = model::findEnvelope(found, id).envelope->points;
        commands.emplace_back(model::SetEnvelopePoints{
            .envelope = id,
            .points = rearranged(were, drag.origin.at(id), points, copy),
        });
      }
      return commands;
    });
  }
  select(std::move(next));
}

QRectF AutomationLanes::bandOf(const Drag &drag) const {
  const QPointF from(drag.from.x(),
                     drag.from.y() + drag.fromScroll - arrangement_->scrollY());
  return QRectF(from, drag.to).normalized();
}

void AutomationLanes::bandTo(const Drag &drag) {
  const QRectF band = bandOf(drag);
  const ArrangementRows rows = arrangement_->rows();
  const double scroll = arrangement_->scrollY();
  const TimeScale &time = arrangement_->scale();
  Selection chosen = drag.adds ? drag.before : Selection{};
  const auto [first, last] =
      rows.between(band.top() + scroll, band.bottom() + scroll);
  for (int row = first; row < last; ++row) {
    const model::TrackId track = trackAt(row)->id;
    for (int lane = 0; lane < laneCount(track); ++lane) {
      const model::Envelope *shown = envelope(track, lane);
      if (shown == nullptr) {
        continue;
      }
      const LaneScale scale =
          scaleOf(lanes(track).at(static_cast<std::size_t>(lane)).parameter);
      const double top = rows.laneTop(row, lane) - scroll;
      for (auto point = std::ranges::lower_bound(
               shown->points, time.positionAt(band.left()), {},
               &model::AutomationPoint::time);
           point != shown->points.end() && time.x(point->time) <= band.right();
           ++point) {
        const double y = top + scale.y(point->value);
        if (y >= band.top() && y <= band.bottom()) {
          chosen[shown->id].push_back(*point);
        }
      }
    }
  }
  // Some were selected before.
  for (auto &[id, points] : chosen) {
    std::ranges::sort(points, {}, orderOf);
    const auto repeated = std::ranges::unique(points);
    points.erase(repeated.begin(), repeated.end());
  }
  select(std::move(chosen));
}

std::optional<QRectF> AutomationLanes::rubberBand() const {
  return drag_ && drag_->kind == Drag::Kind::Band
             ? std::optional(bandOf(*drag_))
             : std::nullopt;
}

QString AutomationLanes::dragText() const {
  if (!drag_ ||
      (drag_->kind != Drag::Kind::Move && drag_->kind != Drag::Kind::Copy)) {
    return {};
  }
  return tr("%1  %2").arg(
      formatPosition(drag_->now.time, project().timeSignature),
      formatValue(drag_->parameter, drag_->now.value));
}

bool AutomationLanes::release() {
  if (!drag_) {
    return false;
  }
  const Drag drag = std::move(*drag_);
  drag_.reset();
  bool empty = false;
  if (drag.kind == Drag::Kind::Move || drag.kind == Drag::Kind::Copy) {
    document_->endGesture();
  } else if (drag.kind == Drag::Kind::Pending) {
    if (drag.deselectOnClick) {
      Selection next = selection_;
      Points &points = next[drag.grabbedIn];
      std::erase(points, drag.grabbed);
      if (points.empty()) {
        next.erase(drag.grabbedIn);
      }
      select(std::move(next));
    } else if (drag.selectAloneOnClick) {
      select({{drag.grabbedIn, {drag.grabbed}}});
    } else if (!drag.grabbedIn.assigned()) {
      empty = true;
      if (!drag.adds) {
        clearSelection();
      }
    }
  }
  Q_EMIT draggingChanged();
  return empty;
}

void AutomationLanes::cancelDrag() {
  if (!drag_) {
    return;
  }
  const Drag drag = std::move(*drag_);
  drag_.reset();
  if (drag.kind == Drag::Kind::Move || drag.kind == Drag::Kind::Copy) {
    {
      const QScopedValueRollback moving(moving_, true);
      document_->cancelGesture();
    }
    // Not all there when something else ended the step.
    select(present(drag.origin));
  } else if (drag.kind == Drag::Kind::Band) {
    select(present(drag.before));
  }
  Q_EMIT draggingChanged();
}

} // namespace lina::ui
