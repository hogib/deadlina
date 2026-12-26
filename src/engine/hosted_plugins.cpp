// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/hosted_plugins.hpp"

#include "lina/engine/internal/plugin_scan.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <numeric>
#include <set>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>

namespace lina::engine::internal {

namespace {

namespace te = tracktion;

/// The longest text a parameter is asked for.
constexpr int textLength = 128;

/// MIDI messages of one block there is room for without allocating.
constexpr int midiRoom = 1'024;

/// Two values of a parameter this close are one: LV2 values go through the
/// port's own range and back.
constexpr float sameValue = 1e-4F;

/// A parameter's stable identifier as the document stores it: the format's
/// own (doc 16). JUCE names a VST3 parameter by its ParamID in decimal,
/// which is LINA's form too; it names an LV2 control port "sym:<symbol>"
/// and a patch parameter "des:<property URI>", where LINA stores the symbol
/// or the URI alone.
std::string parameterId(const juce::HostedAudioProcessorParameter &parameter) {
  const juce::String id = parameter.getParameterID();
  if (id.startsWith("sym:") || id.startsWith("des:")) {
    return id.substring(4).toStdString();
  }
  return id.toStdString();
}

/// The place of a parameter in the plugin's list, or nothing.
std::optional<int> findIndex(juce::AudioPluginInstance const &instance,
                             const std::string &id) {
  for (int index = 0; index < instance.getParameters().size(); ++index) {
    if (parameterId(*instance.getHostedParameter(index)) == id) {
      return index;
    }
  }
  return std::nullopt;
}

juce::HostedAudioProcessorParameter *
findParameter(juce::AudioPluginInstance const &instance,
              const std::string &id) {
  const std::optional<int> index = findIndex(instance, id);
  return index ? instance.getHostedParameter(*index) : nullptr;
}

// --- Values typed as text ---
//
// JUCE answers every text with a value: a default or zero for one it cannot
// read, an end of the range for a number past it. None of that is what was
// typed, so what comes back is held against what the parameter shows.

/// A stepped parameter with more values than this is typed as a number.
constexpr int mostNamedSteps = 1'000;

struct TypedNumber {
  double value = 0.0;
  /// Half of the last digit written: how far a rounded number may be off.
  double precision = 0.0;
  /// Nothing follows it.
  bool whole = false;
};

/// The number a text starts with, with a decimal point or comma; one in
/// thousands ("1.2 kHz") as what it stands for.
std::optional<TypedNumber> numberIn(const juce::String &text) {
  std::string plain = text.trim().toStdString();
  std::ranges::replace(plain, ',', '.');
  if (plain.starts_with('+')) {
    plain.erase(0, 1);
  }
  TypedNumber number;
  const std::string_view all(plain);
  const char *first = std::to_address(all.begin());
  const auto [end, error] =
      std::from_chars(first, std::to_address(all.end()), number.value);
  if (error != std::errc{} || !std::isfinite(number.value)) {
    return std::nullopt;
  }
  const auto length = static_cast<std::size_t>(end - first);
  const std::string_view digits = all.substr(0, length);
  const std::size_t point = digits.find('.');
  const auto decimals =
      point == std::string_view::npos ? 0 : digits.size() - point - 1;
  number.precision = 0.5 * std::pow(10.0, -static_cast<double>(decimals));
  std::string_view rest = all.substr(length);
  number.whole = rest.empty();
  rest.remove_prefix(std::min(rest.find_first_not_of(' '), rest.size()));
  if (rest.starts_with('k')) {
    constexpr double thousand = 1'000.0;
    number.value *= thousand;
    number.precision *= thousand;
  }
  return number;
}

juce::String shownAt(const juce::HostedAudioProcessorParameter &parameter,
                     float value) {
  return parameter.getText(value, textLength).trim();
}

/// The normalised values of an LV2 enumeration, in order; none for any other
/// parameter. JUCE tells how many there are but not where: each stretch of the
/// range is shown under the name of the value nearest to it, and a name gives
/// its value.
std::vector<double>
choicesOf(const juce::HostedAudioProcessorParameter &parameter) {
  if (!parameter.isDiscrete() || parameter.isBoolean() ||
      parameter.getNumSteps() < 2 || parameter.getAllValueStrings().isEmpty()) {
    return {};
  }
  struct Stretch {
    float from;
    float to;
  };
  // Two values closer than this are taken for one.
  constexpr float finest = 1e-6F;
  const auto nameAt = [&parameter](float value) {
    return parameter.getText(value, textLength);
  };
  std::set<double> values{
      parameter.getValueForText(nameAt(0.0F)),
      parameter.getValueForText(nameAt(1.0F)),
  };
  std::vector<Stretch> open{{.from = 0.0F, .to = 1.0F}};
  while (!open.empty()) {
    const Stretch each = open.back();
    open.pop_back();
    if (each.to - each.from < finest || nameAt(each.from) == nameAt(each.to)) {
      continue;
    }
    const float middle = std::midpoint(each.from, each.to);
    values.insert(parameter.getValueForText(nameAt(middle)));
    open.push_back({.from = each.from, .to = middle});
    open.push_back({.from = middle, .to = each.to});
  }
  return {values.begin(), values.end()};
}

/// The value of a stepped parameter that is shown as `typed`, in any letter
/// case, or as the same number. `choices` are its values when they are not
/// evenly spaced.
std::optional<double>
stepNamed(const juce::HostedAudioProcessorParameter &parameter,
          std::vector<double> choices, const juce::String &typed) {
  if (choices.empty()) {
    const int last = parameter.getNumSteps() - 1;
    for (int step = 0; step <= last; ++step) {
      choices.push_back(static_cast<float>(step) /
                        static_cast<float>(std::max(last, 1)));
    }
  }
  const auto number = numberIn(typed);
  std::optional<double> alike;
  for (const double value : choices) {
    const juce::String shown = shownAt(parameter, static_cast<float>(value));
    if (shown == typed) {
      return value;
    }
    const auto shownNumber = numberIn(shown);
    if (!alike &&
        (shown.equalsIgnoreCase(typed) ||
         (number && number->whole && shownNumber && shownNumber->whole &&
          number->value == shownNumber->value))) {
      alike = value;
    }
  }
  return alike;
}

/// JUCE reads the number itself for an LV2 port, and wants it in the range,
/// whose ends the port shows.
std::optional<double>
lv2Value(const juce::HostedAudioProcessorParameter &parameter,
         const juce::String &typed) {
  const auto number = numberIn(typed);
  const auto lowest = numberIn(shownAt(parameter, 0.0F));
  const auto highest = numberIn(shownAt(parameter, 1.0F));
  if (!number || !lowest || !highest || number->value < lowest->value ||
      number->value > highest->value) {
    return std::nullopt;
  }
  return parameter.getValueForText(juce::String(number->value));
}

/// The plugin's own reading, if it shows the value it gives as what was
/// typed: a plugin that reads no text, and one that holds a number to its
/// range, show something else.
std::optional<double>
readByPlugin(const juce::HostedAudioProcessorParameter &parameter,
             const juce::String &typed) {
  const float value = parameter.getValueForText(typed);
  // Not a number is refused too.
  if (std::isnan(value) || value < 0.0F || value > 1.0F) {
    return std::nullopt;
  }
  const juce::String shown = shownAt(parameter, value);
  if (shown.equalsIgnoreCase(typed)) {
    return value;
  }
  const auto number = numberIn(typed);
  const auto shownNumber = numberIn(shown);
  constexpr double slack = 1.001;
  const bool same = number && shownNumber &&
                    std::abs(number->value - shownNumber->value) <=
                        shownNumber->precision * slack;
  return same ? std::optional<double>(value) : std::nullopt;
}

std::string stateOf(juce::AudioPluginInstance &instance) {
  juce::MemoryBlock block;
  instance.getStateInformation(block);
  return {static_cast<const char *>(block.getData()), block.getSize()};
}

class DesktopWindow final : public juce::DocumentWindow, public EditorWindow {
public:
  DesktopWindow(std::unique_ptr<juce::AudioProcessorEditor> editor,
                const std::string &title, std::function<void()> closed,
                bool onDesktop)
      : juce::DocumentWindow(juce::String(title), juce::Colours::black,
                             juce::DocumentWindow::closeButton, onDesktop),
        editor_(editor.get()), closed_(std::move(closed)) {
    setUsingNativeTitleBar(true);
    setResizable(editor->isResizable(), false);
    setContentOwned(editor.release(), true);
    setVisible(true);
  }

