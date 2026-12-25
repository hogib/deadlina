// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_CONTROL_EDITOR_HPP
#define LINA_UI_CONTROL_EDITOR_HPP

#include "lina/model/command.hpp"
#include "lina/model/ids.hpp"
#include "lina/model/project.hpp"

#include <QObject>
#include <QString>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace lina::ui {

class DeviceParameters;
class DocumentController;

/// Which value of the project a control shows and sets.
struct ControlTarget {
  enum class Kind : std::uint8_t {
    None,
    Volume,
    Pan,
    /// The level of `track`'s send to the return track `target`.
    Send,
    DeviceParameter,
  };
  Kind kind{Kind::None};
  model::TrackId track;
  model::TrackId target;
  model::DeviceId device;
  std::string parameter;

  friend bool operator==(const ControlTarget &,
                         const ControlTarget &) = default;
};

/// What a control shows of its value.
struct ControlReading {
  /// The value in its own unit: dB, -1..1, or 0..1 for a device parameter.
  double value{0.0};
  /// Where it stands on the control, from 0 to 1, and where the control's
  /// fill starts.
  double position{0.0};
  double origin{0.0};
  /// What a reset gives.
  double defaultValue{0.0};
  /// How many values it steps through; 0 when it is continuous.
  int steps{0};
  /// The values themselves when they are not evenly spaced
  /// (engine::DeviceParameter::choices).
  std::vector<double> choices;
  QString name;
  /// With its unit.
  QString text;

  friend bool operator==(const ControlReading &,
                         const ControlReading &) = default;
};

/// The one place where mixer strip and device parameter controls read their
/// value and change it (docs/design/12-interaction-principles.md, principle
/// 8): dragged, finely with a modifier, stepped, typed with a unit, and reset.
/// Every change is a command; a drag is one undo step, and cancelling it puts
/// the value back (principle 3).
///
/// One drag at a time. It is held here and not by the control on screen, so
/// that Escape finds it whatever has the keys.
class ControlEditor final : public QObject {
  Q_OBJECT

public:
  /// How far a drag of the control's whole length moves it with the fine
  /// modifier.
  static constexpr double fineShare = 0.1;
  /// Pan stands still at the centre this far around it, unless dragged
  /// finely (doc 09, "The mixer strip", rule 2).
  static constexpr double panDetent = 0.04;

  ControlEditor(DocumentController &document, DeviceParameters &parameters,
                QObject *parent = nullptr);

  /// Nothing for a target that is not there: a track without that control, a
  /// device that does not run.
  [[nodiscard]] std::optional<ControlReading>
  read(const ControlTarget &target) const;

  // --- Changing it; each does nothing for a target that is not there ---

  void beginDrag(const ControlTarget &target);
  /// `pixels` counts from where the drag began, up or to the right;
  /// `length` is the control's.
  void drag(double pixels, double length, bool fine);
  void endDrag();
  void cancelDrag();
  [[nodiscard]] bool dragging() const { return drag_.has_value(); }
  [[nodiscard]] bool isDragging(const ControlTarget &target) const {
    return drag_ && drag_->target == target;
  }

  /// One step up or down: 1 dB, 5 percent of pan, a value of a stepped
  /// parameter or a hundredth of the range of any other; a tenth of that when
  /// fine.
  void step(const ControlTarget &target, int steps, bool fine);
  void reset(const ControlTarget &target);
  /// Takes text as typed. Text that is no value of the control leaves it
  /// alone, and the notice says what it takes; the result is false then.
  bool setText(const ControlTarget &target, const QString &text);

Q_SIGNALS:
  void draggingChanged();

private:
  struct Drag {
    ControlTarget target;
    /// Where the pointer has brought the control, before it snaps to
    /// anything.
    double position{0.0};
    double pixels{0.0};
  };

  [[nodiscard]] std::optional<ControlReading>
  readStrip(const ControlTarget &target) const;
  [[nodiscard]] std::optional<ControlReading>
  readParameter(const ControlTarget &target) const;
  void set(const ControlTarget &target, const ControlReading &now,
           double value);

  DocumentController *document_;
  DeviceParameters *parameters_;
  std::optional<Drag> drag_;
};

} // namespace lina::ui

#endif // LINA_UI_CONTROL_EDITOR_HPP
