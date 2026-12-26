// SPDX-License-Identifier: GPL-3.0-or-later
//
// Devices played by hosted plugins (docs/design/15-plugin-hosting.md): LINA's
// own VST3 and LV2 test plugins, found by a scan, in documents built through
// commands. Audio is checked by offline render against values in closed
// form: the LV2 tone writes its level (0.5) on every frame, the LV2 gain
// multiplies by 2 v for a normalised value v, and so does the VST3 gain.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/hosted_plugins.hpp"
#include "lina/engine/internal/plugin_scan.hpp"
#include "lina/engine/internal/tracktion_access.hpp"
#include "lina/engine/plugin_scanner.hpp"
#include "plugin_fixture.hpp"
#include "projection_fixture.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// JUCE's own, declared in none of its headers: runs one message that waits
// for the message thread, and says whether there was one.
namespace juce::detail {
bool dispatchNextMessageOnSystemQueue(bool returnIfNoPendingMessages);
} // namespace juce::detail

namespace {

using namespace lina::engine;
using namespace lina::engine::testing;
using namespace lina::model;
using lina::model::testing::beat;
using lina::model::testing::beats;
namespace te = tracktion;

constexpr double rate = 48'000.0;
constexpr std::int64_t frames = 2'048;
constexpr float toneLevel = 0.5F;

/// The devices the engine reports changes of their plugin's own for.
std::vector<DeviceId> changedDevices(const Engine &engine) {
  std::vector<DeviceId> devices;
  for (const DeviceStateChange &change : engine.devicesWithChangedState()) {
    devices.push_back(change.device);
  }
  return devices;
}

/// A state file's name: 64 hexadecimal digits, as the document requires.
std::string stateName(char digit) { return std::string(64, digit) + ".bin"; }

/// An editor host that opens no window and remembers what it was asked.
class FakeEditorHost final : public internal::EditorHost {
public:
  struct Log {
    std::vector<std::string> opened;
    std::vector<std::string> retitled;
    int raised = 0;
    int closed = 0;
    std::function<void()> lastClosed;
  };

  explicit FakeEditorHost(std::shared_ptr<Log> log, bool works = true)
      : log_(std::move(log)), works_(works) {}

  std::unique_ptr<internal::EditorWindow>
  open([[maybe_unused]] juce::AudioProcessor &processor,
       const std::string &title, std::function<void()> closed) override {
    if (!works_) {
      return nullptr;
    }
    log_->opened.push_back(title);
    log_->lastClosed = std::move(closed);
    return std::make_unique<Window>(log_);
  }

private:
  class Window final : public internal::EditorWindow {
  public:
    explicit Window(std::shared_ptr<Log> log) : log_(std::move(log)) {}
    ~Window() override { ++log_->closed; }
    Window(const Window &) = delete;
    Window &operator=(const Window &) = delete;
    Window(Window &&) = delete;
    Window &operator=(Window &&) = delete;

    void retitle(const std::string &title) override {
      log_->retitled.push_back(title);
    }
    void raise() override { ++log_->raised; }

  private:
    std::shared_ptr<Log> log_;
  };

  std::shared_ptr<Log> log_;
  bool works_;
};

struct HostedFixture : ProjectionFixture {
  explicit HostedFixture(std::string_view name, bool withCatalog = true)
      : ProjectionFixture(name) {
    const auto plugins = scratch / "plugins";
    catalog = PluginScanner(
                  testScannerConfig(
                      plugins,
                      copyTestPlugins(
                          plugins, {lina::engine::testing::vst3Gain, lv2Test})))
                  .scan({});
    REQUIRE(catalog.failed.empty());
    REQUIRE(catalog.plugins.size() == 3);
    if (withCatalog) {
      engine.setPluginCatalog(catalog);
    }
  }

  [[nodiscard]] const PluginInfo &plugin(std::string_view format,
                                         std::string_view name) const {
    const auto found =
        std::ranges::find_if(catalog.plugins, [&](const PluginInfo &info) {
          return info.descriptor.format == format &&
                 info.descriptor.name == name;
        });
    REQUIRE(found != catalog.plugins.end());
    return *found;
  }

  [[nodiscard]] Device device(std::string_view format, std::string_view name,
                              std::vector<ParameterValue> parameters = {},
                              std::string state = {}) const {
    const PluginInfo &info = plugin(format, name);
    Device device;
    device.role = info.role;
    device.plugin = info.descriptor;
    device.parameters = std::move(parameters);
    device.stateRef = std::move(state);
    return device;
  }

  [[nodiscard]] Device tone() const { return device("LV2", "LINA test tone"); }
  [[nodiscard]] Device vst3Gain(double value) const {
    return device("VST3", "LINA test VST3 gain", {{.id = "1", .value = value}});
  }

  /// A MIDI track whose chain starts with the LV2 tone.
  TrackId addLv2ToneTrack() {
    const TrackId track = addTrack(TrackKind::Midi);
    addDevice(track, tone());
    return track;
  }

  /// Every sample of a render of the arrangement from the start.
  std::vector<float> render() {
    const AudioBuffer audio = engine.renderOffline({
        .format = {.sampleRate = rate, .blockSize = 512},
        .startFrame = 0,
        .frameCount = frames,
    });
    std::vector<float> samples;
    for (const auto &channel : audio.channels) {
      samples.insert(samples.end(), channel.begin(), channel.end());
    }
    return samples;
  }

  /// True when every sample of a render is `level`.
  bool rendersFlat(float level) {
    const auto samples = render();
    return std::ranges::all_of(samples, [level](float sample) {
      return std::abs(sample - level) < 1e-6F;
    });
  }

