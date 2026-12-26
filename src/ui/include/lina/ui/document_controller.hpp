// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_DOCUMENT_CONTROLLER_HPP
#define LINA_UI_DOCUMENT_CONTROLLER_HPP

#include "lina/bridge/playback.hpp"
#include "lina/format/file_system.hpp"
#include "lina/format/project_folder.hpp"
#include "lina/format/view_state.hpp"
#include "lina/model/command.hpp"
#include "lina/model/document.hpp"
#include "lina/ui/prompt.hpp"

#include <QObject>
#include <QString>
#include <QUrl>
#include <QtQmlIntegration/qqmlintegration.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace lina::ui {

/// How a change of the document came about.
enum class ChangeKind : std::uint8_t {
  /// The user edits something.
  Edit,
  /// What a plugin holds already is taken into the document.
  Capture,
  Undo,
  Redo,
  /// A gesture is given up, and what it did taken back.
  Rollback,
};

struct ChangeSource {
  ChangeKind kind{ChangeKind::Edit};
  /// The undo step the change belongs to: the one made, taken back or done
  /// again. All changes of one gesture have the same.
  std::uint64_t step{0};
  /// Everything the step did before was taken back first
  /// (DocumentController::replaceGesture()).
  bool fromStart{false};
};

/// Owns the open project: the document, its undo history, its folder and
/// the folder's lock.
///
/// Every change goes through a command applied to the document
/// (docs/design/12-interaction-principles.md, principle 3). Each change set
/// the document returns is handed to the playback engine and then announced
/// with projectChanged(), in that order, so that thin models over the
/// document (TrackListModel) see every edit
/// (docs/design/13-architecture.md, "The interface", item 6).
///
/// Files: new, open, save and save as, through the project folder of the
/// format library. A project that is open elsewhere is reported and not
/// opened; a recovery copy is offered when there is one; a folder without
/// locks or one that cannot be written to is opened only if the user says
/// so. Questions go through `prompt`; reports that need no answer go to
/// `notice`. Nothing here opens a file dialog: when a folder is needed,
/// folderWanted() asks the interface for one, and the answer comes back
/// through folderChosen() or folderChoiceCancelled().
///
/// Saving, loading and the lock run on the main thread for now
/// (docs/design/13-architecture.md, "Open questions").
class DocumentController final : public QObject {
  Q_OBJECT
  QML_ELEMENT
  QML_UNCREATABLE("Created by the shell")
  Q_PROPERTY(QString title READ title NOTIFY locationChanged FINAL)
  Q_PROPERTY(QString folderPath READ folderPath NOTIFY locationChanged FINAL)
  Q_PROPERTY(bool readOnly READ readOnly NOTIFY locationChanged FINAL)
  Q_PROPERTY(bool modified READ modified NOTIFY modifiedChanged FINAL)
  Q_PROPERTY(bool canUndo READ canUndo NOTIFY historyChanged FINAL)
  Q_PROPERTY(bool canRedo READ canRedo NOTIFY historyChanged FINAL)
  Q_PROPERTY(QString undoText READ undoText NOTIFY historyChanged FINAL)
  Q_PROPERTY(QString redoText READ redoText NOTIFY historyChanged FINAL)
  Q_PROPERTY(lina::ui::Prompt *prompt READ prompt CONSTANT FINAL)
  Q_PROPERTY(QString notice READ notice NOTIFY noticeChanged FINAL)
  Q_PROPERTY(bool noticeIsError READ noticeIsError NOTIFY noticeChanged FINAL)

public:
  enum class FolderPurpose : std::uint8_t { Open, SaveAs };
  Q_ENUM(FolderPurpose)

  /// `writtenBy` names the application and its version ("LINA 0.0.1"): it
  /// goes into saved documents and the lock file. The playback engine and
  /// the file system must outlive the controller. Starts with an empty,
  /// untitled project, which the engine is given at once.
  DocumentController(bridge::Playback &playback, format::FileSystem &files,
                     QString writtenBy, QObject *parent = nullptr);
  ~DocumentController() override;

