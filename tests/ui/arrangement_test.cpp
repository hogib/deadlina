// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arrangement: its controller driven by pointer and commands without a
// window, and its scene-graph item drawn in an offscreen window.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lina/model/command.hpp"
#include "lina/ui/appearance.hpp"
#include "lina/ui/arrangement_controller.hpp"
#include "lina/ui/arrangement_tiles.hpp"
#include "lina/ui/arrangement_view.hpp"
#include "lina/ui/automation_controller.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/testing/fake_overviews.hpp"
#include "lina/ui/testing/fake_playback.hpp"
#include "lina/ui/testing/headless.hpp"
#include "lina/ui/transport_controller.hpp"
#include "support/builders.hpp"

#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>

#include <algorithm>

namespace model = lina::model;
namespace ui = lina::ui;
using Catch::Approx;
using model::testing::beat;
using model::testing::beats;
using ui::ArrangementController;

namespace {

constexpr std::int64_t quarter = model::ticksPerQuarter;
constexpr auto none = Qt::NoModifier;
/// At the start: 24 pixels a beat, tracks 56 pixels tall.
constexpr double beatPx = 24.0;
constexpr double row = 56.0;

/// Adds a track at the end and gives its identity.
model::TrackId addTrack(ui::DocumentController &document,
                        model::TrackKind kind) {
  REQUIRE(document.perform(
      "track", model::AddTrack{.kind = kind,
                               .name = "t",
                               .index = document.project().tracks.size()}));
  return document.project().tracks.back().id;
}

/// A document with two MIDI tracks and an audio track, and on the first two
/// MIDI clips of four beats at beats 0 and 8.
struct Rig {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  ui::DocumentController document{playback, files, "LINA test"};
  ui::TransportController transport{document, playback};
  ui::Appearance appearance;
  ui::AutomationController automation{document, transport, playback};
  ArrangementController arrangement{document, transport, automation,
                                    appearance};
  model::TrackId midi{addTrack(document, model::TrackKind::Midi)};
  model::TrackId midi2{addTrack(document, model::TrackKind::Midi)};
  model::TrackId audio{addTrack(document, model::TrackKind::Audio)};
  model::ClipId first;
  model::ClipId second;

  Rig() {
    first = add(midi, 0, 4);
    second = add(midi, 8, 4);
    arrangement.setViewport({800.0, 300.0});
  }

  model::ClipId add(model::TrackId track, std::int64_t at,
                    std::int64_t length) {
    REQUIRE(document.perform(
        "clip", model::AddClip{.container = track,
                               .clip = model::testing::makeMidiClip(
                                   beat(at), beats(length))}));
    for (const model::Clip &clip :
         model::findTrack(document.project(), track)->arrangement) {
      if (clip.extent.position == beat(at)) {
        return clip.id;
      }
    }
    return {};
  }

  [[nodiscard]] const model::Clip *clip(model::ClipId id) const {
    return model::findClip(document.project(), id).clip;
  }

  [[nodiscard]] std::vector<std::pair<std::int64_t, std::int64_t>>
  beatsOf(model::TrackId track) const {
    std::vector<std::pair<std::int64_t, std::int64_t>> result;
    for (const model::Clip &clip :
         model::findTrack(document.project(), track)->arrangement) {
      result.emplace_back(clip.extent.position.ticks / quarter,
                          clip.end().ticks / quarter);
    }
    return result;
  }

  void drag(QPointF from, QPointF to, Qt::KeyboardModifiers modifiers = none) {
    arrangement.press(from, modifiers, 1);
    arrangement.move((from + to) / 2, modifiers);
    arrangement.move(to, modifiers);
    arrangement.release(to, modifiers);
  }
};

using Pairs = std::vector<std::pair<std::int64_t, std::int64_t>>;

} // namespace