  juce::AudioPluginInstance &instance(DeviceId device) {
    const auto &devices =
        internal::TracktionAccess::projection(engine).devices();
    auto *external =
        dynamic_cast<te::ExternalPlugin *>(devices.at(device).plugin.get());
    REQUIRE(external != nullptr);
    REQUIRE(external->getAudioPluginInstance() != nullptr);
    return *external->getAudioPluginInstance();
  }

  PluginCatalog catalog;
};

} // namespace

TEST_CASE("hosted VST3 and LV2 plugins play in a chain, set by their own "
          "parameter identifiers") {
  HostedFixture fixture("hosted-chain");
  const TrackId track = fixture.addLv2ToneTrack();
  CHECK(fixture.rendersFlat(toneLevel));

  // LV2 gain at 0.75 (x1.5), VST3 gain at 0.25 (x0.5); a value for a
  // parameter the plugin does not have changes nothing.
  const DeviceId lv2 =
      fixture.addDevice(track, fixture.device("LV2", "LINA test gain",
                                              {
                                                  {.id = "gain", .value = 0.75},
                                                  {.id = "nope", .value = 1.0},
                                              }));
  const DeviceId vst3 = fixture.addDevice(track, fixture.vst3Gain(0.25));
  CHECK(fixture.engine.deviceProblems().empty());
  CHECK(fixture.rendersFlat(toneLevel * 1.5F * 0.5F));

  fixture.edit(SetDeviceProperty{
      .device = vst3,
      .property = ParameterSettingValue{{.id = "1", .value = 0.5}},
  });
  CHECK(fixture.rendersFlat(toneLevel * 1.5F));

  // Bypassed, a hosted device passes its input through.
  fixture.edit(
      SetDeviceProperty{.device = lv2, .property = BypassedValue{true}});
  CHECK(fixture.rendersFlat(toneLevel));

  // Forgetting a value leaves the plugin where it is.
  fixture.edit(SetDeviceProperty{
      .device = vst3,
      .property = ParameterSettingValue{{.id = "1", .value = {}}},
  });
  CHECK(fixture.rendersFlat(toneLevel));
}

TEST_CASE("a hosted plugin's parameters are listed for a generic panel") {
  HostedFixture fixture("hosted-parameters");
  const TrackId track = fixture.addLv2ToneTrack();
  const DeviceId vst3 = fixture.addDevice(track, fixture.vst3Gain(0.25));
  const DeviceId lv2 =
      fixture.addDevice(track, fixture.device("LV2", "LINA test gain",
                                              {{.id = "gain", .value = 0.75}}));

  const auto vst3Parameters = fixture.engine.deviceParameters(vst3);
  REQUIRE(vst3Parameters.size() == 2);
  // A stepped parameter gives its number of values.
  CHECK(vst3Parameters.back().id == "2");
  CHECK(vst3Parameters.back().name == "Mode");
  CHECK(vst3Parameters.back().steps == 3);
  CHECK(vst3Parameters.front() == DeviceParameter{.id = "1",
                                                  .name = "Gain",
                                                  .label = "",
                                                  .value = 0.25,
                                                  .restValue = 0.25,
                                                  .defaultValue = 0.5,
                                                  .text = "0.50",
                                                  .steps = 0,
                                                  .automatable = true,
                                                  .choices = {}});

  const auto lv2Parameters = fixture.engine.deviceParameters(lv2);
  REQUIRE(lv2Parameters.size() == 1);
  CHECK(lv2Parameters.front().id == "gain");
  CHECK(lv2Parameters.front().name == "Gain");
  CHECK(lv2Parameters.front().value == Catch::Approx(0.75));
  CHECK(lv2Parameters.front().defaultValue == Catch::Approx(0.5));

  // A device that is not hosted has none.
  CHECK(fixture.engine.deviceParameters(DeviceId{9999}).empty());
}

TEST_CASE("a device whose plugin is missing passes audio through, keeps "
          "what it stores, and plays once a scan finds the plugin") {
  HostedFixture fixture("hosted-missing", false);
  const TrackId track = fixture.addTrack(TrackKind::Midi);
  const DeviceId tone = fixture.addDevice(track, fixture.tone());
  const DeviceId gain = fixture.addDevice(track, fixture.vst3Gain(0.25));
  CHECK(fixture.engine.takeTouchedParameters().empty());
  CHECK(fixture.engine.devicesMovedByAutomation().empty());
  // A plugin no scan finds, and one of LINA's own test plugins.
  Device unknown = fixture.vst3Gain(1.0);
  unknown.plugin.identifier = "0000002a";
  const DeviceId gone = fixture.addDevice(track, unknown);
  fixture.addDevice(fixture.addTrack(TrackKind::Audio), delayGainDevice(0, 1));

  // An instrument that is missing is silent; an effect passes through.
  CHECK(fixture.rendersFlat(0.0F));
  const auto problems = fixture.engine.deviceProblems();
  REQUIRE(problems.size() == 3);
  CHECK(problems.at(0).device == tone);
  CHECK(problems.at(0).kind == DeviceProblemKind::Missing);
  CHECK(problems.at(0).plugin.name == "LINA test tone");
  CHECK(problems.at(1).device == gain);
  CHECK(problems.at(1).plugin.vendor == "LINA tests");
  CHECK(fixture.engine.pullDeviceState(gain) == std::nullopt);
  CHECK(!fixture.engine.deviceHasEditor(gain));

  // Installed and rescanned: the devices play, with what they stored,
  // without the project being set anew.
  fixture.engine.setPluginCatalog(fixture.catalog);
  const auto left = fixture.engine.deviceProblems();
  REQUIRE(left.size() == 1);
  CHECK(left.front().device == gone);
  CHECK(fixture.rendersFlat(toneLevel * 0.5F));

  // A plugin that leaves the catalog keeps running until the project is set
  // anew.
  fixture.engine.setPluginCatalog({});
  CHECK(fixture.rendersFlat(toneLevel * 0.5F));
  fixture.engine.setProject(fixture.project(), fixture.scratch);
  CHECK(fixture.rendersFlat(0.0F));
}

