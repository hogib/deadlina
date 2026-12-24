// SPDX-License-Identifier: GPL-3.0-or-later
//
// The edges of the heavy views' rules: gestures with the modifiers and
// targets the main tests leave out, clips and notes at the borders of
// tiles, and inputs at the ends of their ranges.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lina/model/command.hpp"
#include "lina/ui/arrangement_tiles.hpp"
#include "lina/ui/arrangement_view.hpp"
#include "lina/ui/mesh.hpp"
#include "lina/ui/note_editor_view.hpp"
#include "lina/ui/placement.hpp"
#include "lina/ui/scene_text.hpp"
#include "lina/ui/session_view.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/testing/fake_overviews.hpp"
#include "lina/ui/testing/fake_playback.hpp"
#include "lina/ui/testing/headless.hpp"
#include "lina/ui/timeline.hpp"
#include "lina/ui/waveform.hpp"
#include "support/builders.hpp"

#include <QQuickWindow>
#include <QTest>

#include <memory>
#include <string>

namespace model = lina::model;
namespace ui = lina::ui;
using Catch::Approx;
using model::testing::beat;
using model::testing::beats;

namespace {

constexpr auto none = Qt::NoModifier;
constexpr std::int64_t quarter = model::ticksPerQuarter;
constexpr double beatPx = 24.0;
constexpr double row = 56.0;

struct Rig {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  lina::ui::testing::FakeOverviews overviews;
  ui::Shell shell{playback, files, "LINA test", QString(), &overviews};

  Rig() {
    shell.run("track.addMidi");
    shell.run("track.addMidi");
    shell.run("track.addAudio");
    shell.arrangement()->setViewport({800.0, 300.0});
    shell.session()->setViewport({700.0, 300.0});
    shell.editor()->setViewport({800.0, 400.0});
  }

  ui::DocumentController &document() { return *shell.document(); }
  const model::Track &track(int index) {
    return document().project().tracks.at(static_cast<std::size_t>(index));
  }
  model::ClipId add(int index, std::int64_t at, std::int64_t length,
                    std::vector<model::Note> notes = {}) {
    const model::AddClip command{
        .container = track(index).id,
        .clip = model::testing::makeMidiClip(beat(at), beats(length),
                                             std::move(notes)),
    };
    REQUIRE(document().perform("clip", command));
    for (const model::Clip &clip : track(index).arrangement) {
      if (clip.extent.position == beat(at)) {
        return clip.id;
      }
    }
    return {};
  }
  std::vector<std::int64_t> starts(int index) {
    std::vector<std::int64_t> result;
    for (const model::Clip &clip : track(index).arrangement) {
      result.push_back(clip.extent.position.ticks / quarter);
    }
    return result;
  }
};

} // namespace

TEST_CASE("arrangement gestures at their edges", "[ui][edges]") {
  Rig rig;
  // A third MIDI track before the audio one.
  REQUIRE(rig.document().perform(
      "track", model::AddTrack{
                   .kind = model::TrackKind::Midi, .name = "m", .index = 2}));
  ui::ArrangementController &view = *rig.shell.arrangement();
  const model::ClipId a = rig.add(0, 0, 4);
  const model::ClipId b = rig.add(0, 10, 4);
  const model::ClipId c = rig.add(1, 0, 4);

  // A rubber band with Ctrl adds to the selection; one ending left of a
  // clip on its row leaves that clip out.
  view.select({c});
  view.press({6 * beatPx, 10.0}, Qt::ControlModifier, 1);
  view.move({2 * beatPx, 20.0}, Qt::ControlModifier);
  CHECK(view.selection() == std::vector{a, c});
  view.release({2 * beatPx, 20.0}, Qt::ControlModifier);
  // A Ctrl click on an empty place keeps the selection.
  view.press({7 * beatPx, 10.0}, Qt::ControlModifier, 1);
  view.release({7 * beatPx, 10.0}, Qt::ControlModifier);
  CHECK(view.selectedCount() == 2);
  // A drag past the last track keeps the tracks it last fitted.
  view.select({c});
  view.press({2 * beatPx, row + 10.0}, none, 1);
  view.move({2 * beatPx, (5 * row) + 10.0}, none);
  view.release({2 * beatPx, (5 * row) + 10.0}, none);
  CHECK(rig.starts(1) == std::vector<std::int64_t>{0});
  // Two clips on two tracks move together, down and back up.
  view.select({a, c});
  view.press({2 * beatPx, 10.0}, none, 1);
  view.move({2 * beatPx, 10.0 + row}, none);
  view.release({2 * beatPx, 10.0 + row}, none);
  CHECK(rig.track(0).arrangement.size() == 1);
  CHECK(rig.track(1).arrangement.size() == 1);
  CHECK(rig.track(1).arrangement.front().id == a);
  view.press({2 * beatPx, 10.0 + row}, none, 1);
  view.move({2 * beatPx, 10.0}, none);
  view.release({2 * beatPx, 10.0}, none);
  CHECK(rig.track(0).arrangement.front().id == a);
  CHECK(rig.track(1).arrangement.front().id == c);

  // A copy with notes over another clip selects the copy only.
  REQUIRE(rig.document().perform(
      "notes",
      model::AddNotes{.clip = a,
                      .notes = {model::testing::makeNote(60, {}, beats(1))}}));
  view.select({a});
  view.press({2 * beatPx, 10.0}, Qt::ControlModifier, 1);
  view.move({11 * beatPx, 10.0}, Qt::ControlModifier);
  view.release({11 * beatPx, 10.0}, Qt::ControlModifier);
  REQUIRE(view.selectedCount() == 1);
  CHECK(view.selection().front() != a);
  CHECK(view.selection().front() != b);

  // A new clip inside a longer one splits it.
  REQUIRE(rig.document().perform(
      "long", model::AddClip{
                  .container = rig.track(1).id,
                  .clip = model::testing::makeMidiClip(beat(20), beats(16))}));
  CHECK(view.newMidiClip(rig.track(1).id, beat(24)));
  CHECK(rig.starts(1) == std::vector<std::int64_t>{0, 20, 24, 28});
  CHECK(rig.track(1).arrangement.at(2).extent.length == beats(4));
}

