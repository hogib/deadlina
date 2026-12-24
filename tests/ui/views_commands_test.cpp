// SPDX-License-Identifier: GPL-3.0-or-later
//
// The commands of the heavy views through the shell: each acts on the pane
// that has the keys and is enabled when it can do something; the clip
// editor's pane; and waveform overviews from the media library.
#include <catch2/catch_test_macros.hpp>

#include "lina/model/command.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/testing/fake_overviews.hpp"
#include "lina/ui/testing/fake_playback.hpp"
#include "lina/ui/testing/headless.hpp"
#include "lina/ui/waveform.hpp"
#include "lina/ui/workspace.hpp"
#include "support/builders.hpp"

#include <QSignalSpy>

#include <bit>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <numbers>
#include <vector>

namespace model = lina::model;
namespace ui = lina::ui;
using model::testing::beat;
using model::testing::beats;
using ui::Workspace;

namespace {

/// Adds a MIDI track and a scene, and gives the track's identity.
model::TrackId midiTrackIn(ui::Shell &shell) {
  shell.run("track.addMidi");
  shell.session()->addScene();
  return shell.document()->project().tracks.front().id;
}

/// A MIDI track with a clip at beat 4 in the arrangement and one in its
/// slot of the only scene.
struct Fixture {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  lina::ui::testing::FakeOverviews overviews;
  ui::Shell shell{playback, files, "LINA test", QString(), &overviews};
  model::TrackId midi{midiTrackIn(shell)};
  model::ClipId clip;
  model::SlotId slot;

  Fixture() {
    REQUIRE(shell.document()->perform(
        "clip",
        model::AddClip{.container = midi,
                       .clip = model::testing::makeMidiClip(
                           beat(4), beats(4),
                           {model::testing::makeNote(60, {}, beats(1))})}));
    clip = shell.document()->project().tracks.front().arrangement.front().id;
    slot = shell.document()->project().tracks.front().slots.front().id;
    REQUIRE(shell.document()->perform(
        "slot clip",
        model::AddClip{.container = slot,
                       .clip = model::testing::makeMidiClip({}, beats(4))}));
  }

  [[nodiscard]] bool enabled(const char *id) {
    return shell.commands()->isEnabled(QString::fromLatin1(id));
  }
  bool run(const char *id) { return shell.run(QString::fromLatin1(id)); }
  [[nodiscard]] const model::Track &track() {
    return shell.document()->project().tracks.front();
  }
};

} // namespace

TEST_CASE("the clip editor's pane is shown below the views and takes the keys",
          "[ui][workspace]") {
  Workspace workspace;
  const QSignalSpy visible(&workspace, &Workspace::clipVisibleChanged);
  CHECK(!workspace.clipVisible());
  workspace.focusNextPane();
  CHECK(workspace.focusedPane() == Workspace::Pane::Arrangement);
  workspace.focusNextPane();
  CHECK(workspace.focusedPane() == Workspace::Pane::Session);

  workspace.setFocusedPane(Workspace::Pane::Clip);
  CHECK(workspace.clipVisible());
  CHECK(visible.count() == 1);
  workspace.focusNextPane();
  CHECK(workspace.focusedPane() == Workspace::Pane::Session);
  workspace.focusPreviousPane();
  CHECK(workspace.focusedPane() == Workspace::Pane::Clip);
  workspace.focusPreviousPane();
  CHECK(workspace.focusedPane() == Workspace::Pane::Arrangement);
  // One view and the editor: F6 goes between the two.
  workspace.setViews(Workspace::Views::SessionOnly);
  CHECK(workspace.focusedPane() == Workspace::Pane::Session);
  workspace.focusNextPane();
  CHECK(workspace.focusedPane() == Workspace::Pane::Clip);
  // Hiding the editor while it has the keys gives them to a view.
  const QSignalSpy returned(&workspace, &Workspace::focusReturned);
  workspace.setClipVisible(false);
  workspace.setClipVisible(false);
  CHECK(visible.count() == 2);
  CHECK(workspace.focusedPane() == Workspace::Pane::Session);
  CHECK(returned.count() == 1);
  workspace.setClipVisible(true);
  workspace.setClipVisible(false);
  CHECK(workspace.focusedPane() == Workspace::Pane::Session);
}

