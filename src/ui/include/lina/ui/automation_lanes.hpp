// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_AUTOMATION_LANES_HPP
#define LINA_UI_AUTOMATION_LANES_HPP

#include "lina/model/change_set.hpp"
#include "lina/model/command.hpp"
#include "lina/model/project.hpp"
#include "lina/ui/arrangement_rows.hpp"
#include "lina/ui/automation_controller.hpp"
#include "lina/ui/lane_tiles.hpp"

#include <QObject>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QtQmlIntegration/qqmlintegration.h>

#include <map>
#include <optional>
#include <vector>

namespace lina::ui {

class ArrangementController;
class DocumentController;

/// The automation lanes of the arrangement
/// (docs/design/06-arrangement-workflow.md, "Automation", rules 1 and 2):
/// which are shown under each track and for which parameter, the points that
/// are selected, and the gestures on them. The arrangement controller owns
/// it, hands it the pointer over a lane and gives it the time axis, the
/// snapping and the place of the rows.
///
/// A lane shows one parameter of its track. It can show one that has no
/// envelope yet: the first point makes the envelope, and deleting the last
/// one removes it. Which lanes are shown is not part of the document.
///
/// Gestures (docs/design/12-interaction-principles.md, principle 6):
///   - A click on a point selects it, with Shift and Ctrl as for clips. A
///     drag moves the selected points in time and value; with Ctrl held when
///     the drag starts it copies them. Points moved past others change
///     places with them; none is lost.
///   - A drag from an empty place selects the points the rubber band
///     touches, in every lane it crosses; a click there lets go of the
///     selection.
///   - A double-click on an empty place makes a point there.
///   - Time snaps to the grid and to where the point was, and its value to
///     what it was; Alt bypasses both. A drag is one undo step and Escape
///     takes it back.
/// Points and clips are never selected at the same time.
class AutomationLanes final : public QObject {
  Q_OBJECT
  QML_ELEMENT
  QML_UNCREATABLE("Created by the shell")
  Q_PROPERTY(int selectedCount READ selectedCount NOTIFY selectionChanged FINAL)

public:
  /// Within this many pixels of a point, a press takes hold of it.
  static constexpr double grabPixels = 7.0;

  struct Lane {
    AutomatableParameter parameter;

    friend bool operator==(const Lane &, const Lane &) = default;
  };

  AutomationLanes(DocumentController &document,
                  AutomationController &automation,
                  ArrangementController &arrangement);

  // --- Which lanes are shown ---

  [[nodiscard]] const std::vector<Lane> &lanes(model::TrackId track) const;
  [[nodiscard]] int laneCount(model::TrackId track) const {
    return static_cast<int>(lanes(track).size());
  }
  /// The number of lanes under each track, for ArrangementRows.
  [[nodiscard]] std::vector<int> laneCounts() const;

  // The rest name a track by its row and a lane by its place under it. A
  // place that does not exist changes nothing.

  /// Shows a lane for every automated parameter of the track, or for its
  /// volume when it has none; hides them all when any is shown.
  Q_INVOKABLE void toggle(int row);
  Q_INVOKABLE void toggleAll();
  [[nodiscard]] bool anyShown() const { return !shown_.empty(); }
  /// Another lane, for the first parameter not shown yet.
  Q_INVOKABLE void addLane(int row);
  Q_INVOKABLE void removeLane(int row, int lane);
  /// The names of the parameters a lane can show, and which it shows.
  Q_INVOKABLE [[nodiscard]] QStringList parameterNames(int row) const;
  Q_INVOKABLE [[nodiscard]] int parameterIndex(int row, int lane) const;
  Q_INVOKABLE void chooseParameter(int row, int lane, int index);
  void showParameter(model::TrackId track,
                     const model::AutomationTarget &target);
  /// Lets a lane's parameter follow its envelope again.
  Q_INVOKABLE void reenable(int row, int lane);

  // --- For drawing ---

  /// The envelope a lane shows, or null.
  [[nodiscard]] const model::Envelope *envelope(model::TrackId track,
                                                int lane) const;
  [[nodiscard]] bool isSelected(model::EnvelopeId envelope,
                                const model::AutomationPoint &point) const;
  /// What a tile of a lane is built from, apart from the zoom and colours.
  [[nodiscard]] LaneInput input(model::TrackId track, int lane,
                                double height) const;

  // --- Points ---

