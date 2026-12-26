// SPDX-License-Identifier: GPL-3.0-or-later
//
// The mixer's and the devices' controls on parameters that are automated
// (docs/design/06-arrangement-workflow.md, "Automation", rule 4): every way
// to change one overrides its automation, once and as one step, and what is
// played is what is shown. Then the lanes beside the selected track, and the
// tracks that a session clip has taken over. Through the shell, without a
// window.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lina/model/command.hpp"
#include "lina/ui/object_ids.hpp"
#include "lina/ui/parameter_control.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/testing/fake_playback.hpp"
#include "support/builders.hpp"

#include <QSignalSpy>

#include <array>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

namespace model = lina::model;
namespace ui = lina::ui;
using Catch::Approx;
using model::testing::beat;
using Kind = ui::ControlTarget::Kind;
using State = ui::AutomationController::State;

namespace {

lina::engine::DeviceParameter parameter(std::string id, double value) {
  lina::engine::DeviceParameter made;
  made.id = id;
  made.name = std::move(id);
  made.value = value;
  made.restValue = value;
  return made;
}

/// A MIDI track with a device, a second track and a return track. The first
/// track's volume, pan, send and "mix" are each automated from beat 0 to
/// beat 4, and the playhead stands at beat 2.
struct Rig {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  ui::Shell shell{playback, files, "LINA test"};
  ui::ControlEditor &controls{*shell.controls()};
  ui::AutomationController &automation{*shell.automation()};
  model::DeviceId device;

  Rig() {
    REQUIRE(shell.run("track.addMidi"));
    REQUIRE(shell.run("track.addMidi"));
    REQUIRE(shell.run("track.addReturn"));
    model::Device synth;
    synth.role = model::DeviceRole::Instrument;
    synth.plugin.name = "Synth";
    synth.plugin.identifier = "synth";
    run(model::AddDevice{.track = track().id, .device = synth, .index = 0});
    device = track().devices.front().id;
    playback.parameters[device] = {parameter("mix", 0.25)};
    run(model::SetDeviceProperty{
        .device = device,
        .property = model::ParameterSettingValue{{.id = "mix", .value = 0.25}},
    });
    automate(target(Kind::Volume), 0.0, -12.0);
    automate(target(Kind::Pan), -1.0, 0.0);
    automate(target(Kind::Send), -20.0, -10.0);
    automate(target(Kind::DeviceParameter), 0.0, 1.0);
    shell.pollEngine(0.1);
    playAt(2);
  }

  [[nodiscard]] const model::Project &project() {
    return shell.document()->project();
  }
  [[nodiscard]] const model::Track &track(std::size_t index = 0) {
    return project().tracks.at(index);
  }
  void run(const model::Command &command) {
    REQUIRE(shell.document()->perform("edit", command));
  }

  void playAt(int quarters) {
    if (!shell.transport()->playing()) {
      shell.transport()->play();
    }
    playback.position = beat(quarters);
    shell.transport()->poll();
  }

  [[nodiscard]] ui::ControlTarget target(Kind kind) {
    return {
        .kind = kind,
        .track = kind == Kind::DeviceParameter ? model::TrackId{} : track().id,
        .target = kind == Kind::Send ? project().returns.front().id
                                     : model::TrackId{},
        .device = kind == Kind::DeviceParameter ? device : model::DeviceId{},
        .parameter = kind == Kind::DeviceParameter ? "mix" : "",
    };
  }
  [[nodiscard]] model::AutomationTarget envelopeTarget(Kind kind) {
    switch (kind) {
    case Kind::Pan:
      return model::MixerTarget{model::MixerParameter::Pan};
    case Kind::Send:
      return model::SendTarget{project().returns.front().id};
    case Kind::DeviceParameter:
      return model::DeviceParameterTarget{.device = device, .parameter = "mix"};
    default:
      return model::MixerTarget{model::MixerParameter::Volume};
    }
  }
  void automate(const ui::ControlTarget &control, double first, double last) {
    model::Envelope envelope;
    envelope.target = envelopeTarget(control.kind);
    envelope.points = {
        {.time = beat(0), .value = first},
        {.time = beat(4), .value = last},
    };
    run(model::AddEnvelope{.track = track().id, .envelope = envelope});
  }

