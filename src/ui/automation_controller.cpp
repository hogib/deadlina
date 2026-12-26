// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/automation_controller.hpp"

#include "lina/ui/document_controller.hpp"
#include "lina/ui/mixer_values.hpp"
#include "lina/ui/transport_controller.hpp"

#include <QCoreApplication>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace lina::ui {

namespace {

QString say(const char *text) {
  return QCoreApplication::translate("lina::ui::AutomationController", text);
}

QString trackName(const model::Project &project, model::TrackId track) {
  // A send always goes to a return track of its project.
  return QString::fromStdString(model::findTrack(project, track)->name);
}

AutomatableParameter mixerParameter(model::MixerParameter parameter) {
  if (parameter == model::MixerParameter::Pan) {
    return {
        .target = model::MixerTarget{parameter},
        .name = say("Pan"),
        .low = -1.0,
        .high = 1.0,
        .choices = {},
    };
  }
  return {
      .target = model::MixerTarget{parameter},
      .name = say("Volume"),
      .low = model::silenceDb,
      .high = model::maxVolumeDb,
      .choices = {},
  };
}

AutomatableParameter sendParameter(const model::Project &project,
                                   model::TrackId target) {
  return {
      .target = model::SendTarget{target},
      .name = say("Send to %1").arg(trackName(project, target)),
      .low = model::silenceDb,
      .high = model::maxSendDb,
      .choices = {},
  };
}

AutomatableParameter deviceParameter(const model::Device &device,
                                     const engine::DeviceParameter &parameter) {
  // Choices fill the lane from the first to the last, as they do a control:
  // a list with room for more leaves no dead stretch.
  const bool listed = parameter.choices.size() > 1;
  return {
      .target =
          model::DeviceParameterTarget{
              .device = device.id,
              .parameter = parameter.id,
          },
      .name = say("%1: %2").arg(QString::fromStdString(device.plugin.name),
                                QString::fromStdString(parameter.name)),
      .low = listed ? parameter.choices.front() : 0.0,
      .high = listed ? parameter.choices.back() : 1.0,
      .steps = parameter.steps,
      .choices = parameter.choices,
  };
}

bool isDecibels(const model::AutomationTarget &target) {
  const auto *mixer = std::get_if<model::MixerTarget>(&target);
  return std::holds_alternative<model::SendTarget>(target) ||
         (mixer != nullptr &&
          mixer->parameter == model::MixerParameter::Volume);
}

/// Whether a parameter is stepped; nothing when its plugin does not list it.
std::optional<bool> isStepped(const model::AutomationTarget &target,
                              const bridge::Playback &playback) {
  const auto *wanted = std::get_if<model::DeviceParameterTarget>(&target);
  if (wanted == nullptr) {
    return false;
  }
  const auto listed = playback.deviceParameters(wanted->device);
  const auto found = std::ranges::find(listed, wanted->parameter,
                                       &engine::DeviceParameter::id);
  return found == listed.end() ? std::nullopt : std::optional(found->steps > 0);
}

template <class Visit>
void forEachTrack(const model::Project &project, const Visit &visit) {
  std::ranges::for_each(project.tracks, visit);
  std::ranges::for_each(project.returns, visit);
  visit(project.master);
}

} // namespace

std::vector<AutomatableParameter>
automatableParameters(const model::Project &project, const model::Track &track,
                      const bridge::Playback &playback) {
  std::vector<AutomatableParameter> parameters{
      mixerParameter(model::MixerParameter::Volume),
  };
  if (track.kind != model::TrackKind::Master) {
    parameters.push_back(mixerParameter(model::MixerParameter::Pan));
  }
  for (const model::Send &send : track.mixer.sends) {
    parameters.push_back(sendParameter(project, send.target));
  }
  for (const model::Device &device : track.devices) {
    for (const engine::DeviceParameter &parameter :
         playback.deviceParameters(device.id)) {
      if (parameter.automatable) {
        parameters.push_back(deviceParameter(device, parameter));
      }
    }
  }
  return parameters;
}

