// SPDX-License-Identifier: GPL-3.0-or-later
//
// The three heavy items together in an offscreen window: what reaches them
// from the pointer and the wheel, and every kind of change they follow.
#include <catch2/catch_test_macros.hpp>

#include "lina/model/command.hpp"
#include "lina/ui/arrangement_view.hpp"
#include "lina/ui/note_editor_view.hpp"
#include "lina/ui/session_view.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/testing/fake_overviews.hpp"
#include "lina/ui/testing/fake_playback.hpp"
#include "lina/ui/testing/headless.hpp"
#include "support/builders.hpp"

#include <QQuickWindow>
#include <QTest>
#include <QWheelEvent>

namespace model = lina::model;
namespace ui = lina::ui;
using model::testing::beat;
using model::testing::beats;

namespace {

/// The session grid on top, the timeline in the middle and the note editor
/// at the bottom of one window, each 300 pixels tall, as in the main window.
struct Rig {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  lina::ui::testing::FakeOverviews overviews;
  ui::Shell shell{playback, files, "LINA test", QString(), &overviews};
  QQuickWindow window;
  ui::SessionGridView *session{nullptr};
  ui::ArrangementView *arrangement{nullptr};
  ui::NoteEditorView *notes{nullptr};

  Rig() {
    window.resize(800, 900);
    auto grid = std::make_unique<ui::SessionGridView>(window.contentItem());
    session = grid.release();
    auto timeline = std::make_unique<ui::ArrangementView>(window.contentItem());
    arrangement = timeline.release();
    auto editor = std::make_unique<ui::NoteEditorView>(window.contentItem());
    notes = editor.release();
    session->setSize({800, 300});
    arrangement->setPosition({0, 300});
    arrangement->setSize({800, 300});
    notes->setPosition({0, 600});
    notes->setSize({800, 300});
    session->setShell(&shell);
    arrangement->setShell(&shell);
    notes->setShell(&shell);
    session->setArrangementView(arrangement);
    session->setArrangementView(arrangement);
    arrangement->setSessionView(session);
    arrangement->setSessionView(session);
    window.show();
    REQUIRE(QTest::qWaitForWindowExposed(&window));

    shell.run("track.addMidi");
    shell.run("track.addAudio");
    shell.session()->addScene();
    shell.session()->addScene();
    REQUIRE(shell.document()->perform(
        "clip",
        model::AddClip{.container = midi(),
                       .clip = model::testing::makeMidiClip(
                           beat(0), beats(4),
                           {model::testing::makeNote(60, {}, beats(1))})}));
    frame();
  }