  DocumentController(const DocumentController &) = delete;
  DocumentController &operator=(const DocumentController &) = delete;
  DocumentController(DocumentController &&) = delete;
  DocumentController &operator=(DocumentController &&) = delete;

  [[nodiscard]] const model::Project &project() const {
    return document_.project();
  }

  // --- Editing ---

  /// Applies commands as one undo step named `name` (translated, shown as
  /// "Undo <name>"). On failure nothing changes and the notice says why.
  bool perform(const QString &name, std::span<const model::Command> commands);
  bool perform(const QString &name, const model::Command &command);

  /// A gesture that applies commands as it goes (a drag) and is one undo
  /// step at its end (principle 3). Each command reaches the engine and the
  /// models at once. Undo and redo wait until it ends.
  bool beginGesture(const QString &name);
  bool applyInGesture(const model::Command &command);
  void endGesture();
  /// Takes back everything the gesture applied (Escape during a drag).
  void cancelGesture();
  /// Works out a gesture's commands from the document as the gesture found
  /// it.
  using GestureComposer =
      std::function<std::vector<model::Command>(const model::Project &)>;
  /// During a gesture: takes back what it applied and applies what
  /// `compose` makes of the document as the gesture found it, so that each
  /// pointer move of a drag is worked out afresh from where the drag began.
  /// One change set reaches the engine and the models. When a command is
  /// refused, the gesture keeps what the last call that succeeded applied,
  /// and the result is false. Not to be mixed with applyInGesture() in one
  /// gesture.
  bool replaceGesture(const GestureComposer &compose);
  /// What the open gesture is called in undo and redo from its next
  /// replaceGesture() on, when it turns out to do something else (a drag of
  /// a clip that becomes a copy into the other view).
  void renameGesture(const QString &name) { gestureName_ = name; }
  /// What the open gesture has changed so far, from where it began.
  [[nodiscard]] const model::ChangeSet &gestureChanges() const {
    return gestureChanges_;
  }

  // --- Plugin state (docs/design/15-plugin-hosting.md, "Plugin state") ---
  //
  // A plugin's state reaches the document as a command: when the plugin
  // has reported changes of its own and then been quiet for pluginQuiet, as
  // one undo step per device named "Change <plugin>" (rule 2), so that a
  // burst of reports, as from turning a knob, is one step; before any edit
  // of the user's, undo or redo, at once; and on an explicit save, for every
  // device, as one step "Plugin state" (rule 4). The bytes go to the project
  // folder's state store; a device whose plugin gives what it already
  // refers to is left alone, and so is a device whose stored state the
  // plugin could not be given (doc 09, "Devices", 9). An untitled or
  // read-only project has nowhere to store state and pulls nothing until it
  // is saved into a folder.
  //
  // LINA's own automation changes a plugin's state all the time, and that is
  // no edit: a save passes over a device that nothing else is known to have
  // changed. The value a parameter has without its automation is the
  // document's, not the state's.
  //
  // A parameter the user moves in the plugin's own editor is stored as a
  // value too, in the same step, when it has automation or a stored value:
  // stored values apply over the state, and would undo the move on loading.

  static constexpr std::chrono::milliseconds pluginQuiet{500};

  /// Looks at what plugins have reported. `now` is a steady time; the
  /// application calls this from a timer on the main thread, tests with a
  /// time of their own.
  void pollPluginStates(std::chrono::nanoseconds now);

  /// Takes every pending change of a plugin's own now, each as its step.
  /// Edits, undo and redo do this first; a caller that copies a device
  /// from the document does it before reading the device.
  void flushPluginChanges();
  [[nodiscard]] bool inGesture() const { return document_.inTransaction(); }

