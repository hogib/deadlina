// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_AUTOMATION_CONTROLLER_HPP
#define LINA_UI_AUTOMATION_CONTROLLER_HPP

#include "lina/bridge/playback.hpp"
#include "lina/model/change_set.hpp"
#include "lina/model/project.hpp"

#include <QObject>
#include <QString>
#include <QtQmlIntegration/qqmlintegration.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace lina::ui {

class DocumentController;
class TransportController;
struct ChangeSource;

/// A parameter of a track that can have an envelope, as the interface shows
/// it. Values are in the document's unit for it: decibels for volume and
/// sends, -1 to 1 for pan, 0 to 1 for a device's parameter.
struct AutomatableParameter {
  model::AutomationTarget target;
  /// "Volume", "Send to Reverb", "Synth: Cutoff".
  QString name;
  double low{0.0};
  double high{1.0};
  /// The number of distinct values of a stepped parameter; 0 for one that is
  /// continuous.
  int steps{0};
  /// The values themselves when they are not evenly spaced
  /// (engine::DeviceParameter::choices).
  std::vector<double> choices;

  friend bool operator==(const AutomatableParameter &,
                         const AutomatableParameter &) = default;
};

/// What a track can automate, in the order the interface offers it: its
/// mixer controls, its sends, then the parameters of its devices as their
/// plugins list them. The master has no pan.
[[nodiscard]] std::vector<AutomatableParameter>
automatableParameters(const model::Project &project, const model::Track &track,
                      const bridge::Playback &playback);

/// One of them. A device's parameter that its plugin does not list now (the
/// plugin is missing) is named by its identifier and taken as continuous.
[[nodiscard]] AutomatableParameter
describeParameter(const model::Project &project, const model::Track &track,
                  const model::AutomationTarget &target,
                  const bridge::Playback &playback);

/// The value the document stores for a parameter, without its automation;
/// nothing for a device's parameter that was never set.
[[nodiscard]] std::optional<double>
storedValue(const model::Track &track, const model::AutomationTarget &target);

/// The value of an envelope at `time`, as playback follows it: `points` hold
/// at least one, joined by straight lines or, when `stepped`, each kept until
/// the next.
[[nodiscard]] double
envelopeValue(std::span<const model::AutomationPoint> points,
              model::TickPosition time, bool stepped);

/// Which of the choices, of which there is one at least, `value` is nearest
/// to.
[[nodiscard]] std::size_t nearestChoice(std::span<const double> choices,
                                        double value);

/// A value as the mixer writes it ("-6.0 dB", "L 30": mixer_values.hpp), or
/// "45 %" and "2 of 3" for a device's parameter.
[[nodiscard]] QString formatValue(const AutomatableParameter &parameter,
                                  double value);

/// Which parameters follow their automation, and which the user has taken
/// over by hand (docs/design/06-arrangement-workflow.md, "Automation", rule
/// 4).
///
/// A parameter is overridden from the moment the value the document stores
/// for it is changed: by a fader, a typed value or any other edit, whatever
/// the value; or when the user moves it in its plugin's own editor. Playback
/// then keeps to the stored value until the parameter is re-enabled.
///
/// The override belongs to the undo step that changed the value: undoing
/// that step re-enables the parameter, and redoing it overrides it again.
/// Undoing never overrides anything, and other steps leave overrides as they
/// are; a device that is removed and brought back has those it had.
///
/// The override itself is not part of the document: like a track suspended
/// by the session it is state of playback, is not saved and makes no undo
/// step. An export ignores it and follows every envelope.
///
/// A control that shows a parameter binds to state() and valueNow(), sets the
/// stored value as if there were no automation, and offers reenable() while
/// the parameter is overridden.
class AutomationController final : public QObject {
  Q_OBJECT
  QML_ELEMENT
  QML_UNCREATABLE("Created by the shell")
  Q_PROPERTY(
      int overriddenCount READ overriddenCount NOTIFY overridesChanged FINAL)

public:
  enum class State : std::uint8_t {
    /// It has no envelope.
    None,
    /// It follows its envelope.
    Automated,
    /// It has an envelope and keeps the value set by hand.
    Overridden,
  };
  Q_ENUM(State)

