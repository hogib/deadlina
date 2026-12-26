// SPDX-License-Identifier: GPL-3.0-or-later
//
// Hosting of third-party plugins (VST3, LV2) for the devices of a project
// (docs/design/15-plugin-hosting.md).
//
// A device whose plugin is in the catalog a scan found is played by the
// engine's own plugin host (Tracktion's ExternalPlugin over JUCE's formats);
// the catalog is fed into the engine's list of known plugins, so that it
// finds the plugin from the device's descriptor. Everything that comes back
// from a running plugin is pulled by the caller and reaches the document only
// through commands: its state (pullState), whether its state changed since
// (changedStates), its parameters (parameters). What the document stores is
// handed to the plugin when it is made and whenever it changes (apply):
// first the state, read through the StateLoader, then the parameter values
// set from LINA, by the plugin's own parameter identifier.
//
// State that the plugin itself produced is not handed back to it: after a
// pull, the device's new state reference reads back the same bytes, and the
// plugin is left as it is. A state reference that goes back to an earlier
// one (undo) restores that state. One that goes back to none (undoing the
// first pull) leaves the plugin as it is: a plugin cannot be told to forget
// its state.
//
// Editor windows: at most one per device, opened through an EditorHost. The
// engine's own host opens JUCE top-level windows; tests give one that opens
// none. A device's window closes when the device leaves the edit.
//
// Everything here runs on the message thread, except what a plugin reports
// from its audio thread, which only sets a flag.
#ifndef LINA_ENGINE_INTERNAL_HOSTED_PLUGINS_HPP
#define LINA_ENGINE_INTERNAL_HOSTED_PLUGINS_HPP

#include "lina/engine/devices.hpp"
#include "lina/engine/internal/automation.hpp"
#include "lina/engine/internal/bypass_fade.hpp"
#include "lina/engine/internal/device_registry.hpp"
#include "lina/engine/internal/hand_off.hpp"
#include "lina/engine/internal/live_control.hpp"
#include "lina/engine/plugin_catalog.hpp"

#include <tracktion_engine/tracktion_engine.h>

#include <atomic>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace lina::engine::internal {

/// What is known of who moves one parameter of a hosted plugin. Any thread.
struct ParameterWatch {
  /// It follows an envelope.
  std::atomic<bool> automated{false};
  /// The user holds it in the plugin's own editor.
  std::atomic<bool> held{false};
  /// The user has moved it there since it last began to follow an envelope:
  /// the audio thread leaves it alone.
  std::atomic<bool> touched{false};
  /// Touched, and nobody has been told yet.
  std::atomic<bool> untold{false};
  /// What the audio thread set last.
  std::atomic<float> sent{std::numeric_limits<float>::quiet_NaN()};
};
/// One per parameter, in the plugin's order.
using ParameterWatches = std::vector<ParameterWatch>;

/// What the audio thread sets of a hosted plugin's parameters. The plugin's
/// parameters are named by their place in its list, which outlasts an
/// instance made anew. Made on the main thread; `sent` is the audio thread's.
struct HostedAutomation {
  struct Release {
    int parameter{0};
    /// The parameter's identifier, for the main thread.
    std::string id;
    float value{0.0F};
  };

  explicit HostedAutomation(const TimeMap &map) : time(map) {}

  TimeMap time;
  /// The parameters that follow an envelope, their curves, and the value each
  /// was given last (NaN for none).
  std::vector<int> parameters;
  std::vector<AutomationCurve> curves;
  std::vector<float> sent;
  /// Parameters that stopped following one, and what they go back to.
  std::vector<Release> releases;
  /// Set by the audio thread once it has.
  std::atomic<bool> released{false};
  std::shared_ptr<ParameterWatches> watches;
};