  /// Points of an envelope have no identity of their own: a point is named
  /// by its envelope, time and value, and is let go of when an edit takes
  /// it away.
  /// Each envelope's points are in order of time, then of value.
  using Selection =
      std::map<model::EnvelopeId, std::vector<model::AutomationPoint>>;

  [[nodiscard]] const Selection &selection() const { return selection_; }
  [[nodiscard]] int selectedCount() const;
  void clearSelection();
  /// The track of the selected points, the first of several; none without
  /// any.
  [[nodiscard]] model::TrackId selectedTrack() const;
  void selectAll();
  void deleteSelection();
  /// Copies the selected points to just after the last of them.
  void duplicateSelection();
  /// Moves the selected points by whole snap steps.
  void nudge(int steps);

  // --- Pointer, in the coordinates of the arrangement's lanes ---

  void press(QPointF point, ArrangementRows::Place place,
             Qt::KeyboardModifiers modifiers, int clicks);
  void move(QPointF point, Qt::KeyboardModifiers modifiers);
  /// Whether the press ended without a drag on an empty place.
  bool release();
  void cancelDrag();
  [[nodiscard]] bool dragging() const { return drag_.has_value(); }
  [[nodiscard]] std::optional<QRectF> rubberBand() const;
  /// The place and value of the point being dragged: "5.1.1  -6.0 dB".
  [[nodiscard]] QString dragText() const;
  [[nodiscard]] QPointF dragPoint() const {
    return drag_ ? drag_->to : QPointF();
  }
  [[nodiscard]] Qt::CursorShape cursorAt(QPointF point,
                                         ArrangementRows::Place place) const;

Q_SIGNALS:
  /// Lanes came, went or show another parameter.
  void lanesChanged();
  void selectionChanged();
  void draggingChanged();

private:
  struct Drag {
    enum class Kind : std::uint8_t { Pending, Move, Copy, Band };
    Kind kind{Kind::Pending};
    Kind intent{Kind::Band};
    QPointF from;
    double fromScroll{0.0};
    QPointF to;
    bool adds{false};
    model::EnvelopeId grabbedIn;
    model::AutomationPoint grabbed;
    /// The grabbed point as the drag has it now.
    model::AutomationPoint now;
    AutomatableParameter parameter;
    bool deselectOnClick{false};
    bool selectAloneOnClick{false};
    Selection before;
    /// The points that move, as the drag found them.
    Selection origin;
  };

  struct Hit {
    const model::Envelope *envelope{nullptr};
    model::AutomationPoint point;
  };

  [[nodiscard]] const model::Project &project() const;
  [[nodiscard]] const model::Track *trackAt(int row) const;
  [[nodiscard]] Lane *laneAt(int row, int lane);
  [[nodiscard]] std::optional<Hit> hitAt(QPointF point,
                                         ArrangementRows::Place place) const;
  void follow(const model::ChangeSet &changes);
  void refresh();
  void select(Selection selection);
  /// The points of a selection that are there and shown.
  [[nodiscard]] Selection present(const Selection &selection) const;
  void createPoint(QPointF point, ArrangementRows::Place place,
                   Qt::KeyboardModifiers modifiers);
  /// False if the drag needs a step of the document and cannot have one.
  bool startDrag(Drag &drag);
  void moveTo(Drag &drag, Qt::KeyboardModifiers modifiers);
  void bandTo(const Drag &drag);
  [[nodiscard]] QRectF bandOf(const Drag &drag) const;
  [[nodiscard]] LaneScale scaleOf(const AutomatableParameter &parameter) const;
  /// The parameter an envelope drives.
  [[nodiscard]] AutomatableParameter
  parameterOf(model::EnvelopeId envelope) const;
  /// Every selected point moved by `delta`, beside the others or in their
  /// own place, as commands on `found`; `moved` receives where they went.
  [[nodiscard]] std::vector<model::Command> shifted(const Selection &points,
                                                    model::TickDuration delta,
                                                    bool copy,
                                                    Selection &moved) const;

  DocumentController *document_;
  AutomationController *automation_;
  ArrangementController *arrangement_;
  /// Only tracks with a lane have an entry.
  std::map<model::TrackId, std::vector<Lane>> shown_;
  Selection selection_;
  std::optional<Drag> drag_;
  /// The document is changing at the drag's own request.
  bool moving_{false};
};

} // namespace lina::ui

#endif // LINA_UI_AUTOMATION_LANES_HPP