TEST_CASE("a plugin whose description cannot be read is taken for missing") {
  HostedFixture fixture("hosted-unreadable");
  PluginCatalog catalog = fixture.catalog;
  for (PluginInfo &plugin : catalog.plugins) {
    plugin.hostData = "not a description";
  }
  fixture.engine.setPluginCatalog(catalog);
  const TrackId track = fixture.addTrack(TrackKind::Midi);
  fixture.addDevice(track, fixture.tone());

  const auto problems = fixture.engine.deviceProblems();
  REQUIRE(problems.size() == 1);
  CHECK(problems.front().kind == DeviceProblemKind::Missing);
  // Letting go of a device it holds nothing for changes nothing.
  internal::TracktionAccess::hostedPlugins(fixture.engine)
      .release(DeviceId{9999});
  CHECK(fixture.rendersFlat(0.0F));
}

TEST_CASE("a plugin that is known but cannot be made is reported") {
  HostedFixture fixture("hosted-not-loaded");
  const auto found =
      internal::descriptionOf(fixture.plugin("VST3", "LINA test VST3 gain"));
  REQUIRE(found.has_value());
  juce::PluginDescription description =
      found.value_or(juce::PluginDescription{});
  description.fileOrIdentifier = (fixture.scratch / "gone.vst3").string();
  description.uniqueId = 42;
  description.deprecatedUid = 42;
  PluginCatalog catalog = fixture.catalog;
  catalog.plugins.push_back(
      internal::infoOf(description, std::string(32, 'A')));
  fixture.engine.setPluginCatalog(catalog);

  const TrackId track = fixture.addLv2ToneTrack();
  Device broken;
  broken.plugin = catalog.plugins.back().descriptor;
  const DeviceId device = fixture.addDevice(track, broken);

  const auto problems = fixture.engine.deviceProblems();
  REQUIRE(problems.size() == 1);
  CHECK(problems.front().device == device);
  CHECK(problems.front().kind == DeviceProblemKind::NotLoaded);
  CHECK(fixture.engine.takeTouchedParameters().empty());
  CHECK(!problems.front().message.empty());
  // Its automation has nothing to move and stops nothing.
  fixture.edit(AddEnvelope{
      .track = track,
      .envelope =
          {
              .id = {},
              .target =
                  DeviceParameterTarget{.device = device, .parameter = "1"},
              .points = {{.time = {0}, .value = 0.0}},
          },
  });
  CHECK(fixture.rendersFlat(toneLevel));
  CHECK(fixture.engine.deviceParameters(device).empty());
  CHECK(fixture.engine.pullDeviceState(device) == std::nullopt);
  CHECK(fixture.engine.openEditor(device, "x").error() ==
        "the device's plugin is not running");
}

TEST_CASE("plugin state is pulled by the caller and handed back from the "
          "document") {
  HostedFixture fixture("hosted-state");
  std::map<std::string, std::string> files;
  int loads = 0;
  fixture.engine.setStateLoader(
      [&](const std::string &name) -> std::expected<std::string, std::string> {
        ++loads;
        const auto found = files.find(name);
        if (found == files.end()) {
          return std::unexpected("no file " + name);
        }
        return found->second;
      });
  const TrackId track = fixture.addLv2ToneTrack();
  const DeviceId gain = fixture.addDevice(track, fixture.vst3Gain(0.25));

  // The state of the VST3 gain is its normalised value.
  const auto quarter = fixture.engine.pullDeviceState(gain);
  REQUIRE(quarter.has_value());
  CHECK(!quarter.value_or("").empty());
  files[stateName('a')] = quarter.value_or("");

  // What the plugin itself gave is not handed back to it.
  fixture.edit(SetDeviceProperty{
      .device = gain,
      .property = StateValue{stateName('a')},
  });
  CHECK(loads == 1);
  CHECK(fixture.engine.deviceProblems().empty());

  fixture.edit(SetDeviceProperty{
      .device = gain,
      .property = ParameterSettingValue{{.id = "1", .value = 1.0}},
  });
  const auto full = fixture.engine.pullDeviceState(gain);
  REQUIRE(full.has_value());
  CHECK(full != quarter);
  files[stateName('b')] = full.value_or("");

  SECTION("a new device made with a state reference starts from it") {
    const TrackId other = fixture.addLv2ToneTrack();
    fixture.addDevice(other, fixture.device("VST3", "LINA test VST3 gain", {},
                                            stateName('a')));
    // The first track plays x2 now, the second x0.5.
    CHECK(fixture.rendersFlat((toneLevel * 2.0F) + (toneLevel * 0.5F)));
  }
  SECTION("going back to an earlier reference restores that state") {
    fixture.edit(SetDeviceProperty{
        .device = gain,
        .property = ParameterSettingValue{{.id = "1", .value = {}}},
    });
    fixture.edit(SetDeviceProperty{
        .device = gain,
        .property = StateValue{stateName('b')},
    });
    CHECK(fixture.rendersFlat(toneLevel * 2.0F));
    fixture.edit(SetDeviceProperty{
        .device = gain,
        .property = StateValue{stateName('a')},
    });
    CHECK(fixture.rendersFlat(toneLevel * 0.5F));
    CHECK(fixture.engine.deviceProblems().empty());
  }
  SECTION("going back to no state leaves the plugin as it is") {
    fixture.edit(SetDeviceProperty{
        .device = gain,
        .property = StateValue{std::string()},
    });
    CHECK(fixture.engine.deviceProblems().empty());
    CHECK(fixture.rendersFlat(toneLevel * 2.0F));
  }
  SECTION("state that cannot be read is reported and the plugin runs on") {
    fixture.edit(SetDeviceProperty{
        .device = gain,
        .property = StateValue{stateName('c')},
    });
    const auto problems = fixture.engine.deviceProblems();
    REQUIRE(problems.size() == 1);
    CHECK(problems.front().kind == DeviceProblemKind::StateNotRestored);
    CHECK(problems.front().message == "no file " + stateName('c'));
    CHECK(fixture.rendersFlat(toneLevel * 2.0F));
  }
  SECTION("without a loader, state is not read") {
    fixture.engine.setStateLoader({});
    fixture.edit(SetDeviceProperty{
        .device = gain,
        .property = StateValue{stateName('b')},
    });
    const auto problems = fixture.engine.deviceProblems();
    REQUIRE(problems.size() == 1);
    CHECK(problems.front().message == "no state can be read");
  }
}