/// The engine plugin of a hosted device: Tracktion's own plugin host, told
/// when it has been initialised, and following automation.
///
/// Automated parameters are set just before the part of a block they hold
/// for, and the block is split where one of them takes a new value
/// (automation.hpp). The frame a value belongs to is that of the audio the
/// plugin takes in: Tracktion's edit time for a plugin also subtracts the
/// plugin's own delay, which is added back here.
///
/// JUCE's LV2 host makes a new instance of the plugin whenever it is
/// prepared to play, and carries its control ports over from the old one;
/// a parameter value set since the old one last processed a block has not
/// reached its ports yet and is lost. Values set while stopped would then be
/// undone by the next start. HostedPlugins hands the device's values over
/// again when it hears of it.
///
/// Its bypass is LINA's (bypass_fade.hpp), not Tracktion's, which switches
/// between two blocks and clicks: as far as Tracktion knows the plugin is
/// always enabled.
class HostedPlugin final : public tracktion::ExternalPlugin {
public:
  using Ptr = juce::ReferenceCountedObjectPtr<HostedPlugin>;

  static constexpr const char *xmlTypeName = "linaHosted";

  explicit HostedPlugin(const tracktion::PluginCreationInfo &info);
  ~HostedPlugin() override;

  HostedPlugin(const HostedPlugin &) = delete;
  HostedPlugin &operator=(const HostedPlugin &) = delete;
  HostedPlugin(HostedPlugin &&) = delete;
  HostedPlugin &operator=(HostedPlugin &&) = delete;

  /// Called on the message thread before and after every initialisation.
  /// Must not be empty; give ones that do nothing to stop.
  void setOnInitialise(std::function<void()> before,
                       std::function<void()> after) {
    onInitialising_ = std::move(before);
    onInitialised_ = std::move(after);
  }

  /// Called on the message thread when a playback graph is being made and
  /// the plugin's delay is not what it was for the last one. As above.
  void setOnDelayChanged(std::function<void()> callback) {
    onDelayChanged_ = std::move(callback);
  }

  /// Message thread.
  void setBypassed(bool bypassed) { bypass_.setBypassed(bypassed); }

  /// The parameters to set from the next block on, or null for none.
  void setAutomation(std::shared_ptr<HostedAutomation> automation) {
    automation_.publish(std::move(automation));
  }
  [[nodiscard]] std::shared_ptr<HostedAutomation> automation() const {
    return automation_.latest();
  }
  void attachLive(const LiveControl &live) { live_ = &live; }

  void initialise(const tracktion::PluginInitialisationInfo &info) override;
  void initialiseWithoutStopping(
      const tracktion::PluginInitialisationInfo &info) override;
  /// Not marked real-time: Tracktion's hosting locks (doc 14), and the
  /// plugin's own processing is not LINA's. The bypass around it is marked
  /// (BypassFade).
  void applyToBuffer(const tracktion::PluginRenderContext &context) override;

private:
  /// The delay the plugin reports, in frames, as the playback graph takes it.
  [[nodiscard]] int delayFrames(double sampleRate);

  /// The plugin's block: at the values the automation says, if there is any.
  void process(const tracktion::PluginRenderContext &context);
  void setParameters(HostedAutomation &automation, std::int64_t frame);
  void applyParts(HostedAutomation &automation,
                  const tracktion::PluginRenderContext &context,
                  std::int64_t start);

  std::function<void()> onInitialising_ = [] {};
  std::function<void()> onInitialised_ = [] {};
  std::function<void()> onDelayChanged_ = [] {};
  BypassFade bypass_;
  HandOff<HostedAutomation> automation_;
  LiveControl detached_;
  const LiveControl *live_{&detached_};
  std::atomic<double> rate_{0.0};
  /// The plugin's delay in frames, as the playback graph counts it.
  std::atomic<std::int64_t> delay_{0};
  /// The MIDI of a block that is split, of one part of it, and what the
  /// parts before gave. They have room from initialise() on.
  tracktion::MidiMessageArray blockMidi_;
  tracktion::MidiMessageArray partMidi_;
  tracktion::MidiMessageArray givenMidi_;
};

/// One open editor window. Destroying it closes the window.
class EditorWindow {
public:
  EditorWindow() = default;
  virtual ~EditorWindow() = default;

