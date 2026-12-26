// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/control_editor.hpp"

#include "lina/ui/device_parameters.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/mixer_values.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace lina::ui {

namespace {

using Kind = ControlTarget::Kind;

constexpr double centre = 0.5;
/// Below this level a step down is silence, and a step up from silence starts
/// here.
constexpr double quietestStep = -60.0;

double topOf(Kind kind) {
  return kind == Kind::Send ? model::maxSendDb : model::maxVolumeDb;
}

/// The choices fill the control from the first to the last, wherever in 0 to
/// 1 they lie: a list with room for more leaves no dead stretch.
double choiceAt(const std::vector<double> &choices, double position) {
  const double wanted = std::lerp(choices.front(), choices.back(), position);
  return choices.at(nearestChoice(choices, wanted));
}

/// Where a value of a device parameter stands on its control.
double positionOf(const engine::DeviceParameter &parameter, double value) {
  double lowest = 0.0;
  double highest = 1.0;
  if (parameter.choices.size() > 1) {
    lowest = parameter.choices.front();
    highest = parameter.choices.back();
  }
  return std::clamp((value - lowest) / (highest - lowest), 0.0, 1.0);
}

/// The value at a position of the control, in the value's own unit.
double valueAt(Kind kind, double position, const ControlReading &now) {
  position = std::clamp(position, 0.0, 1.0);
  switch (kind) {
  case Kind::Pan:
    return (position / centre) - 1.0;
  case Kind::DeviceParameter:
    if (!now.choices.empty()) {
      return choiceAt(now.choices, position);
    }
    return now.steps > 1
               ? std::round(position * (now.steps - 1)) / (now.steps - 1)
               : position;
  default:
    return levelAt(position, topOf(kind));
  }
}

/// A value a drag comes to is kept to what the control shows, with a digit
/// more when dragged finely, so that documents hold no long fractions.
double rounded(Kind kind, double value, bool fine) {
  double grid = 0.0;
  if (kind == Kind::Pan) {
    grid = fine ? 1'000.0 : 100.0;
  } else if (kind != Kind::DeviceParameter && value > model::silenceDb) {
    grid = fine ? 100.0 : 10.0;
  }
  return grid > 0.0 ? std::round(value * grid) / grid : value;
}

model::Command commandFor(const ControlTarget &target, double value) {
  switch (target.kind) {
  case Kind::Pan:
    return model::SetTrackProperty{
        .track = target.track,
        .property = model::PanValue{value},
    };
  case Kind::Send:
    return model::SetTrackProperty{
        .track = target.track,
        .property =
            model::SendValue{{.target = target.target, .levelDb = value}},
    };
  case Kind::DeviceParameter:
    return model::SetDeviceProperty{
        .device = target.device,
        .property =
            model::ParameterSettingValue{
                {
                    .id = target.parameter,
                    .value = value,
                },
            },
    };
  default:
    return model::SetTrackProperty{
        .track = target.track,
        .property = model::VolumeValue{value},
    };
  }
}

} // namespace

ControlEditor::ControlEditor(DocumentController &document,
                             DeviceParameters &parameters,
                             AutomationController &automation, QObject *parent)
    : QObject(parent), document_(&document), parameters_(&parameters),
      automation_(&automation) {
  // What ended the gesture ended the drag: a save, a question, another
  // project. The pointer's further moves do nothing.
  connect(document_, &DocumentController::gestureEnded, this, [this] {
    if (drag_) {
      drag_.reset();
      Q_EMIT draggingChanged();
    }
  });
}

std::optional<ControlReading>
ControlEditor::read(const ControlTarget &target) const {
  if (target.kind == Kind::None) {
    return std::nullopt;
  }
  const Automatable automated = automatable(target);
  const auto state = automation_->state(automated.track, automated.target);
  const std::optional<double> played =
      state == AutomationController::State::Automated
          ? automation_->valueNow(automated.track, automated.target)
          : std::nullopt;
  auto reading = target.kind == Kind::DeviceParameter
                     ? readParameter(target, played)
                     : readStrip(target, played);
  if (reading) {
    reading->automation = state;
  }
  return reading;
}

