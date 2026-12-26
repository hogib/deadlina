// SPDX-License-Identifier: GPL-3.0-or-later
//
// Automated parameters of hosted plugins (docs/design/06, "Automation"; 15,
// "Parameters and automation"), with LINA's own VST3 and LV2 test plugins.
// The LV2 tone writes 0.5 on every frame; the gains multiply by 2 v, so the
// output is v, the value the plugin was given, frame by frame.
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "lina/engine/internal/hosted_plugins.hpp"
#include "lina/engine/internal/tracktion_access.hpp"
#include "lina/engine/plugin_scanner.hpp"
#include "plugin_fixture.hpp"
#include "projection_fixture.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using namespace lina::engine;
using namespace lina::engine::testing;
using namespace lina::model;

constexpr double rate = 48'000.0;
/// A 1/16 note is 6,000 frames at 120 beats a minute.
constexpr TickPosition sixteenth{3'780};
constexpr std::size_t point = 6'000;

struct HostedAutomationFixture : ProjectionFixture {
  explicit HostedAutomationFixture(std::string_view name)
      : ProjectionFixture(name) {
    const auto plugins = scratch / "plugins";
    catalog = PluginScanner(
                  testScannerConfig(
                      plugins,
                      copyTestPlugins(plugins, {vst3Gain, vst3Late, lv2Test})))
                  .scan({});
    REQUIRE(catalog.plugins.size() == 4);
    engine.setPluginCatalog(catalog);
    track = addTrack(TrackKind::Midi);
    tone = addDevice(track, device("LINA test tone"));
  }

  [[nodiscard]] Device device(std::string_view name,
                              std::vector<ParameterValue> values = {}) const {
    const auto found =
        std::ranges::find(catalog.plugins, name, [](const PluginInfo &info) {
          return info.descriptor.name;
        });
    REQUIRE(found != catalog.plugins.end());
    Device device;
    device.role = found->role;
    device.plugin = found->descriptor;
    device.parameters = std::move(values);
    return device;
  }

  EnvelopeId automate(DeviceId device, std::string parameter,
                      std::vector<AutomationPoint> points) {
    return add<ObjectKind::Envelope>(AddEnvelope{
        .track = track,
        .envelope =
            {
                .id = {},
                .target =
                    DeviceParameterTarget{
                        .device = device,
                        .parameter = std::move(parameter),
                    },
                .points = std::move(points),
            },
    });
  }

  using ProjectionFixture::set;
  void set(DeviceId on, const std::string &parameter, double value) {
    edit(SetDeviceProperty{
        .device = on,
        .property = ParameterSettingValue{{.id = parameter, .value = value}},
    });
  }

  /// What plays now, block after block: the last sample of 2,048 frames.
  float played() { return engine.process(2'048).channels.at(0).back(); }

  juce::AudioProcessorParameter &parameterOf(DeviceId on) {
    const auto &devices =
        internal::TracktionAccess::projection(engine).devices();
    auto *external =
        dynamic_cast<tracktion::ExternalPlugin *>(devices.at(on).plugin.get());
    REQUIRE(external != nullptr);
    REQUIRE(external->getAudioPluginInstance() != nullptr);
    return *external->getAudioPluginInstance()->getParameters().getFirst();
  }

  std::vector<float> render(std::int64_t frames, int blockSize = 512) {
    return engine
        .renderOffline({
            .format = {.sampleRate = rate, .blockSize = blockSize},
            .startFrame = 0,
            .frameCount = frames,
        })
        .channels.at(0);
  }

  PluginCatalog catalog;
  TrackId track;
  DeviceId tone;
};

bool near(float value, float wanted) {
  return std::abs(value - wanted) < 1e-6F;
}

/// Opens "windows" that show nothing.
class BlankEditorHost final : public internal::EditorHost {
public:
  std::unique_ptr<internal::EditorWindow>
  open(juce::AudioProcessor & /*processor*/, const std::string & /*title*/,
       std::function<void()> /*closed*/) override {
    return std::make_unique<Window>();
  }

private:
  class Window final : public internal::EditorWindow {
  public:
    void retitle(const std::string & /*title*/) override {}
    void raise() override {}
  };
};

/// What a gain moving from 0 at frame 0 to 1 at `point` gives: a new value
/// on every multiple of 64 frames.
float stair(std::size_t frame) {
  return frame >= point ? 1.0F
                        : static_cast<float>(frame - (frame % 64)) /
                              static_cast<float>(point);
}

} // namespace

TEST_CASE("hosted parameters follow their envelopes in every block size") {
  for (const auto &[name, parameter] :
       {std::pair{"LINA test VST3 gain", "1"}, {"LINA test gain", "gain"}}) {
    CAPTURE(name);
    HostedAutomationFixture fixture("hosted-automation-moves");
    const DeviceId gain =
        fixture.addDevice(fixture.track, fixture.device(name));
    fixture.automate(
        gain, parameter,
        {{.time = {0}, .value = 0.0}, {.time = sixteenth, .value = 1.0}});
    for (const int block : {512, 100, 4'096}) {
      CAPTURE(block);
      const auto samples = fixture.render(8'192, block);
      float worst = 0.0F;
      for (std::size_t frame = 0; frame < samples.size(); ++frame) {
        worst = std::max(worst, std::abs(samples.at(frame) - stair(frame)));
      }
      // Tolerance: single precision.
      CHECK(worst < 1e-6F);
    }
    // Following an envelope is not the plugin changing itself: no undo step
    // comes of it (doc 15, "Plugin state", 2).
    CHECK(fixture.engine.devicesWithChangedState().empty());
    CHECK(fixture.assertions.count() == 0);
  }
}

TEST_CASE("a stepped hosted parameter changes on its point, aligned with the "
          "audio the plugin delays") {
  constexpr std::size_t late = 100;
  HostedAutomationFixture fixture("hosted-automation-steps");
  const DeviceId device =
      fixture.addDevice(fixture.track, fixture.device("LINA test VST3 late"));
  // The mode's three steps close the gain by halves.
  fixture.automate(
      device, "2",
      {{.time = {0}, .value = 0.0}, {.time = sixteenth, .value = 1.0}});
  const auto samples = fixture.render(8'192);
  for (std::size_t frame = 0; frame < samples.size(); ++frame) {
    const float wanted = frame >= late && frame < point + late ? 0.5F : 0.0F;
    if (samples.at(frame) != wanted) {
      FAIL("frame " << frame << " is " << samples.at(frame));
    }
  }
}

TEST_CASE("a hosted parameter goes back to its stored value, or the one it "
          "had, when it stops following an envelope") {
  HostedAutomationFixture fixture("hosted-automation-release");
  const DeviceId stored = fixture.addDevice(
      fixture.track,
      fixture.device("LINA test VST3 gain", {{.id = "1", .value = 0.25}}));
  const DeviceId bare =
      fixture.addDevice(fixture.track, fixture.device("LINA test gain"));
  const EnvelopeId first =
      fixture.automate(stored, "1", {{.time = {0}, .value = 1.0}});
  const EnvelopeId second =
      fixture.automate(bare, "gain", {{.time = {0}, .value = 1.0}});
  // A parameter the plugin does not have is passed over.
  fixture.automate(bare, "gone", {{.time = {0}, .value = 1.0}});
  CHECK(fixture.render(1'000).back() == 2.0F);

  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 256});
  fixture.engine.play();
  CHECK(fixture.engine.process(1'000).channels.at(0).back() == 2.0F);
  fixture.engine.setAutomationSuspended({first, second});
  // 0.5 of the tone, times 2 x 0.25, times the LV2 gain's default of 1.
  CHECK(fixture.engine.process(1'000).channels.at(0).back() == 0.25F);
  // Set by hand while suspended, then followed again.
  fixture.edit(SetDeviceProperty{
      .device = stored,
      .property = ParameterSettingValue{{.id = "1", .value = 0.5}},
  });
  CHECK(fixture.engine.process(1'000).channels.at(0).back() == 0.5F);
  fixture.engine.setAutomationSuspended({});
  // The document's value does not get in the way of the envelope.
  fixture.edit(SetDeviceProperty{
      .device = stored,
      .property = ParameterSettingValue{{.id = "1", .value = 0.125}},
  });
  CHECK(fixture.engine.process(1'000).channels.at(0).back() == 2.0F);
  fixture.edit(RemoveEnvelope{first});
  CHECK(fixture.engine.process(1'000).channels.at(0).back() == 0.25F);
  CHECK(fixture.engine.deviceParameters(stored).front().value == 0.125);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("notes reach a plugin, and the one after it, on their frames though "
          "its block is split") {
  // The late plugin puts out a note's velocity on the note's frame, 100
  // frames later, and gives the note on at once. A mode of 1 closes its gain.
  constexpr std::size_t late = 100;
  const bool followed = GENERATE(false, true);
  const auto played = [followed](bool automated) {
    HostedAutomationFixture fixture("hosted-automation-notes");
    fixture.edit(RemoveDevice{fixture.tone});
    const DeviceId device =
        fixture.addDevice(fixture.track, fixture.device("LINA test VST3 late"));
    if (followed) {
      // Closed, so that it sounds only for the notes that it is given.
      fixture.addDevice(
          fixture.track,
          fixture.device("LINA test VST3 late", {{.id = "2", .value = 1.0}}));
    }
    std::vector<lina::model::Note> notes;
    notes.reserve(90);
    for (std::int64_t index = 0; index < 30; ++index) {
      notes.push_back(lina::model::testing::makeNote(
          static_cast<std::uint8_t>(40 + index), {index * 97}, {61}));
    }
    // More of them, so that some are in the last part of a block.
    for (std::int64_t index = 0; index < 60; ++index) {
      notes.push_back(lina::model::testing::makeNote(
          static_cast<std::uint8_t>(60 + index), {(index * 83) + 11}, {61}));
    }
    fixture.addClip(fixture.track,
                    lina::model::testing::makeMidiClip(
                        {0}, {4 * sixteenth.ticks}, std::move(notes)));
    if (automated) {
      fixture.automate(
          device, "1",
          {{.time = {0}, .value = 0.0}, {.time = sixteenth, .value = 1.0}});
    }
    return fixture.render(8'192, 1'000);
  };
  const auto whole = played(false);
  std::int64_t heard = 0;
  for (float const frame : whole) {
    heard += frame != 0.0F ? 1 : 0;
  }
  CHECK(heard > 60);
  CHECK(whole.at(late) != 0.0F);
  CHECK(played(true) == whole);
}

TEST_CASE("a render in pieces leaves out what devices delay the edit by") {
  HostedAutomationFixture fixture("hosted-automation-pieces");
  const DeviceId device =
      fixture.addDevice(fixture.track, fixture.device("LINA test VST3 late"));
  fixture.automate(
      device, "2",
      {{.time = {0}, .value = 0.0}, {.time = sixteenth, .value = 1.0}});
  const auto render =
      fixture.engine.startRender({.sampleRate = rate, .blockSize = 512}, 0);
  std::vector<float> samples;
  for (int piece = 0; piece < 14; ++piece) {
    const auto audio = render->next(512);
    samples.insert(samples.end(), audio.channels.at(0).begin(),
                   audio.channels.at(0).end());
  }
  // The tone and the automation are heard on their own frames.
  for (std::size_t frame = 0; frame < samples.size(); ++frame) {
    if (samples.at(frame) != (frame < point ? 0.5F : 0.0F)) {
      FAIL("frame " << frame << " is " << samples.at(frame));
    }
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a hosted parameter waits with the music: in a count-in, while "
          "stopped, and through a new graph") {
  HostedAutomationFixture fixture("hosted-automation-waits");
  const DeviceId gain =
      fixture.addDevice(fixture.track, fixture.device("LINA test VST3 gain"));
  fixture.automate(
      gain, "1",
      {{.time = {0}, .value = 0.25}, {.time = sixteenth, .value = 1.0}});
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 512});
  // An armed track is what makes a start count in.
  fixture.engine.setRecordingFolder(fixture.scratch / "recordings");
  const TrackId armed = fixture.addTrack(TrackKind::Audio);
  fixture.set(armed, InputValue{AudioInput{.channel = 0, .stereo = false}});
  fixture.set(armed, MonitoringValue{Monitoring::Off});
  fixture.set(armed, ArmedValue{true});
  fixture.engine.setCountIn(CountIn::Bar1);
  fixture.engine.setArrangementRecord(true);
  fixture.engine.play(0);
  const std::int64_t countIn = fixture.engine.playhead().countIn;
  REQUIRE(countIn == 96'000);
  std::ignore = fixture.engine.process(countIn);
  // A quarter at the start, though a bar has gone by.
  auto played = fixture.engine.process(4'096).channels.at(0);
  CHECK(std::abs(played.front() - 0.25F) < 1e-6F);
  // A track added while playing makes a new graph around the same plugin.
  fixture.addTrack(TrackKind::Audio);
  played = fixture.engine.process(4'096).channels.at(0);
  CHECK(std::abs(played.back() - 1.0F) < 1e-6F);
  fixture.engine.stop();
  std::ignore = fixture.engine.process(1'024);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("plugin state loaded into an automated plugin does not take its "
          "parameter from the envelope") {
  HostedAutomationFixture fixture("hosted-automation-state");
  const DeviceId gain = fixture.addDevice(
      fixture.track,
      fixture.device("LINA test VST3 gain", {{.id = "1", .value = 1.0}}));
  const std::string full =
      fixture.engine.pullDeviceState(gain).value_or(std::string());
  REQUIRE(!full.empty());
  fixture.engine.setStateLoader(
      [&full](const std::string &) -> std::expected<std::string, std::string> {
        return full;
      });
  fixture.automate(gain, "1", {{.time = {0}, .value = 0.25}});
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 512});
  fixture.engine.play(0);
  CHECK(std::abs(fixture.engine.process(2'048).channels.at(0).back() - 0.25F) <
        1e-6F);
  // What the plugin holds now is no longer the state that is loaded.
  std::ignore = fixture.engine.pullDeviceState(gain);
  fixture.edit(SetDeviceProperty{
      .device = gain,
      .property = StateValue{std::string(64, 'b') + ".bin"},
  });
  CHECK(std::abs(fixture.engine.process(2'048).channels.at(0).back() - 0.25F) <
        1e-6F);
}

TEST_CASE("a value set by hand twice before a block runs is the later one") {
  HostedAutomationFixture fixture("hosted-automation-two-sets");
  const DeviceId gain = fixture.addDevice(
      fixture.track,
      fixture.device("LINA test VST3 gain", {{.id = "1", .value = 1.0}}));
  const EnvelopeId envelope =
      fixture.automate(gain, "1", {{.time = {0}, .value = 0.25}});
  const EnvelopeId mode =
      fixture.automate(gain, "2", {{.time = {0}, .value = 0.0}});
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 512});
  fixture.engine.play(0);
  CHECK(near(fixture.played(), 0.25F));
  fixture.set(gain, "1", 0.3);
  fixture.engine.setAutomationSuspended({envelope});
  // The document's value wins over the release still to come, also when
  // another parameter's automation changes in between.
  fixture.engine.setAutomationSuspended({envelope, mode});
  fixture.set(gain, "1", 0.8);
  CHECK(near(fixture.played(), 0.8F));
  CHECK(near(fixture.played(), 0.8F));
  // Automated again before the release was done: the envelope has it.
  fixture.engine.setAutomationSuspended({});
  fixture.engine.setAutomationSuspended({envelope});
  fixture.engine.setAutomationSuspended({});
  CHECK(near(fixture.played(), 0.25F));
}

TEST_CASE("state restored after an override leaves the value set by hand") {
  HostedAutomationFixture fixture("hosted-automation-stale");
  const DeviceId gain = fixture.addDevice(
      fixture.track,
      fixture.device("LINA test VST3 gain", {{.id = "1", .value = 1.0}}));
  const std::string full =
      fixture.engine.pullDeviceState(gain).value_or(std::string());
  fixture.engine.setStateLoader(
      [&full](const std::string &) -> std::expected<std::string, std::string> {
        return full;
      });
  const EnvelopeId envelope =
      fixture.automate(gain, "1", {{.time = {0}, .value = 0.25}});
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 512});
  fixture.engine.play(0);
  CHECK(near(fixture.played(), 0.25F));
  fixture.set(gain, "1", 0.3);
  fixture.engine.setAutomationSuspended({envelope});
  const bool applied = GENERATE(true, false);
  if (applied) {
    CHECK(near(fixture.played(), 0.3F));
  }
  fixture.set(gain, "1", 0.8);
  if (applied) {
    CHECK(near(fixture.played(), 0.8F));
  }
  std::ignore = fixture.engine.pullDeviceState(gain);
  fixture.edit(SetDeviceProperty{
      .device = gain,
      .property = StateValue{std::string(64, 'b') + ".bin"},
  });
  CHECK(near(fixture.played(), 0.8F));
}

TEST_CASE("a parameter without a stored value goes back to that of the state "
          "restored last") {
  HostedAutomationFixture fixture("hosted-automation-state-rest");
  const DeviceId gain =
      fixture.addDevice(fixture.track, fixture.device("LINA test VST3 gain"));
  std::string stored;
  {
    fixture.set(gain, "1", 0.75);
    stored = fixture.engine.pullDeviceState(gain).value_or(std::string());
    fixture.edit(SetDeviceProperty{
        .device = gain,
        .property = ParameterSettingValue{{.id = "1", .value = {}}},
    });
  }
  fixture.engine.setStateLoader(
      [&stored](const std::string &)
          -> std::expected<std::string, std::string> { return stored; });
  const EnvelopeId envelope =
      fixture.automate(gain, "1", {{.time = {0}, .value = 0.25}});
  CHECK(fixture.engine.deviceParameters(gain).front().restValue == 0.75);
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 512});
  fixture.engine.play(0);
  CHECK(near(fixture.played(), 0.25F));
  CHECK(fixture.engine.deviceParameters(gain).front().value == 0.25);
  CHECK(fixture.engine.deviceParameters(gain).front().restValue == 0.75);

  std::ignore = fixture.engine.pullDeviceState(gain);
  const bool pending = GENERATE(true, false);
  if (pending) {
    // The override's release is still to be done when the state comes.
    fixture.engine.setAutomationSuspended({envelope});
  }
  fixture.edit(SetDeviceProperty{
      .device = gain,
      .property = StateValue{std::string(64, 'b') + ".bin"},
  });
  CHECK(near(fixture.played(), pending ? 0.75F : 0.25F));
  fixture.engine.setAutomationSuspended({envelope});
  CHECK(near(fixture.played(), 0.75F));
}

TEST_CASE("state that comes late does not take the values the device stores") {
  HostedAutomationFixture fixture("hosted-late-state");
  const DeviceId gain = fixture.addDevice(
      fixture.track,
      fixture.device("LINA test VST3 gain", {{.id = "1", .value = 1.0}}));
  const std::string full =
      fixture.engine.pullDeviceState(gain).value_or(std::string());
  fixture.set(gain, "1", 0.25);
  std::ignore = fixture.engine.pullDeviceState(gain);
  fixture.edit(SetDeviceProperty{
      .device = gain,
      .property = StateValue{std::string(64, 'b') + ".bin"},
  });
  REQUIRE(fixture.engine.deviceProblems().size() == 1);
  fixture.engine.setStateLoader(
      [&full](const std::string &) -> std::expected<std::string, std::string> {
        return full;
      });
  CHECK(fixture.engine.deviceProblems().empty());
  CHECK(near(fixture.render(2'000).back(), 0.25F));
}

TEST_CASE("a knob turned in the plugin's own editor takes its parameter from "
          "the envelope") {
  const std::string name =
      GENERATE(std::string("LINA test VST3 gain"), "LINA test gain");
  const bool lv2 = name == "LINA test gain";
  const std::string id = lv2 ? "gain" : "1";
  CAPTURE(name);
  HostedAutomationFixture fixture("hosted-automation-knob");
  internal::TracktionAccess::hostedPlugins(fixture.engine)
      .setEditorHost(std::make_unique<BlankEditorHost>());
  const DeviceId gain = fixture.addDevice(
      fixture.track, fixture.device(name, {{.id = id, .value = 0.5}}));
  // Flat, and then moving.
  const EnvelopeId envelope =
      fixture.automate(gain, id,
                       {
                           {.time = {0}, .value = 0.25},
                           {
                               .time = sixteenth,
                               .value = 0.25,
                           },
                           {
                               .time = {4 * sixteenth.ticks},
                               .value = 1.0,
                           },
                       });
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 512});
  fixture.engine.play(0);
  CHECK(near(fixture.played(), 0.25F));
  CHECK(fixture.engine.takeTouchedParameters().empty());
  CHECK(fixture.engine.devicesWithChangedState().empty());
  CHECK(fixture.engine.devicesMovedByAutomation() == std::vector{gain});

  juce::AudioProcessorParameter &knob = fixture.parameterOf(gain);
  CHECK(near(static_cast<float>(
                 fixture.engine.deviceParameters(gain).front().restValue),
             0.5F));
  SECTION("in a gesture, as editors report it") {
    knob.beginChangeGesture();
    knob.setValueNotifyingHost(0.6F);
    knob.endChangeGesture();
    CHECK(fixture.engine.takeTouchedParameters() ==
          std::vector{TouchedParameter{.device = gain, .parameter = id}});
    CHECK(fixture.engine.takeTouchedParameters().empty());
    CHECK(fixture.engine.devicesWithChangedState().size() == 1);
    CHECK(fixture.engine.devicesMovedByAutomation().empty());
    // At once, before anybody has overridden it, also where the envelope
    // moves.
    for (int run = 0; run < 5; ++run) {
      CHECK(near(fixture.played(), 0.6F));
    }
    // The override finds it there and does not bring the stored value back.
    fixture.engine.setAutomationSuspended({envelope});
    CHECK(near(fixture.played(), 0.6F));
    fixture.set(gain, id, knob.getValue());
    CHECK(near(fixture.played(), 0.6F));
    // Until it is re-enabled.
    fixture.engine.setAutomationSuspended({});
    CHECK(fixture.played() > 0.7F);
  }
  SECTION("without a gesture only an LV2 editor that is open is believed") {
    // An echo of what the automation set is nobody's hand.
    REQUIRE(fixture.engine.openEditor(gain, "Gain").has_value());
    knob.sendValueChangedMessageToListeners(0.25F);
    CHECK(fixture.engine.takeTouchedParameters().empty());
    CHECK(fixture.engine.devicesWithChangedState().empty());
    knob.setValueNotifyingHost(0.6F);
    CHECK(fixture.engine.takeTouchedParameters().size() == (lv2 ? 1 : 0));
    CHECK(near(fixture.played(), 0.6F));
    // It is heard as well when no envelope has the parameter.
    fixture.engine.setAutomationSuspended({envelope});
    knob.setValueNotifyingHost(0.7F);
    CHECK(fixture.engine.takeTouchedParameters().size() == (lv2 ? 1 : 0));
  }
  SECTION("a plugin that has spoken is taken at its word afterwards") {
    REQUIRE(fixture.engine.openEditor(gain, "Gain").has_value());
    knob.beginChangeGesture();
    knob.endChangeGesture();
    CHECK(fixture.engine.devicesMovedByAutomation().empty());
    std::ignore = fixture.engine.pullDeviceState(gain);
    CHECK(fixture.engine.devicesMovedByAutomation() == std::vector{gain});
  }
  SECTION("a plugin that never says anything is asked once its editor was "
          "open") {
    REQUIRE(fixture.engine.openEditor(gain, "Gain").has_value());
    CHECK(fixture.engine.devicesMovedByAutomation().empty());
    fixture.engine.closeEditor(gain);
    CHECK(fixture.engine.devicesMovedByAutomation().empty());
    std::ignore = fixture.engine.pullDeviceState(gain);
    CHECK(fixture.engine.devicesMovedByAutomation() == std::vector{gain});
  }
}

TEST_CASE("a bypassed device follows its automation when it is switched back "
          "on while playing") {
  HostedAutomationFixture fixture("hosted-automation-bypass");
  const DeviceId gain = fixture.addDevice(
      fixture.track,
      fixture.device("LINA test VST3 gain", {{.id = "1", .value = 0.5}}));
  const EnvelopeId envelope = fixture.automate(
      gain, "1",
      {{.time = {0}, .value = 0.25}, {.time = sixteenth, .value = 1.0}});
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 512});
  fixture.engine.play(0);
  std::ignore = fixture.played();
  const auto bypass = [&](bool on) {
    fixture.edit(SetDeviceProperty{
        .device = gain,
        .property = BypassedValue{on},
    });
  };
  bypass(true);
  CHECK(near(fixture.played(), 0.5F));
  CHECK(near(fixture.played(), 0.5F));
  bypass(false);
  // Past the last point by now.
  CHECK(near(fixture.played(), 1.0F));
  // Overridden while bypassed: the value set by hand counts afterwards.
  bypass(true);
  std::ignore = fixture.played();
  fixture.set(gain, "1", 0.8);
  fixture.engine.setAutomationSuspended({envelope});
  std::ignore = fixture.played();
  bypass(false);
  CHECK(near(fixture.played(), 0.8F));
  CHECK(fixture.assertions.count() == 0);
}
