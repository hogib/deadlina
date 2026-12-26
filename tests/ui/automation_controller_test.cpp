// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which parameters follow their automation and which were taken over by hand
// (docs/design/06-arrangement-workflow.md, "Automation", rule 4), without a
// window.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lina/model/command.hpp"
#include "lina/ui/automation_controller.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/testing/fake_playback.hpp"
#include "lina/ui/testing/headless.hpp"
#include "lina/ui/transport_controller.hpp"
#include "support/builders.hpp"

#include <QSignalSpy>

#include <algorithm>
#include <chrono>
#include <vector>

namespace model = lina::model;
namespace ui = lina::ui;
using Catch::Approx;
using model::testing::beat;
using State = ui::AutomationController::State;

namespace {

const model::AutomationTarget volume =
    model::MixerTarget{model::MixerParameter::Volume};
const model::AutomationTarget pan =
    model::MixerTarget{model::MixerParameter::Pan};

lina::engine::DeviceParameter parameter(std::string id, std::string name,
                                        int steps = 0,
                                        bool automatable = true) {
  lina::engine::DeviceParameter made;
  made.id = std::move(id);
  made.name = std::move(name);
  made.steps = steps;
  made.automatable = automatable;
  return made;
}

/// A MIDI track with a device and a return track, with the volume, the send
/// and the device's cutoff automated: each at the value the document stores
/// at beat 0 and elsewhere at beat 4.
struct Rig {
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  ui::DocumentController document{playback, files, "LINA test"};
  ui::TransportController transport{document, playback};
  ui::AutomationController automation{document, transport, playback};
  model::TrackId track{addBass()};
  model::TrackId reverb{addReverb()};
  model::DeviceId device{addSynth()};
  model::EnvelopeId volumeEnvelope;

  Rig() {
    playback.parameters[device] = {
        parameter("cutoff", "Cutoff"),
        parameter("mode", "Mode", 3),
        parameter("meter", "Meter", 0, false),
    };
    playback.parameters[device].at(1).choices = {0.0, 0.2, 1.0};
    volumeEnvelope = automate(volume, 0.0, -10.0);
  }

  model::TrackId addBass() {
    run(model::AddTrack{
        .kind = model::TrackKind::Midi,
        .name = "Bass",
        .index = 0,
    });
    return project().tracks.front().id;
  }
  model::TrackId addReverb() {
    run(model::AddTrack{
        .kind = model::TrackKind::Return,
        .name = "Reverb",
        .index = 0,
    });
    return project().returns.front().id;
  }
  model::DeviceId addSynth() {
    model::Device synth;
    synth.plugin.name = "Synth";
    synth.plugin.identifier = "synth";
    run(model::AddDevice{.track = track, .device = synth, .index = 0});
    return trackNow().devices.front().id;
  }

  [[nodiscard]] const model::Project &project() const {
    return document.project();
  }
  [[nodiscard]] const model::Track &trackNow() const {
    return *model::findTrack(project(), track);
  }
  [[nodiscard]] model::AutomationTarget deviceTarget(std::string id) const {
    return model::DeviceParameterTarget{
        .device = device,
        .parameter = std::move(id),
    };
  }

  void run(const model::Command &command) {
    REQUIRE(document.perform("edit", command));
  }

  model::EnvelopeId automate(const model::AutomationTarget &target,
                             double first, double second) {
    model::Envelope envelope;
    envelope.target = target;
    envelope.points = {
        {.time = beat(0), .value = first},
        {.time = beat(4), .value = second},
    };
    run(model::AddEnvelope{.track = track, .envelope = envelope});
    return std::ranges::find(trackNow().automation, target,
                             &model::Envelope::target)
        ->id;
  }

  void setVolume(double value) {
    run(model::SetTrackProperty{
        .track = track,
        .property = model::VolumeValue{value},
    });
  }
};

} // namespace