AutomatableParameter describeParameter(const model::Project &project,
                                       const model::Track &track,
                                       const model::AutomationTarget &target,
                                       const bridge::Playback &playback) {
  if (const auto *mixer = std::get_if<model::MixerTarget>(&target)) {
    return mixerParameter(mixer->parameter);
  }
  if (const auto *send = std::get_if<model::SendTarget>(&target)) {
    return sendParameter(project, send->target);
  }
  const auto &wanted = std::get<model::DeviceParameterTarget>(target);
  // The document removes automation with the device it targets.
  const model::Device &device =
      *std::ranges::find(track.devices, wanted.device, &model::Device::id);
  const auto listed = playback.deviceParameters(wanted.device);
  const auto found =
      std::ranges::find(listed, wanted.parameter, &engine::DeviceParameter::id);
  engine::DeviceParameter unlisted;
  unlisted.id = wanted.parameter;
  unlisted.name = wanted.parameter;
  return deviceParameter(device, found == listed.end() ? unlisted : *found);
}

std::optional<double> storedValue(const model::Track &track,
                                  const model::AutomationTarget &target) {
  if (const auto *mixer = std::get_if<model::MixerTarget>(&target)) {
    return mixer->parameter == model::MixerParameter::Pan
               ? track.mixer.pan
               : track.mixer.volumeDb;
  }
  if (const auto *send = std::get_if<model::SendTarget>(&target)) {
    const auto found = std::ranges::find(track.mixer.sends, send->target,
                                         &model::Send::target);
    return found == track.mixer.sends.end() ? std::nullopt
                                            : std::optional(found->levelDb);
  }
  const auto &wanted = std::get<model::DeviceParameterTarget>(target);
  const auto device =
      std::ranges::find(track.devices, wanted.device, &model::Device::id);
  if (device == track.devices.end()) {
    return std::nullopt;
  }
  const auto value = std::ranges::find(device->parameters, wanted.parameter,
                                       &model::ParameterValue::id);
  return value == device->parameters.end() ? std::nullopt
                                           : std::optional(value->value);
}

double envelopeValue(std::span<const model::AutomationPoint> points,
                     model::TickPosition time, bool stepped) {
  const auto next =
      std::ranges::upper_bound(points, time, {}, &model::AutomationPoint::time);
  if (next == points.begin()) {
    return next->value;
  }
  const model::AutomationPoint &previous = *std::prev(next);
  if (next == points.end() || stepped) {
    return previous.value;
  }
  const double share = static_cast<double>((time - previous.time).ticks) /
                       static_cast<double>((next->time - previous.time).ticks);
  return previous.value + ((next->value - previous.value) * share);
}

std::size_t nearestChoice(std::span<const double> choices, double value) {
  return static_cast<std::size_t>(
      std::ranges::min_element(
          choices, {},
          [value](double choice) { return std::abs(choice - value); }) -
      choices.begin());
}

QString formatValue(const AutomatableParameter &parameter, double value) {
  if (isDecibels(parameter.target)) {
    return formatLevel(value);
  }
  if (std::holds_alternative<model::MixerTarget>(parameter.target)) {
    return formatPan(value);
  }
  if (!parameter.choices.empty()) {
    return say("%1 of %2")
        .arg(nearestChoice(parameter.choices, value) + 1)
        .arg(parameter.choices.size());
  }
  if (parameter.steps > 1) {
    return say("%1 of %2")
        .arg(std::lround(value * (parameter.steps - 1)) + 1)
        .arg(parameter.steps);
  }
  constexpr double hundred = 100.0;
  return say("%1 %").arg(std::lround(value * hundred));
}

AutomationController::AutomationController(DocumentController &document,
                                           TransportController &transport,
                                           bridge::Playback &playback,
                                           QObject *parent)
    : QObject(parent), document_(&document), transport_(&transport),
      playback_(&playback) {
  connect(document_, &DocumentController::projectChanged, this,
          &AutomationController::follow);
  connect(document_, &DocumentController::projectReset, this, [this] {
    // Playback follows every envelope of a project it is given.
    const bool any = !told_.empty();
    entries_.clear();
    overrides_.clear();
    steps_.clear();
    step_ = 0;
    told_.clear();
    heldTracks_.clear();
    held_.clear();
    rebuild();
    if (any) {
      Q_EMIT overridesChanged();
    }
    Q_EMIT changed();
  });
  connect(document_, &DocumentController::parametersTouched, this,
          [this](const std::vector<engine::TouchedParameter> &touched) {
            for (const engine::TouchedParameter &each : touched) {
              const model::Track *track =
                  model::findDevice(document_->project(), each.device).track;
              if (track != nullptr) {
                takeOver(track->id, model::DeviceParameterTarget{
                                        .device = each.device,
                                        .parameter = each.parameter,
                                    });
              }
            }
          });
  rebuild();
}