TEST_CASE("the arrangement's view zooms, scrolls and sizes its rows",
          "[ui][arrangement]") {
  Rig rig;
  ArrangementController &view = rig.arrangement;
  const QSignalSpy changed(&view, &ArrangementController::viewChanged);
  CHECK(view.trackHeight() == row);
  CHECK(view.rulerHeight() == 24.0);
  CHECK(view.contentHeight() == 3 * row);
  CHECK(view.rowAt(10.0) == 0);
  CHECK(view.rowAt(row + 1) == 1);
  CHECK(view.rowAt((3 * row) + 1) == -1);
  CHECK(view.rowAt(-5.0) == -1);
  CHECK(view.rowTop(2) == 2 * row);
  CHECK(view.visibleRows() == std::pair{0, 3});

  view.zoomIn();
  CHECK(view.scale().pixelsPerQuarter() == Approx(beatPx * 1.25));
  view.zoomOut();
  CHECK(view.scale().pixelsPerQuarter() == Approx(beatPx));
  view.setViewport({800.0, 300.0});
  view.setViewport({800.0, 100.0});
  CHECK(view.visibleRows() == std::pair{0, 2});

  // Up and down, sideways with Shift or a sideways wheel, zoom with Ctrl.
  view.wheel({0.0, -120.0}, {}, none);
  CHECK(view.scrollY() == Approx(48.0));
  view.wheel({0.0, -1200.0}, {}, none);
  CHECK(view.scrollY() == Approx((3 * row) - 100.0));
  CHECK(view.visibleRows() == std::pair{1, 3});
  view.wheel({0.0, -120.0}, {}, Qt::ShiftModifier);
  CHECK(view.scale().x(model::TickPosition{0}) == Approx(-48.0));
  view.wheel({120.0, 0.0}, {}, none);
  CHECK(view.scale().x(model::TickPosition{0}) == Approx(0.0));
  view.wheel({0.0, 120.0}, {100.0, 0.0}, Qt::ControlModifier);
  CHECK(view.scale().pixelsPerQuarter() == Approx(beatPx * 1.25));

  view.tallerTracks();
  CHECK(view.trackHeight() == row + 8.0);
  for (int step = 0; step < 30; ++step) {
    view.tallerTracks();
  }
  CHECK(view.trackHeight() == 24 * 8.0);
  for (int step = 0; step < 30; ++step) {
    view.shorterTracks();
  }
  CHECK(view.trackHeight() == 4.0);
  CHECK(view.scrollY() == 0.0);
  rig.appearance.larger();
  CHECK(view.trackHeight() == std::round(0.5 * 8.0 * 1.125));
  CHECK(changed.count() > 10);

  // A new project puts the view back.
  view.zoomIn();
  Q_EMIT rig.document.projectReset();
  CHECK(view.scale().pixelsPerQuarter() == Approx(beatPx));
}

TEST_CASE("the arrangement follows the playhead until scrolled by hand",
          "[ui][arrangement]") {
  Rig rig;
  ArrangementController &view = rig.arrangement;
  const QSignalSpy follow(&view, &ArrangementController::followChanged);
  // Not following: nothing moves.
  view.followTo(beat(100));
  CHECK(view.scale().left() == 0.0);
  view.setFollowPlayhead(true);
  view.setFollowPlayhead(true);
  CHECK(follow.count() == 1);
  // In sight: stays.
  view.followTo(beat(10));
  CHECK(view.scale().left() == 0.0);
  // Past 90% of the width: the page turns so it is 10% in.
  view.followTo(beat(31));
  CHECK(view.scale().x(beat(31)) == Approx(80.0));
  // Behind the left edge (a loop jumped back): turns too.
  view.followTo(beat(0));
  CHECK(view.scale().left() == 0.0);
  view.scrollBy(10.0, 0.0);
  view.followTo(beat(100));
  CHECK(view.scale().x(beat(100)) > 800.0);
  // Playback starting again resumes following, through the transport.
  rig.transport.play();
  rig.playback.position = beat(100);
  rig.transport.poll();
  CHECK(view.scale().x(beat(100)) == Approx(80.0));
  view.setFollowPlayhead(false);
  CHECK(!view.followPlayhead());
}

