// SPDX-License-Identifier: GPL-3.0-or-later
//
// LINA's own devices (lina_dsp) in the playback engine
// (docs/design/15-plugin-hosting.md, "LINA's own plugins (GRAVE)").
//
// A built-in device is an engine plugin of LINA's own, BuiltInPlugin, in the
// chain of its track. It keeps nothing in the edit: what the document stores
// is handed to it by BuiltInDevices, over atomics and hand-offs that the
// audio thread reads at the start of its next block, so no edit of a
// parameter, of the bypass switch or of the state touches the playback graph.
// The values and the content made from them and the state are handed over as
// one, so no block plays the new ones of the one with the old other.
//
// Automated parameters (automation.hpp) move on their frames. What each
// parameter should be is worked out anew at the start of every block, from
// its envelope or else from the document, and compared with what the device
// was given last. So a move a full block had no room for, and the stored
// value of a parameter that no longer follows an envelope, are made up for
// at the start of the next block. Automation makes no content anew.
//
// Rule 2 of doc 17: a device that stores a parameter, a choice, or state that
// this version of LINA does not know was saved by a later one. It then does
// not play at all: it passes its input on, as a missing plugin does, and is
// reported missing. The document keeps everything it stores. The version
// stored with a device does not decide: a device of a later version whose
// settings are all known plays, since a parameter that is not stored is at a
// default that leaves the sound as it was before there was the parameter, and
// one of this version may have been given a later one's settings since.
#ifndef LINA_ENGINE_INTERNAL_BUILT_IN_DEVICES_HPP
#define LINA_ENGINE_INTERNAL_BUILT_IN_DEVICES_HPP

#include "lina/dsp/device.hpp"
#include "lina/dsp/device_runner.hpp"
#include "lina/engine/built_in_devices.hpp"
#include "lina/engine/devices.hpp"
#include "lina/engine/internal/automation.hpp"
#include "lina/engine/internal/device_registry.hpp"
#include "lina/engine/internal/hand_off.hpp"
#include "lina/engine/internal/live_control.hpp"

#include <tracktion_engine/tracktion_engine.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lina::engine::internal {

/// How a kind of device is offered, and what a document stores for it.
[[nodiscard]] BuiltInDevice offered(const dsp::DeviceType &type);

/// What a MIDI message asks of an instrument, if anything.
[[nodiscard]] std::optional<dsp::EventBody>
deviceEvent(const juce::MidiMessage &message) [[clang::nonblocking]];

/// The parameters of a built-in device that follow an envelope, by their
/// places in its description, and their curves, one for each. Immutable.
struct BuiltInAutomation {
  TimeMap time;
  std::vector<std::size_t> parameters;
  std::vector<AutomationCurve> curves;
};

class BuiltInPlugin final : public tracktion::Plugin {
public:
  using Ptr = juce::ReferenceCountedObjectPtr<BuiltInPlugin>;

  static constexpr const char *xmlTypeName = "linaBuiltIn";
  /// Room for this many events a block besides one change of every
  /// parameter.
  static constexpr std::size_t eventRoom = 4'096;

  /// What outlives the plugin and concerns every built-in device.
  struct Surroundings {
    /// In beats per minute.
    const std::atomic<double> *tempo{nullptr};
    /// Says when the playhead is held for a count-in.
    const LiveControl *live{nullptr};
  };

  explicit BuiltInPlugin(const tracktion::PluginCreationInfo &info);
  ~BuiltInPlugin() override;

  BuiltInPlugin(const BuiltInPlugin &) = delete;
  BuiltInPlugin &operator=(const BuiltInPlugin &) = delete;
  BuiltInPlugin(BuiltInPlugin &&) = delete;
  BuiltInPlugin &operator=(BuiltInPlugin &&) = delete;

  static const char *getPluginName() { return "LINA built-in device"; }
  static juce::ValueTree create();

  // --- Message thread ---

  /// What the plugin is; before any playback graph holds it.
  void attach(const dsp::DeviceType &type, const Surroundings &surroundings);
  [[nodiscard]] const dsp::DeviceType *type() const { return type_; }