void AutomationController::follow(const model::ChangeSet &changes,
                                  const ChangeSource &source) {
  const bool touched =
      std::ranges::any_of(changes.changes(), [](const model::Change &change) {
        return change.object.kind == model::ObjectKind::Track ||
               change.object.kind == model::ObjectKind::Device ||
               change.object.kind == model::ObjectKind::Envelope;
      });
  if (!touched) {
    return;
  }
  const Values before = values();
  rebuild();
  if (source.kind == ChangeKind::Undo) {
    undone(before, source.step);
  } else if (source.kind == ChangeKind::Redo) {
    redone(source.step);
  } else if (source.kind == ChangeKind::Rollback) {
    restore(source.step);
  } else {
    overrideChanged(before, source);
  }
  tell();
  hold();
  Q_EMIT changed();
}

AutomationController::Values AutomationController::values() const {
  Values values;
  for (const auto &[id, entry] : entries_) {
    values.emplace(id, entry.stored);
  }
  return values;
}

void AutomationController::overrideChanged(const Values &before,
                                           const ChangeSource &source) {
  if (source.step != step_) {
    step_ = source.step;
    stepStart_ = before;
  }
  if (source.fromStart) {
    restore(source.step);
  }
  const Values &known = source.fromStart ? stepStart_ : before;
  for (const auto &[id, entry] : entries_) {
    // An envelope made by this very change starts out in charge.
    const auto was = known.find(id);
    if (was == known.end() || was->second == entry.stored) {
      continue;
    }
    Override &now = overrides_[id];
    // A value that is only written down moves nothing, unless the user moved
    // it before.
    if (source.kind == ChangeKind::Capture && !now.taken) {
      continue;
    }
    steps_[source.step].try_emplace(id, now);
    now = {.moved = true, .taken = false};
  }
}

void AutomationController::undone(const Values &before, std::uint64_t step) {
  step_ = 0;
  for (const auto &[id, stored] : before) {
    if (!entries_.contains(id)) {
      // Its making was undone: the next with this identity is another.
      overrides_.erase(id);
    }
  }
  if (const auto found = steps_.find(step); found != steps_.end()) {
    for (const auto &[id, was] : found->second) {
      Override &now = overrides_[id];
      now.moved = now.moved && was.moved;
    }
  }
}

void AutomationController::redone(std::uint64_t step) {
  step_ = 0;
  if (const auto found = steps_.find(step); found != steps_.end()) {
    for (const auto &[id, was] : found->second) {
      overrides_[id] = {.moved = true, .taken = false};
    }
  }
}

void AutomationController::restore(std::uint64_t step) {
  if (const auto found = steps_.find(step); found != steps_.end()) {
    for (const auto &[id, was] : found->second) {
      overrides_[id] = was;
    }
    steps_.erase(found);
  }
}

void AutomationController::rebuild() {
  std::map<model::EnvelopeId, Entry> next;
  forEachTrack(document_->project(), [&](const model::Track &track) {
    for (const model::Envelope &envelope : track.automation) {
      if (envelope.points.empty()) {
        // It says nothing to follow.
        continue;
      }
      const auto stored = storedValue(track, envelope.target);
      const auto known = entries_.find(envelope.id);
      Entry entry = known != entries_.end() ? known->second : Entry{};
      // An envelope can move with its device to another track.
      entry.track = track.id;
      entry.target = envelope.target;
      entry.stored = stored;
      if (!entry.stepped) {
        entry.stepped = isStepped(envelope.target, *playback_);
      }
      next.emplace(envelope.id, std::move(entry));
    }
  });
  entries_ = std::move(next);
}