  ~DesktopWindow() override {
    // JUCE's contract: the processor hears of its editor's end before the
    // editor goes, with the window's content.
    editor_->processor.editorBeingDeleted(editor_);
    clearContentComponent();
  }

  DesktopWindow(const DesktopWindow &) = delete;
  DesktopWindow &operator=(const DesktopWindow &) = delete;
  DesktopWindow(DesktopWindow &&) = delete;
  DesktopWindow &operator=(DesktopWindow &&) = delete;

  void closeButtonPressed() override {
    // The window cannot be destroyed inside its own call: it is hidden here,
    // and destroyed by the next call into the hosted plugins.
    setVisible(false);
    closed_();
  }

  void retitle(const std::string &title) override {
    setName(juce::String(title));
  }
  void raise() override { toFront(true); }

private:
  /// The window's content, which the window owns.
  juce::AudioProcessorEditor *editor_;
  std::function<void()> closed_;
};

class DesktopEditorHost final : public EditorHost {
public:
  explicit DesktopEditorHost(bool onDesktop) : onDesktop_(onDesktop) {}

  std::unique_ptr<EditorWindow> open(juce::AudioProcessor &processor,
                                     const std::string &title,
                                     std::function<void()> closed) override {
    std::unique_ptr<juce::AudioProcessorEditor> editor(
        processor.createEditorIfNeeded());
    if (editor == nullptr) {
      return nullptr;
    }
    return std::make_unique<DesktopWindow>(std::move(editor), title,
                                           std::move(closed), onDesktop_);
  }

private:
  bool onDesktop_;
};

} // namespace

HostedPlugin::HostedPlugin(const te::PluginCreationInfo &info)
    : ExternalPlugin(info) {}

HostedPlugin::~HostedPlugin() = default;

void HostedPlugin::initialise(const te::PluginInitialisationInfo &info) {
  onInitialising_();
  ExternalPlugin::initialise(info);
  const int delay = delayFrames(info.sampleRate);
  bypass_.prepare(info.sampleRate, info.blockSizeSamples, delay);
  onDelayChanged_();
  rate_.store(info.sampleRate);
  delay_.store(delay);
  automation_.retire();
  for (te::MidiMessageArray *midi : {&blockMidi_, &partMidi_, &givenMidi_}) {
    midi->reserve(midiRoom);
  }
  onInitialised_();
  // An instance made anew has been given the device's own values: the
  // automated ones are set again.
  if (const auto automation = automation_.latest()) {
    std::ranges::fill(automation->sent,
                      std::numeric_limits<float>::quiet_NaN());
  }
}

void HostedPlugin::initialiseWithoutStopping(
    const te::PluginInitialisationInfo &info) {
  ExternalPlugin::initialiseWithoutStopping(info);
  automation_.retire();
  // The delay may be what the graph was made anew for.
  const int delay = delayFrames(info.sampleRate);
  if (delay != delay_.load()) {
    delay_.store(delay);
    bypass_.setDelay(delay);
    onDelayChanged_();
  }
}

void HostedPlugin::setParameters(HostedAutomation &automation,
                                 std::int64_t frame) {
  // Only the main thread takes the instance away, with the graph down.
  const juce::AudioPluginInstance *instance = getAudioPluginInstance();
  if (instance == nullptr) {
    return;
  }
  const auto set = [instance](int index, float value) {
    if (index < instance->getParameters().size()) {
      instance->getHostedParameter(index)->setValue(value);
    }
  };
  if (!automation.released.load(std::memory_order_relaxed)) {
    for (const HostedAutomation::Release &release : automation.releases) {
      set(release.parameter, release.value);
    }
    // After the values: whoever sees it may set others.
    automation.released.store(true, std::memory_order_release);
  }
  for (std::size_t index = 0; index < automation.parameters.size(); ++index) {
    const int parameter = automation.parameters.at(index);
    ParameterWatch &watch =
        automation.watches->at(static_cast<std::size_t>(parameter));
    if (watch.touched.load(std::memory_order_acquire)) {
      continue;
    }
    const auto value =
        static_cast<float>(heldValue(automation.curves.at(index), frame));
    // Never equal to the NaN of a value not sent yet.
    if (value != automation.sent.at(index)) {
      automation.sent.at(index) = value;
      watch.sent.store(value, std::memory_order_relaxed);
      set(parameter, value);
    }
  }
}

void HostedPlugin::process(const te::PluginRenderContext &context) {
  HostedAutomation *automation = automation_.take();
  if (automation == nullptr) {
    automation_.release();
    ExternalPlugin::applyToBuffer(context);
    return;
  }
  const bool held = live_->held();
  const std::int64_t start =
      held ? automation->time.frame(live_->runStartTick())
           : te::toSamples(context.editTime.getStart(), rate_.load()) +
                 delay_.load();
  setParameters(*automation, start);
  if (held || !context.isPlaying) {
    ExternalPlugin::applyToBuffer(context);
  } else {
    applyParts(*automation, context, start);
  }
  automation_.release();
}

void HostedPlugin::applyParts(HostedAutomation &automation,
                              const te::PluginRenderContext &context,
                              std::int64_t start) {
  const std::int64_t end = start + context.bufferNumSamples;
  std::int64_t to = partEnd(automation.curves, start, end);
  if (to >= end) {
    ExternalPlugin::applyToBuffer(context);
    return;
  }
  const double rate = rate_.load();
  // The graph's nodes always have an array. It gets its own storage back.
  te::MidiMessageArray &midi = *context.bufferForMidiMessages;
  blockMidi_.clear();
  blockMidi_.swapWith(midi);
  givenMidi_.clear();
  auto *next = blockMidi_.begin();
  for (std::int64_t from = start; from < end;) {
    const auto offset = static_cast<double>(from - start) / rate;
    partMidi_.clear();
    partMidi_.isAllNotesOff = blockMidi_.isAllNotesOff && from == start;
    // A message belongs to the frame the plugin host would put it on.
    while (
        next != blockMidi_.end() &&
        (to == end || start + std::llround(next->getTimeStamp() * rate) < to)) {
      const double time = std::max(0.0, next->getTimeStamp() - offset);
      partMidi_.add(std::move(*next), time);
      std::advance(next, 1);
    }
    te::PluginRenderContext part(context);
    part.bufferStartSample += static_cast<int>(from - start);
    part.bufferNumSamples = static_cast<int>(to - from);
    part.bufferForMidiMessages = &partMidi_;
    const te::TimePosition begins =
        context.editTime.getStart() + te::TimeDuration::fromSeconds(offset);
    part.editTime = {begins, te::TimeDuration::fromSamples(to - from, rate)};
    ExternalPlugin::applyToBuffer(part);
    givenMidi_.mergeFromAndClearWithOffset(partMidi_, offset);
    from = to;
    if (from < end) {
      to = partEnd(automation.curves, from, end);
      setParameters(automation, from);
    }
  }
  blockMidi_.swapWith(midi);
  midi.clear();
  midi.isAllNotesOff = givenMidi_.isAllNotesOff;
  for (te::MidiMessageWithSource &message : givenMidi_) {
    midi.add(std::move(message));
  }
}

int HostedPlugin::delayFrames(double sampleRate) {
  return static_cast<int>(std::lround(getLatencySeconds() * sampleRate));
}

void HostedPlugin::applyToBuffer(const te::PluginRenderContext &context) {
  // The most channels a hosted plugin is given room for here; the bypass
  // leaves any beyond them to the plugin. The playback graph always gives a
  // buffer.
  constexpr std::size_t maxChannels = 64;
  std::array<float *, maxChannels> channels{};
  const auto count =
      std::min(maxChannels,
               static_cast<std::size_t>(context.destBuffer->getNumChannels()));
  for (std::size_t channel = 0; channel < count; ++channel) {
    channels.at(channel) = context.destBuffer->getWritePointer(
        static_cast<int>(channel), context.bufferStartSample);
  }
  const std::span used = std::span(channels).first(count);
  bypass_.keepInput(used, context.bufferNumSamples);
  process(context);
  bypass_.mix(used, context.bufferNumSamples);
}

std::unique_ptr<EditorHost> makeDesktopEditorHost(bool onDesktop) {
  return std::make_unique<DesktopEditorHost>(onDesktop);
}

ParameterWatch &HostedPlugins::ChangeWatch::at(int index)
    [[clang::nonblocking]] {
  // JUCE names a parameter by its place in the processor's list, which has
  // one watch for each.
  return *std::next(parameters->data(), index);
}

void HostedPlugins::ChangeWatch::report() [[clang::nonblocking]] {
  if (!handing.load(std::memory_order_relaxed)) {
    spoke.store(true, std::memory_order_relaxed);
  }
  reports.fetch_add(1, std::memory_order_relaxed);
}

void HostedPlugins::ChangeWatch::touch(ParameterWatch &parameter)
    [[clang::nonblocking]] {
  parameter.touched.store(true, std::memory_order_release);
  parameter.untold.store(true, std::memory_order_release);
}

void HostedPlugins::ChangeWatch::audioProcessorParameterChanged(
    [[maybe_unused]] juce::AudioProcessor *processor, int index, float value)
    [[clang::nonblocking]] {
  ParameterWatch &parameter = at(index);
  if (!handing.load(std::memory_order_relaxed)) {
    const bool follows = parameter.automated.load(std::memory_order_acquire) &&
                         !parameter.touched.load(std::memory_order_acquire);
    const bool byHand =
        parameter.held.load(std::memory_order_relaxed) ||
        (bareEdits.load(std::memory_order_relaxed) &&
         (!follows ||
          std::abs(value - parameter.sent.load(std::memory_order_relaxed)) >
              sameValue));
    if (follows && !byHand) {
      return;
    }
    if (byHand) {
      touch(parameter);
    }
  }
  report();
}

void HostedPlugins::ChangeWatch::audioProcessorParameterChangeGestureBegin(
    [[maybe_unused]] juce::AudioProcessor *processor, int index)
    [[clang::nonblocking]] {
  ParameterWatch &parameter = at(index);
  parameter.held.store(true, std::memory_order_relaxed);
  touch(parameter);
  report();
}

void HostedPlugins::ChangeWatch::audioProcessorParameterChangeGestureEnd(
    [[maybe_unused]] juce::AudioProcessor *processor, int index)
    [[clang::nonblocking]] {
  at(index).held.store(false, std::memory_order_relaxed);
}

void HostedPlugins::ChangeWatch::audioProcessorChanged(
    [[maybe_unused]] juce::AudioProcessor *processor,
    const ChangeDetails &details) [[clang::nonblocking]] {
  if (details.nonParameterStateChanged || details.programChanged) {
    report();
  }
}

HostedPlugins::HostedPlugins(te::Engine &engine)
    : engine_(&engine), editorHost_(makeDesktopEditorHost()) {}

void HostedPlugins::setCatalog(const PluginCatalog &catalog) {
  descriptions_.clear();
  auto &manager = engine_->getPluginManager();
  manager.knownPluginList.clear();
  std::set<std::string> lv2Uris;
  for (const PluginInfo &plugin : catalog.plugins) {
    // One rule for a plugin found more than once: the catalog's own.
    if (catalog.find(plugin.descriptor) != &plugin) {
      continue;
    }
    if (const auto description = descriptionOf(plugin)) {
      manager.knownPluginList.addType(*description);
      descriptions_.emplace(
          std::pair{plugin.descriptor.format, plugin.descriptor.identifier},
          *description);
      if (plugin.descriptor.format == lv2Format) {
        lv2Uris.insert(plugin.descriptor.identifier);
      }
    }
  }
  loadLv2Folders(catalog.lv2Folders, lv2Uris);
}

void HostedPlugins::loadLv2Folders(
    const std::vector<std::filesystem::path> &folders,
    const std::set<std::string> &uris) {
  // JUCE's LV2 host leaks a little each time it reads folders again
  // (docs/design/14, "Known third-party issues"): only when there are other
  // folders, or plugins it has not read yet.
  const bool known =
      folders == lv2Folders_ && std::ranges::includes(lv2Uris_, uris);
  if (folders.empty() || known) {
    return;
  }
  juce::FileSearchPath path;
  for (const std::filesystem::path &folder : folders) {
    path.add(juce::File(juce::String(folder.string())));
  }
  for (auto *format :
       engine_->getPluginManager().pluginFormatManager.getFormats()) {
    if (format->getName() == juce::LV2PluginFormat::getFormatName()) {
      std::ignore = format->searchPathsForPlugins(path, true, false);
    }
  }
  if (folders != lv2Folders_) {
    lv2Uris_.clear();
  }
  lv2Folders_ = folders;
  lv2Uris_.insert(uris.begin(), uris.end());
  ++lv2Reads_;
}

const DeviceBinding *
HostedPlugins::find(const model::PluginDescriptor &plugin) const {
  return descriptions_.contains(std::pair{plugin.format, plugin.identifier})
             ? &binding_
             : nullptr;
}

void HostedPlugins::setEditorHost(std::unique_ptr<EditorHost> host) {
  closeAllEditors();
  editorHost_ = std::move(host);
}

juce::ValueTree HostedPlugins::createState(const model::Device &device) const {
  auto state = te::ExternalPlugin::create(
      *engine_, descriptions_.at(
                    std::pair{device.plugin.format, device.plugin.identifier}));
  state.setProperty(te::IDs::type, HostedPlugin::xmlTypeName, nullptr);
  return state;
}

juce::AudioPluginInstance *HostedPlugins::instanceOf(Hosted &hosted) {
  juce::AudioPluginInstance *instance = hosted.plugin->getAudioPluginInstance();
  // An instance made anew is watched; the one watched before is gone with
  // its listeners.
  if (instance != nullptr && instance != hosted.watched) {
    hosted.watched = instance;
    const auto count =
        static_cast<std::size_t>(instance->getParameters().size());
    if (hosted.watch->parameters->size() != count) {
      hosted.watch->parameters = std::make_shared<ParameterWatches>(count);
    }
    instance->addListener(hosted.watch.get());
    hosted.choices.clear();
    if (hosted.descriptor.format == "LV2") {
      for (int index = 0; index < instance->getParameters().size(); ++index) {
        const auto &parameter = *instance->getHostedParameter(index);
        if (auto choices = choicesOf(parameter); !choices.empty()) {
          hosted.choices.emplace(parameterId(parameter), std::move(choices));
        }
      }
    }
  }
  return instance;
}

void HostedPlugins::unwatch(Hosted &hosted) {
  if (hosted.watched != nullptr &&
      hosted.plugin->getAudioPluginInstance() == hosted.watched) {
    hosted.watched->removeListener(hosted.watch.get());
  }
  hosted.watched = nullptr;
}

void HostedPlugins::apply(te::Plugin &plugin, const model::Device &device) {
  // The binding makes only plugins of this kind (createState()).
  auto &external = dynamic_cast<HostedPlugin &>(plugin);
  Hosted &hosted = hosted_[device.id];
  if (hosted.plugin != &external) {
    hosted.plugin = &external;
    external.setOnInitialise(
        [this, id = device.id] {
          Hosted &hosted = hosted_.at(id);
          hosted.reportsBefore = hosted.watch->reports.load();
          hosted.watch->handing.store(true);
        },
        [this, id = device.id] { reapply(id); });
    external.setOnDelayChanged([this] { onDelayChanged_(); });
  }
  hosted.descriptor = device.plugin;
  hosted.wantedState = device.stateRef;
  hosted.wantedParameters.clear();
  for (const model::ParameterValue &value : device.parameters) {
    hosted.wantedParameters.emplace(value.id, value.value);
  }
  if (juce::AudioPluginInstance *instance = instanceOf(hosted)) {
    handOver(hosted, *instance);
  }
}

void HostedPlugins::handOver(Hosted &hosted,
                             juce::AudioPluginInstance &instance) {
  // What the plugin reports while LINA hands it values is no change of its
  // own; a change it reported before stays pending.
  const std::uint64_t reportsBefore = hosted.watch->reports.load();
  hosted.watch->handing.store(true);
  const bool restored = hosted.wantedState != hosted.appliedState &&
                        restoreState(hosted, instance);
  if (restored) {
    // The values LINA set apply over the state: all of them again.
    hosted.appliedParameters.clear();
    for (auto &[id, before] : hosted.automated) {
      // An automated parameter is one the plugin has.
      before = findParameter(instance, id)->getValue();
    }
  }
  for (const auto &[id, value] : hosted.wantedParameters) {
    const auto before = hosted.appliedParameters.find(id);
    // One that follows an envelope takes its value when it no longer does.
    if (!hosted.automated.contains(id) &&
        (before == hosted.appliedParameters.end() || before->second != value)) {
      if (auto *parameter = findParameter(instance, id)) {
        parameter->setValue(static_cast<float>(value));
      }
    }
  }
  hosted.appliedParameters = hosted.wantedParameters;
  resend(hosted, restored);
  hosted.watch->handing.store(false);
  hosted.handedReports += hosted.watch->reports.load() - reportsBefore;
}

bool HostedPlugins::restoreState(Hosted &hosted,
                                 juce::AudioPluginInstance &instance) {
  // A reference whose state cannot be read is not taken as handed over: it
  // is tried again with the next change of the device or of the loader.
  const std::string &reference = hosted.wantedState;
  hosted.stateProblem.reset();
  if (reference.empty()) {
    hosted.appliedState = reference;
    return false;
  }
  if (!loader_) {
    hosted.stateProblem = "no state can be read";
    return false;
  }
  auto bytes = loader_(reference);
  if (!bytes) {
    hosted.stateProblem = bytes.error();
    return false;
  }
  hosted.appliedState = reference;
  const bool other = hosted.knownState != *bytes;
  if (other) {
    instance.setStateInformation(bytes->data(),
                                 static_cast<int>(bytes->size()));
  }
  hosted.knownState = std::move(*bytes);
  return other;
}

std::vector<HostedAutomation::Release>
HostedPlugins::pendingReleases(const Hosted &hosted, bool restored) {
  std::vector<HostedAutomation::Release> pending;
  const auto current = hosted.plugin->automation();
  if (current == nullptr || current->released.load(std::memory_order_acquire)) {
    return pending;
  }
  for (HostedAutomation::Release release : current->releases) {
    const auto stored = hosted.appliedParameters.find(release.id);
    if (stored != hosted.appliedParameters.end()) {
      release.value = static_cast<float>(stored->second);
    } else if (restored) {
      continue;
    }
    pending.push_back(std::move(release));
  }
  return pending;
}

void HostedPlugins::resend(const Hosted &hosted, bool restored) {
  auto pending = pendingReleases(hosted, restored);
  const auto current = hosted.plugin->automation();
  if (current == nullptr || (!restored && pending.empty())) {
    return;
  }
  auto next = std::make_shared<HostedAutomation>(current->time);
  next->parameters = current->parameters;
  next->curves = current->curves;
  next->sent.assign(current->curves.size(),
                    std::numeric_limits<float>::quiet_NaN());
  next->releases = std::move(pending);
  next->watches = current->watches;
  hosted.plugin->setAutomation(std::move(next));
}

void HostedPlugins::reapply(model::DeviceId device) {
  // Called only while the device is held: release() takes the call away.
  Hosted &hosted = hosted_.at(device);
  if (const juce::AudioPluginInstance *instance = instanceOf(hosted)) {
    for (const auto &[id, value] : hosted.appliedParameters) {
      if (auto *parameter = findParameter(*instance, id)) {
        parameter->setValue(static_cast<float>(value));
      }
    }
  }
  // JUCE's LV2 host hands the plugin its own state again to prepare it, and
  // reports every value of it.
  hosted.watch->handing.store(false);
  hosted.handedReports += hosted.watch->reports.load() - hosted.reportsBefore;
}

void HostedPlugins::automate(model::DeviceId device,
                             const DeviceAutomation &automation,
                             const LiveControl &live) {
  // Called only for a device the binding has applied (DeviceBinding).
  Hosted &hosted = hosted_.at(device);
  hosted.plugin->attachLive(live);
  const juce::AudioPluginInstance *instance = instanceOf(hosted);
  if (instance == nullptr) {
    return;
  }
  auto next = std::make_shared<HostedAutomation>(automation.time);
  next->watches = hosted.watch->parameters;
  std::map<std::string, float> automated;
  for (const DeviceAutomation::Parameter &parameter : automation.parameters) {
    const std::optional<int> index = findIndex(*instance, parameter.id);
    if (!index) {
      continue;
    }
    const auto &target = *instance->getHostedParameter(*index);
    const auto known = hosted.automated.find(parameter.id);
    ParameterWatch &watch = next->watches->at(static_cast<std::size_t>(*index));
    if (known == hosted.automated.end()) {
      // Whoever moved it before, the envelope has it now.
      watch.touched.store(false);
      watch.sent.store(std::numeric_limits<float>::quiet_NaN());
      watch.automated.store(true);
    }
    automated.emplace(parameter.id, known != hosted.automated.end()
                                        ? known->second
                                        : target.getValue());
    next->parameters.push_back(*index);
    next->curves.push_back(AutomationCurve::fromPoints(
        parameter.points, automation.time, target.isDiscrete()));
    next->sent.push_back(std::numeric_limits<float>::quiet_NaN());
  }
  // What a release before this one has still to do is done with it, unless
  // the parameter is automated again.
  next->releases = pendingReleases(hosted, false);
  std::erase_if(next->releases,
                [&automated](const HostedAutomation::Release &release) {
                  return automated.contains(release.id);
                });
  for (const auto &[id, before] : hosted.automated) {
    if (automated.contains(id)) {
      continue;
    }
    // An automated parameter is one the plugin has.
    const int index = findIndex(*instance, id).value_or(0);
    ParameterWatch &watch = next->watches->at(static_cast<std::size_t>(index));
    watch.automated.store(false);
    if (watch.touched.load()) {
      // The user's hand is on it: it stays where it is, and the document is
      // about to store that (Engine::takeTouchedParameters()).
      hosted.appliedParameters.insert_or_assign(
          id, instance->getHostedParameter(index)->getValue());
      continue;
    }
    const auto stored = hosted.appliedParameters.find(id);
    next->releases.push_back({
        .parameter = index,
        .id = id,
        .value = stored != hosted.appliedParameters.end()
                     ? static_cast<float>(stored->second)
                     : before,
    });
  }
  hosted.automated = std::move(automated);
  hosted.driven |= !hosted.automated.empty();
  const std::vector<HostedAutomation::Release> releases = next->releases;
  hosted.plugin->setAutomation(std::move(next));
  // Also at once, for when no block runs; the audio thread does the same
  // with its first block, after whatever it still set from the envelopes
  // before.
  for (const HostedAutomation::Release &release : releases) {
    instance->getHostedParameter(release.parameter)->setValue(release.value);
  }
}

void HostedPlugins::release(model::DeviceId device) {
  retired_.clear();
  const auto found = hosted_.find(device);
  if (found == hosted_.end()) {
    return;
  }
  found->second.plugin->setOnInitialise([] {}, [] {});
  found->second.plugin->setOnDelayChanged([] {});
  found->second.editor.reset();
  unwatch(found->second);
  hosted_.erase(found);
}

const HostedPlugins::Hosted *HostedPlugins::find(model::DeviceId device) const {
  const auto found = hosted_.find(device);
  return found == hosted_.end() ? nullptr : &found->second;
}

std::optional<std::string> HostedPlugins::pullState(model::DeviceId device) {
  const auto found = hosted_.find(device);
  if (found == hosted_.end()) {
    return std::nullopt;
  }
  juce::AudioPluginInstance *instance = instanceOf(found->second);
  if (instance == nullptr) {
    return std::nullopt;
  }
  // Every report so far is answered by this pull.
  found->second.handedReports = 0;
  found->second.pulledReports = found->second.watch->reports.load();
  std::string state = stateOf(*instance);
  found->second.knownState = state;
  found->second.driven = !found->second.automated.empty();
  found->second.editorSeen = found->second.editor != nullptr;
  return state;
}

std::vector<model::DeviceId> HostedPlugins::movedByAutomation() const {
  std::vector<model::DeviceId> moved;
  for (const auto &[device, hosted] : hosted_) {
    const bool own = hosted.watch->reports.load() - hosted.handedReports >
                     hosted.pulledReports;
    // A plugin that never says anything may have been changed unnoticed.
    const bool silent = hosted.editorSeen && !hosted.watch->spoke.load();
    if (hosted.driven && !own && !silent) {
      moved.push_back(device);
    }
  }
  return moved;
}

std::vector<TouchedParameter> HostedPlugins::takeTouched() {
  std::vector<TouchedParameter> touched;
  for (auto &[device, hosted] : hosted_) {
    const juce::AudioPluginInstance *instance = instanceOf(hosted);
    if (instance == nullptr) {
      continue;
    }
    for (int index = 0; index < instance->getParameters().size(); ++index) {
      if (hosted.watch->parameters->at(static_cast<std::size_t>(index))
              .untold.exchange(false)) {
        touched.push_back({
            .device = device,
            .parameter = parameterId(*instance->getHostedParameter(index)),
        });
      }
    }
  }
  return touched;
}

std::vector<DeviceStateChange> HostedPlugins::changedStates() const {
  std::vector<DeviceStateChange> changed;
  for (const auto &[device, hosted] : hosted_) {
    // The plugin's own reports: all of them less those LINA's handing over
    // caused.
    const std::uint64_t own =
        hosted.watch->reports.load(std::memory_order_relaxed) -
        hosted.handedReports;
    if (own > hosted.pulledReports) {
      changed.push_back({.device = device, .reports = own});
    }
  }
  return changed;
}

void HostedPlugins::setStateLoader(StateLoader loader) {
  loader_ = std::move(loader);
  // State that could not be read is tried again with the new loader.
  for (auto &[device, hosted] : hosted_) {
    juce::AudioPluginInstance *instance =
        hosted.stateProblem ? instanceOf(hosted) : nullptr;
    if (instance != nullptr) {
      handOver(hosted, *instance);
    }
  }
}

std::vector<DeviceParameter>
HostedPlugins::parameters(model::DeviceId device) const {
  const Hosted *hosted = find(device);
  juce::AudioPluginInstance const *instance =
      hosted != nullptr ? hosted->plugin->getAudioPluginInstance() : nullptr;
  if (instance == nullptr) {
    return {};
  }
  std::vector<DeviceParameter> result;
  for (int index = 0; index < instance->getParameters().size(); ++index) {
    // Every parameter of a hosted plugin is one (JUCE asserts it).
    const auto &parameter = *instance->getHostedParameter(index);
    const float value = parameter.getValue();
    double rest = value;
    if (const auto automated = hosted->automated.find(parameterId(parameter));
        automated != hosted->automated.end()) {
      const auto stored = hosted->appliedParameters.find(automated->first);
      rest = stored != hosted->appliedParameters.end() ? stored->second
                                                       : automated->second;
    }
    result.push_back({
        .id = parameterId(parameter),
        .name = parameter.getName(textLength).toStdString(),
        .label = parameter.getLabel().toStdString(),
        .value = value,
        .restValue = rest,
        .defaultValue = parameter.getDefaultValue(),
        .text = parameter.getText(value, textLength).toStdString(),
        .steps = parameter.isDiscrete() ? parameter.getNumSteps() : 0,
        .automatable = parameter.isAutomatable(),
        .choices = hosted->choicesFor(parameterId(parameter)),
    });
  }
  return result;
}

std::optional<double>
HostedPlugins::parameterFromText(model::DeviceId device,
                                 const std::string &parameter,
                                 const std::string &text) const {
  const Hosted *hosted = find(device);
  juce::AudioPluginInstance const *instance =
      hosted != nullptr ? hosted->plugin->getAudioPluginInstance() : nullptr;
  const auto *found =
      instance != nullptr ? findParameter(*instance, parameter) : nullptr;
  if (found == nullptr) {
    return std::nullopt;
  }
  const juce::String typed = juce::String(text).trim();
  if (typed.isEmpty()) {
    return std::nullopt;
  }
  if (found->isDiscrete() && found->getNumSteps() <= mostNamedSteps) {
    return stepNamed(*found, hosted->choicesFor(parameter), typed);
  }
  return hosted->descriptor.format == "LV2" ? lv2Value(*found, typed)
                                            : readByPlugin(*found, typed);
}

std::optional<DeviceProblem>
HostedPlugins::problem(model::DeviceId device) const {
  const Hosted *hosted = find(device);
  if (hosted == nullptr) {
    return std::nullopt;
  }
  if (hosted->plugin->getAudioPluginInstance() == nullptr) {
    return DeviceProblem{
        .device = device,
        .kind = DeviceProblemKind::NotLoaded,
        .plugin = hosted->descriptor,
        .message = hosted->plugin->getLoadError().toStdString(),
    };
  }
  if (hosted->stateProblem) {
    return DeviceProblem{
        .device = device,
        .kind = DeviceProblemKind::StateNotRestored,
        .plugin = hosted->descriptor,
        .message = *hosted->stateProblem,
    };
  }
  return std::nullopt;
}

bool HostedPlugins::hasEditor(model::DeviceId device) const {
  const Hosted *hosted = find(device);
  juce::AudioPluginInstance const *instance =
      hosted != nullptr ? hosted->plugin->getAudioPluginInstance() : nullptr;
  return instance != nullptr && instance->hasEditor();
}

std::expected<void, std::string>
HostedPlugins::openEditor(model::DeviceId device, const std::string &title) {
  retired_.clear();
  const auto found = hosted_.find(device);
  juce::AudioPluginInstance *instance =
      found != hosted_.end() ? instanceOf(found->second) : nullptr;
  if (instance == nullptr) {
    return std::unexpected("the device's plugin is not running");
  }
  Hosted &hosted = found->second;
  if (hosted.editor != nullptr) {
    hosted.editor->retitle(title);
    hosted.editor->raise();
    return {};
  }
  if (!instance->hasEditor()) {
    return std::unexpected("the plugin has no editor of its own");
  }
  hosted.editor =
      editorHost_->open(*instance, title, [this, device] { closed(device); });
  if (hosted.editor == nullptr) {
    return std::unexpected("the plugin's editor could not be opened");
  }
  hosted.editorSeen = true;
  // Stays set when the editor goes: what it wrote last may arrive later.
  hosted.watch->bareEdits.store(hosted.descriptor.format == lv2Format);
  return {};
}

void HostedPlugins::closed(model::DeviceId device) {
  // Only a window the device holds can be closed by the user.
  retired_.push_back(std::move(hosted_.at(device).editor));
}

void HostedPlugins::closeEditor(model::DeviceId device) {
  retired_.clear();
  if (const auto found = hosted_.find(device); found != hosted_.end()) {
    found->second.editor.reset();
  }
}

void HostedPlugins::closeAllEditors() {
  retired_.clear();
  for (auto &[device, hosted] : hosted_) {
    hosted.editor.reset();
  }
}

bool HostedPlugins::isEditorOpen(model::DeviceId device) const {
  const Hosted *hosted = find(device);
  return hosted != nullptr && hosted->editor != nullptr;
}

} // namespace lina::engine::internal