TEST_CASE("a change the plugin makes itself is reported until its state is "
          "pulled") {
  HostedFixture fixture("hosted-changed");
  const TrackId track = fixture.addLv2ToneTrack();
  const DeviceId gain = fixture.addDevice(track, fixture.vst3Gain(0.25));
  CHECK(changedDevices(fixture.engine).empty());

  // Values LINA hands over are no change of the plugin's own.
  fixture.edit(SetDeviceProperty{
      .device = gain,
      .property = ParameterSettingValue{{.id = "1", .value = 0.75}},
  });
  CHECK(changedDevices(fixture.engine).empty());

  // A change of latency alone is no change of state.
  fixture.instance(gain).updateHostDisplay(
      juce::AudioProcessor::ChangeDetails().withLatencyChanged(true));
  CHECK(changedDevices(fixture.engine).empty());
  // A change of program.
  fixture.instance(gain).updateHostDisplay(
      juce::AudioProcessor::ChangeDetails().withProgramChanged(true));
  CHECK(changedDevices(fixture.engine) == std::vector{gain});
  std::ignore = fixture.engine.pullDeviceState(gain);
  // A change of state that is not a parameter's.
  fixture.instance(gain).updateHostDisplay(
      juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged(true));
  CHECK(changedDevices(fixture.engine) == std::vector{gain});
  std::ignore = fixture.engine.pullDeviceState(gain);
  CHECK(changedDevices(fixture.engine).empty());

  // As from the plugin's own editor; the reports go on counting while the
  // plugin reports.
  fixture.instance(gain).getParameters().getFirst()->setValueNotifyingHost(
      0.25F);
  const auto once = fixture.engine.devicesWithChangedState();
  REQUIRE(once.size() == 1);
  fixture.instance(gain).getParameters().getFirst()->setValueNotifyingHost(
      0.125F);
  const auto twice = fixture.engine.devicesWithChangedState();
  REQUIRE(twice.size() == 1);
  CHECK(twice.front().reports > once.front().reports);
  CHECK(changedDevices(fixture.engine) == std::vector{gain});
  const auto state = fixture.engine.pullDeviceState(gain);
  REQUIRE(state.has_value());
  CHECK(changedDevices(fixture.engine).empty());
  CHECK(fixture.engine.deviceParameters(gain).front().value ==
        Catch::Approx(0.125));
}

TEST_CASE("a plugin's editor opens in a window of its own, titled by the "
          "caller, and closes with its device") {
  HostedFixture fixture("hosted-editor");
  auto const log = std::make_shared<FakeEditorHost::Log>();
  auto &hosted = internal::TracktionAccess::hostedPlugins(fixture.engine);
  hosted.setEditorHost(std::make_unique<FakeEditorHost>(log));
  const TrackId track = fixture.addTrack(TrackKind::Midi);
  const DeviceId lv2 = fixture.addDevice(track, fixture.tone());
  const DeviceId vst3 = fixture.addDevice(track, fixture.vst3Gain(0.5));

  CHECK(fixture.engine.deviceHasEditor(vst3));
  REQUIRE(fixture.engine.openEditor(vst3, "track - gain").has_value());
  CHECK(fixture.engine.isEditorOpen(vst3));
  CHECK(log->opened == std::vector<std::string>{"track - gain"});

  // Open already: brought to the front, with the title given.
  REQUIRE(fixture.engine.openEditor(vst3, "renamed - gain").has_value());
  CHECK(log->opened.size() == 1);
  CHECK(log->retitled == std::vector<std::string>{"renamed - gain"});
  CHECK(log->raised == 1);

  // The user closes it: the window hides itself and is destroyed by the
  // next call, not inside its own.
  log->lastClosed();
  CHECK(!fixture.engine.isEditorOpen(vst3));
  CHECK(log->closed == 0);

  // A plugin without an editor of its own gets the generic panel; the
  // engine's own host, which opens real windows, opens none for it.
  CHECK(!fixture.engine.deviceHasEditor(lv2));
  CHECK(internal::makeDesktopEditorHost()->open(fixture.instance(lv2), "x",
                                                [] {}) == nullptr);
  CHECK(fixture.engine.openEditor(lv2, "x").error() ==
        "the plugin has no editor of its own");
  CHECK(log->closed == 1);

  SECTION("closing every editor") {
    REQUIRE(fixture.engine.openEditor(vst3, "again").has_value());
    fixture.engine.closeAllEditors();
    CHECK(!fixture.engine.isEditorOpen(vst3));
    CHECK(log->closed == 2);
  }
  SECTION("closing one editor") {
    REQUIRE(fixture.engine.openEditor(vst3, "again").has_value());
    fixture.engine.closeEditor(vst3);
    CHECK(log->closed == 2);
  }
  SECTION("a device that leaves the project closes its editor") {
    REQUIRE(fixture.engine.openEditor(vst3, "again").has_value());
    fixture.edit(RemoveDevice{.device = vst3});
    CHECK(log->closed == 2);
    CHECK(!fixture.engine.isEditorOpen(vst3));
  }
  SECTION("an editor that cannot be opened is an error") {
    hosted.setEditorHost(std::make_unique<FakeEditorHost>(log, false));
    CHECK(fixture.engine.openEditor(vst3, "x").error() ==
          "the plugin's editor could not be opened");
  }
}