void AutomationController::tell() {
  std::vector<model::EnvelopeId> overridden;
  for (const auto &[id, entry] : entries_) {
    const auto found = overrides_.find(id);
    if (found != overrides_.end() &&
        (found->second.moved || found->second.taken)) {
      overridden.push_back(id);
    }
  }
  if (overridden == told_) {
    return;
  }
  told_ = std::move(overridden);
  playback_->setAutomationSuspended(told_);
  Q_EMIT overridesChanged();
}

void AutomationController::hold() {
  std::map<model::EnvelopeId, double> next;
  for (const auto &[id, entry] : entries_) {
    if (!heldTracks_.contains(entry.track)) {
      continue;
    }
    const auto known = held_.find(id);
    next.emplace(
        id, known != held_.end()
                ? known->second
                : envelopeValue(model::findEnvelope(document_->project(), id)
                                    .envelope->points,
                                transport_->position(),
                                entry.stepped.value_or(false)));
  }
  if (next == held_) {
    return;
  }
  held_ = std::move(next);
  std::vector<engine::HeldEnvelope> envelopes;
  envelopes.reserve(held_.size());
  for (const auto &[id, value] : held_) {
    envelopes.push_back({.envelope = id, .value = value});
  }
  playback_->setAutomationHeld(envelopes);
}

void AutomationController::setHeldTracks(std::set<model::TrackId> tracks) {
  if (tracks != heldTracks_) {
    heldTracks_ = std::move(tracks);
    hold();
    Q_EMIT changed();
  }
}

const model::Envelope *
AutomationController::envelopeOf(model::TrackId track,
                                 const model::AutomationTarget &target) const {
  const model::Track *found = model::findTrack(document_->project(), track);
  if (found == nullptr) {
    return nullptr;
  }
  const auto envelope =
      std::ranges::find(found->automation, target, &model::Envelope::target);
  return envelope == found->automation.end() || envelope->points.empty()
             ? nullptr
             : &*envelope;
}

bool AutomationController::isOverridden(model::EnvelopeId envelope) const {
  return std::ranges::binary_search(told_, envelope);
}

AutomationController::State
AutomationController::state(model::TrackId track,
                            const model::AutomationTarget &target) const {
  const model::Envelope *envelope = envelopeOf(track, target);
  if (envelope == nullptr) {
    return State::None;
  }
  return isOverridden(envelope->id) ? State::Overridden : State::Automated;
}

std::optional<double>
AutomationController::valueNow(model::TrackId track,
                               const model::AutomationTarget &target) const {
  const model::Track *found = model::findTrack(document_->project(), track);
  if (found == nullptr) {
    return std::nullopt;
  }
  const model::Envelope *envelope = envelopeOf(track, target);
  if (envelope == nullptr || isOverridden(envelope->id)) {
    return storedValue(*found, target);
  }
  if (const auto held = held_.find(envelope->id); held != held_.end()) {
    return held->second;
  }
  return envelopeValue(envelope->points, transport_->position(),
                       entries_.at(envelope->id).stepped.value_or(false));
}

void AutomationController::takeOver(model::TrackId track,
                                    const model::AutomationTarget &target) {
  if (const model::Envelope *envelope = envelopeOf(track, target)) {
    overrides_[envelope->id].taken = true;
    tell();
    Q_EMIT changed();
  }
}

void AutomationController::reenable(model::TrackId track,
                                    const model::AutomationTarget &target) {
  const model::Envelope *envelope = envelopeOf(track, target);
  if (envelope == nullptr || !isOverridden(envelope->id)) {
    return;
  }
  overrides_.erase(envelope->id);
  tell();
  Q_EMIT changed();
}

void AutomationController::reenableAll() {
  if (told_.empty()) {
    return;
  }
  for (const model::EnvelopeId id : told_) {
    overrides_.erase(id);
  }
  tell();
  Q_EMIT changed();
}

std::set<model::DeviceId> AutomationController::drivenDevices() const {
  std::set<model::DeviceId> devices;
  for (const auto &[id, entry] : entries_) {
    const auto *target =
        std::get_if<model::DeviceParameterTarget>(&entry.target);
    if (target != nullptr && !isOverridden(id)) {
      devices.insert(target->device);
    }
  }
  return devices;
}

int AutomationController::overriddenCount() const {
  return static_cast<int>(told_.size());
}

} // namespace lina::ui
