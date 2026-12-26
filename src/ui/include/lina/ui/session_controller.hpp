// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_SESSION_CONTROLLER_HPP
#define LINA_UI_SESSION_CONTROLLER_HPP

#include "lina/bridge/playback.hpp"
#include "lina/model/change_set.hpp"
#include "lina/model/command.hpp"
#include "lina/model/ids.hpp"
#include "lina/model/project.hpp"

#include <QObject>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QtQmlIntegration/qqmlintegration.h>

#include <cstdint>
#include <optional>
#include <set>
#include <vector>

namespace lina::ui {

class Appearance;
class DocumentController;
class TransportController;

/// What the session grid shows and how it is played and edited
/// (docs/design/05-session-workflow.md), apart from drawing.
///
/// The grid: a header row of track names along the top, a column of scenes
/// down the left (each with its launch control), a slot for every track and
/// scene, and a row of track stop controls along the bottom with "stop all
/// clips" under the scenes. The return tracks and the master follow the
/// tracks as columns that have a header and nothing else, so that the mixer's
/// strips have their column. Coordinates are the item's, in logical pixels.
///
/// Playing: the launch control at the left of a slot launches its clip; a
/// scene's launches its row and selects the next scene (doc 05, "Scenes",
/// rule 3); stop controls stop a track or all of them. A suspended track's
/// header offers "back to arrangement" (doc 05, "Session and arrangement on
/// the same track", rules 4 and 5). Requests go to the engine through the
/// playback interface; launching while stopped starts the transport. What
/// every slot shows (SlotState) is read from the engine once per frame.
///
/// Editing (doc 05, "Editing in the session"): a press on a slot selects it
/// (Shift adds, Ctrl adds or takes out); a drag from an empty slot draws a
/// rubber band that selects the slots it touches (with Shift or Ctrl, adding
/// to the selection); dragging from a clip moves the clips of the
/// selected slots to other slots, by the same number of tracks and scenes,
/// onto tracks of their own kind, replacing what is there; with Ctrl when
/// the drag starts it copies them. Escape puts everything back. A
/// double-click on a clip opens it in the clip editor, on an empty slot of
/// a MIDI track it makes an empty MIDI clip.
class SessionController final : public QObject {
  Q_OBJECT
  QML_ELEMENT
  QML_UNCREATABLE("Created by the shell")
  Q_PROPERTY(bool anySuspended READ anySuspended NOTIFY stateChanged FINAL)
  Q_PROPERTY(int selectedCount READ selectedCount NOTIFY selectionChanged FINAL)
  Q_PROPERTY(
      bool sceneSelected READ sceneSelected NOTIFY selectionChanged FINAL)
  Q_PROPERTY(bool dragging READ dragging NOTIFY draggingChanged FINAL)
  Q_PROPERTY(int sceneCount READ sceneCount NOTIFY viewChanged FINAL)
  Q_PROPERTY(double headerHeight READ headerHeight NOTIFY viewChanged FINAL)
  Q_PROPERTY(double footerHeight READ footerHeight NOTIFY viewChanged FINAL)
  Q_PROPERTY(double sceneWidth READ sceneWidth NOTIFY viewChanged FINAL)
  Q_PROPERTY(double columnWidth READ columnWidth NOTIFY viewChanged FINAL)
  Q_PROPERTY(double rowHeight READ rowHeight NOTIFY viewChanged FINAL)
  Q_PROPERTY(double scrollX READ scrollX NOTIFY viewChanged FINAL)
  Q_PROPERTY(double contentWidth READ contentWidth NOTIFY viewChanged FINAL)
  Q_PROPERTY(double contentHeight READ contentHeight NOTIFY viewChanged FINAL)

public:
  static constexpr double headerUnits = 5.0;
  static constexpr double footerUnits = 3.0;
  static constexpr double sceneUnits = 14.0;
  static constexpr double columnUnits = 14.0;
  static constexpr double rowUnits = 3.5;
  static constexpr double dragThreshold = 4.0;

  /// What is under a point.
  struct Hit {
    enum class Area : std::uint8_t {
      None,
      /// A track's name; `back` when on its "back to arrangement" control.
      Header,
      Scene,
      Slot,
      /// A track's stop control.
      Stop,
      StopAll,
    };
    Area area{Area::None};
    /// The column: for a header also a return track's or the master's, after
    /// the tracks.
    int track{-1};
    int scene{-1};
    /// On the launch control of a slot or scene.
    bool launch{false};
    /// On a suspended track's "back to arrangement" control.
    bool back{false};
  };

