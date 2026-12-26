// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/shell.hpp"

#include "lina/model/command.hpp"

#include <QKeySequence>

#include <algorithm>
#include <chrono>

namespace lina::ui {

namespace {

QList<QKeySequence> keys(std::initializer_list<QKeyCombination> combinations) {
  QList<QKeySequence> result;
  for (const QKeyCombination combination : combinations) {
    result.append(QKeySequence(combination));
  }
  return result;
}

} // namespace

Shell::Shell(bridge::Playback &playback, format::FileSystem &files,
             const QString &writtenBy, const QString &preferencesFile,
             OverviewSource *overviews, QObject *parent)
    : QObject(parent), preferences_(preferencesFile),
      document_(playback, files, writtenBy), transport_(document_, playback),
      palette_(commands_), tracks_(document_),
      ownOverviews_(overviews == nullptr
                        ? std::make_unique<MediaOverviewSource>(files)
                        : nullptr),
      waveforms_(document_, overviews == nullptr ? *ownOverviews_ : *overviews),
      automation_(document_, transport_, playback),
      exporter_(
          document_, automation_, playback, files,
          [] { return std::chrono::steady_clock::now().time_since_epoch(); }),
      arrangement_(document_, transport_, automation_, appearance_),
      session_(document_, transport_, playback, appearance_),
      editor_(document_, appearance_), selection_(document_),
      parameters_(document_, playback),
      controls_(document_, parameters_, automation_),
      mixer_(document_, playback),
      devices_(document_, selection_, parameters_, playback),
      builtIns_(playback) {
  browser_.addSource(builtIns_);
  transport_.usePreferences(preferences_);
  connectViews();
  connectMixer();
  registerCommands();
  registerMixerCommands();
  registerDeviceCommands();
  registerAutomationCommands();
  markRepeating();

  for (const auto signal : {
           &DocumentController::historyChanged,
           &DocumentController::locationChanged,
           &DocumentController::modifiedChanged,
       }) {
    connect(&document_, signal, this, &Shell::refreshCommands);
  }
  connect(&document_, &DocumentController::locationChanged, this,
          &Shell::windowTitleChanged);
  connect(&document_, &DocumentController::modifiedChanged, this,
          &Shell::windowTitleChanged);
  connect(&transport_, &TransportController::tempoDraggingChanged, this,
          &Shell::refreshCommands);
  connect(&workspace_, &Workspace::dividerDraggingChanged, this,
          &Shell::refreshCommands);
  connect(&workspace_, &Workspace::viewsChanged, this, &Shell::refreshCommands);
  for (const auto signal : {
           &SessionController::draggingChanged,
           &SessionController::selectionChanged,
           &SessionController::stateChanged,
       }) {
    connect(&session_, signal, this, &Shell::refreshCommands);
  }
  connect(&workspace_, &Workspace::focusedPaneChanged, this,
          &Shell::refreshCommands);
  connect(&document_, &DocumentController::projectChanged, this,
          &Shell::refreshCommands);
  for (const auto signal : {
           &ArrangementController::draggingChanged,
           &ArrangementController::selectionChanged,
           &ArrangementController::followChanged,
           &ArrangementController::snapChanged,
       }) {
    connect(&arrangement_, signal, this, &Shell::refreshCommands);
  }
  for (const auto signal : {
           &AutomationLanes::lanesChanged,
           &AutomationLanes::selectionChanged,
       }) {
    connect(arrangement_.lanes(), signal, this, &Shell::refreshCommands);
  }
  connect(&automation_, &AutomationController::overridesChanged, this,
          &Shell::refreshCommands);
  connect(&appearance_, &Appearance::scaleChanged, this,
          &Shell::refreshCommands);
  connect(&appearance_, &Appearance::modeChanged, this,
          &Shell::refreshCommands);
  connect(document_.prompt(), &Prompt::changed, this, &Shell::suspendCommands);
  connect(&exporter_, &ExportController::stateChanged, this,
          &Shell::suspendCommands);

  // The view that has the keys is saved with the project, and comes back
  // with it.
  // What the window shows is saved beside the document, and comes back
  // with it: the view that has the keys, the arrangement's zoom and scroll,
  // and the start marker.
  document_.setViewSource([this](format::ViewState state) {
    state.view = workspace_.focusedPane() == Workspace::Pane::Session
                     ? format::MainView::Session
                     : format::MainView::Arrangement;
    state.arrangementZoom = arrangement_.scale().pixelsPerQuarter() /
                            TimeScale{}.pixelsPerQuarter();
    state.arrangementScroll = arrangement_.scale().positionAt(0.0);
    state.startMarker = transport_.startMarker();
    return state;
  });
  connect(&document_, &DocumentController::viewStateLoaded, this, [this] {
    const format::ViewState &state = document_.viewState();
    workspace_.setFocusedPane(state.view == format::MainView::Session
                                  ? Workspace::Pane::Session
                                  : Workspace::Pane::Arrangement);
    arrangement_.restoreView(state.arrangementZoom, state.arrangementScroll);
    transport_.setStartMarker(state.startMarker);
  });

  refreshCommands();
}

QString Shell::windowTitle() const {
  const QString title = tr("%1 – LINA").arg(document_.title());
  return document_.modified() ? QStringLiteral("*") + title : title;
}

bool Shell::run(const QString &id) { return commands_.trigger(id); }

void Shell::suspendCommands() {
  commands_.setSuspended(document_.prompt()->active() || exporter_.isOpen());
}

void Shell::requestClose() {
  if (!exporter_.running()) {
    document_.requestQuit();
    return;
  }
  if (document_.prompt()->active()) {
    return;
  }
  document_.prompt()->ask(
      tr("Stop the export?"), tr("The arrangement is still being exported."),
      {tr("Go On Exporting"), tr("Stop and Close")}, 0, [this](int choice) {
        if (choice == 1) {
          exporter_.close();
          document_.requestQuit();
        }
      });
}

bool Shell::sessionHasKeys() const {
  return workspace_.focusedPane() == Workspace::Pane::Session;
}

void Shell::deleteSelection() {
  if (sessionHasKeys()) {
    session_.deleteSelection();
  } else if (editorHasKeys()) {
    editor_.deleteSelection();
  } else if (devicesHaveKeys()) {
    devices_.remove(devices_.currentRow());
  } else {
    arrangement_.deleteSelection();
  }
}

void Shell::duplicateSelection() {
  if (sessionHasKeys()) {
    session_.duplicateSelection();
  } else if (editorHasKeys()) {
    editor_.duplicateSelection();
  } else if (devicesHaveKeys()) {
    devices_.duplicate(devices_.currentRow());
  } else {
    arrangement_.duplicateSelection();
  }
}

void Shell::selectAll() {
  if (sessionHasKeys()) {
    session_.selectAll();
  } else if (editorHasKeys()) {
    editor_.selectAll();
  } else {
    arrangement_.selectAll();
  }
}

void Shell::nudge(int steps) {
  if (sessionHasKeys()) {
    session_.moveSelection(steps, 0);
  } else if (editorHasKeys()) {
    editor_.nudge(steps);
  } else if (devicesHaveKeys()) {
    devices_.stepCurrent(steps);
  } else {
    arrangement_.nudge(steps);
  }
}

void Shell::upOrDown(int scenes, int semitones) {
  if (sessionHasKeys()) {
    session_.moveSelection(0, scenes);
  } else {
    editor_.transpose(semitones);
  }
}

void Shell::editorOrArrangement(void (ClipEditorController::*editor)(),
                                void (ArrangementController::*arrangement)()) {
  if (editorHasKeys()) {
    (editor_.*editor)();
  } else {
    (arrangement_.*arrangement)();
  }
}

bool Shell::editorHasKeys() const {
  return workspace_.focusedPane() == Workspace::Pane::Clip &&
         workspace_.detail() == Workspace::Detail::ClipEditor;
}

bool Shell::devicesHaveKeys() const {
  return workspace_.focusedPane() == Workspace::Pane::Clip &&
         workspace_.detail() == Workspace::Detail::DeviceChain;
}

void Shell::connectViews() {
  // Selecting one clip shows it in the clip editor (doc 05, "Editing in the
  // session", rule 5); opening one also shows the editor and gives it the
  // keys.
  connect(&arrangement_, &ArrangementController::selectionChanged, this,
          [this] {
            if (arrangement_.selectedCount() == 1) {
              showClip(arrangement_.selection().front());
            }
          });
  connect(&session_, &SessionController::selectionChanged, this, [this] {
    const auto clips = session_.selectedClips();
    if (clips.size() == 1) {
      showClip(clips.front());
    }
    // A slot belongs to a track even when it is empty.
    if (!session_.selection().empty()) {
      const model::SlotLocation found =
          model::findSlot(document_.project(), session_.selection().front());
      if (found.track != nullptr) {
        selection_.select(found.track->id);
      }
    }
  });
  const auto open = [this](model::ClipId clip) {
    showClip(clip);
    workspace_.setFocusedPane(Workspace::Pane::Clip);
  };
  connect(&arrangement_, &ArrangementController::clipOpened, this, open);
  connect(&session_, &SessionController::clipOpened, this, open);
  for (const auto signal : {
           &ClipEditorController::draggingChanged,
           &ClipEditorController::selectionChanged,
           &ClipEditorController::clipChanged,
           &ClipEditorController::snapChanged,
       }) {
    connect(&editor_, signal, this, &Shell::refreshCommands);
  }
  connect(&workspace_, &Workspace::clipVisibleChanged, this,
          &Shell::refreshCommands);
}

void Shell::addTrack(model::TrackKind kind, const QString &name) {
  const auto &tracks = document_.project().tracks;
  const auto sameKind = std::ranges::count_if(
      tracks, [kind](const model::Track &track) { return track.kind == kind; });
  const QString trackName = kind == model::TrackKind::Midi
                                ? tr("MIDI %1").arg(sameKind + 1)
                                : tr("Audio %1").arg(sameKind + 1);
  document_.perform(name, model::AddTrack{
                              .kind = kind,
                              .name = trackName.toStdString(),
                              .index = tracks.size(),
                          });
}

void Shell::registerCommands() {
  const auto ctrl = Qt::ControlModifier;
  const auto shift = Qt::ShiftModifier;

  commands_.add({
      .id = QStringLiteral("app.commands"),
      .name = tr("Show Command List"),
      .description = tr("Lists every command with its shortcut; type to find "
                        "one and press Enter to run it."),
      .shortcuts = keys({ctrl | Qt::Key_K}),
      .action = [this] { Q_EMIT commandListRequested(); },
  });

  // --- Project ---
  commands_.add({
      .id = QStringLiteral("project.new"),
      .name = tr("New Project"),
      .description = tr("Starts an empty project, after offering to save "
                        "this one."),
      .shortcuts = keys({ctrl | Qt::Key_N}),
      .action = [this] { document_.requestNew(); },
  });
  commands_.add({
      .id = QStringLiteral("project.open"),
      .name = tr("Open Project…"),
      .description = tr("Opens a project folder, after offering to save this "
                        "project."),
      .shortcuts = keys({ctrl | Qt::Key_O}),
      .action = [this] { document_.requestOpen(); },
  });
  commands_.add({
      .id = QStringLiteral("project.save"),
      .name = tr("Save Project"),
      .description = tr("Saves the project into its folder, keeping the "
                        "previous version as a backup."),
      .shortcuts = keys({ctrl | Qt::Key_S}),
      .action = [this] { document_.save(); },
  });
  commands_.add({
      .id = QStringLiteral("project.saveAs"),
      .name = tr("Save Project As…"),
      .description = tr("Saves the project into a new, empty folder and "
                        "goes on working there."),
      .shortcuts = keys({ctrl | shift | Qt::Key_S}),
      .action = [this] { document_.requestSaveAs(); },
  });
  commands_.add({
      .id = QStringLiteral("project.export"),
      .name = tr("Export Audio…"),
      .description = tr("Writes the arrangement or the loop range to a WAV or "
                        "FLAC file."),
      .shortcuts = keys({ctrl | Qt::Key_E}),
      .action = [this] { exporter_.show(); },
  });
  commands_.add({
      .id = QStringLiteral("app.quit"),
      .name = tr("Quit"),
      .description = tr("Closes LINA, after offering to save the project."),
      .shortcuts = keys({ctrl | Qt::Key_Q}),
      .action = [this] { document_.requestQuit(); },
  });

  // --- Editing ---
  commands_.add({
      .id = QStringLiteral("edit.undo"),
      .name = document_.undoText(),
      .description = tr("Takes back the last change to the project."),
      .shortcuts = keys({ctrl | Qt::Key_Z}),
      .action = [this] { document_.undo(); },
  });
  commands_.add({
      .id = QStringLiteral("edit.redo"),
      .name = document_.redoText(),
      .description = tr("Makes the last change that was taken back again."),
      .shortcuts = keys({ctrl | shift | Qt::Key_Z, ctrl | Qt::Key_Y}),
      .action = [this] { document_.redo(); },
  });
  commands_.add({
      .id = QStringLiteral("edit.cancelDrag"),
      .name = tr("Cancel Drag"),
      .description = tr("Puts back what the drag going on has moved, as if it "
                        "had not started."),
      .shortcuts = keys({QKeyCombination(Qt::Key_Escape)}),
      .action =
          [this] {
            transport_.cancelTempoDrag();
            workspace_.cancelDividerDrag();
            arrangement_.cancelDrag();
            session_.cancelDrag();
            editor_.cancelDrag();
            controls_.cancelDrag();
            devices_.cancelMove();
          },
  });
  commands_.add({
      .id = QStringLiteral("edit.delete"),
      .name = tr("Delete"),
      .description = tr("Deletes what is selected in the view that has the "
                        "keys."),
      .shortcuts = keys({
          QKeyCombination(Qt::Key_Delete),
          QKeyCombination(Qt::Key_Backspace),
      }),
      .action = [this] { deleteSelection(); },
  });
  commands_.add({
      .id = QStringLiteral("edit.duplicate"),
      .name = tr("Duplicate"),
      .description = tr("Copies what is selected to just after it."),
      .shortcuts = keys({ctrl | Qt::Key_D}),
      .action = [this] { duplicateSelection(); },
  });
  commands_.add({
      .id = QStringLiteral("edit.selectAll"),
      .name = tr("Select All"),
      .description = tr("Selects everything in the view that has the keys."),
      .shortcuts = keys({ctrl | Qt::Key_A}),
      .action = [this] { selectAll(); },
  });
  commands_.add({
      .id = QStringLiteral("edit.moveEarlier"),
      .name = tr("Move Earlier"),
      .description = tr("Moves what is selected one snap step earlier."),
      .shortcuts = keys({QKeyCombination(Qt::Key_Left)}),
      .action = [this] { nudge(-1); },
  });
  commands_.add({
      .id = QStringLiteral("edit.moveLater"),
      .name = tr("Move Later"),
      .description = tr("Moves what is selected one snap step later."),
      .shortcuts = keys({QKeyCombination(Qt::Key_Right)}),
      .action = [this] { nudge(1); },
  });
  commands_.add({
      .id = QStringLiteral("edit.snapFollowZoom"),
      .name = tr("Snap Following the Zoom"),
      .description = tr("Makes drags snap to a grid that gets finer as you "
                        "zoom in."),
      .shortcuts = {},
      .action =
          [this] {
            editorOrArrangement(&ClipEditorController::snapFollowZoom,
                                &ArrangementController::snapFollowZoom);
          },
  });
  commands_.add({
      .id = QStringLiteral("edit.snapOff"),
      .name = tr("Turn Snap Off"),
      .description = tr("Lets drags go anywhere, off the grid."),
      .shortcuts = {},
      .action =
          [this] {
            editorOrArrangement(&ClipEditorController::snapOff,
                                &ArrangementController::snapOff);
          },
  });
  commands_.add({
      .id = QStringLiteral("edit.snapFiner"),
      .name = tr("Finer Snap"),
      .description = tr("Fixes the snap at the next shorter note value."),
      .shortcuts = {},
      .action =
          [this] {
            editorOrArrangement(&ClipEditorController::snapFiner,
                                &ArrangementController::snapFiner);
          },
  });
  commands_.add({
      .id = QStringLiteral("edit.snapCoarser"),
      .name = tr("Coarser Snap"),
      .description = tr("Fixes the snap at the next longer note value."),
      .shortcuts = {},
      .action =
          [this] {
            editorOrArrangement(&ClipEditorController::snapCoarser,
                                &ArrangementController::snapCoarser);
          },
  });
  commands_.add({
      .id = QStringLiteral("track.addAudio"),
      .name = tr("Add Audio Track"),
      .description = tr("Adds a track for audio clips at the end of the "
                        "track list."),
      .shortcuts = keys({ctrl | Qt::Key_T}),
      .action =
          [this] { addTrack(model::TrackKind::Audio, tr("Add Audio Track")); },
  });
  commands_.add({
      .id = QStringLiteral("track.addMidi"),
      .name = tr("Add MIDI Track"),
      .description = tr("Adds a track for MIDI clips at the end of the "
                        "track list."),
      .shortcuts = keys({ctrl | shift | Qt::Key_T}),
      .action =
          [this] { addTrack(model::TrackKind::Midi, tr("Add MIDI Track")); },
  });

  // --- Notes ---
  commands_.add({
      .id = QStringLiteral("notes.up"),
      .name = tr("Transpose Up"),
      .description = tr("Moves the selected notes up a semitone."),
      .shortcuts = keys({QKeyCombination(Qt::Key_Up)}),
      .action = [this] { upOrDown(-1, 1); },
  });
  commands_.add({
      .id = QStringLiteral("notes.down"),
      .name = tr("Transpose Down"),
      .description = tr("Moves the selected notes down a semitone."),
      .shortcuts = keys({QKeyCombination(Qt::Key_Down)}),
      .action = [this] { upOrDown(1, -1); },
  });
  commands_.add({
      .id = QStringLiteral("notes.octaveUp"),
      .name = tr("Transpose Up an Octave"),
      .description = tr("Moves the selected notes up twelve semitones."),
      .shortcuts = keys({shift | Qt::Key_Up}),
      .action = [this] { editor_.transpose(12); },
  });
  commands_.add({
      .id = QStringLiteral("notes.octaveDown"),
      .name = tr("Transpose Down an Octave"),
      .description = tr("Moves the selected notes down twelve semitones."),
      .shortcuts = keys({shift | Qt::Key_Down}),
      .action = [this] { editor_.transpose(-12); },
  });
  commands_.add({
      .id = QStringLiteral("notes.quantise"),
      .name = tr("Quantise Notes"),
      .description = tr("Moves the start of each selected note, or of every "
                        "note, to the nearest line of the snap grid."),
      .shortcuts = {},
      .action = [this] { editor_.quantise(); },
  });

  // --- Session ---
  commands_.add({
      .id = QStringLiteral("session.launch"),
      .name = tr("Launch Selection"),
      .description = tr("Launches the selected scene, and selects the next "
                        "one, or the selected clip."),
      .shortcuts = keys(
          {QKeyCombination(Qt::Key_Return), QKeyCombination(Qt::Key_Enter)}),
      .action = [this] { session_.launchSelection(); },
  });
  commands_.add({
      .id = QStringLiteral("session.stop"),
      .name = tr("Stop Selected Tracks"),
      .description = tr("Stops the clips playing on the tracks of the "
                        "selected slots, at the next launch boundary."),
      .shortcuts = {},
      .action = [this] { session_.stopSelection(); },
  });
  commands_.add({
      .id = QStringLiteral("session.stopAll"),
      .name = tr("Stop All Clips"),
      .description = tr("Stops every playing clip at the next launch "
                        "boundary, and forgets which were playing."),
      .shortcuts = {},
      .action = [this] { session_.stopAllClips(); },
  });
  commands_.add({
      .id = QStringLiteral("session.backToArrangement"),
      .name = tr("Back to Arrangement"),
      .description = tr("Lets every track the session took over play the "
                        "arrangement again, from the playhead."),
      .shortcuts = {},
      .action = [this] { session_.backToArrangement(-1); },
  });
  commands_.add({
      .id = QStringLiteral("session.addScene"),
      .name = tr("Add Scene"),
      .description = tr("Adds a row of empty slots after the selected scene, "
                        "or at the end."),
      .shortcuts = {},
      .action = [this] { session_.addScene(); },
  });
  commands_.add({
      .id = QStringLiteral("session.deleteScene"),
      .name = tr("Delete Scene"),
      .description = tr("Deletes the selected scene with the clips in its "
                        "slots."),
      .shortcuts = {},
      .action = [this] { session_.deleteScene(); },
  });
  commands_.add({
      .id = QStringLiteral("session.newMidiClip"),
      .name = tr("New MIDI Clip"),
      .description = tr("Makes an empty MIDI clip in each selected empty slot "
                        "of a MIDI track."),
      .shortcuts = {},
      .action = [this] { session_.newMidiClip(); },
  });

  // --- Transport ---
  commands_.add({
      .id = QStringLiteral("transport.toggle"),
      .name = tr("Play or Stop"),
      .description = tr("Stops while playing; while stopped, plays from the "
                        "start marker."),
      .shortcuts = keys({QKeyCombination(Qt::Key_Space)}),
      .action = [this] { transport_.togglePlayback(); },
  });
  commands_.add({
      .id = QStringLiteral("transport.play"),
      .name = tr("Play from Start Marker"),
      .description = tr("Starts playing from the start marker."),
      .shortcuts = {},
      .action = [this] { transport_.play(); },
  });
  commands_.add({
      .id = QStringLiteral("transport.continue"),
      .name = tr("Continue from Playhead"),
      .description = tr("Starts playing from where the playhead stopped."),
      .shortcuts = keys({shift | Qt::Key_Space}),
      .action = [this] { transport_.continuePlayback(); },
  });
  commands_.add({
      .id = QStringLiteral("transport.stop"),
      .name = tr("Stop"),
      .description = tr("Stops playing and leaves the playhead where it is; "
                        "while stopped, returns it to the start marker."),
      .shortcuts = {},
      .action = [this] { transport_.stop(); },
  });
  commands_.add({
      .id = QStringLiteral("transport.tempo"),
      .name = tr("Set Tempo…"),
      .description = tr("Moves the keys to the tempo field to type a new "
                        "tempo."),
      .shortcuts = {},
      .action = [this] { Q_EMIT tempoEntryRequested(); },
  });

  // --- Views ---
  commands_.add({
      .id = QStringLiteral("view.nextPane"),
      .name = tr("Next Pane"),
      .description = tr("Gives the keys to the next view."),
      .shortcuts = keys({QKeyCombination(Qt::Key_F6)}),
      .action = [this] { workspace_.focusNextPane(); },
  });
  commands_.add({
      .id = QStringLiteral("view.previousPane"),
      .name = tr("Previous Pane"),
      .description = tr("Gives the keys to the previous view."),
      .shortcuts = keys({shift | Qt::Key_F6}),
      .action = [this] { workspace_.focusPreviousPane(); },
  });
  commands_.add({
      .id = QStringLiteral("view.session"),
      .name = tr("Go to Session"),
      .description = tr("Gives the keys to the session, showing it if it is "
                        "hidden."),
      .shortcuts = keys({ctrl | Qt::Key_1}),
      .action = [this] { workspace_.setFocusedPane(Workspace::Pane::Session); },
  });
  commands_.add({
      .id = QStringLiteral("view.arrangement"),
      .name = tr("Go to Arrangement"),
      .description = tr("Gives the keys to the arrangement, showing it if "
                        "it is hidden."),
      .shortcuts = keys({ctrl | Qt::Key_2}),
      .action =
          [this] { workspace_.setFocusedPane(Workspace::Pane::Arrangement); },
  });
  commands_.add({
      .id = QStringLiteral("view.clip"),
      .name = tr("Go to Clip Editor"),
      .description = tr("Shows the clip editor below the views and gives it "
                        "the keys."),
      .shortcuts = keys({ctrl | Qt::Key_3}),
      .action =
          [this] {
            workspace_.setDetail(Workspace::Detail::ClipEditor);
            workspace_.setFocusedPane(Workspace::Pane::Clip);
          },
  });
  commands_.add({
      .id = QStringLiteral("view.hideClip"),
      .name = tr("Hide Clip Editor"),
      .description = tr("Gives the room of the clip editor back to the "
                        "views."),
      .shortcuts = {},
      .action = [this] { workspace_.setClipVisible(false); },
  });
  commands_.add({
      .id = QStringLiteral("view.both"),
      .name = tr("Show Session and Arrangement"),
      .description = tr("Shows both views, one above the other."),
      .shortcuts = {},
      .action = [this] { workspace_.setViews(Workspace::Views::Both); },
  });
  commands_.add({
      .id = QStringLiteral("view.sessionOnly"),
      .name = tr("Show Session Only"),
      .description = tr("Lets the session use the whole area."),
      .shortcuts = {},
      .action = [this] { workspace_.setViews(Workspace::Views::SessionOnly); },
  });
  commands_.add({
      .id = QStringLiteral("view.arrangementOnly"),
      .name = tr("Show Arrangement Only"),
      .description = tr("Lets the arrangement use the whole area."),
      .shortcuts = {},
      .action =
          [this] { workspace_.setViews(Workspace::Views::ArrangementOnly); },
  });
  commands_.add({
      .id = QStringLiteral("view.dividerUp"),
      .name = tr("Give Arrangement More Room"),
      .description = tr("Moves the divider between the views up."),
      .shortcuts = {},
      .action = [this] { workspace_.moveDivider(-1); },
  });
  commands_.add({
      .id = QStringLiteral("view.dividerDown"),
      .name = tr("Give Session More Room"),
      .description = tr("Moves the divider between the views down."),
      .shortcuts = {},
      .action = [this] { workspace_.moveDivider(1); },
  });

  commands_.add({
      .id = QStringLiteral("view.zoomIn"),
      .name = tr("Zoom In"),
      .description = tr("Shows less time, larger."),
      .shortcuts =
          keys({QKeyCombination(Qt::Key_Equal), QKeyCombination(Qt::Key_Plus)}),
      .action =
          [this] {
            editorOrArrangement(&ClipEditorController::zoomIn,
                                &ArrangementController::zoomIn);
          },
  });
  commands_.add({
      .id = QStringLiteral("view.zoomOut"),
      .name = tr("Zoom Out"),
      .description = tr("Shows more time, smaller."),
      .shortcuts = keys({QKeyCombination(Qt::Key_Minus)}),
      .action =
          [this] {
            editorOrArrangement(&ClipEditorController::zoomOut,
                                &ArrangementController::zoomOut);
          },
  });
  commands_.add({
      .id = QStringLiteral("view.followPlayhead"),
      .name = tr("Follow Playhead"),
      .description = tr("Keeps the playhead in sight while playing; a scroll "
                        "by hand pauses this until playback starts again."),
      .shortcuts = {},
      .action =
          [this] {
            arrangement_.setFollowPlayhead(!arrangement_.followPlayhead());
          },
  });
  commands_.add({
      .id = QStringLiteral("view.tallerTracks"),
      .name = tr("Taller Tracks"),
      .description = tr("Makes the arrangement's tracks taller."),
      .shortcuts = {},
      .action = [this] { arrangement_.tallerTracks(); },
  });
  commands_.add({
      .id = QStringLiteral("view.shorterTracks"),
      .name = tr("Shorter Tracks"),
      .description = tr("Makes the arrangement's tracks shorter."),
      .shortcuts = {},
      .action = [this] { arrangement_.shorterTracks(); },
  });

  // --- Appearance ---
  commands_.add({
      .id = QStringLiteral("view.larger"),
      .name = tr("Make Everything Larger"),
      .description = tr("Makes text and controls larger."),
      .shortcuts = keys({ctrl | Qt::Key_Plus, ctrl | Qt::Key_Equal}),
      .action = [this] { appearance_.larger(); },
  });
  commands_.add({
      .id = QStringLiteral("view.smaller"),
      .name = tr("Make Everything Smaller"),
      .description = tr("Makes text and controls smaller."),
      .shortcuts = keys({ctrl | Qt::Key_Minus}),
      .action = [this] { appearance_.smaller(); },
  });
  commands_.add({
      .id = QStringLiteral("view.actualSize"),
      .name = tr("Usual Size"),
      .description = tr("Shows text and controls at the desktop's own size."),
      .shortcuts = keys({ctrl | Qt::Key_0}),
      .action = [this] { appearance_.resetScale(); },
  });
  commands_.add({
      .id = QStringLiteral("view.followDesktop"),
      .name = tr("Appearance: Follow the Desktop"),
      .description = tr("Uses light or dark colours as the desktop does."),
      .shortcuts = {},
      .action =
          [this] { appearance_.setMode(Appearance::Mode::FollowDesktop); },
  });
  commands_.add({
      .id = QStringLiteral("view.light"),
      .name = tr("Appearance: Light"),
      .description = tr("Uses light colours whatever the desktop does."),
      .shortcuts = {},
      .action = [this] { appearance_.setMode(Appearance::Mode::Light); },
  });
  commands_.add({
      .id = QStringLiteral("view.dark"),
      .name = tr("Appearance: Dark"),
      .description = tr("Uses dark colours whatever the desktop does."),
      .shortcuts = {},
      .action = [this] { appearance_.setMode(Appearance::Mode::Dark); },
  });
}

void Shell::registerAutomationCommands() {
  commands_.add({
      .id = QStringLiteral("automation.lanes"),
      .name = tr("Show Automation Lanes"),
      .description = tr("Shows the automation of every track in lanes under "
                        "it, or hides them all."),
      .shortcuts = keys({Qt::ControlModifier | Qt::Key_L}),
      .action = [this] { arrangement_.lanes()->toggleAll(); },
  });
  commands_.add({
      .id = QStringLiteral("automation.reenableAll"),
      .name = tr("Re-enable Automation"),
      .description = tr("Lets every control that was moved by hand follow "
                        "its automation again."),
      .shortcuts = {},
      .action = [this] { automation_.reenableAll(); },
  });
}

void Shell::markRepeating() {
  for (const char *id : {
           "edit.moveEarlier",
           "edit.moveLater",
           "notes.up",
           "notes.down",
           "notes.octaveUp",
           "notes.octaveDown",
           "view.zoomIn",
           "view.zoomOut",
       }) {
    commands_.setRepeats(QString::fromLatin1(id), true);
  }
}

void Shell::refreshAutomationCommands() {
  commands_.setEnabled(QStringLiteral("automation.lanes"),
                       !document_.project().tracks.empty());
  commands_.setName(QStringLiteral("automation.lanes"),
                    arrangement_.lanes()->anyShown()
                        ? tr("Hide Automation Lanes")
                        : tr("Show Automation Lanes"));
  commands_.setEnabled(QStringLiteral("automation.reenableAll"),
                       automation_.overriddenCount() > 0);
}

void Shell::refreshCommands() {
  commands_.setName(QStringLiteral("edit.undo"), document_.undoText());
  commands_.setName(QStringLiteral("edit.redo"), document_.redoText());
  commands_.setEnabled(QStringLiteral("edit.undo"), document_.canUndo());
  commands_.setEnabled(QStringLiteral("edit.redo"), document_.canRedo());

  // The transport commands stay enabled without an output: playing then
  // says why it cannot (TransportController::play).
  const bool session = sessionHasKeys();
  const bool editor = editorHasKeys();
  const bool devices = devicesHaveKeys();
  bool selected = arrangement_.hasSelection();
  if (session) {
    selected = !session_.selectedClips().empty();
  } else if (editor) {
    selected = editor_.selectedCount() > 0;
  } else if (devices) {
    selected = devices_.currentRow() >= 0;
  }
  for (const char *id : {"edit.delete", "edit.duplicate"}) {
    commands_.setEnabled(QString::fromLatin1(id), selected);
  }
  // In the session the arrow keys move the slot selection (doc 12,
  // principle 5), and their commands are named for it.
  const bool grid = session && session_.sceneCount() > 0 &&
                    !document_.project().tracks.empty();
  for (const char *id : {"edit.moveEarlier", "edit.moveLater"}) {
    commands_.setEnabled(QString::fromLatin1(id), session ? grid : selected);
  }
  for (const char *id : {"notes.up", "notes.down"}) {
    commands_.setEnabled(QString::fromLatin1(id),
                         session ? grid
                                 : editor && editor_.selectedCount() > 0);
  }
  for (const char *id : {"notes.octaveUp", "notes.octaveDown"}) {
    commands_.setEnabled(QString::fromLatin1(id),
                         editor && editor_.selectedCount() > 0);
  }
  QString earlier = tr("Move Earlier");
  QString later = tr("Move Later");
  if (session) {
    earlier = tr("Select Slot to the Left");
    later = tr("Select Slot to the Right");
  } else if (devices) {
    earlier = tr("Select Previous Device");
    later = tr("Select Next Device");
  }
  commands_.setName(QStringLiteral("edit.moveEarlier"), earlier);
  commands_.setName(QStringLiteral("edit.moveLater"), later);
  commands_.setName(QStringLiteral("notes.up"),
                    session ? tr("Select Slot Above") : tr("Transpose Up"));
  commands_.setName(QStringLiteral("notes.down"),
                    session ? tr("Select Slot Below") : tr("Transpose Down"));
  commands_.setEnabled(QStringLiteral("notes.quantise"),
                       editor_.midi() && !editor_.notes().empty());
  commands_.setEnabled(QStringLiteral("view.hideClip"),
                       workspace_.clipVisible());
  commands_.setName(QStringLiteral("view.hideClip"),
                    workspace_.detail() == Workspace::Detail::ClipEditor
                        ? tr("Hide Clip Editor")
                        : tr("Hide Device Chain"));
  commands_.setEnabled(
      QStringLiteral("edit.cancelDrag"),
      transport_.tempoDragging() || workspace_.dividerDragging() ||
          arrangement_.dragging() || session_.dragging() ||
          editor_.dragging() || controls_.dragging() || devices_.dragging());
  commands_.setEnabled(
      QStringLiteral("session.launch"),
      session && (session_.sceneSelected() || session_.selectedCount() > 0));
  commands_.setEnabled(QStringLiteral("session.stop"),
                       session_.selectedCount() > 0);
  commands_.setEnabled(QStringLiteral("session.backToArrangement"),
                       session_.anySuspended());
  commands_.setEnabled(QStringLiteral("session.deleteScene"),
                       session_.sceneSelected());
  commands_.setEnabled(QStringLiteral("session.newMidiClip"),
                       session_.selectedCount() > 0);
  refreshAutomationCommands();
  commands_.setName(QStringLiteral("view.followPlayhead"),
                    arrangement_.followPlayhead()
                        ? tr("Stop Following Playhead")
                        : tr("Follow Playhead"));
  const Snap::Mode snap =
      editor ? editor_.snap().mode : arrangement_.snap().mode;
  commands_.setEnabled(QStringLiteral("edit.snapFollowZoom"),
                       snap != Snap::Mode::FollowZoom);
  commands_.setEnabled(QStringLiteral("edit.snapOff"), snap != Snap::Mode::Off);

  const bool both = workspace_.views() == Workspace::Views::Both;
  commands_.setEnabled(QStringLiteral("view.dividerUp"), both);
  commands_.setEnabled(QStringLiteral("view.dividerDown"), both);
  commands_.setEnabled(QStringLiteral("view.both"), !both);
  commands_.setEnabled(QStringLiteral("view.sessionOnly"),
                       workspace_.views() != Workspace::Views::SessionOnly);
  commands_.setEnabled(QStringLiteral("view.arrangementOnly"),
                       workspace_.views() != Workspace::Views::ArrangementOnly);

  commands_.setEnabled(QStringLiteral("view.larger"), appearance_.canGrow());
  commands_.setEnabled(QStringLiteral("view.smaller"), appearance_.canShrink());
  const auto mode = appearance_.mode();
  commands_.setEnabled(QStringLiteral("view.followDesktop"),
                       mode != Appearance::Mode::FollowDesktop);
  commands_.setEnabled(QStringLiteral("view.light"),
                       mode != Appearance::Mode::Light);
  commands_.setEnabled(QStringLiteral("view.dark"),
                       mode != Appearance::Mode::Dark);
  refreshMixerCommands();
  refreshDeviceCommands();
}

} // namespace lina::ui