  EditorWindow(const EditorWindow &) = delete;
  EditorWindow &operator=(const EditorWindow &) = delete;
  EditorWindow(EditorWindow &&) = delete;
  EditorWindow &operator=(EditorWindow &&) = delete;

  virtual void retitle(const std::string &title) = 0;
  /// Brings the window in front of the others.
  virtual void raise() = 0;
};

/// Opens the windows that show plugin editors.
class EditorHost {
public:
  EditorHost() = default;
  virtual ~EditorHost() = default;

  EditorHost(const EditorHost &) = delete;
  EditorHost &operator=(const EditorHost &) = delete;
  EditorHost(EditorHost &&) = delete;
  EditorHost &operator=(EditorHost &&) = delete;

  /// A window showing the editor of `processor`, titled `title`, or null
  /// when it cannot be opened. When the user closes it, the window hides
  /// itself and calls `closed`, on the message thread; it is destroyed
  /// later, never inside that call.
  virtual std::unique_ptr<EditorWindow> open(juce::AudioProcessor &processor,
                                             const std::string &title,
                                             std::function<void()> closed) = 0;
};

/// The engine's own EditorHost: JUCE top-level windows, which on a Wayland
/// session run through Xwayland (doc 15, "Editor windows", 1). With
/// `onDesktop` false the windows are made but never put on the desktop, so
/// none opens: for tests. JUCE's desktop still comes up and asks for the X
/// display.
[[nodiscard]] std::unique_ptr<EditorHost>
makeDesktopEditorHost(bool onDesktop = true);

class HostedPlugins {
public:
  explicit HostedPlugins(tracktion::Engine &engine);
  ~HostedPlugins() = default;

  HostedPlugins(const HostedPlugins &) = delete;
  HostedPlugins &operator=(const HostedPlugins &) = delete;
  HostedPlugins(HostedPlugins &&) = delete;
  HostedPlugins &operator=(HostedPlugins &&) = delete;

  /// The plugins devices can stand for from now on. Feeds the engine's list
  /// of known plugins and has its LV2 host read the catalog's LV2 folders.
  /// A plugin whose engine description cannot be read is taken for missing.
  void setCatalog(const PluginCatalog &catalog);

  /// The binding for a device's plugin: the one hosted binding when the
  /// catalog has the plugin, else null. For DeviceRegistry::setFallback.
  /// The desktop editor host is in use until setEditorHost() replaces it.
  [[nodiscard]] const DeviceBinding *
  find(const model::PluginDescriptor &plugin) const;

  /// How stored state is read. State that could not be read before is
  /// tried again at once.
  void setStateLoader(StateLoader loader);
  void setEditorHost(std::unique_ptr<EditorHost> host);
  /// Called while a playback graph is being made when a plugin's delay has
  /// changed. Must not be empty.
  void setOnDelayChanged(std::function<void()> callback) {
    onDelayChanged_ = std::move(callback);
  }

  // --- What the binding does (DeviceBinding) ---

  [[nodiscard]] juce::ValueTree createState(const model::Device &device) const;
  void apply(tracktion::Plugin &plugin, const model::Device &device);
  void automate(model::DeviceId device, const DeviceAutomation &automation,
                const LiveControl &live);
  void release(model::DeviceId device);

  // --- Per device; a device that is not hosted, or whose plugin could not
  // be made, has nothing to give ---

  /// The plugin's state now, asked of the plugin. Clears its changed flag.
  [[nodiscard]] std::optional<std::string> pullState(model::DeviceId device);
  /// Devices whose plugin reported a change of its own (of its state, its
  /// program or a parameter) since it was made or its state was last
  /// pulled, with the number of such reports so far, in order of identity.
  /// Reports that values LINA handed over caused do not count.
  [[nodiscard]] std::vector<DeviceStateChange> changedStates() const;
  /// Engine::devicesMovedByAutomation().
  [[nodiscard]] std::vector<model::DeviceId> movedByAutomation() const;
  /// Engine::takeTouchedParameters().
  [[nodiscard]] std::vector<TouchedParameter> takeTouched();