TEST_CASE("a control moved by hand keeps its value until it is re-enabled",
          "[ui][automation]") {
  Rig rig;
  const QSignalSpy overrides(&rig.automation,
                             &ui::AutomationController::overridesChanged);
  CHECK(rig.automation.state(rig.track, volume) == State::Automated);
  CHECK(rig.automation.state(rig.track, pan) == State::None);
  CHECK(rig.playback.suspended.empty());

  rig.setVolume(-3.0);
  CHECK(rig.automation.state(rig.track, volume) == State::Overridden);
  CHECK(rig.automation.isOverridden(rig.volumeEnvelope));
  CHECK(rig.automation.overriddenCount() == 1);
  CHECK(rig.playback.suspended == std::vector{rig.volumeEnvelope});
  CHECK(rig.automation.valueNow(rig.track, volume) == -3.0);

  rig.automation.reenable(rig.track, volume);
  CHECK(rig.automation.state(rig.track, volume) == State::Automated);
  CHECK(rig.playback.suspended.empty());
  CHECK(rig.automation.valueNow(rig.track, volume) == 0.0);
  // The value set by hand stays stored; the next one overrides again.
  CHECK(rig.trackNow().mixer.volumeDb == -3.0);
  rig.setVolume(-4.0);
  CHECK(rig.automation.state(rig.track, volume) == State::Overridden);
  CHECK(overrides.count() == 3);
}

TEST_CASE("undoing the move of a control gives it back to its automation",
          "[ui][automation]") {
  Rig rig;
  rig.setVolume(-3.0);
  rig.document.undo();
  CHECK(rig.automation.state(rig.track, volume) == State::Automated);
  CHECK(rig.playback.suspended.empty());
  rig.document.redo();
  CHECK(rig.automation.state(rig.track, volume) == State::Overridden);
  // Re-enabled at -3 dB: undo goes back to a value from before, which does
  // not take the control over again.
  rig.automation.reenable(rig.track, volume);
  rig.document.undo();
  CHECK(rig.automation.state(rig.track, volume) == State::Automated);
}

TEST_CASE("a drag of a control that is cancelled overrides nothing",
          "[ui][automation]") {
  Rig rig;
  rig.document.beginGesture("Volume");
  rig.document.replaceGesture([&](const model::Project & /*found*/) {
    return std::vector<model::Command>{
        model::SetTrackProperty{
            .track = rig.track,
            .property = model::VolumeValue{-20.0},
        },
    };
  });
  CHECK(rig.automation.state(rig.track, volume) == State::Overridden);
  rig.document.cancelGesture();
  CHECK(rig.automation.state(rig.track, volume) == State::Automated);
  CHECK(rig.playback.suspended.empty());
}

TEST_CASE("each parameter is overridden on its own and all come back together",
          "[ui][automation]") {
  Rig rig;
  const model::AutomationTarget send = model::SendTarget{rig.reverb};
  const model::AutomationTarget cutoff = rig.deviceTarget("cutoff");
  rig.automate(send, model::silenceDb, -10.0);
  rig.automate(cutoff, 0.5, 1.0);
  // The plugin's own first value was never stored.
  CHECK(rig.automation.state(rig.track, cutoff) == State::Automated);
  rig.run(model::SetTrackProperty{
      .track = rig.track,
      .property = model::SendValue{{.target = rig.reverb, .levelDb = -30.0}},
  });
  rig.run(model::SetDeviceProperty{
      .device = rig.device,
      .property =
          model::ParameterSettingValue{
              {.id = "cutoff", .value = 0.25},
          },
  });
  CHECK(rig.automation.state(rig.track, volume) == State::Automated);
  CHECK(rig.automation.state(rig.track, send) == State::Overridden);
  CHECK(rig.automation.state(rig.track, cutoff) == State::Overridden);
  CHECK(rig.automation.valueNow(rig.track, cutoff) == 0.25);
  CHECK(rig.playback.suspended.size() == 2);

  rig.automation.reenableAll();
  CHECK(rig.automation.overriddenCount() == 0);
  CHECK(rig.playback.suspended.empty());
  CHECK(rig.automation.state(rig.track, send) == State::Automated);
}

TEST_CASE("a control can be taken over where it stands", "[ui][automation]") {
  Rig rig;
  rig.automation.takeOver(rig.track, pan);
  CHECK(rig.automation.overriddenCount() == 0);
  rig.automation.takeOver(rig.track, volume);
  CHECK(rig.automation.state(rig.track, volume) == State::Overridden);
  rig.automation.reenable(rig.track, volume);
  CHECK(rig.automation.state(rig.track, volume) == State::Automated);
}