  [[nodiscard]] State state(Kind kind) {
    return automation.state(track().id, envelopeTarget(kind));
  }
  [[nodiscard]] ui::ControlReading reading(Kind kind) {
    const auto now = controls.read(target(kind));
    const ui::ControlReading found = now.value_or(ui::ControlReading{});
    REQUIRE(now.has_value());
    REQUIRE(found.automation == state(kind));
    return found;
  }
  [[nodiscard]] double stored(Kind kind) {
    return ui::storedValue(track(), envelopeTarget(kind)).value_or(-1000.0);
  }
};

constexpr std::array everyKind{
    Kind::Volume,
    Kind::Pan,
    Kind::Send,
    Kind::DeviceParameter,
};

} // namespace

TEST_CASE("a control shows the value that is played while its automation runs",
          "[ui][automation][mixer]") {
  Rig rig;
  CHECK(rig.reading(Kind::Volume).value == Approx(-6.0));
  CHECK(rig.reading(Kind::Volume).text == "-6.0 dB");
  CHECK(rig.reading(Kind::Volume).stored == 0.0);
  CHECK(rig.reading(Kind::Pan).text == "L 50");
  CHECK(rig.reading(Kind::Pan).position == Approx(0.25));
  CHECK(rig.reading(Kind::Send).value == Approx(-15.0));
  CHECK(rig.reading(Kind::DeviceParameter).position == Approx(0.5));
  CHECK(rig.reading(Kind::DeviceParameter).stored == 0.25);
  for (const Kind kind : everyKind) {
    CHECK(rig.state(kind) == State::Automated);
  }

  // The control on screen follows the playhead, and only as long as it is
  // automated.
  ui::ParameterControl control;
  control.setKind(ui::ParameterControl::Kind::Volume);
  control.setTrack(ui::idText(rig.track().id));
  control.setShell(&rig.shell);
  ui::ParameterControl other;
  other.setKind(ui::ParameterControl::Kind::Volume);
  other.setTrack(ui::idText(rig.track(1).id));
  other.setShell(&rig.shell);
  const QSignalSpy otherChanged(&other, &ui::ParameterControl::changed);
  CHECK(control.automated());
  CHECK(!control.overridden());
  CHECK(control.explanation().contains("follows its automation"));
  CHECK(!other.automated());
  CHECK(!other.overridden());
  CHECK(!other.explanation().contains("automation"));
  rig.playAt(4);
  CHECK(control.text() == "-12.0 dB");
  CHECK(otherChanged.count() == 0);

  rig.controls.step(rig.target(Kind::Volume), 1, false);
  CHECK(control.overridden());
  CHECK(!control.automated());
  CHECK(control.text() == "-11.0 dB");
  CHECK(control.explanation().contains("does not follow its automation"));
  rig.playAt(1);
  CHECK(control.text() == "-11.0 dB");
  control.reenable();
  CHECK(control.automated());
  CHECK(control.text() == "-3.0 dB");
  CHECK(rig.track().mixer.volumeDb == -11.0);

  // Without a shell there is nothing to give back.
  ui::ParameterControl loose;
  loose.reenable();
  CHECK(!loose.automated());
}

