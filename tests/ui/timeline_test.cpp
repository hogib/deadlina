// SPDX-License-Identifier: GPL-3.0-or-later
//
// The plain parts of the heavy views: time on an axis of pixels, the grid
// and snapping, meshes, waveforms, and the rules edits compose out of
// commands (clips that cover clips, notes that cover notes).
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lina/model/command.hpp"
#include "lina/model/document.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/mesh.hpp"
#include "lina/ui/placement.hpp"
#include "lina/ui/testing/fake_overviews.hpp"
#include "lina/ui/testing/fake_playback.hpp"
#include "lina/ui/timeline.hpp"
#include "lina/ui/units.hpp"
#include "lina/ui/waveform.hpp"
#include "support/builders.hpp"

#include <QSGGeometryNode>
#include <QSignalSpy>

#include <algorithm>
#include <variant>

namespace model = lina::model;
namespace ui = lina::ui;
using Catch::Approx;
using model::testing::beat;
using model::testing::beats;

namespace {

constexpr std::int64_t quarter = model::ticksPerQuarter;

model::TimeSignature signature(int numerator, int denominator) {
  return model::TimeSignature::make(numerator, denominator)
      .value_or(model::TimeSignature{});
}

/// Applies commands in one step; they must succeed.
model::ChangeSet apply(model::Document &document,
                       const std::vector<model::Command> &commands) {
  auto const changes = document.perform("test", commands);
  REQUIRE(changes.has_value());
  return changes.value_or(model::ChangeSet{});
}

template <model::ObjectKind Kind>
model::Id<Kind> added(model::Document &document,
                      const model::Command &command) {
  const auto id = apply(document, {command}).firstAdded<Kind>();
  REQUIRE(id.has_value());
  return id.value_or(model::Id<Kind>{});
}

/// Arrangement clips of a track as (start, end) in beats, with the content
/// start in beats.
struct Span {
  std::int64_t start;
  std::int64_t end;
  std::int64_t content;
  friend bool operator==(const Span &, const Span &) = default;
};

std::vector<Span> spans(const model::Project &project, model::TrackId track) {
  std::vector<Span> result;
  for (const model::Clip &clip :
       model::findTrack(project, track)->arrangement) {
    result.push_back({
        .start = clip.extent.position.ticks / quarter,
        .end = clip.end().ticks / quarter,
        .content = clip.extent.contentStart.ticks / quarter,
    });
  }
  return result;
}

const model::Clip &clipAt(const model::Project &project, model::ClipId id) {
  const model::Clip *clip = model::findClip(project, id).clip;
  REQUIRE(clip != nullptr);
  return *clip;
}

} // namespace

