// SPDX-License-Identifier: GPL-3.0-or-later
//
// The mixer without a window: its values as text and as places on a control,
// the selected track, the strips, mute and solo, the meters over a fake
// engine, and the one editor every control goes through.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lina/model/command.hpp"
#include "lina/ui/level_meter.hpp"
#include "lina/ui/mixer_values.hpp"
#include "lina/ui/object_ids.hpp"
#include "lina/ui/parameter_control.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/testing/fake_playback.hpp"
#include "lina/ui/testing/headless.hpp"

#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>

#include <memory>
#include <string>
#include <vector>

namespace model = lina::model;
namespace ui = lina::ui;
using Catch::Approx;
using ui::ControlTarget;
using Kind = ui::ControlTarget::Kind;

namespace {

/// An audio track, a MIDI track and two return tracks.
struct Rig {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  ui::Shell shell{playback, files, "LINA test"};

  Rig() {
    REQUIRE(shell.run("track.addAudio"));
    REQUIRE(shell.run("track.addMidi"));
    REQUIRE(shell.run("track.addReturn"));
    REQUIRE(shell.run("track.addReturn"));
  }

  [[nodiscard]] const model::Project &project() {
    return shell.document()->project();
  }
  [[nodiscard]] const model::Track &audio() { return project().tracks.at(0); }
  [[nodiscard]] const model::Track &midi() { return project().tracks.at(1); }
  [[nodiscard]] const model::Track &effects(std::size_t index) {
    return project().returns.at(index);
  }
  [[nodiscard]] ui::ControlEditor &controls() { return *shell.controls(); }

  [[nodiscard]] ControlTarget volume() {
    return {
        .kind = Kind::Volume,
        .track = audio().id,
        .target = {},
        .device = {},
        .parameter = {},
    };
  }
  [[nodiscard]] ControlTarget pan() {
    ControlTarget target = volume();
    target.kind = Kind::Pan;
    return target;
  }
  [[nodiscard]] ControlTarget send(std::size_t index) {
    ControlTarget target = volume();
    target.kind = Kind::Send;
    target.target = effects(index).id;
    return target;
  }
  /// "mM sS" flags of every column but the master: which are soloed.
  [[nodiscard]] std::string soloed() {
    std::string result;
    for (const model::Track *track : ui::columnsOf(project())) {
      result += track->mixer.solo ? 'S' : '-';
    }
    return result;
  }
};

model::Device effectNamed(const std::string &name) {
  model::Device device;
  device.plugin = {
      .format = "LV2",
      .identifier = "urn:" + name,
      .name = name,
      .vendor = "Somebody",
      .version = "",
  };
  return device;
}

} // namespace

TEST_CASE("levels are written, read and placed on their control",
          "[ui][mixer]") {
  CHECK(ui::formatLevel(-6.0) == "-6.0 dB");
  CHECK(ui::formatLevel(2.5) == "+2.5 dB");
  CHECK(ui::formatLevel(-0.01) == "0.0 dB");
  CHECK(ui::formatLevel(model::silenceDb) == "-∞ dB");

  CHECK(ui::parseLevel("-6", 6.0) == -6.0);
  CHECK(ui::parseLevel(" -6 dB ", 6.0) == -6.0);
  CHECK(ui::parseLevel("+2,5", 6.0) == 2.5);
  CHECK(ui::parseLevel("-inf", 6.0) == model::silenceDb);
  CHECK(ui::parseLevel("-∞ dB", 6.0) == model::silenceDb);
  CHECK(ui::parseLevel("-500", 6.0) == model::silenceDb);
  CHECK(!ui::parseLevel("6.1", 6.0));
  CHECK(!ui::parseLevel("loud", 6.0));
  CHECK(!ui::parseLevel("nan", 6.0));
  CHECK(!ui::parseLevel("", 6.0));

  CHECK(ui::levelPosition(6.0, 6.0) == 1.0);
  CHECK(ui::levelPosition(model::silenceDb, 6.0) == 0.0);
  CHECK(ui::levelAt(0.0, 6.0) == model::silenceDb);
  for (const double db : {-40.0, -12.0, 0.0, 5.0}) {
    CHECK(ui::levelAt(ui::levelPosition(db, 6.0), 6.0) == Approx(db));
  }
}