TEST_CASE("arrangement snapping can be set and says what it is",
          "[ui][arrangement]") {
  Rig rig;
  ArrangementController &view = rig.arrangement;
  CHECK(view.snapText() == "Snap 1/8, following the zoom");
  view.snapFiner();
  CHECK(view.snapText() == "Snap 1/16");
  view.snapCoarser();
  view.snapCoarser();
  CHECK(view.snapGrid() == model::TickDuration{quarter});
  view.snapOff();
  CHECK(view.snapText() == "Snap off");
  CHECK(!view.snapGrid().has_value());
  view.snapFollowZoom();
  view.zoomOut();
  view.zoomOut();
  view.zoomOut();
  view.zoomOut();
  CHECK(view.snapText() == "Snap 1 bar, following the zoom");
  const QSignalSpy snap(&view, &ArrangementController::snapChanged);
  REQUIRE(rig.document.perform(
      "signature",
      model::SetProjectProperty{model::TimeSignatureValue{
          model::TimeSignature::make(3, 4).value_or(model::TimeSignature{})}}));
  CHECK(snap.count() == 1);
}

TEST_CASE("clicks select clips and set the start marker", "[ui][arrangement]") {
  Rig rig;
  ArrangementController &view = rig.arrangement;
  const QSignalSpy selection(&view, &ArrangementController::selectionChanged);
  const QPointF onFirst(2 * beatPx, row / 2);
  const QPointF onSecond(10 * beatPx, row / 2);

  view.press(onFirst, none, 1);
  CHECK(view.selection() == std::vector{rig.first});
  view.release(onFirst, none);
  // Shift adds; Ctrl takes out again with a click.
  view.press(onSecond, Qt::ShiftModifier, 1);
  view.release(onSecond, Qt::ShiftModifier);
  CHECK(view.selectedCount() == 2);
  view.press(onSecond, Qt::ControlModifier, 1);
  view.release(onSecond, Qt::ControlModifier);
  CHECK(view.selection() == std::vector{rig.first});
  view.press(onSecond, Qt::ControlModifier, 1);
  view.release(onSecond, Qt::ControlModifier);
  CHECK(view.selectedCount() == 2);
  // A plain click on one of several selected selects it alone.
  view.press(onSecond, none, 1);
  CHECK(view.selectedCount() == 2);
  view.release(onSecond, none);
  CHECK(view.selection() == std::vector{rig.second});
  // Shift on a selected clip keeps the selection as it is.
  view.press(onSecond, Qt::ShiftModifier, 1);
  view.release(onSecond, Qt::ShiftModifier);
  CHECK(view.selection() == std::vector{rig.second});

  // On empty lanes: a click clears the selection and sets the start marker
  // on the grid; Alt puts it exactly there; with Shift the selection stays.
  view.press({(5 * beatPx) + 5, row / 2}, none, 1);
  view.release({(5 * beatPx) + 5, row / 2}, none);
  CHECK(view.selection().empty());
  CHECK(rig.transport.startMarker() == beat(5));
  // The start marker is view state: no undo step.
  CHECK(rig.document.undoText() == "Undo clip");
  view.select({rig.first});
  view.press({(5 * beatPx) + 6, row * 1.5}, Qt::AltModifier | Qt::ShiftModifier,
             1);
  view.release({(5 * beatPx) + 6, row * 1.5},
               Qt::AltModifier | Qt::ShiftModifier);
  CHECK(view.selectedCount() == 1);
  CHECK(rig.transport.startMarker() ==
        model::TickPosition{(5 * quarter) + (6 * quarter / 24)});
  // The ruler sets it too; the same place again changes nothing.
  view.rulerPress(3 * beatPx, none);
  CHECK(rig.transport.startMarker() == beat(3));
  const QSignalSpy marker(&rig.transport,
                          &lina::ui::TransportController::startMarkerChanged);
  view.rulerPress((3 * beatPx) + 1, none);
  CHECK(marker.count() == 0);
  CHECK(selection.count() > 5);

  view.selectAll();
  CHECK(view.selectedCount() == 2);
  view.clearSelection();
  CHECK(view.selection().empty());
  // Moves and releases without a press do nothing.
  view.move(onFirst, none);
  view.release(onFirst, none);
  CHECK(view.selection().empty());
}