namespace {

/// A processor of the test's own whose editor is JUCE's generic one. Making
/// it brings up JUCE's desktop, which asks for the X display; the test
/// environment gives one that cannot be reached (test_environment.hpp).
class EditorProcessor final : public juce::AudioProcessor {
public:
  const juce::String getName() const override { return "editor"; }
  void prepareToPlay([[maybe_unused]] double sampleRate,
                     [[maybe_unused]] int blockSize) override {}
  void releaseResources() override {}
  void processBlock([[maybe_unused]] juce::AudioBuffer<float> &audio,
                    [[maybe_unused]] juce::MidiBuffer &midi) override {}
  double getTailLengthSeconds() const override { return 0.0; }
  bool acceptsMidi() const override { return false; }
  bool producesMidi() const override { return false; }
  juce::AudioProcessorEditor *createEditor() override {
    // JUCE's contract: the caller takes the editor over.
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
    return std::make_unique<juce::GenericAudioProcessorEditor>(*this).release();
  }
  bool hasEditor() const override { return true; }
  int getNumPrograms() override { return 1; }
  int getCurrentProgram() override { return 0; }
  void setCurrentProgram([[maybe_unused]] int index) override {}
  const juce::String getProgramName([[maybe_unused]] int index) override {
    return {};
  }
  void changeProgramName([[maybe_unused]] int index,
                         [[maybe_unused]] const juce::String &name) override {}
  void getStateInformation([[maybe_unused]] juce::MemoryBlock &block) override {
  }
  void setStateInformation([[maybe_unused]] const void *data,
                           [[maybe_unused]] int size) override {}
};

} // namespace

TEST_CASE("the engine's own editor host puts a plugin's editor in a window "
          "of its own") {
  std::ignore = enterScratchFolder("hosted-desktop-window");
  const AssertionCounter assertions;
  const MessageThread messages;
  {
    EditorProcessor processor;
    // Made, but not put on the desktop: no window opens.
    auto host = internal::makeDesktopEditorHost(false);
    int closed = 0;
    auto window = host->open(processor, "track - editor", [&] { ++closed; });
    REQUIRE(window != nullptr);
    CHECK(processor.getActiveEditor() != nullptr);
    auto *shown = dynamic_cast<juce::DocumentWindow *>(window.get());
    REQUIRE(shown != nullptr);
    CHECK(!shown->isOnDesktop());
    CHECK(shown->getName() == "track - editor");
    CHECK(shown->getContentComponent() == processor.getActiveEditor());

    window->retitle("renamed - editor");
    window->raise();
    CHECK(shown->getName() == "renamed - editor");

    // The close button hides the window and says so; the window is
    // destroyed by its owner later.
    shown->closeButtonPressed();
    CHECK(closed == 1);
    CHECK(!shown->isVisible());
    window.reset();
    CHECK(processor.getActiveEditor() == nullptr);
  }
  CHECK(assertions.count() == 0);
}

TEST_CASE("a change the plugin made itself stays pending when LINA hands the "
          "device something") {
  HostedFixture fixture("hosted-pending-change");
  const TrackId track = fixture.addLv2ToneTrack();
  const DeviceId gain = fixture.addDevice(track, fixture.vst3Gain(0.25));

  // As from the plugin's own editor, then a change of LINA's own.
  fixture.instance(gain).getParameters().getFirst()->setValueNotifyingHost(
      0.125F);
  fixture.edit(
      SetDeviceProperty{.device = gain, .property = BypassedValue{true}});
  fixture.edit(SetDeviceProperty{
      .device = gain,
      .property = ParameterSettingValue{{.id = "1", .value = 0.75}},
  });

  CHECK(changedDevices(fixture.engine).size() == 1);
}

TEST_CASE("the same plugin found in two places is played from the first, as "
          "the catalog finds it") {
  HostedFixture fixture("hosted-duplicate");
  const auto second = fixture.scratch / "second";
  const auto copied =
      copyTestPlugins(second, {lina::engine::testing::vst3Gain});
  PluginCatalog both = fixture.catalog;
  const PluginCatalog more =
      PluginScanner(testScannerConfig(second, copied)).scan({});
  REQUIRE(more.plugins.size() == 1);
  both.plugins.push_back(more.plugins.front());
  std::ranges::sort(both.plugins, {}, [](const PluginInfo &plugin) {
    return std::tie(plugin.descriptor.format, plugin.descriptor.identifier,
                    plugin.location);
  });
  fixture.engine.setPluginCatalog(both);
  const PluginInfo *first = both.find(fixture.vst3Gain(0.5).plugin);
  REQUIRE(first != nullptr);

  const TrackId track = fixture.addLv2ToneTrack();
  const DeviceId gain = fixture.addDevice(track, fixture.vst3Gain(0.5));
  const auto &devices =
      internal::TracktionAccess::projection(fixture.engine).devices();
  const auto *external =
      dynamic_cast<te::ExternalPlugin *>(devices.at(gain).plugin.get());
  REQUIRE(external != nullptr);
  CHECK(external->desc.fileOrIdentifier.toStdString() == first->location);
}

