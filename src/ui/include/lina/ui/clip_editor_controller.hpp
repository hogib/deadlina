// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_CLIP_EDITOR_CONTROLLER_HPP
#define LINA_UI_CLIP_EDITOR_CONTROLLER_HPP

#include "lina/model/change_set.hpp"
#include "lina/model/command.hpp"
#include "lina/model/ids.hpp"
#include "lina/model/project.hpp"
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
class DocumentController;

/// The note editor (docs/design/08-midi-clips-and-note-editing.md, "The
/// note editor"), apart from drawing: which clip it shows, its zoom and
/// scroll, edit snapping, the selected notes, and every gesture turned into
/// commands. It is self-contained: where it sits in the window is the
/// window's business.
///
/// The item it serves has a piano keyboard down the left, a ruler along the
/// top showing the clip's start, loop range and end, the notes between, and
/// a velocity lane along the bottom with one bar per note. Coordinates are
/// the item's, in logical pixels. Times are positions in the clip's content
/// (doc 03), from its start.
///
/// Gestures, the same as everywhere (docs/design/12-interaction-principles.md,
/// principle 6): a press on a note selects it (Shift adds, Ctrl adds or
/// takes out); dragging moves the selected notes in time and pitch, or with
/// Ctrl when the drag starts copies them; near either end of a note it
/// changes the note's length from that end. On empty space a drag selects
/// with a rubber band and a click clears the selection; a double-click
/// draws a note one snap step long. In the velocity lane a vertical drag
/// on a note's bar changes its velocity, or the whole selection's when the
/// note is selected. Positions snap (Alt bypasses it); Escape puts back
/// what a drag did; a drag is one undo step. Overlapping notes of one
/// pitch are resolved by placeNotes().
class ClipEditorController final : public QObject {
  Q_OBJECT
  QML_ELEMENT
  QML_UNCREATABLE("Created by the shell")
  Q_PROPERTY(bool hasClip READ hasClip NOTIFY clipChanged FINAL)
  Q_PROPERTY(bool midi READ midi NOTIFY clipChanged FINAL)
  Q_PROPERTY(QString clipName READ clipName NOTIFY clipChanged FINAL)
  Q_PROPERTY(int selectedCount READ selectedCount NOTIFY selectionChanged FINAL)
  Q_PROPERTY(bool dragging READ dragging NOTIFY draggingChanged FINAL)
  Q_PROPERTY(QString snapText READ snapText NOTIFY snapChanged FINAL)
  Q_PROPERTY(double keyboardWidth READ keyboardWidth NOTIFY viewChanged FINAL)
  Q_PROPERTY(double laneHeight READ laneHeight NOTIFY viewChanged FINAL)
  Q_PROPERTY(double keyHeight READ keyHeight NOTIFY viewChanged FINAL)

public:
  static constexpr double keyboardUnits = 6.0;
  static constexpr double rulerUnits = 3.0;
  static constexpr double laneUnits = 8.0;
  static constexpr double keyUnits = 1.5;
  static constexpr double dragThreshold = 4.0;
  static constexpr double edgePixels = 5.0;
  static constexpr double zoomStep = 1.25;
  static constexpr int pitches = 128;
  static constexpr std::uint8_t defaultVelocity = 100;

  struct Hit {
    enum class Area : std::uint8_t { None, Keyboard, Ruler, Notes, Lane };
    enum class Zone : std::uint8_t { None, Body, Start, End };
    Area area{Area::None};
    model::NoteId note;
    Zone zone{Zone::None};
    int pitch{-1};
  };

  ClipEditorController(DocumentController &document,
                       const Appearance &appearance, QObject *parent = nullptr);

  // --- The clip ---

  /// Shows a clip; an unassigned identity shows none.
  void open(model::ClipId clip);
  [[nodiscard]] model::ClipId clipId() const { return clip_; }
  /// The clip shown, or null.
  [[nodiscard]] const model::Clip *clip() const;
  [[nodiscard]] bool hasClip() const { return clip() != nullptr; }
  [[nodiscard]] bool midi() const;
  [[nodiscard]] QString clipName() const;
  /// The notes of the clip shown; empty without a MIDI clip.
  [[nodiscard]] const std::vector<model::Note> &notes() const;

  // --- Layout ---

  [[nodiscard]] double keyboardWidth() const;
  [[nodiscard]] double rulerHeight() const;
  [[nodiscard]] double laneHeight() const;
  [[nodiscard]] double keyHeight() const;
  [[nodiscard]] double notesBottom() const;
  void setViewport(QSizeF size);
  [[nodiscard]] QSizeF viewport() const { return viewport_; }
  [[nodiscard]] const TimeScale &scale() const { return scale_; }
  [[nodiscard]] double scrollY() const { return scrollY_; }
  /// x of a content position, in item coordinates.
  [[nodiscard]] double xOf(model::TickPosition position) const;
  /// The top of a pitch's row, in item coordinates; pitch 127 at the top.
  [[nodiscard]] double yOf(int pitch) const;
  Q_INVOKABLE [[nodiscard]] int pitchAt(double y) const;
  /// The pitches in sight, lowest and one past the highest.
  [[nodiscard]] std::pair<int, int> visiblePitches() const;
  [[nodiscard]] Hit hitAt(QPointF point) const;
  [[nodiscard]] Qt::CursorShape cursorAt(QPointF point) const;

