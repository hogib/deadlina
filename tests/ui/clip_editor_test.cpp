// SPDX-License-Identifier: GPL-3.0-or-later
//
// The note editor: its controller driven by pointer and commands without a
// window, and its scene-graph item drawn in an offscreen window.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lina/model/command.hpp"
#include "lina/ui/appearance.hpp"
#include "lina/ui/clip_editor_controller.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/note_editor_view.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/testing/fake_overviews.hpp"
#include "lina/ui/testing/fake_playback.hpp"
#include "lina/ui/testing/headless.hpp"
#include "support/builders.hpp"

#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>
#include <utility>

namespace model = lina::model;
namespace ui = lina::ui;
using Catch::Approx;
using model::testing::beat;
using model::testing::beats;
using ui::ClipEditorController;

namespace {

constexpr std::int64_t quarter = model::ticksPerQuarter;
constexpr auto none = Qt::NoModifier;
/// At the usual size: keyboard 48 wide, ruler 24, lane 64, keys 12 tall;
/// 48 pixels a beat; pitch 84 at the top of the notes.
constexpr double keyboard = 48.0;
constexpr double beatPx = 48.0;
constexpr double key = 12.0;
constexpr double laneTop = 400.0 - 64.0;

/// x of a beat, y of the middle of a pitch's row.
double xAt(double beats) { return keyboard + (beats * beatPx); }
double yAt(int pitch) { return 24.0 + ((84 - pitch) * key) + (key / 2); }

/// A MIDI clip of four bars in the arrangement with three notes: 60 for a
/// beat from beat 0, 62 from beat 1 (velocity 50), 64 for two beats from
/// beat 2.
struct Rig {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  ui::DocumentController document{playback, files, "LINA test"};
  ui::Appearance appearance;
  ClipEditorController editor{document, appearance};
  model::TrackId track;
  model::ClipId clip;

  Rig() {
    REQUIRE(document.perform(
        "track", model::AddTrack{
                     .kind = model::TrackKind::Midi, .name = "m", .index = 0}));
    track = document.project().tracks.front().id;
    REQUIRE(document.perform(
        "clip", model::AddClip{
                    .container = track,
                    .clip = model::testing::makeMidiClip(
                        {}, beats(16),
                        {model::testing::makeNote(60, beat(0), beats(1)),
                         model::testing::makeNote(62, beat(1), beats(1), 50),
                         model::testing::makeNote(64, beat(2), beats(2))})}));
    clip = document.project().tracks.front().arrangement.front().id;
    editor.setViewport({800.0, 400.0});
    editor.open(clip);
  }

  [[nodiscard]] const model::Note &note(int pitch) const {
    for (const model::Note &each : editor.notes()) {
      if (std::cmp_equal(each.pitch, pitch)) {
        return each;
      }
    }
    FAIL("no note of pitch " << pitch);
    return editor.notes().front();
  }

  [[nodiscard]] std::size_t count() const { return editor.notes().size(); }

  void drag(QPointF from, QPointF to, Qt::KeyboardModifiers modifiers = none) {
    editor.press(from, modifiers, 1);
    editor.move((from + to) / 2, modifiers);
    editor.move(to, modifiers);
    editor.release(to, modifiers);
  }
};

} // namespace

