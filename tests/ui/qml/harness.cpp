// SPDX-License-Identifier: GPL-3.0-or-later
#include "harness.hpp"

#include "lina/model/command.hpp"

#include <QQmlEngine>

#include <algorithm>
#include <stdexcept>
#include <tuple>

namespace lina::ui::testing {

Harness::Harness(QObject *parent) : QObject(parent) {}

Harness::~Harness() = default;

Shell *Harness::makeShell() {
  rigs_.push_back(std::make_unique<Rig>());
  Shell *shell = &rigs_.back()->shell;
  QQmlEngine::setObjectOwnership(shell, QQmlEngine::CppOwnership);
  return shell;
}

Harness::Rig &Harness::rigOf(const Shell *shell) {
  const auto found = std::ranges::find_if(
      rigs_, [shell](const auto &rig) { return &rig->shell == shell; });
  if (found == rigs_.end()) {
    throw std::invalid_argument("not a shell of this harness");
  }
  return **found;
}

void Harness::setOutput(Shell *shell, bool output) {
  Rig &rig = rigOf(shell);
  rig.playback.output = output;
  rig.shell.transport()->refreshOutput();
}

void Harness::setEnginePosition(Shell *shell, int quarters) {
  rigOf(shell).playback.position = {quarters * model::ticksPerQuarter};
}

bool Harness::enginePlaying(Shell *shell) {
  return rigOf(shell).playback.playing;
}

void Harness::setDesktopDark(Shell *shell, bool dark) {
  rigOf(shell).shell.appearance()->setDesktopScheme(
      dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
}

double Harness::lastPlayedFrom(Shell *shell) {
  const Rig &rig = rigOf(shell);
  if (rig.playback.playedFrom.empty()) {
    return -1.0;
  }
  return static_cast<double>(rig.playback.playedFrom.back().ticks) /
         static_cast<double>(model::ticksPerQuarter);
}

void Harness::setReducedMotion(Shell *shell, bool reduced) {
  rigOf(shell).shell.appearance()->setDesktopMotion(
      reduced ? Qt::MotionPreference::ReducedMotion
              : Qt::MotionPreference::NoPreference);
}

void Harness::addMidiClip(Shell *shell, int track, int at, int length) {
  std::ignore = rigOf(shell);
  const auto &tracks = shell->document()->project().tracks;
  model::Clip clip;
  clip.name = "clip";
  clip.extent = {
      .position = {at * model::ticksPerQuarter},
      .length = {length * model::ticksPerQuarter},
      .contentStart = {},
  };
  clip.content = model::MidiContent{
      .notes =
          {
              {
                  .id = {},
                  .pitch = 60,
                  .start = {},
                  .length = {model::ticksPerQuarter},
                  .velocity = 100,
              },
          },
      .controllers = {},
  };
  shell->document()->perform(
      QStringLiteral("Add Clip"),
      model::AddClip{
          .container = tracks.at(static_cast<std::size_t>(track)).id,
          .clip = std::move(clip),
      });
}

QList<double> Harness::clipStarts(Shell *shell, int track) {
  std::ignore = rigOf(shell);
  QList<double> starts;
  for (const model::Clip &clip : shell->document()
                                     ->project()
                                     .tracks.at(static_cast<std::size_t>(track))
                                     .arrangement) {
    starts.append(static_cast<double>(clip.extent.position.ticks) /
                  static_cast<double>(model::ticksPerQuarter));
  }
  return starts;
}

bool Harness::slotHasClip(Shell *shell, int track, int scene) {
  std::ignore = rigOf(shell);
  return shell->document()
      ->project()
      .tracks.at(static_cast<std::size_t>(track))
      .slots.at(static_cast<std::size_t>(scene))
      .clip.has_value();
}

QString Harness::lastSessionRequest(Shell *shell) {
  const auto &requests = rigOf(shell).playback.sessionRequests;
  return requests.empty() ? QString() : QString::fromStdString(requests.back());
}

void Harness::setSuspended(Shell *shell, bool suspended) {
  bridge::SessionView view;
  view.anySuspended = suspended;
  for (const model::Track &track : shell->document()->project().tracks) {
    bridge::TrackSessionView each{
        .track = track.id,
        .suspended = suspended,
        .slots = {},
    };
    for (const model::Slot &slot : track.slots) {
      each.slots.push_back({
          .slot = slot.id,
          .state =
              slot.clip ? bridge::SlotState::Stopped : bridge::SlotState::Empty,
          .position = {},
      });
    }
    view.tracks.push_back(std::move(each));
  }
  rigOf(shell).playback.sessionShown = std::move(view);
  shell->session()->poll();
}

QList<int> Harness::notePitches(Shell *shell) {
  std::ignore = rigOf(shell);
  QList<int> pitches;
  for (const model::Note &note : shell->editor()->notes()) {
    pitches.append(note.pitch);
  }
  return pitches;
}

QList<int> Harness::noteVelocities(Shell *shell) {
  std::ignore = rigOf(shell);
  QList<int> velocities;
  for (const model::Note &note : shell->editor()->notes()) {
    velocities.append(note.velocity);
  }
  return velocities;
}

} // namespace lina::ui::testing
