// SPDX-License-Identifier: GPL-3.0-or-later
//
// The session grid: its controller driven by pointer and commands without a
// window against a fake engine, and its scene-graph item drawn in an
// offscreen window.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lina/model/command.hpp"
#include "lina/ui/appearance.hpp"
#include "lina/ui/arrangement_view.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/note_editor_view.hpp"
#include "lina/ui/session_controller.hpp"
#include "lina/ui/session_view.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/testing/fake_overviews.hpp"
#include "lina/ui/testing/fake_playback.hpp"
#include "lina/ui/testing/headless.hpp"
#include "lina/ui/transport_controller.hpp"
#include "support/builders.hpp"

#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>
#include <QWheelEvent>

#include <string>

namespace model = lina::model;
namespace ui = lina::ui;
using bridge = lina::bridge::SlotState;
using Catch::Approx;
using model::testing::beat;
using model::testing::beats;
using ui::SessionController;

namespace {

constexpr auto none = Qt::NoModifier;
/// At the usual size: header 40, footer 24, scene column 112, columns 112
/// wide, rows 28 tall.
constexpr double header = 40.0;
constexpr double sceneColumn = 112.0;
constexpr double column = 112.0;
constexpr double row = 28.0;

/// Two MIDI tracks and an audio track, three scenes; MIDI clips in the
/// first track's first two slots.
struct Rig {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  ui::DocumentController document{playback, files, "LINA test"};
  ui::TransportController transport{document, playback};
  ui::Appearance appearance;
  SessionController session{document, transport, playback, appearance};

  Rig() {
    for (const auto kind : {
             model::TrackKind::Midi,
             model::TrackKind::Midi,
             model::TrackKind::Audio,
         }) {
      REQUIRE(document.perform(
          "track", model::AddTrack{.kind = kind,
                                   .name = "t",
                                   .index = document.project().tracks.size()}));
    }
    for (std::size_t scene = 0; scene < 3; ++scene) {
      REQUIRE(document.perform("scene",
                               model::AddScene{.name = "s", .index = scene}));
    }
    put(0, 0, "a");
    put(0, 1, "b");
    session.setViewport({600.0, 300.0});
  }

  [[nodiscard]] const model::Slot &slot(int track, int scene) const {
    return document.project()
        .tracks.at(static_cast<std::size_t>(track))
        .slots.at(static_cast<std::size_t>(scene));
  }

  void put(int track, int scene, std::string name) {
    model::Clip clip = model::testing::makeMidiClip({}, beats(4));
    clip.name = std::move(name);
    const model::AddClip add{
        .container = slot(track, scene).id,
        .clip = std::move(clip),
    };
    REQUIRE(document.perform("clip", add));
  }

  /// The first letters of the clip names of a track's slots, "-" for an
  /// empty one.
  [[nodiscard]] std::string names(int track) const {
    std::string result;
    for (const model::Slot &each :
         document.project().tracks.at(static_cast<std::size_t>(track)).slots) {
      result += each.clip ? each.clip->name.substr(0, 1) : "-";
    }
    return result;
  }

  /// The middle of a slot's body.
  [[nodiscard]] static QPointF at(int track, int scene) {
    return {sceneColumn + (track * column) + (column / 2),
            header + (scene * row) + (row / 2)};
  }
  /// On a slot's launch control.
  [[nodiscard]] static QPointF launch(int track, int scene) {
    return {sceneColumn + (track * column) + 5.0,
            header + (scene * row) + (row / 2)};
  }

  void drag(QPointF from, QPointF to, Qt::KeyboardModifiers modifiers = none) {
    session.press(from, modifiers, 1);
    session.move((from + to) / 2, modifiers);
    session.move(to, modifiers);
    session.release(to, modifiers);
  }
};

} // namespace

