// SPDX-License-Identifier: GPL-3.0-or-later
//
// Defects found in review of the heavy views, each pinned by the test that
// reproduced it: trimming next to a neighbour, a stale note selection, what a
// duplicate selects, a clip editor that let go of its clip, text layouts
// trimmed under tiles that still show them, overviews cached in the working
// directory, labels covered by the next tile, waveforms after a relink, and
// a start marker that is view state and no undo step.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lina/model/command.hpp"
#include "lina/ui/appearance.hpp"
#include "lina/ui/arrangement_controller.hpp"
#include "lina/ui/arrangement_view.hpp"
#include "lina/ui/automation_controller.hpp"
#include "lina/ui/clip_editor_controller.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/note_editor_view.hpp"
#include "lina/ui/placement.hpp"
#include "lina/ui/scene_text.hpp"
#include "lina/ui/session_view.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/testing/fake_overviews.hpp"
#include "lina/ui/testing/fake_playback.hpp"
#include "lina/ui/testing/headless.hpp"
#include "lina/ui/transport_controller.hpp"
#include "lina/ui/waveform.hpp"
#include "support/builders.hpp"

#include <QQuickWindow>
#include <QTest>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <numbers>
#include <string>

namespace model = lina::model;
namespace ui = lina::ui;
using model::testing::beat;
using model::testing::beats;

namespace {

constexpr std::int64_t quarter = model::ticksPerQuarter;
constexpr auto none = Qt::NoModifier;
constexpr double beatPx = 24.0;

/// Adds a track at the end and gives its identity.
model::TrackId addTrack(ui::DocumentController &document,
                        model::TrackKind kind) {
  REQUIRE(document.perform(
      "track", model::AddTrack{.kind = kind,
                               .name = "t",
                               .index = document.project().tracks.size()}));
  return document.project().tracks.back().id;
}

/// A MIDI track with an arrangement controller and a clip editor over it.
struct Rig {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  ui::DocumentController document{playback, files, "LINA test"};
  ui::TransportController transport{document, playback};
  ui::Appearance appearance;
  ui::AutomationController automation{document, transport, playback};
  ui::ArrangementController arrangement{document, transport, automation,
                                        appearance};
  ui::ClipEditorController editor{document, appearance};
  model::TrackId midi{addTrack(document, model::TrackKind::Midi)};

  Rig() { arrangement.setViewport({800.0, 300.0}); }