  /// Refused, with nothing happening, while a gesture is going on.
  Q_INVOKABLE void undo();
  Q_INVOKABLE void redo();
  [[nodiscard]] bool canUndo() const;
  [[nodiscard]] bool canRedo() const;
  [[nodiscard]] QString undoText() const;
  [[nodiscard]] QString redoText() const;

  // --- The project and its folder ---

  [[nodiscard]] QString title() const;
  [[nodiscard]] QString folderPath() const;
  [[nodiscard]] bool readOnly() const;
  [[nodiscard]] bool modified() const;
  [[nodiscard]] std::optional<std::filesystem::path> folder() const;
  /// Where the project's relative media paths ("media/kick.wav") start: at
  /// its folder, or a temporary folder while it has none.
  [[nodiscard]] std::filesystem::path mediaBase() const;
  /// Whether `file` is, under whatever name, a media file the project uses,
  /// or one of the project folder's own files, or would be made among them:
  /// nothing but the project itself may write there.
  [[nodiscard]] bool keeps(const std::filesystem::path &file) const;

  /// Each of these first finishes a gesture that is going on, then offers to
  /// save unsaved changes. While a question waits they do nothing.
  Q_INVOKABLE void requestNew();
  Q_INVOKABLE void requestOpen();
  Q_INVOKABLE void requestQuit();

  /// Saves into the project's folder, or asks for one. A gesture that is
  /// going on is finished first and saved with the rest.
  Q_INVOKABLE bool save();
  Q_INVOKABLE void requestSaveAs();

  /// The answer to folderWanted().
  Q_INVOKABLE void folderChosen(const QUrl &folder);
  Q_INVOKABLE void folderChoiceCancelled();

  /// Opens the project in `root` without asking about unsaved changes:
  /// for the command line, and after requestOpen(). Does nothing while a
  /// question waits; says so when `root` is the project open already.
  void openFolder(const std::filesystem::path &root);
  /// Saves into `root`, which must be empty or not exist yet (its parent
  /// must), and makes it the project's folder.
  bool saveAsFolder(const std::filesystem::path &root);

  // --- View state and reports ---

  /// What the user was looking at, saved beside the document.
  [[nodiscard]] const format::ViewState &viewState() const {
    return viewState_;
  }
  /// Where the view state comes from when the project is saved: given the
  /// one loaded or saved last, it returns what the window shows now.
  void
  setViewSource(std::function<format::ViewState(format::ViewState)> source) {
    viewSource_ = std::move(source);
  }

  [[nodiscard]] Prompt *prompt() { return &prompt_; }
  [[nodiscard]] QString notice() const { return notice_; }
  [[nodiscard]] bool noticeIsError() const { return noticeIsError_; }
  /// Shows a report that needs no answer, replacing the one shown.
  void notify(const QString &text, bool error);
  Q_INVOKABLE void dismissNotice();

Q_SIGNALS:
  /// Before another project takes the place of the open one.
  void projectAboutToReset();
  /// After another project took its place; models rebuild.
  void projectReset();
  /// After an edit, an undo or a redo, with what it changed. The engine has
  /// already been given the change set.
  void projectChanged(const lina::model::ChangeSet &changes,
                      const lina::ui::ChangeSource &source);
  /// A gesture has ended or was cancelled, by whoever began it or by a save
  /// or a question that could not wait for it.
  void gestureEnded();
  /// The user has taken hold of these parameters in plugins' own editors.
  /// Their values reach the document a little later, as a Capture.
  void
  parametersTouched(const std::vector<lina::engine::TouchedParameter> &touched);
  void historyChanged();
  void modifiedChanged();
  void locationChanged();
  void noticeChanged();
  /// The interface is to ask the user for a folder.
  void folderWanted(lina::ui::DocumentController::FolderPurpose purpose);
  /// Unsaved changes are saved or given up: the application may end.
  void quitApproved();
  /// An opened project brought its view state.
  void viewStateLoaded();

private:
  struct OpenFolder {
    std::filesystem::path root;
    /// Shared only so that it can wait inside a continuation while a
    /// question is asked; one owner at any time.
    std::shared_ptr<format::FileLock> lock;
    bool readOnly{false};
  };