TEST_CASE("what is under the pointer decides the cursor", "[ui][arrangement]") {
  Rig rig;
  const ArrangementController &view = rig.arrangement;
  CHECK(view.cursorAt({2 * beatPx, 10.0}) == Qt::OpenHandCursor);
  CHECK(view.cursorAt({1.0, 10.0}) == Qt::SizeHorCursor);
  CHECK(view.cursorAt({(4 * beatPx) - 1.0, 10.0}) == Qt::SizeHorCursor);
  CHECK(view.cursorAt({6 * beatPx, 10.0}) == Qt::ArrowCursor);
  CHECK(view.cursorAt({20 * beatPx, 10.0}) == Qt::ArrowCursor);
  CHECK(view.cursorAt({2 * beatPx, 10 * row}) == Qt::ArrowCursor);
  const auto hit = view.hitAt({9 * beatPx, 10.0});
  CHECK(hit.clip == rig.second);
  CHECK(hit.track == rig.midi);
  CHECK(hit.zone == ArrangementController::Hit::Zone::Body);
}

TEST_CASE("dragging clips moves them as one step", "[ui][arrangement]") {
  Rig rig;
  ArrangementController &view = rig.arrangement;
  const QSignalSpy dragging(&view, &ArrangementController::draggingChanged);

  SECTION("in time, snapped, then without snapping") {
    rig.drag({2 * beatPx, 10.0}, {(3 * beatPx) + 5, 10.0});
    CHECK(rig.beatsOf(rig.midi) == Pairs{{1, 5}, {8, 12}});
    CHECK(rig.document.undoText() == "Undo Move Clips");
    CHECK(!view.dragging());
    rig.drag({2 * beatPx, 10.0}, {(2 * beatPx) + 6, 10.0}, Qt::AltModifier);
    CHECK(rig.clip(rig.first)->extent.position ==
          model::TickPosition{quarter + (quarter / 4)});
    rig.document.undo();
    rig.document.undo();
    CHECK(rig.beatsOf(rig.midi) == Pairs{{0, 4}, {8, 12}});
  }
  SECTION("not before the start of time") {
    rig.drag({2 * beatPx, 10.0}, {-50 * beatPx, 10.0});
    CHECK(rig.beatsOf(rig.midi) == Pairs{{0, 4}, {8, 12}});
  }
  SECTION("over another clip, trimming it") {
    rig.drag({2 * beatPx, 10.0}, {8 * beatPx, 10.0});
    CHECK(rig.beatsOf(rig.midi) == Pairs{{6, 10}, {10, 12}});
  }
  SECTION("to a track of the same kind, but not to one of another") {
    rig.drag({2 * beatPx, 10.0}, {2 * beatPx, row + 10.0});
    CHECK(rig.beatsOf(rig.midi2) == Pairs{{0, 4}});
    rig.drag({2 * beatPx, row + 10.0}, {2 * beatPx, (2 * row) + 10.0});
    CHECK(rig.beatsOf(rig.midi2) == Pairs{{0, 4}});
    CHECK(rig.beatsOf(rig.audio).empty());
    rig.drag({2 * beatPx, row + 10.0}, {2 * beatPx, -2 * row});
    CHECK(rig.beatsOf(rig.midi2) == Pairs{{0, 4}});
    CHECK(rig.beatsOf(rig.midi) == Pairs{{8, 12}});
  }
  SECTION("several at once") {
    view.selectAll();
    rig.drag({2 * beatPx, 10.0}, {4 * beatPx, 10.0});
    CHECK(rig.beatsOf(rig.midi) == Pairs{{2, 6}, {10, 14}});
    CHECK(view.selectedCount() == 2);
  }
  SECTION("with Ctrl, copying them and selecting the copies") {
    rig.drag({2 * beatPx, 10.0}, {14 * beatPx, 10.0}, Qt::ControlModifier);
    CHECK(rig.beatsOf(rig.midi) == Pairs{{0, 4}, {8, 12}, {12, 16}});
    REQUIRE(view.selectedCount() == 1);
    CHECK(view.selection().front() != rig.first);
    CHECK(rig.document.undoText() == "Undo Copy Clips");
  }
  SECTION("and Escape puts everything back") {
    view.press({2 * beatPx, 10.0}, none, 1);
    view.move({(2 * beatPx) + 2, 10.0}, none);
    CHECK(rig.beatsOf(rig.midi) == Pairs{{0, 4}, {8, 12}});
    view.move({5 * beatPx, 10.0}, none);
    CHECK(view.dragging());
    CHECK(rig.beatsOf(rig.midi) == Pairs{{3, 7}, {8, 12}});
    view.cancelDrag();
    CHECK(rig.beatsOf(rig.midi) == Pairs{{0, 4}, {8, 12}});
    view.release({5 * beatPx, 10.0}, none);
    CHECK(rig.beatsOf(rig.midi) == Pairs{{0, 4}, {8, 12}});
    // A copy cancelled leaves the selection as it was.
    view.press({10 * beatPx, 10.0}, Qt::ControlModifier, 1);
    view.move({15 * beatPx, 10.0}, Qt::ControlModifier);
    view.cancelDrag();
    CHECK(rig.beatsOf(rig.midi) == Pairs{{0, 4}, {8, 12}});
    CHECK(view.selection() == std::vector{rig.first});
  }
  CHECK(dragging.count() >= 2);
}