TEST_CASE("an override goes with its envelope and its project",
          "[ui][automation]") {
  Rig rig;
  rig.setVolume(-3.0);
  rig.run(model::RemoveEnvelope{rig.volumeEnvelope});
  CHECK(rig.automation.state(rig.track, volume) == State::None);
  CHECK(rig.playback.suspended.empty());
  CHECK(rig.automation.valueNow(rig.track, volume) == -3.0);
  // Taken back, everything is as before the removal.
  rig.document.undo();
  CHECK(rig.automation.state(rig.track, volume) == State::Overridden);
  rig.automation.reenableAll();

  rig.setVolume(-5.0);
  const QSignalSpy overrides(&rig.automation,
                             &ui::AutomationController::overridesChanged);
  rig.document.requestNew();
  rig.document.prompt()->answer(1);
  CHECK(rig.automation.overriddenCount() == 0);
  CHECK(overrides.count() == 1);
  CHECK(rig.automation.state(rig.track, volume) == State::None);
  CHECK_FALSE(rig.automation.valueNow(rig.track, volume));
}

TEST_CASE("editing points or anything else overrides nothing",
          "[ui][automation]") {
  Rig rig;
  rig.run(model::SetEnvelopePoints{
      .envelope = rig.volumeEnvelope,
      .points = {{.time = beat(1), .value = -40.0}},
  });
  rig.run(model::SetTrackProperty{
      .track = rig.track,
      .property = model::PanValue{0.5},
  });
  rig.run(model::SetTrackProperty{
      .track = rig.track,
      .property = model::NameValue{"Low"},
  });
  CHECK(rig.automation.state(rig.track, volume) == State::Automated);
  CHECK(rig.playback.suspended.empty());
}

TEST_CASE("a control shows its envelope's value at the playhead",
          "[ui][automation]") {
  Rig rig;
  rig.transport.setStartMarker(beat(2));
  // Stop, when stopped, takes the playhead there.
  CHECK(rig.automation.valueNow(rig.track, volume) == 0.0);
  rig.transport.stop();
  CHECK(rig.automation.valueNow(rig.track, volume).value_or(9.0) ==
        Approx(-5.0));
  rig.automate(rig.deviceTarget("mode"), 0.0, 1.0);
  CHECK(rig.automation.valueNow(rig.track, rig.deviceTarget("mode")) == 0.0);
}

TEST_CASE("an envelope has a value at every time", "[ui][automation]") {
  const std::vector<model::AutomationPoint> points{
      {.time = beat(2), .value = 0.0},
      {.time = beat(4), .value = 1.0},
      {.time = beat(4), .value = 0.5},
      {.time = beat(6), .value = 0.25},
  };
  CHECK(ui::envelopeValue(points, beat(0), false) == 0.0);
  CHECK(ui::envelopeValue(points, beat(3), false) == Approx(0.5));
  CHECK(ui::envelopeValue(points, beat(4), false) == 0.5);
  CHECK(ui::envelopeValue(points, beat(5), false) == Approx(0.375));
  CHECK(ui::envelopeValue(points, beat(9), false) == 0.25);
  CHECK(ui::envelopeValue(points, beat(3), true) == 0.0);
  CHECK(ui::envelopeValue(points, beat(5), true) == 0.5);
}

TEST_CASE("a track offers its mixer, its sends and what its plugins list",
          "[ui][automation]") {
  const Rig rig;
  const auto offered =
      ui::automatableParameters(rig.project(), rig.trackNow(), rig.playback);
  QStringList names;
  for (const auto &each : offered) {
    names.append(each.name);
  }
  CHECK(names == QStringList{"Volume", "Pan", "Send to Reverb", "Synth: Cutoff",
                             "Synth: Mode"});
  CHECK(offered.at(4).steps == 3);
  CHECK(offered.at(4).choices == std::vector{0.0, 0.2, 1.0});
  CHECK(offered.at(3).choices.empty());
  CHECK(offered.at(2).high == model::maxSendDb);
  // The master has no pan and no sends.
  CHECK(ui::automatableParameters(rig.project(), rig.project().master,
                                  rig.playback)
            .size() == 1);
  // Of a plugin that is missing, the identifier is all there is.
  const auto unknown = ui::describeParameter(
      rig.project(), rig.trackNow(), rig.deviceTarget("gone"), rig.playback);
  CHECK(unknown.name == "Synth: gone");
  CHECK(unknown.steps == 0);
}