  /// What the document stores for the device.
  struct Stored {
    /// Normalised, one per parameter in the order of the device's
    /// description.
    std::vector<double> values;
    /// Read from its file; empty for none.
    std::string state;
    /// Whether this version knows all of the values.
    bool understood{true};
  };
  /// Makes the content anew when something it is made from has changed. What
  /// differs from before reaches the device with the next block, or a few
  /// milliseconds later while a change of content is still under way.
  void store(Stored stored);
  [[nodiscard]] const Stored &stored() const { return stored_; }
  /// Why the device cannot make content from what is stored, if it cannot.
  /// It then does not play.
  [[nodiscard]] const std::optional<std::string> &refusal() const {
    return refusal_;
  }
  /// Whether the device has given invalid output since the last store().
  [[nodiscard]] bool faulted() const {
    return faults_.load(std::memory_order_relaxed) != faultsBefore_;
  }

  /// The parameters that follow an envelope from the next block on; the
  /// others are at the stored values. Null for none.
  void setAutomation(std::shared_ptr<const BuiltInAutomation> automation);
  /// What a parameter is now, normalised: what the audio thread last gave
  /// the device while it follows an envelope, else the stored value.
  [[nodiscard]] double value(std::size_t parameter) const;

  /// The document's bypass switch. The device passes its input on, without a
  /// click and as late as it plays, while either it is bypassed or it cannot
  /// play what the document stores. dsp::DeviceRunner alone does that, so a
  /// device sounds the same bypassed inside LINA and outside it. BypassFade
  /// is for hosted plugins, and the engine's own switch stays on: it cuts a
  /// plugin off in one step, and with it the plugin's delay.
  void setBypassed(bool bypassed) {
    bypassed_.store(bypassed, std::memory_order_relaxed);
  }
  /// False while it passes its input on.
  [[nodiscard]] bool plays() const {
    return !bypassed_.load(std::memory_order_relaxed) && playable();
  }
  /// Whether it could, were it not bypassed.
  [[nodiscard]] bool playable() const {
    return stored_.understood && !refusal_;
  }

  /// What the device plays from; null before it could make any.
  [[nodiscard]] std::shared_ptr<const dsp::Content> content() const {
    return content_;
  }

  // --- The engine's plugin interface ---

  juce::String getName() const override;
  juce::String getPluginType() override { return xmlTypeName; }
  juce::String getSelectableDescription() override { return getName(); }

  bool isSynth() override;
  bool takesMidiInput() override { return isSynth(); }
  bool noTail() override { return getTailLength() == 0.0; }
  bool producesAudioWhenNoAudioInput() override {
    return isSynth() || !noTail();
  }
  int getNumOutputChannelsGivenInputs(
      [[maybe_unused]] int inputChannelCount) override {
    return 2;
  }
  double getLatencySeconds() override;
  double getTailLength() const override;

  void initialise(const tracktion::PluginInitialisationInfo &info) override;
  void deinitialise() override;
  void applyToBuffer(const tracktion::PluginRenderContext &context)
      [[clang::nonblocking]] override;

private:
  /// What the document stores, as the audio thread is given it.
  struct Snapshot {
    std::vector<double> values;
    std::shared_ptr<const dsp::Content> content;
    /// False when the device passes its input on whatever the document's
    /// switch says.
    bool playable{false};
  };
  /// The device as it runs in one playback graph after another, until the
  /// sample rate or the block size changes.
  struct Running {
    Running(const dsp::DeviceType &type, const dsp::DeviceRunner::Setup &setup);

    dsp::DeviceRunner runner;
    double sampleRate;
    /// The value each parameter was given last.
    std::vector<double> given;
    /// What each is to be at the start of the block.
    std::vector<double> wanted;
    /// What is played from, and while its content changes, what was before.
    /// Both are held (HandOff::hold()).
    Snapshot *current{nullptr};
    Snapshot *before{nullptr};
    /// Notes found no room, so what sounds is not known: every note ends at
    /// the next block.
    bool lostNotes{false};
  };

  /// Content for `sampleRate`, when what it is made from is no longer what
  /// it was last made from.
  void makeContent(double sampleRate);
  void publish();

  /// Whether a parameter follows an envelope of `automation`.
  static bool follows(const BuiltInAutomation *automation,
                      std::size_t parameter);
  /// Goes over to the newest snapshot, or leaves it for a later block.
  static void adopt(Running &running, Snapshot &newest) [[clang::nonblocking]];
  /// Has the parameters be what the document stores or, where `automation`
  /// (null for none) has a curve, what that says, frame by frame.
  void moveParameters(Running &running, const BuiltInAutomation *automation,
                      const tracktion::PluginRenderContext &context)
      [[clang::nonblocking]];
  /// Gives the device a value on a frame of the block, if it is another one
  /// than it has. One that finds no room is not taken for given.
  void automate(Running &running, std::size_t parameter, std::size_t frame,
                double value) [[clang::nonblocking]];
  static void handNotes(Running &running,
                        const tracktion::PluginRenderContext &context)
      [[clang::nonblocking]];