TEST_CASE("an audio clip goes only to audio tracks and slots", "[ui][edges]") {
  Rig rig;
  REQUIRE(rig.document().perform(
      "media", model::AddMedia{model::testing::makeMedia("media/a.wav")}));
  rig.shell.session()->addScene();
  REQUIRE(rig.document().perform(
      "audio", model::AddClip{.container = rig.track(2).id,
                              .clip = model::testing::makeAudioClip(
                                  rig.document().project().media.front().id,
                                  beat(4), beats(4))}));
  const model::ClipId audio = rig.track(2).arrangement.front().id;
  // Placing it on a MIDI track is refused; on its own, it moves.
  ui::ClipTarget target{
      .clip = audio,
      .track = rig.track(0).id,
      .extent = rig.track(2).arrangement.front().extent,
  };
  CHECK(ui::placeClips(rig.document().project(), std::span{&target, 1},
                       ui::Placement::Move)
            .empty());
  target.track = rig.track(2).id;
  target.extent.position = beat(8);
  CHECK(!ui::placeClips(rig.document().project(), std::span{&target, 1},
                        ui::Placement::Move)
             .empty());
  // Into the session: not into a MIDI track's slot, into the audio one's.
  ui::ArrangementController &view = *rig.shell.arrangement();
  view.press({6 * beatPx, (2 * row) + 10.0}, none, 1);
  view.dragToSession(rig.track(0).slots.front().id);
  CHECK(!rig.track(0).slots.front().clip);
  view.dragToSession(rig.track(2).slots.front().id);
  CHECK(rig.track(2).slots.front().clip);
  view.release({6 * beatPx, (2 * row) + 10.0}, none);
}