TEST_CASE("every way to change an automated value overrides its automation",
          "[ui][automation][mixer]") {
  struct Way {
    std::string name;
    std::function<void(Rig &, const ui::ControlTarget &)> change;
  };
  const std::vector<Way> ways{
      {
          .name = "a step",
          .change = [](Rig &rig,
                       const auto &at) { rig.controls.step(at, 1, false); },
      },
      {
          .name = "a fine step",
          .change = [](Rig &rig,
                       const auto &at) { rig.controls.step(at, -1, true); },
      },
      {
          .name = "a typed value",
          .change =
              [](Rig &rig, const auto &at) {
                const char *text =
                    at.kind == Kind::DeviceParameter ? "40" : "-2";
                CHECK(rig.controls.setText(at, text));
              },
      },
      {
          .name = "a drag",
          .change =
              [](Rig &rig, const auto &at) {
                rig.controls.beginDrag(at);
                rig.controls.drag(10.0, 200.0, false);
                rig.controls.drag(20.0, 200.0, false);
                rig.controls.endDrag();
              },
      },
  };
  for (const Way &way : ways) {
    for (const Kind kind : everyKind) {
      CAPTURE(way.name, kind);
      Rig rig;
      const double before = rig.stored(kind);
      way.change(rig, rig.target(kind));
      CHECK(rig.state(kind) == State::Overridden);
      CHECK(rig.playback.suspended.size() == 1);
      CHECK(rig.stored(kind) != before);
      CHECK(rig.reading(kind).value == rig.stored(kind));
      // The others go on.
      CHECK(rig.automation.overriddenCount() == 1);
      // One step, whose undo gives the parameter back.
      REQUIRE(rig.shell.run("edit.undo"));
      CHECK(rig.stored(kind) == before);
      CHECK(rig.state(kind) == State::Automated);
      CHECK(rig.playback.suspended.empty());
      CHECK(rig.shell.document()->undoText() == "Undo edit");
      REQUIRE(rig.shell.run("edit.redo"));
      CHECK(rig.state(kind) == State::Overridden);
    }
  }
}

TEST_CASE("a change starts from the value that is played",
          "[ui][automation][mixer]") {
  Rig rig;
  rig.controls.step(rig.target(Kind::Volume), -1, false);
  CHECK(rig.track().mixer.volumeDb == -7.0);
  rig.controls.step(rig.target(Kind::Pan), 1, false);
  CHECK(rig.track().mixer.pan == Approx(-0.45));
  // A drag too: a tenth of the way up from the middle.
  rig.controls.beginDrag(rig.target(Kind::DeviceParameter));
  rig.controls.drag(20.0, 200.0, false);
  rig.controls.endDrag();
  CHECK(rig.stored(Kind::DeviceParameter) == Approx(0.6));
}

TEST_CASE("setting an automated value to the one stored overrides without a "
          "step",
          "[ui][automation][mixer]") {
  Rig rig;
  const QString before = rig.shell.document()->undoText();
  SECTION("typed") {
    CHECK(rig.controls.setText(rig.target(Kind::Volume), "0"));
  }
  SECTION("reset") { rig.controls.reset(rig.target(Kind::Volume)); }
  CHECK(rig.state(Kind::Volume) == State::Overridden);
  CHECK(rig.reading(Kind::Volume).text == "0.0 dB");
  CHECK(rig.shell.document()->undoText() == before);
  // Once it is overridden there is nothing left to do.
  rig.controls.reset(rig.target(Kind::Volume));
  CHECK(rig.shell.document()->undoText() == before);
  rig.controls.reenable(rig.target(Kind::Volume));
  CHECK(rig.state(Kind::Volume) == State::Automated);
}

TEST_CASE("a drag that is held still or cancelled leaves the automation on",
          "[ui][automation][mixer]") {
  Rig rig;
  const auto at = rig.target(Kind::Volume);
  const QString before = rig.shell.document()->undoText();
  SECTION("a press that does not move") {
    rig.controls.beginDrag(at);
    rig.controls.drag(0.0, 200.0, false);
    rig.controls.endDrag();
  }
  SECTION("a drag that moved") {
    rig.controls.beginDrag(at);
    rig.controls.drag(-20.0, 200.0, false);
    CHECK(rig.state(Kind::Volume) == State::Overridden);
    REQUIRE(rig.shell.run("edit.cancelDrag"));
  }
  SECTION("a drag that met the stored value first") {
    rig.controls.beginDrag(at);
    // From -6 dB to 0 dB, which is stored.
    const auto now = rig.reading(Kind::Volume);
    const double top = std::pow(10.0, -6.0 / 60.0);
    rig.controls.drag((top - now.position) * 200.0, 200.0, false);
    CHECK(rig.state(Kind::Volume) == State::Overridden);
    CHECK(rig.track().mixer.volumeDb == 0.0);
    // So little further that it is the same value still.
    rig.controls.drag(((top - now.position) * 200.0) + 0.01, 200.0, false);
    CHECK(rig.track().mixer.volumeDb == 0.0);
    rig.controls.drag(-20.0, 200.0, false);
    CHECK(rig.track().mixer.volumeDb < 0.0);
    rig.controls.cancelDrag();
  }
  CHECK(rig.track().mixer.volumeDb == 0.0);
  CHECK(rig.state(Kind::Volume) == State::Automated);
  CHECK(rig.playback.suspended.empty());
  CHECK(rig.shell.document()->undoText() == before);
}

