// SPDX-License-Identifier: GPL-3.0-or-later
//
// The automation lanes of the arrangement: which are shown and where, the
// gestures on their points, and what is drawn, all by pointer positions in
// the arrangement's lanes and without a window but for the last.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "lina/model/command.hpp"
#include "lina/ui/arrangement_view.hpp"
#include "lina/ui/lane_tiles.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/testing/fake_overviews.hpp"
#include "lina/ui/testing/fake_playback.hpp"
#include "lina/ui/testing/headless.hpp"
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
using Points = std::vector<model::AutomationPoint>;

namespace {

constexpr auto none = Qt::NoModifier;
constexpr auto ctrl = Qt::ControlModifier;
constexpr auto shift = Qt::ShiftModifier;
constexpr auto alt = Qt::AltModifier;
/// At the start: 24 pixels a beat, tracks and lanes 56 pixels tall.
constexpr double beatPx = 24.0;
constexpr double height = 56.0;

const model::AutomationTarget volume =
    model::MixerTarget{model::MixerParameter::Volume};
const model::AutomationTarget pan =
    model::MixerTarget{model::MixerParameter::Pan};

/// Two MIDI tracks, the first with its pan automated: hard left at beat 0,
/// centre at beat 4, hard right at beat 8. Its lane is shown; the pan's
/// centre is in the middle of the lane, at y 84.
struct Rig {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  lina::ui::testing::FakeOverviews overviews;
  ui::Shell shell{playback, files, "LINA test", {}, &overviews};
  ui::DocumentController &document{*shell.document()};
  ui::ArrangementController &arrangement{*shell.arrangement()};
  ui::AutomationLanes &lanes{*shell.arrangement()->lanes()};
  model::TrackId track{addTrack()};
  model::TrackId other{addTrack()};
  model::EnvelopeId envelope;

  Rig() {
    envelope = automate(track, pan,
                        {
                            {.time = beat(0), .value = -1.0},
                            {.time = beat(4), .value = 0.0},
                            {.time = beat(8), .value = 1.0},
                        });
    arrangement.setViewport({800.0, 400.0});
    lanes.toggle(0);
    // The selection commands act on the pane that has the keys.
    shell.run("view.arrangement");
  }

  [[nodiscard]] const model::Project &project() const {
    return document.project();
  }
  void run(const model::Command &command) {
    REQUIRE(shell.document()->perform("edit", command));
  }
  model::TrackId addTrack() {
    run(model::AddTrack{
        .kind = model::TrackKind::Midi,
        .name = "t",
        .index = project().tracks.size(),
    });
    return project().tracks.back().id;
  }
  model::EnvelopeId automate(model::TrackId on,
                             const model::AutomationTarget &target,
                             Points points) {
    model::Envelope made;
    made.target = target;
    made.points = std::move(points);
    run(model::AddEnvelope{.track = on, .envelope = made});
    return model::findTrack(project(), on)->automation.back().id;
  }
  [[nodiscard]] Points points() const {
    return model::findEnvelope(project(), envelope).envelope->points;
  }
  /// The place of a pan value of the first lane.
  [[nodiscard]] static QPointF at(double beatAt, double value) {
    return {beatAt * beatPx,
            height + (height / 2) - (value * ((height / 2) - 5.0))};
  }
  void click(QPointF point, Qt::KeyboardModifiers modifiers = none) {
    arrangement.press(point, modifiers, 1);
    arrangement.release(point, modifiers);
  }
  void drag(QPointF from, QPointF to, Qt::KeyboardModifiers modifiers = none) {
    arrangement.press(from, modifiers, 1);
    arrangement.move((from + to) / 2, modifiers);
    arrangement.move(to, modifiers);
    arrangement.release(to, modifiers);
  }
  [[nodiscard]] QString undoText() { return shell.document()->undoText(); }
};

} // namespace

TEST_CASE("rows and lanes are found from their heights and back",
          "[ui][automation]") {
  const ui::ArrangementRows rows(50.0, 20.0, {0, 2, 0});
  using Place = ui::ArrangementRows::Place;
  CHECK(rows.count() == 3);
  CHECK(rows.top(1) == 50.0);
  CHECK(rows.laneTop(1, 1) == 120.0);
  CHECK(rows.top(2) == 140.0);
  CHECK(rows.contentHeight() == 190.0);
  CHECK(rows.at(-1.0) == Place{});
  CHECK(rows.at(49.0) == Place{.row = 0});
  CHECK(rows.at(50.0) == Place{.row = 1});
  CHECK(rows.at(100.0) == Place{.row = 1, .lane = 0});
  CHECK(rows.at(139.0) == Place{.row = 1, .lane = 1});
  CHECK(rows.at(140.0) == Place{.row = 2});
  CHECK(rows.at(190.0) == Place{});
  CHECK(rows.at(100.0) != rows.at(139.0));
  CHECK(rows.between(0.0, 50.0) == std::pair{0, 1});
  CHECK(rows.between(130.0, 141.0) == std::pair{1, 3});
  CHECK(rows.between(500.0, 600.0) == std::pair{3, 3});
  const ui::ArrangementRows empty(50.0, 20.0, {});
  CHECK(empty.contentHeight() == 0.0);
  CHECK(empty.at(0.0) == Place{});
  CHECK(empty.between(0.0, 100.0) == std::pair{0, 0});
}