TEST_CASE("the session grid knows what is where", "[ui][session]") {
  Rig const rig;
  const SessionController &session = rig.session;
  CHECK(session.headerHeight() == header);
  CHECK(session.footerHeight() == 24.0);
  CHECK(session.sceneWidth() == sceneColumn);
  CHECK(session.columnWidth() == column);
  CHECK(session.rowHeight() == row);
  // Three tracks and the master.
  CHECK(session.contentWidth() == 4 * column);
  CHECK(session.visibleColumns() == std::pair{0, 4});
  CHECK(session.contentHeight() == 3 * row);
  CHECK(session.sceneCount() == 3);
  CHECK(session.visibleTracks() == std::pair{0, 3});
  CHECK(session.visibleScenes() == std::pair{0, 3});

  using Area = SessionController::Hit::Area;
  auto hit = session.hitAt(Rig::at(1, 2));
  CHECK(hit.area == Area::Slot);
  CHECK(hit.track == 1);
  CHECK(hit.scene == 2);
  CHECK(!hit.launch);
  CHECK(session.hitAt(Rig::launch(1, 2)).launch);
  hit = session.hitAt({sceneColumn + 10.0, 5.0});
  CHECK(hit.area == Area::Header);
  CHECK(!hit.back);
  // Past the last column's header.
  CHECK(session.hitAt({sceneColumn + 5'000.0, 5.0}).area == Area::None);
  CHECK(session.hitAt({sceneColumn + 10.0, 290.0}).area == Area::Stop);
  CHECK(session.hitAt({10.0, 290.0}).area == Area::StopAll);
  hit = session.hitAt({5.0, header + row + 3.0});
  CHECK(hit.area == Area::Scene);
  CHECK(hit.scene == 1);
  CHECK(hit.launch);
  CHECK(!session.hitAt({50.0, header + row + 3.0}).launch);
  // The master's column has a header and nothing to launch or stop.
  const double master = sceneColumn + (3 * column) + 10.0;
  CHECK(session.hitAt({master, 5.0}).area == Area::Header);
  CHECK(session.hitAt({master, header + 5.0}).area == Area::None);
  CHECK(session.hitAt({master, 290.0}).area == Area::None);
  CHECK(session.hitAt({5.0, 5.0}).area == Area::None);
  CHECK(session.hitAt({5.0, header + (5 * row)}).area == Area::None);
  CHECK(session.hitAt({sceneColumn + (5 * column), 100.0}).area == Area::None);
  CHECK(session.hitAt({sceneColumn + 10.0, header + (5 * row)}).area ==
        Area::None);
}

TEST_CASE("the session grid scrolls inside its content", "[ui][session]") {
  Rig rig;
  SessionController &session = rig.session;
  session.setViewport({300.0, 120.0});
  session.setViewport({300.0, 120.0});
  session.wheel({0.0, -120.0}, none);
  CHECK(session.scrollY() == Approx((3 * row) - (120.0 - header - 24.0)));
  session.wheel({0.0, -120.0}, Qt::ShiftModifier);
  CHECK(session.scrollX() == Approx(48.0));
  session.wheel({-1200.0, 0.0}, none);
  CHECK(session.scrollX() == Approx((4 * column) - (300.0 - sceneColumn)));
  CHECK(session.visibleTracks() == std::pair{2, 3});
  // A track that is not there is nowhere to scroll to.
  const double scrolled = session.scrollX();
  session.reveal(model::TrackId{987'654});
  CHECK(session.scrollX() == scrolled);
  CHECK(session.visibleColumns() == std::pair{2, 4});
  CHECK(session.visibleScenes().second == 3);
  CHECK(session.columnLeft(1) ==
        Approx(sceneColumn + column - session.scrollX()));
  CHECK(session.rowTop(0) == Approx(header - session.scrollY()));
  rig.appearance.larger();
  CHECK(session.rowHeight() == std::round(3.5 * 9.0));
  Q_EMIT rig.document.projectReset();
  CHECK(session.scrollX() == 0.0);
}

TEST_CASE("the session grid launches and stops clips and scenes",
          "[ui][session]") {
  Rig rig;
  SessionController &session = rig.session;
  auto &requests = rig.playback.sessionRequests;
  const auto clip = [&](int track, int scene) {
    return std::to_string(rig.slot(track, scene).clip->id.value);
  };

  // A launch while stopped starts the transport.
  session.press(Rig::launch(0, 1), none, 1);
  REQUIRE(requests.size() == 1);
  CHECK(requests.back() == "launch clip " + clip(0, 1));
  CHECK(rig.transport.playing());
  // An empty slot's launch control launches nothing.
  session.press(Rig::launch(1, 1), none, 1);
  CHECK(requests.size() == 1);

  // A scene, and the next one becomes selected.
  session.press({5.0, header + 3.0}, none, 1);
  CHECK(requests.back() ==
        "launch scene " +
            std::to_string(rig.document.project().scenes.at(0).id.value));
  CHECK(session.selectedScene() == rig.document.project().scenes.at(1).id);
  // Enter walks down the scenes.
  session.launchSelection();
  CHECK(session.selectedScene() == rig.document.project().scenes.at(2).id);
  session.launchSelection();
  CHECK(session.selectedScene() == rig.document.project().scenes.at(2).id);
  session.launchScene(7);

  // Stops.
  session.press({sceneColumn + column + 5.0, 290.0}, none, 1);
  CHECK(requests.back() ==
        "stop track " +
            std::to_string(rig.document.project().tracks.at(1).id.value));
  session.press({5.0, 290.0}, none, 1);
  CHECK(requests.back() == "stop all");
  session.stopTrack(9);
  session.backToArrangement(-1);
  CHECK(requests.back() == "back to arrangement all");
  session.backToArrangement(2);
  CHECK(requests.back() ==
        "back to arrangement " +
            std::to_string(rig.document.project().tracks.at(2).id.value));
  session.backToArrangement(9);
  const auto count = requests.size();

  // A slot selected: Enter launches its clip; stopping stops its track.
  session.select({rig.slot(0, 0).id});
  session.launchSelection();
  CHECK(requests.back() == "launch clip " + clip(0, 0));
  session.stopSelection();
  CHECK(requests.back() ==
        "stop track " +
            std::to_string(rig.document.project().tracks.at(0).id.value));
  CHECK(requests.size() == count + 2);
  session.clearSelection();
  session.launchSelection();
  session.launchClip(-1, 0);
  session.launchClip(0, 9);
  CHECK(requests.size() == count + 2);
}

TEST_CASE("the session grid shows what the engine says", "[ui][session]") {
  Rig rig;
  SessionController &session = rig.session;
  const QSignalSpy state(&session, &SessionController::stateChanged);
  lina::bridge::SessionView view;
  view.anySuspended = true;
  view.tracks.push_back({
      .track = rig.document.project().tracks.at(0).id,
      .suspended = true,
      .slots =
          {
              {
                  .slot = rig.slot(0, 0).id,
                  .state = bridge::Playing,
                  .position = beat(1),
              },
              {
                  .slot = rig.slot(0, 1).id,
                  .state = bridge::Queued,
                  .position = {},
              },
          },
  });
  // A track the engine knows and plays from the arrangement.
  view.tracks.push_back({
      .track = rig.document.project().tracks.at(1).id,
      .suspended = false,
      .slots = {},
  });
  rig.playback.sessionShown = view;
  session.poll();
  CHECK(state.count() == 1);
  session.poll();
  CHECK(state.count() == 1);
  CHECK(session.anySuspended());
  CHECK(session.suspended(0));
  CHECK(!session.suspended(1));
  // The engine has not reported the third track yet.
  CHECK(!session.suspended(2));
  CHECK(!session.suspended(-1));
  CHECK(session.slotState(0, 0).state == bridge::Playing);
  CHECK(session.slotState(0, 1).state == bridge::Queued);
  CHECK(session.slotState(0, 2).state == bridge::Empty);
  CHECK(session.slotState(1, 0).state == bridge::Empty);
  CHECK(session.slotState(2, 0).state == bridge::Empty);
  CHECK(session.slotState(-1, 0).state == bridge::Empty);
  // The header of a suspended track offers to go back.
  const auto hit = session.hitAt({sceneColumn + 10.0, header - 5.0});
  CHECK(hit.back);
  session.press({sceneColumn + 10.0, header - 5.0}, none, 1);
  CHECK(rig.playback.sessionRequests.back() ==
        "back to arrangement " +
            std::to_string(rig.document.project().tracks.at(0).id.value));
  // The name part does nothing.
  const auto before = rig.playback.sessionRequests.size();
  session.press({sceneColumn + 10.0, 5.0}, none, 1);
  CHECK(rig.playback.sessionRequests.size() == before);
}

TEST_CASE("slots are selected by clicks", "[ui][session]") {
  Rig rig;
  SessionController &session = rig.session;
  session.press(Rig::at(0, 0), none, 1);
  session.release(Rig::at(0, 0), none);
  CHECK(session.selection() == std::vector{rig.slot(0, 0).id});
  session.press(Rig::at(1, 2), Qt::ShiftModifier, 1);
  session.release(Rig::at(1, 2), Qt::ShiftModifier);
  CHECK(session.selectedCount() == 2);
  CHECK(session.selectedClips().size() == 1);
  session.press(Rig::at(1, 2), Qt::ControlModifier, 1);
  session.release(Rig::at(1, 2), Qt::ControlModifier);
  CHECK(session.selectedCount() == 1);
  session.press(Rig::at(1, 2), Qt::ControlModifier, 1);
  session.release(Rig::at(1, 2), Qt::ControlModifier);
  session.press(Rig::at(1, 2), none, 1);
  session.release(Rig::at(1, 2), none);
  CHECK(session.selection() == std::vector{rig.slot(1, 2).id});
  session.press(Rig::at(1, 2), Qt::ShiftModifier, 1);
  session.release(Rig::at(1, 2), Qt::ShiftModifier);
  CHECK(session.selectedCount() == 1);
  // A scene's name selects the scene, which takes the place of slots.
  session.press({50.0, header + 3.0}, none, 1);
  CHECK(session.sceneSelected());
  CHECK(session.selection().empty());
  session.selectScene(rig.document.project().scenes.at(0).id);
  session.select({rig.slot(0, 0).id});
  CHECK(!session.sceneSelected());
  session.selectAll();
  CHECK(session.selectedCount() == 2);
  // A press outside everything clears the selection.
  session.press({5.0, 5.0}, none, 1);
  CHECK(session.selection().empty());
  // Moves and releases without a press do nothing.
  session.move(Rig::at(0, 0), none);
  session.release(Rig::at(0, 0), none);
  CHECK(!session.dropTarget().has_value());
}

TEST_CASE("dragging moves and copies clips between slots", "[ui][session]") {
  Rig rig;
  SessionController &session = rig.session;
  SECTION("down a scene, onto an empty slot, then onto a full one") {
    rig.drag(Rig::at(0, 0), Rig::at(0, 2));
    CHECK(rig.names(0) == "-ba");
    CHECK(rig.document.undoText() == "Undo Move Clips");
    CHECK(session.selection() == std::vector{rig.slot(0, 2).id});
    rig.drag(Rig::at(0, 2), Rig::at(0, 1));
    CHECK(rig.names(0) == "-a-");
    rig.document.undo();
    CHECK(rig.names(0) == "-ba");
  }
  SECTION("several at once, in an order that keeps them apart") {
    session.selectAll();
    rig.drag(Rig::at(0, 0), Rig::at(0, 1));
    CHECK(rig.names(0) == "-ab");
    rig.drag(Rig::at(0, 2), Rig::at(0, 1));
    CHECK(rig.names(0) == "ab-");
    rig.drag(Rig::at(0, 0), Rig::at(1, 0));
    CHECK(rig.names(0) == "---");
    CHECK(rig.names(1) == "ab-");
    rig.drag(Rig::at(1, 0), Rig::at(0, 0));
    CHECK(rig.names(0) == "ab-");
  }
  SECTION("two side by side go one track on") {
    REQUIRE(rig.document.perform(
        "track", model::AddTrack{
                     .kind = model::TrackKind::Midi, .name = "t", .index = 2}));
    rig.put(1, 0, "c");
    session.select({rig.slot(0, 0).id, rig.slot(1, 0).id});
    rig.drag(Rig::at(0, 0), Rig::at(1, 0));
    CHECK(rig.names(0) == "-b-");
    CHECK(rig.names(1) == "a--");
    CHECK(rig.names(2) == "c--");
  }
  SECTION("a band drawn back to where it began is still a band") {
    session.press(Rig::at(1, 0), none, 1);
    session.move(Rig::at(1, 2), none);
    CHECK(session.selectedCount() == 3);
    session.move(Rig::at(1, 0), none);
    CHECK(session.rubberBand().has_value());
    CHECK(session.selectedCount() == 1);
    session.release(Rig::at(1, 0), none);
  }
  SECTION("not onto a track of another kind, nor off the grid") {
    // On the way to the audio track it went over the MIDI track next door,
    // and stays where it last fitted.
    rig.drag(Rig::at(0, 0), Rig::at(2, 0));
    CHECK(rig.names(0) == "-b-");
    CHECK(rig.names(1) == "a--");
    CHECK(rig.names(2) == "---");
    rig.drag(Rig::at(0, 1), Rig::at(1, 1));
    session.press(Rig::at(1, 1), none, 1);
    session.move(Rig::at(1, 2), none);
    CHECK(session.dropTarget() == std::pair{1, 2});
    session.move(Rig::at(0, 9), none);
    CHECK(session.dropTarget() == std::pair{1, 2});
    session.release(Rig::at(0, 9), none);
    CHECK(rig.names(1) == "a-b");
  }
  SECTION("with Ctrl it copies") {
    rig.drag(Rig::at(0, 1), Rig::at(1, 0), Qt::ControlModifier);
    CHECK(rig.names(0) == "ab-");
    CHECK(rig.names(1) == "b--");
    CHECK(rig.document.undoText() == "Undo Copy Clips");
    // Copying onto a clip replaces it.
    rig.drag(Rig::at(0, 0), Rig::at(0, 1), Qt::ControlModifier);
    CHECK(rig.names(0) == "aa-");
  }
  SECTION("Escape puts it back") {
    session.press(Rig::at(0, 0), none, 1);
    session.move(Rig::at(0, 1), none);
    session.move(Rig::at(0, 2), none);
    CHECK(session.dragging());
    CHECK(rig.names(0) == "-ba");
    session.cancelDrag();
    CHECK(rig.names(0) == "ab-");
    session.release(Rig::at(0, 2), none);
    // A small move is no drag, nor is one from an empty slot.
    session.press(Rig::at(0, 0), none, 1);
    session.move(Rig::at(0, 0) + QPointF(2.0, 0.0), none);
    session.release(Rig::at(0, 0), none);
    session.press(Rig::at(1, 0), none, 1);
    session.move(Rig::at(1, 2), none);
    session.release(Rig::at(1, 2), none);
    CHECK(rig.names(0) == "ab-");
    CHECK(rig.names(1) == "---");
  }
}

TEST_CASE("double-clicks open clips and make MIDI clips in slots",
          "[ui][session]") {
  Rig rig;
  SessionController &session = rig.session;
  const QSignalSpy opened(&session, &SessionController::clipOpened);
  session.press(Rig::at(0, 1), none, 2);
  REQUIRE(opened.count() == 1);
  CHECK(opened.front().front().value<model::ClipId>() ==
        rig.slot(0, 1).clip.value_or(model::Clip{}).id);
  session.press(Rig::at(1, 1), none, 2);
  CHECK(rig.names(1) == "-M-");
  CHECK(rig.slot(1, 1).clip.value_or(model::Clip{}).loop.enabled);
  CHECK(rig.document.undoText() == "Undo New MIDI Clip");
  CHECK(session.selection() == std::vector{rig.slot(1, 1).id});
  // Not on an audio track.
  session.press(Rig::at(2, 1), none, 2);
  CHECK(rig.names(2) == "---");
  // The command makes one in every selected empty MIDI slot.
  session.select({
      rig.slot(1, 0).id,
      rig.slot(1, 2).id,
      rig.slot(2, 0).id,
      rig.slot(0, 0).id,
  });
  session.newMidiClip();
  CHECK(rig.names(1) == "MMM");
  CHECK(rig.names(2) == "---");
}

TEST_CASE("session commands delete, duplicate and manage scenes",
          "[ui][session]") {
  Rig rig;
  SessionController &session = rig.session;
  session.deleteSelection();
  session.deleteScene();
  CHECK(rig.names(0) == "ab-");

  session.select({rig.slot(0, 0).id});
  session.duplicateSelection();
  CHECK(rig.names(0) == "aba");
  CHECK(session.selection() == std::vector{rig.slot(0, 2).id});
  // No empty slot below: nothing, and the notice says why.
  session.duplicateSelection();
  CHECK(rig.names(0) == "aba");
  CHECK(!rig.document.notice().isEmpty());

  session.select({rig.slot(0, 0).id, rig.slot(0, 1).id});
  session.deleteSelection();
  CHECK(rig.names(0) == "--a");
  CHECK(rig.document.undoText() == "Undo Delete Clips");
  session.select({rig.slot(0, 2).id});
  session.deleteSelection();
  CHECK(rig.document.undoText() == "Undo Delete Clip");

  // Scenes: added after the selected one, or at the end.
  session.addScene();
  CHECK(rig.document.project().scenes.size() == 4);
  CHECK(session.selectedScene() == rig.document.project().scenes.at(3).id);
  session.selectScene(rig.document.project().scenes.at(0).id);
  session.addScene();
  CHECK(session.selectedScene() == rig.document.project().scenes.at(1).id);
  CHECK(rig.document.project().scenes.at(1).name == "Scene 5");
  session.deleteScene();
  CHECK(rig.document.project().scenes.size() == 4);
  CHECK(!session.sceneSelected());
  // A selected slot whose scene goes leaves the selection.
  session.select({rig.slot(0, 3).id});
  REQUIRE(rig.document.perform(
      "remove", model::RemoveScene{rig.document.project().scenes.at(3).id}));
  CHECK(session.selection().empty());
}

namespace {

struct ViewRig {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  lina::ui::testing::FakeOverviews overviews;
  ui::Shell shell{playback, files, "LINA test", QString(), &overviews};
  QQuickWindow window;
  ui::SessionGridView *view{nullptr};

  ViewRig() {
    window.resize(700, 300);
    auto item = std::make_unique<ui::SessionGridView>(window.contentItem());
    view = item.release();
    view->setSize({700, 300});
    view->setShell(&shell);
    window.show();
    REQUIRE(QTest::qWaitForWindowExposed(&window));
  }

  void frame() { window.grabWindow(); }
};

} // namespace

TEST_CASE("slot states differ by shape", "[ui][session][view]") {
  model::Clip clip = model::testing::makeMidiClip({}, beats(4));
  const QRectF cell(0.0, 0.0, 100.0, 20.0);
  const ui::Rgba ink{.r = 1, .g = 1, .b = 1, .a = 255};
  const ui::Rgba active{.r = 2, .g = 2, .b = 2, .a = 255};
  const ui::Rgba record{.r = 3, .g = 3, .b = 3, .a = 255};
  const auto draw = [&](bridge state,
                        std::optional<model::TickPosition> position) {
    ui::Mesh mesh;
    ui::drawSlotState({.slot = {}, .state = state, .position = position}, &clip,
                      cell, ink, active, record, mesh);
    return mesh;
  };
  CHECK(draw(bridge::Empty, {}).empty());
  ui::Mesh none;
  ui::drawSlotState({.slot = {}, .state = bridge::Stopped, .position = {}},
                    nullptr, cell, ink, active, record, none);
  CHECK(none.empty());
  // Recording goes into an empty slot: its state shows without a clip, and
  // without progress, since the length is not known.
  ui::drawSlotState({.slot = {}, .state = bridge::RecordQueued, .position = {}},
                    nullptr, cell, ink, active, record, none);
  CHECK(none.quadCount() == 5);
  CHECK(none.colourOf(0) == record);
  none.clear();
  ui::drawSlotState(
      {.slot = {}, .state = bridge::Recording, .position = beat(3)}, nullptr,
      cell, ink, active, record, none);
  CHECK(none.quadCount() == 1);
  CHECK(none.colourOf(0) == record);
  // A triangle: its right corners meet.
  const auto stopped = draw(bridge::Stopped, {});
  REQUIRE(stopped.quadCount() == 1);
  CHECK(stopped.vertices().at(1).y == stopped.vertices().at(3).y);
  CHECK(stopped.colourOf(0) == ink);
  CHECK(draw(bridge::Queued, {}).quadCount() == 5);
  const auto playing = draw(bridge::Playing, beat(1));
  REQUIRE(playing.quadCount() == 2);
  CHECK(playing.colourOf(0) == active);
  CHECK(playing.quad(1).width() == Catch::Approx(25.0));
  const auto stopping = draw(bridge::Stopping, beat(2));
  CHECK(stopping.quad(0).width() == stopping.quad(0).height());
  CHECK(draw(bridge::RecordQueued, {}).colourOf(0) == record);
  CHECK(draw(bridge::Recording, beat(3)).quadCount() == 2);
  CHECK(draw(bridge::Playing, {}).quadCount() == 1);

  // Progress runs round the loop, or along the clip without one.
  CHECK(ui::clipProgress(clip, beat(2)) == Catch::Approx(0.5));
  CHECK(ui::clipProgress(clip, beat(9)) == Catch::Approx(1.0));
  clip.loop = {.enabled = true, .start = beat(1), .length = beats(2)};
  CHECK(ui::clipProgress(clip, beat(2)) == Catch::Approx(0.5));
  clip.loop.enabled = false;
  clip.extent.length = {};
  CHECK(ui::clipProgress(clip, beat(2)) == 0.0);
}

TEST_CASE("the session item builds track columns and redraws states",
          "[ui][session][view]") {
  lina::ui::testing::enterHeadless("session-grid");
  const lina::ui::testing::GuiApplication app;
  const lina::ui::testing::DeferredDeletes deferred;
  ViewRig rig;
  ui::Shell &shell = rig.shell;
  shell.run("track.addMidi");
  shell.run("track.addAudio");
  shell.session()->addScene();
  shell.session()->addScene();
  const auto &project = shell.document()->project();
  model::Clip clip = model::testing::makeMidiClip({}, beats(4));
  clip.name = "Groove";
  REQUIRE(shell.document()->perform(
      "clip", model::AddClip{.container = project.tracks.at(0).slots.at(1).id,
                             .clip = clip}));
  rig.frame();
  CHECK(rig.view->tileCount() == 2);
  const int built = rig.view->tilesBuilt();
  const ui::TileContent *column = rig.view->tile(project.tracks.at(0).id);
  REQUIRE(column != nullptr);
  CHECK(column->clips == 1);
  REQUIRE(column->labels.size() == 1);
  CHECK(column->labels.front().text == "Groove");
  CHECK(rig.view->sceneLabels().size() == 3);
  CHECK(!rig.view->frameLabels().empty());

  // The engine's state goes to the overlay only.
  lina::bridge::SessionView view;
  view.anySuspended = true;
  view.tracks.push_back({
      .track = project.tracks.at(0).id,
      .suspended = true,
      .slots =
          {
              {
                  .slot = project.tracks.at(0).slots.at(0).id,
                  .state = bridge::Empty,
                  .position = {},
              },
              {
                  .slot = project.tracks.at(0).slots.at(1).id,
                  .state = bridge::Playing,
                  .position = beat(2),
              },
          },
  });
  rig.playback.sessionShown = view;
  shell.session()->poll();
  rig.frame();
  CHECK(rig.view->tilesBuilt() == built);
  CHECK(rig.view->overlayMesh().quadCount() == 2);
  const auto labels = rig.view->frameLabels().size();
  CHECK(labels >= 3);
  // Progress alone changes nothing but the overlay.
  view.tracks.front().slots.at(1).position = beat(3);
  rig.playback.sessionShown = view;
  shell.session()->poll();
  rig.frame();
  CHECK(rig.view->overlayMesh().quad(1).width() == Catch::Approx(110.0 * 0.75));
  // A slot without a clip shows that it records.
  view.tracks.front().slots.at(0).state = bridge::Recording;
  rig.playback.sessionShown = view;
  shell.session()->poll();
  rig.frame();
  CHECK(rig.view->overlayMesh().quadCount() == 3);
  view.tracks.front().slots.at(0).state = bridge::Empty;
  rig.playback.sessionShown = view;
  shell.session()->poll();
  rig.frame();
  CHECK(rig.view->overlayMesh().quadCount() == 2);

  // Selecting draws a frame; an edit rebuilds its track's column only.
  shell.session()->select({project.tracks.at(1).slots.at(0).id});
  rig.frame();
  CHECK(rig.view->overlayMesh().quadCount() == 6);
  shell.session()->press({112.0 + 112.0 + 50.0, 40.0 + 14.0}, none, 1);
  shell.session()->move({112.0 + 112.0 + 50.0, 40.0 + 28.0 + 14.0}, none);
  rig.frame();
  CHECK(rig.view->tilesBuilt() == built);
  shell.session()->release({112.0 + 112.0 + 50.0, 40.0 + 28.0 + 14.0}, none);
  shell.session()->select({project.tracks.at(0).slots.at(1).id});
  shell.session()->deleteSelection();
  rig.frame();
  CHECK(rig.view->tilesBuilt() == built + 1);
  shell.session()->addScene();
  rig.frame();
  CHECK(rig.view->tilesBuilt() == built + 3);
}

TEST_CASE("a heavy view without a shell draws nothing and takes no events",
          "[ui][view]") {
  lina::ui::testing::enterHeadless("views-without-shell");
  const lina::ui::testing::GuiApplication app;
  const lina::ui::testing::DeferredDeletes deferred;
  QQuickWindow window;
  window.resize(300, 300);
  std::vector<QQuickItem *> items;
  auto session = std::make_unique<ui::SessionGridView>(window.contentItem());
  items.push_back(session.release());
  auto arrangement =
      std::make_unique<ui::ArrangementView>(window.contentItem());
  items.push_back(arrangement.release());
  auto notes = std::make_unique<ui::NoteEditorView>(window.contentItem());
  items.push_back(notes.release());
  window.show();
  REQUIRE(QTest::qWaitForWindowExposed(&window));
  for (QQuickItem *item : items) {
    item->setSize({300, 300});
    item->polish();
    item->update();
    window.grabWindow();
    // Each event is left for what is below.
    QTest::mousePress(&window, Qt::LeftButton, {}, {50, 50});
    QTest::mouseDClick(&window, Qt::LeftButton, {}, {50, 50});
    QTest::mouseRelease(&window, Qt::LeftButton, {}, {50, 50});
    QWheelEvent wheel({50.0, 50.0}, {50.0, 50.0}, {}, {0, 120}, Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(&window, &wheel);
    QTest::mouseMove(&window, {60, 60});
    CHECK(!item->hasActiveFocus());
    item->setVisible(false);
  }
  // A shell given and taken away again.
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  lina::ui::testing::FakeOverviews overviews;
  ui::Shell shell{playback, files, "LINA test", QString(), &overviews};
  for (QQuickItem *item : items) {
    item->setVisible(true);
    item->setProperty("shell", QVariant::fromValue(&shell));
    item->setProperty("shell", QVariant::fromValue(&shell));
    window.grabWindow();
    item->setProperty("shell", QVariant::fromValue<ui::Shell *>(nullptr));
    window.grabWindow();
    CHECK(item->property("shell").value<ui::Shell *>() == nullptr);
    item->setVisible(false);
  }
}