TEST_CASE("dragging a clip's ends trims it", "[ui][arrangement]") {
  Rig rig;
  ArrangementController &view = rig.arrangement;
  SECTION("the end, snapped, never shorter than one step") {
    rig.drag({(4 * beatPx) - 2, 10.0}, {(6 * beatPx) + 3, 10.0});
    CHECK(rig.beatsOf(rig.midi) == Pairs{{0, 6}, {8, 12}});
    CHECK(rig.document.undoText() == "Undo Trim Clip");
    rig.drag({(6 * beatPx) - 2, 10.0}, {-10 * beatPx, 10.0});
    CHECK(rig.clip(rig.first)->extent.length ==
          model::TickDuration{quarter / 2});
    // Over the next clip, which loses what it covers.
    rig.drag({(beatPx / 2) - 1, 10.0}, {10 * beatPx, 10.0});
    CHECK(rig.beatsOf(rig.midi) == Pairs{{0, 10}, {10, 12}});
  }
  SECTION("the start, which moves where the content starts") {
    rig.drag({(8 * beatPx) + 2, 10.0}, {9 * beatPx, 10.0});
    const model::Clip *clip = rig.clip(rig.second);
    CHECK(clip->extent.position == beat(9));
    CHECK(clip->extent.length == beats(3));
    CHECK(clip->extent.contentStart == beat(1));
    // Back out again, but no earlier than the content allows.
    rig.drag({(9 * beatPx) + 2, 10.0}, {5 * beatPx, 10.0});
    clip = rig.clip(rig.second);
    CHECK(clip->extent.position == beat(8));
    CHECK(clip->extent.contentStart == model::TickPosition{0});
    // Not past the end.
    rig.drag({(8 * beatPx) + 2, 10.0}, {30 * beatPx, 10.0});
    clip = rig.clip(rig.second);
    CHECK(clip->extent.position ==
          model::TickPosition{(12 * quarter) - (quarter / 2)});
  }
  SECTION("Escape puts the clip back") {
    view.press({(4 * beatPx) - 2, 10.0}, none, 1);
    view.move({7 * beatPx, 10.0}, none);
    CHECK(rig.beatsOf(rig.midi) == Pairs{{0, 7}, {8, 12}});
    view.cancelDrag();
    CHECK(rig.beatsOf(rig.midi) == Pairs{{0, 4}, {8, 12}});
  }
}