  Q_INVOKABLE void zoomIn();
  Q_INVOKABLE void zoomOut();
  Q_INVOKABLE void scrollBy(double dx, double dy);
  void wheel(QPointF angleDelta, QPointF position,
             Qt::KeyboardModifiers modifiers);

  // --- Snapping ---

  [[nodiscard]] std::optional<model::TickDuration> snapGrid() const;
  [[nodiscard]] QString snapText() const;
  [[nodiscard]] const Snap &snap() const { return snap_; }
  Q_INVOKABLE void snapFollowZoom();
  Q_INVOKABLE void snapOff();
  Q_INVOKABLE void snapFiner();
  Q_INVOKABLE void snapCoarser();

  // --- Selection ---

  [[nodiscard]] const std::vector<model::NoteId> &selection() const {
    return selection_;
  }
  [[nodiscard]] bool isSelected(model::NoteId note) const;
  [[nodiscard]] int selectedCount() const {
    return static_cast<int>(selection_.size());
  }
  void select(std::vector<model::NoteId> notes);
  Q_INVOKABLE void selectAll();
  Q_INVOKABLE void clearSelection();

  // --- Pointer ---

  void press(QPointF point, Qt::KeyboardModifiers modifiers, int clicks);
  void move(QPointF point, Qt::KeyboardModifiers modifiers);
  void release(QPointF point, Qt::KeyboardModifiers modifiers);
  [[nodiscard]] bool dragging() const { return drag_.has_value(); }
  Q_INVOKABLE void cancelDrag();
  [[nodiscard]] std::optional<QRectF> rubberBand() const;

  // --- Commands ---

  Q_INVOKABLE void deleteSelection();
  /// Copies the selected notes to just after the last of them.
  Q_INVOKABLE void duplicateSelection();
  /// By whole snap steps (a sixteenth with snapping off).
  Q_INVOKABLE void nudge(int steps);
  Q_INVOKABLE void transpose(int semitones);
  /// Moves the start of every selected note, or of every note when none is
  /// selected, to the nearest line of the snap grid (doc 08, "Correcting
  /// timing"); a sixteenth with snapping off.
  Q_INVOKABLE void quantise();

Q_SIGNALS:
  void clipChanged();
  void viewChanged();
  void snapChanged();
  void selectionChanged();
  void draggingChanged();
  /// The notes of the clip shown changed (or the clip did).
  void notesChanged();

private:
  struct Drag {
    enum class Kind : std::uint8_t {
      Pending,
      Move,
      Copy,
      Start,
      End,
      Velocity,
      Band,
    };
    Kind kind{Kind::Pending};
    Kind intent{Kind::Band};
    QPointF from;
    QPointF to;
    double fromScroll{0.0};
    model::NoteId grabbed;
    bool deselectOnClick{false};
    bool selectAloneOnClick{false};
    std::vector<model::NoteId> before;
    /// The notes the drag changes, as it found them.
    std::vector<model::Note> origin;
  };

  void follow(const model::ChangeSet &changes);
  /// Ends the drag with its gesture, which a save, a question or another
  /// project ends: the pointer's further moves do nothing.
  void dropDrag();
  /// Ends a press that has not moved yet when the note under it is gone
  /// or no longer selected: there is nothing left to drag.
  void checkPress();
  void clampScroll();
  [[nodiscard]] std::optional<model::TickDuration>
  gridFor(Qt::KeyboardModifiers modifiers) const;
  [[nodiscard]] model::TickDuration step() const;
  [[nodiscard]] std::vector<model::Note> selectedNotes() const;
  /// False, and the drag is over, when it needs a step of the document while
  /// another gesture has one open.
  bool startDrag(Drag &drag, Qt::KeyboardModifiers modifiers);
  void dragTo(const Drag &drag, QPointF point, Qt::KeyboardModifiers modifiers);
  void bandTo(const Drag &drag);
  [[nodiscard]] QRectF bandOf(const Drag &drag) const;
  /// The drag's notes moved as the pointer says: `moved` ticks along.
  void moveNotes(const Drag &drag, QPointF point, double moved,
                 std::optional<model::TickDuration> grid,
                 std::vector<model::Note> &notes) const;
  /// The drag's notes with one end moved `moved` ticks.
  static void lengthenNotes(const Drag &drag, double moved,
                            std::optional<model::TickDuration> grid,
                            std::vector<model::Note> &notes);
  void endClick(const Drag &drag, Qt::KeyboardModifiers modifiers);
  void drawNote(QPointF point, Qt::KeyboardModifiers modifiers);
  /// Applies notes edited and added as one step named `name`, resolving
  /// overlaps; selects what was edited and added.
  bool apply(const QString &name, const std::vector<model::Note> &edited,
             const std::vector<model::Note> &added);
  /// Ends a copy of notes and selects the copies, from its change set.
  void endCopy();

  DocumentController *document_;
  const Appearance *appearance_;
  model::ClipId clip_;
  QSizeF viewport_;
  TimeScale scale_{48.0, 0.0};
  double scrollY_{0.0};
  Snap snap_;
  std::vector<model::NoteId> selection_;
  std::optional<Drag> drag_;
};

} // namespace lina::ui

#endif // LINA_UI_CLIP_EDITOR_CONTROLLER_HPP