  const dsp::DeviceType *type_{nullptr};
  Surroundings surroundings_;
  Stored stored_;
  std::shared_ptr<const dsp::Content> content_;
  std::optional<std::string> refusal_;
  /// What the content was last made from, successfully or not: the state,
  /// the values that shape it and the sample rate.
  struct Source {
    std::string state;
    std::vector<double> values;
    double sampleRate{0.0};

    friend bool operator==(const Source &, const Source &) = default;
  };
  std::optional<Source> madeFrom_;
  double contentRate_{48'000.0};

  std::atomic<bool> bypassed_{false};
  std::atomic<std::uint64_t> faults_{0};
  std::uint64_t faultsBefore_{0};
  HandOff<Snapshot> snapshots_;
  HandOff<const BuiltInAutomation> automation_;
  /// The value each parameter was given last, for the main thread.
  std::vector<std::atomic<double>> played_;
  HandOff<Running> running_;
};

/// The built-in devices of the projection's edit: makes them, hands them
/// what the document stores and tells about them, as HostedPlugins does for
/// hosted ones. Message thread.
class BuiltInDevices {
public:
  /// Registers every device of dsp::builtInDevices(). `live` outlives this.
  BuiltInDevices(DeviceRegistry &registry, const LiveControl &live);
  ~BuiltInDevices() = default;

  BuiltInDevices(const BuiltInDevices &) = delete;
  BuiltInDevices &operator=(const BuiltInDevices &) = delete;
  BuiltInDevices(BuiltInDevices &&) = delete;
  BuiltInDevices &operator=(BuiltInDevices &&) = delete;

  /// Makes one more kind of device available. `type` outlives this.
  void add(const dsp::DeviceType &type);

  void setTempo(double beatsPerMinute) { tempo_.store(beatsPerMinute); }
  /// How stored state is read. State that could not be read before is tried
  /// again at once.
  void setStateLoader(StateLoader loader);

  /// The parameters of a device as the document has them, in the device's
  /// order; nothing for a device that is not built in or does not play.
  [[nodiscard]] std::vector<DeviceParameter>
  parameters(model::DeviceId device) const;
  /// Typed text as a normalised value of a parameter; nothing when it is
  /// none, or the device has no such parameter or does not play.
  [[nodiscard]] std::optional<double>
  parameterFromText(model::DeviceId device, const std::string &parameter,
                    const std::string &text) const;
  /// Why the device does not play as stored, if it does not.
  [[nodiscard]] std::optional<DeviceProblem>
  problem(model::DeviceId device) const;

  /// The plugin of a built-in device; null for any other device. It is gone
  /// once the device leaves the project.
  [[nodiscard]] BuiltInPlugin *plugin(model::DeviceId device) const;

private:
  struct Entry {
    BuiltInPlugin::Ptr plugin;
    model::Device stored;
    /// The state, or why it cannot be read.
    std::expected<std::string, std::string> state;
    /// Parameters and choices of a later version.
    std::string unknown;
  };

  class Binding final : public DeviceBinding {
  public:
    Binding(BuiltInDevices &owner, const dsp::DeviceType &type)
        : owner_(&owner), type_(&type) {}
    [[nodiscard]] juce::ValueTree
    createState(const model::Device &device) const override;
    void apply(tracktion::Plugin &plugin,
               const model::Device &device) const override;
    void automate(tracktion::Plugin &plugin, model::DeviceId device,
                  const DeviceAutomation &automation,
                  const LiveControl &live) const override;
    void release(tracktion::Plugin &plugin,
                 model::DeviceId device) const override;

  private:
    BuiltInDevices *owner_;
    const dsp::DeviceType *type_;
  };

  void apply(BuiltInPlugin &plugin, const model::Device &device);
  void readState(Entry &entry) const;
  /// Hands the plugin what the document stores.
  static void store(Entry &entry);

  DeviceRegistry *registry_;
  const LiveControl *live_;
  std::atomic<double> tempo_{120.0};
  StateLoader loader_;
  std::map<model::DeviceId, Entry> entries_;
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_BUILT_IN_DEVICES_HPP