ControlEditor::Automatable
ControlEditor::automatable(const ControlTarget &target) const {
  switch (target.kind) {
  case Kind::Pan:
    return {
        .track = target.track,
        .target = model::MixerTarget{model::MixerParameter::Pan},
    };
  case Kind::Send:
    return {
        .track = target.track,
        .target = model::SendTarget{target.target},
    };
  case Kind::DeviceParameter: {
    const model::Track *track =
        model::findDevice(document_->project(), target.device).track;
    return {
        .track = track == nullptr ? model::TrackId{} : track->id,
        .target =
            model::DeviceParameterTarget{
                .device = target.device,
                .parameter = target.parameter,
            },
    };
  }
  default:
    return {
        .track = target.track,
        .target = model::MixerTarget{model::MixerParameter::Volume},
    };
  }
}

std::optional<ControlReading>
ControlEditor::readStrip(const ControlTarget &target,
                         std::optional<double> played) const {
  const model::Track *track =
      model::findTrack(document_->project(), target.track);
  if (track == nullptr) {
    return std::nullopt;
  }
  const model::MixerStrip &strip = track->mixer;
  if (target.kind == Kind::Volume) {
    const double volume = played.value_or(strip.volumeDb);
    return ControlReading{
        .value = volume,
        .stored = strip.volumeDb,
        .automation = {},
        .position = levelPosition(volume, model::maxVolumeDb),
        .origin = 0.0,
        .defaultValue = 0.0,
        .steps = 0,
        .choices = {},
        .name = tr("Volume"),
        .text = formatLevel(volume),
    };
  }
  if (target.kind == Kind::Pan) {
    // The master has none (doc 09, "Return tracks and the master", 4).
    if (track->kind == model::TrackKind::Master) {
      return std::nullopt;
    }
    const double pan = played.value_or(strip.pan);
    return ControlReading{
        .value = pan,
        .stored = strip.pan,
        .automation = {},
        .position = (pan + 1.0) * centre,
        .origin = centre,
        .defaultValue = 0.0,
        .steps = 0,
        .choices = {},
        .name = tr("Pan"),
        .text = formatPan(pan),
    };
  }
  const auto send =
      std::ranges::find(strip.sends, target.target, &model::Send::target);
  if (send == strip.sends.end()) {
    return std::nullopt;
  }
  const model::Track &effects =
      *model::findTrack(document_->project(), target.target);
  const double level = played.value_or(send->levelDb);
  return ControlReading{
      .value = level,
      .stored = send->levelDb,
      .automation = {},
      .position = levelPosition(level, model::maxSendDb),
      .origin = 0.0,
      .defaultValue = model::silenceDb,
      .steps = 0,
      .choices = {},
      .name = tr("Send to %1").arg(QString::fromStdString(effects.name)),
      .text = formatLevel(level),
  };
}

std::optional<ControlReading>
ControlEditor::readParameter(const ControlTarget &target,
                             std::optional<double> played) const {
  const engine::DeviceParameter *parameter =
      parameters_->find(target.device, target.parameter);
  if (parameter == nullptr) {
    return std::nullopt;
  }
  const double value = played.value_or(parameter->value);
  return ControlReading{
      .value = value,
      .stored = parameter->restValue,
      .automation = {},
      .position = positionOf(*parameter, value),
      .origin = 0.0,
      .defaultValue = parameter->defaultValue,
      .steps = parameter->steps,
      .choices = parameter->choices,
      .name = QString::fromStdString(parameter->name),
      .text = QString::fromStdString(parameter->text),
  };
}

bool ControlEditor::reached(const ControlTarget &target,
                            const ControlReading &now, double value) {
  if (now.automation != AutomationController::State::Automated) {
    return value == now.value;
  }
  if (value != now.stored) {
    return false;
  }
  const Automatable automated = automatable(target);
  automation_->takeOver(automated.track, automated.target);
  return true;
}

void ControlEditor::set(const ControlTarget &target, const ControlReading &now,
                        double value) {
  if (!reached(target, now, value)) {
    document_->perform(tr("Change %1").arg(now.name),
                       commandFor(target, value));
  }
}

void ControlEditor::reenable(const ControlTarget &target) {
  const Automatable automated = automatable(target);
  automation_->reenable(automated.track, automated.target);
}