TEST_CASE("the clip editor shows one clip and lets go of it", "[ui][editor]") {
  Rig rig;
  ClipEditorController &editor = rig.editor;
  CHECK(editor.hasClip());
  CHECK(editor.midi());
  CHECK(editor.clipName() == "midi");
  CHECK(editor.notes().size() == 3);
  CHECK(editor.clipId() == rig.clip);

  // An audio clip has no notes to show.
  REQUIRE(rig.document.perform(
      "media", model::AddMedia{model::testing::makeMedia("media/a.wav")}));
  REQUIRE(rig.document.perform("audio track",
                               model::AddTrack{.kind = model::TrackKind::Audio,
                                               .name = "a",
                                               .index = 1}));
  REQUIRE(rig.document.perform(
      "audio",
      model::AddClip{
          .container = rig.document.project().tracks.at(1).id,
          .clip = model::testing::makeAudioClip(
              rig.document.project().media.front().id, {}, beats(4))}));
  const model::ClipId audio =
      rig.document.project().tracks.at(1).arrangement.front().id;
  editor.open(audio);
  CHECK(editor.hasClip());
  CHECK(!editor.midi());
  CHECK(editor.notes().empty());
  editor.press({xAt(0.5), yAt(60)}, none, 1);
  CHECK(!editor.dragging());

  // A clip that goes closes the editor; a new project does too.
  editor.open(rig.clip);
  const QSignalSpy changed(&editor, &ClipEditorController::clipChanged);
  REQUIRE(rig.document.perform(
      "rename", model::SetClipProperty{.clip = rig.clip,
                                       .property = model::NameValue{"x"}}));
  CHECK(changed.count() == 1);
  CHECK(editor.clipName() == "x");
  // Other edits leave it alone.
  REQUIRE(rig.document.perform(
      "other", model::SetClipProperty{.clip = audio,
                                      .property = model::NameValue{"y"}}));
  CHECK(changed.count() == 1);
  REQUIRE(rig.document.perform("remove", model::RemoveClip{rig.clip}));
  CHECK(!editor.hasClip());
  CHECK(editor.clipName().isEmpty());
  CHECK(editor.notes().empty());
  editor.open(audio);
  Q_EMIT rig.document.projectReset();
  CHECK(!editor.hasClip());
  // Without a clip, edits change nothing for it.
  REQUIRE(rig.document.perform(
      "other", model::SetClipProperty{.clip = audio,
                                      .property = model::NameValue{"z"}}));
  CHECK(!editor.hasClip());
}

TEST_CASE("the clip editor knows what is where", "[ui][editor]") {
  Rig const rig;
  const ClipEditorController &editor = rig.editor;
  using Area = ClipEditorController::Hit::Area;
  using Zone = ClipEditorController::Hit::Zone;
  CHECK(editor.keyboardWidth() == keyboard);
  CHECK(editor.rulerHeight() == 24.0);
  CHECK(editor.laneHeight() == 64.0);
  CHECK(editor.keyHeight() == key);
  CHECK(editor.notesBottom() == laneTop);
  CHECK(editor.pitchAt(yAt(60)) == 60);
  CHECK(editor.yOf(84) == Approx(24.0));
  CHECK(editor.xOf(beat(2)) == Approx(xAt(2)));
  CHECK(editor.visiblePitches() == std::pair{58, 85});

  CHECK(editor.hitAt({10.0, 10.0}).area == Area::Ruler);
  auto hit = editor.hitAt({10.0, yAt(61)});
  CHECK(hit.area == Area::Keyboard);
  CHECK(hit.pitch == 61);
  CHECK(editor.hitAt({10.0, laneTop + 5.0}).area == Area::None);
  hit = editor.hitAt({xAt(0.5), yAt(60)});
  CHECK(hit.area == Area::Notes);
  CHECK(hit.note == rig.note(60).id);
  CHECK(hit.zone == Zone::Body);
  CHECK(editor.hitAt({xAt(0) + 1.0, yAt(60)}).zone == Zone::Start);
  CHECK(editor.hitAt({xAt(1) - 1.0, yAt(60)}).zone == Zone::End);
  CHECK(!editor.hitAt({xAt(1.5), yAt(60)}).note.assigned());
  hit = editor.hitAt({xAt(1) + 2.0, laneTop + 30.0});
  CHECK(hit.area == Area::Lane);
  CHECK(hit.note == rig.note(62).id);
  CHECK(!editor.hitAt({xAt(1.5), laneTop + 30.0}).note.assigned());

  CHECK(editor.cursorAt({xAt(0.5), yAt(60)}) == Qt::OpenHandCursor);
  CHECK(editor.cursorAt({xAt(1) - 1.0, yAt(60)}) == Qt::SizeHorCursor);
  CHECK(editor.cursorAt({xAt(1) + 2.0, laneTop + 30.0}) == Qt::SizeVerCursor);
  CHECK(editor.cursorAt({xAt(1.5), yAt(60)}) == Qt::ArrowCursor);
}