TEST_CASE("a rubber band selects the clips it touches", "[ui][arrangement]") {
  Rig rig;
  ArrangementController &view = rig.arrangement;
  const model::ClipId lower = rig.add(rig.midi2, 2, 2);
  view.press({1 * beatPx, row + 30.0}, none, 1);
  CHECK(!view.rubberBand().has_value());
  view.move({9 * beatPx, 10.0}, none);
  REQUIRE(view.rubberBand().has_value());
  CHECK(view.rubberBand().value_or(QRectF()) ==
        QRectF(QPointF(1 * beatPx, 10.0), QPointF(9 * beatPx, row + 30.0)));
  CHECK(view.selection() == std::vector{rig.first, rig.second, lower});
  view.move({5 * beatPx, row + 40.0}, none);
  CHECK(view.selection() == std::vector{lower});
  view.release({5 * beatPx, row + 40.0}, none);
  CHECK(!view.rubberBand().has_value());
  CHECK(view.selection() == std::vector{lower});
  // With Shift it adds; Escape gives back what was selected before.
  view.press({7 * beatPx, 5.0}, Qt::ShiftModifier, 1);
  view.move({9 * beatPx, 6.0}, Qt::ShiftModifier);
  CHECK(view.selectedCount() == 2);
  view.cancelDrag();
  CHECK(view.selection() == std::vector{lower});
  // A band below the last track selects nothing new.
  view.press({7 * beatPx, 250.0}, none, 1);
  view.move({30 * beatPx, 290.0}, none);
  CHECK(view.selection().empty());
  view.release({30 * beatPx, 290.0}, none);
}

TEST_CASE("double-clicks open clips and make MIDI clips", "[ui][arrangement]") {
  Rig rig;
  ArrangementController &view = rig.arrangement;
  const QSignalSpy opened(&view, &ArrangementController::clipOpened);
  view.press({10 * beatPx, 10.0}, none, 2);
  REQUIRE(opened.count() == 1);
  CHECK(opened.front().front().value<model::ClipId>() == rig.second);
  CHECK(view.selection() == std::vector{rig.second});
  // On an empty MIDI lane: a bar, from the grid line before the pointer.
  view.press({(20 * beatPx) + 10, row + 10.0}, none, 2);
  REQUIRE(rig.beatsOf(rig.midi2) == Pairs{{20, 24}});
  CHECK(rig.document.undoText() == "Undo New MIDI Clip");
  REQUIRE(view.selectedCount() == 1);
  const model::Clip *made = rig.clip(view.selection().front());
  REQUIRE(made != nullptr);
  CHECK(made->loop.enabled);
  CHECK(std::holds_alternative<model::MidiContent>(made->content));
  // Alt keeps it exactly where the pointer is.
  view.press({(30 * beatPx) + 12, row + 10.0}, Qt::AltModifier, 2);
  CHECK(rig.beatsOf(rig.midi2).back().first == 30);
  CHECK(rig.clip(view.selection().front())->extent.position ==
        model::TickPosition{(30 * quarter) + (quarter / 2)});
  // Over a clip it covers part of it.
  view.press({beatPx / 2, row + 10.0}, Qt::AltModifier, 2);
  CHECK(rig.beatsOf(rig.midi2).front() ==
        std::pair<std::int64_t, std::int64_t>{0, 4});
  // On an audio lane or past the tracks nothing is made.
  const auto steps = rig.document.undoText();
  view.press({5 * beatPx, (2 * row) + 10.0}, none, 2);
  view.press({5 * beatPx, 9 * row}, none, 2);
  CHECK(rig.beatsOf(rig.audio).empty());
  CHECK(rig.document.undoText() == steps);
  // A track that does not exist gets nothing.
  CHECK(!view.newMidiClip(model::TrackId{999}, beat(0)));
}