void ControlEditor::beginDrag(const ControlTarget &target) {
  endDrag();
  const auto now = read(target);
  if (!now || !document_->beginGesture(tr("Change %1").arg(now->name))) {
    return;
  }
  drag_ = Drag{
      .target = target,
      .position = now->position,
      .pixels = 0.0,
      .tookOver = false,
  };
  Q_EMIT draggingChanged();
}

void ControlEditor::drag(double pixels, double length, bool fine) {
  if (!drag_ || !(length > 0.0)) {
    return;
  }
  Drag &drag = *drag_;
  const auto now = read(drag.target);
  if (!now) {
    return;
  }
  const double share = (pixels - drag.pixels) / length * (fine ? fineShare : 1);
  if (share == 0.0) {
    // Held where it is: what automation plays goes on.
    return;
  }
  drag.pixels = pixels;
  drag.position = std::clamp(drag.position + share, 0.0, 1.0);
  const Kind kind = drag.target.kind;
  double value = rounded(kind, valueAt(kind, drag.position, *now), fine);
  if (kind == Kind::Pan && !fine && std::abs(value) < panDetent) {
    value = 0.0;
  }
  if (reached(drag.target, *now, value)) {
    drag.tookOver = drag.tookOver ||
                    now->automation == AutomationController::State::Automated;
  } else {
    document_->applyInGesture(commandFor(drag.target, value));
  }
}

void ControlEditor::endDrag() {
  if (drag_) {
    document_->endGesture();
  }
}

void ControlEditor::cancelDrag() {
  if (!drag_) {
    return;
  }
  const Drag drag = *drag_;
  document_->cancelGesture();
  if (drag.tookOver) {
    reenable(drag.target);
  }
}

void ControlEditor::step(const ControlTarget &target, int steps, bool fine) {
  const auto now = read(target);
  if (!now) {
    return;
  }
  const double size = fine ? fineShare : 1.0;
  double value = now->value;
  switch (target.kind) {
  case Kind::Pan:
    value = std::clamp(value + (steps * size * 0.05), -1.0, 1.0);
    // Written as shown, so that five steps back from 25 percent is the
    // centre itself.
    value = rounded(Kind::Pan, value, true);
    break;
  case Kind::DeviceParameter:
    if (!now->choices.empty()) {
      const auto last = static_cast<int>(now->choices.size()) - 1;
      const auto from = static_cast<int>(nearestChoice(now->choices, value));
      value = now->choices.at(
          static_cast<std::size_t>(std::clamp(from + steps, 0, last)));
      break;
    }
    value += now->steps > 1 ? static_cast<double>(steps) / (now->steps - 1)
                            : steps * size * 0.01;
    value = std::clamp(value, 0.0, 1.0);
    break;
  default:
    value = std::max(value, quietestStep) + (steps * size);
    if (value < quietestStep) {
      value = model::silenceDb;
    }
    value = rounded(target.kind, std::min(value, topOf(target.kind)), true);
    break;
  }
  set(target, *now, value);
}

void ControlEditor::reset(const ControlTarget &target) {
  if (const auto now = read(target)) {
    set(target, *now, now->defaultValue);
  }
}

bool ControlEditor::setText(const ControlTarget &target, const QString &text) {
  const auto now = read(target);
  if (!now) {
    return false;
  }
  std::optional<double> value;
  QString takes;
  switch (target.kind) {
  case Kind::Pan:
    value = parsePan(text);
    takes = tr("a side and a percentage, such as L 30, or C for the centre");
    break;
  case Kind::DeviceParameter:
    value = parameters_->valueFrom(target.device, target.parameter,
                                   text.toStdString());
    takes = tr("a value such as %1").arg(now->text);
    break;
  default:
    value = parseLevel(text, topOf(target.kind));
    takes = tr("a level up to %1, such as -6 dB, or -inf for silence")
                .arg(formatLevel(topOf(target.kind)));
    break;
  }
  if (!value) {
    document_->notify(
        tr("“%1” is not a value for %2. Type %3.").arg(text, now->name, takes),
        false);
    return false;
  }
  set(target, *now, *value);
  return true;
}

} // namespace lina::ui