  /// How often the LV2 host has been told to read folders: for tests.
  [[nodiscard]] int lv2Reads() const { return lv2Reads_; }
  /// The plugin's parameters as they are now, in the plugin's order.
  [[nodiscard]] std::vector<DeviceParameter>
  parameters(model::DeviceId device) const;
  /// The normalised value the plugin reads in `text` for one of its
  /// parameters.
  [[nodiscard]] std::optional<double>
  parameterFromText(model::DeviceId device, const std::string &parameter,
                    const std::string &text) const;
  /// Why the device's plugin does not run as stored, if it does not.
  [[nodiscard]] std::optional<DeviceProblem>
  problem(model::DeviceId device) const;

  [[nodiscard]] bool hasEditor(model::DeviceId device) const;
  [[nodiscard]] std::expected<void, std::string>
  openEditor(model::DeviceId device, const std::string &title);
  void closeEditor(model::DeviceId device);
  void closeAllEditors();
  [[nodiscard]] bool isEditorOpen(model::DeviceId device) const;

private:
  /// Counts what the plugin says changed, and tells what the user does in
  /// the plugin's own editor from what LINA's automation does; on any thread.
  ///
  /// Neither of JUCE's hosts reports a value LINA sets. What they report of
  /// an automated parameter is:
  ///   - the user's hand, between the begin and the end of a gesture, as
  ///     VST3 editors must say and LV2 editors may;
  ///   - from an LV2 editor that does not, the value alone. It is told from
  ///     a plugin's echo of the automation by differing from it;
  ///   - from a VST3 plugin, its own processor's echo of the automation.
  /// An echo is no change of the plugin's own.
  class ChangeWatch final : public juce::AudioProcessorListener {
  public:
    void audioProcessorParameterChanged(juce::AudioProcessor *processor,
                                        int index, float value)
        [[clang::nonblocking]] override;
    void audioProcessorChanged(juce::AudioProcessor *processor,
                               const ChangeDetails &details)
        [[clang::nonblocking]] override;
    void
    audioProcessorParameterChangeGestureBegin(juce::AudioProcessor *processor,
                                              int index)
        [[clang::nonblocking]] override;
    void
    audioProcessorParameterChangeGestureEnd(juce::AudioProcessor *processor,
                                            int index)
        [[clang::nonblocking]] override;

    std::atomic<std::uint64_t> reports{0};
    /// LINA is handing values or state over: what is reported now is no
    /// hand of the user's.
    std::atomic<bool> handing{false};
    /// The plugin has reported something of its own accord.
    std::atomic<bool> spoke{false};
    /// An editor is open whose edits may come without a gesture.
    std::atomic<bool> bareEdits{false};
    /// Replaced only while nothing listens.
    std::shared_ptr<ParameterWatches> parameters =
        std::make_shared<ParameterWatches>();

  private:
    void report() [[clang::nonblocking]];
    static void touch(ParameterWatch &parameter) [[clang::nonblocking]];
    ParameterWatch &at(int index) [[clang::nonblocking]];
  };

  struct Hosted {
    HostedPlugin *plugin{nullptr};
    /// The instance the watch listens to; null while it listens to none.
    juce::AudioPluginInstance *watched{nullptr};
    std::unique_ptr<ChangeWatch> watch = std::make_unique<ChangeWatch>();
    /// The plugin's own reports answered by the last pull, and the reports
    /// that LINA's handing over caused since (ChangeWatch counts both).
    std::uint64_t pulledReports{0};
    std::uint64_t handedReports{0};
    /// The reports there were when the running initialisation began.
    std::uint64_t reportsBefore{0};
    /// The state reference the device has, the one last handed over, and
    /// the bytes the plugin was last known to hold (pulled from it or
    /// handed to it).
    std::string wantedState;
    std::string appliedState;
    /// The values the document stores for the device.
    std::map<std::string, double> wantedParameters;
    std::optional<std::string> knownState;
    std::optional<std::string> stateProblem;
    std::map<std::string, double> appliedParameters;
    /// The parameters that follow an envelope now, and the value each had
    /// before it did, for one the device stores no value of.
    std::map<std::string, float> automated;
    /// An envelope has moved it since its state was last pulled, or since it
    /// was made.
    bool driven{false};
    /// Its editor has been open since then.
    bool editorSeen{false};
    model::PluginDescriptor descriptor;
    std::unique_ptr<EditorWindow> editor;
    /// The values of each parameter that is a choice between named ones, by
    /// its identifier (DeviceParameter::choices), read once per instance.
    std::map<std::string, std::vector<double>> choices;