TEST_CASE("state that could not be read is read again when the loader "
          "changes") {
  HostedFixture fixture("hosted-state-retry");
  std::map<std::string, std::string> files;
  const auto loader =
      [&](const std::string &name) -> std::expected<std::string, std::string> {
    const auto found = files.find(name);
    if (found == files.end()) {
      return std::unexpected("no file " + name);
    }
    return found->second;
  };
  fixture.engine.setStateLoader(loader);
  const TrackId track = fixture.addLv2ToneTrack();
  const DeviceId gain = fixture.addDevice(track, fixture.vst3Gain(1.0));
  const auto full = fixture.engine.pullDeviceState(gain);
  REQUIRE(full.has_value());
  fixture.edit(SetDeviceProperty{
      .device = gain,
      .property = ParameterSettingValue{{.id = "1", .value = {}}},
  });

  fixture.edit(SetDeviceProperty{
      .device = gain,
      .property = StateValue{stateName('d')},
  });
  REQUIRE(fixture.engine.deviceProblems().size() == 1);

  // The file appears, and the engine is given a way to read it.
  files[stateName('d')] = full.value_or("");
  fixture.engine.setStateLoader(loader);
  CHECK(fixture.engine.deviceProblems().empty());
}

TEST_CASE("making a missing device's plugin leaves the engine's own undo "
          "history empty") {
  HostedFixture fixture("hosted-rebind-undo", false);
  const TrackId track = fixture.addTrack(TrackKind::Midi);
  fixture.addDevice(track, fixture.tone());
  fixture.engine.setPluginCatalog(fixture.catalog);
  CHECK(fixture.engine.deviceProblems().empty());
  CHECK(!internal::TracktionAccess::edit(fixture.engine)
             .getUndoManager()
             .canUndo());
}

TEST_CASE("the engine keeps no copy of the plugin list in its settings") {
  HostedFixture fixture("hosted-no-plugin-list");
  auto &storage =
      internal::TracktionAccess::engine(fixture.engine).getPropertyStorage();
  storage.setXmlProperty(te::SettingID::knownPluginList64,
                         juce::XmlElement("KNOWNPLUGINS"));
  CHECK(storage.getXmlProperty(te::SettingID::knownPluginList64) == nullptr);
  storage.setXmlProperty(te::SettingID::knownPluginList,
                         juce::XmlElement("KNOWNPLUGINS"));
  CHECK(storage.getXmlProperty(te::SettingID::knownPluginList) == nullptr);
  // Other settings are kept.
  storage.setXmlProperty(te::SettingID::audio_device_setup,
                         juce::XmlElement("DEVICESETUP"));
  CHECK(storage.getXmlProperty(te::SettingID::audio_device_setup) != nullptr);
}

TEST_CASE("two VST3 plugins whose class IDs JUCE hashes alike are told "
          "apart") {
  HostedFixture fixture("hosted-twins");
  const auto folder = fixture.scratch / "twin";
  const PluginCatalog twins =
      PluginScanner(
          testScannerConfig(folder,
                            copyTestPlugins(folder, {"lina-test-twin.vst3"})))
          .scan({});
  REQUIRE(twins.plugins.size() == 1);
  PluginCatalog both = fixture.catalog;
  both.plugins.push_back(twins.plugins.front());
  const PluginInfo &gainInfo = fixture.plugin("VST3", "LINA test VST3 gain");
  const PluginInfo &twinInfo = both.plugins.back();
  // JUCE's number is the same; the class IDs differ.
  CHECK(internal::descriptionOf(gainInfo)
            .value_or(juce::PluginDescription{})
            .uniqueId == internal::descriptionOf(twinInfo)
                             .value_or(juce::PluginDescription{})
                             .uniqueId);
  CHECK(gainInfo.descriptor.identifier != twinInfo.descriptor.identifier);
  fixture.engine.setPluginCatalog(both);

  // Each at 0.25: the gain halves the tone, the twin keeps it.
  const TrackId first = fixture.addLv2ToneTrack();
  fixture.addDevice(first, fixture.vst3Gain(0.25));
  const TrackId second = fixture.addLv2ToneTrack();
  Device twin;
  twin.plugin = twinInfo.descriptor;
  twin.parameters = {{.id = "1", .value = 0.25}};
  fixture.addDevice(second, twin);

  CHECK(fixture.engine.deviceProblems().empty());
  CHECK(fixture.rendersFlat((toneLevel * 0.5F) + toneLevel));
}

TEST_CASE("the LV2 host reads the catalog's folders again only for plugins "
          "it does not know") {
  HostedFixture fixture("hosted-lv2-reads");
  const auto &hosted = internal::TracktionAccess::hostedPlugins(fixture.engine);
  const int reads = hosted.lv2Reads();
  CHECK(reads == 1);
  fixture.engine.setPluginCatalog(fixture.catalog);
  fixture.engine.setPluginCatalog({});
  CHECK(hosted.lv2Reads() == reads);
  // A plugin it has not read, in the same folders: read again.
  PluginCatalog more = fixture.catalog;
  PluginInfo added = fixture.plugin("LV2", "LINA test gain");
  added.descriptor.identifier = "urn:lina:test:added";
  more.plugins.push_back(added);
  fixture.engine.setPluginCatalog(more);
  CHECK(hosted.lv2Reads() == reads + 1);
  fixture.engine.setPluginCatalog(more);
  CHECK(hosted.lv2Reads() == reads + 1);
  // Other folders: read again.
  PluginCatalog moved = fixture.catalog;
  moved.lv2Folders.push_back(fixture.scratch / "elsewhere");
  fixture.engine.setPluginCatalog(moved);
  CHECK(hosted.lv2Reads() == reads + 2);
}