  [[nodiscard]] model::TrackId midi() {
    return shell.document()->project().tracks.front().id;
  }
  void frame() { window.grabWindow(); }
  void wheel(QPointF at, Qt::KeyboardModifiers modifiers) {
    QWheelEvent event(at, at, {}, {0, -120}, Qt::NoButton, modifiers,
                      Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(&window, &event);
  }
};

} // namespace

TEST_CASE("the heavy items take the pointer and the wheel", "[ui][view]") {
  lina::ui::testing::enterHeadless("views-events");
  const lina::ui::testing::GuiApplication app;
  const lina::ui::testing::DeferredDeletes deferred;
  Rig rig;
  ui::Shell &shell = rig.shell;
  // Hovering sets the cursor that says what a press does.
  QTest::mouseMove(&rig.window, {40, 300 + 24 + 20});
  QTest::mouseMove(&rig.window, {48, 300 + 24 + 20});
  CHECK(rig.arrangement->cursor().shape() == Qt::OpenHandCursor);
  QTest::mouseMove(&rig.window, {48, 300 + 5});
  CHECK(rig.arrangement->cursor().shape() == Qt::ArrowCursor);
  // The ruler: a click sets the start marker; a double-click does nothing.
  QTest::mouseClick(&rig.window, Qt::LeftButton, {}, {72, 305});
  CHECK(shell.transport()->startMarker() == beat(3));
  QTest::mouseDClick(&rig.window, Qt::LeftButton, {}, {72, 305});
  CHECK(shell.arrangement()->selectedCount() == 0);
  // The wheel scrolls each view.
  rig.wheel({400, 450}, Qt::ShiftModifier);
  CHECK(shell.arrangement()->scale().left() > 0.0);
  shell.session()->setViewport({300.0, 120.0});
  rig.wheel({400, 150}, Qt::NoModifier);
  rig.session->setSize({800, 300});
  shell.arrangement()->scrollBy(-1e9, 0.0);

  // The note editor shows the clip once it is opened.
  QTest::mouseDClick(&rig.window, Qt::LeftButton, {}, {24, 300 + 24 + 20});
  CHECK(shell.editor()->clipId() ==
        shell.document()->project().tracks.front().arrangement.front().id);
  rig.frame();
  const double before = shell.editor()->scrollY();
  rig.wheel({400, 700}, Qt::NoModifier);
  CHECK(shell.editor()->scrollY() > before);
  QTest::mouseMove(&rig.window, {390, 700});
  QTest::mouseMove(&rig.window, {400, 700});
  CHECK(rig.notes->cursor().shape() == Qt::ArrowCursor);
  // A double-click there draws a note.
  QTest::mouseDClick(&rig.window, Qt::LeftButton, {}, {400, 700});
  CHECK(shell.editor()->notes().size() == 2);
  // A drag whose grab is taken away is cancelled.
  QTest::mousePress(&rig.window, Qt::LeftButton, {}, {400, 700});
  QTest::mouseMove(&rig.window, {450, 700});
  CHECK(shell.editor()->dragging());
  rig.notes->ungrabMouse();
  CHECK(!shell.editor()->dragging());
  QTest::mouseRelease(&rig.window, Qt::LeftButton, {}, {450, 700});

  // The session grid: a double-click makes a clip, a drag moves it, an
  // ungrab cancels a drag.
  const QPoint slot(112 + 56, 40 + 14);
  QTest::mouseDClick(&rig.window, Qt::LeftButton, {}, slot);
  CHECK(shell.document()->project().tracks.front().slots.front().clip);
  QTest::mousePress(&rig.window, Qt::LeftButton, {}, slot);
  QTest::mouseMove(&rig.window, slot + QPoint(0, 28));
  CHECK(shell.session()->dragging());
  rig.session->ungrabMouse();
  CHECK(!shell.session()->dragging());
  QTest::mouseRelease(&rig.window, Qt::LeftButton, {}, slot + QPoint(0, 28));
  CHECK(shell.document()->project().tracks.front().slots.front().clip);
  // Down out of the grid onto the timeline: a copy goes there.
  QTest::mousePress(&rig.window, Qt::LeftButton, {}, slot);
  QTest::mouseMove(&rig.window, slot + QPoint(0, 20));
  QTest::mouseMove(&rig.window, {10 * 24, 300 + 24 + 20});
  QTest::mouseMove(&rig.window, {10 * 24, 300 + 24 + 20});
  // Over the ruler and below the last track it is nowhere.
  QTest::mouseMove(&rig.window, {10 * 24, 300 + 5});
  QTest::mouseMove(&rig.window, {10 * 24, 300 + 250});
  QTest::mouseMove(&rig.window, {10 * 24, 300 + 24 + 20});
  QTest::mouseRelease(&rig.window, Qt::LeftButton, {}, {10 * 24, 300 + 44});
  CHECK(shell.document()->project().tracks.front().arrangement.size() == 2);
  // A timeline drag ungrabbed is cancelled, and one up into the grid
  // copies into a slot, past the header and the scene column on the way.
  QTest::mousePress(&rig.window, Qt::LeftButton, {}, {10 * 24, 300 + 44});
  QTest::mouseMove(&rig.window, {12 * 24, 300 + 44});
  CHECK(shell.arrangement()->dragging());
  rig.arrangement->ungrabMouse();
  CHECK(!shell.arrangement()->dragging());
  QTest::mouseRelease(&rig.window, Qt::LeftButton, {}, {12 * 24, 300 + 44});
  QTest::mousePress(&rig.window, Qt::LeftButton, {}, {11 * 24, 300 + 44});
  QTest::mouseMove(&rig.window, {11 * 24, 300 + 20});
  QTest::mouseMove(&rig.window, {50, 20});
  QTest::mouseMove(&rig.window, {112 + 56, 40 + 28 + 14});
  QTest::mouseRelease(&rig.window, Qt::LeftButton, {}, {112 + 56, 40 + 42});
  CHECK(shell.document()->project().tracks.front().slots.at(1).clip);
  // With the other view hidden there is nothing to drag onto.
  rig.arrangement->setVisible(false);
  QTest::mousePress(&rig.window, Qt::LeftButton, {}, slot);
  QTest::mouseMove(&rig.window, slot + QPoint(0, 20));
  QTest::mouseMove(&rig.window, {10 * 24, 300 + 44});
  QTest::mouseRelease(&rig.window, Qt::LeftButton, {}, {10 * 24, 300 + 44});
  rig.arrangement->setVisible(true);
  rig.session->setVisible(false);
  QTest::mousePress(&rig.window, Qt::LeftButton, {}, {10 * 24, 300 + 44});
  QTest::mouseMove(&rig.window, {10 * 24, 300 + 20});
  QTest::mouseMove(&rig.window, slot);
  QTest::mouseRelease(&rig.window, Qt::LeftButton, {}, slot);
  CHECK(shell.document()->undoText() != "Undo Copy Clip to Session");
}

TEST_CASE("the heavy items follow every kind of change", "[ui][view]") {
  lina::ui::testing::enterHeadless("views-changes");
  const lina::ui::testing::GuiApplication app;
  const lina::ui::testing::DeferredDeletes deferred;
  Rig rig;
  ui::Shell &shell = rig.shell;
  auto &document = *shell.document();
  const auto built = [&rig] {
    return rig.arrangement->tilesBuilt() + rig.session->tilesBuilt() +
           rig.notes->tilesBuilt();
  };
  int last = built();
  const auto rebuilt = [&] {
    rig.frame();
    const int now = built();
    const bool more = now > last;
    last = now;
    return more;
  };
  // A track renamed, a tempo, a media reference, the scenes reordered.
  REQUIRE(document.perform(
      "rename", model::SetTrackProperty{.track = rig.midi(),
                                        .property = model::NameValue{"Bass"}}));
  CHECK(rebuilt());
  REQUIRE(document.perform(
      "tempo",
      model::SetProjectProperty{model::TempoValue{
          model::Tempo::fromHundredths(9'000).value_or(model::Tempo{})}}));
  CHECK(rebuilt());
  REQUIRE(document.perform(
      "media", model::AddMedia{model::testing::makeMedia("media/a.wav")}));
  CHECK(rebuilt());
  REQUIRE(document.perform(
      "scenes", model::MoveScene{.scene = document.project().scenes.front().id,
                                 .index = 1}));
  CHECK(rebuilt());
  // A clip selected and then removed with its track.
  shell.arrangement()->select(
      {document.project().tracks.front().arrangement.front().id});
  CHECK(rebuilt());
  REQUIRE(document.perform("remove", model::RemoveTrack{rig.midi()}));
  rig.frame();
  CHECK(rig.arrangement->tileCount() == 2);
  // A scene removed with its slots; a slot clip moved between tracks.
  shell.run("track.addMidi");
  shell.run("track.addMidi");
  const auto &tracks = document.project().tracks;
  REQUIRE(document.perform(
      "slot clip",
      model::AddClip{.container = tracks.at(1).slots.front().id,
                     .clip = model::testing::makeMidiClip({}, beats(4))}));
  rig.frame();
  last = built();
  REQUIRE(document.perform(
      "move",
      model::MoveClip{
          .clip = tracks.at(1).slots.front().clip.value_or(model::Clip{}).id,
          .container = tracks.at(2).slots.front().id,
          .position = {}}));
  CHECK(rebuilt());
  REQUIRE(document.perform(
      "scene", model::RemoveScene{document.project().scenes.front().id}));
  CHECK(rebuilt());
  // Colours, size and a new project rebuild everything.
  shell.appearance()->setMode(ui::Appearance::Mode::Dark);
  CHECK(rebuilt());
  shell.appearance()->larger();
  CHECK(rebuilt());
  document.requestNew();
  document.prompt()->answer(1);
  rig.frame();
  CHECK(rig.arrangement->tileCount() == 0);
  CHECK(rig.session->tileCount() == 0);
  // A view moved to another window builds its nodes anew.
  QQuickWindow other;
  other.resize(400, 300);
  rig.notes->setParentItem(other.contentItem());
  rig.session->setParentItem(other.contentItem());
  rig.arrangement->setParentItem(other.contentItem());
  other.show();
  REQUIRE(QTest::qWaitForWindowExposed(&other));
  shell.run("track.addMidi");
  shell.session()->addScene();
  other.grabWindow();
  CHECK(rig.session->tileCount() == 1);
  CHECK(rig.arrangement->tileCount() > 0);
  rig.notes->setParentItem(rig.window.contentItem());
  rig.session->setParentItem(rig.window.contentItem());
  rig.arrangement->setParentItem(rig.window.contentItem());
}
