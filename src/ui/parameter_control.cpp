// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/parameter_control.hpp"

#include "lina/ui/device_parameters.hpp"
#include "lina/ui/object_ids.hpp"

#include <utility>

namespace lina::ui {

bool parameterControlUses(QKeyCombination key) {
  const Qt::KeyboardModifiers modifiers =
      key.keyboardModifiers() & ~Qt::KeypadModifier;
  if (modifiers != Qt::NoModifier && modifiers != Qt::ShiftModifier) {
    return false;
  }
  switch (key.key()) {
  case Qt::Key_Up:
  case Qt::Key_Down:
  case Qt::Key_Left:
  case Qt::Key_Right:
  case Qt::Key_PageUp:
  case Qt::Key_PageDown:
  case Qt::Key_Delete:
  case Qt::Key_Backspace:
  case Qt::Key_Return:
  case Qt::Key_Enter:
    return true;
  default:
    return false;
  }
}

ParameterControl::ParameterControl(QObject *parent) : QObject(parent) {}

void ParameterControl::setShell(Shell *shell) {
  if (shell == shell_) {
    return;
  }
  for (const auto &connection : connections_) {
    disconnect(connection);
  }
  connections_.clear();
  shell_ = shell;
  if (shell_ != nullptr) {
    connections_ = {
        connect(shell_->document(), &DocumentController::projectChanged, this,
                &ParameterControl::follow),
        connect(shell_->document(), &DocumentController::projectReset, this,
                &ParameterControl::refresh),
        connect(shell_->parameters(), &DeviceParameters::changed, this,
                [this](model::DeviceId device) {
                  if (target_.device == device) {
                    refresh();
                  }
                }),
        connect(shell_->automation(), &AutomationController::changed, this,
                &ParameterControl::refresh),
        connect(shell_->transport(), &TransportController::positionChanged,
                this,
                [this] {
                  if (automated()) {
                    refresh();
                  }
                }),
    };
  }
  Q_EMIT targetChanged();
  refresh();
}

void ParameterControl::retarget(ControlTarget target) {
  if (target == target_) {
    return;
  }
  target_ = std::move(target);
  Q_EMIT targetChanged();
  refresh();
}

void ParameterControl::setKind(Kind kind) {
  ControlTarget next = target_;
  next.kind = static_cast<ControlTarget::Kind>(kind);
  retarget(std::move(next));
}

QString ParameterControl::track() const { return idText(target_.track); }

void ParameterControl::setTrack(const QString &track) {
  ControlTarget next = target_;
  next.track = idFrom<model::TrackId>(track);
  retarget(std::move(next));
}

QString ParameterControl::target() const { return idText(target_.target); }

void ParameterControl::setTarget(const QString &target) {
  ControlTarget next = target_;
  next.target = idFrom<model::TrackId>(target);
  retarget(std::move(next));
}

QString ParameterControl::device() const { return idText(target_.device); }

void ParameterControl::setDevice(const QString &device) {
  ControlTarget next = target_;
  next.device = idFrom<model::DeviceId>(device);
  retarget(std::move(next));
}

QString ParameterControl::parameter() const {
  return QString::fromStdString(target_.parameter);
}

void ParameterControl::setParameter(const QString &parameter) {
  ControlTarget next = target_;
  next.parameter = parameter.toStdString();
  retarget(std::move(next));
}

void ParameterControl::follow(const model::ChangeSet &changes) {
  // Device parameters are announced by DeviceParameters. A send is named after
  // its return track, so that track counts too.
  if (target_.kind != ControlTarget::Kind::DeviceParameter &&
      (changes.find(target_.track) != nullptr ||
       changes.find(target_.target) != nullptr)) {
    refresh();
  }
}

void ParameterControl::refresh() {
  std::optional<ControlReading> now =
      shell_ == nullptr ? std::nullopt : shell_->controls()->read(target_);
  if (now != reading_) {
    reading_ = std::move(now);
    Q_EMIT changed();
  }
}

QString ParameterControl::explanation() const {
  if (!valid()) {
    return {};
  }
  const QString how =
      tr("%1. Drag to change it, with Shift finely; double-click to reset it; "
         "press Enter to type a value.")
          .arg(text());
  if (automated()) {
    return tr("%1 It follows its automation until you change it.").arg(how);
  }
  return overridden() ? tr("%1 Changed by hand, it does not follow its "
                           "automation until that is re-enabled.")
                            .arg(how)
                      : how;
}

void ParameterControl::beginDrag() {
  if (shell_ != nullptr) {
    shell_->controls()->beginDrag(target_);
  }
}

void ParameterControl::drag(double pixels, double length, bool fine) {
  if (shell_ != nullptr && shell_->controls()->isDragging(target_)) {
    shell_->controls()->drag(pixels, length, fine);
  }
}

void ParameterControl::endDrag() {
  if (shell_ != nullptr && shell_->controls()->isDragging(target_)) {
    shell_->controls()->endDrag();
  }
}

void ParameterControl::cancelDrag() {
  if (shell_ != nullptr && shell_->controls()->isDragging(target_)) {
    shell_->controls()->cancelDrag();
  }
}

void ParameterControl::reset() {
  if (shell_ != nullptr) {
    shell_->controls()->reset(target_);
  }
}

bool ParameterControl::setText(const QString &text) {
  return shell_ != nullptr && shell_->controls()->setText(target_, text);
}

void ParameterControl::reenable() {
  if (shell_ != nullptr) {
    shell_->controls()->reenable(target_);
  }
}

bool ParameterControl::press(int key, int modifiers) {
  if (shell_ == nullptr) {
    return false;
  }
  const bool fine =
      Qt::KeyboardModifiers::fromInt(modifiers).testFlag(Qt::ShiftModifier);
  constexpr int page = 10;
  int steps = 0;
  switch (key) {
  case Qt::Key_Up:
  case Qt::Key_Right:
    steps = 1;
    break;
  case Qt::Key_Down:
  case Qt::Key_Left:
    steps = -1;
    break;
  case Qt::Key_PageUp:
    steps = page;
    break;
  case Qt::Key_PageDown:
    steps = -page;
    break;
  case Qt::Key_Delete:
  case Qt::Key_Backspace:
    reset();
    return true;
  default:
    return false;
  }
  shell_->controls()->step(target_, steps, fine);
  return true;
}

} // namespace lina::ui