namespace {

/// Delivers every message JUCE has waiting for the message thread.
void deliverMessages() {
  while (juce::detail::dispatchNextMessageOnSystemQueue(true)) {
  }
}

} // namespace

TEST_CASE("a hosted plugin is bypassed and heard again without a click, while "
          "it plays") {
  HostedFixture fixture("hosted-bypass-fade");
  const TrackId track = fixture.addLv2ToneTrack();
  // The gain at 0 makes silence of the tone; bypassed, the tone is heard.
  const DeviceId gain =
      fixture.addDevice(track, fixture.device("LV2", "LINA test gain",
                                              {{.id = "gain", .value = 0.0}}));
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 512});
  fixture.engine.play();
  // The largest step from one frame to the next, and the last frame.
  float last = 0.0F;
  const auto largestStep = [&] {
    float step = 0.0F;
    const AudioBuffer heard = fixture.engine.process(frames);
    for (const float sample : heard.channels.front()) {
      step = std::max(step, std::abs(sample - last));
      last = sample;
    }
    return step;
  };
  CHECK(largestStep() == 0.0F);
  CHECK(last == 0.0F);
  for (const bool bypassed : {true, false}) {
    fixture.edit(
        SetDeviceProperty{.device = gain, .property = BypassedValue{bypassed}});
    // Over 5 ms: a hundredth of the tone at most.
    CHECK(largestStep() < 0.01F * toneLevel);
    CHECK(last == (bypassed ? toneLevel : 0.0F));
  }
  // Undoing a bypass made in the document before the plugin was made.
  Device made = fixture.vst3Gain(0.0);
  made.bypassed = true;
  fixture.addDevice(track, made);
  fixture.edit(
      SetDeviceProperty{.device = gain, .property = BypassedValue{true}});
  std::ignore = fixture.engine.process(frames);
  CHECK(fixture.engine.process(1).channels.front().front() == toneLevel);
}