TEST_CASE("values are written the way musicians read them",
          "[ui][automation]") {
  const Rig rig;
  const auto offered =
      ui::automatableParameters(rig.project(), rig.trackNow(), rig.playback);
  CHECK(ui::formatValue(offered.at(0), -6.04) == "-6.0 dB");
  CHECK(ui::formatValue(offered.at(0), model::silenceDb) == "-∞ dB");
  CHECK(ui::formatValue(offered.at(1), 0.0) == "C");
  CHECK(ui::formatValue(offered.at(1), -0.3) == "L 30");
  CHECK(ui::formatValue(offered.at(1), 1.0) == "R 100");
  CHECK(ui::formatValue(offered.at(3), 0.45) == "45 %");
  CHECK(ui::formatValue(offered.at(4), 0.5) == "2 of 3");
  // By place among the values themselves, where a plugin names them.
  ui::AutomatableParameter named = offered.at(4);
  named.choices = {0.0, 0.1, 0.2, 1.0};
  CHECK(ui::formatValue(named, 0.1) == "2 of 4");
  CHECK(ui::formatValue(named, 0.95) == "4 of 4");
  // By even steps where it does not.
  named.choices.clear();
  named.steps = 5;
  CHECK(ui::formatValue(named, 0.0) == "1 of 5");
  CHECK(ui::formatValue(named, 0.7) == "4 of 5");
  CHECK(ui::formatValue(named, 1.0) == "5 of 5");
}