TEST_CASE("arrangement commands act on the selection", "[ui][arrangement]") {
  Rig rig;
  ArrangementController &view = rig.arrangement;
  // Without a selection they do nothing.
  view.deleteSelection();
  view.duplicateSelection();
  view.nudge(1);
  CHECK(rig.beatsOf(rig.midi) == Pairs{{0, 4}, {8, 12}});

  view.selectAll();
  view.duplicateSelection();
  CHECK(rig.beatsOf(rig.midi) == Pairs{{0, 4}, {8, 12}, {12, 16}, {20, 24}});
  CHECK(view.selectedCount() == 2);
  CHECK(!view.isSelected(rig.first));
  CHECK(rig.document.undoText() == "Undo Duplicate Clips");

  view.select({rig.second});
  view.snapCoarser();
  view.snapCoarser();
  REQUIRE(view.snapGrid() == model::TickDuration{quarter * 4});
  view.nudge(-1);
  CHECK(rig.beatsOf(rig.midi).at(1) ==
        std::pair<std::int64_t, std::int64_t>{4, 8});
  view.nudge(0);
  // Not before zero: moving the first clip earlier does nothing.
  view.select({rig.first});
  view.nudge(-1);
  CHECK(rig.beatsOf(rig.midi).front() ==
        std::pair<std::int64_t, std::int64_t>{0, 4});
  view.snapOff();
  view.nudge(2);
  CHECK(rig.clip(rig.first)->extent.position == beat(2));

  view.select({rig.first, rig.second});
  view.deleteSelection();
  CHECK(rig.document.undoText() == "Undo Delete Clips");
  CHECK(view.selection().empty());
  rig.document.undo();
  CHECK(view.selection().empty());
  view.select({rig.first});
  view.deleteSelection();
  CHECK(rig.document.undoText() == "Undo Delete Clip");
}

TEST_CASE("the selection drops clips that leave the arrangement",
          "[ui][arrangement]") {
  Rig rig;
  ArrangementController &view = rig.arrangement;
  REQUIRE(
      rig.document.perform("scene", model::AddScene{.name = "s", .index = 0}));
  view.selectAll();
  const model::SlotId slot =
      model::findTrack(rig.document.project(), rig.midi)->slots.front().id;
  REQUIRE(rig.document.perform(
      "to slot",
      model::MoveClip{.clip = rig.first, .container = slot, .position = {}}));
  CHECK(view.selection() == std::vector{rig.second});
  view.press({10 * beatPx, 10.0}, none, 1);
  view.move({12 * beatPx, 10.0}, none);
  CHECK(view.dragging());
  rig.document.requestNew();
  // The new project waits for an answer about the unsaved changes.
  rig.document.prompt()->answer(1);
  CHECK(!view.dragging());
  CHECK(view.selection().empty());
}

namespace {

/// A shell in an offscreen window with the arrangement's item filling it.
struct ViewRig {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  lina::ui::testing::FakeOverviews overviews;
  ui::Shell shell{playback, files, "LINA test", QString(), &overviews};
  QQuickWindow window;
  ui::ArrangementView *view{nullptr};

  ViewRig() {
    window.resize(900, 400);
    auto item = std::make_unique<ui::ArrangementView>(window.contentItem());
    view = item.release();
    view->setSize({900, 400});
    view->setShell(&shell);
    window.show();
    REQUIRE(QTest::qWaitForWindowExposed(&window));
  }

  /// Draws a frame.
  void frame() { window.grabWindow(); }
};

} // namespace