TEST_CASE("selection commands act on the pane that has the keys",
          "[ui][shell][views]") {
  Fixture fixture;
  ui::Shell &shell = fixture.shell;
  Workspace &workspace = *shell.workspace();

  // The arrangement.
  workspace.setFocusedPane(Workspace::Pane::Arrangement);
  CHECK(!fixture.enabled("edit.delete"));
  CHECK(fixture.run("edit.selectAll") == true);
  CHECK(shell.arrangement()->selectedCount() == 1);
  CHECK(fixture.enabled("edit.delete"));
  CHECK(fixture.enabled("edit.moveLater"));
  CHECK(!fixture.enabled("notes.up"));
  fixture.run("edit.moveLater");
  CHECK(fixture.track().arrangement.front().extent.position >
        model::TickPosition{beat(4)});
  fixture.run("edit.moveEarlier");
  CHECK(fixture.track().arrangement.front().extent.position == beat(4));
  fixture.run("edit.duplicate");
  CHECK(fixture.track().arrangement.size() == 2);
  fixture.run("edit.delete");
  CHECK(fixture.track().arrangement.size() == 1);
  fixture.run("view.zoomIn");
  CHECK(shell.arrangement()->scale().pixelsPerQuarter() > 24.0);
  fixture.run("view.zoomOut");
  fixture.run("edit.snapOff");
  CHECK(!fixture.enabled("edit.snapOff"));
  CHECK(fixture.enabled("edit.snapFollowZoom"));
  fixture.run("edit.snapFiner");
  fixture.run("edit.snapCoarser");
  fixture.run("edit.snapFollowZoom");
  CHECK(shell.arrangement()->snap().mode == ui::Snap::Mode::FollowZoom);
  fixture.run("view.followPlayhead");
  CHECK(shell.commands()->name("view.followPlayhead") ==
        "Stop Following Playhead");
  fixture.run("view.followPlayhead");
  fixture.run("view.tallerTracks");
  fixture.run("view.shorterTracks");
  CHECK(shell.arrangement()->trackHeight() == 56.0);

  // The session.
  workspace.setFocusedPane(Workspace::Pane::Session);
  shell.session()->clearSelection();
  CHECK(!fixture.enabled("edit.delete"));
  CHECK(!fixture.enabled("session.launch"));
  // The arrow keys move the slot selection here.
  CHECK(fixture.enabled("edit.moveLater"));
  fixture.run("edit.selectAll");
  CHECK(shell.session()->selectedCount() == 1);
  CHECK(fixture.enabled("edit.delete"));
  CHECK(fixture.enabled("session.launch"));
  fixture.run("session.launch");
  CHECK(fixture.playback.sessionRequests.back().starts_with("launch clip"));
  fixture.run("session.stop");
  CHECK(fixture.playback.sessionRequests.back().starts_with("stop track"));
  fixture.run("session.stopAll");
  CHECK(fixture.playback.sessionRequests.back() == "stop all");
  CHECK(!fixture.enabled("session.backToArrangement"));
  fixture.playback.sessionShown.anySuspended = true;
  shell.session()->poll();
  CHECK(fixture.enabled("session.backToArrangement"));
  fixture.run("session.backToArrangement");
  CHECK(fixture.playback.sessionRequests.back() == "back to arrangement all");
  fixture.run("session.addScene");
  CHECK(shell.session()->sceneCount() == 2);
  CHECK(fixture.enabled("session.deleteScene"));
  fixture.run("edit.selectAll");
  fixture.run("edit.duplicate");
  CHECK(fixture.track().slots.at(1).clip.has_value());
  fixture.run("edit.delete");
  CHECK(!fixture.track().slots.at(1).clip.has_value());
  shell.session()->select({fixture.track().slots.at(1).id});
  CHECK(fixture.enabled("session.newMidiClip"));
  fixture.run("session.newMidiClip");
  CHECK(fixture.track().slots.at(1).clip.has_value());
  shell.session()->selectScene(shell.document()->project().scenes.at(1).id);
  fixture.run("session.deleteScene");
  CHECK(shell.session()->sceneCount() == 1);

  // The clip editor, opened with the arrangement's clip.
  shell.arrangement()->select({fixture.clip});
  CHECK(shell.editor()->clipId() == fixture.clip);
  fixture.run("view.clip");
  CHECK(workspace.focusedPane() == Workspace::Pane::Clip);
  CHECK(fixture.enabled("notes.quantise"));
  CHECK(!fixture.enabled("notes.up"));
  fixture.run("edit.selectAll");
  CHECK(shell.editor()->selectedCount() == 1);
  CHECK(fixture.enabled("notes.up"));
  const auto pitch = [&] {
    return std::get<model::MidiContent>(
               model::findClip(shell.document()->project(), fixture.clip)
                   .clip->content)
        .notes.front()
        .pitch;
  };
  fixture.run("notes.up");
  CHECK(pitch() == 61);
  fixture.run("notes.octaveUp");
  CHECK(pitch() == 73);
  fixture.run("notes.octaveDown");
  fixture.run("notes.down");
  CHECK(pitch() == 60);
  fixture.run("edit.moveLater");
  fixture.run("edit.moveEarlier");
  fixture.run("notes.quantise");
  fixture.run("view.zoomIn");
  fixture.run("view.zoomOut");
  fixture.run("edit.snapOff");
  CHECK(shell.editor()->snap().mode == ui::Snap::Mode::Off);
  CHECK(!fixture.enabled("edit.snapOff"));
  fixture.run("edit.snapFiner");
  fixture.run("edit.snapCoarser");
  fixture.run("edit.snapFollowZoom");
  fixture.run("edit.duplicate");
  fixture.run("edit.delete");
  CHECK(shell.editor()->notes().size() == 1);
  CHECK(fixture.enabled("view.hideClip"));
  fixture.run("view.hideClip");
  CHECK(!workspace.clipVisible());
  CHECK(!fixture.enabled("view.hideClip"));

  // Selecting one clip in the session shows it in the editor; double-click
  // opens the editor's pane.
  shell.session()->setViewport({600.0, 300.0});
  shell.session()->select({fixture.slot});
  CHECK(shell.editor()->clipId() ==
        fixture.track().slots.front().clip.value_or(model::Clip{}).id);
  shell.session()->press({112.0 + 50.0, 40.0 + 14.0}, Qt::NoModifier, 2);
  CHECK(workspace.focusedPane() == Workspace::Pane::Clip);
}

