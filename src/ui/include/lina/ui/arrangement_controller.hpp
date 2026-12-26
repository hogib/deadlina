// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_ARRANGEMENT_CONTROLLER_HPP
#define LINA_UI_ARRANGEMENT_CONTROLLER_HPP

#include "lina/model/change_set.hpp"
#include "lina/model/ids.hpp"
#include "lina/model/project.hpp"
#include "lina/ui/arrangement_headers.hpp"
#include "lina/ui/arrangement_rows.hpp"
#include "lina/ui/automation_lanes.hpp"
#include "lina/ui/placement.hpp"
#include "lina/ui/timeline.hpp"

#include <QObject>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QtQmlIntegration/qqmlintegration.h>

#include <cstdint>
#include <optional>
#include <vector>

namespace lina::ui {

class Appearance;
class AutomationController;
class DocumentController;
class TransportController;

/// What the arrangement view shows and how it is edited
/// (docs/design/06-arrangement-workflow.md), apart from drawing: the zoom
/// and scroll, the height of the tracks, edit snapping, the clips that are
/// selected, and every pointer gesture turned into commands. The view item
/// draws from it and hands it the pointer; tests drive it without a window.
///
/// Coordinates are those of the lanes: x from the left edge of the
/// timeline, y from the top of the visible lanes (below the ruler), in
/// logical pixels.
///
/// Gestures (docs/design/12-interaction-principles.md, principle 6):
///   - A press on a clip selects it (Shift adds it to the selection, Ctrl
///     adds or, without a drag, takes it out). Dragging moves the selected
///     clips in time and to other tracks of the same kind; with Ctrl held
///     when the drag starts it copies them. Near either end of a clip the
///     drag trims that end instead.
///   - A press on empty lanes and a drag selects the clips the rubber band
///     touches; without a drag it clears the selection and sets the start
///     marker there (doc 06, "Structure and navigation", rule 4).
///   - A double-click on a clip opens it in the clip editor; on an empty
///     MIDI lane it creates an empty one-bar MIDI clip there.
///   - Positions snap to the grid (Snap); Alt held bypasses it. Escape
///     (cancelDrag) puts everything back. A drag is one undo step.
///   - Under a track its automation lanes can be shown, with gestures of
///     their own on their points (automation_lanes.hpp).
///   - Selection, zoom and scroll are not part of the document, and undo
///     does not touch them.
class ArrangementController final : public QObject {
  Q_OBJECT
  QML_ELEMENT
  QML_UNCREATABLE("Created by the shell")
  Q_PROPERTY(double scrollY READ scrollY NOTIFY viewChanged FINAL)
  Q_PROPERTY(double trackHeight READ trackHeight NOTIFY viewChanged FINAL)
  Q_PROPERTY(double rulerHeight READ rulerHeight NOTIFY viewChanged FINAL)
  Q_PROPERTY(double contentHeight READ contentHeight NOTIFY viewChanged FINAL)
  Q_PROPERTY(bool followPlayhead READ followPlayhead WRITE setFollowPlayhead
                 NOTIFY followChanged FINAL)
  Q_PROPERTY(QString snapText READ snapText NOTIFY snapChanged FINAL)
  Q_PROPERTY(int selectedCount READ selectedCount NOTIFY selectionChanged FINAL)
  Q_PROPERTY(bool dragging READ dragging NOTIFY draggingChanged FINAL)
  Q_PROPERTY(lina::ui::AutomationLanes *lanes READ lanes CONSTANT FINAL)
  Q_PROPERTY(lina::ui::ArrangementHeaders *trackHeaders READ trackHeaders
                 CONSTANT FINAL)
  Q_PROPERTY(
      lina::ui::ArrangementHeaders *laneHeaders READ laneHeaders CONSTANT FINAL)

public:
  /// Track heights in units of the appearance's grid. The smallest is an
  /// overview, small enough to show a few hundred tracks at once.
  static constexpr double defaultTrackUnits = 7.0;
  static constexpr double minTrackUnits = 0.5;
  static constexpr double maxTrackUnits = 24.0;
  static constexpr double rulerUnits = 3.0;
  /// How far the pointer must move before a press becomes a drag.
  static constexpr double dragThreshold = 4.0;
  /// How close to a clip's end a press trims it, at most a third of the
  /// clip's width.
  static constexpr double edgePixels = 6.0;
  /// Each zoom step.
  static constexpr double zoomStep = 1.25;

  /// What is under a point of the lanes.
  struct Hit {
    enum class Zone : std::uint8_t { None, Body, Start, End };
    int row{-1};
    /// The automation lane of the track, or -1 on the track's own row.
    int lane{-1};
    model::TrackId track;
    model::ClipId clip;
    Zone zone{Zone::None};
  };