TEST_CASE("when a plugin changes its delay, compensation, the figure and the "
          "playhead follow by themselves") {
  HostedFixture fixture("hosted-delay-change");
  const TrackId track = fixture.addLv2ToneTrack();
  const DeviceId gain = fixture.addDevice(track, fixture.vst3Gain(0.5));
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 512});
  fixture.engine.play();
  std::ignore = fixture.engine.process(4'096);
  CHECK(fixture.engine.compensatedDelay() == 0);
  CHECK(fixture.engine.playhead().audibleFrame == 4'096);

  fixture.instance(gain).setLatencySamples(700);
  deliverMessages();
  // What Tracktion's timer does, a millisecond later.
  internal::TracktionAccess::edit(fixture.engine)
      .dispatchPendingUpdatesSynchronously();
  deliverMessages();
  CHECK(fixture.engine.compensatedDelay() == 700);
  CHECK(fixture.engine.playhead().audibleFrame == 4'096 - 700);

  // Bypassed, the device's input is as late as the device was, so nothing
  // moves; the figure stays.
  fixture.edit(
      SetDeviceProperty{.device = gain, .property = BypassedValue{true}});
  CHECK(fixture.engine.compensatedDelay() == 700);
}

TEST_CASE("when a plugin changes its delay while it plays, the clicks and "
          "what goes round it stay together") {
  for (const bool bypassed : {false, true}) {
    CAPTURE(bypassed);
    HostedFixture fixture("hosted-delay-click");
    // The same note on the third beat, through the plugin and past it.
    constexpr std::int64_t quarter = 24'000;
    TrackId through;
    for (int copy = 0; copy < 2; ++copy) {
      through = fixture.addToneTrack();
      fixture.addClip(
          through,
          lina::model::testing::makeMidiClip(
              beat(0), beats(4),
              {lina::model::testing::makeNote(69, beat(2), beats(1), 127)}));
    }
    // Unity: what it does to the sound is its delay alone.
    Device made = fixture.vst3Gain(0.5);
    made.bypassed = bypassed;
    const DeviceId gain = fixture.addDevice(through, made);
    fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 512});
    te::Edit &edit = internal::TracktionAccess::edit(fixture.engine);
    // Tracktion looks for MIDI devices a few milliseconds after a device is
    // opened, and takes the playback graph down when it does: not while this
    // plays.
    edit.engine.getDeviceManager().setMidiDeviceScanIntervalSeconds(0);
    fixture.engine.setMetronome(true);
    fixture.engine.play();
    std::ignore = fixture.engine.process(8'192);

    constexpr int late = 700;
    fixture.instance(gain).setLatencySamples(late);
    deliverMessages();
    edit.dispatchPendingUpdatesSynchronously();
    deliverMessages();
    REQUIRE(fixture.engine.compensatedDelay() == late);
    CHECK(fixture.engine.recordLatency().midi == late);
    const auto from = [](const AudioBuffer &audio) {
      const auto &left = audio.channels.front();
      return std::ranges::find_if(left, [](float s) { return s != 0.0F; }) -
             left.begin();
    };
    // The second beat's click, whose sine starts at zero.
    std::ignore = fixture.engine.process((quarter / 2) - 8'192);
    CHECK((quarter / 2) + from(fixture.engine.process(quarter)) ==
          quarter + late + 1);
    // The third beat's note and click. The test plugin says that it is late
    // and is not, so only the way round it, and the bypass, are held back.
    const AudioBuffer third = fixture.engine.process(quarter);
    const auto &left = third.channels.front();
    constexpr std::size_t on = (quarter / 2) + late;
    if (bypassed) {
      CHECK(left.at(on - 1) == 0.0F);
    }
    CHECK(left.at(on) - left.at(on - 1) ==
          Catch::Approx(bypassed ? 2.0 : 1.0).margin(0.1));
  }
}

namespace {

std::optional<double> read(const HostedFixture &fixture, DeviceId device,
                           const std::string &parameter,
                           const std::string &text) {
  return fixture.engine.parameterFromText(device, parameter, text);
}

} // namespace

TEST_CASE("the values of a choice between names are told as they are") {
  HostedFixture fixture("hosted-parameter-choices");
  const TrackId track = fixture.addLv2ToneTrack();
  const DeviceId tone = findTrack(fixture.project(), track)->devices.front().id;
  const auto choicesOf = [&](DeviceId device, const std::string &id) {
    const auto all = fixture.engine.deviceParameters(device);
    return std::ranges::find(all, id, &DeviceParameter::id)->choices;
  };
  // 0, 1 and 10 of a range from 0 to 10.
  const std::vector<double> shape = choicesOf(tone, "shape");
  REQUIRE(shape.size() == 3);
  CHECK(shape.at(0) == 0.0);
  CHECK(shape.at(1) == Catch::Approx(0.1));
  CHECK(shape.at(2) == 1.0);
  CHECK(choicesOf(tone, "voices").empty());
  CHECK(choicesOf(tone, "level").empty());
  const DeviceId vst3 = fixture.addDevice(track, fixture.vst3Gain(0.5));
  CHECK(choicesOf(vst3, "2").empty());
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a parameter's value is read from text by its plugin") {
  HostedFixture fixture("hosted-parameter-text");
  const TrackId track = fixture.addLv2ToneTrack();
  const DeviceId tone = findTrack(fixture.project(), track)->devices.front().id;
  const DeviceId gain =
      fixture.addDevice(track, fixture.device("LV2", "LINA test gain"));
  // The LV2 gain runs from 0 to 2.
  CHECK(read(fixture, gain, "gain", "1.5") == std::optional(0.75));
  CHECK(read(fixture, gain, "gain", " +0,5 x") == std::optional(0.25));
  CHECK(read(fixture, gain, "gain", "2") == std::optional(1.0));
  // In thousands.
  CHECK(read(fixture, gain, "gain", "0.0015 k") == std::optional(0.75));
  for (const char *text : {"", " ", "abc", "-", "7", "-3", "nan", "inf"}) {
    CAPTURE(text);
    CHECK(!read(fixture, gain, "gain", text).has_value());
  }
  CHECK(!read(fixture, gain, "nope", "1").has_value());
  CHECK(!read(fixture, DeviceId{999'999}, "gain", "1").has_value());

  // Names of its values, which are not evenly spaced: 0, 1 and 10.
  CHECK(read(fixture, tone, "shape", "Soft") == std::optional(0.0));
  CHECK(read(fixture, tone, "shape", "Hard").value_or(-1.0) ==
        Catch::Approx(0.1));
  CHECK(read(fixture, tone, "shape", "harder") == std::optional(1.0));
  CHECK(read(fixture, tone, "shape", "hard") ==
        read(fixture, tone, "shape", "Hard"));
  for (const char *text : {"", "Softer", "3", "10"}) {
    CAPTURE(text);
    CHECK(!read(fixture, tone, "shape", text).has_value());
  }
  // Whole numbers from 1 to 5.
  CHECK(read(fixture, tone, "voices", "3") == std::optional(0.5));
  CHECK(read(fixture, tone, "voices", "2.0") == std::optional(0.25));
  for (const char *text : {"", "0", "6", "2.5", "3 or so", "two"}) {
    CAPTURE(text);
    CHECK(!read(fixture, tone, "voices", text).has_value());
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a VST3 plugin's reading of a text counts only when it shows the "
          "same value for it") {
  HostedFixture fixture("hosted-vst3-text");
  const TrackId track = fixture.addLv2ToneTrack();
  // This one does not read text: what JUCE makes of it instead is wrong by
  // the range, 0 to 2.
  const DeviceId mute = fixture.addDevice(track, fixture.vst3Gain(0.5));
  for (const char *text : {"", "abc", "1.5", "1", "7", "-1"}) {
    CAPTURE(text);
    CHECK(!read(fixture, mute, "1", text).has_value());
  }
  // Its steps are found by their names all the same.
  CHECK(read(fixture, mute, "2", "1") == std::optional(0.5));
  CHECK(read(fixture, mute, "2", "2") == std::optional(1.0));
  CHECK(!read(fixture, mute, "2", "3").has_value());

  const auto folder = fixture.scratch / "twin";
  const PluginCatalog twins =
      PluginScanner(
          testScannerConfig(folder,
                            copyTestPlugins(folder, {"lina-test-twin.vst3"})))
          .scan({});
  REQUIRE(twins.plugins.size() == 1);
  PluginCatalog both = fixture.catalog;
  both.plugins.push_back(twins.plugins.front());
  fixture.engine.setPluginCatalog(both);
  Device twin;
  twin.plugin = twins.plugins.front().descriptor;
  // This one reads numbers, and holds what is past its range at the end.
  const DeviceId reads = fixture.addDevice(track, twin);
  CHECK(read(fixture, reads, "1", "1.5") == std::optional(0.75));
  CHECK(read(fixture, reads, "1", "1.50") == std::optional(0.75));
  CHECK(read(fixture, reads, "1", "0") == std::optional(0.0));
  CHECK(read(fixture, reads, "1", "2") == std::optional(1.0));
  for (const char *text : {"", "abc", "7", "-1"}) {
    CAPTURE(text);
    CHECK(!read(fixture, reads, "1", text).has_value());
  }
  CHECK(fixture.assertions.count() == 0);
}