TEST_CASE("Escape cancels a drag in any of the views", "[ui][shell][views]") {
  Fixture fixture;
  ui::Shell &shell = fixture.shell;
  shell.arrangement()->setViewport({800.0, 300.0});
  shell.arrangement()->press({5 * 24.0, 10.0}, Qt::NoModifier, 1);
  shell.arrangement()->move({9 * 24.0, 10.0}, Qt::NoModifier);
  CHECK(fixture.enabled("edit.cancelDrag"));
  fixture.run("edit.cancelDrag");
  CHECK(fixture.track().arrangement.front().extent.position == beat(4));
  CHECK(!fixture.enabled("edit.cancelDrag"));

  shell.session()->setViewport({600.0, 300.0});
  shell.session()->addScene();
  shell.session()->press({112.0 + 50.0, 40.0 + 14.0}, Qt::NoModifier, 1);
  shell.session()->move({112.0 + 50.0, 40.0 + 28.0 + 14.0}, Qt::NoModifier);
  CHECK(fixture.enabled("edit.cancelDrag"));
  fixture.run("edit.cancelDrag");
  CHECK(fixture.track().slots.front().clip.has_value());

  ui::ClipEditorController &editor = *shell.editor();
  editor.setViewport({800.0, 400.0});
  editor.open(fixture.clip);
  // Pitch 60 is below the rows in sight at first: scroll down to it.
  editor.scrollBy(0.0, 12.0 * 20);
  const QPointF on(editor.xOf(model::TickPosition{}) + 20.0,
                   editor.yOf(60) + 6.0);
  editor.press(on, Qt::NoModifier, 1);
  editor.move(on + QPointF(100.0, 0.0), Qt::NoModifier);
  CHECK(editor.dragging());
  CHECK(fixture.enabled("edit.cancelDrag"));
  fixture.run("edit.cancelDrag");
  CHECK(std::get<model::MidiContent>(
            model::findClip(shell.document()->project(), fixture.clip)
                .clip->content)
            .notes.front()
            .start == model::TickPosition{0});
}