TEST_CASE("the clip editor zooms and scrolls", "[ui][editor]") {
  Rig rig;
  ClipEditorController &editor = rig.editor;
  const double start = editor.scrollY();
  editor.wheel({0.0, -120.0}, {}, none);
  CHECK(editor.scrollY() == Approx(start + 48.0));
  editor.wheel({0.0, -12000.0}, {}, none);
  CHECK(editor.scrollY() == Approx((128 * key) - (laneTop - 24.0)));
  editor.wheel({0.0, 120.0}, {}, Qt::ShiftModifier);
  CHECK(editor.scale().left() == 0.0);
  editor.wheel({0.0, -120.0}, {}, Qt::ShiftModifier);
  CHECK(editor.scale().x(model::TickPosition{0}) == Approx(-48.0));
  editor.wheel({0.0, 120.0}, {keyboard + 100.0, 50.0}, Qt::ControlModifier);
  CHECK(editor.scale().pixelsPerQuarter() == Approx(beatPx * 1.25));
  editor.zoomOut();
  editor.zoomIn();
  CHECK(editor.scale().pixelsPerQuarter() == Approx(beatPx * 1.25));
  rig.appearance.larger();
  CHECK(editor.keyHeight() == std::round(1.5 * 9.0));

  CHECK(editor.snapText() == "Snap 1/16, following the zoom");
  editor.snapFiner();
  CHECK(editor.snapText() == "Snap 1/32");
  editor.snapCoarser();
  editor.snapOff();
  CHECK(editor.snapText() == "Snap off");
  editor.snapFollowZoom();
  CHECK(editor.snap().mode == ui::Snap::Mode::FollowZoom);
}

TEST_CASE("notes are selected by clicks and rubber bands", "[ui][editor]") {
  Rig rig;
  ClipEditorController &editor = rig.editor;
  const QPointF on60(xAt(0.5), yAt(60));
  const QPointF on62(xAt(1.5), yAt(62));
  editor.press(on60, none, 1);
  editor.release(on60, none);
  CHECK(editor.selection() == std::vector{rig.note(60).id});
  editor.press(on62, Qt::ShiftModifier, 1);
  editor.release(on62, Qt::ShiftModifier);
  CHECK(editor.selectedCount() == 2);
  editor.press(on62, Qt::ControlModifier, 1);
  editor.release(on62, Qt::ControlModifier);
  CHECK(editor.selectedCount() == 1);
  editor.press(on62, Qt::ControlModifier, 1);
  editor.release(on62, Qt::ControlModifier);
  editor.press(on62, none, 1);
  editor.release(on62, none);
  CHECK(editor.selection() == std::vector{rig.note(62).id});
  editor.press(on62, Qt::ShiftModifier, 1);
  editor.release(on62, Qt::ShiftModifier);
  CHECK(editor.selectedCount() == 1);
  // An empty place clears the selection, unless with a modifier.
  editor.press({xAt(6), yAt(70)}, Qt::ShiftModifier, 1);
  editor.release({xAt(6), yAt(70)}, Qt::ShiftModifier);
  CHECK(editor.selectedCount() == 1);
  editor.press({xAt(6), yAt(70)}, none, 1);
  editor.release({xAt(6), yAt(70)}, none);
  CHECK(editor.selection().empty());
  // Nothing happens on the keyboard, the ruler, or an empty lane.
  editor.press({10.0, yAt(60)}, none, 1);
  editor.press({xAt(1), 10.0}, none, 1);
  editor.press({xAt(1.5), laneTop + 30.0}, none, 1);
  CHECK(!editor.dragging());

  // A rubber band over 62 and 64, then one over 60 added with Shift.
  editor.press({xAt(1.2), yAt(66)}, none, 1);
  editor.move({xAt(2.5), yAt(61)}, none);
  REQUIRE(editor.rubberBand().has_value());
  CHECK(editor.selectedCount() == 2);
  editor.release({xAt(2.5), yAt(61)}, none);
  CHECK(!editor.rubberBand().has_value());
  editor.press({xAt(0.2), yAt(59)}, Qt::ShiftModifier, 1);
  editor.move({xAt(0.4), yAt(61)}, Qt::ShiftModifier);
  CHECK(editor.selectedCount() == 3);
  editor.cancelDrag();
  CHECK(editor.selectedCount() == 2);
  editor.selectAll();
  CHECK(editor.selectedCount() == 3);
  editor.clearSelection();
  CHECK(editor.selection().empty());
  editor.move(on60, none);
  editor.release(on60, none);
  CHECK(editor.selection().empty());
}