TEST_CASE("showing lanes moves the rows below and changes nothing else",
          "[ui][automation]") {
  Rig rig;
  CHECK(rig.arrangement.contentHeight() == 3 * height);
  CHECK(rig.arrangement.rowTop(1) == 2 * height);
  CHECK(rig.arrangement.rowAt(height + 10.0) == 0);
  CHECK(rig.arrangement.hitAt({10.0, height + 10.0}).lane == 0);
  CHECK(rig.arrangement.hitAt({10.0, (2 * height) + 10.0}).row == 1);
  CHECK(rig.arrangement.hitAt({10.0, (2 * height) + 10.0}).lane == -1);
  CHECK_FALSE(rig.shell.document()->canRedo());
  CHECK(rig.undoText() == "Undo edit");

  // Hidden while scrolled to the end: the scroll is held inside the rows.
  rig.arrangement.setViewport({800.0, 100.0});
  rig.arrangement.scrollBy(0.0, 1'000.0);
  CHECK(rig.arrangement.scrollY() == (3 * height) - 100.0);
  rig.lanes.toggle(0);
  CHECK(rig.arrangement.scrollY() == (2 * height) - 100.0);
  CHECK(rig.arrangement.contentHeight() == 2 * height);
}

TEST_CASE("lanes are shown, added, hidden and given parameters",
          "[ui][automation]") {
  Rig rig;
  CHECK(rig.lanes.laneCount(rig.track) == 1);
  CHECK(rig.lanes.parameterNames(0) == QStringList{"Volume", "Pan"});
  CHECK(rig.lanes.parameterIndex(0, 0) == 1);
  // A track without automation shows its volume, ready for a first point.
  rig.lanes.toggle(1);
  CHECK(rig.lanes.parameterIndex(1, 0) == 0);
  // The next lane is for a parameter not shown yet; there are two in all.
  rig.lanes.addLane(0);
  CHECK(rig.lanes.parameterIndex(0, 1) == 0);
  rig.lanes.addLane(0);
  CHECK(rig.lanes.laneCount(rig.track) == 2);
  rig.lanes.removeLane(0, 0);
  CHECK(rig.lanes.laneCount(rig.track) == 1);
  CHECK(rig.lanes.parameterIndex(0, 0) == 0);
  rig.lanes.chooseParameter(0, 0, 1);
  CHECK(rig.lanes.parameterIndex(0, 0) == 1);
  rig.lanes.showParameter(rig.track, volume);
  rig.lanes.showParameter(rig.track, volume);
  CHECK(rig.lanes.laneCount(rig.track) == 2);
  // Places that do not exist change nothing.
  const QSignalSpy changed(&rig.lanes, &ui::AutomationLanes::lanesChanged);
  rig.lanes.toggle(7);
  rig.lanes.addLane(-1);
  rig.lanes.removeLane(0, 5);
  rig.lanes.chooseParameter(0, 0, 99);
  rig.lanes.chooseParameter(0, 9, 0);
  rig.lanes.reenable(3, 0);
  CHECK(changed.count() == 0);
  CHECK(rig.lanes.parameterIndex(5, 0) == -1);

  CHECK(rig.shell.run("automation.lanes"));
  CHECK_FALSE(rig.lanes.anyShown());
  CHECK(rig.shell.run("automation.lanes"));
  CHECK(rig.lanes.laneCount(rig.track) == 1);
  CHECK(rig.lanes.laneCount(rig.other) == 1);
  rig.lanes.removeLane(1, 0);
  CHECK(rig.arrangement.contentHeight() == 3 * height);
}

TEST_CASE("lanes follow their tracks, devices and sends", "[ui][automation]") {
  Rig rig;
  model::Device synth;
  synth.plugin.name = "Synth";
  rig.run(model::AddDevice{.track = rig.track, .device = synth, .index = 0});
  const model::DeviceId device =
      model::findTrack(rig.project(), rig.track)->devices.front().id;
  lina::engine::DeviceParameter cutoff;
  cutoff.id = "cutoff";
  cutoff.name = "Cutoff";
  cutoff.automatable = true;
  rig.playback.parameters[device] = {cutoff};
  rig.run(model::AddTrack{
      .kind = model::TrackKind::Return,
      .name = "Echo",
      .index = 0,
  });
  const model::TrackId echo = rig.project().returns.front().id;
  rig.lanes.showParameter(rig.track, model::SendTarget{echo});
  rig.lanes.showParameter(
      rig.track,
      model::DeviceParameterTarget{.device = device, .parameter = "cutoff"});
  const auto name = [&rig](std::size_t lane) {
    return rig.lanes.lanes(rig.track).at(lane).parameter.name;
  };
  CHECK(name(1) == "Send to Echo");
  CHECK(name(2) == "Synth: Cutoff");
  rig.run(model::SetTrackProperty{
      .track = echo,
      .property = model::NameValue{"Hall"},
  });
  CHECK(name(1) == "Send to Hall");
  rig.run(model::RemoveDevice{device});
  CHECK(rig.lanes.laneCount(rig.track) == 2);
  rig.run(model::RemoveTrack{echo});
  CHECK(rig.lanes.laneCount(rig.track) == 1);
  rig.run(model::MoveTrack{.track = rig.track, .index = 1});
  CHECK(rig.arrangement.rowTop(1) == height);
  CHECK(rig.arrangement.hitAt({10.0, (2 * height) + 10.0}).lane == 0);
  rig.run(model::RemoveTrack{rig.track});
  CHECK_FALSE(rig.lanes.anyShown());
  CHECK(rig.arrangement.contentHeight() == height);
}

TEST_CASE("a point is dragged in time and value as one undo step",
          "[ui][automation]") {
  Rig rig;
  const Points before = rig.points();
  rig.drag(Rig::at(4, 0.0), Rig::at(6.1, 0.5));
  CHECK(rig.undoText() == "Undo Move Automation Points");
  REQUIRE(rig.points().size() == 3);
  CHECK(rig.points().at(1).time == beat(6));
  CHECK(rig.points().at(1).value == Approx(0.5));
  CHECK(rig.lanes.selectedCount() == 1);
  CHECK(rig.lanes.isSelected(rig.envelope, rig.points().at(1)));
  rig.shell.document()->undo();
  CHECK(rig.points() == before);
  rig.shell.document()->redo();
  CHECK(rig.points().at(1).time == beat(6));
}

TEST_CASE("a drag along one direction leaves the other alone",
          "[ui][automation]") {
  Rig rig;
  const model::TickPosition off{beat(5).ticks + 100};
  rig.run(model::SetEnvelopePoints{
      .envelope = rig.envelope,
      .points = {{.time = off, .value = 0.1}},
  });
  const double beatsAt = static_cast<double>(off.ticks) /
                         static_cast<double>(model::ticksPerQuarter);
  // Down, a pixel aside: it stays off the grid where it was.
  rig.drag(Rig::at(beatsAt, 0.1), Rig::at(beatsAt, -0.5) + QPointF(1.0, 0.0));
  CHECK(rig.points().front().time == off);
  CHECK(rig.points().front().value == Approx(-0.5));
  // Along, two pixels down: its value stays.
  const double value = rig.points().front().value;
  rig.drag(Rig::at(beatsAt, value), Rig::at(8, value) + QPointF(0.0, 2.0));
  CHECK(rig.points().front().time == beat(8));
  CHECK(rig.points().front().value == value);
  // Alt turns both off.
  rig.drag(Rig::at(8, value), Rig::at(8, value) + QPointF(5.0, 2.0), alt);
  CHECK(rig.points().front().time.ticks > beat(8).ticks);
  CHECK(rig.points().front().time.ticks < beat(9).ticks);
  CHECK(rig.points().front().value < value);
}

TEST_CASE("points stop at the ends of the range and of time",
          "[ui][automation]") {
  Rig rig;
  rig.lanes.selectAll();
  rig.drag(Rig::at(4, 0.0), Rig::at(-10, 3.0));
  // Together, as far as the first can go; each to the top.
  CHECK(rig.points().at(0) ==
        model::AutomationPoint{.time = beat(0), .value = 1.0});
  CHECK(rig.points().at(1).time == beat(4));
  CHECK(rig.points().at(2).value == 1.0);
}

TEST_CASE("a point dragged past another changes places with it",
          "[ui][automation]") {
  Rig rig;
  rig.drag(Rig::at(0, -1.0), Rig::at(6, -1.0));
  const Points now = rig.points();
  REQUIRE(now.size() == 3);
  CHECK(now.at(0).time == beat(4));
  CHECK(now.at(1).time == beat(6));
  CHECK(now.at(1).value == -1.0);
  CHECK(rig.lanes.isSelected(rig.envelope, now.at(1)));
}

TEST_CASE("Ctrl+drag copies points and Escape takes a drag back",
          "[ui][automation]") {
  Rig rig;
  const Points before = rig.points();
  rig.drag(Rig::at(4, 0.0), Rig::at(12, 0.0), ctrl);
  CHECK(rig.undoText() == "Undo Copy Automation Points");
  REQUIRE(rig.points().size() == 4);
  CHECK(rig.points().at(3).time == beat(12));
  rig.shell.document()->undo();

  rig.arrangement.press(Rig::at(4, 0.0), none, 1);
  rig.arrangement.move(Rig::at(6, 0.7), none);
  CHECK(rig.arrangement.dragging());
  CHECK(rig.lanes.dragText().contains("R 70"));
  CHECK(rig.points() != before);
  CHECK(rig.shell.run("edit.cancelDrag"));
  CHECK_FALSE(rig.arrangement.dragging());
  CHECK(rig.lanes.dragText().isEmpty());
  CHECK(rig.points() == before);
  // What the pointer does afterwards is nothing.
  rig.arrangement.move(Rig::at(9, 0.0), none);
  rig.arrangement.release(Rig::at(9, 0.0), none);
  CHECK(rig.points() == before);
}

TEST_CASE("clicks select points the way they select clips",
          "[ui][automation]") {
  Rig rig;
  rig.click(Rig::at(0, -1.0));
  CHECK(rig.lanes.selectedCount() == 1);
  rig.click(Rig::at(4, 0.0), shift);
  CHECK(rig.lanes.selectedCount() == 2);
  rig.click(Rig::at(0, -1.0), ctrl);
  CHECK(rig.lanes.selectedCount() == 1);
  CHECK(rig.lanes.isSelected(rig.envelope, rig.points().at(1)));
  rig.lanes.selectAll();
  CHECK(rig.lanes.selectedCount() == 3);
  // One of several, clicked: it alone.
  rig.click(Rig::at(8, 1.0));
  CHECK(rig.lanes.selectedCount() == 1);
  // An empty place lets go and sets the start marker, as on a track.
  rig.click(Rig::at(6, -0.8));
  CHECK(rig.lanes.selectedCount() == 0);
  CHECK(rig.shell.transport()->startMarker() == beat(6));
  CHECK(rig.undoText() == "Undo edit");
}

TEST_CASE("a rubber band selects points across lanes", "[ui][automation]") {
  Rig rig;
  const model::EnvelopeId second = rig.automate(
      rig.other, pan,
      {{.time = beat(4), .value = 1.0}, {.time = beat(20), .value = 1.0}});
  rig.lanes.showParameter(rig.other, pan);
  rig.arrangement.press(Rig::at(3, 0.9), none, 1);
  rig.arrangement.move({9 * beatPx, (4 * height) - 1.0}, none);
  const auto band = rig.arrangement.rubberBand();
  REQUIRE(band.has_value());
  CHECK(band.value_or(QRectF()).left() == 3 * beatPx);
  // The point at beat 8 is above the band.
  CHECK(rig.lanes.selectedCount() == 2);
  CHECK(rig.lanes.isSelected(second, {.time = beat(4), .value = 1.0}));
  rig.shell.run("edit.cancelDrag");
  CHECK(rig.lanes.selectedCount() == 0);
  rig.click(Rig::at(8, 1.0));
  rig.drag(Rig::at(3, 0.9), Rig::at(5, -0.9), shift);
  CHECK(rig.lanes.selectedCount() == 2);
}

TEST_CASE("points and clips are never selected together", "[ui][automation]") {
  Rig rig;
  rig.run(model::AddClip{
      .container = rig.track,
      .clip = model::testing::makeMidiClip(beat(0), beats(4)),
  });
  rig.click({30.0, 10.0});
  CHECK(rig.arrangement.selectedCount() == 1);
  rig.click(Rig::at(4, 0.0));
  CHECK(rig.arrangement.selectedCount() == 0);
  CHECK(rig.lanes.selectedCount() == 1);
  CHECK(rig.arrangement.hasSelection());
  rig.click({30.0, 10.0});
  CHECK(rig.arrangement.selectedCount() == 1);
  CHECK(rig.lanes.selectedCount() == 0);
}

TEST_CASE("a double-click makes a point, and the first makes the envelope",
          "[ui][automation]") {
  Rig rig;
  rig.arrangement.press(Rig::at(6.1, -0.5), none, 2);
  CHECK(rig.undoText() == "Undo Add Automation Point");
  REQUIRE(rig.points().size() == 4);
  CHECK(rig.points().at(2).time == beat(6));
  CHECK(rig.points().at(2).value == Approx(-0.5));
  CHECK(rig.lanes.selectedCount() == 1);
  // On a point it makes no second one.
  rig.arrangement.press(Rig::at(4, 0.0), none, 2);
  CHECK(rig.points().size() == 4);

  rig.lanes.toggle(1);
  rig.arrangement.press({beatPx * 2, (3 * height) + 5.0}, none, 2);
  const auto &automation =
      model::findTrack(rig.project(), rig.other)->automation;
  REQUIRE(automation.size() == 1);
  CHECK(automation.front().target == volume);
  CHECK(automation.front().points ==
        Points{{.time = beat(2), .value = model::maxVolumeDb}});
  CHECK(rig.lanes.selectedCount() == 1);
  // Its last point deleted, the envelope is gone too; the lane stays.
  CHECK(rig.shell.run("edit.delete"));
  CHECK(model::findTrack(rig.project(), rig.other)->automation.empty());
  CHECK(rig.lanes.laneCount(rig.other) == 1);
  CHECK(rig.lanes.selectedCount() == 0);
}

TEST_CASE("the selection commands act on points", "[ui][automation]") {
  Rig rig;
  rig.click(Rig::at(4, 0.0));
  rig.click(Rig::at(8, 1.0), shift);
  CHECK(rig.shell.run("edit.moveLater"));
  CHECK(rig.points().at(1).time.ticks > beat(4).ticks);
  const auto step = rig.points().at(1).time.ticks - beat(4).ticks;
  CHECK(step == rig.arrangement.stepLength().ticks);
  CHECK(rig.shell.run("edit.moveEarlier"));
  CHECK(rig.points().at(1).time == beat(4));
  CHECK(rig.shell.run("edit.duplicate"));
  // Copied to just after the last, and the copies selected.
  REQUIRE(rig.points().size() == 5);
  CHECK(rig.points().at(3).time.ticks == beat(8).ticks + step);
  CHECK(rig.lanes.selectedCount() == 2);
  CHECK(rig.shell.run("edit.delete"));
  CHECK(rig.points().size() == 3);
  CHECK(rig.lanes.selectedCount() == 0);
  // The first cannot go before the start of time.
  rig.lanes.selectAll();
  rig.lanes.nudge(-1);
  CHECK(rig.points().front().time == beat(0));
  CHECK(rig.points().back().time == beat(8));
}

TEST_CASE("an edit from elsewhere lets go of points that went",
          "[ui][automation]") {
  Rig rig;
  rig.lanes.selectAll();
  rig.run(model::SetEnvelopePoints{
      .envelope = rig.envelope,
      .points = {{.time = beat(4), .value = 0.0}},
  });
  CHECK(rig.lanes.selectedCount() == 1);
  rig.run(model::RemoveEnvelope{rig.envelope});
  CHECK(rig.lanes.selectedCount() == 0);
  rig.lanes.deleteSelection();
  CHECK(rig.lanes.laneCount(rig.track) == 1);
}

TEST_CASE("a moved control is shown in its lane's header and re-enabled there",
          "[ui][automation]") {
  Rig rig;
  ui::ArrangementHeaders &headers = *rig.arrangement.laneHeaders();
  REQUIRE(headers.count() == 1);
  const auto value = [&headers](int role) {
    return headers.data(headers.index(0), role);
  };
  CHECK(value(ui::ArrangementHeaders::NameRole).toString() == "Pan");
  CHECK(value(ui::ArrangementHeaders::AutomatedRole).toBool());
  CHECK_FALSE(value(ui::ArrangementHeaders::OverriddenRole).toBool());
  rig.run(model::SetTrackProperty{
      .track = rig.track,
      .property = model::PanValue{0.2},
  });
  CHECK(value(ui::ArrangementHeaders::OverriddenRole).toBool());
  CHECK(rig.shell.commands()->command("automation.reenableAll")->enabled());
  rig.lanes.reenable(0, 0);
  CHECK_FALSE(value(ui::ArrangementHeaders::OverriddenRole).toBool());
  CHECK_FALSE(
      rig.shell.commands()->command("automation.reenableAll")->enabled());
}

TEST_CASE("headers are at the places of the rows in sight",
          "[ui][automation]") {
  using ui::ArrangementHeaders;
  Rig rig;
  for (int count = 0; count < 20; ++count) {
    rig.addTrack();
  }
  ArrangementHeaders &headers = *rig.arrangement.trackHeaders();
  const auto check = [&] {
    const auto [first, last] = rig.arrangement.visibleRows();
    REQUIRE(headers.count() == last - first);
    for (int at = 0; at < headers.count(); ++at) {
      const QModelIndex index = headers.index(at);
      const int row =
          headers.data(index, ArrangementHeaders::TrackRowRole).toInt();
      CHECK(row == first + at);
      CHECK(headers.data(index, ArrangementHeaders::TopRole).toDouble() -
                rig.arrangement.scrollY() ==
            rig.arrangement.rowTop(row));
    }
  };
  check();
  const QSignalSpy resets(&headers, &QAbstractItemModel::modelReset);
  rig.arrangement.scrollBy(0.0, 130.0);
  check();
  rig.lanes.toggle(4);
  rig.lanes.addLane(4);
  check();
  rig.arrangement.scrollBy(0.0, 2'000.0);
  check();
  rig.arrangement.scrollBy(0.0, -900.0);
  check();
  CHECK(resets.count() == 0);
  rig.arrangement.scrollBy(0.0, -2'000.0);
  rig.run(model::MoveTrack{.track = rig.track, .index = 2});
  check();
}

TEST_CASE("clips are dragged from track to track past lanes",
          "[ui][automation]") {
  Rig rig;
  rig.run(model::AddClip{
      .container = rig.track,
      .clip = model::testing::makeMidiClip(beat(0), beats(4)),
  });
  // Into the lane under its own track: it stays on it.
  rig.drag({30.0, 10.0}, {30.0, height + 20.0});
  CHECK(model::findTrack(rig.project(), rig.track)->arrangement.size() == 1);
  rig.drag({30.0, 10.0}, {30.0, (2 * height) + 10.0});
  CHECK(model::findTrack(rig.project(), rig.other)->arrangement.size() == 1);
}

TEST_CASE("a lane's scale goes there and back", "[ui][automation]") {
  const ui::AutomatableParameter level{
      .target = volume,
      .name = "Volume",
      .low = model::silenceDb,
      .high = model::maxVolumeDb,
      .choices = {},
  };
  const ui::LaneScale scale(level, 110.0);
  CHECK(scale.y(model::maxVolumeDb) == Approx(5.0));
  CHECK(scale.y(ui::LaneScale::knee) == Approx(85.0));
  CHECK(scale.y(model::silenceDb) == Approx(105.0));
  for (const double value : {-96.0, -60.0, -30.0, -6.0, 0.0, 6.0}) {
    CHECK(scale.valueAt(scale.y(value)) == Approx(value).margin(1e-9));
  }
  CHECK(scale.valueAt(-50.0) == model::maxVolumeDb);
  CHECK(scale.valueAt(500.0) == model::silenceDb);
  const ui::LaneScale stepped(
      {.target = volume, .name = {}, .steps = 3, .choices = {}}, 110.0);
  CHECK(stepped.valueAt(50.0) == 0.5);
  CHECK(stepped.valueAt(20.0) == 1.0);
  // Named values need not be evenly spaced.
  const ui::LaneScale named(
      {.target = volume, .name = {}, .steps = 3, .choices = {0.0, 0.1, 1.0}},
      110.0);
  CHECK(named.valueAt(105.0) == 0.0);
  CHECK(named.valueAt(98.0) == 0.1);
  CHECK(named.valueAt(60.0) == 0.1);
  CHECK(named.valueAt(45.0) == 1.0);
  CHECK(named.valueAt(named.y(0.1)) == 0.1);
}

namespace {

/// The heights a tile covers in the pixel column at `x`.
std::pair<double, double> spanAt(const ui::Mesh &mesh, double x) {
  double top = 1e9;
  double bottom = -1e9;
  const auto &vertices = mesh.vertices();
  const auto &indices = mesh.indices();
  for (std::size_t each = 0; each + 2 < indices.size(); each += 3) {
    const auto &a = vertices.at(indices.at(each));
    const auto &b = vertices.at(indices.at(each + 1));
    const auto &c = vertices.at(indices.at(each + 2));
    for (const auto &[from, to] : {std::pair{a, b}, {b, c}, {c, a}}) {
      const auto low = static_cast<double>(std::min(from.x, to.x));
      const auto high = static_cast<double>(std::max(from.x, to.x));
      if (x < low || x > high || low == high) {
        continue;
      }
      const double share = (x - static_cast<double>(from.x)) /
                           static_cast<double>(to.x - from.x);
      const double y = static_cast<double>(from.y) +
                       (share * static_cast<double>(to.y - from.y));
      top = std::min(top, y);
      bottom = std::max(bottom, y);
    }
  }
  return {top, bottom};
}

ui::LaneInput inputFor(const model::Envelope *envelope, bool stepped = false) {
  return {
      .pixelsPerTick = beatPx / static_cast<double>(model::ticksPerQuarter),
      .scale = ui::LaneScale(
          {.target = pan, .name = {}, .low = -1.0, .high = 1.0, .choices = {}},
          110.0),
      .stepped = stepped,
      .envelope = envelope,
      .overridden = false,
      .stored = 0.0,
      .palette =
          {
              .curve = Qt::red,
              .selected = Qt::blue,
              .faint = Qt::gray,
              .stored = Qt::white,
          },
      .selected = [](const model::AutomationPoint &) { return false; },
  };
}

double middle(std::pair<double, double> span) {
  return (span.first + span.second) / 2;
}

} // namespace

TEST_CASE("an envelope is drawn where its values are, in every tile",
          "[ui][automation]") {
  model::Envelope envelope;
  // Beats 10 to 90: it starts in the first tile of 1,024 pixels, crosses
  // the second and ends in the third.
  envelope.points = {
      {.time = beat(10), .value = -1.0},
      {.time = beat(90), .value = 1.0},
  };
  const ui::LaneInput input = inputFor(&envelope);
  ui::TileContent tile;
  ui::buildLaneTile(input, 0, tile);
  CHECK(middle(spanAt(tile.mesh, 100.0)) == Approx(105.0));
  ui::buildLaneTile(input, 1, tile);
  const double x = (50.0 * beatPx) - 1'024.0;
  CHECK(middle(spanAt(tile.mesh, x)) == Approx(55.0).margin(0.1));
  ui::buildLaneTile(input, 2, tile);
  CHECK(middle(spanAt(tile.mesh, 1'000.0)) == Approx(5.0));
  ui::buildLaneTile(input, 7, tile);
  CHECK(middle(spanAt(tile.mesh, 500.0)) == Approx(5.0));

  const ui::LaneInput stepped = inputFor(&envelope, true);
  ui::buildLaneTile(stepped, 1, tile);
  CHECK(middle(spanAt(tile.mesh, x)) == Approx(105.0));
}

TEST_CASE("many points in a tile are drawn as the span of their values",
          "[ui][automation]") {
  model::Envelope envelope;
  for (std::int64_t at = 0; at < 20'000; ++at) {
    envelope.points.push_back(
        {.time = {at * 200}, .value = at % 2 == 0 ? -0.5 : 0.5});
  }
  ui::TileContent tile;
  ui::buildLaneTile(inputFor(&envelope), 0, tile);
  CHECK(tile.mesh.vertices().size() <= (4 * 1'024) + 4);
  const auto [top, bottom] = spanAt(tile.mesh, 500.5);
  CHECK(top == Approx(30.0).margin(1.5));
  CHECK(bottom == Approx(80.0).margin(1.5));
}

TEST_CASE("an overridden lane draws the value that stands",
          "[ui][automation]") {
  model::Envelope envelope;
  envelope.points = {{.time = beat(0), .value = 1.0}};
  ui::LaneInput input = inputFor(&envelope);
  ui::TileContent tile;
  ui::buildLaneTile(input, 1, tile);
  CHECK(spanAt(tile.mesh, 500.0).second == Approx(6.0));
  input.overridden = true;
  ui::buildLaneTile(input, 1, tile);
  CHECK(spanAt(tile.mesh, 500.0).second == Approx(55.5));
  // Without an envelope there is nothing but that value.
  ui::buildLaneTile(inputFor(nullptr), 1, tile);
  CHECK(spanAt(tile.mesh, 500.0) == std::pair{54.5, 55.5});
}

TEST_CASE("the timeline keeps lane tiles and rebuilds the edited lane's only",
          "[ui][automation]") {
  lina::ui::testing::enterHeadless("automation-lanes");
  const lina::ui::testing::GuiApplication app;
  const lina::ui::testing::DeferredDeletes deferred;
  Rig rig;
  rig.lanes.toggle(1);
  QQuickWindow window;
  auto item = std::make_unique<ui::ArrangementView>(window.contentItem());
  // The window's content item owns it.
  ui::ArrangementView &view = *item.release();
  view.setSize({800.0, 400.0});
  view.setShell(&rig.shell);
  window.resize(800, 400);
  window.show();
  REQUIRE(QTest::qWaitForWindowExposed(&window));
  const auto settle = [&window] { window.grabWindow(); };
  settle();
  const ui::LaneTileKey first{.track = rig.track.value, .lane = 0, .column = 0};
  REQUIRE(view.laneTile(first) != nullptr);
  REQUIRE(view.laneTile({.track = rig.other.value, .lane = 0, .column = 0}) !=
          nullptr);
  const auto columns = [&view, &rig] {
    int count = 0;
    while (
        view.laneTile({.track = rig.track.value, .lane = 0, .column = count}) !=
        nullptr) {
      ++count;
    }
    return count;
  }();
  const int built = view.tilesBuilt();
  rig.run(model::SetEnvelopePoints{
      .envelope = rig.envelope,
      .points = {{.time = beat(0), .value = 0.5}},
  });
  settle();
  CHECK(view.tilesBuilt() == built + columns);
  CHECK(middle(spanAt(view.laneTile(first)->mesh, 300.0)) ==
        Approx(Rig::at(0, 0.5).y() - height));
  // Playing moves the playhead and builds nothing.
  rig.playback.position = beat(3);
  rig.shell.transport()->poll();
  settle();
  CHECK(view.tilesBuilt() == built + columns);
  // The place of a dragged point is written by the pointer.
  rig.arrangement.press(Rig::at(0, 0.5), none, 1);
  rig.arrangement.move(Rig::at(2, 0.5), none);
  settle();
  REQUIRE_FALSE(view.pinnedLabels().empty());
  CHECK(view.pinnedLabels().back().text.contains("R 50"));
  rig.arrangement.release(Rig::at(2, 0.5), none);
  settle();
  CHECK(view.pinnedLabels().empty());
  // Selecting a point draws its lane again, and so does what a device lists.
  const int before = view.tilesBuilt();
  rig.click(Rig::at(2, 0.5));
  settle();
  rig.lanes.selectAll();
  settle();
  CHECK(view.tilesBuilt() == before);
  rig.lanes.clearSelection();
  settle();
  CHECK(view.tilesBuilt() > before);
  model::Device effect;
  effect.role = model::DeviceRole::AudioEffect;
  effect.plugin.name = "Echo";
  rig.run(model::AddDevice{.track = rig.track, .device = effect, .index = 0});
  settle();
  // A selected envelope that goes takes its selection along.
  rig.lanes.selectAll();
  settle();
  rig.run(model::RemoveEnvelope{rig.envelope});
  settle();
  CHECK(rig.lanes.selectedCount() == 0);
  // A lane scrolled out of sight has no tiles, though its track has.
  rig.lanes.addLane(0);
  settle();
  const ui::LaneTileKey second{
      .track = rig.track.value,
      .lane = 1,
      .column = 0,
  };
  REQUIRE(view.laneTile(second) != nullptr);
  // Of two envelopes with points selected, one lets go of its own.
  rig.automate(rig.track, pan, {{.time = beat(1), .value = 0.0}});
  rig.automate(rig.other, volume, {{.time = beat(1), .value = 0.0}});
  rig.lanes.showParameter(rig.track, pan);
  rig.lanes.showParameter(rig.other, volume);
  rig.lanes.selectAll();
  REQUIRE(rig.lanes.selectedCount() == 2);
  settle();
  const int selected = view.tilesBuilt();
  rig.run(model::RemoveEnvelope{
      model::findTrack(rig.project(), rig.other)->automation.front().id,
  });
  settle();
  CHECK(rig.lanes.selectedCount() == 1);
  CHECK(view.tilesBuilt() > selected);
  view.setSize({800.0, 90.0});
  settle();
  CHECK(view.laneTile(second) == nullptr);
  // Scrolled past the first lane, only the second is in sight.
  rig.arrangement.setViewport({800.0, 90.0});
  rig.arrangement.scrollBy(0.0, 2 * height);
  settle();
  CHECK(view.laneTile(first) == nullptr);
  CHECK(view.laneTile(second) != nullptr);
  rig.lanes.toggle(0);
  settle();
  CHECK(view.laneTile(first) == nullptr);
}

TEST_CASE("points go out of the selection with the lane that showed them",
          "[ui][automation]") {
  Rig rig;
  model::Device effect;
  effect.role = model::DeviceRole::AudioEffect;
  effect.plugin.name = "Echo";
  rig.run(model::AddDevice{.track = rig.track, .device = effect, .index = 0});
  const model::DeviceId device =
      model::findTrack(rig.project(), rig.track)->devices.front().id;
  const model::AutomationTarget mix =
      model::DeviceParameterTarget{.device = device, .parameter = "mix"};
  const model::EnvelopeId moved =
      rig.automate(rig.track, mix, {{.time = beat(4), .value = 1.0}});
  const model::EnvelopeId along = rig.automate(
      rig.track,
      model::DeviceParameterTarget{.device = device, .parameter = "rate"},
      {{.time = beat(4), .value = 1.0}});
  rig.lanes.showParameter(rig.track, mix);
  // Not in the plugin's list, so not in the popup's either.
  CHECK(rig.lanes.parameterIndex(0, 1) == -1);
  rig.lanes.selectAll();
  REQUIRE(rig.lanes.selectedCount() == 4);
  // The automation goes with the device, to a track without a lane for it.
  rig.run(model::MoveDevice{.device = device, .track = rig.other, .index = 0});
  CHECK(rig.lanes.selectedCount() == 3);
  CHECK(rig.shell.run("edit.delete"));
  CHECK(model::findEnvelope(rig.project(), moved).envelope != nullptr);
  CHECK(model::findEnvelope(rig.project(), along).envelope != nullptr);

  // A track whose only lane was the device's has none after it.
  rig.lanes.showParameter(rig.other, mix);
  REQUIRE(rig.lanes.laneCount(rig.other) == 1);
  rig.run(model::RemoveDevice{device});
  CHECK(rig.lanes.laneCount(rig.other) == 0);
}

TEST_CASE("places without a track, lane or parameter are passed over",
          "[ui][automation]") {
  Rig rig;
  const QSignalSpy changed(&rig.lanes, &ui::AutomationLanes::lanesChanged);
  rig.lanes.reenable(0, -1);
  rig.lanes.reenable(1, 0);
  rig.lanes.chooseParameter(0, 0, -1);
  rig.lanes.chooseParameter(0, 0, rig.lanes.parameterIndex(0, 0));
  rig.lanes.showParameter(model::TrackId{99}, volume);
  CHECK(changed.count() == 0);
  CHECK(rig.lanes.parameterNames(9).isEmpty());
  CHECK(rig.lanes.parameterIndex(0, -1) == -1);
  CHECK(rig.lanes.parameterIndex(0, 7) == -1);
  CHECK(rig.lanes.envelope(model::TrackId{99}, 0) == nullptr);
  CHECK(rig.lanes.dragPoint() == QPointF());

  // With one track's lanes shown, the command hides them and shows none.
  CHECK(rig.shell.run("automation.lanes"));
  CHECK_FALSE(rig.lanes.anyShown());
}

TEST_CASE("lanes without points have nothing to select", "[ui][automation]") {
  Rig rig;
  rig.lanes.addLane(0);
  rig.lanes.toggle(1);
  rig.lanes.selectAll();
  CHECK(rig.lanes.selectedCount() == 3);
  // A band over all three lanes finds the three points of the first; one
  // above the points finds none, and Shift keeps what was selected.
  rig.arrangement.press({500.0, (5 * height) - 1.0}, none, 1);
  rig.arrangement.move({0.0, height + 1.0}, none);
  CHECK(rig.lanes.selectedCount() == 3);
  CHECK(rig.lanes.dragText().isEmpty());
  rig.arrangement.release({0.0, height + 1.0}, none);
  rig.arrangement.press({500.0, (5 * height) - 1.0}, shift, 1);
  rig.arrangement.move({0.0, height + 1.0}, shift);
  CHECK(rig.lanes.selectedCount() == 3);
  rig.arrangement.release({0.0, height + 1.0}, shift);
  rig.click({300.0, height + 30.0}, shift);
  CHECK(rig.lanes.selectedCount() == 3);
  rig.arrangement.press({500.0, height + 4.0}, none, 1);
  rig.arrangement.move({50.0, height + 1.0}, none);
  CHECK(rig.lanes.selectedCount() == 0);
  rig.arrangement.release({50.0, height + 1.0}, none);

  // An envelope that has lost its points is as none.
  rig.run(model::SetEnvelopePoints{.envelope = rig.envelope, .points = {}});
  CHECK(rig.lanes.envelope(rig.track, 0) == nullptr);
}

TEST_CASE("the pointer shows what a press would take hold of",
          "[ui][automation]") {
  Rig rig;
  CHECK(rig.arrangement.cursorAt(Rig::at(4, 0.0)) == Qt::OpenHandCursor);
  CHECK(rig.arrangement.cursorAt(Rig::at(4, 0.8)) == Qt::ArrowCursor);
  CHECK(rig.arrangement.cursorAt(Rig::at(6, 0.5)) == Qt::ArrowCursor);
  CHECK(rig.arrangement.cursorAt({96.0, (4 * height) - 9.0}) ==
        Qt::ArrowCursor);
  rig.arrangement.press(Rig::at(4, 0.0), ctrl, 1);
  rig.arrangement.move(Rig::at(5, 0.0), ctrl);
  CHECK(rig.lanes.dragText() == "2.2.1  C");
  rig.arrangement.cancelDrag();
  CHECK(rig.points().size() == 3);
}

TEST_CASE("Ctrl+click lets go of one point and of the last",
          "[ui][automation]") {
  Rig rig;
  rig.click(Rig::at(4, 0.0));
  rig.click(Rig::at(8, 1.0), ctrl);
  CHECK(rig.lanes.selectedCount() == 2);
  rig.click(Rig::at(8, 1.0), ctrl);
  CHECK(rig.lanes.selectedCount() == 1);
  rig.click(Rig::at(4, 0.0), ctrl);
  CHECK(rig.lanes.selection().empty());
  // With points selected, Select All means points.
  rig.click(Rig::at(4, 0.0));
  CHECK(rig.shell.run("edit.selectAll"));
  CHECK(rig.lanes.selectedCount() == 3);
}

TEST_CASE("points at the end of time stay there", "[ui][automation]") {
  Rig rig;
  const model::AutomationPoint last{.time = {model::maxTicks}, .value = 0.0};
  rig.run(model::SetEnvelopePoints{
      .envelope = rig.envelope,
      .points = {last},
  });
  rig.lanes.selectAll();
  rig.lanes.nudge(1);
  rig.lanes.duplicateSelection();
  CHECK(rig.points() == Points{last});
  CHECK(rig.lanes.isSelected(rig.envelope, last));
}

TEST_CASE("header models answer only for their rows", "[ui][automation]") {
  using ui::ArrangementHeaders;
  Rig rig;
  const ArrangementHeaders &headers = *rig.arrangement.laneHeaders();
  const QModelIndex first = headers.index(0);
  CHECK(headers.rowCount(first) == 0);
  CHECK(headers.data(first, Qt::DisplayRole).toString() == "Pan");
  CHECK_FALSE(headers.data(first, Qt::EditRole).isValid());
  CHECK_FALSE(headers.data({}, Qt::DisplayRole).isValid());
}

TEST_CASE("a level's curve bends where its scale does", "[ui][automation]") {
  model::Envelope envelope;
  envelope.points = {
      {.time = beat(0), .value = 0.0},
      {.time = beat(20), .value = -60.0},
  };
  ui::LaneInput input = inputFor(&envelope);
  input.scale = ui::LaneScale(
      {
          .target = volume,
          .name = {},
          .low = model::silenceDb,
          .high = 6.0,
          .choices = {},
      },
      110.0);
  ui::TileContent tile;
  ui::buildLaneTile(input, 0, tile);
  // Straight in decibels, so half-way there it is at -30 dB, the bend; a
  // quarter of the way at -15.
  CHECK(middle(spanAt(tile.mesh, 10 * beatPx)) ==
        Approx(input.scale.y(-30.0)).margin(0.6));
  CHECK(middle(spanAt(tile.mesh, 5 * beatPx)) ==
        Approx(input.scale.y(-15.0)).margin(0.6));
  CHECK(middle(spanAt(tile.mesh, 15 * beatPx)) ==
        Approx(input.scale.y(-45.0)).margin(0.6));
}

TEST_CASE("a step in the next tile and a point on the edge are not drawn "
          "twice",
          "[ui][automation]") {
  model::Envelope envelope;
  envelope.points = {
      {.time = beat(1), .value = -1.0},
      {.time = beat(60), .value = 1.0},
  };
  ui::LaneInput input = inputFor(&envelope, true);
  // A device's parameter without a stored value draws no line for it.
  input.overridden = true;
  input.stored.reset();
  ui::TileContent tile;
  ui::buildLaneTile(input, 0, tile);
  CHECK(middle(spanAt(tile.mesh, 1'000.0)) == Approx(105.0));

  // On the edge between two tiles: 1,024 pixels at one pixel a tick.
  envelope.points = {
      {.time = {0}, .value = -1.0},
      {.time = {1'024}, .value = 1.0},
      {.time = {1'500}, .value = 1.0},
  };
  ui::LaneInput fine = inputFor(&envelope);
  fine.pixelsPerTick = 1.0;
  ui::buildLaneTile(fine, 1, tile);
  CHECK(middle(spanAt(tile.mesh, 100.0)) == Approx(5.0));

  // Dense points that end inside the tile: their last value goes on.
  envelope.points.clear();
  for (std::int64_t at = 0; at < 600; ++at) {
    envelope.points.push_back({.time = {at}, .value = 1.0});
  }
  ui::buildLaneTile(fine, 0, tile);
  CHECK(middle(spanAt(tile.mesh, 900.5)) == Approx(5.0).margin(1.0));
}

TEST_CASE("a drag ends when its points are edited from elsewhere",
          "[ui][automation]") {
  Rig rig;
  SECTION("deleted between the press and the move") {
    rig.arrangement.press(Rig::at(4, 0.0), none, 1);
    REQUIRE(rig.lanes.dragging());
    CHECK(rig.shell.run("edit.delete"));
    CHECK_FALSE(rig.lanes.dragging());
    CHECK(rig.lanes.selectedCount() == 0);
    rig.arrangement.move(Rig::at(5, 0.3), none);
    rig.arrangement.release(Rig::at(5, 0.3), none);
    CHECK(rig.points().size() == 2);
  }
  SECTION("the only point deleted, and its envelope with it") {
    rig.run(model::SetEnvelopePoints{
        .envelope = rig.envelope,
        .points = {{.time = beat(4), .value = 0.0}},
    });
    rig.arrangement.press(Rig::at(4, 0.0), none, 1);
    CHECK(rig.shell.run("edit.delete"));
    rig.arrangement.move(Rig::at(5, 0.3), none);
    rig.arrangement.release(Rig::at(5, 0.3), none);
    CHECK(model::findEnvelope(rig.project(), rig.envelope).envelope == nullptr);
  }
  SECTION("undone between the press and the move") {
    rig.arrangement.press(Rig::at(6, 0.2), none, 2);
    rig.arrangement.release(Rig::at(6, 0.2), none);
    REQUIRE(rig.points().size() == 4);
    rig.arrangement.press(Rig::at(6, rig.points().at(2).value), none, 1);
    CHECK(rig.shell.run("edit.undo"));
    rig.arrangement.move(Rig::at(7, 0.3), none);
    rig.arrangement.release(Rig::at(7, 0.3), none);
    CHECK(rig.points().size() == 3);
    CHECK(rig.lanes.selectedCount() == 0);
  }
  SECTION("undone or deleted between the press and the release") {
    const bool undo = GENERATE(true, false);
    const auto modifiers = GENERATE(none, ctrl);
    rig.arrangement.press(Rig::at(6, 0.2), none, 2);
    rig.arrangement.release(Rig::at(6, 0.2), none);
    rig.arrangement.press(Rig::at(6, rig.points().at(2).value), modifiers, 1);
    CHECK(rig.shell.run(undo ? "edit.undo" : "edit.delete"));
    rig.arrangement.release(Rig::at(6, 0.2), modifiers);
    CHECK(rig.points().size() == 3);
    CHECK(rig.lanes.selectedCount() == 0);
  }
  SECTION("ended and undone in the middle of copying") {
    rig.arrangement.press(Rig::at(4, 0.0), ctrl, 1);
    rig.arrangement.move(Rig::at(5, 0.3), ctrl);
    REQUIRE(rig.points().size() == 4);
    // The step is open: nothing else can edit before it has ended.
    CHECK_FALSE(rig.shell.run("edit.undo"));
    rig.shell.document()->endGesture();
    CHECK(rig.shell.run("edit.undo"));
    CHECK_FALSE(rig.lanes.dragging());
    CHECK(rig.lanes.selectedCount() == 0);
    rig.arrangement.move(Rig::at(6, 0.3), ctrl);
    rig.arrangement.release(Rig::at(6, 0.3), ctrl);
    CHECK(rig.points().size() == 3);
  }
  SECTION("during a rubber band") {
    rig.arrangement.press({500.0, height + 4.0}, none, 1);
    rig.arrangement.move({0.0, height + 100.0}, none);
    REQUIRE(rig.lanes.rubberBand().has_value());
    REQUIRE(rig.lanes.selectedCount() > 0);
    CHECK(rig.shell.run("edit.delete"));
    // The band goes on; what it had is not there to come back.
    CHECK(rig.lanes.rubberBand().has_value());
    CHECK(rig.lanes.selectedCount() == 0);
    rig.arrangement.cancelDrag();
    CHECK(rig.lanes.selectedCount() == 0);
  }
}

TEST_CASE("lanes leave the document alone while another gesture is under way",
          "[ui][automation]") {
  Rig rig;
  const auto before = rig.points();
  REQUIRE(rig.document.beginGesture("Other"));
  REQUIRE(rig.document.applyInGesture(model::SetTrackProperty{
      .track = rig.other,
      .property = model::VolumeValue{-3.0},
  }));
  SECTION("a drag of points") {
    const auto modifiers = GENERATE(none, ctrl);
    rig.drag(Rig::at(4, 0.0), Rig::at(5, 0.3), modifiers);
    CHECK_FALSE(rig.lanes.dragging());
  }
  SECTION("a new point") {
    rig.arrangement.press(Rig::at(6, 0.2), none, 2);
    rig.arrangement.release(Rig::at(6, 0.2), none);
  }
  SECTION("a new envelope") {
    rig.lanes.toggle(1);
    const QPointF place{4 * beatPx, (3.5 * height)};
    rig.arrangement.press(place, none, 2);
    rig.arrangement.release(place, none);
    CHECK(model::findTrack(rig.project(), rig.other)->automation.empty());
  }
  CHECK(rig.points() == before);
  CHECK(model::findTrack(rig.project(), rig.other)->mixer.volumeDb == -3.0);
  rig.document.endGesture();
  CHECK(rig.undoText() == "Undo Other");
}

TEST_CASE("a press on a point waits through what does not touch the point",
          "[ui][automation]") {
  Rig rig;
  rig.lanes.selectAll();
  REQUIRE(rig.lanes.selectedCount() == 3);
  rig.arrangement.press(Rig::at(4, 0.0), none, 1);
  SECTION("another gesture that ends") {
    REQUIRE(rig.document.beginGesture("Other"));
    rig.document.endGesture();
  }
  SECTION("another selected point that goes") {
    auto left = rig.points();
    left.pop_back();
    rig.run(model::SetEnvelopePoints{
        .envelope = rig.envelope,
        .points = left,
    });
    CHECK(rig.lanes.selectedCount() == 2);
  }
  CHECK(rig.lanes.dragging());
  rig.arrangement.move(Rig::at(5, 0.0), none);
  rig.arrangement.release(Rig::at(5, 0.0), none);
  CHECK(rig.points().at(0).time == beat(1));
  CHECK(rig.points().at(1).time == beat(5));
}

TEST_CASE("saving in the middle of a drag keeps what it did and ends it",
          "[ui][automation]") {
  Rig rig;
  const bool cancelled = GENERATE(true, false);
  rig.arrangement.press(Rig::at(4, 0.0), none, 1);
  rig.arrangement.move(Rig::at(5, 0.2), none);
  const auto dragged = rig.points();
  // Without a folder the save asks for one; the step has ended all the same.
  CHECK(rig.shell.run("project.save"));
  if (cancelled) {
    rig.arrangement.cancelDrag();
  } else {
    rig.arrangement.move(Rig::at(6, 0.5), none);
    CHECK_FALSE(rig.lanes.dragging());
    rig.arrangement.release(Rig::at(6, 0.5), none);
  }
  CHECK(rig.points() == dragged);
  for (const auto &[id, points] : rig.lanes.selection()) {
    for (const model::AutomationPoint &point : points) {
      CHECK(std::ranges::contains(rig.points(), point));
    }
  }
  rig.lanes.selectAll();
  CHECK(rig.shell.run("edit.moveLater"));
  CHECK(rig.points().size() == 3);
  CHECK(rig.shell.run("edit.undo"));
  CHECK(rig.shell.run("edit.undo"));
  CHECK(rig.points().at(1).time == beat(4));
}

TEST_CASE("two points at one place are moved together or one by one",
          "[ui][automation]") {
  Rig rig;
  const model::AutomationPoint twin{.time = beat(2), .value = 0.5};
  rig.run(model::SetEnvelopePoints{
      .envelope = rig.envelope,
      .points = {twin, twin},
  });
  rig.lanes.selectAll();
  rig.lanes.nudge(1);
  REQUIRE(rig.points().size() == 2);
  CHECK(rig.points().front().time == twin.time + rig.arrangement.stepLength());
  CHECK(rig.points().front() == rig.points().back());
}

TEST_CASE("a lane of choices with room for more is filled by those there are",
          "[ui][automation]") {
  Rig rig;
  model::Device own;
  own.plugin.format = model::builtInFormat;
  own.plugin.name = "Own";
  own.plugin.identifier = "own";
  rig.run(model::AddDevice{.track = rig.other, .device = own, .index = 0});
  const model::DeviceId device =
      model::findTrack(rig.project(), rig.other)->devices.front().id;
  lina::engine::DeviceParameter shape;
  shape.id = "shape";
  shape.name = "Shape";
  shape.steps = 3;
  shape.choices = {0.0, 1.0 / 31.0, 2.0 / 31.0};
  rig.playback.parameters[device] = {shape};
  const model::AutomationTarget target =
      model::DeviceParameterTarget{.device = device, .parameter = "shape"};
  // The last value is of a choice that this version does not have.
  const model::EnvelopeId envelope =
      rig.automate(rig.other, target,
                   {
                       {.time = beat(0), .value = shape.choices.at(1)},
                       {.time = beat(4), .value = 0.8},
                   });
  rig.lanes.showParameter(rig.other, target);
  REQUIRE(rig.lanes.laneCount(rig.other) == 1);
  const ui::LaneInput input = rig.lanes.input(rig.other, 0, height);
  CHECK(input.stepped);
  CHECK(input.scale.y(shape.choices.at(1)) == Approx(height / 2));
  CHECK(input.scale.y(0.8) == input.scale.y(shape.choices.at(2)));
  CHECK(input.scale.valueAt(0.0) == shape.choices.at(2));
  CHECK(input.scale.valueAt(height / 2) == shape.choices.at(1));
  CHECK(input.scale.valueAt(height) == 0.0);
  const auto &parameter = rig.lanes.lanes(rig.other).front().parameter;
  CHECK(ui::formatValue(parameter, 0.8) == "3 of 3");

  // Its point is taken where it is drawn. Along the time it keeps what it
  // says, up and down it takes one of the choices.
  const double top = rig.arrangement.rows().laneTop(1, 0);
  const QPointF from(4 * beatPx, top + input.scale.y(0.8));
  rig.drag(from, from + QPointF(beatPx, 0.0));
  const auto points = [&] {
    return model::findEnvelope(rig.project(), envelope).envelope->points;
  };
  CHECK(points().back() ==
        model::AutomationPoint{.time = beat(5), .value = 0.8});
  rig.drag(from + QPointF(beatPx, 0.0),
           {5 * beatPx, top + input.scale.y(shape.choices.at(1))});
  CHECK(points().back() == model::AutomationPoint{
                               .time = beat(5),
                               .value = shape.choices.at(1),
                           });
}

TEST_CASE("an envelope of a setting that a built-in device does not know is "
          "shown and kept",
          "[ui][automation]") {
  Rig rig;
  model::Device own;
  own.plugin.format = model::builtInFormat;
  own.plugin.name = "Own";
  own.plugin.identifier = "own";
  rig.run(model::AddDevice{.track = rig.other, .device = own, .index = 0});
  const model::DeviceId device =
      model::findTrack(rig.project(), rig.other)->devices.front().id;
  lina::engine::DeviceParameter gain;
  gain.id = "gain";
  gain.name = "Gain";
  rig.playback.parameters[device] = {gain};
  const model::EnvelopeId envelope = rig.automate(
      rig.other,
      model::DeviceParameterTarget{.device = device, .parameter = "later"},
      {{.time = beat(0), .value = 0.5}});
  rig.lanes.toggle(1);
  REQUIRE(rig.lanes.laneCount(rig.other) == 1);
  // By its identifier, as that of a plugin that is not there.
  CHECK(rig.lanes.lanes(rig.other).front().parameter.name == "Own: later");
  CHECK(rig.lanes.envelope(rig.other, 0)->id == envelope);
}

TEST_CASE("thousands of points are moved and selected as one",
          "[ui][automation]") {
  Rig rig;
  Points many;
  for (std::int64_t at = 0; at < 20'000; ++at) {
    // Two on each place, the higher first, as in steps.
    many.push_back({.time = {at * 60}, .value = 0.5});
    many.push_back({.time = {at * 60}, .value = -0.5});
  }
  rig.run(model::SetEnvelopePoints{.envelope = rig.envelope, .points = many});
  rig.lanes.selectAll();
  CHECK(rig.lanes.selectedCount() == 40'000);
  rig.lanes.nudge(1);
  const auto step = rig.arrangement.stepLength();
  REQUIRE(rig.points().size() == many.size());
  bool moved = true;
  for (std::size_t each = 0; each < many.size(); ++each) {
    moved = moved && rig.points().at(each).time == many.at(each).time + step &&
            rig.points().at(each).value == many.at(each).value &&
            rig.lanes.isSelected(rig.envelope, rig.points().at(each));
  }
  CHECK(moved);
  CHECK_FALSE(rig.lanes.isSelected(rig.envelope, {.time = {1}, .value = 0.5}));
}

TEST_CASE("a parameter's first envelope brings the value it had into the "
          "document",
          "[ui][automation]") {
  Rig rig;
  model::Device synth;
  synth.role = model::DeviceRole::AudioEffect;
  synth.plugin.name = "Echo";
  rig.run(model::AddDevice{.track = rig.track, .device = synth, .index = 0});
  const auto deviceNow = [&rig] -> const model::Device & {
    return model::findTrack(rig.project(), rig.track)->devices.front();
  };
  lina::engine::DeviceParameter mix;
  mix.id = "mix";
  mix.name = "Mix";
  mix.value = 0.4;
  mix.restValue = 0.4;
  rig.playback.parameters[deviceNow().id] = {mix};
  rig.lanes.showParameter(rig.track, model::DeviceParameterTarget{
                                         .device = deviceNow().id,
                                         .parameter = "mix",
                                     });
  const QPointF place(100.0, (2 * height) + 30.0);
  const auto make = [&] {
    rig.arrangement.press(place, none, 2);
    rig.arrangement.release(place, none);
    REQUIRE(rig.lanes.envelope(rig.track, 1) != nullptr);
  };
  SECTION("unless it is there already") {
    rig.run(model::SetDeviceProperty{
        .device = deviceNow().id,
        .property =
            model::ParameterSettingValue{
                {
                    .id = "mix",
                    .value = 0.7,
                },
            },
    });
    make();
    CHECK(deviceNow().parameters ==
          std::vector{model::ParameterValue{.id = "mix", .value = 0.7}});
  }
  SECTION("or nobody knows it, as the plugin is gone") {
    rig.playback.parameters.clear();
    make();
    CHECK(deviceNow().parameters.empty());
  }
  SECTION("in one step with the envelope") {
    make();
    CHECK(deviceNow().parameters ==
          std::vector{model::ParameterValue{.id = "mix", .value = 0.4}});
    // That is no hand on the control.
    CHECK(rig.shell.automation()->overriddenCount() == 0);
    CHECK(rig.shell.run("edit.undo"));
    CHECK(deviceNow().parameters.empty());
    CHECK(rig.lanes.envelope(rig.track, 1) == nullptr);
  }
}
