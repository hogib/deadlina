// SPDX-License-Identifier: GPL-3.0-or-later
#include "harness.hpp"

#include "lina/model/command.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QKeyEvent>
#include <QQmlEngine>
#include <QQuickWindow>

#include <algorithm>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>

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

void Harness::setVolume(Shell *shell, int track, double decibels) {
  auto &document = *shell->document();
  document.perform(
      QStringLiteral("Volume"),
      model::SetTrackProperty{
          .track =
              document.project().tracks.at(static_cast<std::size_t>(track)).id,
          .property = model::VolumeValue{decibels},
      });
}

QUrl Harness::scratchFile(const QString &name) {
  const QString path = QDir::temp().filePath(name);
  QFile::remove(path);
  return QUrl::fromLocalFile(path);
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

const model::Track &Harness::track(const Shell *shell, int column) {
  return *columnsOf(rigOf(shell).shell.document()->project())
              .at(static_cast<std::size_t>(column));
}

void Harness::setLevel(Shell *shell, int column, double left, double right) {
  rigOf(shell).playback.levels = {
      {
          .track = track(shell, column).id,
          .left = static_cast<float>(left),
          .right = static_cast<float>(right),
      },
  };
  shell->pollEngine(0.0);
}

void Harness::setDelay(Shell *shell, int frames, double milliseconds) {
  rigOf(shell).playback.delay = {
      .frames = frames,
      .milliseconds = milliseconds,
  };
  shell->pollEngine(0.0);
}

double Harness::volume(Shell *shell, int column) {
  return track(shell, column).mixer.volumeDb;
}

bool Harness::soloed(Shell *shell, int column) {
  return track(shell, column).mixer.solo;
}

void Harness::setPlugins(Shell *shell, const QStringList &effects) {
  const auto plugin = [](const std::string &name, model::DeviceRole role) {
    return engine::PluginInfo{
        .descriptor =
            {
                .format = "LV2",
                .identifier = "urn:" + name,
                .name = name,
                .vendor = "Somebody",
                .version = "",
            },
        .role = role,
        .location = "urn:" + name,
        .inputChannels = 2,
        .outputChannels = 2,
        .hostData = "",
    };
  };
  engine::PluginCatalog catalog;
  catalog.plugins = {plugin("Organ", model::DeviceRole::Instrument)};
  for (const QString &effect : effects) {
    catalog.plugins.push_back(
        plugin(effect.toStdString(), model::DeviceRole::AudioEffect));
  }
  catalog.failed = {
      {.format = "VST3", .location = "/x/Bad.vst3", .reason = "crashed"},
  };
  rigOf(shell).shell.usePlugins(catalog);
}

QStringList Harness::devices(Shell *shell, int column) {
  QStringList names;
  for (const model::Device &device : track(shell, column).devices) {
    names.append(QString::fromStdString(device.plugin.name));
  }
  return names;
}

void Harness::setParameters(Shell *shell, int column, int device, int count) {
  const model::DeviceId id =
      track(shell, column).devices.at(static_cast<std::size_t>(device)).id;
  std::vector<engine::DeviceParameter> parameters;
  for (int index = 0; index < count; ++index) {
    engine::DeviceParameter parameter;
    parameter.id = "p" + std::to_string(index);
    parameter.name = "Parameter " + std::to_string(index);
    parameter.value = 0.5;
    parameters.push_back(parameter);
  }
  Rig &rig = rigOf(shell);
  rig.playback.parameters[id] = std::move(parameters);
  rig.playback.withEditor.insert(id);
  shell->parameters()->refresh();
  shell->pollEngine(0.0);
}

double Harness::parameter(Shell *shell, int column, int device,
                          const QString &id) {
  const auto &stored = track(shell, column)
                           .devices.at(static_cast<std::size_t>(device))
                           .parameters;
  const auto found =
      std::ranges::find(stored, id.toStdString(), &model::ParameterValue::id);
  return found == stored.end() ? -1.0 : found->value;
}

void Harness::holdKey(QQuickItem *item, int key) {
  const auto send = [&](QEvent::Type type, bool repeated) {
    QKeyEvent event(type, key, Qt::NoModifier, QString(), repeated);
    QCoreApplication::sendEvent(item->window(), &event);
  };
  send(QEvent::KeyPress, false);
  send(QEvent::KeyPress, true);
  send(QEvent::KeyRelease, false);
}

void Harness::setMissing(Shell *shell, int column, int device) {
  const model::Device &missing =
      track(shell, column).devices.at(static_cast<std::size_t>(device));
  rigOf(shell).playback.problems = {
      {
          .device = missing.id,
          .kind = engine::DeviceProblemKind::Missing,
          .plugin = missing.plugin,
          .message = "",
      },
  };
  shell->pollEngine(0.0);
}

} // namespace lina::ui::testing