TEST_CASE("dragging notes moves them in time and pitch as one step",
          "[ui][editor]") {
  Rig rig;
  ClipEditorController &editor = rig.editor;
  SECTION("snapped, then without snapping") {
    rig.drag({xAt(0.5), yAt(60)}, {xAt(1.55), yAt(65)});
    CHECK(rig.note(65).start == beat(1));
    CHECK(rig.document.undoText() == "Undo Move Notes");
    CHECK(rig.count() == 3);
    rig.drag({xAt(1.5), yAt(65)}, {xAt(1.5) + 6.0, yAt(65)}, Qt::AltModifier);
    CHECK(rig.note(65).start == model::TickPosition{quarter + (quarter / 8)});
    rig.document.undo();
    rig.document.undo();
    CHECK(rig.note(60).start == model::TickPosition{0});
  }
  SECTION("never before the start nor out of range") {
    rig.drag({xAt(0.5), yAt(60)}, {xAt(-3), yAt(60)});
    CHECK(rig.note(60).start == model::TickPosition{0});
    editor.select({rig.note(64).id});
    editor.transpose(100);
    CHECK(editor.notes().back().pitch == 127);
    editor.transpose(-200);
    CHECK(editor.notes().back().pitch == 0);
  }
  SECTION("onto another of the same pitch, which is cut") {
    rig.drag({xAt(1.5), yAt(62)}, {xAt(1.5), yAt(64)});
    REQUIRE(rig.count() == 3);
    CHECK(std::ranges::count(editor.notes(), 64, &model::Note::pitch) == 2);
    // Moved onto 64's start, the one not moved goes.
    rig.drag({xAt(1.5), yAt(64)}, {xAt(2.5), yAt(64)});
    CHECK(rig.count() == 2);
  }
  SECTION("with Ctrl, copying them and selecting the copies") {
    rig.drag({xAt(0.5), yAt(60)}, {xAt(4.5), yAt(60)}, Qt::ControlModifier);
    CHECK(rig.count() == 4);
    REQUIRE(editor.selectedCount() == 1);
    CHECK(editor.selection().front() != rig.note(60).id);
    CHECK(rig.document.undoText() == "Undo Copy Notes");
  }
  SECTION("and Escape puts them back") {
    editor.press({xAt(0.5), yAt(60)}, none, 1);
    editor.move({xAt(3.5), yAt(70)}, none);
    CHECK(editor.dragging());
    CHECK(rig.note(70).start == beat(3));
    // Keyboard edits wait for the drag.
    editor.nudge(1);
    CHECK(rig.note(70).start == beat(3));
    editor.cancelDrag();
    CHECK(rig.note(60).start == model::TickPosition{0});
    editor.release({xAt(3.5), yAt(70)}, none);
    CHECK(rig.note(60).start == model::TickPosition{0});
  }
}

TEST_CASE("dragging a note's ends changes its length", "[ui][editor]") {
  Rig rig;
  ClipEditorController &editor = rig.editor;
  rig.drag({xAt(1) - 1.0, yAt(60)}, {xAt(1.5), yAt(60)});
  CHECK(rig.note(60).length == model::TickDuration{(quarter * 3) / 2});
  CHECK(rig.document.undoText() == "Undo Change Note Length");
  rig.drag({xAt(1.5) - 1.0, yAt(60)}, {xAt(-5), yAt(60)});
  CHECK(rig.note(60).length == model::TickDuration{quarter / 4});
  // From the start: later, then back, never before zero.
  rig.drag({xAt(2) + 1.0, yAt(64)}, {xAt(3), yAt(64)});
  CHECK(rig.note(64).start == beat(3));
  CHECK(rig.note(64).length == beats(1));
  rig.drag({xAt(3) + 1.0, yAt(64)}, {xAt(-2), yAt(64)});
  CHECK(rig.note(64).start == model::TickPosition{0});
  CHECK(rig.note(64).length == beats(4));
  rig.drag({xAt(0) + 1.0, yAt(64)}, {xAt(9), yAt(64)});
  CHECK(rig.note(64).start ==
        model::TickPosition{(quarter * 4) - (quarter / 4)});
  editor.clearSelection();
}