  model::ClipId add(model::TrackId track, std::int64_t at,
                    std::int64_t length) {
    const model::AddClip command{
        .container = track,
        .clip = model::testing::makeMidiClip(beat(at), beats(length)),
    };
    REQUIRE(document.perform("clip", command));
    for (const model::Clip &clip :
         model::findTrack(document.project(), track)->arrangement) {
      if (clip.extent.position == beat(at)) {
        return clip.id;
      }
    }
    return {};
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
};

using Pairs = std::vector<std::pair<std::int64_t, std::int64_t>>;

} // namespace

TEST_CASE("trimming a clip's start leaves a neighbour right after it alone",
          "[ui][review]") {
  Rig rig;
  SECTION("with no gap") {
    rig.add(rig.midi, 0, 4);
    rig.add(rig.midi, 4, 4);
    rig.arrangement.press({2.0, 10.0}, none, 1);
    rig.arrangement.move({(beatPx / 2) + 2, 10.0}, none);
    rig.arrangement.move({beatPx + 2, 10.0}, none);
    rig.arrangement.release({beatPx + 2, 10.0}, none);
    CHECK(rig.beatsOf(rig.midi) == Pairs{{1, 4}, {4, 8}});
  }
  SECTION("with a gap smaller than the trim") {
    rig.add(rig.midi, 0, 4);
    rig.add(rig.midi, 5, 4);
    rig.arrangement.press({2.0, 10.0}, none, 1);
    rig.arrangement.move({(2 * beatPx) + 2, 10.0}, none);
    rig.arrangement.release({(2 * beatPx) + 2, 10.0}, none);
    CHECK(rig.beatsOf(rig.midi) == Pairs{{2, 4}, {5, 9}});
  }
  SECTION("a target that changes position and length next to a neighbour") {
    const model::ClipId first = rig.add(rig.midi, 0, 4);
    rig.add(rig.midi, 4, 4);
    ui::ClipTarget target{
        .clip = first,
        .track = rig.midi,
        .extent = model::findClip(rig.document.project(), first).clip->extent,
    };
    target.extent.position = beat(3);
    target.extent.length = beats(1);
    const auto commands = ui::placeClips(
        rig.document.project(), std::span{&target, 1}, ui::Placement::Move);
    REQUIRE(rig.document.perform("trim", commands));
    CHECK(rig.beatsOf(rig.midi) == Pairs{{3, 4}, {4, 8}});
  }
}

TEST_CASE("a quantise that merges two notes leaves no deleted note selected",
          "[ui][review]") {
  Rig rig;
  const model::AddClip command{
      .container = rig.midi,
      .clip = model::testing::makeMidiClip(
          {}, beats(4),
          {
              model::testing::makeNote(60, {0}, {quarter / 8}),
              model::testing::makeNote(60, {quarter / 8}, {quarter / 8}),
          }),
  };
  REQUIRE(rig.document.perform("clip", command));
  rig.editor.setViewport({800.0, 400.0});
  rig.editor.open(rig.document.project().tracks.front().arrangement.front().id);
  rig.editor.selectAll();
  rig.editor.snapCoarser();
  rig.editor.snapCoarser();
  rig.editor.quantise();
  CHECK(std::cmp_equal(rig.editor.selectedCount(), rig.editor.notes().size()));
  const auto before = rig.editor.notes().size();
  rig.editor.deleteSelection();
  CHECK(rig.editor.notes().size() < before);
}

TEST_CASE("a duplicate selects its copies and not pieces of clips it split",
          "[ui][review]") {
  Rig rig;
  const model::TrackId second = addTrack(rig.document, model::TrackKind::Midi);
  const model::ClipId a = rig.add(rig.midi, 0, 4);
  const model::ClipId b = rig.add(second, 0, 8);
  rig.add(rig.midi, 6, 10);
  rig.arrangement.select({a, b});
  rig.arrangement.duplicateSelection();
  // The copies are at beat 8 on both tracks; the clip at 6 to 16 was split.
  REQUIRE(rig.arrangement.selectedCount() == 2);
  for (const model::ClipId clip : rig.arrangement.selection()) {
    CHECK(model::findClip(rig.document.project(), clip).clip->extent.position ==
          beat(8));
  }
  // A copy by dragging selects the same way.
  rig.arrangement.select({a});
  rig.arrangement.press({2 * beatPx, 10.0}, Qt::ControlModifier, 1);
  rig.arrangement.move({11 * beatPx, 10.0}, Qt::ControlModifier);
  rig.arrangement.release({11 * beatPx, 10.0}, Qt::ControlModifier);
  REQUIRE(rig.arrangement.selectedCount() == 1);
  CHECK(model::findClip(rig.document.project(),
                        rig.arrangement.selection().front())
            .clip->extent.position == beat(9));
}

TEST_CASE("the clip editor keeps its clip through a drag that covers it",
          "[ui][review]") {
  Rig rig;
  rig.add(rig.midi, 0, 4);
  const model::ClipId b = rig.add(rig.midi, 8, 4);
  rig.editor.open(b);
  rig.arrangement.press({2 * beatPx, 10.0}, none, 1);
  rig.arrangement.move({6 * beatPx, 10.0}, none);
  rig.arrangement.move({10 * beatPx, 10.0}, none);
  CHECK(!rig.editor.hasClip());
  rig.arrangement.move({3 * beatPx, 10.0}, none);
  CHECK(rig.editor.hasClip());
  rig.arrangement.move({10 * beatPx, 10.0}, none);
  rig.arrangement.cancelDrag();
  CHECK(rig.editor.clipId() == b);
  CHECK(rig.editor.hasClip());
}

TEST_CASE("trimmed text layouts never miss a label that is still shown",
          "[ui][review]") {
  lina::ui::testing::enterHeadless("review-text");
  const lina::ui::testing::GuiApplication app;
  ui::TextLayouts text;
  text.setFont(QFont());
  std::vector<ui::Label> const shown{
      {.position = {}, .text = "kept", .colour = {}},
  };
  std::vector<ui::Label> many;
  many.reserve(9'000);
  for (int index = 0; index < 9'000; ++index) {
    many.push_back(
        {.position = {}, .text = QString::number(index), .colour = {}});
  }
  text.prepare(shown);
  text.prepare(many);
  // Only what nothing shows is forgotten.
  const std::vector<const std::vector<ui::Label> *> inUse{&shown};
  text.trim(inUse);
  CHECK(text.size() == 1);
  const std::vector<const std::vector<ui::Label> *> nothing;
  text.trim(nothing);
  CHECK(text.size() == 1);
}

TEST_CASE("an arrangement view filled again after a text trim, and one that "
          "polishes hidden",
          "[ui][review][view]") {
  lina::ui::testing::enterHeadless("review-trim");
  const lina::ui::testing::GuiApplication app;
  const lina::ui::testing::DeferredDeletes deferred;
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  lina::ui::testing::FakeOverviews overviews;
  ui::Shell shell{playback, files, "LINA test", QString(), &overviews};
  QQuickWindow window;
  window.resize(4000, 4000);
  auto item = std::make_unique<ui::ArrangementView>(window.contentItem());
  ui::ArrangementView *view = item.release();
  view->setSize({4000, 4000});
  view->setShell(&shell);
  window.show();
  REQUIRE(QTest::qWaitForWindowExposed(&window));
  auto &document = *shell.document();
  for (int track = 0; track < 240; ++track) {
    const model::TrackId id = addTrack(document, model::TrackKind::Midi);
    std::vector<model::Command> commands;
    for (int index = 0; index < 55; ++index) {
      model::Clip clip =
          model::testing::makeMidiClip(beat(std::int64_t{4} * index), beats(4));
      clip.name = "c" + std::to_string(track) + "-" + std::to_string(index);
      commands.emplace_back(model::AddClip{.container = id, .clip = clip});
    }
    REQUIRE(document.perform("clips", commands));
  }
  window.grabWindow();
  const double row = shell.arrangement()->trackHeight();
  shell.arrangement()->scrollBy(0.0, 72 * row);
  window.grabWindow();
  shell.arrangement()->scrollBy(0.0, 72 * row);
  window.grabWindow();
  shell.arrangement()->scrollBy(0.0, row);
  window.grabWindow();
  // A new scene graph fills every kept tile again.
  QQuickWindow other;
  other.resize(4000, 4000);
  view->setParentItem(other.contentItem());
  other.show();
  REQUIRE(QTest::qWaitForWindowExposed(&other));
  other.grabWindow();
  CHECK(view->tileCount() > 0);
  // Hidden, it keeps polishing; shown again, it fills what it built.
  view->setVisible(false);
  for (int step = 0; step < 4; ++step) {
    shell.arrangement()->scrollBy(0.0, -60 * row);
    view->ensurePolished();
  }
  view->setVisible(true);
  other.grabWindow();
  CHECK(view->tileCount() > 0);
  view->setParentItem(window.contentItem());
}

namespace {

/// A mono 16-bit WAV file of a 440 Hz sine.
void writeWav(const std::filesystem::path &path) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary);
  const auto word = [&out](std::uint32_t value, int bytes) {
    for (int index = 0; index < bytes; ++index) {
      out.put(static_cast<char>((value >> (8U * static_cast<unsigned>(index))) &
                                0xFFU));
    }
  };
  constexpr std::uint32_t frames = 4'800;
  out.write("RIFF", 4);
  word(36 + (frames * 2), 4);
  out.write("WAVEfmt ", 8);
  word(16, 4);
  word(1, 2);
  word(1, 2);
  word(48'000, 4);
  word(96'000, 4);
  word(2, 2);
  word(16, 2);
  out.write("data", 4);
  word(frames * 2, 4);
  for (std::uint32_t frame = 0; frame < frames; ++frame) {
    const double value =
        0.5 * std::sin(2.0 * std::numbers::pi * 440.0 * frame / 48'000.0);
    word(static_cast<std::uint16_t>(
             static_cast<std::int16_t>(std::lround(value * 32'767.0))),
         2);
  }
}

} // namespace

TEST_CASE("an overview of a project without a folder is not cached on disk",
          "[ui][review]") {
  const auto folder = lina::ui::testing::enterHeadless("review-cache");
  const lina::ui::testing::GuiApplication app;
  const std::filesystem::path base = std::filesystem::current_path();
  const std::filesystem::path wav = folder / "tone.wav";
  writeWav(wav);
  std::filesystem::remove_all(base / "cache");
  lina::format::PosixFileSystem files;
  ui::MediaOverviewSource source(files);
  bool done = false;
  bool got = false;
  source.request(wav, "abc123", {},
                 [&](const std::optional<lina::media::Overview> &overview) {
                   done = true;
                   got = overview.has_value();
                 });
  REQUIRE(lina::ui::testing::spinUntil([&] { return done; }));
  CHECK(got);
  CHECK(!std::filesystem::exists(base / "cache"));
}

TEST_CASE("a relinked file's waveform is asked for again", "[ui][review]") {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  ui::DocumentController document(playback, files, "LINA test");
  lina::ui::testing::FakeOverviews overviews;
  ui::WaveformStore store(document, overviews);
  REQUIRE(document.perform(
      "media", model::AddMedia{model::testing::makeMedia("/gone/a.wav")}));
  const model::MediaId media = document.project().media.front().id;
  CHECK(store.find(media) == nullptr);
  overviews.deliver(std::nullopt);
  CHECK(store.find(media) == nullptr);
  CHECK(overviews.requests == 1);
  REQUIRE(document.perform(
      "relink", model::RelinkMedia{.media = media, .path = "/found/a.wav"}));
  CHECK(store.find(media) == nullptr);
  REQUIRE(overviews.waiting.size() == 1);
  CHECK(overviews.waiting.front().file == "/found/a.wav");
  overviews.deliver(lina::ui::testing::FakeOverviews::square(100, 0.5F));
  CHECK(store.find(media) != nullptr);
  // Relinked again while its answer is on the way: that answer is for the
  // file it was, and only the one for the new file counts.
  REQUIRE(document.perform(
      "relink", model::RelinkMedia{.media = media, .path = "/again/a.wav"}));
  CHECK(store.find(media) == nullptr);
  REQUIRE(document.perform(
      "relink", model::RelinkMedia{.media = media, .path = "/last/a.wav"}));
  CHECK(store.find(media) == nullptr);
  REQUIRE(overviews.waiting.size() == 2);
  std::vector<lina::ui::testing::FakeOverviews::Request> waiting =
      std::exchange(overviews.waiting, {});
  waiting.at(0).done(lina::ui::testing::FakeOverviews::square(10, 0.5F));
  CHECK(store.find(media) == nullptr);
  waiting.at(1).done(lina::ui::testing::FakeOverviews::square(20, 0.5F));
  REQUIRE(store.find(media) != nullptr);
  CHECK(store.find(media)->frames() == 20);
}

TEST_CASE("the name of a clip whose start is scrolled away shows at the left "
          "edge",
          "[ui][review][view]") {
  lina::ui::testing::enterHeadless("review-pinned");
  const lina::ui::testing::GuiApplication app;
  const lina::ui::testing::DeferredDeletes deferred;
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  lina::ui::testing::FakeOverviews overviews;
  ui::Shell shell{playback, files, "LINA test", QString(), &overviews};
  QQuickWindow window;
  window.resize(800, 300);
  auto item = std::make_unique<ui::ArrangementView>(window.contentItem());
  ui::ArrangementView *view = item.release();
  view->setSize({800, 300});
  view->setShell(&shell);
  window.show();
  REQUIRE(QTest::qWaitForWindowExposed(&window));
  shell.run("track.addMidi");
  shell.run("track.addMidi");
  model::Clip clip = model::testing::makeMidiClip(beat(0), beats(64));
  clip.name = "Long clip";
  REQUIRE(shell.document()->perform(
      "clip",
      model::AddClip{.container = shell.document()->project().tracks.at(0).id,
                     .clip = clip}));
  model::Clip nameless = model::testing::makeMidiClip(beat(0), beats(64));
  nameless.name.clear();
  REQUIRE(shell.document()->perform(
      "clip",
      model::AddClip{.container = shell.document()->project().tracks.at(1).id,
                     .clip = nameless}));
  window.grabWindow();
  CHECK(view->pinnedLabels().empty());
  shell.arrangement()->scrollBy(240.0, 0.0);
  window.grabWindow();
  REQUIRE(view->pinnedLabels().size() == 1);
  CHECK(view->pinnedLabels().front().text == "Long clip");
  CHECK(view->pinnedLabels().front().position.x() == 4.0);
  // Past the clip's end there is nothing to pin; in rows too short for
  // text, nothing either.
  shell.arrangement()->scrollBy(64 * 24.0, 0.0);
  window.grabWindow();
  CHECK(view->pinnedLabels().empty());
  shell.arrangement()->scrollBy(-64 * 24.0, 0.0);
  for (int step = 0; step < 10; ++step) {
    shell.arrangement()->shorterTracks();
  }
  window.grabWindow();
  CHECK(view->pinnedLabels().empty());
}

TEST_CASE("moving the start marker is no undo step", "[ui][review]") {
  Rig rig;
  const QString before = rig.document.undoText();
  rig.arrangement.rulerPress(3 * beatPx, none);
  CHECK(rig.transport.startMarker() == beat(3));
  CHECK(rig.document.undoText() == before);
  rig.arrangement.press({5 * beatPx, 10.0}, none, 1);
  rig.arrangement.release({5 * beatPx, 10.0}, none);
  CHECK(rig.transport.startMarker() == beat(5));
  CHECK(rig.document.undoText() == before);
  rig.transport.play();
  CHECK(rig.playback.playedFrom.back() == beat(5));
}

TEST_CASE("the start marker, zoom and scroll come back with the project's "
          "view, and an older project starts where its document says",
          "[ui][review][files]") {
  const auto scratch = lina::ui::testing::enterHeadless("review-view-state");
  const lina::ui::testing::GuiApplication app;
  lina::format::PosixFileSystem files;
  lina::ui::testing::FakeOverviews overviews;
  {
    lina::ui::testing::FakePlayback playback;
    ui::Shell shell{playback, files, "LINA test", QString(), &overviews};
    shell.run("track.addMidi");
    shell.transport()->setStartMarker(beat(6));
    shell.arrangement()->zoomIn();
    shell.arrangement()->scrollBy(240.0, 0.0);
    CHECK(!shell.document()->undoText().contains("Marker"));
    REQUIRE(shell.document()->saveAsFolder(scratch / "Song"));
  }
  {
    lina::ui::testing::FakePlayback playback;
    ui::Shell shell{playback, files, "LINA test", QString(), &overviews};
    shell.document()->openFolder(scratch / "Song");
    REQUIRE(shell.document()->project().tracks.size() == 1);
    CHECK(shell.transport()->startMarker() == beat(6));
    CHECK(playback.startMarker == beat(6));
    CHECK(shell.arrangement()->scale().pixelsPerQuarter() ==
          Catch::Approx(24.0 * 1.25));
    CHECK(shell.arrangement()->scale().positionAt(0.0) ==
          model::TickPosition{std::llround(240.0 / (24.0 * 1.25) * quarter)});
  }
  // A project whose document kept the marker and that has no view state.
  {
    lina::ui::testing::FakePlayback playback;
    ui::DocumentController document(playback, files, "LINA test");
    REQUIRE(document.perform(
        "marker", model::SetProjectProperty{model::StartMarkerValue{beat(3)}}));
    REQUIRE(document.saveAsFolder(scratch / "Old"));
  }
  std::filesystem::remove(scratch / "Old" / "view.lina");
  {
    lina::ui::testing::FakePlayback playback;
    ui::Shell shell{playback, files, "LINA test", QString(), &overviews};
    shell.document()->openFolder(scratch / "Old");
    CHECK(shell.transport()->startMarker() == beat(3));
    // A new project starts at the start.
    shell.document()->requestNew();
    CHECK(shell.transport()->startMarker() == model::TickPosition{0});
  }
}

TEST_CASE("the arrow keys move the slot selection in the session",
          "[ui][review][keys]") {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  lina::ui::testing::FakeOverviews overviews;
  ui::Shell shell{playback, files, "LINA test", QString(), &overviews};
  shell.run("track.addMidi");
  shell.run("track.addMidi");
  shell.session()->addScene();
  shell.session()->addScene();
  shell.session()->setViewport({600.0, 300.0});
  shell.workspace()->setFocusedPane(ui::Workspace::Pane::Session);
  const auto slot = [&shell](int track, int scene) {
    return shell.document()
        ->project()
        .tracks.at(static_cast<std::size_t>(track))
        .slots.at(static_cast<std::size_t>(scene))
        .id;
  };
  // With nothing selected, the first slot is.
  shell.session()->clearSelection();
  CHECK(shell.commands()->isEnabled("edit.moveLater"));
  CHECK(shell.commands()->name("edit.moveLater") == "Select Slot to the Right");
  shell.run("edit.moveLater");
  CHECK(shell.session()->selection() == std::vector{slot(0, 0)});
  shell.run("edit.moveLater");
  CHECK(shell.session()->selection() == std::vector{slot(1, 0)});
  shell.run("edit.moveLater");
  CHECK(shell.session()->selection() == std::vector{slot(1, 0)});
  shell.run("notes.down");
  CHECK(shell.session()->selection() == std::vector{slot(1, 1)});
  shell.run("notes.up");
  shell.run("notes.up");
  CHECK(shell.session()->selection() == std::vector{slot(1, 0)});
  shell.run("edit.moveEarlier");
  CHECK(shell.session()->selection() == std::vector{slot(0, 0)});
  // A selected scene starts from its first slot.
  shell.session()->selectScene(shell.document()->project().scenes.at(1).id);
  shell.run("edit.moveLater");
  CHECK(shell.session()->selection() == std::vector{slot(0, 1)});
  // In the arrangement the keys keep their names.
  shell.workspace()->setFocusedPane(ui::Workspace::Pane::Arrangement);
  CHECK(shell.commands()->name("edit.moveLater") == "Move Later");
  CHECK(shell.commands()->name("notes.up") == "Transpose Up");
}

TEST_CASE("a rubber band selects slots in the session", "[ui][review]") {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  lina::ui::testing::FakeOverviews overviews;
  ui::Shell shell{playback, files, "LINA test", QString(), &overviews};
  for (int index = 0; index < 3; ++index) {
    shell.run("track.addMidi");
    shell.session()->addScene();
  }
  ui::SessionController &session = *shell.session();
  session.setViewport({700.0, 300.0});
  const auto at = [](int track, int scene) {
    return QPointF(112.0 + (track * 112.0) + 56.0,
                   40.0 + (scene * 28.0) + 14.0);
  };
  // From the first slot to the middle one: four slots.
  session.press(at(0, 0), none, 1);
  session.move(at(1, 1), none);
  REQUIRE(session.rubberBand().has_value());
  CHECK(session.selectedCount() == 4);
  session.release(at(1, 1), none);
  CHECK(!session.rubberBand().has_value());
  CHECK(session.selectedCount() == 4);
  // With Shift, more are added; Escape gives back what was selected.
  session.press(at(2, 2), Qt::ShiftModifier, 1);
  session.move(at(2, 1), Qt::ShiftModifier);
  CHECK(session.selectedCount() == 6);
  session.cancelDrag();
  CHECK(session.selectedCount() == 4);
  // A band never goes to the arrangement.
  session.press(at(2, 2), none, 1);
  session.move(at(0, 2), none);
  session.dragToArrangement(
      std::pair{shell.document()->project().tracks.front().id, beat(0)});
  CHECK(session.selectedCount() == 3);
  session.release(at(0, 2), none);
  CHECK(shell.document()->project().tracks.front().arrangement.empty());
}

TEST_CASE("places that take a dragged clip are marked, and those that do not "
          "are refused",
          "[ui][review][view]") {
  lina::ui::testing::enterHeadless("review-drop-hints");
  const lina::ui::testing::GuiApplication app;
  const lina::ui::testing::DeferredDeletes deferred;
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  lina::ui::testing::FakeOverviews overviews;
  ui::Shell shell{playback, files, "LINA test", QString(), &overviews};
  QQuickWindow window;
  window.resize(800, 600);
  auto grid = std::make_unique<ui::SessionGridView>(window.contentItem());
  ui::SessionGridView *session = grid.release();
  auto timeline = std::make_unique<ui::ArrangementView>(window.contentItem());
  ui::ArrangementView *arrangement = timeline.release();
  session->setSize({800, 300});
  arrangement->setPosition({0, 300});
  arrangement->setSize({800, 300});
  session->setShell(&shell);
  arrangement->setShell(&shell);
  window.show();
  REQUIRE(QTest::qWaitForWindowExposed(&window));
  shell.run("track.addMidi");
  shell.run("track.addAudio");
  shell.session()->addScene();
  auto &document = *shell.document();
  const auto &tracks = document.project().tracks;
  const model::AddClip inSlot{
      .container = tracks.at(0).slots.front().id,
      .clip = model::testing::makeMidiClip({}, beats(4)),
  };
  REQUIRE(document.perform("slot", inSlot));
  const model::AddClip inArrangement{
      .container = tracks.at(0).id,
      .clip = model::testing::makeMidiClip({}, beats(4)),
  };
  REQUIRE(document.perform("clip", inArrangement));
  window.grabWindow();
  const auto overlay = arrangement->overlayMesh().quadCount();

  // From the session: the MIDI track takes it, the audio track refuses it.
  ui::SessionController &grid0 = *shell.session();
  grid0.press({112.0 + 56.0, 40.0 + 14.0}, none, 1);
  CHECK(!grid0.arrangementHint().has_value());
  grid0.dragToArrangement(std::pair{tracks.at(1).id, beat(0)});
  REQUIRE(grid0.arrangementHint().has_value());
  CHECK(!grid0.arrangementHint()
             .value_or(ui::SessionController::ArrangementHint{.track = {},
                                                              .accepted = true})
             .accepted);
  window.grabWindow();
  // A frame and a cross.
  CHECK(arrangement->overlayMesh().quadCount() == overlay + 4 + 2);
  grid0.dragToArrangement(std::pair{tracks.at(0).id, beat(4)});
  CHECK(grid0.arrangementHint()
            .value_or(ui::SessionController::ArrangementHint{})
            .accepted);
  window.grabWindow();
  CHECK(arrangement->overlayMesh().quadCount() == overlay + 4);
  // Over the audio column of the grid: refused there.
  grid0.dragToArrangement(std::nullopt);
  grid0.move({112.0 + 112.0 + 56.0, 40.0 + 14.0}, none);
  CHECK(grid0.refusedTarget() == std::pair{1, 0});
  window.grabWindow();
  const auto refusedQuads = session->overlayMesh().quadCount();
  grid0.move({112.0 + 56.0, 40.0 + 14.0}, none);
  CHECK(!grid0.refusedTarget().has_value());
  window.grabWindow();
  CHECK(session->overlayMesh().quadCount() < refusedQuads);
  grid0.cancelDrag();
  CHECK(!grid0.refusedTarget().has_value());

  // From the arrangement: the audio track's slot refuses it.
  ui::ArrangementController &lanes = *shell.arrangement();
  lanes.press({2 * beatPx, 10.0}, none, 1);
  CHECK(!lanes.sessionHint().has_value());
  lanes.dragToSession(tracks.at(1).slots.front().id);
  REQUIRE(lanes.sessionHint().has_value());
  CHECK(!lanes.sessionHint()
             .value_or(ui::ArrangementController::SessionHint{.slot = {},
                                                              .accepted = true})
             .accepted);
  window.grabWindow();
  const auto refusedSlot = session->overlayMesh().quadCount();
  CHECK(refusedSlot >= 4 + 2);
  lanes.dragToSession(tracks.at(0).slots.front().id);
  CHECK(lanes.sessionHint()
            .value_or(ui::ArrangementController::SessionHint{})
            .accepted);
  // The frame alone.
  window.grabWindow();
  CHECK(session->overlayMesh().quadCount() == refusedSlot - 2);
  lanes.cancelDrag();
  CHECK(!lanes.sessionHint().has_value());
}

TEST_CASE("an audio clip that does not loop is trimmed no further than its "
          "region",
          "[ui][review]") {
  Rig rig;
  const model::TrackId audio = addTrack(rig.document, model::TrackKind::Audio);
  REQUIRE(rig.document.perform(
      "media", model::AddMedia{model::testing::makeMedia("media/a.wav")}));
  // The region is 96000 frames, four beats by its warp map; the clip shows
  // three of them.
  model::Clip clip = model::testing::makeAudioClip(
      rig.document.project().media.front().id, beat(0), beats(3));
  REQUIRE(rig.document.perform(
      "audio", model::AddClip{.container = audio, .clip = clip}));
  const auto row = rig.arrangement.trackHeight() + 10.0;
  rig.arrangement.press({(3 * beatPx) - 2, row}, none, 1);
  rig.arrangement.move({(8 * beatPx) - 2, row}, none);
  rig.arrangement.release({(8 * beatPx) - 2, row}, none);
  CHECK(rig.beatsOf(audio) == Pairs{{0, 4}});
  // Looping, it repeats its loop as far as it is drawn.
  const model::ClipId id =
      model::findTrack(rig.document.project(), audio)->arrangement.front().id;
  REQUIRE(rig.document.perform(
      "loop", model::SetClipProperty{
                  .clip = id,
                  .property = model::LoopValue{
                      {.enabled = true, .start = {}, .length = beats(4)}}}));
  rig.arrangement.press({(4 * beatPx) - 2, row}, none, 1);
  rig.arrangement.move({(8 * beatPx) - 2, row}, none);
  rig.arrangement.release({(8 * beatPx) - 2, row}, none);
  CHECK(rig.beatsOf(audio) == Pairs{{0, 8}});
  // At its own speed the region's length in beats follows the tempo.
  CHECK(ui::contentTicksAt(
            std::get<model::AudioContent>(clip.content), 48'000,
            model::Tempo::fromHundredths(6'000).value_or(model::Tempo{}),
            48'000.0) == Catch::Approx(2.0 * quarter));
}
