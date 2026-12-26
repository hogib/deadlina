// SPDX-License-Identifier: GPL-3.0-or-later
//
// LINA's own devices (docs/design/17-built-in-devices.md) in documents built
// through commands and played by the engine. What a device sounds like is
// tested in tests/dsp; here the engine's sound is compared with that of the
// device alone, or with the test instrument's closed form.
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "audio_checks.hpp"
#include "lina/dsp/device_runner.hpp"
#include "lina/dsp/devices.hpp"
#include "lina/dsp/testing/device_testing.hpp"
#include "lina/dsp/testing/test_devices.hpp"
#include "lina/engine/built_in_devices.hpp"
#include "lina/engine/internal/built_in_devices.hpp"
#include "lina/engine/internal/tracktion_access.hpp"
#include "lina/format/document_io.hpp"
#include "lina/format/file_system.hpp"
#include "lina/format/project_folder.hpp"
#include "projection_fixture.hpp"
#include "support/generator.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace {

using namespace lina::engine;
using namespace lina::engine::testing;
using namespace lina::model;
using lina::model::testing::beat;
using lina::model::testing::beats;
using lina::model::testing::makeMidiClip;
using lina::model::testing::makeNote;
namespace dsp = lina::dsp;

constexpr double rate = 48'000.0;
constexpr float tolerance = 1e-6F;
/// Low, so that the tone itself has next to no corners (clickDb()).
constexpr int lowPitch = 45;

struct Setting {
  std::string_view parameter;
  double real;
};

const dsp::ParameterInfo &parameterOf(const dsp::DeviceType &type,
                                      std::string_view id) {
  const auto index = type.description().indexOf(id);
  REQUIRE(index.has_value());
  return type.description().parameters.subspan(index.value_or(0)).front();
}

ParameterSettingValue setting(const dsp::DeviceType &type, Setting wanted) {
  const auto &info = parameterOf(type, wanted.parameter);
  return {
      {.id = std::string(info.id), .value = info.toNormalised(wanted.real)},
  };
}

/// A device of the document that stands for `type`, with real values.
Device deviceOf(const dsp::DeviceType &type,
                std::initializer_list<Setting> settings = {}) {
  const BuiltInDevice offered = internal::offered(type);
  Device device;
  device.role = offered.role;
  device.plugin = offered.descriptor;
  for (const Setting &each : settings) {
    const auto &info = parameterOf(type, each.parameter);
    device.parameters.push_back(
        {.id = std::string(info.id), .value = info.toNormalised(each.real)});
  }
  std::ranges::sort(device.parameters, {}, &ParameterValue::id);
  return device;
}

Device gainTool(std::initializer_list<Setting> settings = {}) {
  return deviceOf(dsp::gainStereo(), settings);
}

float gainOf(double db) {
  return static_cast<float>(std::pow(10.0, db / 20.0));
}

/// A state file's name: 64 hexadecimal digits, as the document requires.
std::string stateName(char digit) { return std::string(64, digit) + ".bin"; }

dsp::testing::Stereo stereo(const AudioBuffer &audio) {
  return {.left = audio.channels.at(0), .right = audio.channels.at(1)};
}

/// A device whose content is made from its first parameter. It writes the
/// parameter on the left and what its content was made from on the right.
class PairType final : public dsp::DeviceType {
public:
  [[nodiscard]] const dsp::DeviceDescription &description() const override {
    return description_;
  }
  [[nodiscard]] std::unique_ptr<dsp::Processor> makeProcessor() const override {
    return std::make_unique<Sound>();
  }
  [[nodiscard]] std::expected<std::shared_ptr<const dsp::Content>, std::string>
  makeContent(const dsp::ContentRequest &request) const override {
    return std::make_shared<Made>(static_cast<float>(request.values.front()));
  }

private:
  class Made final : public dsp::Content {
  public:
    explicit Made(float from) : from_(from) {}
    [[nodiscard]] float from() const [[clang::nonblocking]] { return from_; }

  private:
    float from_;
  };
  class Sound final : public dsp::Processor {
  public:
    void prepare([[maybe_unused]] double sampleRate,
                 [[maybe_unused]] std::size_t maxFrames) override {}
    void reset(const dsp::Start &start) [[clang::nonblocking]] override {
      value_ = static_cast<float>(start.values.front());
    }
    void process(const dsp::ProcessBlock &block)
        [[clang::nonblocking]] override {
      for (const dsp::Event &event : block.events) {
        if (const auto *change = std::get_if<dsp::ParameterChange>(&event.body);
            change != nullptr && change->parameter == 0) {
          value_ = static_cast<float>(change->value);
        }
      }
      // The one before is there for as long as it is said to be.
      const auto *before = dynamic_cast<const Made *>(block.change.previous);
      const float unchanged = before == nullptr ? 0.0F : 0.0F * before->from();
      std::ranges::fill(block.left, value_);
      std::ranges::fill(block.right,
                        dynamic_cast<const Made &>(*block.content).from() +
                            unchanged);
    }

  private:
    float value_{0.0F};
  };

  static constexpr std::array<dsp::ParameterInfo, 2> parameters{
      dsp::ParameterInfo{.id = "both", .name = "Both", .shapesContent = true},
      dsp::ParameterInfo{.id = "fixed", .name = "Fixed", .automatable = false},
  };
  dsp::DeviceDescription description_{
      .id = "test-pair",
      .name = "Test pair",
      .parameters = parameters,
  };
};

const dsp::DeviceType &pairType() {
  static const PairType type;
  return type;
}

tracktion::PluginRenderContext
contextFor(juce::AudioBuffer<float> *audio,
           tracktion::MidiMessageArray *messages = nullptr) {
  return {audio,    juce::AudioChannelSet::stereo(),
          0,        audio == nullptr ? 0 : audio->getNumSamples(),
          messages, 0.0,
          {},       true,
          false,    false,
          false};
}

struct DeviceFixture : ProjectionFixture {
  explicit DeviceFixture(std::string_view name) : ProjectionFixture(name) {
    for (const dsp::DeviceType *type : {
             &dsp::testing::testSynth(),
             &dsp::testing::testDelay(),
             &dsp::testing::testDecay(),
             &dsp::testing::testNoise(),
             &dsp::testing::testTransport(),
             &dsp::testing::testLateTransport(),
             &dsp::testing::testFaulty(),
             &pairType(),
         }) {
      builtIns().add(*type);
    }
  }

  internal::BuiltInDevices &builtIns() {
    return internal::TracktionAccess::builtInDevices(engine);
  }

  /// A track with the test tone sounding from the start on.
  TrackId addSoundingTrack(int pitch = lowPitch) {
    const TrackId track = addToneTrack();
    addNote(track, pitch);
    return track;
  }

  void addNote(TrackId track, int pitch) {
    addClip(track, makeMidiClip(beat(0), beats(64),
                                {
                                    makeNote(static_cast<std::uint8_t>(pitch),
                                             beat(0), beats(64), 127),
                                }));
  }

  void set(DeviceId device, DeviceProperty property) {
    edit(SetDeviceProperty{.device = device, .property = std::move(property)});
  }

  EnvelopeId automate(TrackId track, DeviceId device, std::string parameter,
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

  void undo() {
    const auto changes = document.undo();
    REQUIRE(changes.has_value());
    engine.applyChanges(project(), *changes);
  }

  AudioBuffer render(std::int64_t frameCount = 4'096, int blockSize = 512) {
    return engine.renderOffline({
        .format = {.sampleRate = rate, .blockSize = blockSize},
        .startFrame = 0,
        .frameCount = frameCount,
    });
  }

  /// True when a render is the test tone times these gains.
  bool rendersTone(float left, float right) {
    const AudioBuffer audio = render();
    return isTone(audio.channels.at(0), left) &&
           isTone(audio.channels.at(1), right);
  }

  static bool isTone(std::span<const float> played, float gain) {
    const SoundingNote note{.pitch = lowPitch, .gain = gain};
    std::vector<float> expected(played.size());
    std::int64_t frame = 0;
    for (float &sample : expected) {
      sample = toneSample(note, frame++, rate);
    }
    return maxDifference(played, expected) <= 4 * tolerance;
  }

  /// How many playback graphs the engine has built.
  std::uint64_t graphs(TrackId midiTrack) {
    return internal::TracktionAccess::projection(engine)
        .tracks()
        .at(midiTrack)
        .sequencer->graphsPrepared();
  }
};

void append(AudioBuffer &audio, const AudioBuffer &more) {
  for (std::size_t channel = 0; channel < audio.channels.size(); ++channel) {
    auto &samples = audio.channels.at(channel);
    const auto &added = more.channels.at(channel);
    samples.insert(samples.end(), added.begin(), added.end());
  }
}

} // namespace