TEST_CASE("what is not there has no value and nothing to re-enable",
          "[ui][automation]") {
  Rig rig;
  const model::Track &track = rig.trackNow();
  const model::DeviceId gone{99'999};
  CHECK_FALSE(ui::storedValue(track, model::SendTarget{model::TrackId{99}}));
  CHECK_FALSE(ui::storedValue(
      track, model::DeviceParameterTarget{.device = gone, .parameter = "x"}));
  CHECK_FALSE(rig.automation.valueNow(model::TrackId{99}, volume));
  const QSignalSpy changed(&rig.automation, &ui::AutomationController::changed);
  rig.automation.reenable(rig.track, volume);
  rig.automation.reenable(rig.track, pan);
  rig.automation.reenable(model::TrackId{99}, volume);
  rig.automation.reenableAll();
  CHECK(changed.count() == 0);
}

TEST_CASE("an envelope without points automates nothing", "[ui][automation]") {
  Rig rig;
  rig.run(model::SetEnvelopePoints{
      .envelope = rig.volumeEnvelope,
      .points = {},
  });
  CHECK(rig.automation.state(rig.track, volume) == State::None);
  rig.run(model::SetTrackProperty{
      .track = rig.track,
      .property = model::VolumeValue{-3.0},
  });
  CHECK(rig.automation.overriddenCount() == 0);
  CHECK(rig.automation.valueNow(rig.track, volume) == -3.0);
}

TEST_CASE("a parameter its plugin does not list is automated as a continuous "
          "one",
          "[ui][automation]") {
  Rig rig;
  const model::AutomationTarget unlisted = rig.deviceTarget("gone");
  rig.automate(unlisted, 0.0, 1.0);
  rig.transport.setStartMarker(beat(1));
  rig.transport.stop();
  CHECK(rig.automation.valueNow(rig.track, unlisted).value_or(9.0) ==
        Approx(0.25));
  const auto shown = ui::describeParameter(rig.project(), rig.trackNow(),
                                           unlisted, rig.playback);
  CHECK(shown.name == "Synth: gone");
}

TEST_CASE("the level of a send is written in decibels", "[ui][automation]") {
  const Rig rig;
  const auto parameters =
      ui::automatableParameters(rig.project(), rig.trackNow(), rig.playback);
  const auto send = std::ranges::find_if(parameters, [](const auto &each) {
    return std::holds_alternative<model::SendTarget>(each.target);
  });
  REQUIRE(send != parameters.end());
  CHECK(ui::formatValue(*send, -6.0) == "-6.0 dB");
}

TEST_CASE("a control moved to a value it was once re-enabled with is "
          "overridden all the same",
          "[ui][automation]") {
  Rig rig;
  rig.setVolume(-6.0);
  CHECK(rig.automation.isOverridden(rig.volumeEnvelope));
  rig.automation.reenableAll();
  CHECK_FALSE(rig.automation.isOverridden(rig.volumeEnvelope));
  rig.setVolume(0.0);
  CHECK(rig.automation.isOverridden(rig.volumeEnvelope));
  rig.automation.reenable(rig.track, volume);
  rig.setVolume(-6.0);
  CHECK(rig.automation.isOverridden(rig.volumeEnvelope));
}

TEST_CASE("an override comes and goes with the step that made it",
          "[ui][automation]") {
  Rig rig;
  const auto overridden = [&rig] {
    return rig.automation.isOverridden(rig.volumeEnvelope);
  };
  const auto addTrack = [&rig] {
    rig.run(model::AddTrack{
        .kind = model::TrackKind::Audio,
        .name = "other",
        .index = 1,
    });
  };
  SECTION("with steps between that have nothing to do with it") {
    rig.setVolume(-6.0);
    addTrack();
    rig.document.undo();
    CHECK(overridden());
    rig.document.redo();
    CHECK(overridden());
    rig.document.undo();
    rig.document.undo();
    CHECK_FALSE(overridden());
    rig.document.redo();
    CHECK(overridden());
  }
  SECTION("two steps, taken back one by one") {
    rig.setVolume(-6.0);
    rig.setVolume(-7.0);
    rig.document.undo();
    CHECK(overridden());
    rig.document.undo();
    CHECK_FALSE(overridden());
    rig.document.redo();
    rig.document.redo();
    CHECK(overridden());
  }
  SECTION("undo never overrides what was re-enabled") {
    rig.setVolume(-6.0);
    rig.automation.reenableAll();
    addTrack();
    rig.setVolume(-7.0);
    rig.document.undo();
    CHECK_FALSE(overridden());
    rig.document.undo();
    CHECK_FALSE(overridden());
    rig.document.undo();
    CHECK_FALSE(overridden());
    rig.document.redo();
    CHECK(overridden());
  }
  SECTION("a gesture counts from where it began") {
    REQUIRE(rig.document.beginGesture("Volume"));
    const auto drag = [&rig](double value) {
      REQUIRE(rig.document.replaceGesture([&](const model::Project &) {
        return std::vector<model::Command>{model::SetTrackProperty{
            .track = rig.track,
            .property = model::VolumeValue{value},
        }};
      }));
    };
    drag(-3.0);
    drag(-4.0);
    CHECK(overridden());
    drag(0.0);
    CHECK_FALSE(overridden());
    drag(-5.0);
    SECTION("and is given up as one") {
      rig.document.cancelGesture();
      CHECK_FALSE(overridden());
    }
    SECTION("and undone as one") {
      rig.document.endGesture();
      CHECK(overridden());
      rig.document.undo();
      CHECK_FALSE(overridden());
    }
  }
  SECTION("applied bit by bit, back to the old value, it was still moved") {
    REQUIRE(rig.document.beginGesture("Volume"));
    for (const double value : {-3.0, 0.0}) {
      REQUIRE(rig.document.applyInGesture(model::SetTrackProperty{
          .track = rig.track,
          .property = model::VolumeValue{value},
      }));
    }
    rig.document.endGesture();
    CHECK(overridden());
  }
}

TEST_CASE("a removed device comes back with the overrides it had",
          "[ui][automation]") {
  Rig rig;
  const model::AutomationTarget cutoff = rig.deviceTarget("cutoff");
  const model::EnvelopeId envelope = rig.automate(cutoff, 0.0, 1.0);
  const auto setCutoff = [&rig](double value) {
    rig.run(model::SetDeviceProperty{
        .device = rig.device,
        .property =
            model::ParameterSettingValue{{.id = "cutoff", .value = value}},
    });
  };
  setCutoff(0.5);
  rig.run(model::RemoveDevice{rig.device});
  CHECK(rig.automation.overriddenCount() == 0);
  rig.document.undo();
  CHECK(rig.automation.isOverridden(envelope));
  rig.document.undo();
  CHECK_FALSE(rig.automation.isOverridden(envelope));
  rig.document.redo();
  CHECK(rig.automation.isOverridden(envelope));

  // An envelope made after another's making was undone starts afresh, though
  // it may have the same identity.
  rig.document.undo();
  rig.automation.takeOver(rig.track, cutoff);
  rig.document.undo();
  CHECK(rig.automation.state(rig.track, cutoff) == State::None);
  rig.automate(cutoff, 0.0, 1.0);
  CHECK(rig.automation.state(rig.track, cutoff) == State::Automated);
}

TEST_CASE("a parameter moved in its plugin's own editor is overridden at "
          "once, and stored as one step",
          "[ui][automation][plugins]") {
  Rig rig;
  const model::AutomationTarget cutoff = rig.deviceTarget("cutoff");
  const model::EnvelopeId envelope = rig.automate(cutoff, 0.0, 1.0);
  // The first is not the project's; nobody stores or automates "mode".
  rig.playback.touched = {
      {.device = model::DeviceId{9'999}, .parameter = "cutoff"},
      {.device = rig.device, .parameter = "cutoff"},
      {.device = rig.device, .parameter = "mode"},
  };
  rig.playback.changedStates = {{.device = rig.device, .reports = 1}};
  rig.document.pollPluginStates(std::chrono::seconds(0));
  CHECK(rig.automation.isOverridden(envelope));
  CHECK(rig.playback.suspended == std::vector{envelope});
  CHECK(rig.trackNow().devices.front().parameters.empty());

  rig.playback.parameters[rig.device].front().value = 0.7;
  rig.document.pollPluginStates(std::chrono::seconds(1));
  CHECK(rig.document.undoText() == "Undo Change Synth");
  CHECK(rig.trackNow().devices.front().parameters ==
        std::vector{model::ParameterValue{.id = "cutoff", .value = 0.7}});
  CHECK(rig.automation.isOverridden(envelope));
  rig.document.undo();
  CHECK_FALSE(rig.automation.isOverridden(envelope));
  rig.document.redo();
  CHECK(rig.automation.isOverridden(envelope));
}

TEST_CASE("a value a save writes down overrides nothing",
          "[ui][automation][plugins]") {
  const auto scratch = lina::ui::testing::enterHeadless("ui-automation-save");
  Rig rig;
  const model::EnvelopeId envelope =
      rig.automate(rig.deviceTarget("cutoff"), 0.0, 1.0);
  rig.playback.states[rig.device] = "state";
  rig.playback.parameters[rig.device].front().restValue = 0.3;
  REQUIRE(rig.document.saveAsFolder(scratch / "Song"));
  CHECK(rig.trackNow().devices.front().parameters ==
        std::vector{model::ParameterValue{.id = "cutoff", .value = 0.3}});
  CHECK_FALSE(rig.automation.isOverridden(envelope));
}

TEST_CASE("a stored value follows the plugin's own editor without automation "
          "too",
          "[ui][automation][plugins]") {
  Rig rig;
  rig.run(model::SetDeviceProperty{
      .device = rig.device,
      .property = model::ParameterSettingValue{{.id = "mode", .value = 0.5}},
  });
  rig.playback.parameters[rig.device].at(1).value = 1.0;
  rig.playback.touched = {{.device = rig.device, .parameter = "mode"}};
  rig.playback.changedStates = {{.device = rig.device, .reports = 1}};
  rig.document.pollPluginStates(std::chrono::seconds(0));
  rig.document.pollPluginStates(std::chrono::seconds(1));
  CHECK(rig.trackNow().devices.front().parameters ==
        std::vector{model::ParameterValue{.id = "mode", .value = 1.0}});
  CHECK(rig.automation.overriddenCount() == 0);
}