  ArrangementController(DocumentController &document,
                        TransportController &transport,
                        AutomationController &automation,
                        const Appearance &appearance,
                        QObject *parent = nullptr);

  // --- View ---

  [[nodiscard]] const TimeScale &scale() const { return scale_; }
  [[nodiscard]] double scrollY() const { return scrollY_; }
  [[nodiscard]] double trackHeight() const;
  [[nodiscard]] double rulerHeight() const;
  [[nodiscard]] double contentHeight() const;
  [[nodiscard]] QSizeF viewport() const { return viewport_; }
  /// The size of the lanes the view shows.
  void setViewport(QSizeF size);
  [[nodiscard]] double laneHeight() const;
  /// Where every row and automation lane is, in content coordinates.
  [[nodiscard]] ArrangementRows rows() const;
  [[nodiscard]] AutomationLanes *lanes() { return &lanes_; }
  [[nodiscard]] const AutomationLanes *lanes() const { return &lanes_; }
  [[nodiscard]] ArrangementHeaders *trackHeaders() { return &trackHeaders_; }
  [[nodiscard]] ArrangementHeaders *laneHeaders() { return &laneHeaders_; }
  /// The track at a height of the lanes, its automation lanes included, or
  /// -1 past the last track.
  [[nodiscard]] int rowAt(double y) const;
  [[nodiscard]] double rowTop(int row) const;
  /// The rows in sight, first and one past the last.
  [[nodiscard]] std::pair<int, int> visibleRows() const;

  /// Puts back a saved view: `zoom` a factor of the default width, `left`
  /// the position at the left edge.
  void restoreView(double zoom, model::TickPosition left);
  Q_INVOKABLE void zoomIn();
  Q_INVOKABLE void zoomOut();
  Q_INVOKABLE void tallerTracks();
  Q_INVOKABLE void shorterTracks();
  void zoomAround(double factor, double x);
  Q_INVOKABLE void scrollBy(double dx, double dy);
  /// A wheel turn: scrolls up and down, sideways with Shift or with a
  /// sideways wheel, and zooms around the pointer with Ctrl.
  void wheel(QPointF angleDelta, QPointF position,
             Qt::KeyboardModifiers modifiers);

  [[nodiscard]] bool followPlayhead() const { return follow_; }
  void setFollowPlayhead(bool follow);
  /// Called once per frame while playing: keeps the playhead in sight while
  /// following, unless a manual scroll paused it.
  void followTo(model::TickPosition playhead);

  // --- Snapping ---

  [[nodiscard]] const Snap &snap() const { return snap_; }
  [[nodiscard]] QString snapText() const;
  /// The grid gestures snap to now; empty when snapping is off.
  [[nodiscard]] std::optional<model::TickDuration> snapGrid() const;
  /// The same for a gesture with `modifiers`: none while Alt is held.
  [[nodiscard]] std::optional<model::TickDuration>
  gridFor(Qt::KeyboardModifiers modifiers) const;
  /// How far one step of nudge() goes: a snap step, or a beat with snapping
  /// off.
  [[nodiscard]] model::TickDuration stepLength() const;
  Q_INVOKABLE void snapFollowZoom();
  Q_INVOKABLE void snapOff();
  Q_INVOKABLE void snapFiner();
  Q_INVOKABLE void snapCoarser();

  // --- Selection ---

  [[nodiscard]] const std::vector<model::ClipId> &selection() const {
    return selection_;
  }
  [[nodiscard]] bool isSelected(model::ClipId clip) const;
  [[nodiscard]] int selectedCount() const {
    return static_cast<int>(selection_.size());
  }
  void select(std::vector<model::ClipId> clips);
  /// Clips or automation points, whichever are selected.
  [[nodiscard]] bool hasSelection() const {
    return !selection_.empty() || lanes_.selectedCount() > 0;
  }
  /// Every clip; while automation points are selected, every point in the
  /// lanes shown.
  Q_INVOKABLE void selectAll();
  Q_INVOKABLE void clearSelection();
  void clearClipSelection() { select({}); }

  // --- Pointer ---