TEST_CASE("the built-in devices are listed as a document names them",
          "[built-in]") {
  const auto devices = builtInDevices();
  REQUIRE(devices.size() == dsp::builtInDevices().size());
  CHECK(devices.front() ==
        BuiltInDevice{
            .descriptor =
                {
                    .format = "built-in",
                    .identifier = "gain-stereo",
                    .name = std::string(dsp::gainStereo().description().name),
                    .vendor = "LINA",
                    .version = "1",
                },
            .role = DeviceRole::AudioEffect,
        });

  CHECK(internal::offered(dsp::testing::testSynth()).role ==
        DeviceRole::Instrument);
  BuiltInDevice other = devices.front();
  other.role = DeviceRole::Instrument;
  CHECK(other != devices.front());

  // What is listed plays when it is added.
  ProjectionFixture fixture("built-in-listed");
  const TrackId track = fixture.addTrack(TrackKind::Midi);
  for (const BuiltInDevice &each : devices) {
    Device device;
    device.role = each.role;
    device.plugin = each.descriptor;
    const DeviceId id = fixture.addDevice(track, device);
    CHECK(!fixture.engine.deviceParameters(id).empty());
  }
  CHECK(fixture.engine.deviceProblems().empty());
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("the gain and stereo tool works on tracks, returns and the master",
          "[built-in][audio]") {
  DeviceFixture fixture("built-in-places");
  const TrackId track = fixture.addSoundingTrack();
  CHECK(fixture.rendersTone(1.0F, 1.0F));

  const DeviceId onTrack =
      fixture.addDevice(track, gainTool({
                                   {.parameter = "gain", .real = -6.0},
                                   {.parameter = "invert-right", .real = 1.0},
                               }));
  CHECK(fixture.rendersTone(gainOf(-6.0), -gainOf(-6.0)));

  const TrackId returns = fixture.addTrack(TrackKind::Return);
  fixture.addDevice(returns, gainTool({
                                 {.parameter = "gain", .real = -12.0},
                                 {.parameter = "swap", .real = 1.0},
                             }));
  fixture.ProjectionFixture::set(
      track, SendValue{{.target = returns, .levelDb = 0.0}});
  // The return adds the sides swapped, which have opposite signs.
  const float sum = gainOf(-6.0) * (1.0F - gainOf(-12.0));
  CHECK(fixture.rendersTone(sum, -sum));

  const TrackId master = fixture.project().master.id;
  fixture.addDevice(master, gainTool({
                                {.parameter = "invert-left", .real = 1.0},
                                {.parameter = "gain", .real = 6.0},
                            }));
  CHECK(fixture.rendersTone(-sum * gainOf(6.0), -sum * gainOf(6.0)));

  // Moved to another chain, removed, and back.
  fixture.edit(MoveDevice{.device = onTrack, .track = master, .index = 0});
  CHECK(fixture.engine.deviceParameters(onTrack).size() == 7);
  fixture.edit(RemoveDevice{onTrack});
  CHECK(fixture.engine.deviceParameters(onTrack).empty());
  const float plain = (1.0F + gainOf(-12.0)) * gainOf(6.0);
  CHECK(fixture.rendersTone(-plain, plain));
  fixture.undo();
  fixture.undo();
  CHECK(fixture.rendersTone(-sum * gainOf(6.0), -sum * gainOf(6.0)));
  CHECK(fixture.engine.deviceProblems().empty());
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("edits of a built-in device while it plays make no click and "
          "build no playback graph",
          "[built-in][audio]") {
  DeviceFixture fixture("built-in-live-edits");
  const TrackId track = fixture.addSoundingTrack();
  const DeviceId device = fixture.addDevice(track, gainTool());
  auto &edit = internal::TracktionAccess::edit(fixture.engine);

  AudioBuffer audio = fixture.playFromStart(rate, 4'800, 256);
  const std::uint64_t graphs = fixture.graphs(track);
  const auto change = [&](const DeviceProperty &property) {
    fixture.set(device, property);
    // What the engine's own timer would do: nothing is left for it.
    edit.dispatchPendingUpdatesSynchronously();
    const std::size_t from = audio.channels.at(0).size() - 2;
    append(audio, fixture.engine.process(4'800));
    CHECK(dsp::testing::clickDb(stereo(audio), from,
                                audio.channels.at(0).size()) <
          dsp::testing::clickLimitDb);
  };
  const auto level = [&](std::size_t channel) {
    const auto &samples = audio.channels.at(channel);
    return fitSine(samples, samples.size() - 2'400, 2'400, rate, 110.0)
        .amplitude;
  };
  const auto near = [](double value, double expected) {
    return std::abs(value - expected) < 1e-4;
  };
  for (const auto &info : dsp::gainStereo().description().parameters) {
    INFO(info.id);
    for (const double value : {1.0, 0.0}) {
      change(
          ParameterSettingValue{{.id = std::string(info.id), .value = value}});
    }
    // Back to where the device has it by default.
    change(ParameterSettingValue{{.id = std::string(info.id), .value = {}}});
    CHECK(near(level(0), 1.0));
    CHECK(near(level(1), 1.0));
  }
  change(setting(dsp::gainStereo(), {.parameter = "gain", .real = -6.0}));
  CHECK(near(level(0), gainOf(-6.0)));
  change(BypassedValue{true});
  CHECK(near(level(0), 1.0));
  // An edit of a bypassed device is there when it comes back.
  change(setting(dsp::gainStereo(), {.parameter = "gain", .real = -12.0}));
  CHECK(near(level(0), 1.0));
  change(BypassedValue{false});
  CHECK(near(level(0), gainOf(-12.0)));

  CHECK(fixture.graphs(track) == graphs);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a built-in device is bypassed by its runner's one fade and never "
          "by the engine's switch",
          "[built-in][audio]") {
  DeviceFixture fixture("built-in-one-bypass");
  const TrackId track = fixture.addSoundingTrack();
  const Device silent = gainTool({{.parameter = "gain", .real = -96.0}});
  const DeviceId device = fixture.addDevice(track, silent);
  const auto *plugin = fixture.builtIns().plugin(device);
  REQUIRE(plugin != nullptr);

  // The same switching of the device alone: a second fade on top would show.
  constexpr std::int64_t stretch = 4'800;
  std::vector<double> values;
  for (const dsp::ParameterInfo &info :
       dsp::gainStereo().description().parameters) {
    values.push_back(info.toNormalised(info.defaultValue));
  }
  values.front() = 0.0;
  dsp::DeviceRunner alone(dsp::gainStereo(),
                          {
                              .sampleRate = rate,
                              .maxFrames = static_cast<std::size_t>(stretch),
                              .maxEvents = 1,
                              .values = values,
                          });
  const SoundingNote note{.pitch = lowPitch, .gain = 1.0F};
  std::int64_t frame = 0;
  for (const bool bypassed : {false, true, false}) {
    CAPTURE(bypassed);
    if (frame > 0) {
      fixture.set(device, BypassedValue{bypassed});
    }
    CHECK(plugin->isEnabled());
    CHECK(plugin->plays() == !bypassed);
    const AudioBuffer played = frame == 0
                                   ? fixture.playFromStart(rate, stretch, 256)
                                   : fixture.engine.process(stretch);
    std::vector<float> left(static_cast<std::size_t>(stretch));
    for (float &sample : left) {
      sample = toneSample(note, frame++, rate);
    }
    std::vector<float> right = left;
    alone.process({
        .left = left,
        .right = right,
        .transport = {},
        .content = nullptr,
        .bypassed = bypassed,
    });
    CHECK(maxDifference(played.channels.at(0), left) <= 4 * tolerance);
    CHECK(maxDifference(played.channels.at(1), right) <= 4 * tolerance);
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("the delay a built-in device reports is made up for, bypassed or "
          "not",
          "[built-in][audio]") {
  DeviceFixture fixture("built-in-latency");
  const TrackId delayed = fixture.addSoundingTrack();
  const DeviceId delay =
      fixture.addDevice(delayed, deviceOf(dsp::testing::testDelay()));
  constexpr auto delayFrames =
      static_cast<std::int64_t>(dsp::testing::testDelayFrames);
  CHECK(firstSoundingFrame(fixture.render().channels.at(0)) == delayFrames);

  // The same tone on a second track, upside down: the two cancel out only
  // when they are in step.
  const TrackId plain = fixture.addSoundingTrack();
  fixture.addDevice(plain, gainTool({
                               {.parameter = "invert-left", .real = 1.0},
                               {.parameter = "invert-right", .real = 1.0},
                           }));
  const auto silentFor = [&](std::int64_t frames) {
    const AudioBuffer audio = fixture.engine.process(frames);
    return std::ranges::all_of(audio.channels, [](const auto &channel) {
      return std::ranges::all_of(
          channel, [](float sample) { return std::abs(sample) <= tolerance; });
    });
  };
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 512});
  fixture.engine.play();
  CHECK(silentFor(4'800));
  fixture.set(delay, BypassedValue{true});
  CHECK(silentFor(4'800));
  fixture.set(delay, BypassedValue{false});
  CHECK(silentFor(4'800));

  // Made bypassed, it delays as much.
  fixture.set(delay, BypassedValue{true});
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 512});
  fixture.engine.play();
  CHECK(silentFor(4'800));
  // The test is not one of silence.
  fixture.ProjectionFixture::set(plain, MuteValue{true});
  CHECK(!silentFor(4'800));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a built-in device's parameters are listed as a hosted plugin's "
          "are",
          "[built-in]") {
  DeviceFixture fixture("built-in-parameters");
  const TrackId track = fixture.addSoundingTrack();
  const DeviceId device =
      fixture.addDevice(track, gainTool({
                                   {.parameter = "width", .real = 150.0},
                                   {.parameter = "mono", .real = 1.0},
                               }));

  const auto parameters = fixture.engine.deviceParameters(device);
  const auto described = dsp::gainStereo().description().parameters;
  REQUIRE(parameters.size() == described.size());
  for (const auto &[shown, info] : std::views::zip(parameters, described)) {
    CHECK(shown.id == info.id);
    CHECK(shown.name == info.name);
    CHECK(shown.steps == info.steps);
    CHECK(shown.choices ==
          (info.steps == 0 ? std::vector<double>{} : std::vector{0.0, 1.0}));
    CHECK(shown.automatable);
    CHECK(shown.defaultValue == info.toNormalised(info.defaultValue));
  }
  CHECK(parameters.at(0).label == "dB");
  CHECK(parameters.at(0).text == dsp::valueText(described.front(), 0.0));
  CHECK(parameters.at(2).value == 0.75);
  CHECK(parameters.at(2).label == "%");
  CHECK(parameters.at(3).text == "On");
  CHECK(parameters.at(3).steps == 2);

  // A list with room for more choices names the values of those there are.
  const DeviceId synth =
      fixture.addDevice(fixture.addTrack(TrackKind::Midi),
                        deviceOf(dsp::testing::testSynth(),
                                 {{.parameter = "shape", .real = 1.0}}));
  const auto shape = fixture.engine.deviceParameters(synth).back();
  CHECK(shape.text == "Octave");
  CHECK(shape.steps == 2);
  CHECK(shape.choices == std::vector{0.0, 1.0 / 15.0});
  CHECK(shape.value == shape.choices.back());

  // Typed values are read in the parameter's unit, as a hosted plugin's are.
  const auto typed = [&](DeviceId to, const char *parameter, const char *text) {
    return fixture.engine.parameterFromText(to, parameter, text);
  };
  CHECK(typed(device, "gain", "-36 dB") == 0.5);
  CHECK(typed(device, "gain", "24.1") == std::nullopt);
  CHECK(typed(device, "width", "50") == 0.25);
  CHECK(typed(device, "mono", "on") == 1.0);
  CHECK(typed(device, "no-such", "1") == std::nullopt);
  // The last choice, not the end of the room there is.
  CHECK(typed(synth, "shape", "octave") == 1.0 / 15.0);
  CHECK(typed(synth, "shape", "1") == std::nullopt);

  // A built-in device never changes by itself, so there is nothing to pull,
  // and it has no window of its own.
  CHECK(fixture.engine.pullDeviceState(device) == std::nullopt);
  CHECK(fixture.engine.devicesWithChangedState().empty());
  CHECK(!fixture.engine.deviceHasEditor(device));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a built-in device or setting of a later version passes its input "
          "on, is reported missing and loses nothing",
          "[built-in]") {
  DeviceFixture fixture("built-in-later-version");
  const TrackId track = fixture.addSoundingTrack();
  Device later = gainTool({{.parameter = "gain", .real = -6.0}});
  later.plugin.identifier = "from-the-future";
  const DeviceId unknown = fixture.addDevice(track, later);
  CHECK(fixture.rendersTone(1.0F, 1.0F));
  auto problems = fixture.engine.deviceProblems();
  REQUIRE(problems.size() == 1);
  CHECK(problems.front().device == unknown);
  CHECK(problems.front().kind == DeviceProblemKind::Missing);
  CHECK(problems.front().plugin == later.plugin);
  CHECK(fixture.engine.deviceParameters(unknown).empty());
  fixture.edit(RemoveDevice{unknown});

  Device setting = gainTool({{.parameter = "gain", .real = -6.0}});
  setting.parameters.push_back({.id = "later-one", .value = 0.5});
  setting.parameters.push_back({.id = "later-two", .value = 0.5});
  const DeviceId known = fixture.addDevice(track, setting);
  CHECK(fixture.rendersTone(1.0F, 1.0F));
  problems = fixture.engine.deviceProblems();
  REQUIRE(problems.size() == 1);
  CHECK(problems.front().device == known);
  CHECK(problems.front().kind == DeviceProblemKind::Missing);
  CHECK(problems.front().message.contains("later-one, later-two"));
  // A panel offers nothing of a device that does not play.
  CHECK(fixture.engine.deviceParameters(known).empty());
  CHECK(fixture.engine.parameterFromText(known, "gain", "0") == std::nullopt);
  CHECK(findDevice(fixture.project(), known).device->parameters ==
        setting.parameters);

  // Without those settings it plays; undo brings them back.
  for (const char *id : {"later-one", "later-two"}) {
    fixture.set(known, ParameterSettingValue{{.id = id, .value = {}}});
  }
  CHECK(fixture.engine.deviceProblems().empty());
  CHECK(fixture.rendersTone(gainOf(-6.0), gainOf(-6.0)));
  fixture.undo();
  CHECK(fixture.engine.deviceProblems().size() == 1);
  CHECK(fixture.rendersTone(1.0F, 1.0F));

  // So is a choice behind the end of a list.
  Device choice = deviceOf(dsp::testing::testSynth());
  choice.parameters = {{.id = "shape", .value = 2.0 / 15.0}};
  const DeviceId chosen =
      fixture.addDevice(fixture.addTrack(TrackKind::Midi), choice);
  problems = fixture.engine.deviceProblems();
  const auto unknownChoice =
      std::ranges::find(problems, chosen, &DeviceProblem::device);
  REQUIRE(unknownChoice != problems.end());
  CHECK(unknownChoice->kind == DeviceProblemKind::Missing);
  CHECK(unknownChoice->message.contains("shape"));
  std::ignore = fixture.document.undo();
  std::ignore = fixture.document.undo();

  // The gain and stereo tool keeps no state: state is a later version's.
  std::ignore = fixture.document.undo();
  fixture.engine.setStateLoader(
      []([[maybe_unused]] const std::string &name)
          -> std::expected<std::string, std::string> { return "later"; });
  fixture.engine.setProject(fixture.project(), fixture.scratch);
  Device stateful = gainTool({{.parameter = "gain", .real = -6.0}});
  stateful.stateRef = stateName('a');
  const TrackId other = fixture.addTrack(TrackKind::Midi);
  const DeviceId withState = fixture.addDevice(other, stateful);
  problems = fixture.engine.deviceProblems();
  const auto reported =
      std::ranges::find(problems, withState, &DeviceProblem::device);
  REQUIRE(reported != problems.end());
  CHECK(reported->kind == DeviceProblemKind::Missing);
  CHECK(!reported->message.empty());
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a built-in device of a later version whose settings are all known "
          "plays",
          "[built-in]") {
  DeviceFixture fixture("built-in-later-known");
  const TrackId track = fixture.addSoundingTrack();
  Device later = gainTool({{.parameter = "gain", .real = -6.0}});
  later.plugin.version = "99";
  const DeviceId device = fixture.addDevice(track, later);
  CHECK(fixture.engine.deviceProblems().empty());
  CHECK(fixture.rendersTone(gainOf(-6.0), gainOf(-6.0)));
  CHECK(!fixture.engine.deviceParameters(device).empty());
  // An older one that was given a later setting does not.
  Device mixed = gainTool({{.parameter = "gain", .real = -6.0}});
  mixed.plugin.version = "1";
  mixed.parameters.push_back({.id = "later-one", .value = 0.5});
  fixture.addDevice(track, mixed);
  CHECK(fixture.engine.deviceProblems().size() == 1);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("state that cannot be read is tried again when it or the loader "
          "changes, and not for other edits",
          "[built-in]") {
  DeviceFixture fixture("built-in-unreadable");
  int tries = 0;
  const auto loader = [&tries]([[maybe_unused]] const std::string &name)
      -> std::expected<std::string, std::string> {
    ++tries;
    return std::unexpected("no such file");
  };
  fixture.engine.setStateLoader(loader);
  Device synth = deviceOf(dsp::testing::testSynth());
  synth.stateRef = stateName('1');
  const DeviceId device =
      fixture.addDevice(fixture.addTrack(TrackKind::Midi), synth);
  CHECK(tries == 1);
  auto *plugin = fixture.builtIns().plugin(device);
  REQUIRE(plugin != nullptr);
  const auto content = plugin->content();
  for (const double value : {0.1, 0.2, 0.3}) {
    fixture.set(device, ParameterSettingValue{{.id = "level", .value = value}});
  }
  CHECK(tries == 1);
  CHECK(plugin->content() == content);
  CHECK(fixture.engine.deviceProblems().size() == 1);
  fixture.set(device, StateValue{stateName('2')});
  CHECK(tries == 2);
  fixture.engine.setStateLoader(loader);
  CHECK(tries == 3);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("content is made anew when a value that shapes it or the sample "
          "rate changes, and only then",
          "[built-in]") {
  DeviceFixture fixture("built-in-content");
  const DeviceId device = fixture.addDevice(
      fixture.addTrack(TrackKind::Midi), deviceOf(dsp::testing::testSynth()));
  auto *plugin = fixture.builtIns().plugin(device);
  REQUIRE(plugin != nullptr);
  const auto first = plugin->content();
  REQUIRE(first != nullptr);
  fixture.set(device, ParameterSettingValue{{.id = "level", .value = 0.3}});
  CHECK(plugin->content() == first);
  fixture.set(device,
              ParameterSettingValue{{.id = "shape", .value = 1.0 / 15}});
  const auto shaped = plugin->content();
  CHECK(shaped != first);
  const auto prepare = [plugin](double sampleRate) {
    plugin->initialise({
        .startTime = {},
        .sampleRate = sampleRate,
        .blockSizeSamples = 64,
    });
  };
  prepare(rate);
  CHECK(plugin->content() == shaped);
  prepare(96'000.0);
  CHECK(plugin->content() != shaped);
  // A device that does not ask for the rate keeps what it has.
  auto *pair = fixture.builtIns().plugin(
      fixture.addDevice(fixture.addSoundingTrack(), deviceOf(pairType())));
  REQUIRE(pair != nullptr);
  const auto made = pair->content();
  pair->initialise({
      .startTime = {},
      .sampleRate = 96'000.0,
      .blockSizeSamples = 64,
  });
  CHECK(pair->content() == made);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("no block plays new values with old content, or the other way "
          "round",
          "[built-in]") {
  DeviceFixture fixture("built-in-snapshot");
  const DeviceId device =
      fixture.addDevice(fixture.addSoundingTrack(), deviceOf(pairType()));
  auto *plugin = fixture.builtIns().plugin(device);
  REQUIRE(plugin != nullptr);
  plugin->initialise({
      .startTime = {},
      .sampleRate = rate,
      .blockSizeSamples = 64,
  });
  juce::AudioBuffer<float> buffer(2, 64);
  const auto play = [&] {
    buffer.clear();
    plugin->applyToBuffer(contextFor(&buffer));
    return std::pair{buffer.getSample(0, 0), buffer.getSample(1, 0)};
  };
  const auto store = [plugin](double value) {
    plugin->store({.values = {value, 0.0}, .state = {}, .understood = true});
  };
  CHECK(play() == std::pair{0.0F, 0.0F});
  store(0.25);
  CHECK(play() == std::pair{0.25F, 0.25F});
  // Within the 240 frames of that change, the next one waits as a whole.
  store(0.5);
  CHECK(play() == std::pair{0.25F, 0.25F});
  store(0.75);
  CHECK(play() == std::pair{0.25F, 0.25F});
  CHECK(play() == std::pair{0.25F, 0.25F});
  CHECK(play() == std::pair{0.75F, 0.75F});
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("content that a device still plays from outlives an empty block",
          "[built-in]") {
  DeviceFixture fixture("built-in-empty-block");
  const DeviceId device =
      fixture.addDevice(fixture.addSoundingTrack(), deviceOf(pairType()));
  auto *plugin = fixture.builtIns().plugin(device);
  REQUIRE(plugin != nullptr);
  plugin->initialise({
      .startTime = {},
      .sampleRate = rate,
      .blockSizeSamples = 64,
  });
  juce::AudioBuffer<float> buffer(2, 64);
  const auto play = [&](int frames) {
    buffer.clear();
    auto context = contextFor(&buffer);
    context.bufferNumSamples = frames;
    plugin->applyToBuffer(context);
    return std::pair{buffer.getSample(0, 0), buffer.getSample(1, 0)};
  };
  const auto store = [plugin](double value) {
    plugin->store({.values = {value, 0.0}, .state = {}, .understood = true});
  };
  CHECK(play(64) == std::pair{0.0F, 0.0F});
  const std::weak_ptr<const dsp::Content> playing = plugin->content();
  store(0.25);
  CHECK(play(0) == std::pair{0.0F, 0.0F});
  store(0.5);
  store(0.75);
  // The next block fades from it.
  CHECK(!playing.expired());
  CHECK(play(64) == std::pair{0.75F, 0.75F});
  CHECK(fixture.assertions.count() == 0);
}

// The coverage run leaves this one out by its name (CMakePresets.json).
TEST_CASE("the main thread publishes while the audio thread plays, and no "
          "block mixes a device's old and new",
          "[built-in]") {
  DeviceFixture fixture("built-in-two-threads");
  const DeviceId device =
      fixture.addDevice(fixture.addSoundingTrack(), deviceOf(pairType()));
  auto *plugin = fixture.builtIns().plugin(device);
  REQUIRE(plugin != nullptr);
  plugin->initialise({
      .startTime = {},
      .sampleRate = rate,
      .blockSizeSamples = 64,
  });
  juce::AudioBuffer<float> buffer(2, 64);
  const auto play = [&] {
    buffer.clear();
    plugin->applyToBuffer(contextFor(&buffer));
    return std::pair{buffer.getSample(0, 0), buffer.getSample(1, 0)};
  };
  const auto store = [plugin](double value) {
    plugin->store({.values = {value, 0.0}, .state = {}, .understood = true});
  };
  std::atomic<bool> done{false};
  std::atomic<int> torn{0};
  std::thread audio([&] {
    while (!done.load()) {
      const auto [value, from] = play();
      torn += value == from ? 0 : 1;
    }
  });
  // Automation of the other parameter comes, changes and goes meanwhile.
  bool inRange = true;
  for (int edit = 0; edit < 3'000; ++edit) {
    const double value = (edit % 100) / 100.0;
    store(value);
    plugin->setAutomation(
        edit % 3 == 0
            ? nullptr
            : std::make_shared<const internal::BuiltInAutomation>(
                  internal::TimeMap(Tempo{}, rate), std::vector<std::size_t>{1},
                  std::vector{
                      internal::AutomationCurve({{.frame = 0, .value = value}},
                                                false),
                  }));
    inRange = inRange && plugin->value(1) >= 0.0 && plugin->value(1) < 1.0;
  }
  CHECK(inRange);
  done.store(true);
  audio.join();
  CHECK(torn.load() == 0);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a built-in device that gives invalid sound is reported until its "
          "settings change",
          "[built-in]") {
  DeviceFixture fixture("built-in-faulty");
  const TrackId track = fixture.addSoundingTrack();
  const DeviceId device =
      fixture.addDevice(track, deviceOf(dsp::testing::testFaulty(),
                                        {{.parameter = "fault", .real = 1.0}}));
  CHECK(fixture.engine.deviceProblems().empty());
  // It says so when the render is over and nothing runs it.
  CHECK(fixture.rendersTone(0.0F, 0.0F));
  const auto problems = fixture.engine.deviceProblems();
  REQUIRE(problems.size() == 1);
  CHECK(problems.front().device == device);
  CHECK(problems.front().kind == DeviceProblemKind::Faulted);
  CHECK(!problems.front().message.empty());
  // It is there all the same.
  CHECK(!fixture.engine.deviceParameters(device).empty());
  fixture.set(device, ParameterSettingValue{{.id = "fault", .value = 0.0}});
  CHECK(fixture.engine.deviceProblems().empty());
  CHECK(fixture.rendersTone(1.0F, 1.0F));
  CHECK(fixture.engine.deviceProblems().empty());
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a built-in device is told that nothing plays during a count-in",
          "[built-in][recording]") {
  // What sounds, with and without a device that writes out the transport
  // while it plays.
  const auto counted = [](bool withDevice) {
    DeviceFixture fixture("built-in-count-in");
    const TrackId track = fixture.addTrack(TrackKind::Audio);
    fixture.ProjectionFixture::set(track, ArmedValue{true});
    if (withDevice) {
      fixture.addDevice(track, deviceOf(dsp::testing::testTransport()));
    }
    fixture.engine.setRecordingFolder(fixture.scratch / "recordings");
    fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 512},
                                    {
                                        .inputChannels = 1,
                                        .inputLatency = 0,
                                        .outputLatency = 0,
                                    });
    fixture.engine.setCountIn(CountIn::Bar1);
    fixture.engine.setArrangementRecord(true);
    fixture.engine.play();
    CHECK(fixture.engine.playhead().countIn > 48'000);
    AudioBuffer audio = fixture.engine.process(48'000);
    CHECK(fixture.assertions.count() == 0);
    return audio;
  };
  CHECK(identical(counted(true), counted(false)));
}

TEST_CASE("stop and play on the same open device start a built-in device "
          "over",
          "[built-in][audio]") {
  for (const dsp::DeviceType *type : dsp::testing::testDevices()) {
    if (type == &dsp::testing::testNoise()) {
      // Runs on, as noise does.
      continue;
    }
    INFO(type->description().id);
    DeviceFixture fixture("built-in-replay");
    const TrackId track = fixture.addTrack(TrackKind::Midi);
    if (type->description().kind != dsp::DeviceKind::Instrument) {
      fixture.addDevice(track, toneDevice());
    }
    fixture.addNote(track, lowPitch);
    fixture.addDevice(track, deviceOf(*type));
    const AudioBuffer once = fixture.playFromStart(rate, 9'600);
    CHECK(firstSoundingFrame(once.channels.at(0)) != -1);
    fixture.engine.stop();
    // The tails are over by then: 0.12 s is the longest.
    std::ignore = fixture.engine.process(9'600);
    const AudioBuffer rest = fixture.engine.process(512);
    CHECK(dsp::testing::peak(stereo(rest)) < 1e-4F);
    fixture.engine.play(0);
    const AudioBuffer again = fixture.engine.process(9'600);
    CHECK(maxDifference(again.channels.at(0), once.channels.at(0)) < 1e-4F);
    CHECK(fixture.assertions.count() == 0);
  }
}

TEST_CASE("a built-in instrument plays the notes on their frames, from the "
          "state the document refers to",
          "[built-in][audio]") {
  DeviceFixture fixture("built-in-instrument");
  const dsp::DeviceType &synth = dsp::testing::testSynth();
  std::string readable;
  const auto loader =
      [&readable](
          const std::string &name) -> std::expected<std::string, std::string> {
    if (name == readable) {
      return "0 0 1";
    }
    return std::unexpected("no such file");
  };
  fixture.engine.setStateLoader(loader);

  const TrackId track = fixture.addTrack(TrackKind::Midi);
  Device device = deviceOf(synth, {{.parameter = "level", .real = -3.0}});
  device.stateRef = stateName('1');
  const DeviceId id = fixture.addDevice(track, device);
  // At 120 beats a minute and 48 kHz a beat is 24,000 frames.
  fixture.addClip(track, makeMidiClip(beat(0), beats(4),
                                      {
                                          makeNote(57, beat(1), beats(1), 127),
                                          makeNote(64, beat(1), beats(2), 64),
                                      }));

  constexpr std::int64_t frames = 80'000;
  dsp::testing::Performance performance{
      .input =
          {
              .left = std::vector<float>(frames),
              .right = std::vector<float>(frames),
          },
      .events =
          {
              {
                  .frame = 24'000,
                  .body = dsp::NoteOn{.pitch = 57, .velocity = 1.0F},
              },
              {
                  .frame = 24'000,
                  .body = dsp::NoteOn{.pitch = 64, .velocity = 64.0F / 127.0F},
              },
              {
                  .frame = 48'000,
                  .body = dsp::NoteOff{.pitch = 57, .velocity = 0.0F},
              },
              {
                  .frame = 72'000,
                  .body = dsp::NoteOff{.pitch = 64, .velocity = 0.0F},
              },
          },
      .values = dsp::testing::defaultValues(synth),
  };
  performance.values.front() =
      synth.description().parameters.front().toNormalised(-3.0);
  const auto playsLike = [&](std::string_view state, int blockSize) {
    performance.state = state;
    const auto alone = dsp::testing::play(synth, performance);
    const auto played = stereo(fixture.render(frames, blockSize));
    return maxDifference(played.left, alone.output.left) <= tolerance &&
           maxDifference(played.right, alone.output.right) <= tolerance &&
           dsp::testing::peak(played) > 0.1F;
  };

  // The state cannot be read: the device plays as if it had none and says so.
  CHECK(playsLike("", 512));
  auto problems = fixture.engine.deviceProblems();
  REQUIRE(problems.size() == 1);
  CHECK(problems.front().device == id);
  CHECK(problems.front().kind == DeviceProblemKind::StateNotRestored);
  CHECK(problems.front().message == "no such file");
  CHECK(!playsLike("0 0 1", 512));

  // A loader that can read it is enough.
  readable = stateName('1');
  fixture.engine.setStateLoader(loader);
  CHECK(fixture.engine.deviceProblems().empty());
  CHECK(playsLike("0 0 1", 512));
  CHECK(playsLike("0 0 1", 37));

  // Without a loader nothing can be read; other state is other sound.
  fixture.engine.setStateLoader({});
  fixture.set(id, StateValue{stateName('2')});
  REQUIRE(fixture.engine.deviceProblems().size() == 1);
  fixture.set(id, StateValue{""});
  CHECK(fixture.engine.deviceProblems().empty());
  CHECK(playsLike("", 512));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a change of state while a built-in device plays reaches it "
          "without a new graph",
          "[built-in][audio]") {
  DeviceFixture fixture("built-in-live-state");
  fixture.engine.setStateLoader(
      [](const std::string &name) -> std::expected<std::string, std::string> {
        return name.starts_with('b') ? "not numbers" : "0 1";
      });
  const TrackId track = fixture.addTrack(TrackKind::Midi);
  const DeviceId device =
      fixture.addDevice(track, deviceOf(dsp::testing::testSynth()));
  fixture.addNote(track, lowPitch);
  std::ignore = fixture.playFromStart(rate, 4'800);
  const std::uint64_t graphs = fixture.graphs(track);
  const auto amplitude = [&](double frequency) {
    std::ignore = fixture.engine.process(1'024);
    const AudioBuffer audio = fixture.engine.process(4'800);
    return fitSine(audio.channels.at(0), 0, 4'800, rate, frequency).amplitude;
  };
  CHECK(amplitude(110.0) > 0.1);
  fixture.set(device, StateValue{stateName('a')});
  // The second harmonic alone.
  CHECK(amplitude(220.0) > 0.1);
  CHECK(amplitude(110.0) < 0.01);
  // State it cannot read: an instrument that is missing is silent.
  fixture.set(device, StateValue{stateName('b')});
  CHECK(amplitude(220.0) < 0.01);
  const auto problems = fixture.engine.deviceProblems();
  REQUIRE(problems.size() == 1);
  CHECK(problems.front().kind == DeviceProblemKind::Missing);
  CHECK(problems.front().message == "the table is not a list of numbers");
  fixture.undo();
  CHECK(fixture.engine.deviceProblems().empty());
  CHECK(fixture.graphs(track) == graphs);

  // One that never had state it could read has nothing to play from.
  Device broken = deviceOf(dsp::testing::testSynth());
  broken.stateRef = stateName('b');
  const TrackId other = fixture.addTrack(TrackKind::Midi);
  const DeviceId second = fixture.addDevice(other, broken);
  fixture.addNote(other, 69);
  std::ignore = fixture.playFromStart(rate, 512);
  CHECK(amplitude(440.0) < 0.01);
  // It plays the next note once it has.
  fixture.set(second, StateValue{""});
  std::ignore = fixture.playFromStart(rate, 512);
  CHECK(amplitude(440.0) > 0.1);
  CHECK(fixture.assertions.count() == 0);
}

namespace {

/// The time of a frame that is a multiple of 100, at 120 beats a minute.
TickPosition frameTime(std::int64_t frame) { return {frame / 100 * 63}; }

/// `type` on its own with the test tone as input, its parameter `parameter`
/// moved from `first` on the given frames.
dsp::testing::Stereo
movedAlone(const dsp::DeviceType &type, std::size_t parameter, double first,
           const std::vector<std::pair<std::size_t, double>> &moves,
           std::size_t frames) {
  dsp::testing::Performance performance;
  performance.values = dsp::testing::defaultValues(type);
  performance.values.at(parameter) = first;
  const SoundingNote note{.pitch = lowPitch};
  for (std::size_t frame = 0; frame < frames; ++frame) {
    performance.input.left.push_back(
        toneSample(note, static_cast<std::int64_t>(frame), rate));
  }
  performance.input.right = performance.input.left;
  for (const auto &[frame, value] : moves) {
    performance.events.push_back({
        .frame = frame,
        .body = dsp::ParameterChange{.parameter = parameter, .value = value},
    });
  }
  return dsp::testing::play(type, performance).output;
}

} // namespace

TEST_CASE("a built-in device follows an envelope on its frames, playing and "
          "rendering, in every block size",
          "[built-in][audio][automation]") {
  constexpr std::size_t frames = 4'096;
  // The delay's gain meets the frames that it takes in, not those it puts
  // out.
  const bool delays = GENERATE(false, true);
  const dsp::DeviceType &type =
      delays ? dsp::testing::testDelay() : dsp::gainStereo();
  DeviceFixture fixture("built-in-automation");
  const TrackId track = fixture.addSoundingTrack();
  const DeviceId device = fixture.addDevice(track, deviceOf(type));
  CHECK(fixture.builtIns().plugin(DeviceId{9'999}) == nullptr);
  // Two steps, then a way down.
  fixture.automate(track, device, "gain",
                   {
                       {.time = frameTime(0), .value = 0.7},
                       {.time = frameTime(100), .value = 0.7},
                       {.time = frameTime(100), .value = 0.5},
                       {.time = frameTime(700), .value = 0.5},
                       {.time = frameTime(700), .value = 0.8},
                       {.time = frameTime(3'000), .value = 0.4},
                   });
  std::vector<std::pair<std::size_t, double>> moves{{100, 0.5}, {700, 0.8}};
  for (std::size_t frame = 704; frame < 3'000; frame += 64) {
    moves.emplace_back(
        frame, 0.8 - (0.4 * static_cast<double>(frame - 700) / 2'300.0));
  }
  moves.emplace_back(3'000, 0.4);
  const auto alone = movedAlone(
      type, type.description().indexOf("gain").value_or(0), 0.7, moves, frames);
  for (const int blockSize : {512, 37, 1'000}) {
    INFO(blockSize);
    const AudioBuffer rendered = fixture.render(frames, blockSize);
    CHECK(maxDifference(rendered.channels.at(0), alone.left) <= 4 * tolerance);
    CHECK(maxDifference(rendered.channels.at(1), alone.right) <= 4 * tolerance);
    CHECK(identical(fixture.playFromStart(rate, frames, blockSize), rendered));
  }
  // An export, which leaves out what the device delays by.
  const std::size_t delay = delays ? dsp::testing::testDelayFrames : 0;
  const auto from = static_cast<std::ptrdiff_t>(delay);
  const auto render =
      fixture.engine.startRender({.sampleRate = rate, .blockSize = 512}, 0);
  const AudioBuffer exported =
      render->next(static_cast<std::int64_t>(frames - delay));
  CHECK(maxDifference(exported.channels.at(0),
                      std::vector(alone.left.begin() + from,
                                  alone.left.end())) <= 4 * tolerance);
  CHECK(maxDifference(exported.channels.at(1),
                      std::vector(alone.right.begin() + from,
                                  alone.right.end())) <= 4 * tolerance);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("an automated parameter of a built-in device obeys overrides, holds "
          "and edits as a hosted plugin's does",
          "[built-in][automation]") {
  DeviceFixture fixture("built-in-automation-rules");
  const TrackId track = fixture.addSoundingTrack();
  const DeviceId device = fixture.addDevice(track, deviceOf(pairType()));
  const auto store = [&](const char *parameter, double value) {
    fixture.set(device,
                ParameterSettingValue{{.id = parameter, .value = value}});
  };
  store("both", 0.25);
  // The parameter on the left, and on the right what the content was made
  // from, which automation leaves alone.
  const auto plays = [&](double value, double content) {
    const auto audio = fixture.engine.process(1'000);
    return std::abs(audio.channels.at(0).back() - value) < tolerance &&
           std::abs(audio.channels.at(1).back() - content) < tolerance;
  };
  const auto shown = [&] {
    return fixture.engine.deviceParameters(device).front();
  };
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 256});
  fixture.engine.play();
  CHECK(plays(0.25, 0.25));
  const std::uint64_t graphs = fixture.graphs(track);

  const EnvelopeId envelope =
      fixture.automate(track, device, "both", {{.time = {0}, .value = 0.75}});
  // Until a block has run it is where it was.
  CHECK(shown().value == 0.25);
  CHECK(plays(0.75, 0.25));
  CHECK(shown().value == 0.75);
  CHECK(shown().restValue == 0.25);
  CHECK(shown().text ==
        dsp::valueText(pairType().description().parameters.front(), 0.75));
  // Overridden, edited meanwhile and enabled again.
  fixture.engine.setAutomationSuspended({envelope});
  CHECK(shown().value == 0.25);
  CHECK(plays(0.25, 0.25));
  store("both", 0.5);
  CHECK(plays(0.5, 0.5));
  fixture.engine.setAutomationSuspended({});
  CHECK(plays(0.75, 0.5));
  // An edit does not get in the way of the envelope.
  store("both", 0.125);
  CHECK(plays(0.75, 0.125));
  CHECK(shown().restValue == 0.125);
  // Held, as while a session clip has the track.
  fixture.engine.setAutomationHeld({{.envelope = envelope, .value = 0.625}});
  CHECK(plays(0.625, 0.125));
  fixture.engine.setAutomationHeld({});
  CHECK(plays(0.75, 0.125));
  // Other points for the same parameter.
  fixture.edit(SetEnvelopePoints{
      .envelope = envelope,
      .points = {{.time = {0}, .value = 1.0}},
  });
  CHECK(plays(1.0, 0.125));

  // Bypassed it passes its input on, and comes back where the envelope is by
  // then.
  fixture.set(device, BypassedValue{true});
  CHECK(!plays(1.0, 0.125));
  fixture.edit(SetEnvelopePoints{
      .envelope = envelope,
      .points = {{.time = {0}, .value = 0.875}},
  });
  std::ignore = fixture.engine.process(1'000);
  fixture.set(device, BypassedValue{false});
  CHECK(plays(0.875, 0.125));

  // Without the envelope, what is stored holds again.
  fixture.edit(RemoveEnvelope{envelope});
  CHECK(plays(0.125, 0.125));
  CHECK(shown().value == 0.125);
  // Nothing of it needed a new graph, and nothing of it is a change of the
  // device's own.
  CHECK(fixture.graphs(track) == graphs);
  CHECK(fixture.engine.devicesMovedByAutomation().empty());
  CHECK(fixture.engine.takeTouchedParameters().empty());
  CHECK(fixture.engine.devicesWithChangedState().empty());
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("an automated parameter of a built-in device is shown as it plays "
          "after a new start, an export and an override that no block saw",
          "[built-in][automation]") {
  DeviceFixture fixture("built-in-automation-shown");
  const TrackId track = fixture.addSoundingTrack();
  const DeviceId device = fixture.addDevice(track, gainTool());
  const EnvelopeId envelope =
      fixture.automate(track, device, "invert-left",
                       {
                           {.time = frameTime(0), .value = 0.0},
                           {.time = frameTime(2'000), .value = 0.0},
                           {.time = frameTime(2'000), .value = 1.0},
                       });
  const auto shown = [&] {
    const auto parameters = fixture.engine.deviceParameters(device);
    const auto found = std::ranges::find(parameters, std::string("invert-left"),
                                         &DeviceParameter::id);
    REQUIRE(found != parameters.end());
    return found->value;
  };
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 256});
  fixture.engine.play();
  std::ignore = fixture.engine.process(4'096);
  REQUIRE(shown() == 1.0);

  // At the start the envelope is at the stored value, so the device is given
  // nothing.
  fixture.engine.stop();
  fixture.engine.play(0);
  std::ignore = fixture.engine.process(1'024);
  CHECK(shown() == 0.0);

  fixture.engine.stop();
  std::ignore = fixture.render(4'096);
  fixture.engine.play(0);
  std::ignore = fixture.engine.process(1'024);
  CHECK(shown() == 0.0);

  std::ignore = fixture.engine.process(4'096);
  REQUIRE(shown() == 1.0);
  fixture.engine.setAutomationSuspended({envelope});
  fixture.engine.setAutomationSuspended({});
  std::ignore = fixture.engine.process(1'024);
  CHECK(shown() == 1.0);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a built-in device comes back from a bypass where its envelope has "
          "moved to",
          "[built-in][audio][automation]") {
  DeviceFixture fixture("built-in-automation-bypass");
  const TrackId track = fixture.addSoundingTrack();
  const DeviceId device = fixture.addDevice(track, gainTool());
  fixture.automate(track, device, "gain",
                   {
                       {.time = frameTime(0), .value = 0.8},
                       {.time = frameTime(20'000), .value = 0.4},
                   });
  const auto lastFrames = [&](bool bypassed) {
    fixture.engine.stop();
    fixture.engine.play(0);
    std::ignore = fixture.engine.process(512);
    fixture.set(device, BypassedValue{bypassed});
    std::ignore = fixture.engine.process(4'096);
    fixture.set(device, BypassedValue{false});
    // Until the fade and the tool's own ramp are long over.
    std::ignore = fixture.engine.process(8'192);
    return fixture.engine.process(2'048);
  };
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 256});
  const AudioBuffer never = lastFrames(false);
  const AudioBuffer returned = lastFrames(true);
  REQUIRE(dsp::testing::peak(stereo(never)) > 0.01F);
  CHECK(maxDifference(returned.channels.at(0), never.channels.at(0)) <=
        4 * tolerance);
  CHECK(maxDifference(returned.channels.at(1), never.channels.at(1)) <=
        4 * tolerance);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("an automated parameter of a built-in device waits with the music "
          "in a count-in and while stopped",
          "[built-in][automation][recording]") {
  DeviceFixture fixture("built-in-automation-waits");
  const TrackId track = fixture.addSoundingTrack();
  const DeviceId device = fixture.addDevice(track, deviceOf(pairType()));
  fixture.automate(track, device, "both",
                   {
                       {.time = frameTime(0), .value = 0.25},
                       {.time = frameTime(6'000), .value = 1.0},
                   });
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 512});
  fixture.engine.setRecordingFolder(fixture.scratch / "recordings");
  const TrackId armed = fixture.addTrack(TrackKind::Audio);
  fixture.ProjectionFixture::set(
      armed, InputValue{AudioInput{.channel = 0, .stereo = false}});
  fixture.ProjectionFixture::set(armed, MonitoringValue{Monitoring::Off});
  fixture.ProjectionFixture::set(armed, ArmedValue{true});
  fixture.engine.setCountIn(CountIn::Bar1);
  fixture.engine.setArrangementRecord(true);
  fixture.engine.play(0);
  const auto shown = [&] {
    return fixture.engine.deviceParameters(device).front().value;
  };
  const std::int64_t countIn = fixture.engine.playhead().countIn;
  REQUIRE(countIn == 96'000);
  std::ignore = fixture.engine.process(countIn);
  CHECK(shown() == 0.25);
  std::ignore = fixture.engine.process(8'192);
  CHECK(shown() == 1.0);
  fixture.engine.stop();
  std::ignore = fixture.engine.process(1'024);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("an envelope that a built-in device cannot follow is kept and plays "
          "nothing",
          "[built-in][automation]") {
  DeviceFixture fixture("built-in-automation-unknown");
  const TrackId track = fixture.addSoundingTrack();
  const DeviceId tool = fixture.addDevice(track, gainTool());
  const EnvelopeId later =
      fixture.automate(track, tool, "later", {{.time = {0}, .value = 0.1}});
  CHECK(fixture.rendersTone(1.0F, 1.0F));
  CHECK(fixture.engine.deviceProblems().empty());
  // Beside one that it does follow.
  fixture.automate(track, tool, "invert-left", {{.time = {0}, .value = 1.0}});
  CHECK(fixture.rendersTone(-1.0F, 1.0F));
  CHECK(findEnvelope(fixture.project(), later).envelope != nullptr);

  // One that no automation may move stays where it is.
  const DeviceId pair = fixture.addDevice(track, deviceOf(pairType()));
  fixture.automate(track, pair, "fixed", {{.time = {0}, .value = 1.0}});
  std::ignore = fixture.playFromStart(rate, 1'024);
  CHECK(fixture.engine.deviceParameters(pair).back().value == 0.0);

  // A device that does not play for a setting it does not know still passes
  // its input on, and what is automated of it is ready when it can.
  fixture.edit(RemoveDevice{pair});
  fixture.set(tool, ParameterSettingValue{{.id = "newer", .value = 0.5}});
  CHECK(fixture.rendersTone(1.0F, 1.0F));
  CHECK(fixture.engine.deviceProblems().size() == 1);
  fixture.undo();
  CHECK(fixture.rendersTone(-1.0F, 1.0F));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("automation above the last choice of a list holds that, and makes "
          "no content",
          "[built-in][automation]") {
  DeviceFixture fixture("built-in-automation-choice");
  const TrackId track = fixture.addTrack(TrackKind::Midi);
  const DeviceId synth =
      fixture.addDevice(track, deviceOf(dsp::testing::testSynth()));
  fixture.addNote(track, lowPitch);
  const auto *plugin = fixture.builtIns().plugin(synth);
  REQUIRE(plugin != nullptr);
  const auto content = plugin->content();
  const AudioBuffer plain = fixture.render();
  const EnvelopeId envelope =
      fixture.automate(track, synth, "shape",
                       {
                           {.time = frameTime(0), .value = 0.0},
                           {.time = frameTime(1'000), .value = 1.0},
                       });
  CHECK(identical(fixture.render(), plain));
  CHECK(identical(fixture.playFromStart(rate, 4'096), plain));
  CHECK(plugin->content() == content);
  const auto shape = fixture.engine.deviceParameters(synth).back();
  CHECK(shape.value == 1.0);
  CHECK(shape.text == "Octave");
  CHECK(shape.restValue == 0.0);
  fixture.edit(RemoveEnvelope{envelope});
  std::ignore = fixture.engine.process(512);
  CHECK(fixture.engine.deviceParameters(synth).back().text == "Plain");
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("automation that a block has no room for arrives with the next, "
          "and costs no note",
          "[built-in][automation]") {
  constexpr int blockSize = 2'048;
  DeviceFixture fixture("built-in-automation-full");
  const TrackId track = fixture.addTrack(TrackKind::Midi);
  const DeviceId synth =
      fixture.addDevice(track, deviceOf(dsp::testing::testSynth()));
  // A note that ends where there is no more room.
  fixture.addClip(track,
                  makeMidiClip(beat(0), beats(8),
                               {
                                   makeNote(lowPitch, frameTime(0),
                                            {frameTime(1'900).ticks}, 127),
                               }));
  // 254 parameters that move every 64 frames are twice as many moves as a
  // block takes.
  constexpr std::size_t moving = dsp::testing::testSynthParameters - 2;
  const auto described = dsp::testing::testSynth().description().parameters;
  for (const dsp::ParameterInfo &info : described.subspan(1, moving)) {
    fixture.automate(track, synth, std::string(info.id),
                     {
                         {.time = frameTime(0), .value = 0.0},
                         {.time = frameTime(2'000), .value = 0.5},
                     });
  }
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = blockSize});
  fixture.engine.play();
  const auto arrived = [&] {
    return std::ranges::count(fixture.engine.deviceParameters(synth), 0.5,
                              &DeviceParameter::value);
  };
  std::ignore = fixture.engine.process(blockSize);
  CHECK(arrived() < std::ssize(described) - 2);
  const auto after = fixture.engine.process(blockSize).channels.at(0);
  CHECK(arrived() == std::ssize(described) - 2);
  // The note's 5 ms are over.
  CHECK(std::ranges::all_of(after | std::views::drop(240),
                            [](float sample) { return sample == 0.0F; }));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a block with more events than there is room for loses no edit and "
          "leaves no note hanging",
          "[built-in][audio]") {
  DeviceFixture fixture("built-in-full");
  const DeviceId device = fixture.addDevice(
      fixture.addTrack(TrackKind::Midi), deviceOf(dsp::testing::testSynth()));
  internal::BuiltInPlugin *plugin = fixture.builtIns().plugin(device);
  REQUIRE(plugin != nullptr);
  constexpr int frames = 480;
  plugin->initialise({
      .startTime = {},
      .sampleRate = rate,
      .blockSizeSamples = frames,
  });
  juce::AudioBuffer<float> buffer(2, frames);
  const auto next = [&](tracktion::MidiMessageArray *messages) {
    buffer.clear();
    plugin->applyToBuffer(contextFor(&buffer, messages));
    return buffer.getMagnitude(0, frames);
  };
  const auto add = [](tracktion::MidiMessageArray &messages,
                      const juce::MidiMessage &message) {
    messages.addMidiMessage(message, 0.0, tracktion::MPESourceID{});
  };
  tracktion::MidiMessageArray none;
  tracktion::MidiMessageArray start;
  add(start, juce::MidiMessage::noteOn(1, 57, juce::uint8{127}));
  CHECK(next(&start) > 0.1F);
  // So many that the end of the note finds no room.
  tracktion::MidiMessageArray many;
  for (std::size_t count = 0; count < internal::BuiltInPlugin::eventRoom +
                                          dsp::testing::testSynthParameters;
       ++count) {
    add(many, juce::MidiMessage::controllerEvent(1, 74, 64));
  }
  tracktion::MidiMessageArray last = many;
  add(last, juce::MidiMessage::noteOff(1, 57));
  CHECK(next(&last) > 0.1F);
  // Every note ends a block later instead, within 5 ms.
  CHECK(next(&none) > 0.0F);
  CHECK(next(&none) == 0.0F);

  // Edits of the document always find room.
  CHECK(next(&start) > 0.1F);
  auto stored = plugin->stored();
  std::ranges::fill(stored.values, 0.0);
  plugin->store(stored);
  CHECK(next(&many) > 0.0F);
  CHECK(next(&none) == 0.0F);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a built-in device is told where the music is", "[built-in]") {
  DeviceFixture fixture("built-in-transport");
  const TrackId track = fixture.addSoundingTrack();
  fixture.addDevice(track, deviceOf(dsp::testing::testTransport()));
  fixture.setTempo(9'000);
  const auto checkBlocks = [&](const AudioBuffer &audio, double tempo) {
    for (std::size_t block = 0; block < 4; ++block) {
      const double position =
          static_cast<double>(block * 512) / rate * tempo / 60.0;
      CHECK(std::abs(audio.channels.at(0).at(block * 512) - position) < 1e-5);
      CHECK(audio.channels.at(1).at(block * 512) == static_cast<float>(tempo));
    }
  };
  checkBlocks(fixture.playFromStart(rate, 2'048), 90.0);
  // A project that is set anew brings its own tempo.
  const Document other;
  fixture.engine.setProject(other.project(), fixture.scratch);
  fixture.engine.setProject(fixture.project(), fixture.scratch);
  checkBlocks(fixture.playFromStart(rate, 2'048), 90.0);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a built-in device that delays is told where its output is heard",
          "[built-in]") {
  DeviceFixture fixture("built-in-late-transport");
  const TrackId track = fixture.addSoundingTrack();
  fixture.addDevice(track, deviceOf(dsp::testing::testLateTransport()));
  const AudioBuffer audio = fixture.playFromStart(rate, 2'048);
  // The arrangement's frame f is heard on frame f + 100, so the output of the
  // first block starts 100 frames before the arrangement.
  constexpr double late = dsp::testing::testDelayFrames;
  for (std::size_t block = 0; block < 4; ++block) {
    const double position =
        (static_cast<double>(block * 512) - late) / rate * 2.0;
    CHECK(std::abs(audio.channels.at(0).at(block * 512) - position) < 1e-5);
  }
  CHECK(audio.channels.at(0).front() < 0.0F);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("playing, rendering and a saved and loaded project sound alike "
          "for every built-in and test device",
          "[built-in][format][audio]") {
  constexpr std::int64_t frames = 24'000;
  unsigned seed = 1;
  std::vector<const dsp::DeviceType *> types;
  std::ranges::copy(dsp::builtInDevices(), std::back_inserter(types));
  std::ranges::copy(dsp::testing::testDevices(), std::back_inserter(types));
  for (const dsp::DeviceType *type : types) {
    INFO(type->description().id);
    DeviceFixture fixture("built-in-file-" +
                          std::string(type->description().id));
    const TrackId track = fixture.addTrack(TrackKind::Midi);
    if (type->description().kind != dsp::DeviceKind::Instrument) {
      fixture.addDevice(track, toneDevice());
    }
    fixture.addNote(track, lowPitch);
    Device device = deviceOf(*type);
    const auto values = dsp::testing::randomValues(*type, seed++);
    for (const auto &[info, value] :
         std::views::zip(type->description().parameters, values)) {
      device.parameters.push_back({.id = std::string(info.id), .value = value});
    }
    std::ranges::sort(device.parameters, {}, &ParameterValue::id);
    fixture.addDevice(track, device);

    const AudioBuffer rendered = fixture.render(frames);
    CHECK(firstSoundingFrame(rendered.channels.at(0)) != -1);
    CHECK(identical(fixture.playFromStart(rate, frames), rendered));
    CHECK(identical(fixture.render(frames), rendered));
    const AudioBuffer smallBlocks = fixture.render(frames, 37);
    CHECK(maxDifference(smallBlocks.channels.at(0), rendered.channels.at(0)) <=
          tolerance);

    lina::format::PosixFileSystem files;
    lina::format::ProjectFolder folder(files, fixture.scratch / "project");
    REQUIRE(folder.create().has_value());
    const auto image =
        lina::format::writeDocument(fixture.document, "LINA test");
    REQUIRE(image.has_value());
    REQUIRE(folder.save(*image).has_value());
    const auto loaded = folder.load();
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->document.project() == fixture.project());
    fixture.engine.setProject(loaded->document.project(), fixture.scratch);
    CHECK(identical(fixture.render(frames), rendered));
    CHECK(fixture.assertions.count() == 0);
  }
}

TEST_CASE("built-in devices kept in step with generated commands are those "
          "built from scratch",
          "[built-in][oracle]") {
  DeviceFixture fixture("built-in-oracle");
  Engine fresh({.storageFolder = fixture.scratch / "fresh"});
  registerTestPlugins(fresh);
  auto &others = internal::TracktionAccess::builtInDevices(fresh);
  others.add(dsp::testing::testSynth());
  others.add(dsp::testing::testDelay());
  Device later = gainTool();
  later.plugin.identifier = "from-the-future";

  const TrackId track = fixture.addTrack(TrackKind::Midi);
  fixture.addDevice(track, deviceOf(dsp::testing::testSynth()));
  fixture.addDevice(fixture.addTrack(TrackKind::Return), gainTool());
  lina::model::testing::CommandGenerator generator{
      77,
      {
          .instruments = {deviceOf(dsp::testing::testSynth())},
          .effects =
              {
                  gainTool({{.parameter = "gain", .real = -6.0}}),
                  deviceOf(dsp::testing::testDelay()),
                  later,
              },
          .mediaPaths = {},
          .parameterIds = {"gain", "level", "width", "later"},
      }};
  int compared = 0;
  std::size_t troubled = 0;
  std::size_t mostDevices = 0;
  for (int step = 0; step < 3'000; ++step) {
    const Command command = generator.next(fixture.project());
    if (!std::holds_alternative<AddDevice>(command) &&
        !std::holds_alternative<RemoveDevice>(command) &&
        !std::holds_alternative<MoveDevice>(command) &&
        !std::holds_alternative<SetDeviceProperty>(command)) {
      continue;
    }
    auto changes = fixture.document.perform("generated", command);
    if (changes && generator.rarely(4)) {
      fixture.engine.applyChanges(fixture.project(), *changes);
      changes = fixture.document.undo();
    }
    if (!changes) {
      continue;
    }
    fixture.engine.applyChanges(fixture.project(), *changes);
    fresh.setProject(fixture.project(), fixture.scratch);
    ++compared;
    REQUIRE(describeEdit(fixture.engine) == describeEdit(fresh));
    const auto problems = fixture.engine.deviceProblems();
    REQUIRE(problems == fresh.deviceProblems());
    troubled += problems.empty() ? 0 : 1;
    std::size_t devices = 0;
    for (const auto *list :
         {&fixture.project().tracks, &fixture.project().returns}) {
      for (const Track &each : *list) {
        for (const Device &device : each.devices) {
          ++devices;
          REQUIRE(fixture.engine.deviceParameters(device.id) ==
                  fresh.deviceParameters(device.id));
        }
      }
    }
    mostDevices = std::max(mostDevices, devices);
  }
  INFO(compared << " compared, " << troubled << " with problems, at most "
                << mostDevices << " devices");
  CHECK(compared > 100);
  CHECK(troubled > 10);
  CHECK(mostDevices > 5);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("MIDI messages reach an instrument as the events they are",
          "[built-in]") {
  using juce::MidiMessage;
  const auto is = [](const MidiMessage &message, const auto &expected) {
    const auto event = internal::deviceEvent(message);
    const auto *body =
        event ? std::get_if<std::decay_t<decltype(expected)>>(&*event)
              : nullptr;
    return body != nullptr && *body == expected;
  };
  CHECK(is(MidiMessage::noteOn(1, 60, juce::uint8{127}),
           dsp::NoteOn{.pitch = 60, .velocity = 1.0F}));
  CHECK(is(MidiMessage::noteOff(1, 61, juce::uint8{127}),
           dsp::NoteOff{.pitch = 61, .velocity = 1.0F}));
  // A note-on of velocity 0 is a note-off.
  CHECK(is(MidiMessage(0x90, 62, 0),
           dsp::NoteOff{.pitch = 62, .velocity = 0.0F}));
  CHECK(is(MidiMessage::aftertouchChange(1, 63, 127),
           dsp::KeyPressure{.pitch = 63, .value = 1.0F}));
  CHECK(is(MidiMessage::channelPressureChange(1, 127),
           dsp::ChannelPressure{.value = 1.0F}));
  CHECK(is(MidiMessage::pitchWheel(1, 0), dsp::PitchBend{.value = -1.0F}));
  CHECK(is(MidiMessage::pitchWheel(1, 8'192), dsp::PitchBend{.value = 0.0F}));
  CHECK(is(MidiMessage::pitchWheel(1, 16'383), dsp::PitchBend{.value = 1.0F}));
  CHECK(is(MidiMessage::controllerEvent(1, 74, 127),
           dsp::ControllerChange{.controller = 74, .value = 1.0F}));
  CHECK(is(MidiMessage::allNotesOff(1), dsp::AllNotesOff{}));
  CHECK(is(MidiMessage::allSoundOff(1), dsp::AllSoundOff{}));
  // Each on its channel, counted from 0.
  CHECK(is(MidiMessage::noteOn(16, 60, juce::uint8{127}),
           dsp::NoteOn{.pitch = 60, .velocity = 1.0F, .channel = 15}));
  CHECK(is(MidiMessage::noteOff(3, 61, juce::uint8{127}),
           dsp::NoteOff{.pitch = 61, .velocity = 1.0F, .channel = 2}));
  CHECK(is(MidiMessage::aftertouchChange(3, 63, 127),
           dsp::KeyPressure{.pitch = 63, .value = 1.0F, .channel = 2}));
  CHECK(is(MidiMessage::channelPressureChange(3, 127),
           dsp::ChannelPressure{.value = 1.0F, .channel = 2}));
  CHECK(is(MidiMessage::pitchWheel(3, 0),
           dsp::PitchBend{.value = -1.0F, .channel = 2}));
  CHECK(is(MidiMessage::controllerEvent(3, 74, 127), dsp::ControllerChange{
                                                         .controller = 74,
                                                         .value = 1.0F,
                                                         .channel = 2,
                                                     }));
  CHECK(!internal::deviceEvent(MidiMessage::programChange(1, 5)).has_value());
}

TEST_CASE("the plugin of a built-in device says what it is, and leaves "
          "alone what it cannot play",
          "[built-in]") {
  DeviceFixture fixture("built-in-plugin");
  const TrackId track = fixture.addSoundingTrack();
  const auto pluginOf = [&](const dsp::DeviceType &type) {
    return fixture.builtIns().plugin(fixture.addDevice(track, deviceOf(type)));
  };
  auto *tool = pluginOf(dsp::gainStereo());
  auto *delay = pluginOf(dsp::testing::testDelay());
  auto *decay = pluginOf(dsp::testing::testDecay());
  REQUIRE(tool != nullptr);
  REQUIRE(delay != nullptr);
  REQUIRE(decay != nullptr);
  CHECK(tool->getName() == "LINA built-in device");
  CHECK(tool->getSelectableDescription() == "LINA built-in device");
  CHECK(tool->getPluginType() == internal::BuiltInPlugin::xmlTypeName);
  CHECK(!tool->isSynth());
  CHECK(!tool->takesMidiInput());
  CHECK(tool->noTail());
  CHECK(!tool->producesAudioWhenNoAudioInput());
  CHECK(tool->getNumOutputChannelsGivenInputs(1) == 2);
  CHECK(tool->getLatencySeconds() == 0.0);
  CHECK(delay->getLatencySeconds() > 0.0);
  // One that sounds on is run after its input has ended.
  CHECK(!decay->noTail());
  CHECK(decay->producesAudioWhenNoAudioInput());

  // A plugin nothing has been attached to, as the engine may make one.
  auto &edit = internal::TracktionAccess::edit(fixture.engine);
  const auto made =
      edit.getPluginCache().createNewPlugin(internal::BuiltInPlugin::create());
  auto *bare = dynamic_cast<internal::BuiltInPlugin *>(made.get());
  REQUIRE(bare != nullptr);
  CHECK(bare->type() == nullptr);
  CHECK(!bare->isSynth());
  CHECK(bare->getLatencySeconds() == 0.0);
  CHECK(bare->getTailLength() == 0.0);
  bare->initialise(
      {.startTime = {}, .sampleRate = rate, .blockSizeSamples = 64});
  juce::AudioBuffer<float> buffer(2, 64);
  buffer.clear();
  buffer.setSample(0, 3, 0.5F);
  bare->applyToBuffer(contextFor(&buffer));
  CHECK(buffer.getSample(0, 3) == 0.5F);
  bare->applyToBuffer(contextFor(nullptr));
  // An instrument that is handed no notes at all, and a device no one knows.
  auto &synth = *fixture.builtIns().plugin(fixture.addDevice(
      fixture.addTrack(TrackKind::Midi), deviceOf(dsp::testing::testSynth())));
  synth.initialise({
      .startTime = {},
      .sampleRate = rate,
      .blockSizeSamples = 64,
  });
  buffer.clear();
  synth.applyToBuffer(contextFor(&buffer));
  CHECK(buffer.getMagnitude(0, 64) == 0.0F);
  // A message that asks nothing of an instrument is passed over.
  tracktion::MidiMessageArray messages;
  messages.addMidiMessage(juce::MidiMessage::programChange(1, 5), 0.0,
                          tracktion::MPESourceID{});
  messages.addMidiMessage(juce::MidiMessage::noteOn(1, 100, juce::uint8{127}),
                          0.0, tracktion::MPESourceID{});
  synth.applyToBuffer(contextFor(&buffer, &messages));
  CHECK(buffer.getMagnitude(0, 64) > 0.0F);
  CHECK(fixture.builtIns().parameters(DeviceId{9'999}).empty());
  CHECK(!fixture.builtIns()
             .parameterFromText(DeviceId{9'999}, "gain", "0")
             .has_value());
  CHECK(!fixture.builtIns().problem(DeviceId{9'999}).has_value());
  juce::AudioBuffer<float> oneChannel(1, 64);
  oneChannel.clear();
  tool->applyToBuffer(contextFor(&oneChannel));
  CHECK(oneChannel.getMagnitude(0, 64) == 0.0F);
  CHECK(fixture.assertions.count() == 0);
}