  /// All three must outlive the controller.
  AutomationController(DocumentController &document,
                       TransportController &transport,
                       bridge::Playback &playback, QObject *parent = nullptr);

  [[nodiscard]] State state(model::TrackId track,
                            const model::AutomationTarget &target) const;
  [[nodiscard]] bool isOverridden(model::EnvelopeId envelope) const;
  /// What the parameter is at the playhead: its envelope's value while it
  /// follows it, or else the stored one; on a track that the session has
  /// taken over, where it was held. Changes with the transport's position
  /// too. Nothing for a device's parameter without either.
  [[nodiscard]] std::optional<double>
  valueNow(model::TrackId track, const model::AutomationTarget &target) const;

  /// Overrides a parameter without changing its stored value: for a control
  /// grabbed and held where it is. Does nothing without an envelope.
  void takeOver(model::TrackId track, const model::AutomationTarget &target);
  /// Lets a parameter follow its envelope again.
  void reenable(model::TrackId track, const model::AutomationTarget &target);
  /// The devices with a parameter that follows its envelope.
  [[nodiscard]] std::set<model::DeviceId> drivenDevices() const;
  /// Lets every parameter follow its envelope again.
  Q_INVOKABLE void reenableAll();
  [[nodiscard]] int overriddenCount() const;

  /// The tracks that the session has taken over (doc 05, "Session and
  /// arrangement on the same track"): their envelopes are not followed, and
  /// what followed one stays at the value it has now until the track is no
  /// longer among them. An override goes before it, and the state of a
  /// parameter does not change with it.
  void setHeldTracks(std::set<model::TrackId> tracks);

  [[nodiscard]] const bridge::Playback &playback() const { return *playback_; }

Q_SIGNALS:
  /// state() may give something else for some parameter. After every edit
  /// that touched a track, a device or an envelope, and after every change
  /// of an override.
  void changed();
  void overridesChanged();

private:
  struct Entry {
    model::TrackId track;
    model::AutomationTarget target;
    std::optional<double> stored;
    /// Known once a device's plugin has listed the parameter.
    std::optional<bool> stepped;
  };
  /// Why a parameter is overridden.
  struct Override {
    /// A step changed its value.
    bool moved{false};
    /// Taken over without a step: held, or moved in its plugin's editor with
    /// the step still to come.
    bool taken{false};
  };
  using Values = std::map<model::EnvelopeId, std::optional<double>>;

  void follow(const model::ChangeSet &changes, const ChangeSource &source);
  void rebuild();
  [[nodiscard]] Values values() const;
  /// Overrides what a step changed; `before` are the values before the
  /// change.
  void overrideChanged(const Values &before, const ChangeSource &source);
  void undone(const Values &before, std::uint64_t step);
  void redone(std::uint64_t step);
  /// Has the overrides be as before the step.
  void restore(std::uint64_t step);
  void tell();
  /// Has the envelopes of the held tracks held, each at the value it had
  /// when it was first seen there.
  void hold();
  [[nodiscard]] const model::Envelope *
  envelopeOf(model::TrackId track, const model::AutomationTarget &target) const;

  DocumentController *document_;
  TransportController *transport_;
  bridge::Playback *playback_;
  std::map<model::EnvelopeId, Entry> entries_;
  /// Kept for envelopes that are gone too: undo may bring them back.
  std::map<model::EnvelopeId, Override> overrides_;
  /// What each step overrode, as it was before the step.
  std::map<std::uint64_t, std::map<model::EnvelopeId, Override>> steps_;
  /// The step of the last edit, and the values before all of it.
  std::uint64_t step_{0};
  Values stepStart_;
  std::vector<model::EnvelopeId> told_;
  std::set<model::TrackId> heldTracks_;
  std::map<model::EnvelopeId, double> held_;
};

} // namespace lina::ui

#endif // LINA_UI_AUTOMATION_CONTROLLER_HPP