  SessionController(DocumentController &document,
                    TransportController &transport, bridge::Playback &playback,
                    const Appearance &appearance, QObject *parent = nullptr);

  // --- Layout ---

  [[nodiscard]] double headerHeight() const;
  [[nodiscard]] double footerHeight() const;
  [[nodiscard]] double sceneWidth() const;
  [[nodiscard]] double columnWidth() const;
  [[nodiscard]] double rowHeight() const;
  [[nodiscard]] int sceneCount() const {
    return static_cast<int>(project().scenes.size());
  }
  [[nodiscard]] double contentWidth() const;
  [[nodiscard]] double contentHeight() const;
  [[nodiscard]] double scrollX() const { return scrollX_; }
  [[nodiscard]] double scrollY() const { return scrollY_; }
  void setViewport(QSizeF size);
  [[nodiscard]] QSizeF viewport() const { return viewport_; }
  Q_INVOKABLE void scrollBy(double dx, double dy);
  /// A wheel turn: up and down, sideways with Shift or a sideways wheel.
  void wheel(QPointF angleDelta, Qt::KeyboardModifiers modifiers);
  /// Where a track's column and a scene's row are, in item coordinates.
  [[nodiscard]] double columnLeft(int track) const;
  [[nodiscard]] double rowTop(int scene) const;
  /// The tracks and scenes in sight: first and one past the last.
  [[nodiscard]] std::pair<int, int> visibleTracks() const;
  /// The same for the columns: the tracks, the return tracks, the master.
  [[nodiscard]] std::pair<int, int> visibleColumns() const;
  /// Scrolls a track's column into sight.
  void reveal(model::TrackId track);
  [[nodiscard]] std::pair<int, int> visibleScenes() const;
  [[nodiscard]] Hit hitAt(QPointF point) const;

  // --- What the engine plays ---

  [[nodiscard]] const bridge::SessionView &state() const { return state_; }
  /// What a slot shows now; Empty for one the engine has not reported.
  [[nodiscard]] bridge::SlotView slotState(int track, int scene) const;
  [[nodiscard]] bool suspended(int track) const;
  [[nodiscard]] std::set<model::TrackId> suspendedTracks() const;
  [[nodiscard]] bool anySuspended() const { return state_.anySuspended; }
  /// Reads the engine's session state; once per frame while playing and
  /// after every request.
  Q_INVOKABLE void poll();

  Q_INVOKABLE void launchClip(int track, int scene);
  /// Launches a scene and selects the next one.
  Q_INVOKABLE void launchScene(int scene);
  Q_INVOKABLE void stopTrack(int track);
  Q_INVOKABLE void stopAllClips();
  /// One track, or every track with -1.
  Q_INVOKABLE void backToArrangement(int track);
  /// The selected scene, or else the clip of the first selected slot.
  Q_INVOKABLE void launchSelection();
  /// Stops the tracks of the selected slots.
  Q_INVOKABLE void stopSelection();
  /// Selects the slot `tracks` columns and `scenes` rows from the first
  /// selected one, held inside the grid, and scrolls it into sight. With a
  /// scene selected it selects that scene's first slot, and with nothing
  /// selected the first slot of all.
  Q_INVOKABLE void moveSelection(int tracks, int scenes);

  // --- Selection ---

  [[nodiscard]] const std::vector<model::SlotId> &selection() const {
    return selection_;
  }
  [[nodiscard]] bool isSelected(model::SlotId slot) const;
  [[nodiscard]] int selectedCount() const {
    return static_cast<int>(selection_.size());
  }
  [[nodiscard]] std::optional<model::SceneId> selectedScene() const {
    return scene_;
  }
  [[nodiscard]] bool sceneSelected() const { return scene_.has_value(); }
  void select(std::vector<model::SlotId> slots);
  void selectScene(std::optional<model::SceneId> scene);
  Q_INVOKABLE void selectAll();
  Q_INVOKABLE void clearSelection();
  /// The clips in the selected slots.
  [[nodiscard]] std::vector<model::ClipId> selectedClips() const;

  // --- Pointer ---