TEST_CASE("the keyboard commands of the selected track override too, mute "
          "does not",
          "[ui][automation][mixer]") {
  Rig rig;
  rig.shell.selection()->select(rig.track().id);
  REQUIRE(rig.shell.run("track.mute"));
  REQUIRE(rig.shell.run("track.solo"));
  CHECK(rig.automation.overriddenCount() == 0);
  REQUIRE(rig.shell.run("track.volumeUp"));
  CHECK(rig.track().mixer.volumeDb == -5.0);
  CHECK(rig.state(Kind::Volume) == State::Overridden);
  REQUIRE(rig.shell.run("track.panLeft"));
  CHECK(rig.track().mixer.pan == Approx(-0.55));
  CHECK(rig.automation.overriddenCount() == 2);
  // Every one of them comes back with the one command.
  REQUIRE(rig.shell.run("automation.reenableAll"));
  CHECK(rig.state(Kind::Volume) == State::Automated);
}

TEST_CASE("the text of a plugin's automated value is read again while it moves",
          "[ui][automation][devices]") {
  Rig rig;
  ui::ParameterControl control;
  control.setKind(ui::ParameterControl::Kind::DeviceParameter);
  control.setDevice(ui::idText(rig.device));
  control.setParameter("mix");
  control.setShell(&rig.shell);
  const auto playedText = [&](double value) {
    rig.playback.parameters[rig.device].front().value = value;
  };
  playedText(0.75);
  rig.playAt(3);
  rig.shell.pollEngine(0.1);
  CHECK(control.text() == "75 %");
  CHECK(control.position() == Approx(0.75));
  // Twice after the last move, then no more.
  playedText(0.8);
  rig.shell.pollEngine(0.1);
  CHECK(control.text() == "80 %");
  playedText(0.9);
  rig.shell.pollEngine(0.1);
  CHECK(control.text() == "80 %");
  // An override is seen at once.
  rig.controls.setText(rig.target(Kind::DeviceParameter), "10");
  CHECK(control.text() == "10 %");
  CHECK(control.overridden());
  rig.playAt(4);
  rig.shell.pollEngine(0.1);
  CHECK(control.text() == "10 %");
}

TEST_CASE("the selected points of a lane and the selected track do not get in "
          "each other's way",
          "[ui][automation][lanes]") {
  Rig rig;
  ui::ArrangementController &arrangement = *rig.shell.arrangement();
  arrangement.setViewport({800.0, 600.0});
  rig.shell.workspace()->setFocusedPane(ui::Workspace::Pane::Arrangement);
  rig.shell.pressTrack(ui::idText(rig.track(1).id), 1);
  arrangement.lanes()->toggle(0);
  arrangement.lanes()->selectAll();
  REQUIRE(arrangement.lanes()->selectedCount() == 8);
  // The points' track is the selected one, for the keys that change it.
  CHECK(rig.shell.selection()->track() == rig.track().id);

  // Delete takes the points and leaves the track and its devices.
  REQUIRE(rig.shell.run("edit.delete"));
  CHECK(rig.track().automation.empty());
  CHECK(rig.project().tracks.size() == 2);
  CHECK(rig.track().devices.size() == 1);
  REQUIRE(rig.shell.run("edit.undo"));
  REQUIRE(rig.track().automation.size() == 4);

  // The arrows move them, and nothing else.
  arrangement.lanes()->selectAll();
  REQUIRE(rig.shell.run("edit.moveLater"));
  CHECK(rig.track().automation.front().points.front().time > beat(0));
  CHECK(rig.shell.selection()->track() == rig.track().id);
  REQUIRE(rig.shell.run("edit.undo"));

  // Another track selected at its header: Delete has nothing to take.
  arrangement.lanes()->selectAll();
  rig.shell.pressTrack(ui::idText(rig.track(1).id), 1);
  CHECK(arrangement.lanes()->selectedCount() == 0);
  CHECK(!rig.shell.commands()->isEnabled("edit.delete"));
  // And a selection that goes leaves the track selected.
  CHECK(rig.shell.selection()->track() == rig.track(1).id);
}