TEST_CASE("session gestures and commands at their edges", "[ui][edges]") {
  Rig rig;
  ui::SessionController &session = *rig.shell.session();
  for (int scene = 0; scene < 4; ++scene) {
    session.addScene();
  }
  const auto slot = [&rig](int track, int scene) {
    return rig.track(track).slots.at(static_cast<std::size_t>(scene)).id;
  };
  const auto put = [&rig, &slot](int track, int scene) {
    REQUIRE(rig.document().perform(
        "clip",
        model::AddClip{.container = slot(track, scene),
                       .clip = model::testing::makeMidiClip({}, beats(4))}));
  };
  const auto has = [&rig](int track, int scene) {
    return rig.track(track)
        .slots.at(static_cast<std::size_t>(scene))
        .clip.has_value();
  };
  const auto at = [](int track, int scene) {
    return QPointF(112.0 + (track * 112.0) + 56.0,
                   40.0 + (scene * 28.0) + 14.0);
  };
  put(0, 0);
  put(1, 0);

  // Out of range, nothing happens and nothing is shown.
  CHECK(session.slotState(0, -1).state == lina::bridge::SlotState::Empty);
  CHECK(session.slotState(0, 99).state == lina::bridge::SlotState::Empty);
  const auto requests = rig.playback.sessionRequests.size();
  session.launchClip(1, 1);
  session.launchClip(0, -1);
  session.launchScene(-1);
  CHECK(rig.playback.sessionRequests.size() == requests);
  // A selection of slots that went: no clips, no tracks to stop.
  session.select({model::SlotId{99'999}});
  CHECK(session.selectedClips().empty());
  session.stopSelection();
  CHECK(rig.playback.sessionRequests.size() == requests);
  // Selecting what is selected already changes nothing.
  session.select({slot(0, 0)});
  session.select({slot(0, 0)});
  session.selectScene(rig.document().project().scenes.front().id);
  session.selectScene(rig.document().project().scenes.front().id);
  CHECK(session.sceneSelected());

  // Two clips of one scene move sideways together, and back.
  session.select({slot(0, 0), slot(1, 0)});
  session.press(at(1, 0), none, 1);
  session.move(at(1, 0) + QPointF(0.0, 28.0), none);
  session.release(at(1, 0) + QPointF(0.0, 28.0), none);
  CHECK(has(0, 1));
  CHECK(has(1, 1));
  session.press(at(0, 1), none, 1);
  session.move(at(0, 0), none);
  session.release(at(0, 0), none);
  CHECK(has(0, 0));
  CHECK(has(1, 0));
  // Above the first scene it keeps where it last fitted.
  session.select({slot(0, 0)});
  session.press(at(0, 0), none, 1);
  session.move(at(0, 1), none);
  session.move(at(0, -3), none);
  session.release(at(0, -3), none);
  CHECK(has(0, 1));
  // With an empty slot selected too, at the bottom: the clip moves, the
  // empty slot has nowhere to go and is left out.
  session.select({slot(0, 1), slot(1, 3)});
  session.press(at(0, 1), none, 1);
  session.move(at(0, 2), none);
  session.release(at(0, 2), none);
  CHECK(has(0, 2));
  CHECK(session.selection() == std::vector{slot(0, 2)});
  // Grabbing the empty slot of the two: nothing goes to the arrangement.
  session.select({slot(1, 3), slot(0, 2)});
  session.press(at(1, 3), none, 1);
  session.move(at(1, 3) + QPointF(10.0, 0.0), none);
  session.dragToArrangement(std::pair{rig.track(1).id, beat(4)});
  CHECK(rig.track(1).arrangement.empty());
  // Back over the grid with Ctrl held from the start: a copy.
  session.cancelDrag();
  session.press(at(0, 2), Qt::ControlModifier, 1);
  session.dragToArrangement(std::pair{rig.track(0).id, beat(4)});
  session.dragToArrangement(std::nullopt);
  session.move(at(0, 3), Qt::ControlModifier);
  session.release(at(0, 3), Qt::ControlModifier);
  CHECK(has(0, 2));
  CHECK(has(0, 3));
  CHECK(rig.document().undoText() == "Undo Copy Clips");

  // Duplicating two clips of one track and an empty slot: each finds its
  // own empty slot below.
  session.addScene();
  session.select({slot(0, 2), slot(0, 3), slot(1, 2)});
  session.duplicateSelection();
  CHECK(has(0, 4));
  CHECK(session.selection() == std::vector{slot(0, 4)});
}

TEST_CASE("note gestures and commands at their edges", "[ui][edges]") {
  Rig rig;
  ui::ClipEditorController &editor = *rig.shell.editor();
  const model::ClipId clip =
      rig.add(0, 0, 16,
              {
                  model::testing::makeNote(84, beat(0), beats(4)),
                  model::testing::makeNote(83, beat(1), beats(1)),
                  model::testing::makeNote(84, beat(8), beats(1)),
              });
  editor.open(clip);
  editor.setViewport({800.0, 400.0});
  const auto x = [&editor](double beats) {
    return editor.xOf(model::TickPosition{
        static_cast<std::int64_t>(beats * static_cast<double>(quarter)),
    });
  };
  const auto y = [&editor](int pitch) { return editor.yOf(pitch) + 6.0; };
  const auto notes = [&editor] { return editor.notes(); };

  // Cursors: the start of a note, and a lane with no bar.
  CHECK(editor.cursorAt({x(0) + 1.0, y(84)}) == Qt::SizeHorCursor);
  CHECK(editor.cursorAt({x(3), editor.notesBottom() + 20.0}) ==
        Qt::ArrowCursor);
  // A rubber band with Ctrl; one that misses notes left and right.
  editor.press({x(6), y(80)}, Qt::ControlModifier, 1);
  editor.move({x(0.5), y(85)}, Qt::ControlModifier);
  CHECK(editor.selectedCount() == 2);
  editor.release({x(0.5), y(85)}, Qt::ControlModifier);
  editor.press({x(5), y(80)}, none, 1);
  editor.move({x(6), y(86)}, none);
  CHECK(editor.selection().empty());
  // While a drag goes on the rubber band is not there.
  editor.release({x(6), y(86)}, none);
  editor.press({x(8.5), y(84)}, none, 1);
  editor.move({x(9.5), y(84)}, none);
  CHECK(!editor.rubberBand().has_value());
  editor.cancelDrag();
  // A Ctrl click on an empty place keeps the selection.
  editor.select({notes().front().id});
  editor.press({x(12), y(70)}, Qt::ControlModifier, 1);
  editor.release({x(12), y(70)}, Qt::ControlModifier);
  CHECK(editor.selectedCount() == 1);

  // A copy over a kept note shortens it, and selects only the copy.
  editor.select({notes().at(1).id});
  editor.press({x(1.5), y(83)}, Qt::ControlModifier, 1);
  editor.move({x(1.5), y(84)}, Qt::ControlModifier);
  editor.release({x(1.5), y(84)}, Qt::ControlModifier);
  CHECK(notes().front().length == beats(1));
  REQUIRE(editor.selectedCount() == 1);
  CHECK(editor.selection().front() != notes().front().id);

  // A tempo change and an edit of a note reach the editor.
  REQUIRE(rig.document().perform(
      "tempo",
      model::SetProjectProperty{model::TempoValue{
          model::Tempo::fromHundredths(10'000).value_or(model::Tempo{})}}));
  editor.setViewport({800.0, 400.0});
  CHECK(editor.notes().size() == 4);

  // Two notes added at one place: one stays.
  const std::vector added{
      model::testing::makeNote(40, beat(12), beats(1)),
      model::testing::makeNote(40, beat(12), beats(2)),
  };
  const model::Clip &shown = *editor.clip();
  const auto commands = ui::placeNotes(shown, {}, added);
  REQUIRE(commands.size() == 1);
  CHECK(std::get<model::AddNotes>(commands.front()).notes.size() == 1);
}

TEST_CASE("placing keeps the extent a target gives", "[ui][edges]") {
  Rig rig;
  const model::ClipId clip = rig.add(0, 0, 4);
  ui::ClipTarget target{
      .clip = clip,
      .track = rig.track(0).id,
      .extent = rig.track(0).arrangement.front().extent,
  };
  target.extent.contentStart = beat(1);
  const auto commands = ui::placeClips(
      rig.document().project(), std::span{&target, 1}, ui::Placement::Move);
  REQUIRE(commands.size() == 1);
  CHECK(std::holds_alternative<model::SetClipProperty>(commands.front()));
}

TEST_CASE("shapes, text and grids at their limits", "[ui][edges]") {
  lina::ui::testing::enterHeadless("edges-shapes");
  const lina::ui::testing::GuiApplication app;
  ui::Mesh mesh;
  const ui::Rgba ink{.r = 1, .g = 1, .b = 1, .a = 255};
  mesh.triangle({0.0, 0.0, 0.0, 10.0}, ink);
  mesh.diamond({0.0, 0.0, 10.0, 0.0}, ink);
  mesh.diamond({0.0, 0.0, 0.0, 10.0}, ink);
  CHECK(mesh.empty());
  mesh.diamond({0.0, 0.0, 10.0, 20.0}, ink);
  REQUIRE(mesh.quadCount() == 1);
  CHECK(mesh.vertices().at(0).x == Approx(5.0F));
  CHECK(mesh.vertices().at(3).y == Approx(20.0F));

  ui::TextLayouts text;
  text.setFont(QFont());
  CHECK(text.elided(QStringLiteral("A long clip name"), 1.0).isEmpty());
  CHECK(!text.elided(QStringLiteral("A long clip name"), 1'000.0).isEmpty());
  std::vector<ui::Label> labels;
  labels.reserve(8'200);
  for (int index = 0; index < 8'200; ++index) {
    labels.push_back(
        {.position = {}, .text = QString::number(index), .colour = {}});
  }
  text.prepare(labels);
  CHECK(text.size() == 8'200);
  // Past the limit what nothing shows is forgotten; under it, nothing is.
  const std::vector<const std::vector<ui::Label> *> nothing;
  text.trim(nothing);
  CHECK(text.size() == 0);
  text.prepare(labels);
  const std::vector<const std::vector<ui::Label> *> all{&labels};
  text.trim(all);
  CHECK(text.size() == 8'200);

  // Bar numbers never come closer than every 1024 bars.
  const ui::TimeScale scale(ui::TimeScale::minPixelsPerQuarter, 0.0);
  const auto labelsFar =
      ui::barLabels(scale, model::TimeSignature{}, 2'000.0, 1e9);
  REQUIRE(!labelsFar.empty());
  CHECK(labelsFar.front().bar == 1);
}

TEST_CASE("a waveform answer for a store that has gone is dropped",
          "[ui][edges]") {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  ui::DocumentController document(playback, files, "LINA test");
  lina::ui::testing::FakeOverviews overviews;
  REQUIRE(document.perform(
      "media", model::AddMedia{model::testing::makeMedia("media/a.wav")}));
  {
    ui::WaveformStore store(document, overviews);
    CHECK(store.find(document.project().media.front().id) == nullptr);
  }
  overviews.deliver(lina::ui::testing::FakeOverviews::square(10, 1.0F));
  CHECK(overviews.waiting.empty());
}

TEST_CASE("slot progress without a loop length, and a gesture that makes a "
          "project modified",
          "[ui][edges]") {
  model::Clip clip = model::testing::makeMidiClip({}, beats(4));
  clip.loop = {.enabled = true, .start = {}, .length = {}};
  CHECK(ui::clipProgress(clip, beat(1)) == Approx(0.25));

  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  ui::DocumentController document(playback, files, "LINA test");
  REQUIRE(!document.modified());
  REQUIRE(document.beginGesture("Add Track"));
  CHECK(document.replaceGesture([](const model::Project &) {
    return std::vector<model::Command>{model::AddTrack{
        .kind = model::TrackKind::Midi, .name = "m", .index = 0}};
  }));
  CHECK(document.modified());
  document.endGesture();
}

namespace {

/// All three items in one window, without peers.
struct ViewRig {
  Rig rig;
  QQuickWindow window;
  ui::ArrangementView *arrangement{nullptr};
  ui::SessionGridView *session{nullptr};
  ui::NoteEditorView *notes{nullptr};

  ViewRig() {
    window.resize(900, 900);
    auto timeline = std::make_unique<ui::ArrangementView>(window.contentItem());
    arrangement = timeline.release();
    auto grid = std::make_unique<ui::SessionGridView>(window.contentItem());
    session = grid.release();
    auto editor = std::make_unique<ui::NoteEditorView>(window.contentItem());
    notes = editor.release();
    arrangement->setSize({900, 300});
    session->setPosition({0, 300});
    session->setSize({900, 300});
    notes->setPosition({0, 600});
    notes->setSize({900, 300});
    arrangement->setShell(&rig.shell);
    session->setShell(&rig.shell);
    notes->setShell(&rig.shell);
    window.show();
    REQUIRE(QTest::qWaitForWindowExposed(&window));
  }
  void frame() { window.grabWindow(); }
};

} // namespace

TEST_CASE("the items draw at the borders of their tiles", "[ui][edges][view]") {
  lina::ui::testing::enterHeadless("edges-tiles");
  const lina::ui::testing::GuiApplication app;
  const lina::ui::testing::DeferredDeletes deferred;
  ViewRig views;
  Rig &rig = views.rig;
  ui::Shell &shell = rig.shell;
  // A loop range, a clip across the first tile's edge, a narrow one, one
  // without a name, one light enough for dark text, one past the tile.
  REQUIRE(rig.document().perform(
      "loop", model::SetProjectProperty{model::LoopRangeValue{
                  {.enabled = true, .start = beat(4), .length = beats(8)}}}));
  const model::ClipId across = rig.add(0, 40, 8);
  rig.add(0, 2, 1);
  REQUIRE(rig.document().perform(
      "narrow", model::AddClip{.container = rig.track(0).id,
                               .clip = model::testing::makeMidiClip(
                                   beat(5), {quarter / 4})}));
  model::Clip nameless = model::testing::makeMidiClip(beat(8), beats(4));
  nameless.name.clear();
  nameless.colour.rgb = 0xF0F0F0;
  REQUIRE(rig.document().perform(
      "nameless",
      model::AddClip{.container = rig.track(0).id, .clip = nameless}));
  rig.add(0, 100, 4);
  // An audio clip longer than its region.
  REQUIRE(rig.document().perform(
      "media", model::AddMedia{model::testing::makeMedia("media/a.wav")}));
  model::Clip const audio = model::testing::makeAudioClip(
      rig.document().project().media.front().id, beat(0), beats(8));
  REQUIRE(rig.document().perform(
      "audio", model::AddClip{.container = rig.track(2).id, .clip = audio}));
  // A light clip whose name is drawn dark.
  model::Clip light = model::testing::makeMidiClip(beat(14), beats(4));
  light.name = "Light";
  light.colour.rgb = 0xF8F8F8;
  REQUIRE(rig.document().perform(
      "light", model::AddClip{.container = rig.track(1).id, .clip = light}));
  // The waveform is asked for when the tile is built, and arrives after.
  views.frame();
  REQUIRE(!rig.overviews.waiting.empty());
  rig.overviews.deliver(lina::ui::testing::FakeOverviews::square(96'000, 0.5F));
  views.frame();
  const ui::TileContent *first =
      views.arrangement->tile({.band = 0, .column = 0});
  const ui::TileContent *second =
      views.arrangement->tile({.band = 0, .column = 1});
  REQUIRE(first != nullptr);
  REQUIRE(second != nullptr);
  CHECK(views.arrangement->tile({.band = 9, .column = 99}) == nullptr);
  // The clip across the edge is in both tiles, its name in the first only;
  // the audio clip of the third track is in the same band.
  CHECK(first->clips == 6);
  CHECK(second->clips == 1);
  CHECK(second->labels.empty());
  // The audio clip's waveform stops where its region ends.
  const ui::TileContent *audioTile =
      views.arrangement->tile({.band = 0, .column = 0});
  REQUIRE(audioTile != nullptr);
  CHECK(audioTile->mesh.quadCount() < 8 * 24);
  // A rubber band is drawn while it is dragged.
  shell.arrangement()->press({60 * beatPx, 10.0}, none, 1);
  shell.arrangement()->move({70 * beatPx, row + 10.0}, none);
  views.frame();
  shell.arrangement()->cancelDrag();
  // A tile built and dropped before it was ever drawn.
  shell.arrangement()->scrollBy(5'000.0, 0.0);
  views.arrangement->ensurePolished();
  shell.arrangement()->scrollBy(-5'000.0, 0.0);
  views.frame();
  CHECK(views.arrangement->tile({.band = 0, .column = 0}) != nullptr);
  std::ignore = across;

  // The session grid: an arrangement edit on a track, a track and a scene
  // with empty names, a tile dropped before it was drawn.
  shell.session()->addScene();
  REQUIRE(rig.document().perform(
      "scene name",
      model::RenameScene{.scene = rig.document().project().scenes.front().id,
                         .name = ""}));
  REQUIRE(rig.document().perform(
      "track name", model::SetTrackProperty{.track = rig.track(1).id,
                                            .property = model::NameValue{""}}));
  model::Clip slotClip = model::testing::makeMidiClip({}, beats(4));
  slotClip.name.clear();
  REQUIRE(rig.document().perform(
      "slot", model::AddClip{.container = rig.track(1).slots.front().id,
                             .clip = slotClip}));
  views.frame();
  CHECK(views.session->tile(model::TrackId{99'999}) == nullptr);
  CHECK(views.session->tile(rig.track(1).id)->labels.empty());
  for (int index = 0; index < 12; ++index) {
    shell.run("track.addMidi");
  }
  views.frame();
  shell.session()->scrollBy(5'000.0, 0.0);
  views.session->ensurePolished();
  shell.session()->scrollBy(-5'000.0, 0.0);
  views.frame();
  // A drag with no arrangement to drag onto, with Alt, and after Escape.
  const QPoint slot(112 + 168, 300 + 40 + 14);
  QTest::mousePress(&views.window, Qt::LeftButton, Qt::AltModifier, slot);
  QTest::mouseMove(&views.window, slot + QPoint(0, 20));
  shell.session()->cancelDrag();
  QTest::mouseMove(&views.window, slot + QPoint(0, 40));
  QTest::mouseRelease(&views.window, Qt::LeftButton, Qt::AltModifier,
                      slot + QPoint(0, 40));
  // The arrangement: a drag with no session to drag onto, after Escape.
  QTest::mousePress(&views.window, Qt::LeftButton, {}, {60, 24 + 10});
  QTest::mouseMove(&views.window, {100, 24 + 10});
  shell.arrangement()->cancelDrag();
  QTest::mouseMove(&views.window, {140, 24 + 10});
  QTest::mouseRelease(&views.window, Qt::LeftButton, {}, {140, 24 + 10});
  // An ungrab after the shell went.
  QTest::mousePress(&views.window, Qt::LeftButton, {}, {60, 24 + 10});
  views.arrangement->setShell(nullptr);
  views.arrangement->ungrabMouse();
  QTest::mouseRelease(&views.window, Qt::LeftButton, {}, {60, 24 + 10});
  views.arrangement->setShell(&shell);
  QTest::mousePress(&views.window, Qt::LeftButton, {}, slot);
  views.session->setShell(nullptr);
  views.session->ungrabMouse();
  QTest::mouseRelease(&views.window, Qt::LeftButton, {}, slot);
  views.session->setShell(&shell);

  // The note editor: a looped clip, a band, columns that leave sight.
  model::Clip looped = model::testing::makeMidiClip(
      beat(200), beats(64),
      {
          model::testing::makeNote(72, beat(1), beats(1)),
          model::testing::makeNote(72, beat(60), beats(1)),
      });
  looped.loop = {.enabled = true, .start = beat(0), .length = beats(8)};
  REQUIRE(rig.document().perform(
      "looped", model::AddClip{.container = rig.track(0).id, .clip = looped}));
  shell.editor()->open(rig.track(0).arrangement.back().id);
  views.frame();
  CHECK(views.notes->tile(99) == nullptr);
  shell.editor()->press({400.0, 120.0}, none, 1);
  shell.editor()->move({500.0, 200.0}, none);
  views.frame();
  shell.editor()->cancelDrag();
  shell.editor()->scrollBy(3'000.0, 0.0);
  views.frame();
  CHECK(views.notes->tile(0) == nullptr);
  QTest::mousePress(&views.window, Qt::LeftButton, {}, {400, 720});
  views.notes->setShell(nullptr);
  views.notes->ungrabMouse();
  QTest::mouseRelease(&views.window, Qt::LeftButton, {}, {400, 720});
  views.notes->setSize({880, 300});
  views.session->setSize({880, 300});
  views.arrangement->setSize({880, 300});
  views.session->setShell(nullptr);
  views.arrangement->setShell(nullptr);
  views.session->setSize({870, 300});
  views.arrangement->setSize({870, 300});
}

TEST_CASE("the session's slot selection, bands and drags at their edges",
          "[ui][edges]") {
  Rig rig;
  ui::SessionController &session = *rig.shell.session();
  // No scenes: the arrow keys have nothing to select.
  session.moveSelection(1, 0);
  CHECK(session.selection().empty());
  for (int scene = 0; scene < 12; ++scene) {
    session.addScene();
  }
  // Scenes and no tracks.
  ui::Shell bare{rig.playback, rig.files, "LINA test", QString(),
                 &rig.overviews};
  bare.session()->addScene();
  bare.workspace()->setFocusedPane(ui::Workspace::Pane::Session);
  CHECK(!bare.commands()->isEnabled("edit.moveLater"));
  bare.session()->moveSelection(0, 1);
  CHECK(bare.session()->selection().empty());

  // A small grid: moving off it scrolls the selection into sight.
  session.setViewport({112.0 + 112.0 + 50.0, 40.0 + (3 * 28.0) + 24.0});
  session.clearSelection();
  session.moveSelection(0, 0);
  session.moveSelection(2, 0);
  CHECK(session.scrollX() > 0.0);
  session.moveSelection(-2, 0);
  CHECK(session.scrollX() == 0.0);
  session.moveSelection(0, 8);
  CHECK(session.scrollY() > 0.0);
  session.moveSelection(0, -8);
  CHECK(session.scrollY() == 0.0);

  // What the engine says about a slot it does not have is nothing.
  lina::bridge::SessionView view;
  view.tracks.push_back({
      .track = rig.track(0).id,
      .suspended = false,
      .slots =
          {
              {
                  .slot = rig.track(0).slots.front().id,
                  .state = lina::bridge::SlotState::Empty,
                  .position = {},
              },
          },
  });
  rig.playback.sessionShown = view;
  session.poll();
  CHECK(session.slotState(0, -1).state == lina::bridge::SlotState::Empty);
  CHECK(session.slotState(0, 5).state == lina::bridge::SlotState::Empty);

  session.setViewport({700.0, 300.0});
  const auto at = [](int track, int scene) {
    return QPointF(112.0 + (track * 112.0) + 56.0,
                   40.0 + (scene * 28.0) + 14.0);
  };
  // A band that does not get going, and one drawn with Ctrl.
  session.press(at(0, 0), none, 1);
  CHECK(!session.rubberBand().has_value());
  session.move(at(0, 0) + QPointF(1.0, 0.0), none);
  CHECK(!session.rubberBand().has_value());
  session.release(at(0, 0), none);
  session.press(at(1, 1), Qt::ControlModifier, 1);
  session.move(at(1, 2), Qt::ControlModifier);
  CHECK(session.selectedCount() == 3);
  session.release(at(1, 2), Qt::ControlModifier);

  // Clips of one scene moving left together; then too far left.
  const auto put = [&rig](int track, int scene) {
    const model::AddClip command{
        .container =
            rig.track(track).slots.at(static_cast<std::size_t>(scene)).id,
        .clip = model::testing::makeMidiClip({}, beats(4)),
    };
    REQUIRE(rig.document().perform("clip", command));
  };
  put(0, 4);
  put(1, 4);
  // A third MIDI track to move into.
  REQUIRE(rig.document().perform(
      "track", model::AddTrack{
                   .kind = model::TrackKind::Midi, .name = "m", .index = 0}));
  session.select({rig.track(1).slots.at(4).id, rig.track(2).slots.at(4).id});
  session.press(at(2, 4), none, 1);
  session.move(at(1, 4), none);
  session.move(at(-1, 4), none);
  session.release(at(-1, 4), none);
  CHECK(rig.track(0).slots.at(4).clip.has_value());
  CHECK(rig.track(1).slots.at(4).clip.has_value());
  // A press on a clip cancelled before it moves changes nothing.
  session.press(at(0, 4), none, 1);
  session.cancelDrag();
  CHECK(rig.track(0).slots.at(4).clip.has_value());
  // A duplicate of a slot that went is nothing.
  session.select({model::SlotId{99'999}});
  session.duplicateSelection();
  CHECK(!rig.document().notice().isEmpty());
}

TEST_CASE("an audio clip dragged out of the session shows where it fits",
          "[ui][edges]") {
  Rig rig;
  rig.shell.session()->addScene();
  REQUIRE(rig.document().perform(
      "media", model::AddMedia{model::testing::makeMedia("media/a.wav")}));
  const model::AddClip command{
      .container = rig.track(2).slots.front().id,
      .clip = model::testing::makeAudioClip(
          rig.document().project().media.front().id, {}, beats(4)),
  };
  REQUIRE(rig.document().perform("audio", command));
  ui::SessionController &session = *rig.shell.session();
  session.press({112.0 + 224.0 + 56.0, 40.0 + 14.0}, none, 1);
  session.dragToArrangement(std::pair{rig.track(2).id, beat(4)});
  CHECK(session.arrangementHint()
            .value_or(ui::SessionController::ArrangementHint{})
            .accepted);
  session.dragToArrangement(std::pair{rig.track(0).id, beat(4)});
  CHECK(!session.arrangementHint()
             .value_or(ui::SessionController::ArrangementHint{.track = {},
                                                              .accepted = true})
             .accepted);
  session.cancelDrag();
  // And out of the arrangement into the session.
  REQUIRE(rig.document().perform(
      "audio", model::AddClip{.container = rig.track(2).id,
                              .clip = model::testing::makeAudioClip(
                                  rig.document().project().media.front().id, {},
                                  beats(4))}));
  ui::ArrangementController &lanes = *rig.shell.arrangement();
  lanes.press({2 * beatPx, (2 * row) + 10.0}, none, 1);
  lanes.dragToSession(rig.track(2).slots.front().id);
  CHECK(lanes.sessionHint()
            .value_or(ui::ArrangementController::SessionHint{})
            .accepted);
  lanes.cancelDrag();
}

TEST_CASE("a downward triangle, a cross of nothing, and an overview from a "
          "project folder that cannot be read",
          "[ui][edges]") {
  const auto folder = lina::ui::testing::enterHeadless("edges-more");
  const lina::ui::testing::GuiApplication app;
  ui::Mesh mesh;
  const ui::Rgba ink{.r = 1, .g = 1, .b = 1, .a = 255};
  mesh.triangleDown({0.0, 0.0, 0.0, 10.0}, ink);
  mesh.triangleDown({0.0, 0.0, 10.0, 0.0}, ink);
  mesh.cross({5.0, 5.0, 0.0, 0.0}, 2.0, ink);
  CHECK(mesh.empty());
  mesh.triangleDown({0.0, 0.0, 10.0, 8.0}, ink);
  REQUIRE(mesh.quadCount() == 1);
  CHECK(mesh.vertices().at(2).y == Catch::Approx(8.0F));
  CHECK(mesh.vertices().at(2).x == Catch::Approx(5.0F));
  mesh.cross({0.0, 0.0, 10.0, 10.0}, 2.0, ink);
  CHECK(mesh.quadCount() == 3);

  lina::format::PosixFileSystem files;
  ui::MediaOverviewSource source(files);
  bool answered = false;
  bool got = true;
  source.request(folder / "missing.wav", "feed", folder / "Project",
                 [&](const std::optional<lina::media::Overview> &overview) {
                   answered = true;
                   got = overview.has_value();
                 });
  REQUIRE(lina::ui::testing::spinUntil([&] { return answered; }));
  CHECK(!got);
}