TEST_CASE("the arrangement's item builds tiles in sight and rebuilds only "
          "what changed",
          "[ui][arrangement][view]") {
  lina::ui::testing::enterHeadless("arrangement-tiles");
  const lina::ui::testing::GuiApplication app;
  const lina::ui::testing::DeferredDeletes deferred;
  ViewRig rig;
  ui::Shell &shell = rig.shell;
  // Eight tracks of 56 pixels: two bands of four (tracks 0 to 3 and 4 to
  // 7), the fourth track an audio one.
  for (int index = 0; index < 8; ++index) {
    shell.run(index == 3 ? "track.addAudio" : "track.addMidi");
  }
  const auto &project = shell.document()->project();
  const model::TrackId midi = project.tracks.at(0).id;
  REQUIRE(shell.document()->perform(
      "clip",
      model::AddClip{.container = midi,
                     .clip = model::testing::makeMidiClip(beat(0), beats(4))}));
  REQUIRE(shell.document()->perform(
      "media", model::AddMedia{model::testing::makeMedia("media/a.wav")}));
  REQUIRE(shell.document()->perform(
      "audio",
      model::AddClip{.container = project.tracks.at(3).id,
                     .clip = model::testing::makeAudioClip(
                         project.media.front().id, beat(2), beats(4))}));
  rig.frame();
  // Two bands, columns 0 and 1 (one beyond the view).
  CHECK(ui::tracksPerBand(row) == 4);
  CHECK(rig.view->tileCount() == 4);
  CHECK(rig.view->tilesBuilt() == 4);
  CHECK(rig.view->clipsShown() == 2);
  const ui::TileContent *tile = rig.view->tile({.band = 0, .column = 0});
  REQUIRE(tile != nullptr);
  CHECK(tile->clips == 2);
  // The MIDI clip's body, then its four frame lines; then the audio clip
  // in the fourth row.
  REQUIRE(tile->mesh.quadCount() == 10);
  CHECK(tile->mesh.quad(0) == QRectF(0.0, 1.0, 96.0, row - 2));
  CHECK(tile->mesh.quad(5) == QRectF(48.0, (3 * row) + 1.0, 96.0, row - 2));
  REQUIRE(tile->labels.size() == 2);
  CHECK(tile->labels.front().text == "midi");
  CHECK(!rig.view->rulerLabels().empty());
  CHECK(rig.view->rulerLabels().front().text == "1");

  // The waveform arrives: only the band of the audio track is built again.
  REQUIRE(rig.overviews.waiting.size() == 1);
  rig.overviews.deliver(lina::ui::testing::FakeOverviews::square(96'000, 0.5F));
  rig.frame();
  CHECK(rig.view->tilesBuilt() == 6);
  tile = rig.view->tile({.band = 0, .column = 0});
  CHECK(tile->mesh.quadCount() > 90);

  // Selecting a clip rebuilds its band's tiles only, with a thicker frame.
  shell.arrangement()->select({project.tracks.at(0).arrangement.front().id});
  rig.frame();
  CHECK(rig.view->tilesBuilt() == 8);
  tile = rig.view->tile({.band = 0, .column = 0});
  CHECK(tile->mesh.quad(1).height() == 2.0);

  // An edit on a track of the second band rebuilds that band's tiles.
  REQUIRE(shell.document()->perform(
      "clip",
      model::AddClip{.container = project.tracks.at(6).id,
                     .clip = model::testing::makeMidiClip(beat(8), beats(4))}));
  rig.frame();
  CHECK(rig.view->tilesBuilt() == 10);
  CHECK(rig.view->tile({.band = 1, .column = 0})->clips == 1);

  // Scrolling that brings no new column in sight builds nothing; past a
  // column's edge, one column of tiles, and the one that left goes.
  shell.arrangement()->scrollBy(100.0, 0.0);
  rig.frame();
  CHECK(rig.view->tilesBuilt() == 10);
  shell.arrangement()->scrollBy(1'000.0, 0.0);
  rig.frame();
  CHECK(rig.view->tilesBuilt() == 12);
  CHECK(rig.view->tileCount() == 6);
  shell.arrangement()->scrollBy(1'100.0, 0.0);
  rig.frame();
  CHECK(rig.view->tilesBuilt() == 16);
  CHECK(rig.view->tileCount() == 8);
  // Zooming builds every tile in sight again.
  shell.arrangement()->zoomIn();
  rig.frame();
  CHECK(rig.view->tilesBuilt() > 16);
  // Rows too short for a line of text carry no names.
  for (int step = 0; step < 10; ++step) {
    shell.arrangement()->shorterTracks();
  }
  shell.arrangement()->scrollBy(-1e9, 0.0);
  rig.frame();
  CHECK(rig.view->tile({.band = 0, .column = 0})->labels.empty());
  CHECK(ui::tracksPerBand(4.0) == 64);
  CHECK(rig.view->playheadX() ==
        Approx(shell.arrangement()->scale().x(shell.transport()->position())));
  CHECK(rig.view->labelCount() >= 1);
  CHECK(!rig.view->backgroundMesh().empty());
  CHECK(!rig.view->rulerMesh().empty());
}