TEST_CASE("a time scale maps ticks to pixels and zooms around a point",
          "[ui][timeline]") {
  ui::TimeScale scale(24.0, 0.0);
  CHECK(scale.pixelsPerQuarter() == Approx(24.0));
  CHECK(scale.x(beat(4)) == Approx(96.0));
  CHECK(scale.width(beats(2)) == Approx(48.0));
  CHECK(scale.positionAt(48.0) == beat(2));
  CHECK(scale.positionAt(-30.0) == model::TickPosition{0});

  // The tick under the anchor stays put.
  const double under = scale.ticksAt(200.0);
  scale.zoom(2.0, 200.0);
  CHECK(scale.pixelsPerQuarter() == Approx(48.0));
  CHECK(scale.ticksAt(200.0) == Approx(under));
  // Zooming around the left edge keeps the left edge.
  const double left = scale.left();
  scale.zoom(0.25, 0.0);
  CHECK(scale.left() == Approx(left));
  // Zooming out far around a point stops at position zero.
  scale.zoom(0.01, 300.0);
  CHECK(scale.left() == 0.0);
  scale.zoom(100.0, 0.0);
  scale.scroll(120.0);
  CHECK(scale.x(model::TickPosition{0}) == Approx(-120.0));
  scale.scroll(-1'000.0);
  CHECK(scale.left() == 0.0);

  // The range holds.
  scale.zoom(1e9, 0.0);
  CHECK(scale.pixelsPerQuarter() == Approx(ui::TimeScale::maxPixelsPerQuarter));
  scale.zoom(1e-12, 0.0);
  CHECK(scale.pixelsPerQuarter() == Approx(ui::TimeScale::minPixelsPerQuarter));
  CHECK(ui::TimeScale(-5.0, -3.0) ==
        ui::TimeScale(ui::TimeScale::minPixelsPerQuarter, 0.0));
}

TEST_CASE("grid steps run from 1/64 notes to many bars", "[ui][timeline]") {
  const auto fourFour = ui::gridSteps(signature(4, 4));
  REQUIRE(fourFour.size() == 4 + 1 + 11);
  CHECK(fourFour.front() == model::TickDuration{quarter / 16});
  CHECK(fourFour.at(4) == model::TickDuration{quarter});
  CHECK(fourFour.at(5) == model::TickDuration{quarter * 4});
  CHECK(fourFour.back() == model::TickDuration{quarter * 4 * 1'024});
  CHECK(std::ranges::is_sorted(fourFour));

  // In 6/8 the beat is an eighth note: nothing shorter than it but 1/16 and
  // finer.
  const auto sixEight = ui::gridSteps(signature(6, 8));
  CHECK(sixEight.at(3) == model::TickDuration{quarter / 2});
  CHECK(sixEight.at(4) == model::TickDuration{quarter * 3});
  // In 1/4 a bar is a beat, and appears once.
  const auto oneFour = ui::gridSteps(signature(1, 4));
  CHECK(oneFour.at(4) == model::TickDuration{quarter});
  CHECK(oneFour.at(5) == model::TickDuration{quarter * 2});

  const ui::TimeScale scale(24.0, 0.0);
  CHECK(ui::gridStepFor(scale, signature(4, 4), 12.0) ==
        model::TickDuration{quarter / 2});
  CHECK(ui::gridStepFor(scale, signature(4, 4), 1e9) == fourFour.back());
}

TEST_CASE("grid lines and bar numbers cover the visible width",
          "[ui][timeline]") {
  // A bar is 96 pixels; the view starts half a bar in.
  ui::TimeScale scale(24.0, 0.0);
  scale.scroll(48.0);
  const auto lines = ui::gridLines(scale, signature(4, 4), {quarter}, 200.0);
  REQUIRE(lines.size() == 9);
  CHECK(lines.front() == ui::GridLine{.x = 0.0, .bar = false});
  CHECK(lines.at(2) == ui::GridLine{.x = 48.0, .bar = true});
  CHECK(lines.back().x == Approx(192.0));

  const auto labels = ui::barLabels(scale, signature(4, 4), 400.0, 48.0);
  REQUIRE(labels.size() == 4);
  CHECK(labels.front() == ui::BarLabel{.x = 48.0, .bar = 2});
  // Close together, every other bar is numbered.
  const auto sparse = ui::barLabels(scale, signature(4, 4), 400.0, 150.0);
  REQUIRE(sparse.size() == 2);
  CHECK(sparse.front().bar == 3);
  CHECK(sparse.back().bar == 5);
}

TEST_CASE("snapping follows the zoom, is fixed or is off", "[ui][timeline]") {
  const ui::TimeScale scale(24.0, 0.0);
  const auto fourFour = signature(4, 4);
  ui::Snap snap;
  CHECK(snap.grid(scale, fourFour) == model::TickDuration{quarter / 2});
  snap.finer(scale, fourFour);
  CHECK(snap.mode == ui::Snap::Mode::Fixed);
  CHECK(snap.grid(scale, fourFour) == model::TickDuration{quarter / 4});
  snap.coarser(scale, fourFour);
  snap.coarser(scale, fourFour);
  CHECK(snap.grid(scale, fourFour) == model::TickDuration{quarter});
  snap.mode = ui::Snap::Mode::Off;
  CHECK(!snap.grid(scale, fourFour).has_value());
  // From off, finer and coarser start at what following the zoom gives.
  snap.finer(scale, fourFour);
  CHECK(snap.grid(scale, fourFour) == model::TickDuration{quarter / 4});
  // At the ends of the list they stay there.
  for (int step = 0; step < 30; ++step) {
    snap.finer(scale, fourFour);
  }
  CHECK(snap.fixed == model::TickDuration{quarter / 16});
  for (int step = 0; step < 30; ++step) {
    snap.coarser(scale, fourFour);
  }
  CHECK(snap.fixed == ui::gridSteps(fourFour).back());

  CHECK(ui::snapped({quarter + 10}, model::TickDuration{quarter}) == beat(1));
  CHECK(ui::snapped({(quarter * 3) / 2}, model::TickDuration{quarter}) ==
        beat(2));
  CHECK(ui::snapped({1234}, std::nullopt) == model::TickPosition{1234});
  CHECK(ui::snapped({-50}, std::nullopt) == model::TickPosition{0});
  CHECK(ui::snapped({-50}, model::TickDuration{quarter}) ==
        model::TickPosition{0});
}

TEST_CASE("grid lengths read as musicians name them", "[ui][timeline]") {
  const auto fourFour = signature(4, 4);
  CHECK(ui::formatGridLength({quarter / 4}, fourFour) == "1/16");
  CHECK(ui::formatGridLength({quarter}, fourFour) == "1/4");
  CHECK(ui::formatGridLength({quarter * 4}, fourFour) == "1 bar");
  CHECK(ui::formatGridLength({quarter * 16}, fourFour) == "4 bars");
  CHECK(ui::formatGridLength({quarter * 3}, fourFour) == "45360 ticks");
  CHECK(ui::formatGridLength({quarter * 3}, signature(3, 4)) == "1 bar");
  CHECK(ui::formatGridLength({11}, fourFour) == "11 ticks");
  CHECK(ui::formatGridLength({0}, fourFour) == "0 ticks");
}

TEST_CASE("a mesh holds quads and copies them into a node", "[ui][mesh]") {
  ui::Mesh mesh;
  CHECK(mesh.empty());
  const ui::Rgba red = ui::Rgba::from(QColor(255, 0, 0));
  mesh.rect({10.0, 20.0, 30.0, 40.0}, red);
  mesh.rect({0.0, 0.0, 0.0, 5.0}, red);
  REQUIRE(mesh.quadCount() == 1);
  CHECK(mesh.quad(0) == QRectF(10.0, 20.0, 30.0, 40.0));
  CHECK(mesh.colourOf(0) == ui::Rgba{.r = 255, .g = 0, .b = 0, .a = 255});
  CHECK(mesh.indices().size() == 6);

  // Colours are premultiplied.
  const ui::Rgba half = ui::Rgba::from(QColor(255, 255, 255, 128));
  CHECK(half.r == 128);
  CHECK(half.a == 128);
  CHECK(red.faded(0.5) == ui::Rgba{.r = 128, .g = 0, .b = 0, .a = 128});

  mesh.clear();
  mesh.frame({0.0, 0.0, 10.0, 10.0}, 2.0, red);
  REQUIRE(mesh.quadCount() == 4);
  CHECK(mesh.quad(0) == QRectF(0.0, 0.0, 10.0, 2.0));
  CHECK(mesh.quad(3) == QRectF(8.0, 2.0, 2.0, 6.0));
  mesh.triangle({0.0, 0.0, 10.0, 10.0}, red);
  mesh.triangle({0.0, 0.0, 10.0, 0.0}, red);
  REQUIRE(mesh.quadCount() == 5);
  CHECK(mesh.vertices().at(17).x == Approx(10.0F));
  CHECK(mesh.vertices().at(17).y == Approx(5.0F));

  const auto node = ui::makeMeshNode();
  mesh.commit(*node);
  CHECK(node->geometry()->vertexCount() == 20);
  CHECK(node->geometry()->indexCount() == 30);
  ui::Mesh{}.commit(*node);
  CHECK(node->geometry()->vertexCount() == 0);

  // A node taken out of its parent is freed with it.
  QSGNode parent;
  auto child = ui::makeMeshNode();
  QSGNode *raw = child.get();
  parent.appendChildNode(child.release());
  REQUIRE(parent.childCount() == 1);
  ui::destroyChild(parent, raw);
  CHECK(parent.childCount() == 0);
}

TEST_CASE("a waveform reads the peaks of any stretch at any zoom",
          "[ui][waveform]") {
  lina::media::Overview overview;
  overview.framesPerPeak = 4;
  overview.frames = 30;
  // Two channels: the overall peak is taken over both.
  overview.channels = {
      {
          {.low = -0.1F, .high = 0.1F},
          {.low = -0.5F, .high = 0.2F},
          {.low = 0.0F, .high = 0.0F},
          {.low = -0.2F, .high = 0.9F},
          {.low = -0.3F, .high = 0.3F},
          {.low = -0.1F, .high = 0.1F},
          {.low = -0.7F, .high = 0.1F},
          {.low = -0.4F, .high = 0.4F},
      },
      {{.low = -0.2F, .high = 0.3F}},
  };
  const ui::Waveform waveform(overview);
  CHECK(waveform.frames() == 30);
  CHECK(waveform.levels() == 4);
  const auto first = waveform.range(0.0, 4.0);
  CHECK(first.low == Approx(-0.2F));
  CHECK(first.high == Approx(0.3F));
  // Long stretches read the coarser levels.
  const auto all = waveform.range(0.0, 30.0);
  CHECK(all.low == Approx(-0.7F));
  CHECK(all.high == Approx(0.9F));
  const auto middle = waveform.range(9.0, 14.0);
  CHECK(middle.low == Approx(-0.2F));
  CHECK(middle.high == Approx(0.9F));
  // Outside the file, and empty stretches, are silent.
  CHECK(waveform.range(40.0, 50.0) == lina::media::Peak{});
  CHECK(waveform.range(5.0, 5.0) == lina::media::Peak{});
  CHECK(waveform.range(-10.0, 1.0).high == Approx(0.3F));

  // An overview with no channels has nothing to show.
  lina::media::Overview silent;
  silent.frames = 100;
  CHECK(ui::Waveform(silent).range(0.0, 100.0) == lina::media::Peak{});
}

TEST_CASE("an audio clip's frames follow its warp map or the tempo",
          "[ui][waveform]") {
  model::AudioContent audio;
  audio.region = {.start = 0, .end = 96'000};
  audio.warp.markers = {
      {.sample = 1'000, .tick = {}},
      {.sample = 97'000, .tick = beat(4)},
  };
  const model::Tempo tempo =
      model::Tempo::fromHundredths(6'000).value_or(model::Tempo{});
  CHECK(ui::frameAt(audio, 48'000, tempo, 0.0) == Approx(1'000.0));
  CHECK(ui::frameAt(audio, 48'000, tempo, static_cast<double>(quarter * 2)) ==
        Approx(49'000.0));
  // Past the last marker the last segment goes on.
  CHECK(ui::frameAt(audio, 48'000, tempo, static_cast<double>(quarter * 8)) ==
        Approx(193'000.0));
  // At its own speed a quarter note at 60 beats per minute is a second.
  audio.followTempo = false;
  CHECK(ui::frameAt(audio, 48'000, tempo, static_cast<double>(quarter)) ==
        Approx(49'000.0));
  audio.warp.markers.clear();
  CHECK(ui::frameAt(audio, 48'000, tempo, 500.0) == Approx(0.0));
}

TEST_CASE("the waveform store asks once per file and forgets on a new project",
          "[ui][waveform]") {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  ui::DocumentController document(playback, files, "LINA test");
  lina::ui::testing::FakeOverviews overviews;
  ui::WaveformStore store(document, overviews);
  const QSignalSpy arrived(&store, &ui::WaveformStore::arrived);
  REQUIRE(document.perform(
      "media", model::AddMedia{model::testing::makeMedia("media/a.wav")}));
  REQUIRE(document.perform(
      "media", model::AddMedia{model::testing::makeMedia("/abs/b.wav")}));
  const model::MediaId a = document.project().media.at(0).id;
  const model::MediaId b = document.project().media.at(1).id;

  CHECK(store.find(model::MediaId{999}) == nullptr);
  CHECK(store.find(a) == nullptr);
  CHECK(store.find(a) == nullptr);
  CHECK(overviews.requests == 1);
  REQUIRE(overviews.waiting.size() == 1);
  CHECK(overviews.waiting.front().file ==
        document.mediaFolder() / "media/a.wav");
  CHECK(overviews.waiting.front().cacheRoot.empty());
  overviews.deliver(lina::ui::testing::FakeOverviews::square(1'000, 0.5F));
  REQUIRE(arrived.count() == 1);
  REQUIRE(store.find(a) != nullptr);
  CHECK(store.find(a)->frames() == 1'000);

  // A file that cannot be read stays without a waveform and is not asked
  // for again.
  CHECK(store.find(b) == nullptr);
  CHECK(overviews.waiting.front().file == "/abs/b.wav");
  overviews.deliver(std::nullopt);
  CHECK(store.find(b) == nullptr);
  CHECK(overviews.requests == 2);
  CHECK(arrived.count() == 1);

  // An answer for a project that has gone is dropped.
  CHECK(store.find(model::MediaId{}) == nullptr);
  REQUIRE(document.perform(
      "media", model::AddMedia{model::testing::makeMedia("media/c.wav")}));
  const model::MediaId c = document.project().media.at(2).id;
  CHECK(store.find(c) == nullptr);
  Q_EMIT document.projectReset();
  CHECK(store.find(a) == nullptr);
  CHECK(overviews.requests == 4);
  overviews.deliver(lina::ui::testing::FakeOverviews::square(10, 1.0F));
  // The request made after the reset is answered; the one before is not.
  CHECK(arrived.count() == 2);
  CHECK(store.find(a) != nullptr);
  CHECK(store.find(c) == nullptr);
  CHECK(overviews.requests == 5);
}

TEST_CASE("placing a clip removes what it covers of other clips",
          "[ui][placement]") {
  model::testing::Fixture fixture = model::testing::makeFixture();
  model::Document &document = fixture.document;
  const auto add = [&](model::TrackId track, std::int64_t at,
                       std::int64_t length) {
    return added<model::ObjectKind::Clip>(
        document,
        model::AddClip{
            .container = track,
            .clip = model::testing::makeMidiClip(beat(at), beats(length)),
        });
  };
  const model::ClipId a = add(fixture.midi, 0, 4);
  const model::ClipId b = add(fixture.midi, 4, 4);
  const model::ClipId c = add(fixture.midi, 10, 8);
  const auto target = [&](model::ClipId clip, std::int64_t at) {
    ui::ClipTarget result{
        .clip = clip,
        .track = fixture.midi,
        .extent = clipAt(document.project(), clip).extent,
    };
    result.extent.position = beat(at);
    return result;
  };

  SECTION("moving over the start of another trims it") {
    const std::vector targets{target(b, 9)};
    apply(document,
          ui::placeClips(document.project(), targets, ui::Placement::Move));
    CHECK(spans(document.project(), fixture.midi) ==
          std::vector<Span>{{0, 4, 0}, {9, 13, 0}, {13, 18, 3}});
  }
  SECTION("moving into the middle of another splits it") {
    const std::vector targets{target(a, 12)};
    apply(document,
          ui::placeClips(document.project(), targets, ui::Placement::Move));
    CHECK(spans(document.project(), fixture.midi) ==
          std::vector<Span>{{4, 8, 0}, {10, 12, 0}, {12, 16, 0}, {16, 18, 6}});
  }
  SECTION("clips moving together go in the order that keeps them apart") {
    const std::vector right{target(a, 2), target(b, 6)};
    apply(document,
          ui::placeClips(document.project(), right, ui::Placement::Move));
    CHECK(spans(document.project(), fixture.midi) ==
          std::vector<Span>{{2, 6, 0}, {6, 10, 0}, {10, 18, 0}});
    const std::vector back{target(a, 0), target(b, 4)};
    apply(document,
          ui::placeClips(document.project(), back, ui::Placement::Move));
    CHECK(spans(document.project(), fixture.midi) ==
          std::vector<Span>{{0, 4, 0}, {4, 8, 0}, {10, 18, 0}});
  }
  SECTION("copying leaves the original, trimmed by its copy") {
    const std::vector targets{target(a, 2)};
    apply(document,
          ui::placeClips(document.project(), targets, ui::Placement::Copy));
    CHECK(spans(document.project(), fixture.midi) ==
          std::vector<Span>{{0, 2, 0}, {2, 6, 0}, {6, 8, 2}, {10, 18, 0}});
  }
  SECTION("a clip covered whole is removed") {
    const std::vector targets{target(c, 0)};
    // Covers a and b both: moving c from beat 10 to beat 0.
    apply(document,
          ui::placeClips(document.project(), targets, ui::Placement::Move));
    CHECK(spans(document.project(), fixture.midi) ==
          std::vector<Span>{{0, 8, 0}});
    CHECK(model::findClip(document.project(), a).clip == nullptr);
  }
  SECTION("moving to another track of the same kind, and trimming") {
    const model::TrackId other = added<model::ObjectKind::Track>(
        document, model::AddTrack{
                      .kind = model::TrackKind::Midi,
                      .name = "2",
                      .index = 2,
                  });
    ui::ClipTarget moved = target(b, 0);
    moved.track = other;
    moved.extent.length = beats(2);
    const std::vector targets{moved};
    apply(document,
          ui::placeClips(document.project(), targets, ui::Placement::Move));
    CHECK(spans(document.project(), other) == std::vector<Span>{{0, 2, 0}});
    CHECK(spans(document.project(), fixture.midi).size() == 2);
  }
  SECTION("nothing is placed on a track of another kind or for no clip") {
    ui::ClipTarget wrong = target(a, 0);
    wrong.track = fixture.audio;
    const std::vector targets{wrong};
    CHECK(ui::placeClips(document.project(), targets, ui::Placement::Move)
              .empty());
    wrong.track = fixture.returnTrack;
    const std::vector returns{wrong};
    CHECK(ui::placeClips(document.project(), returns, ui::Placement::Move)
              .empty());
    ui::ClipTarget missing = target(a, 0);
    missing.clip = model::ClipId{12'345};
    const std::vector none{missing};
    CHECK(
        ui::placeClips(document.project(), none, ui::Placement::Copy).empty());
    CHECK(ui::placeClips(document.project(), {}, ui::Placement::Move).empty());
  }
  SECTION("a slot clip is copied into the arrangement") {
    const model::SlotId slot = fixture.slot(fixture.midi, fixture.sceneA);
    const model::ClipId inSlot = added<model::ObjectKind::Clip>(
        document,
        model::AddClip{
            .container = slot,
            .clip = model::testing::makeMidiClip(
                {}, beats(2), {model::testing::makeNote(60, {}, beats(1))}),
        });
    ui::ClipTarget copy{
        .clip = inSlot,
        .track = fixture.midi,
        .extent = clipAt(document.project(), inSlot).extent,
    };
    copy.extent.position = beat(8);
    const std::vector targets{copy};
    apply(document,
          ui::placeClips(document.project(), targets, ui::Placement::Copy));
    CHECK(spans(document.project(), fixture.midi).at(2) == Span{8, 10, 0});
    // Moving it there instead takes it out of its slot.
    copy.extent.position = beat(18);
    const std::vector moves{copy};
    apply(document,
          ui::placeClips(document.project(), moves, ui::Placement::Move));
    CHECK(model::findClip(document.project(), inSlot).slot == nullptr);
  }
}

TEST_CASE("trimming a clip's start keeps what plays where it played",
          "[ui][placement]") {
  model::Clip clip = model::testing::makeMidiClip(beat(4), beats(8));
  clip.extent.contentStart = beat(1);
  clip.loop = {.enabled = true, .start = beat(1), .length = beats(2)};
  // Three beats in, the loop has wrapped: content 1 + 3 = 4 is loop start
  // plus one.
  const model::ClipExtent trimmed = ui::trimStart(clip, beats(3));
  CHECK(trimmed.position == beat(7));
  CHECK(trimmed.length == beats(5));
  CHECK(trimmed.contentStart == beat(2));

  // A copy has no identities, also none in its notes.
  clip.id = model::ClipId{5};
  clip.content = model::MidiContent{
      .notes =
          {
              {
                  .id = model::NoteId{9},
                  .pitch = 60,
                  .start = {},
                  .length = beats(1),
                  .velocity = 100,
              },
          },
      .controllers = {},
  };
  const model::Clip copy = ui::copyOf(clip);
  CHECK(!copy.id.assigned());
  CHECK(
      !std::get<model::MidiContent>(copy.content).notes.front().id.assigned());
  model::Clip audio =
      model::testing::makeAudioClip(model::MediaId{3}, {}, beats(4));
  audio.id = model::ClipId{6};
  CHECK(ui::copyOf(audio).content == audio.content);
}

TEST_CASE("a new clip removes what it covers", "[ui][placement]") {
  model::testing::Fixture fixture = model::testing::makeFixture();
  model::Document &document = fixture.document;
  apply(document,
        {
            model::AddClip{
                .container = fixture.midi,
                .clip = model::testing::makeMidiClip(beat(0), beats(8)),
            },
        });
  apply(document,
        ui::placeNewClip(document.project(), fixture.midi,
                         model::testing::makeMidiClip(beat(2), beats(2))));
  CHECK(spans(document.project(), fixture.midi) ==
        std::vector<Span>{{0, 2, 0}, {2, 4, 0}, {4, 8, 4}});
  // On a track that does not exist, only the add is there, and it fails.
  const auto lone =
      ui::placeNewClip(document.project(), model::TrackId{999},
                       model::testing::makeMidiClip({}, beats(1)));
  CHECK(lone.size() == 1);
}

TEST_CASE("notes of one pitch never overlap after an edit", "[ui][placement]") {
  model::testing::Fixture fixture = model::testing::makeFixture();
  model::Document &document = fixture.document;
  const model::ClipId clip = added<model::ObjectKind::Clip>(
      document, model::AddClip{
                    .container = fixture.midi,
                    .clip = model::testing::makeMidiClip(
                        {}, beats(16),
                        {
                            model::testing::makeNote(60, beat(0), beats(4)),
                            model::testing::makeNote(60, beat(6), beats(2)),
                            model::testing::makeNote(62, beat(1), beats(1)),
                        }),
                });
  const auto notes = [&] {
    return std::get<model::MidiContent>(
               clipAt(document.project(), clip).content)
        .notes;
  };
  // In the clip's order: by start, then pitch.
  const auto ids = notes();
  const model::Note &a = ids.at(0);
  const model::Note &c = ids.at(1);
  const model::Note &b = ids.at(2);
  REQUIRE(c.pitch == 62);

  SECTION("a note moved into a longer one shortens the longer one") {
    model::Note moved = c;
    moved.pitch = 60;
    moved.start = beat(2);
    const std::vector edited{moved};
    apply(document,
          ui::placeNotes(clipAt(document.project(), clip), edited, {}));
    const auto now = notes();
    CHECK(now.at(0).length == beats(2));
    CHECK(now.at(1).start == beat(2));
  }
  SECTION("a note lengthened over the next one is cut at its start") {
    model::Note longer = a;
    longer.length = beats(10);
    const std::vector edited{longer};
    apply(document,
          ui::placeNotes(clipAt(document.project(), clip), edited, {}));
    CHECK(notes().at(0).length == beats(6));
  }
  SECTION("a note moved onto another's start replaces it") {
    model::Note moved = b;
    moved.start = beat(0);
    const std::vector edited{moved};
    apply(document,
          ui::placeNotes(clipAt(document.project(), clip), edited, {}));
    const auto now = notes();
    REQUIRE(now.size() == 2);
    CHECK(now.at(0).id == b.id);
  }
  SECTION("of two edited notes landing together, the later edit stays") {
    model::Note second = b;
    second.start = beat(0);
    const std::vector edited{a, second};
    apply(document,
          ui::placeNotes(clipAt(document.project(), clip), edited, {}));
    const auto now = notes();
    REQUIRE(now.size() == 2);
    CHECK(now.at(0).id == b.id);
  }
  SECTION("added notes are cut and cut others") {
    const std::vector adds{
        model::testing::makeNote(60, beat(3), beats(5)),
        model::testing::makeNote(60, beat(6), beats(1)),
        model::testing::makeNote(64, beat(0), beats(1)),
    };
    apply(document, ui::placeNotes(clipAt(document.project(), clip), {}, adds));
    std::vector<std::pair<std::int64_t, std::int64_t>> sixty;
    for (const model::Note &note : notes()) {
      if (note.pitch == 60) {
        sixty.emplace_back(note.start.ticks / quarter,
                           note.length.ticks / quarter);
      }
    }
    CHECK(sixty == std::vector<std::pair<std::int64_t, std::int64_t>>{
                       {0, 3}, {3, 3}, {6, 1}});
    CHECK(notes().size() == 5);
  }
  SECTION("an audio clip has no notes to place") {
    const model::Clip audio =
        model::testing::makeAudioClip(fixture.media, {}, beats(4));
    CHECK(ui::placeNotes(audio, {}, {}).empty());
    CHECK(ui::placeNotes(clipAt(document.project(), clip), {}, {}).empty());
  }
}

TEST_CASE("a gesture is worked out afresh from where it began",
          "[ui][gesture]") {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  ui::DocumentController document(playback, files, "LINA test");
  const QSignalSpy changed(&document, &ui::DocumentController::projectChanged);
  REQUIRE(document.perform(
      "track", model::AddTrack{
                   .kind = model::TrackKind::Midi, .name = "m", .index = 0}));
  const model::TrackId track = document.project().tracks.front().id;
  REQUIRE(document.perform(
      "clip",
      model::AddClip{.container = track,
                     .clip = model::testing::makeMidiClip({}, beats(4))}));
  const model::ClipId clip =
      document.project().tracks.front().arrangement.front().id;
  const auto moveTo = [clip, track](std::int64_t at) {
    return [clip, track, at](const model::Project &) {
      return std::vector<model::Command>{
          model::MoveClip{
              .clip = clip,
              .container = track,
              .position = beat(at),
          },
      };
    };
  };
  const auto position = [&] {
    return document.project()
        .tracks.front()
        .arrangement.front()
        .extent.position;
  };

  CHECK(!document.replaceGesture(moveTo(1)));
  REQUIRE(document.beginGesture("Move Clip"));
  const auto before = changed.count();
  CHECK(document.replaceGesture(moveTo(2)));
  CHECK(position() == beat(2));
  CHECK(document.modified());
  CHECK(document.replaceGesture(moveTo(5)));
  CHECK(position() == beat(5));
  // One change set per call reaches the models.
  CHECK(changed.count() == before + 2);
  CHECK(document.gestureChanges().find(clip) != nullptr);
  // A refused step keeps the last that worked.
  CHECK(!document.replaceGesture([](const model::Project &) {
    return std::vector<model::Command>{model::RemoveClip{model::ClipId{777}}};
  }));
  CHECK(position() == beat(5));
  // The composer sees the document as the gesture found it.
  CHECK(document.replaceGesture([&](const model::Project &found) {
    CHECK(found.tracks.front().arrangement.front().extent.position ==
          model::TickPosition{0});
    return std::vector<model::Command>{};
  }));
  CHECK(position() == model::TickPosition{0});
  CHECK(document.replaceGesture(moveTo(3)));
  document.endGesture();
  CHECK(document.undoText() == "Undo Move Clip");
  document.undo();
  CHECK(position() == model::TickPosition{0});

  // Nothing applied and nothing taken back: no change set.
  REQUIRE(document.beginGesture("Nothing"));
  const auto quiet = changed.count();
  CHECK(document.replaceGesture(
      [](const model::Project &) { return std::vector<model::Command>{}; }));
  CHECK(changed.count() == quiet);
  document.cancelGesture();
}
