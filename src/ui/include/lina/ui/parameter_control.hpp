// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_PARAMETER_CONTROL_HPP
#define LINA_UI_PARAMETER_CONTROL_HPP

#include "lina/ui/control_editor.hpp"
#include "lina/ui/shell.hpp"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QtQmlIntegration/qqmlintegration.h>

#include <optional>
#include <vector>

namespace lina::ui {

/// One control of the window as QML makes it: which value it shows, named by
/// its kind and identities as text, and what the control on screen needs of
/// it. A thin handle on the shell's ControlEditor; the same for every volume,
/// pan, send and device parameter.
class ParameterControl : public QObject {
  Q_OBJECT
  QML_ELEMENT
  Q_PROPERTY(lina::ui::Shell *shell READ shell WRITE setShell NOTIFY
                 targetChanged FINAL)
  Q_PROPERTY(Kind kind READ kind WRITE setKind NOTIFY targetChanged FINAL)
  Q_PROPERTY(QString track READ track WRITE setTrack NOTIFY targetChanged FINAL)
  /// The return track of a send.
  Q_PROPERTY(
      QString target READ target WRITE setTarget NOTIFY targetChanged FINAL)
  Q_PROPERTY(
      QString device READ device WRITE setDevice NOTIFY targetChanged FINAL)
  Q_PROPERTY(QString parameter READ parameter WRITE setParameter NOTIFY
                 targetChanged FINAL)
  /// False when the value is not there; the rest is empty then.
  Q_PROPERTY(bool valid READ valid NOTIFY changed FINAL)
  Q_PROPERTY(double position READ position NOTIFY changed FINAL)
  Q_PROPERTY(double origin READ origin NOTIFY changed FINAL)
  Q_PROPERTY(QString name READ name NOTIFY changed FINAL)
  Q_PROPERTY(QString text READ text NOTIFY changed FINAL)
  /// The value follows its automation, or has one and was changed by hand
  /// since (doc 06, "Automation", rule 4). Never both.
  Q_PROPERTY(bool automated READ automated NOTIFY changed FINAL)
  Q_PROPERTY(bool overridden READ overridden NOTIFY changed FINAL)
  /// One sentence for the help area.
  Q_PROPERTY(QString explanation READ explanation NOTIFY changed FINAL)

public:
  enum class Kind : std::uint8_t { None, Volume, Pan, Send, DeviceParameter };
  Q_ENUM(Kind)

  explicit ParameterControl(QObject *parent = nullptr);

  [[nodiscard]] Shell *shell() const { return shell_; }
  void setShell(Shell *shell);
  [[nodiscard]] Kind kind() const { return static_cast<Kind>(target_.kind); }
  void setKind(Kind kind);
  [[nodiscard]] QString track() const;
  void setTrack(const QString &track);
  [[nodiscard]] QString target() const;
  void setTarget(const QString &target);
  [[nodiscard]] QString device() const;
  void setDevice(const QString &device);
  [[nodiscard]] QString parameter() const;
  void setParameter(const QString &parameter);

  [[nodiscard]] bool valid() const { return reading_.has_value(); }
  [[nodiscard]] double position() const { return shown().position; }
  [[nodiscard]] double origin() const { return shown().origin; }
  [[nodiscard]] QString name() const { return shown().name; }
  [[nodiscard]] QString text() const { return shown().text; }
  [[nodiscard]] bool automated() const {
    return shown().automation == AutomationController::State::Automated;
  }
  [[nodiscard]] bool overridden() const {
    return shown().automation == AutomationController::State::Overridden;
  }
  [[nodiscard]] QString explanation() const;

  /// See ControlEditor.
  Q_INVOKABLE void beginDrag();
  Q_INVOKABLE void drag(double pixels, double length, bool fine);
  Q_INVOKABLE void endDrag();
  Q_INVOKABLE void cancelDrag();
  Q_INVOKABLE void reset();
  Q_INVOKABLE bool setText(const QString &text);
  Q_INVOKABLE void reenable();
  /// A key pressed while the control has the keys: the arrows step (finely
  /// with Shift), Page Up and Page Down go ten steps, Delete and Backspace
  /// reset. False for any other key.
  Q_INVOKABLE bool press(int key, int modifiers);

Q_SIGNALS:
  void targetChanged();
  void changed();

private:
  void retarget(ControlTarget target);
  void refresh();
  void follow(const model::ChangeSet &changes);
  [[nodiscard]] ControlReading shown() const {
    return reading_.value_or(ControlReading{});
  }

  QPointer<Shell> shell_;
  std::vector<QMetaObject::Connection> connections_;
  ControlTarget target_;
  std::optional<ControlReading> reading_;
};

/// The keys a ParameterControl takes from the shortcuts while it has the
/// keyboard: press()'s, and Enter, which types a value.
[[nodiscard]] bool parameterControlUses(QKeyCombination key);

} // namespace lina::ui

#endif // LINA_UI_PARAMETER_CONTROL_HPP
