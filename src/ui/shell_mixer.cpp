// SPDX-License-Identifier: GPL-3.0-or-later
//
// The shell's part for the mixer, the selected track and its devices
// (docs/design/09-mixer-routing-and-devices.md): how they follow each other,
// and their commands.
#include "lina/ui/shell.hpp"

#include "lina/model/command.hpp"
#include "lina/ui/object_ids.hpp"

#include <QKeySequence>

#include <algorithm>
#include <functional>
#include <set>
#include <utility>

namespace lina::ui {

namespace {

QList<QKeySequence> key(QKeyCombination combination) {
  return {QKeySequence(combination)};
}

} // namespace

// --- The selected track ---

void Shell::connectMixer() {
  connect(&session_, &SessionController::trackPressed, this,
          [this](model::TrackId track, int clicks) {
            pressTrack(idText(track), clicks);
          });
  connect(
      &arrangement_, &ArrangementController::selectionChanged, this, [this] {
        if (arrangement_.selectedCount() > 0) {
          selection_.select(model::findClip(document_.project(),
                                            arrangement_.selection().front())
                                .track->id);
        }
      });
  // A track that a session clip has taken over does not follow its
  // arrangement's automation (doc 06, "Automation").
  connect(&session_, &SessionController::stateChanged, this,
          [this] { automation_.setHeldTracks(session_.suspendedTracks()); });
  connect(arrangement_.lanes(), &AutomationLanes::selectionChanged, this,
          [this] {
            if (const auto track = arrangement_.lanes()->selectedTrack();
                track.assigned()) {
              selection_.select(track);
            }
          });
  connect(&selection_, &TrackSelection::changed, this, &Shell::refreshCommands);
  // A device's plugin is asked for the text of a value, and the engine moves
  // the value a block after the playhead or the envelope has: twice is
  // enough to show where it came to rest.
  constexpr int polls = 2;
  connect(&transport_, &TransportController::positionChanged, this,
          [this] { drivenPolls_ = polls; });
  connect(&automation_, &AutomationController::changed, this,
          [this] { drivenPolls_ = polls; });
  connect(&automation_, &AutomationController::overridesChanged, this,
          [this] { parameters_.refresh(); });
  connect(&controls_, &ControlEditor::draggingChanged, this,
          &Shell::refreshCommands);
  connect(&mixer_, &MixerController::oversChanged, this,
          &Shell::refreshCommands);
  for (const auto signal : {
           &DeviceChainController::currentChanged,
           &DeviceChainController::draggingChanged,
           &DeviceChainController::trackChanged,
       }) {
    connect(&devices_, signal, this, &Shell::refreshCommands);
  }
  connect(&browser_, &DeviceBrowser::scanChanged, this,
          &Shell::refreshCommands);
  for (const auto signal : {
           &Workspace::detailChanged,
           &Workspace::mixerVisibleChanged,
           &Workspace::browserVisibleChanged,
       }) {
    connect(&workspace_, signal, this, &Shell::refreshCommands);
  }
}

void Shell::showClip(model::ClipId clip) {
  editor_.open(clip);
  workspace_.setDetail(Workspace::Detail::ClipEditor);
}

void Shell::selectTrack(model::TrackId track) {
  // What was selected on another track would still be deleted by a key.
  arrangement_.clearSelection();
  session_.clearSelection();
  selection_.select(track);
  workspace_.setDetail(Workspace::Detail::DeviceChain);
}

void Shell::pressTrack(const QString &track, int clicks) {
  selectTrack(idFrom<model::TrackId>(track));
  if (clicks >= 2) {
    workspace_.setFocusedPane(Workspace::Pane::Clip);
  }
}

void Shell::stepControl(ControlTarget::Kind kind, int steps) {
  controls_.step(
      {
          .kind = kind,
          .track = selection_.track(),
          .target = {},
          .device = {},
          .parameter = {},
      },
      steps, false);
}

void Shell::deleteTrack() {
  const model::Track *track = selection_.selected();
  if (track == nullptr || track->kind == model::TrackKind::Master) {
    return;
  }
  document_.perform(track->kind == model::TrackKind::Return
                        ? tr("Delete Return Track")
                        : tr("Delete Track"),
                    model::RemoveTrack{track->id});
}

void Shell::addDevice(int row) {
  if (const DeviceOffer *offer = browser_.offerAt(row)) {
    devices_.add(offer->device);
  }
}

// --- What the engine reports ---

void Shell::pollEngine(double seconds) {
  parameters_.poll(drivenPolls_ > 0 ? automation_.drivenDevices()
                                    : std::set<model::DeviceId>{});
  drivenPolls_ = std::max(drivenPolls_ - 1, 0);
  devices_.poll();
  if (!mixer_.everyFrame()) {
    mixer_.poll(seconds);
  }
}

void Shell::usePlugins(const engine::PluginCatalog &catalog) {
  browser_.setCatalog(catalog);
  parameters_.refresh();
  devices_.poll();
}

// --- Commands ---

void Shell::registerMixerCommands() {
  const auto ctrl = Qt::ControlModifier;
  const auto shift = Qt::ShiftModifier;
  const auto alt = Qt::AltModifier;
  const auto add = [this](const char *id, const QString &name,
                          const QString &description,
                          const QList<QKeySequence> &shortcuts,
                          std::function<void()> action) {
    commands_.add({
        .id = QString::fromLatin1(id),
        .name = name,
        .description = description,
        .shortcuts = shortcuts,
        .action = std::move(action),
    });
  };

  add("view.mixer", tr("Show Mixer"),
      tr("Folds the mixer out under the session's track columns, or away "
         "again."),
      key(ctrl | Qt::Key_M),
      [this] { workspace_.setMixerVisible(!workspace_.mixerInSight()); });
  const auto step = [this](int steps) {
    selection_.step(steps);
    selectTrack(selection_.track());
    session_.reveal(selection_.track());
  };
  add("track.previous", tr("Select Previous Track"),
      tr("Selects the track before the selected one; the return tracks and "
         "the master come after the tracks."),
      key(alt | Qt::Key_Left), [step] { step(-1); });
  add("track.next", tr("Select Next Track"),
      tr("Selects the track after the selected one; the return tracks and "
         "the master come after the tracks."),
      key(alt | Qt::Key_Right), [step] { step(1); });
  add("track.addReturn", tr("Add Return Track"),
      tr("Adds a track for effects that every track can send a part of its "
         "sound to."),
      {}, [this] {
        // None is added while something is dragged.
        if (const model::TrackId added = mixer_.addReturn(); added.assigned()) {
          selectTrack(added);
        }
      });
  add("track.delete", tr("Delete Track"),
      tr("Deletes the selected track with its clips and devices."),
      key(ctrl | shift | Qt::Key_Delete), [this] { deleteTrack(); });
  add("track.mute", tr("Mute Track"),
      tr("Silences the selected track, or lets it be heard again."),
      key(ctrl | shift | Qt::Key_M),
      [this] { mixer_.toggleMute(selection_.track()); });
  add("track.solo", tr("Solo Track"),
      tr("Lets the selected track be heard alone, or all of them again."),
      key(ctrl | shift | Qt::Key_L),
      [this] { mixer_.toggleSolo(selection_.track(), false); });
  add("track.soloAdd", tr("Add Track to Solo"),
      tr("Lets the selected track be heard with the ones already soloed, or "
         "takes it out."),
      {}, [this] { mixer_.toggleSolo(selection_.track(), true); });
  using Kind = ControlTarget::Kind;
  add("track.volumeUp", tr("Track Volume Up"),
      tr("Makes the selected track 1 dB louder."), key(alt | Qt::Key_Up),
      [this] { stepControl(Kind::Volume, 1); });
  add("track.volumeDown", tr("Track Volume Down"),
      tr("Makes the selected track 1 dB quieter."), key(alt | Qt::Key_Down),
      [this] { stepControl(Kind::Volume, -1); });
  add("track.panLeft", tr("Pan Track Left"),
      tr("Moves the selected track 5 percent to the left."), {},
      [this] { stepControl(Kind::Pan, -1); });
  add("track.panRight", tr("Pan Track Right"),
      tr("Moves the selected track 5 percent to the right."), {},
      [this] { stepControl(Kind::Pan, 1); });
  add("mixer.clearOvers", tr("Clear Over Indicators"),
      tr("Puts out the mark of every meter that has been over full scale."), {},
      [this] { mixer_.clearOvers(); });
  for (const char *id : {
           "track.previous",
           "track.next",
           "track.volumeUp",
           "track.volumeDown",
           "track.panLeft",
           "track.panRight",
       }) {
    commands_.setRepeats(QString::fromLatin1(id), true);
  }
}

void Shell::registerDeviceCommands() {
  const auto ctrl = Qt::ControlModifier;
  const auto add = [this](const char *id, const QString &name,
                          const QString &description,
                          const QList<QKeySequence> &shortcuts,
                          std::function<void()> action) {
    commands_.add({
        .id = QString::fromLatin1(id),
        .name = name,
        .description = description,
        .shortcuts = shortcuts,
        .action = std::move(action),
    });
  };

  add("view.devices", tr("Go to Device Chain"),
      tr("Shows the selected track's devices below the views and gives them "
         "the keys."),
      key(ctrl | Qt::Key_4), [this] {
        workspace_.setDetail(Workspace::Detail::DeviceChain);
        workspace_.setFocusedPane(Workspace::Pane::Clip);
      });
  add("devices.browse", tr("Show Device Browser"),
      tr("Lists the instruments and effects that can be added to the selected "
         "track, or hides the list again."),
      key(ctrl | Qt::Key_B),
      [this] { workspace_.setBrowserVisible(!workspace_.browserInSight()); });
  add("device.bypass", tr("Bypass Device"),
      tr("Lets the sound pass the current device unchanged, or turns it on "
         "again."),
      {}, [this] { devices_.toggleBypass(devices_.currentRow()); });
  add("device.moveLeft", tr("Move Device Left"),
      tr("Moves the current device one place towards the start of the chain."),
      key(ctrl | Qt::Key_Left), [this] {
        devices_.moveTo(devices_.currentRow(), devices_.currentRow() - 1);
      });
  add("device.moveRight", tr("Move Device Right"),
      tr("Moves the current device one place towards the end of the chain."),
      key(ctrl | Qt::Key_Right), [this] {
        devices_.moveTo(devices_.currentRow(), devices_.currentRow() + 1);
      });
  add("device.editor", tr("Open Device Window"),
      tr("Opens the current device's own window, or closes it."), {},
      [this] { devices_.toggleEditor(devices_.currentRow()); });
  const auto beside = [this](int direction) {
    return devices_.targetBeside(devices_.currentRow(), direction);
  };
  add("device.moveToPreviousTrack", tr("Move Device to Previous Track"),
      tr("Moves the current device to the nearest track before this one that "
         "can hold it."),
      {}, [this, beside] {
        devices_.moveToTrack(devices_.currentRow(), beside(-1));
      });
  add("device.moveToNextTrack", tr("Move Device to Next Track"),
      tr("Moves the current device to the nearest track after this one that "
         "can hold it."),
      {}, [this, beside] {
        devices_.moveToTrack(devices_.currentRow(), beside(1));
      });
  add("device.copyToPreviousTrack", tr("Copy Device to Previous Track"),
      tr("Copies the current device to the nearest track before this one that "
         "can hold it."),
      {}, [this, beside] {
        devices_.copyToTrack(devices_.currentRow(), beside(-1));
      });
  add("device.copyToNextTrack", tr("Copy Device to Next Track"),
      tr("Copies the current device to the nearest track after this one that "
         "can hold it."),
      {}, [this, beside] {
        devices_.copyToTrack(devices_.currentRow(), beside(1));
      });

  add("plugins.scan", tr("Look for New Plugins"),
      tr("Examines the plugins that are new or have changed, while you go on "
         "working."),
      {}, [this] { browser_.scan({}); });
  add("plugins.retryFailed", tr("Try Failed Plugins Again"),
      tr("Examines the plugins that failed once more, and the new ones."), {},
      [this] { browser_.scan({.retryFailed = true, .everything = false}); });
  add("plugins.rescan", tr("Examine All Plugins Again"),
      tr("Examines every plugin again, which can take minutes, while you go on "
         "working."),
      {}, [this] { browser_.scan({.retryFailed = true, .everything = true}); });
  add("plugins.cancelScan", tr("Stop Looking for Plugins"),
      tr("Ends the scan that is running and keeps what it has found."), {},
      [this] { browser_.cancelScan(); });
}

void Shell::refreshMixerCommands() {
  const model::Track *track = selection_.selected();
  const bool strip = track != nullptr;
  const bool notMaster = strip && track->kind != model::TrackKind::Master;
  commands_.setName(QStringLiteral("view.mixer"), workspace_.mixerInSight()
                                                      ? tr("Hide Mixer")
                                                      : tr("Show Mixer"));
  for (const char *id : {
           "track.delete",
           "track.mute",
           "track.solo",
           "track.soloAdd",
           "track.panLeft",
           "track.panRight",
       }) {
    commands_.setEnabled(QString::fromLatin1(id), notMaster);
  }
  for (const char *id : {"track.volumeUp", "track.volumeDown"}) {
    commands_.setEnabled(QString::fromLatin1(id), strip);
  }
  const bool muted = strip && track->mixer.mute;
  commands_.setName(QStringLiteral("track.mute"),
                    muted ? tr("Unmute Track") : tr("Mute Track"));
  commands_.setEnabled(QStringLiteral("mixer.clearOvers"), mixer_.anyOver());
}

void Shell::refreshDeviceCommands() {
  const int row = devices_.currentRow();
  const auto [track, device] =
      model::findDevice(document_.project(), devices_.current());
  // Nothing changes a device that is out of sight.
  const bool shown = device != nullptr && workspace_.chainInSight();
  const bool effect = shown && device->role == model::DeviceRole::AudioEffect;
  commands_.setName(QStringLiteral("devices.browse"),
                    workspace_.browserInSight() ? tr("Hide Device Browser")
                                                : tr("Show Device Browser"));
  commands_.setEnabled(QStringLiteral("device.bypass"), shown);
  commands_.setName(QStringLiteral("device.bypass"),
                    device != nullptr && device->bypassed
                        ? tr("Turn On Device")
                        : tr("Bypass Device"));
  const int first =
      effect && track->devices.front().role == model::DeviceRole::Instrument
          ? 1
          : 0;
  commands_.setEnabled(QStringLiteral("device.moveLeft"),
                       effect && row > first);
  commands_.setEnabled(QStringLiteral("device.moveRight"),
                       effect && row < devices_.count() - 1);
  commands_.setEnabled(QStringLiteral("device.editor"),
                       shown && devices_
                                    .data(devices_.index(row),
                                          DeviceChainController::HasEditorRole)
                                    .toBool());
  for (const char *id :
       {"device.moveToPreviousTrack", "device.copyToPreviousTrack"}) {
    commands_.setEnabled(QString::fromLatin1(id),
                         shown && !devices_.targetBeside(row, -1).isEmpty());
  }
  for (const char *id : {"device.moveToNextTrack", "device.copyToNextTrack"}) {
    commands_.setEnabled(QString::fromLatin1(id),
                         shown && !devices_.targetBeside(row, 1).isEmpty());
  }
  const bool canScan = browser_.canScan() && !browser_.scanning();
  commands_.setEnabled(QStringLiteral("plugins.scan"), canScan);
  commands_.setEnabled(QStringLiteral("plugins.rescan"), canScan);
  commands_.setEnabled(QStringLiteral("plugins.retryFailed"),
                       canScan && browser_.failedCount() > 0);
  commands_.setEnabled(QStringLiteral("plugins.cancelScan"),
                       browser_.scanning());
}

} // namespace lina::ui