TEST_CASE("a launch while stopped shows the transport playing",
          "[ui][transport]") {
  Fixture fixture;
  ui::Shell &shell = fixture.shell;
  CHECK(!shell.transport()->playing());
  shell.session()->launchClip(0, 0);
  CHECK(shell.transport()->playing());
  // Without an output the engine does not start, and neither does the
  // transport.
  shell.transport()->stop();
  fixture.playback.output = false;
  shell.session()->launchScene(0);
  CHECK(!shell.transport()->playing());
  // Already playing: nothing changes.
  fixture.playback.output = true;
  shell.transport()->refreshOutput();
  shell.transport()->play();
  shell.session()->launchClip(0, 0);
  CHECK(shell.transport()->playing());
}

namespace {

/// A mono 16-bit WAV file of a 440 Hz sine at half scale.
void writeWav(const std::filesystem::path &path, int frames) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary);
  const auto word = [&out](std::uint32_t value, int bytes) {
    for (int index = 0; index < bytes; ++index) {
      out.put(static_cast<char>((value >> (8U * static_cast<unsigned>(index))) &
                                0xFFU));
    }
  };
  const auto data = static_cast<std::uint32_t>(frames * 2);
  out.write("RIFF", 4);
  word(36 + data, 4);
  out.write("WAVEfmt ", 8);
  word(16, 4);
  word(1, 2);
  word(1, 2);
  word(48'000, 4);
  word(96'000, 4);
  word(2, 2);
  word(16, 2);
  out.write("data", 4);
  word(data, 4);
  for (int frame = 0; frame < frames; ++frame) {
    const double value =
        0.5 * std::sin(2.0 * std::numbers::pi * 440.0 * frame / 48'000.0);
    word(static_cast<std::uint16_t>(
             static_cast<std::int16_t>(std::lround(value * 32'767.0))),
         2);
  }
}

} // namespace

TEST_CASE("overviews come from the media library on a worker",
          "[ui][waveform]") {
  const auto folder = lina::ui::testing::enterHeadless("overviews");
  const lina::ui::testing::GuiApplication app;
  lina::format::PosixFileSystem files;
  ui::MediaOverviewSource source(files);
  const auto wav = folder / "project" / "media" / "tone.wav";
  writeWav(wav, 4'800);
  std::optional<lina::media::Overview> got;
  bool answered = false;
  source.request(wav, "abc123", folder / "project",
                 [&](std::optional<lina::media::Overview> overview) {
                   got = std::move(overview);
                   answered = true;
                 });
  REQUIRE(lina::ui::testing::spinUntil([&] { return answered; }));
  REQUIRE(got.has_value());
  const lina::media::Overview overview = got.value_or(lina::media::Overview{});
  CHECK(overview.frames == 4'800);
  const ui::Waveform waveform(overview);
  CHECK(waveform.range(0.0, 4'800.0).high > 0.45F);
  CHECK(waveform.range(0.0, 4'800.0).low < -0.45F);

  // A file that is not there is answered with nothing.
  answered = false;
  source.request(folder / "missing.wav", "def456", {},
                 [&](std::optional<lina::media::Overview> overview) {
                   got = std::move(overview);
                   answered = true;
                 });
  REQUIRE(lina::ui::testing::spinUntil([&] { return answered; }));
  CHECK(!got.has_value());
}

TEST_CASE("clips are copied by dragging between the session and the "
          "arrangement",
          "[ui][views]") {
  Fixture fixture;
  ui::Shell &shell = fixture.shell;
  ui::SessionController &session = *shell.session();
  ui::ArrangementController &arrangement = *shell.arrangement();
  session.setViewport({600.0, 300.0});
  arrangement.setViewport({800.0, 300.0});
  REQUIRE(shell.document()->perform(
      "audio", model::AddTrack{
                   .kind = model::TrackKind::Audio, .name = "a", .index = 1}));

  SECTION("from a slot into the arrangement, and back out again") {
    session.press({112.0 + 50.0, 40.0 + 14.0}, Qt::NoModifier, 1);
    // Over the arrangement: a copy there, the slot's clip stays.
    session.dragToArrangement(std::pair{fixture.midi, beat(12)});
    CHECK(session.dragging());
    CHECK(!session.dropTarget().has_value());
    CHECK(fixture.track().arrangement.size() == 2);
    CHECK(fixture.track().arrangement.back().extent.position == beat(12));
    CHECK(fixture.track().slots.front().clip.has_value());
    session.dragToArrangement(std::pair{fixture.midi, beat(12)});
    // Over an audio track nothing is placed.
    session.dragToArrangement(
        std::pair{shell.document()->project().tracks.at(1).id, beat(12)});
    CHECK(fixture.track().arrangement.size() == 1);
    session.dragToArrangement(std::pair{fixture.midi, beat(16)});
    session.release({}, Qt::NoModifier);
    CHECK(fixture.track().arrangement.back().extent.position == beat(16));
    CHECK(shell.document()->undoText() == "Undo Copy Clip to Arrangement");
    shell.document()->undo();
    CHECK(fixture.track().arrangement.size() == 1);

    // Back over the grid it moves between slots again.
    shell.session()->addScene();
    session.press({112.0 + 50.0, 40.0 + 14.0}, Qt::NoModifier, 1);
    session.dragToArrangement(std::pair{fixture.midi, beat(12)});
    session.dragToArrangement(std::nullopt);
    CHECK(fixture.track().arrangement.size() == 1);
    session.move({112.0 + 50.0, 40.0 + 28.0 + 14.0}, Qt::NoModifier);
    session.release({112.0 + 50.0, 40.0 + 28.0 + 14.0}, Qt::NoModifier);
    CHECK(fixture.track().slots.at(1).clip.has_value());
    CHECK(shell.document()->undoText() == "Undo Move Clips");
    // From an empty slot nothing is dragged.
    session.press({112.0 + 50.0, 40.0 + 14.0}, Qt::NoModifier, 1);
    session.dragToArrangement(std::pair{fixture.midi, beat(12)});
    CHECK(fixture.track().arrangement.size() == 1);
    session.release({}, Qt::NoModifier);
    // Without a drag it does nothing.
    session.dragToArrangement(std::pair{fixture.midi, beat(12)});
    CHECK(fixture.track().arrangement.size() == 1);
  }
  SECTION("from the arrangement into a slot, replacing its clip") {
    const QPointF onClip(5 * 24.0, 10.0);
    arrangement.press(onClip, Qt::NoModifier, 1);
    arrangement.dragToSession(fixture.slot);
    CHECK(arrangement.dragging());
    const model::Clip copy =
        fixture.track().slots.front().clip.value_or(model::Clip{});
    CHECK(copy.extent.length == beats(4));
    CHECK(std::get<model::MidiContent>(copy.content).notes.size() == 1);
    CHECK(fixture.track().arrangement.size() == 1);
    // A slot of an audio track takes nothing.
    arrangement.dragToSession(
        shell.document()->project().tracks.at(1).slots.front().id);
    CHECK(!shell.document()->project().tracks.at(1).slots.front().clip);
    arrangement.dragToSession(fixture.slot);
    arrangement.release(onClip, Qt::NoModifier);
    CHECK(shell.document()->undoText() == "Undo Copy Clip to Session");
    // Out and back in: an ordinary move; with Ctrl, a copy.
    arrangement.press(onClip, Qt::NoModifier, 1);
    arrangement.move(onClip + QPointF(10.0, 0.0), Qt::NoModifier);
    arrangement.dragToSession(fixture.slot);
    arrangement.dragToSession(std::nullopt);
    arrangement.move(onClip + QPointF(48.0, 0.0), Qt::NoModifier);
    arrangement.release(onClip + QPointF(48.0, 0.0), Qt::NoModifier);
    CHECK(shell.document()->undoText() == "Undo Move Clips");
    CHECK(fixture.track().arrangement.front().extent.position == beat(6));
    arrangement.press({7 * 24.0, 10.0}, Qt::ControlModifier, 1);
    arrangement.dragToSession(fixture.slot);
    arrangement.release({7 * 24.0, 10.0}, Qt::ControlModifier);
    CHECK(shell.document()->undoText() == "Undo Copy Clip to Session");
    arrangement.press({7 * 24.0, 10.0}, Qt::ControlModifier, 1);
    arrangement.dragToSession(fixture.slot);
    arrangement.dragToSession(std::nullopt);
    arrangement.cancelDrag();
    // Trims and rubber bands do not leave the arrangement.
    arrangement.press({(6 * 24.0) + 1.0, 10.0}, Qt::NoModifier, 1);
    arrangement.dragToSession(fixture.slot);
    CHECK(arrangement.dragging());
    arrangement.cancelDrag();
    arrangement.dragToSession(fixture.slot);
    CHECK(shell.document()->undoText() == "Undo Copy Clip to Session");
  }
}