  void press(QPointF point, Qt::KeyboardModifiers modifiers, int clicks);
  void move(QPointF point, Qt::KeyboardModifiers modifiers);
  void release(QPointF point, Qt::KeyboardModifiers modifiers);
  [[nodiscard]] bool dragging() const { return drag_.has_value(); }
  Q_INVOKABLE void cancelDrag();
  /// The rubber band while one is drawn, in item coordinates.
  [[nodiscard]] std::optional<QRectF> rubberBand() const;
  /// Where a clip dragged out of the grid would go in the arrangement, and
  /// whether that track takes it (one of its own kind).
  struct ArrangementHint {
    model::TrackId track;
    bool accepted{false};
  };
  [[nodiscard]] std::optional<ArrangementHint> arrangementHint() const;
  /// The slot under the pointer of a drag when the clips cannot go there
  /// (another kind of track).
  [[nodiscard]] std::optional<std::pair<int, int>> refusedTarget() const;
  /// The slot a drag would drop the grabbed clip on, while dragging.
  [[nodiscard]] std::optional<std::pair<int, int>> dropTarget() const;
  /// While a drag is going on and the pointer is over the arrangement: a
  /// copy of the grabbed slot's clip goes to `track` at `position` there
  /// instead (doc 05, "Editing in the session", rule 2), or, with nothing,
  /// the drag goes back to moving between slots.
  void dragToArrangement(
      std::optional<std::pair<model::TrackId, model::TickPosition>> target);

  // --- Commands ---

  Q_INVOKABLE void deleteSelection();
  /// Copies each selected clip into the next empty slot below it.
  Q_INVOKABLE void duplicateSelection();
  /// Inserts a scene after the selected one, or at the end.
  Q_INVOKABLE void addScene();
  /// Removes the selected scene with its slots.
  Q_INVOKABLE void deleteScene();
  /// An empty one-bar MIDI clip in each selected empty slot of a MIDI track.
  Q_INVOKABLE void newMidiClip();

Q_SIGNALS:
  void viewChanged();
  void stateChanged();
  void selectionChanged();
  void draggingChanged();
  void clipOpened(lina::model::ClipId clip);
  /// A column's header was pressed: `clicks` 2 for a double-click.
  void trackPressed(lina::model::TrackId track, int clicks);

private:
  struct Drag {
    bool started{false};
    bool copy{false};
    QPointF from;
    int track{0};
    int scene{0};
    int tracks{0};
    int scenes{0};
    bool deselectOnClick{false};
    bool selectAloneOnClick{false};
    model::SlotId grabbed;
    std::vector<model::SlotId> before;
    /// Over the arrangement: the copy goes there.
    std::optional<std::pair<model::TrackId, model::TickPosition>> outside;
    /// The slot under the pointer, when the clips cannot go there.
    std::optional<std::pair<int, int>> refused;
    /// A rubber band, drawn from an empty slot.
    bool band{false};
    QPointF fromScroll;
    QPointF to;
  };

  [[nodiscard]] const model::Project &project() const;
  [[nodiscard]] const model::Slot *slotAt(int track, int scene) const;
  void follow(const model::ChangeSet &changes);
  /// Ends the drag with its gesture, which a save, a question or another
  /// project ends: the pointer's further moves do nothing.
  void dropDrag();
  /// Ends a press that has not moved yet when the clip under it is gone
  /// or no longer selected: there is nothing left to drag.
  void checkPress();
  void clampScroll();
  /// The columns in sight among the first `count`.
  [[nodiscard]] std::pair<int, int> visibleAmong(std::size_t among) const;
  void scrollToColumn(int column);
  void request();
  void dragTo(Drag &drag, QPointF point);
  /// False, and the drag is over, when another gesture has a step of the
  /// document open.
  bool startDrag(Drag &drag);
  void bandTo(const Drag &drag, Qt::KeyboardModifiers modifiers);
  [[nodiscard]] QRectF bandOf(const Drag &drag) const;
  void endClick(const Drag &drag, Qt::KeyboardModifiers modifiers);
  [[nodiscard]] std::vector<model::Command>
  moveCommands(const model::Project &found, int tracks, int scenes,
               bool copy) const;
  void newMidiClipIn(model::SlotId slot, const QString &name);

  DocumentController *document_;
  TransportController *transport_;
  bridge::Playback *playback_;
  const Appearance *appearance_;
  QSizeF viewport_;
  double scrollX_{0.0};
  double scrollY_{0.0};
  bridge::SessionView state_;
  std::vector<model::SlotId> selection_;
  std::optional<model::SceneId> scene_;
  std::optional<Drag> drag_;
};

} // namespace lina::ui

#endif // LINA_UI_SESSION_CONTROLLER_HPP