TEST_CASE("a header of the arrangement knows its track and what is wrong "
          "with it",
          "[ui][automation][lanes]") {
  Rig rig;
  rig.shell.arrangement()->setViewport({800.0, 600.0});
  const auto &headers = *rig.shell.arrangement()->trackHeaders();
  REQUIRE(headers.count() == 2);
  const auto shown = [&](int row, int role) {
    return headers.data(headers.index(row), role).toString();
  };
  using Headers = ui::ArrangementHeaders;
  CHECK(shown(1, Headers::TrackIdRole) == ui::idText(rig.track(1).id));
  CHECK(shown(0, Headers::ProblemRole).isEmpty());
  CHECK(shown(1, Headers::ProblemRole) == "No instrument");
  rig.run(model::RemoveDevice{rig.device});
  CHECK(shown(0, Headers::ProblemRole) == "No instrument");
}

TEST_CASE("a track that a session clip has taken over holds its automated "
          "values until it is given back",
          "[ui][automation][session]") {
  Rig rig;
  const auto takeOver = [&rig](bool taken) {
    auto &shown = rig.playback.sessionShown;
    shown.tracks = {
        {.track = rig.track().id, .suspended = taken, .slots = {}},
        {.track = rig.track(1).id, .suspended = false, .slots = {}},
    };
    shown.anySuspended = taken;
  };
  const auto heldValues = [&rig] {
    std::vector<double> values;
    values.reserve(rig.playback.held.size());
    for (const auto &held : rig.playback.held) {
      values.push_back(held.value);
    }
    return values;
  };
  CHECK(rig.playback.held.empty());
  takeOver(true);
  rig.playAt(3);
  // Seen with the playhead at beat 3: there they stay.
  CHECK(heldValues() == std::vector{-9.0, -0.25, -12.5, 0.75});
  rig.playAt(4);
  CHECK(rig.reading(Kind::Volume).value == Approx(-9.0));
  CHECK(rig.state(Kind::Volume) == State::Automated);

  // A hand on a control goes before it, and re-enabling comes back to it.
  rig.controls.step(rig.target(Kind::Volume), 1, false);
  CHECK(rig.track().mixer.volumeDb == -8.0);
  CHECK(rig.reading(Kind::Volume).value == -8.0);
  rig.controls.reenable(rig.target(Kind::Volume));
  CHECK(rig.reading(Kind::Volume).value == Approx(-9.0));

  // Editing the envelope meanwhile moves nothing; one that goes is let go.
  const model::EnvelopeId pan = rig.track().automation.at(1).id;
  rig.run(model::SetEnvelopePoints{
      .envelope = pan,
      .points = {{.time = beat(0), .value = 1.0}},
  });
  CHECK(rig.reading(Kind::Pan).value == Approx(-0.25));
  rig.run(model::RemoveEnvelope{pan});
  CHECK(heldValues() == std::vector{-9.0, -12.5, 0.75});

  // An envelope made meanwhile is held from where it is.
  rig.automate(rig.target(Kind::Pan), 0.0, 1.0);
  CHECK(rig.reading(Kind::Pan).value == Approx(1.0));
  rig.playAt(2);
  CHECK(rig.reading(Kind::Pan).value == Approx(1.0));

  takeOver(false);
  rig.playAt(1);
  CHECK(rig.playback.held.empty());
  CHECK(rig.reading(Kind::Volume).value == Approx(-3.0));

  // Another project starts with nothing held.
  takeOver(true);
  rig.playAt(2);
  REQUIRE(!rig.playback.held.empty());
  rig.playback.sessionShown = {};
  rig.shell.document()->requestNew();
  rig.shell.document()->prompt()->answer(1);
  CHECK(rig.project().tracks.empty());
  CHECK(rig.playback.held.empty());
}