  void dispatch(const model::ChangeSet &changes, const ChangeSource &source);
  void pushStep();
  void failed(const QString &name, const model::Failure &failure);
  void announceHistory(bool modifiedBefore);

  /// Runs `then` when there are no unsaved changes, or after the user
  /// saved or gave them up.
  void guardUnsaved(std::function<void()> then);
  void wantFolder(FolderPurpose purpose);

  [[nodiscard]] bool isOpenFolder(const std::filesystem::path &root) const;
  void reportHeldElsewhere(const QString &name,
                           const std::optional<format::LockNote> &holder);
  void askToOpenUnprotected(const std::filesystem::path &root);
  void continueOpen(const std::filesystem::path &root,
                    std::shared_ptr<format::FileLock> lock, bool readOnly);
  void finishOpen(const OpenFolder &opened, bool fromRecovery);
  void install(model::Document document, std::optional<OpenFolder> folder,
               bool fromRecovery);
  bool saveInto(const OpenFolder &target);
  /// What perform() does after taking the plugins' pending changes.
  bool performNow(const QString &name, std::span<const model::Command> commands,
                  ChangeKind kind);
  /// beginGesture() without taking the plugins' pending changes.
  bool openStep(const QString &name, ChangeKind kind);
  /// Takes note of the parameters moved in plugins' own editors.
  void collectTouches();
  /// The devices whose stored state the engine could not give their plugin.
  [[nodiscard]] std::set<model::DeviceId> unrestoredDevices() const;
  /// Pulls the state of `devices` (passing over those unrestored), stores it
  /// in the folder `root` and gives the commands that make the document
  /// refer to it. With a new state goes the resting value of each automated
  /// parameter the document stores none for: the state holds the value the
  /// automation gave it at that moment. Nothing, with the notice set, when
  /// storing failed.
  std::optional<std::vector<model::Command>>
  stateCommands(const std::filesystem::path &root,
                std::span<const model::DeviceId> devices);
  /// Takes one device's pending change as a step "Change <plugin>".
  void captureChange(model::DeviceId device);
  /// Tells the engine where the state of the project's devices is read.
  void readStateFrom(const std::optional<OpenFolder> &folder);

  bridge::Playback *playback_;
  format::FileSystem *files_;
  QString writtenBy_;
  model::Document document_;
  std::optional<OpenFolder> folder_;
  format::ViewState viewState_;
  std::function<format::ViewState(format::ViewState)> viewSource_;

  /// Mirrors the document's undo and redo history with a number per step,
  /// so that "modified" is exact: the project is modified when the newest
  /// undo step is not the one that was saved.
  std::vector<std::uint64_t> undoSteps_;
  std::vector<std::uint64_t> redoSteps_;
  std::uint64_t nextStep_{1};
  std::uint64_t savedStep_{0};
  model::ChangeSet gestureChanges_;
  QString gestureName_;
  ChangeKind gestureKind_{ChangeKind::Edit};
  /// What the last replaceGesture() that succeeded applied.
  std::vector<model::Command> gestureCommands_;

  Prompt prompt_;
  QString notice_;
  bool noticeIsError_{false};
  std::optional<FolderPurpose> folderPurpose_;
  /// What waits for a save that needs a folder first.
  std::function<void()> afterSave_;
  /// Devices with pending changes of their plugin's own: the report count
  /// last seen, and since when it has stood.
  struct Watched {
    std::uint64_t reports{0};
    std::chrono::nanoseconds since{0};
  };
  std::map<model::DeviceId, Watched> watched_;
  /// Parameters moved in a plugin's own editor whose values the document
  /// has not been given yet.
  std::map<model::DeviceId, std::set<std::string>> touched_;
};

} // namespace lina::ui

#endif // LINA_UI_DOCUMENT_CONTROLLER_HPP