TEST_CASE("dragging in the velocity lane changes velocities", "[ui][editor]") {
  Rig rig;
  ClipEditorController &editor = rig.editor;
  // 60 pixels of lane are the whole range.
  rig.drag({xAt(1) + 2.0, laneTop + 40.0}, {xAt(1) + 2.0, laneTop + 10.0});
  CHECK(rig.note(62).velocity == 50 + 64);
  CHECK(rig.document.undoText() == "Undo Change Velocity");
  editor.select({rig.note(60).id, rig.note(62).id});
  rig.drag({xAt(0) + 2.0, laneTop + 40.0}, {xAt(0) + 2.0, laneTop + 1000.0});
  CHECK(rig.note(60).velocity == 1);
  CHECK(rig.note(62).velocity == 1);
  CHECK(rig.note(64).velocity == 100);
  rig.drag({xAt(0) + 2.0, laneTop + 40.0}, {xAt(0) + 2.0, laneTop - 1000.0});
  CHECK(rig.note(62).velocity == 127);
}

TEST_CASE("double-clicks draw notes", "[ui][editor]") {
  Rig rig;
  ClipEditorController &editor = rig.editor;
  editor.press({xAt(5.3), yAt(67)}, none, 2);
  REQUIRE(rig.count() == 4);
  CHECK(rig.note(67).start ==
        model::TickPosition{(5 * quarter) + (quarter / 4)});
  CHECK(rig.note(67).length == model::TickDuration{quarter / 4});
  CHECK(rig.note(67).velocity == 100);
  CHECK(editor.selection() == std::vector{rig.note(67).id});
  CHECK(rig.document.undoText() == "Undo Draw Note");
  // Alt draws where the pointer is; snap off draws a sixteenth.
  editor.snapOff();
  editor.press({xAt(6) + 6.0, yAt(68)}, none, 2);
  CHECK(rig.note(68).start ==
        model::TickPosition{(6 * quarter) + (quarter / 8)});
  CHECK(rig.note(68).length == model::TickDuration{quarter / 4});
  // On a note, and in the lane, nothing is drawn.
  editor.press({xAt(0.5), yAt(60)}, none, 2);
  editor.press({xAt(9), laneTop + 30.0}, none, 2);
  CHECK(rig.count() == 5);
}

TEST_CASE("note commands act on the selection", "[ui][editor]") {
  Rig rig;
  ClipEditorController &editor = rig.editor;
  editor.deleteSelection();
  editor.duplicateSelection();
  editor.nudge(1);
  editor.transpose(1);
  CHECK(rig.count() == 3);

  editor.select({rig.note(60).id, rig.note(62).id});
  editor.duplicateSelection();
  CHECK(rig.count() == 5);
  CHECK(editor.selectedCount() == 2);
  CHECK(rig.document.undoText() == "Undo Duplicate Notes");
  // The copy of 62 lands on beat 3, inside 64? No: 64 is a different pitch.
  editor.nudge(2);
  CHECK(rig.document.undoText() == "Undo Move Notes");
  editor.nudge(0);
  editor.transpose(12);
  CHECK(rig.document.undoText() == "Undo Transpose Notes");
  editor.transpose(0);
  editor.deleteSelection();
  CHECK(rig.count() == 3);
  CHECK(rig.document.undoText() == "Undo Delete Notes");

  // Quantising moves starts to the grid: every note when none is selected.
  REQUIRE(rig.document.perform(
      "off grid",
      model::SetNotes{.clip = rig.clip, .notes = {[&] {
                                          model::Note moved = rig.note(64);
                                          moved.start = {(2 * quarter) + 100};
                                          return moved;
                                        }()}}));
  editor.clearSelection();
  editor.quantise();
  CHECK(rig.note(64).start == beat(2));
  CHECK(rig.document.undoText() == "Undo Quantise Notes");
  editor.select({rig.note(60).id});
  editor.nudge(-1);
  CHECK(rig.note(60).start == model::TickPosition{0});
  editor.open(model::ClipId{});
  editor.quantise();
  editor.deleteSelection();
  CHECK(rig.document.undoText() == "Undo Quantise Notes");
}

