// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/hosted_plugins.hpp"

#include "lina/engine/internal/plugin_scan.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace lina::engine::internal {

namespace {

namespace te = tracktion;

/// The longest text a parameter is asked for.
constexpr int textLength = 128;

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

juce::HostedAudioProcessorParameter *
findParameter(juce::AudioPluginInstance const &instance,
              const std::string &id) {
  for (int index = 0; index < instance.getParameters().size(); ++index) {
    auto *parameter = instance.getHostedParameter(index);
    if (parameterId(*parameter) == id) {
      return parameter;
    }
  }
  return nullptr;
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
  ExternalPlugin::initialise(info);
  onInitialised_();
}

std::unique_ptr<EditorHost> makeDesktopEditorHost(bool onDesktop) {
  return std::make_unique<DesktopEditorHost>(onDesktop);
}

void HostedPlugins::ChangeWatch::audioProcessorParameterChanged(
    [[maybe_unused]] juce::AudioProcessor *processor,
    [[maybe_unused]] int index, [[maybe_unused]] float value)
    [[clang::nonblocking]] {
  reports.fetch_add(1, std::memory_order_relaxed);
}

void HostedPlugins::ChangeWatch::audioProcessorChanged(
    [[maybe_unused]] juce::AudioProcessor *processor,
    const ChangeDetails &details) [[clang::nonblocking]] {
  if (details.nonParameterStateChanged || details.programChanged) {
    reports.fetch_add(1, std::memory_order_relaxed);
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
    instance->addListener(hosted.watch.get());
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
    external.setOnInitialised([this, id = device.id] { reapply(id); });
  }
  hosted.descriptor = device.plugin;
  hosted.wantedState = device.stateRef;
  juce::AudioPluginInstance *instance = instanceOf(hosted);
  if (instance == nullptr) {
    return;
  }
  // What the plugin reports while LINA hands it values is no change of its
  // own; a change it reported before stays pending.
  const std::uint64_t before = hosted.watch->reports.load();
  if (device.stateRef != hosted.appliedState) {
    restoreState(hosted, *instance, device.stateRef);
  }
  std::map<std::string, double> applied;
  for (const model::ParameterValue &value : device.parameters) {
    const auto before = hosted.appliedParameters.find(value.id);
    if (before == hosted.appliedParameters.end() ||
        before->second != value.value) {
      if (auto *parameter = findParameter(*instance, value.id)) {
        parameter->setValue(static_cast<float>(value.value));
      }
    }
    applied.emplace(value.id, value.value);
  }
  hosted.appliedParameters = std::move(applied);
  hosted.handedReports += hosted.watch->reports.load() - before;
}

void HostedPlugins::restoreState(Hosted &hosted,
                                 juce::AudioPluginInstance &instance,
                                 const std::string &reference) {
  // A reference whose state cannot be read is not taken as handed over: it
  // is tried again with the next change of the device or of the loader.
  hosted.stateProblem.reset();
  if (reference.empty()) {
    hosted.appliedState = reference;
    return;
  }
  if (!loader_) {
    hosted.stateProblem = "no state can be read";
    return;
  }
  auto bytes = loader_(reference);
  if (!bytes) {
    hosted.stateProblem = bytes.error();
    return;
  }
  hosted.appliedState = reference;
  if (hosted.knownState != *bytes) {
    instance.setStateInformation(bytes->data(),
                                 static_cast<int>(bytes->size()));
    // The values LINA set apply over the state: all of them again.
    hosted.appliedParameters.clear();
  }
  hosted.knownState = std::move(*bytes);
}

void HostedPlugins::reapply(model::DeviceId device) {
  // Called only while the device is held: release() takes the call away.
  Hosted &hosted = hosted_.at(device);
  const juce::AudioPluginInstance *instance = instanceOf(hosted);
  if (instance == nullptr) {
    return;
  }
  for (const auto &[id, value] : hosted.appliedParameters) {
    if (auto *parameter = findParameter(*instance, id)) {
      parameter->setValue(static_cast<float>(value));
    }
  }
}

void HostedPlugins::release(model::DeviceId device) {
  retired_.clear();
  const auto found = hosted_.find(device);
  if (found == hosted_.end()) {
    return;
  }
  found->second.plugin->setOnInitialised([] {});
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
  return state;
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
      const std::uint64_t before = hosted.watch->reports.load();
      restoreState(hosted, *instance, hosted.wantedState);
      hosted.handedReports += hosted.watch->reports.load() - before;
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
    result.push_back({
        .id = parameterId(parameter),
        .name = parameter.getName(textLength).toStdString(),
        .label = parameter.getLabel().toStdString(),
        .value = value,
        .defaultValue = parameter.getDefaultValue(),
        .text = parameter.getText(value, textLength).toStdString(),
        .steps = parameter.isDiscrete() ? parameter.getNumSteps() : 0,
        .automatable = parameter.isAutomatable(),
    });
  }
  return result;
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