    [[nodiscard]] std::vector<double>
    choicesFor(const std::string &parameter) const {
      const auto found = choices.find(parameter);
      return found == choices.end() ? std::vector<double>{} : found->second;
    }
  };

  class Binding final : public DeviceBinding {
  public:
    explicit Binding(HostedPlugins &owner) : owner_(&owner) {}
    [[nodiscard]] juce::ValueTree
    createState(const model::Device &device) const override {
      return owner_->createState(device);
    }
    void apply(tracktion::Plugin &plugin,
               const model::Device &device) const override {
      owner_->apply(plugin, device);
    }
    void automate([[maybe_unused]] tracktion::Plugin &plugin,
                  model::DeviceId device, const DeviceAutomation &automation,
                  const LiveControl &live) const override {
      owner_->automate(device, automation, live);
    }
    void release([[maybe_unused]] tracktion::Plugin &plugin,
                 model::DeviceId device) const override {
      owner_->release(device);
    }

  private:
    HostedPlugins *owner_;
  };

  /// The instance of a hosted device's plugin, watched; null without one.
  static juce::AudioPluginInstance *instanceOf(Hosted &hosted);
  [[nodiscard]] const Hosted *find(model::DeviceId device) const;
  /// Hands the plugin the state and the values the device has now.
  void handOver(Hosted &hosted, juce::AudioPluginInstance &instance);
  /// Whether the plugin was given state.
  bool restoreState(Hosted &hosted, juce::AudioPluginInstance &instance);
  /// Has the LV2 host read `folders`, unless they are the ones it read and
  /// it knows every plugin of `uris` already.
  void loadLv2Folders(const std::vector<std::filesystem::path> &folders,
                      const std::set<std::string> &uris);
  /// Hands the plugin every parameter value of the device again.
  void reapply(model::DeviceId device);
  /// Has the audio thread set every automated parameter again, and those
  /// whose release it has still to do to what they are now.
  static void resend(const Hosted &hosted, bool restored);
  /// The releases the audio thread has still to do, with today's values;
  /// after a state was `restored`, a value the document does not store is
  /// the state's.
  static std::vector<HostedAutomation::Release>
  pendingReleases(const Hosted &hosted, bool restored);
  /// The user closed the device's editor window: it is retired, to be
  /// destroyed by the next call.
  void closed(model::DeviceId device);
  static void unwatch(Hosted &hosted);

  tracktion::Engine *engine_;
  Binding binding_{*this};
  /// The engine's description of every plugin of the catalog, by format
  /// and identifier. A plugin whose description cannot be read is left out.
  std::map<std::pair<std::string, std::string>, juce::PluginDescription>
      descriptions_;
  StateLoader loader_;
  std::function<void()> onDelayChanged_ = [] {};
  std::unique_ptr<EditorHost> editorHost_;
  std::vector<std::filesystem::path> lv2Folders_;
  std::set<std::string> lv2Uris_;
  int lv2Reads_{0};
  /// Windows the user closed, destroyed at the start of the next call that
  /// opens, closes or lets go of anything.
  std::vector<std::unique_ptr<EditorWindow>> retired_;
  std::map<model::DeviceId, Hosted> hosted_;
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_HOSTED_PLUGINS_HPP