  [[nodiscard]] Hit hitAt(QPointF point) const;
  /// The cursor that says what a press there would do.
  [[nodiscard]] Qt::CursorShape cursorAt(QPointF point) const;
  void press(QPointF point, Qt::KeyboardModifiers modifiers, int clicks);
  void move(QPointF point, Qt::KeyboardModifiers modifiers);
  void release(QPointF point, Qt::KeyboardModifiers modifiers);
  /// A press on the ruler sets the start marker there.
  void rulerPress(double x, Qt::KeyboardModifiers modifiers);
  [[nodiscard]] bool dragging() const {
    return drag_.has_value() || lanes_.dragging();
  }
  Q_INVOKABLE void cancelDrag();
  /// While clips are dragged and the pointer is over the session: a copy of
  /// the grabbed clip goes into `slot` there instead, replacing what it
  /// holds (doc 06, "Relation to the session", rule 2); with nothing, the
  /// drag goes back to the arrangement.
  void dragToSession(std::optional<model::SlotId> slot);
  /// The slot a clip dragged out of the arrangement would go to, and
  /// whether that slot takes it (a slot of a track of its own kind).
  struct SessionHint {
    model::SlotId slot;
    bool accepted{false};
  };
  [[nodiscard]] std::optional<SessionHint> sessionHint() const;
  /// The rubber band in lane coordinates while one is being drawn.
  [[nodiscard]] std::optional<QRectF> rubberBand() const;

  // --- Commands ---
  // On the selected clips, or on the selected automation points.

  Q_INVOKABLE void deleteSelection();
  /// Copies the selected clips to just after the last of them.
  Q_INVOKABLE void duplicateSelection();
  /// Moves the selected clips by whole snap steps (a beat with snapping
  /// off); negative is earlier.
  Q_INVOKABLE void nudge(int steps);
  /// An empty one-bar MIDI clip on `track` at `position`, selected.
  bool newMidiClip(model::TrackId track, model::TickPosition position);

Q_SIGNALS:
  void viewChanged();
  void followChanged();
  void snapChanged();
  void selectionChanged();
  void draggingChanged();
  /// The pointer asked for a clip to be opened in the clip editor.
  void clipOpened(lina::model::ClipId clip);

private:
  struct Drag {
    enum class Kind : std::uint8_t {
      Pending,
      Move,
      Copy,
      TrimStart,
      TrimEnd,
      Band,
    };
    Kind kind{Kind::Pending};
    /// What a drag from the press becomes once it starts.
    Kind intent{Kind::Band};
    QPointF from;
    double fromScroll{0.0};
    Qt::KeyboardModifiers modifiers;
    model::ClipId grabbed;
    /// A Ctrl press on a selected clip takes it out of the selection when
    /// the press ends without a drag.
    bool deselectOnClick{false};
    /// A plain press on a selected clip selects it alone when it ends
    /// without a drag.
    bool selectAloneOnClick{false};
    std::vector<model::ClipId> before;
    /// The moved clips as the drag found them.
    std::vector<ClipTarget> origin;
    int rows{0};
    QPointF to;
    Qt::KeyboardModifiers lastModifiers;
    /// Over the session: the copy goes into this slot.
    std::optional<model::SlotId> outside;
  };

  [[nodiscard]] const model::Project &project() const;
  void follow(const model::ChangeSet &changes);
  /// Ends the drag with its gesture, which a save, a question or another
  /// project ends: the pointer's further moves do nothing.
  void dropDrag();
  /// Ends a press that has not moved yet when the clip under it is gone
  /// or no longer selected: there is nothing left to drag.
  void checkPress();
  void clampScroll();
  /// False, and the drag is over, when it needs a step of the document while
  /// another gesture has one open.
  bool startDrag(Drag &drag, Qt::KeyboardModifiers modifiers);
  void dragTo(Drag &drag, QPointF point, Qt::KeyboardModifiers modifiers);
  void moveTo(Drag &drag, QPointF point, Qt::KeyboardModifiers modifiers);
  void trimTo(const Drag &drag, QPointF point, Qt::KeyboardModifiers modifiers);
  void bandTo(const Drag &drag);
  [[nodiscard]] QRectF bandOf(const Drag &drag) const;
  void endClick(const Drag &drag, QPointF point,
                Qt::KeyboardModifiers modifiers);
  void setStartMarker(double x, Qt::KeyboardModifiers modifiers);
  /// With Shift or Ctrl the selection stays.
  void clearSelectionUnless(Qt::KeyboardModifiers modifiers);
  /// The selection as targets where the clips are now.
  [[nodiscard]] std::vector<ClipTarget> selectedTargets() const;

  DocumentController *document_;
  TransportController *transport_;
  const Appearance *appearance_;
  TimeScale scale_;
  double scrollY_{0.0};
  double trackUnits_{defaultTrackUnits};
  QSizeF viewport_;
  bool follow_{false};
  bool followPaused_{false};
  Snap snap_;
  std::vector<model::ClipId> selection_;
  std::optional<Drag> drag_;
  AutomationLanes lanes_;
  // After what they show, so that they follow a change after it.
  ArrangementHeaders trackHeaders_;
  ArrangementHeaders laneHeaders_;
};

} // namespace lina::ui

#endif // LINA_UI_ARRANGEMENT_CONTROLLER_HPP