TEST_CASE("a note tile draws notes and their velocities",
          "[ui][editor][view]") {
  const std::vector<model::Note> notes{
      {
          .id = model::NoteId{1},
          .pitch = 127,
          .start = {},
          .length = beats(1),
          .velocity = 127,
      },
      {
          .id = model::NoteId{2},
          .pitch = 0,
          .start = beat(30),
          .length = beats(4),
          .velocity = 1,
      },
      {
          .id = model::NoteId{3},
          .pitch = 60,
          .start = beat(60),
          .length = beats(1),
          .velocity = 64,
      },
  };
  const ui::NoteTileInput input{
      .notes = &notes,
      .pixelsPerTick = 32.0 / static_cast<double>(quarter),
      .keyHeight = 10.0,
      .laneHeight = 64.0,
      .colour = QColor(0, 0, 255),
      .selected = QColor(255, 0, 0),
      .isSelected = [](model::NoteId note) { return note.value == 2; },
  };
  ui::NoteTile tile;
  ui::buildNoteTile(input, 0, tile);
  // Note 2 starts at 960 and runs past the tile's end at 1024.
  CHECK(tile.count == 2);
  CHECK(tile.notes.quad(0) == QRectF(0.0, 1.0, 32.0, 8.0));
  CHECK(tile.notes.colourOf(0).a == 255);
  CHECK(tile.velocities.quad(0) == QRectF(0.0, 2.0, 6.0, 60.0));
  // Selected: a fill and a frame of three sides, the tile cutting the right.
  CHECK(tile.notes.quadCount() == 1 + 1 + 3);
  CHECK(tile.notes.colourOf(1) == ui::Rgba{.r = 255, .g = 0, .b = 0, .a = 255});
  ui::buildNoteTile(input, 1, tile);
  CHECK(tile.count == 2);
  // Its velocity bar is in the tile of its start only.
  CHECK(tile.velocities.quadCount() == 1);
  ui::buildNoteTile(input, 5, tile);
  CHECK(tile.count == 0);
}

TEST_CASE("the note editor's item builds tiles of time", "[ui][editor][view]") {
  lina::ui::testing::enterHeadless("note-editor");
  const lina::ui::testing::GuiApplication app;
  const lina::ui::testing::DeferredDeletes deferred;
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  lina::ui::testing::FakeOverviews overviews;
  ui::Shell shell{playback, files, "LINA test", QString(), &overviews};
  QQuickWindow window;
  window.resize(800, 400);
  auto item = std::make_unique<ui::NoteEditorView>(window.contentItem());
  ui::NoteEditorView *view = item.release();
  view->setSize({800, 400});
  view->setShell(&shell);
  window.show();
  REQUIRE(QTest::qWaitForWindowExposed(&window));

  shell.run("track.addMidi");
  const model::TrackId track = shell.document()->project().tracks.front().id;
  REQUIRE(shell.document()->perform(
      "clip",
      model::AddClip{.container = track,
                     .clip = model::testing::makeMidiClip(
                         {}, beats(64),
                         {model::testing::makeNote(60, beat(0), beats(1)),
                          model::testing::makeNote(72, beat(40), beats(1))})}));
  const model::ClipId clip =
      shell.document()->project().tracks.front().arrangement.front().id;
  shell.arrangement()->select({clip});
  CHECK(shell.editor()->clipId() == clip);
  window.grabWindow();
  CHECK(view->tileCount() == 2);
  REQUIRE(view->tile(0) != nullptr);
  CHECK(view->tile(0)->count == 1);
  CHECK(!view->keyLabels().empty());
  CHECK(view->keyLabels().front().text.startsWith(QLatin1Char('C')));
  CHECK(!view->rulerMesh().empty());
  CHECK(!view->keyboardMesh().empty());
  const int built = view->tilesBuilt();

  // Scrolling by pitch builds nothing; by time, a column.
  shell.editor()->scrollBy(0.0, 60.0);
  window.grabWindow();
  CHECK(view->tilesBuilt() == built);
  shell.editor()->scrollBy(1'100.0, 0.0);
  window.grabWindow();
  CHECK(view->tilesBuilt() == built + 1);
  REQUIRE(view->tile(2) != nullptr);
  CHECK(view->tile(2)->count == 0);
  CHECK(view->tile(1)->count == 1);
  // An edit of the clip rebuilds the tiles in sight.
  shell.editor()->selectAll();
  window.grabWindow();
  CHECK(view->tilesBuilt() > built + 1);
  // Opening the clip from the arrangement shows the editor pane.
  shell.arrangement()->press({10.0, 10.0}, Qt::NoModifier, 2);
  CHECK(shell.workspace()->clipVisible());
  CHECK(shell.workspace()->focusedPane() == ui::Workspace::Pane::Clip);
}