TEST_CASE("pan, the delay and the meter's scale", "[ui][mixer]") {
  CHECK(ui::formatPan(0.0) == "C");
  CHECK(ui::formatPan(-0.3) == "L 30");
  CHECK(ui::formatPan(1.0) == "R 100");
  CHECK(ui::parsePan("30L") == Approx(-0.3));
  CHECK(ui::parsePan("r 45") == Approx(0.45));
  for (const char *text : {"centre", "Center", " c "}) {
    CAPTURE(text);
    CHECK(ui::parsePan(text) == 0.0);
  }
  // Two sides at once.
  CHECK(!ui::parsePan("L -20"));
  CHECK(ui::parsePan("-20") == Approx(-0.2));
  CHECK(!ui::parsePan("120"));
  CHECK(!ui::parsePan("up"));

  CHECK(ui::formatDelay(0, 0.0) == "None");
  CHECK(ui::formatDelay(512, 10.6667) == "10.7 ms (512 samples)");

  CHECK(ui::meterPosition(0.0) == 0.0);
  CHECK(ui::meterPosition(0.0001) == 0.0);
  CHECK(ui::meterPosition(1.0) == Approx(ui::meterFullScale()));
  CHECK(ui::meterPosition(100.0) == 1.0);
}

TEST_CASE("one track is selected for the whole window", "[ui][mixer]") {
  Rig rig;
  ui::TrackSelection &selection = *rig.shell.selection();
  selection.select(rig.audio().id);
  const QSignalSpy changed(&selection, &ui::TrackSelection::changed);
  selection.select(rig.audio().id);
  CHECK(changed.count() == 0);

  // Over the tracks, the return tracks and the master, held at the ends.
  selection.step(-1);
  CHECK(selection.track() == rig.audio().id);
  selection.step(2);
  CHECK(selection.track() == rig.effects(0).id);
  selection.step(10);
  CHECK(selection.track() == rig.project().master.id);
  CHECK(selection.trackText() == ui::idText(rig.project().master.id));

  // A track that goes takes the selection with it; undo does not bring the
  // selection back.
  selection.select(rig.midi().id);
  REQUIRE(rig.shell.run("track.delete"));
  CHECK(selection.selected() == nullptr);
  CHECK(!selection.track().assigned());
  REQUIRE(rig.shell.run("edit.undo"));
  CHECK(selection.selected() == nullptr);
  selection.step(1);
  CHECK(selection.track() == rig.audio().id);
  // Not in the project.
  selection.select(model::TrackId{987'654});
  CHECK(!selection.track().assigned());
}

TEST_CASE("selecting a clip or a slot selects its track, and choosing a "
          "track lets go of clips",
          "[ui][mixer]") {
  Rig rig;
  ui::Shell &shell = rig.shell;
  shell.session()->addScene();
  shell.session()->select({rig.midi().slots.front().id});
  CHECK(shell.selection()->track() == rig.midi().id);
  shell.session()->newMidiClip();
  shell.session()->clearSelection();
  shell.session()->select({rig.midi().slots.front().id});
  REQUIRE(shell.session()->selectedClips().size() == 1);
  CHECK(shell.workspace()->detail() == ui::Workspace::Detail::ClipEditor);

  REQUIRE(shell.arrangement()->newMidiClip(rig.midi().id, {}));
  shell.selection()->select({});
  shell.arrangement()->clearSelection();
  shell.arrangement()->selectAll();
  CHECK(shell.selection()->track() == rig.midi().id);

  // Otherwise Delete would still take the clip of another track.
  shell.pressTrack(ui::idText(rig.audio().id), 1);
  CHECK(shell.selection()->track() == rig.audio().id);
  CHECK(shell.arrangement()->selectedCount() == 0);
  CHECK(shell.session()->selectedCount() == 0);
  CHECK(shell.workspace()->detail() == ui::Workspace::Detail::DeviceChain);
  CHECK(!shell.workspace()->clipVisible());
  shell.pressTrack(ui::idText(rig.audio().id), 2);
  CHECK(shell.workspace()->clipVisible());
  CHECK(shell.workspace()->focusedPane() == ui::Workspace::Pane::Clip);
}

TEST_CASE("there is a strip for every track, return track and the master",
          "[ui][mixer]") {
  Rig rig;
  using Model = ui::TrackListModel;
  Model &strips = *rig.shell.mixer()->strips();
  Model const &returns = *rig.shell.mixer()->returns();
  const auto text = [](const Model &of, int row, int role) {
    return of.data(of.index(row), role).toString();
  };
  REQUIRE(strips.count() == 5);
  CHECK(returns.count() == 2);
  CHECK(rig.shell.tracks()->count() == 2);
  CHECK(text(strips, 0, Model::KindRole) == "audio");
  CHECK(text(strips, 1, Model::KindTextRole) == "MIDI");
  CHECK(text(strips, 2, Model::NameRole) == "Return 1");
  CHECK(text(strips, 3, Model::KindTextRole) == "Return");
  CHECK(text(strips, 4, Model::KindRole) == "master");
  CHECK(text(strips, 4, Model::KindTextRole) == "Master");
  CHECK(text(returns, 1, Model::NameRole) == "Return 2");

  const QSignalSpy data(&strips, &Model::dataChanged);
  rig.shell.mixer()->toggleMute(rig.effects(0).id);
  rig.shell.mixer()->toggleSolo(rig.effects(0).id, false);
  REQUIRE(data.count() == 2);
  CHECK(data.at(0).at(0).toModelIndex().row() == 2);
  CHECK(strips.data(strips.index(2), Model::MutedRole).toBool());
  CHECK(strips.data(strips.index(2), Model::SoloedRole).toBool());

  // A return track that moves takes its strip along.
  REQUIRE(rig.shell.document()->perform(
      "move", model::MoveTrack{.track = rig.effects(0).id, .index = 1}));
  CHECK(text(strips, 2, Model::NameRole) == "Return 2");
  CHECK(text(strips, 3, Model::NameRole) == "Return 1");
  CHECK(text(returns, 0, Model::NameRole) == "Return 2");
  REQUIRE(rig.shell.run("edit.undo"));

  // Taking a return track away takes its strip and nothing else.
  rig.shell.selection()->select(rig.effects(0).id);
  REQUIRE(rig.shell.run("track.delete"));
  CHECK(rig.shell.document()->undoText() == "Undo Delete Return Track");
  CHECK(strips.count() == 4);
  CHECK(returns.count() == 1);
  CHECK(rig.audio().mixer.sends.size() == 1);
  rig.shell.selection()->select(rig.project().master.id);
  CHECK(!rig.shell.run("track.delete"));
}

TEST_CASE("a MIDI track says that it has no instrument until it has one",
          "[ui][mixer]") {
  Rig rig;
  using Model = ui::TrackListModel;
  Model &tracks = *rig.shell.tracks();
  const auto problem = [&](int row) {
    return tracks.data(tracks.index(row), Model::ProblemRole).toString();
  };
  CHECK(problem(0).isEmpty());
  CHECK(problem(1) == "No instrument");
  const auto add = [&](const model::Device &device, std::size_t index) {
    REQUIRE(rig.shell.document()->perform(
        "add", model::AddDevice{
                   .track = rig.midi().id, .device = device, .index = index}));
  };
  add(effectNamed("Echo"), 0);
  CHECK(problem(1) == "No instrument");
  model::Device organ = effectNamed("Organ");
  organ.role = model::DeviceRole::Instrument;
  const QSignalSpy data(&tracks, &Model::dataChanged);
  add(organ, 0);
  CHECK(data.count() == 1);
  CHECK(problem(1).isEmpty());
  REQUIRE(rig.shell.run("edit.undo"));
  CHECK(data.count() == 2);
  CHECK(problem(1) == "No instrument");
}

TEST_CASE("solo moves from track to track, and a modifier adds",
          "[ui][mixer]") {
  Rig rig;
  ui::MixerController &mixer = *rig.shell.mixer();
  mixer.toggleSolo(rig.audio().id, false);
  CHECK(rig.soloed() == "S----");
  mixer.toggleSolo(rig.midi().id, false);
  CHECK(rig.soloed() == "-S---");
  // One step, though it changed two tracks.
  REQUIRE(rig.shell.run("edit.undo"));
  CHECK(rig.soloed() == "S----");
  mixer.toggleSolo(rig.effects(0).id, true);
  CHECK(rig.soloed() == "S-S--");
  mixer.toggleSolo(rig.audio().id, true);
  CHECK(rig.soloed() == "--S--");
  mixer.toggleSolo(rig.audio().id, true);
  // A click on one of several leaves it alone in solo; another lets go.
  mixer.toggleSolo(ui::idText(rig.audio().id), false);
  CHECK(rig.soloed() == "S----");
  CHECK(rig.shell.document()->undoText() == "Undo Solo Track");
  mixer.toggleSolo(rig.audio().id, false);
  CHECK(rig.soloed() == "-----");
  CHECK(rig.shell.document()->undoText() == "Undo Unsolo Track");

  mixer.toggleMute(ui::idText(rig.audio().id));
  CHECK(rig.audio().mixer.mute);
  // Neither for the master, nor for a track that is not there.
  const QString before = rig.shell.document()->undoText();
  mixer.toggleMute(rig.project().master.id);
  mixer.toggleSolo(rig.project().master.id, false);
  mixer.toggleMute(QString());
  CHECK(rig.shell.document()->undoText() == before);
}

TEST_CASE("meters jump to a peak, fall steadily, and keep an over until it "
          "is cleared",
          "[ui][mixer]") {
  Rig rig;
  ui::MixerController &mixer = *rig.shell.mixer();
  const model::TrackId track = rig.audio().id;
  const QSignalSpy moved(&mixer, &ui::MixerController::metersChanged);
  mixer.poll(0.1);
  CHECK(moved.count() == 0);
  CHECK(!mixer.metersMoving());

  rig.playback.levels = {{.track = track, .left = 1.0F, .right = 0.1F}};
  mixer.poll(0.1);
  const double top = mixer.meter(track).left;
  CHECK(top == Approx(ui::meterFullScale()));
  CHECK(mixer.meter(track).right == Approx(ui::meterPosition(0.1)));
  CHECK(!mixer.meter(track).over);
  CHECK(mixer.metersMoving());

  // The engine reports nothing more: it falls.
  mixer.poll(0.1);
  CHECK(mixer.meter(track).left ==
        Approx(top - (0.1 * ui::MixerController::fallPerSecond)));
  // A quieter level does not pull it down faster.
  rig.playback.levels = {{.track = track, .left = 0.01F, .right = 0.0F}};
  mixer.poll(0.1);
  CHECK(mixer.meter(track).left ==
        Approx(top - (0.2 * ui::MixerController::fallPerSecond)));
  mixer.poll(10.0);
  CHECK(mixer.meter(track) == ui::MixerController::Meter{});
  CHECK(!mixer.metersMoving());

  rig.playback.levels = {
      {.track = track, .left = 0.5F, .right = 1.01F},
      {.track = rig.project().master.id, .left = 1.2F, .right = 0.0F},
  };
  CHECK(!rig.shell.commands()->isEnabled("mixer.clearOvers"));
  mixer.poll(0.1);
  mixer.poll(10.0);
  CHECK(mixer.meter(track).over);
  CHECK(mixer.meter(track).right == 0.0);
  // Nothing moves any more, so nothing has to be read every frame.
  CHECK(!mixer.metersMoving());
  mixer.clearOver(ui::idText(track));
  mixer.clearOver(ui::idText(track));
  CHECK(!mixer.meter(track).over);
  CHECK(mixer.anyOver());
  CHECK(rig.shell.run("mixer.clearOvers"));
  CHECK(!mixer.anyOver());

  // Another project: identities mean other tracks.
  rig.playback.levels = {{.track = track, .left = 2.0F, .right = 2.0F}};
  mixer.poll(0.1);
  CHECK(mixer.anyOver());
  rig.shell.document()->requestNew();
  rig.shell.document()->prompt()->answer(1);
  REQUIRE(rig.project().tracks.empty());
  CHECK(!mixer.anyOver());
}

TEST_CASE("the compensated delay is told as time and samples", "[ui][mixer]") {
  Rig rig;
  ui::MixerController const &mixer = *rig.shell.mixer();
  CHECK(!mixer.delayed());
  CHECK(mixer.delayText() == "None");
  const QSignalSpy changed(&mixer, &ui::MixerController::delayChanged);
  rig.playback.delay = {.frames = 480, .milliseconds = 10.0};
  rig.shell.pollEngine(0.1);
  CHECK(changed.count() == 1);
  CHECK(mixer.delayed());
  CHECK(mixer.delayText() == "10.0 ms (480 samples)");
}

TEST_CASE("meters count either side, and clearing where nothing is over "
          "tells nobody",
          "[ui][mixer]") {
  Rig rig;
  ui::MixerController &mixer = *rig.shell.mixer();
  rig.playback.levels = {{.track = rig.midi().id, .left = 0, .right = 0.5F}};
  mixer.poll(0.0);
  CHECK(mixer.metersMoving());
  CHECK(mixer.meter(rig.midi().id).left == 0.0);
  CHECK(mixer.meter(rig.midi().id).right > 0.0);

  const QSignalSpy moved(&mixer, &ui::MixerController::metersChanged);
  const QSignalSpy overs(&mixer, &ui::MixerController::oversChanged);
  mixer.clearOver(ui::idText(rig.midi().id));
  mixer.clearOver(ui::idText(rig.audio().id));
  mixer.clearOvers();
  CHECK(moved.count() == 0);
  CHECK(overs.count() == 0);
}

TEST_CASE("the levels are left to a mixer that reads them every frame",
          "[ui][mixer]") {
  Rig rig;
  rig.playback.levels = {{.track = rig.audio().id, .left = 1.0F, .right = 0}};
  rig.shell.mixer()->setEveryFrame(true);
  rig.shell.pollEngine(0.1);
  CHECK(rig.playback.levels.size() == 1);
  rig.shell.mixer()->setEveryFrame(false);
  rig.shell.pollEngine(0.1);
  CHECK(rig.playback.levels.empty());
}

TEST_CASE("a control is dragged as one step and put back by cancelling",
          "[ui][mixer]") {
  Rig rig;
  ui::ControlEditor &controls = rig.controls();
  const QString before = rig.shell.document()->undoText();
  controls.beginDrag(rig.volume());
  CHECK(controls.isDragging(rig.volume()));
  CHECK(rig.shell.commands()->isEnabled("edit.cancelDrag"));
  controls.drag(-20.0, 200.0, false);
  controls.drag(-40.0, 200.0, false);
  const double low = rig.audio().mixer.volumeDb;
  CHECK(low < -3.0);
  // Kept to a tenth of a decibel.
  CHECK(low * 10 == Approx(std::round(low * 10)));
  // Back where it began is the value it began at.
  controls.drag(0.0, 200.0, false);
  CHECK(rig.audio().mixer.volumeDb == 0.0);
  controls.drag(-1000.0, 200.0, false);
  CHECK(rig.audio().mixer.volumeDb == model::silenceDb);
  REQUIRE(rig.shell.run("edit.cancelDrag"));
  CHECK(!controls.dragging());
  CHECK(rig.audio().mixer.volumeDb == 0.0);
  CHECK(rig.shell.document()->undoText() == before);
  // Moves after a cancel do nothing.
  controls.drag(-50.0, 200.0, false);
  CHECK(rig.audio().mixer.volumeDb == 0.0);

  controls.beginDrag(rig.volume());
  controls.drag(10.0, 200.0, false);
  controls.drag(20.0, 200.0, false);
  controls.endDrag();
  CHECK(rig.audio().mixer.volumeDb > 0.0);
  CHECK(rig.shell.document()->undoText() == "Undo Change Volume");
  REQUIRE(rig.shell.run("edit.undo"));
  CHECK(rig.shell.document()->undoText() == before);

  // Shift makes the same way a tenth as far.
  controls.beginDrag(rig.pan());
  controls.drag(100.0, 200.0, true);
  controls.endDrag();
  CHECK(rig.audio().mixer.pan == Approx(0.1));
}

TEST_CASE("a save or a question during a drag ends it, and the control goes "
          "on working",
          "[ui][mixer]") {
  Rig rig;
  ui::ControlEditor &controls = rig.controls();
  const QSignalSpy dragging(&controls, &ui::ControlEditor::draggingChanged);
  controls.beginDrag(rig.volume());
  controls.drag(-20.0, 200.0, false);
  const double kept = rig.audio().mixer.volumeDb;
  REQUIRE(kept < 0.0);
  // The question whether to save, and its Cancel.
  rig.shell.document()->requestNew();
  REQUIRE(rig.shell.document()->prompt()->active());
  CHECK(!controls.dragging());
  CHECK(dragging.count() == 2);
  rig.shell.document()->prompt()->answer(2);
  CHECK(!rig.shell.commands()->isEnabled("edit.cancelDrag"));
  CHECK(rig.shell.document()->undoText() == "Undo Change Volume");
  // The pointer is still down: its moves do nothing.
  controls.drag(-60.0, 200.0, false);
  controls.endDrag();
  CHECK(rig.audio().mixer.volumeDb == kept);

  controls.beginDrag(rig.pan());
  controls.drag(40.0, 200.0, false);
  rig.shell.document()->save();
  CHECK(!controls.dragging());
  CHECK(rig.audio().mixer.pan > 0.0);
  controls.beginDrag(rig.pan());
  CHECK(controls.dragging());
  controls.cancelDrag();
}

TEST_CASE("no return track is added during a gesture, and the selection stays",
          "[ui][mixer]") {
  Rig rig;
  rig.shell.selection()->select(rig.midi().id);
  rig.controls().beginDrag(rig.volume());
  rig.shell.run("track.addReturn");
  CHECK(rig.project().returns.size() == 2);
  CHECK(rig.shell.selection()->track() == rig.midi().id);
  rig.controls().endDrag();
}

TEST_CASE("the over mark of a deleted track goes with it", "[ui][mixer]") {
  Rig rig;
  ui::MixerController &mixer = *rig.shell.mixer();
  const model::TrackId track = rig.midi().id;
  rig.playback.levels = {{.track = track, .left = 2.0F, .right = 0.0F}};
  mixer.poll(0.0);
  REQUIRE(mixer.anyOver());
  rig.shell.selection()->select(track);
  REQUIRE(rig.shell.run("track.delete"));
  CHECK(!mixer.anyOver());
  CHECK(!mixer.metersMoving());
  CHECK(!rig.shell.commands()->isEnabled("mixer.clearOvers"));
  // Undone, it comes back without.
  REQUIRE(rig.shell.run("edit.undo"));
  CHECK(!mixer.meter(track).over);
}

TEST_CASE("a deleted track leaves the other tracks' meters as they were",
          "[ui][mixer]") {
  Rig rig;
  ui::MixerController &mixer = *rig.shell.mixer();
  const auto deleteMidiBeside = [&](float left, float right) {
    rig.shell.document()->requestNew();
    rig.shell.document()->prompt()->answer(1);
    REQUIRE(rig.shell.run("track.addAudio"));
    REQUIRE(rig.shell.run("track.addMidi"));
    rig.playback.levels = {
        {.track = rig.audio().id, .left = left, .right = right},
        {.track = rig.midi().id, .left = 0.5F, .right = 0.0F},
    };
    mixer.poll(0.0);
    REQUIRE(mixer.metersMoving());
    rig.shell.selection()->select(rig.midi().id);
    REQUIRE(rig.shell.run("track.delete"));
  };
  deleteMidiBeside(2.0F, 0.0F);
  CHECK(mixer.metersMoving());
  CHECK(mixer.anyOver());
  deleteMidiBeside(0.0F, 0.5F);
  CHECK(mixer.metersMoving());
  CHECK(!mixer.anyOver());

  // One that has fallen to nothing but its mark moves no more.
  rig.playback.levels = {{.track = rig.audio().id, .left = 2.0F, .right = 0}};
  mixer.poll(0.0);
  mixer.poll(10.0);
  REQUIRE(rig.shell.run("track.addMidi"));
  rig.playback.levels = {{.track = rig.midi().id, .left = 0.5F, .right = 0}};
  mixer.poll(0.0);
  rig.shell.selection()->select(rig.midi().id);
  REQUIRE(rig.shell.run("track.delete"));
  CHECK(!mixer.metersMoving());
  CHECK(mixer.anyOver());
}

TEST_CASE("what cannot be dragged or changed leaves no step to undo",
          "[ui][mixer]") {
  Rig rig;
  ui::ControlEditor &controls = rig.controls();
  ui::DocumentController &document = *rig.shell.document();
  const QString before = document.undoText();
  // At its default already.
  controls.reset(rig.volume());
  CHECK(document.undoText() == before);
  // A control without a length.
  controls.beginDrag(rig.volume());
  controls.drag(-20.0, 0.0, false);
  CHECK(rig.audio().mixer.volumeDb == 0.0);
  controls.endDrag();
  CHECK(document.undoText() == before);
  // Something else is being dragged.
  REQUIRE(document.beginGesture("Other"));
  controls.beginDrag(rig.volume());
  CHECK(!controls.dragging());
  document.cancelGesture();

  // A track that is not there.
  rig.shell.mixer()->toggleMute(model::TrackId{987'654});
  rig.shell.mixer()->toggleSolo(model::TrackId{987'654}, false);
  CHECK(document.undoText() == before);
}

TEST_CASE("pan stands still at the centre", "[ui][mixer]") {
  Rig rig;
  ui::ControlEditor &controls = rig.controls();
  controls.beginDrag(rig.pan());
  controls.drag(3.0, 200.0, false);
  CHECK(rig.audio().mixer.pan == 0.0);
  controls.drag(20.0, 200.0, false);
  CHECK(rig.audio().mixer.pan == Approx(0.2));
  controls.endDrag();
}

TEST_CASE("controls step, reset and take typed values", "[ui][mixer]") {
  Rig rig;
  ui::ControlEditor &controls = rig.controls();
  controls.step(rig.volume(), -3, false);
  CHECK(rig.audio().mixer.volumeDb == -3.0);
  controls.step(rig.volume(), 1, true);
  CHECK(rig.audio().mixer.volumeDb == Approx(-2.9));
  controls.step(rig.volume(), 100, false);
  CHECK(rig.audio().mixer.volumeDb == model::maxVolumeDb);
  controls.reset(rig.volume());
  CHECK(rig.audio().mixer.volumeDb == 0.0);

  // From silence up, and below the quietest step down to it.
  controls.step(rig.send(1), 1, false);
  CHECK(rig.audio().mixer.sends.at(1).levelDb == -59.0);
  controls.step(rig.send(1), -5, false);
  CHECK(rig.audio().mixer.sends.at(1).levelDb == model::silenceDb);
  CHECK(rig.audio().mixer.sends.at(0).levelDb == model::silenceDb);

  CHECK(controls.setText(rig.send(0), "-12"));
  CHECK(rig.audio().mixer.sends.at(0).levelDb == -12.0);
  CHECK(controls.read(rig.send(0)).value_or(ui::ControlReading{}).name ==
        "Send to Return 1");
  // A send goes to 0 dB at most.
  CHECK(!controls.setText(rig.send(0), "3"));
  CHECK(rig.shell.document()->notice().contains("up to 0.0 dB"));
  CHECK(controls.setText(rig.pan(), "30L"));
  CHECK(rig.audio().mixer.pan == Approx(-0.3));
  CHECK(!controls.setText(rig.pan(), "far"));
  CHECK(rig.shell.document()->notice().contains("far"));

  // What is not there: a send of a return track, the master's pan.
  ControlTarget none = rig.send(0);
  none.track = rig.effects(1).id;
  CHECK(!controls.read(none));
  none = rig.pan();
  none.track = rig.project().master.id;
  CHECK(!controls.read(none));
  const QString before = rig.shell.document()->undoText();
  controls.step(none, 1, false);
  controls.reset(none);
  controls.beginDrag(none);
  CHECK(!controls.dragging());
  CHECK(!controls.setText(none, "C"));
  CHECK(rig.shell.document()->undoText() == before);
}

TEST_CASE("the strip commands act on the selected track", "[ui][mixer]") {
  Rig rig;
  ui::Shell &shell = rig.shell;
  shell.selection()->select({});
  for (const char *id : {
           "track.mute",
           "track.solo",
           "track.volumeUp",
           "track.panLeft",
           "track.delete",
       }) {
    CHECK(!shell.commands()->isEnabled(id));
  }
  REQUIRE(shell.run("track.next"));
  CHECK(shell.selection()->track() == rig.audio().id);
  REQUIRE(shell.run("track.mute"));
  CHECK(rig.audio().mixer.mute);
  CHECK(shell.commands()->name("track.mute") == "Unmute Track");
  REQUIRE(shell.run("track.solo"));
  REQUIRE(shell.run("track.next"));
  REQUIRE(shell.run("track.soloAdd"));
  CHECK(rig.soloed() == "SS---");
  REQUIRE(shell.run("track.volumeUp"));
  REQUIRE(shell.run("track.volumeUp"));
  REQUIRE(shell.run("track.volumeDown"));
  CHECK(rig.midi().mixer.volumeDb == 1.0);
  REQUIRE(shell.run("track.panRight"));
  REQUIRE(shell.run("track.panRight"));
  REQUIRE(shell.run("track.panLeft"));
  CHECK(rig.midi().mixer.pan == Approx(0.05));
  REQUIRE(shell.run("track.previous"));
  CHECK(shell.selection()->track() == rig.audio().id);
  // The master has a volume and nothing else of these.
  shell.selection()->select(rig.project().master.id);
  CHECK(shell.commands()->isEnabled("track.volumeUp"));
  CHECK(!shell.commands()->isEnabled("track.mute"));
  CHECK(!shell.commands()->isEnabled("track.panLeft"));
}

TEST_CASE("the mixer's command shows and hides it", "[ui][mixer]") {
  Rig rig;
  ui::Shell &shell = rig.shell;
  ui::Workspace &workspace = *shell.workspace();
  CHECK(!workspace.mixerVisible());
  CHECK(shell.run("view.mixer"));
  CHECK(workspace.mixerVisible());
  CHECK(shell.commands()->name("view.mixer") == "Hide Mixer");
  // Out of sight with the session, the command brings both back.
  workspace.setViews(ui::Workspace::Views::ArrangementOnly);
  CHECK(shell.commands()->name("view.mixer") == "Show Mixer");
  CHECK(shell.run("view.mixer"));
  CHECK(workspace.sessionVisible());
  CHECK(workspace.mixerVisible());
  CHECK(shell.run("view.mixer"));
  CHECK(!workspace.mixerVisible());
}

TEST_CASE("a control on screen follows its value and sets it", "[ui][mixer]") {
  Rig rig;
  ui::ParameterControl control;
  CHECK(!control.valid());
  control.setKind(ui::ParameterControl::Kind::Volume);
  control.setTrack(ui::idText(rig.audio().id));
  CHECK(!control.valid());
  control.beginDrag();
  CHECK(!control.press(Qt::Key_Up, 0));
  CHECK(!control.setText("0"));
  control.setShell(&rig.shell);
  REQUIRE(control.valid());
  CHECK(control.name() == "Volume");
  CHECK(control.text() == "0.0 dB");

  const QSignalSpy changed(&control, &ui::ParameterControl::changed);
  // Somebody else's change, and one of another track.
  rig.controls().step(rig.volume(), -6, false);
  CHECK(changed.count() == 1);
  CHECK(control.text() == "-6.0 dB");
  CHECK(control.explanation().startsWith("-6.0 dB"));
  rig.shell.mixer()->toggleMute(rig.midi().id);
  CHECK(changed.count() == 1);

  CHECK(control.press(Qt::Key_Down, 0));
  CHECK(rig.audio().mixer.volumeDb == -7.0);
  CHECK(control.press(Qt::Key_PageUp, 0));
  CHECK(rig.audio().mixer.volumeDb == 3.0);
  CHECK(control.press(Qt::Key_PageDown, Qt::ShiftModifier));
  CHECK(rig.audio().mixer.volumeDb == 2.0);
  CHECK(control.press(Qt::Key_Backspace, 0));
  CHECK(rig.audio().mixer.volumeDb == 0.0);
  CHECK(!control.press(Qt::Key_A, 0));
  CHECK(control.setText("-1"));
  CHECK(control.text() == "-1.0 dB");

  control.beginDrag();
  control.drag(-20.0, 100.0, false);
  control.cancelDrag();
  CHECK(control.text() == "-1.0 dB");
  control.beginDrag();
  control.drag(-20.0, 100.0, false);
  control.endDrag();
  CHECK(control.text() != "-1.0 dB");

  // A send is named after its return track, and follows its name.
  control.setKind(ui::ParameterControl::Kind::Send);
  CHECK(!control.valid());
  control.setTarget(ui::idText(rig.effects(0).id));
  CHECK(control.name() == "Send to Return 1");
  REQUIRE(rig.shell.document()->perform(
      "name", model::SetTrackProperty{.track = rig.effects(0).id,
                                      .property = model::NameValue{"Room"}}));
  CHECK(control.name() == "Send to Room");
  control.setShell(nullptr);
  CHECK(!control.valid());
}

TEST_CASE("a control leaves another control's drag alone", "[ui][mixer]") {
  Rig rig;
  ui::ParameterControl control;
  // Without a window's state it does nothing.
  control.drag(10.0, 100.0, false);
  control.endDrag();
  control.cancelDrag();
  control.reset();
  CHECK(!control.valid());

  const QSignalSpy target(&control, &ui::ParameterControl::targetChanged);
  control.setShell(&rig.shell);
  control.setShell(&rig.shell);
  control.setKind(ui::ParameterControl::Kind::Pan);
  control.setTrack(ui::idText(rig.audio().id));
  control.setTrack(ui::idText(rig.audio().id));
  CHECK(target.count() == 3);
  CHECK(control.track() == ui::idText(rig.audio().id));
  CHECK(control.press(Qt::Key_Right, 0));
  CHECK(rig.audio().mixer.pan == Approx(0.05));
  CHECK(control.press(Qt::Key_Left, 0));
  CHECK(rig.audio().mixer.pan == 0.0);

  rig.controls().beginDrag(rig.volume());
  control.drag(50.0, 100.0, false);
  control.endDrag();
  control.cancelDrag();
  CHECK(rig.controls().isDragging(rig.volume()));
  CHECK(rig.audio().mixer.pan == 0.0);
  rig.controls().endDrag();

  control.setTarget(ui::idText(rig.effects(0).id));
  control.setDevice("77");
  control.setParameter("mix");
  CHECK(control.target() == ui::idText(rig.effects(0).id));
  CHECK(control.device() == "77");
  CHECK(control.parameter() == "mix");
}

TEST_CASE("a control with the keyboard uses the keys that change a value",
          "[ui][mixer]") {
  for (const Qt::Key key : {
           Qt::Key_Up,
           Qt::Key_Down,
           Qt::Key_Left,
           Qt::Key_Right,
           Qt::Key_PageUp,
           Qt::Key_PageDown,
           Qt::Key_Delete,
           Qt::Key_Backspace,
           Qt::Key_Return,
           Qt::Key_Enter,
       }) {
    CAPTURE(key);
    CHECK(ui::parameterControlUses(key));
    CHECK(ui::parameterControlUses(Qt::ShiftModifier | key));
    CHECK(ui::parameterControlUses(Qt::KeypadModifier | key));
    // With Control they are commands.
    CHECK(!ui::parameterControlUses(Qt::ControlModifier | key));
  }
  CHECK(!ui::parameterControlUses(Qt::Key_M));
}

TEST_CASE("the meter draws what the mixer shows, wider above full scale",
          "[ui][mixer]") {
  lina::ui::testing::enterHeadless("ui-level-meter");
  const lina::ui::testing::GuiApplication qt;
  const lina::ui::testing::DeferredDeletes deferred;
  Rig rig;
  QQuickWindow window;
  window.resize(100, 200);
  const auto meter = std::make_unique<ui::LevelMeter>(window.contentItem());
  meter->setSize({40.0, 110.0});
  const QSignalSpy target(meter.get(), &ui::LevelMeter::targetChanged);
  meter->setTrack(ui::idText(rig.audio().id));
  meter->setTrack(ui::idText(rig.audio().id));
  CHECK(target.count() == 1);
  CHECK(meter->track() == ui::idText(rig.audio().id));
  window.show();
  REQUIRE(QTest::qWaitForWindowExposed(&window));
  window.grabWindow();
  CHECK(meter->mesh().empty());
  meter->setShell(&rig.shell);
  meter->setShell(&rig.shell);
  CHECK(target.count() == 2);
  window.grabWindow();
  // Two empty bars and the line at full scale.
  CHECK(meter->mesh().quadCount() == 3);

  const QSignalSpy over(meter.get(), &ui::LevelMeter::overChanged);
  rig.playback.levels = {{.track = rig.audio().id, .left = 2.0F, .right = 0}};
  rig.shell.mixer()->poll(0.0);
  window.grabWindow();
  // The left bar's level and what is over full scale.
  REQUIRE(meter->mesh().quadCount() == 5);
  const QRectF level = meter->mesh().quad(1);
  const QRectF above = meter->mesh().quad(2);
  CHECK(level.bottom() == Approx(110.0));
  CHECK(above.bottom() == Approx(level.top()));
  CHECK(above.width() > level.width());
  CHECK(above.top() == Approx(0.0).margin(1.0));
  CHECK(over.count() == 1);
  CHECK(meter->over());
  // The mark is not drawn away by silence.
  rig.shell.mixer()->poll(10.0);
  window.grabWindow();
  CHECK(meter->mesh().quadCount() == 3);
  CHECK(meter->over());
  rig.shell.mixer()->clearOvers();
  CHECK(!meter->over());
  meter->setShell(nullptr);
}
