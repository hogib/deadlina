// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/built_in_devices.hpp"

#include "lina/dsp/devices.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <span>
#include <tuple>
#include <utility>

namespace lina::engine {

std::vector<BuiltInDevice> builtInDevices() {
  std::vector<BuiltInDevice> devices;
  for (const dsp::DeviceType *type : dsp::builtInDevices()) {
    devices.push_back(internal::offered(*type));
  }
  return devices;
}

namespace internal {

namespace te = tracktion;

namespace {

constexpr int highestController = 127;

/// The normalised values of a list of choices; none for another parameter.
std::vector<double> choicesOf(const dsp::ParameterInfo &parameter) {
  std::vector<double> values;
  const auto count = static_cast<int>(parameter.choices.size());
  for (int choice = 0; choice < count; ++choice) {
    const double share = static_cast<double>(choice) / (count - 1);
    values.push_back(parameter.toNormalised(
        parameter.minimum + (share * (parameter.maximum - parameter.minimum))));
  }
  return values;
}

} // namespace

BuiltInDevice offered(const dsp::DeviceType &type) {
  const dsp::DeviceDescription &description = type.description();
  return {
      .descriptor =
          {
              .format = std::string(model::builtInFormat),
              .identifier = std::string(description.id),
              .name = std::string(description.name),
              .vendor = "LINA",
              .version = std::to_string(description.version),
          },
      .role = description.kind == dsp::DeviceKind::Instrument
                  ? model::DeviceRole::Instrument
                  : model::DeviceRole::AudioEffect,
  };
}

std::optional<dsp::EventBody> deviceEvent(const juce::MidiMessage &message)
    [[clang::nonblocking]] {
  const auto pitch = static_cast<std::uint8_t>(message.getNoteNumber());
  // From 1 on; 0 for a message without a channel.
  const auto channel =
      static_cast<std::uint8_t>(std::max(message.getChannel(), 1) - 1);
  const auto unit = [](int value) {
    return static_cast<float>(value) / static_cast<float>(highestController);
  };
  if (message.isNoteOn()) {
    return dsp::NoteOn{
        .pitch = pitch,
        .velocity = message.getFloatVelocity(),
        .channel = channel,
    };
  }
  if (message.isNoteOff()) {
    return dsp::NoteOff{
        .pitch = pitch,
        .velocity = message.getFloatVelocity(),
        .channel = channel,
    };
  }
  if (message.isAftertouch()) {
    return dsp::KeyPressure{
        .pitch = pitch,
        .value = unit(message.getAfterTouchValue()),
        .channel = channel,
    };
  }
  if (message.isChannelPressure()) {
    return dsp::ChannelPressure{
        .value = unit(message.getChannelPressureValue()),
        .channel = channel,
    };
  }
  if (message.isPitchWheel()) {
    // 0 to 16383 around 8192: both ends are exactly -1 and 1.
    constexpr int centre = 8'192;
    const int value = message.getPitchWheelValue() - centre;
    return dsp::PitchBend{
        .value = static_cast<float>(value) /
                 static_cast<float>(value < 0 ? centre : centre - 1),
        .channel = channel,
    };
  }
  if (message.isAllNotesOff()) {
    return dsp::AllNotesOff{};
  }
  if (message.isAllSoundOff()) {
    return dsp::AllSoundOff{};
  }
  if (message.isController()) {
    return dsp::ControllerChange{
        .controller = static_cast<std::uint8_t>(message.getControllerNumber()),
        .value = unit(message.getControllerValue()),
        .channel = channel,
    };
  }
  return std::nullopt;
}

BuiltInPlugin::Running::Running(const dsp::DeviceType &type,
                                const dsp::DeviceRunner::Setup &setup)
    : runner(type, setup), sampleRate(setup.sampleRate),
      given(setup.values.begin(), setup.values.end()),
      wanted(setup.values.size()) {}

BuiltInPlugin::BuiltInPlugin(const te::PluginCreationInfo &info)
    : Plugin(info) {}

BuiltInPlugin::~BuiltInPlugin() { notifyListenersOfDeletion(); }

juce::ValueTree BuiltInPlugin::create() {
  return te::createValueTree(te::IDs::PLUGIN, te::IDs::type, xmlTypeName);
}

void BuiltInPlugin::attach(const dsp::DeviceType &type,
                           const Surroundings &surroundings) {
  type_ = &type;
  surroundings_ = surroundings;
  played_ =
      std::vector<std::atomic<double>>(type.description().parameters.size());
}

void BuiltInPlugin::store(Stored stored) {
  stored_ = std::move(stored);
  faultsBefore_ = faults_.load(std::memory_order_relaxed);
  makeContent(contentRate_);
  publish();
}

void BuiltInPlugin::makeContent(double sampleRate) {
  const dsp::DeviceDescription &description = type_->description();
  contentRate_ = sampleRate;
  Source source{
      .state = stored_.state,
      .values = {},
      .sampleRate = description.contentFollowsSampleRate ? sampleRate : 0.0,
  };
  for (const auto &[parameter, value] :
       std::views::zip(description.parameters, stored_.values)) {
    if (parameter.shapesContent) {
      source.values.push_back(value);
    }
  }
  if (madeFrom_ == source) {
    return;
  }
  auto made = type_->makeContent({
      .state = stored_.state,
      .values = stored_.values,
      .sampleRate = sampleRate,
      .previous = content_,
  });
  madeFrom_ = std::move(source);
  if (made) {
    content_ = std::move(*made);
    refusal_.reset();
  } else {
    refusal_.emplace(std::move(made.error()));
  }
}

void BuiltInPlugin::publish() {
  snapshots_.publish(
      std::make_shared<Snapshot>(stored_.values, content_, playable()));
}

bool BuiltInPlugin::follows(const BuiltInAutomation *automation,
                            std::size_t parameter) {
  return automation != nullptr &&
         std::ranges::contains(automation->parameters, parameter);
}

void BuiltInPlugin::setAutomation(
    std::shared_ptr<const BuiltInAutomation> automation) {
  const auto before = automation_.latest();
  for (std::size_t index = 0; index < played_.size(); ++index) {
    if (!follows(before.get(), index)) {
      played_.at(index).store(stored_.values.at(index),
                              std::memory_order_relaxed);
    }
  }
  automation_.publish(std::move(automation));
}

double BuiltInPlugin::value(std::size_t parameter) const {
  return follows(automation_.latest().get(), parameter)
             ? played_.at(parameter).load(std::memory_order_relaxed)
             : stored_.values.at(parameter);
}

void BuiltInPlugin::automate(Running &running, std::size_t parameter,
                             std::size_t frame, double value)
    [[clang::nonblocking]] {
  double &given = running.given.at(parameter);
  if (value != given &&
      running.runner.add({
          .frame = frame,
          .body = dsp::ParameterChange{.parameter = parameter, .value = value},
      })) {
    given = value;
  }
  // Also where the device has the value already: the main thread may have put
  // another one there, and a new Running starts from the stored values.
  played_.at(parameter).store(given, std::memory_order_relaxed);
}

void BuiltInPlugin::moveParameters(Running &running,
                                   const BuiltInAutomation *automation,
                                   const te::PluginRenderContext &context)
    [[clang::nonblocking]] {
  std::ranges::copy(running.current->values, running.wanted.begin());
  const bool held = surroundings_.live->held();
  std::int64_t start = 0;
  if (automation != nullptr) {
    // The frame of the audio the device takes in: the engine has taken the
    // device's own delay off.
    start =
        held ? automation->time.frame(surroundings_.live->runStartTick())
             : te::toSamples(context.editTime.getStart(), running.sampleRate) +
                   static_cast<std::int64_t>(running.runner.latencyFrames());
    for (const auto &[parameter, curve] :
         std::views::zip(automation->parameters, automation->curves)) {
      running.wanted.at(parameter) = heldValue(curve, start);
    }
  }
  // Always finds room: it is the first to ask, and there is a place for
  // every parameter.
  for (std::size_t index = 0; index < running.wanted.size(); ++index) {
    automate(running, index, 0, running.wanted.at(index));
  }
  if (automation == nullptr || held || !context.isPlaying) {
    return;
  }
  // Notes go before automation where there is not room for both.
  const std::size_t notes =
      context.bufferForMidiMessages == nullptr
          ? 0
          : static_cast<std::size_t>(context.bufferForMidiMessages->size()) + 1;
  const std::int64_t end = start + context.bufferNumSamples;
  for (std::int64_t from = partEnd(automation->curves, start, end); from < end;
       from = partEnd(automation->curves, from, end)) {
    for (const auto &[parameter, curve] :
         std::views::zip(automation->parameters, automation->curves)) {
      if (running.runner.room() <= notes) {
        return;
      }
      automate(running, parameter, static_cast<std::size_t>(from - start),
               heldValue(curve, from));
    }
  }
}

juce::String BuiltInPlugin::getName() const { return getPluginName(); }

bool BuiltInPlugin::isSynth() {
  return type_ != nullptr &&
         type_->description().kind == dsp::DeviceKind::Instrument;
}

double BuiltInPlugin::getLatencySeconds() {
  return type_ == nullptr
             ? 0.0
             : static_cast<double>(type_->latencyFrames(sampleRate)) /
                   sampleRate;
}

double BuiltInPlugin::getTailLength() const {
  return type_ == nullptr ? 0.0 : type_->tailSeconds();
}

void BuiltInPlugin::initialise(const te::PluginInitialisationInfo &info) {
  if (type_ == nullptr) {
    return;
  }
  if (type_->description().contentFollowsSampleRate) {
    makeContent(info.sampleRate);
    publish();
  }
  // An older graph may still run the plugin when the device changed: the
  // audio thread goes over to the new one at its next block.
  running_.publish(std::make_shared<Running>(
      *type_, dsp::DeviceRunner::Setup{
                  .sampleRate = info.sampleRate,
                  .maxFrames = static_cast<std::size_t>(
                      std::max(info.blockSizeSamples, 1)),
                  .maxEvents = stored_.values.size() + eventRoom,
                  .values = stored_.values,
              }));
}

void BuiltInPlugin::deinitialise() {
  running_.publish(nullptr);
  snapshots_.retire();
  automation_.retire();
}

void BuiltInPlugin::adopt(Running &running, Snapshot &newest)
    [[clang::nonblocking]] {
  const bool first = running.current == nullptr;
  const bool changes = !first && running.current->content != newest.content;
  if (&newest == running.current ||
      (changes && running.runner.changingContent())) {
    return;
  }
  if (changes) {
    running.before = running.current;
  }
  running.current = &newest;
}

void BuiltInPlugin::handNotes(Running &running,
                              const te::PluginRenderContext &context)
    [[clang::nonblocking]] {
  if (context.bufferForMidiMessages == nullptr) {
    return;
  }
  const te::MidiMessageArray &messages = *context.bufferForMidiMessages;
  if (messages.isAllNotesOff || running.lostNotes) {
    running.lostNotes = !running.runner.add({
        .frame = 0,
        .body = dsp::AllNotesOff{},
    });
  }
  for (const juce::MidiMessage &message : messages) {
    if (const auto body = deviceEvent(message)) {
      const auto frame =
          std::llround((message.getTimeStamp() + context.midiBufferOffset) *
                       running.sampleRate);
      const bool taken = running.runner.add({
          .frame = static_cast<std::size_t>(std::max(frame, 0LL)),
          .body = *body,
      });
      running.lostNotes = running.lostNotes || !taken;
    }
  }
}

void BuiltInPlugin::applyToBuffer(const te::PluginRenderContext &context)
    [[clang::nonblocking]] {
  // The engine's chains are stereo throughout (docs/design/09, "Signal flow
  // of a track", 2).
  // An empty block takes no snapshot: the runner would still play from the
  // content of the one before.
  if (context.destBuffer == nullptr || context.bufferNumSamples <= 0 ||
      context.destBuffer->getNumChannels() < 2) {
    return;
  }
  Running *running = running_.take();
  // Before the stored values: the main thread hands those over first, so a
  // parameter that has just lost its envelope is never at an older one.
  const BuiltInAutomation *automation = automation_.take();
  Snapshot *newest = snapshots_.take();
  if (running != nullptr && newest != nullptr) {
    adopt(*running, *newest);
    // Before the notes: one on the frame of a move is played with it.
    moveParameters(*running, automation, context);
    if (isSynth()) {
      handNotes(*running, context);
    }
    const auto side = [&context](int channel) {
      return std::span(context.destBuffer->getWritePointer(
                           channel, context.bufferStartSample),
                       static_cast<std::size_t>(context.bufferNumSamples));
    };
    constexpr double secondsPerMinute = 60.0;
    const double tempo = surroundings_.tempo->load(std::memory_order_relaxed);
    const std::uint64_t faults = running->runner.faults();
    running->runner.process({
        .left = side(0),
        .right = side(1),
        .transport =
            {
                // During a count-in the playhead moves and the music does not.
                .playing = context.isPlaying && !surroundings_.live->held(),
                .beatsPerMinute = tempo,
                // The engine has taken the delay up to and with the device
                // off: where the output is heard.
                .position = context.editTime.getStart().inSeconds() * tempo /
                            secondsPerMinute,
            },
        .content = running->current->content.get(),
        .bypassed = bypassed_.load(std::memory_order_relaxed) ||
                    !running->current->playable,
    });
    faults_.fetch_add(running->runner.faults() - faults,
                      std::memory_order_relaxed);
    if (!running->runner.changingContent()) {
      running->before = nullptr;
    }
    snapshots_.hold(running->current, running->before);
  }
  snapshots_.release();
  automation_.release();
  running_.release();
}

BuiltInDevices::BuiltInDevices(DeviceRegistry &registry,
                               const LiveControl &live)
    : registry_(&registry), live_(&live) {
  for (const dsp::DeviceType *type : dsp::builtInDevices()) {
    add(*type);
  }
}

void BuiltInDevices::add(const dsp::DeviceType &type) {
  registry_->add(std::string(model::builtInFormat),
                 std::string(type.description().id),
                 std::make_unique<Binding>(*this, type));
}

juce::ValueTree BuiltInDevices::Binding::createState(
    [[maybe_unused]] const model::Device &device) const {
  return BuiltInPlugin::create();
}

void BuiltInDevices::Binding::apply(te::Plugin &plugin,
                                    const model::Device &device) const {
  // The binding makes only plugins of this kind (createState()).
  auto &builtIn = dynamic_cast<BuiltInPlugin &>(plugin);
  if (builtIn.type() == nullptr) {
    builtIn.attach(*type_, {
                               .tempo = &owner_->tempo_,
                               .live = owner_->live_,
                           });
  }
  owner_->apply(builtIn, device);
}

void BuiltInDevices::Binding::automate(
    te::Plugin &plugin, [[maybe_unused]] model::DeviceId device,
    const DeviceAutomation &automation,
    [[maybe_unused]] const LiveControl &live) const {
  std::vector<std::size_t> parameters;
  std::vector<AutomationCurve> curves;
  const dsp::DeviceDescription &description = type_->description();
  for (const DeviceAutomation::Parameter &each : automation.parameters) {
    // An envelope of a parameter that this version does not know, or does
    // not let automation move, plays nothing.
    const auto index = description.indexOf(each.id);
    if (!index) {
      continue;
    }
    const dsp::ParameterInfo &info =
        description.parameters.subspan(*index).front();
    if (info.automatable) {
      parameters.push_back(*index);
      curves.push_back(AutomationCurve::fromPoints(each.points, automation.time,
                                                   info.steps > 0));
    }
  }
  dynamic_cast<BuiltInPlugin &>(plugin).setAutomation(
      parameters.empty()
          ? nullptr
          : std::make_shared<const BuiltInAutomation>(
                automation.time, std::move(parameters), std::move(curves)));
}

void BuiltInDevices::Binding::release([[maybe_unused]] te::Plugin &plugin,
                                      model::DeviceId device) const {
  owner_->entries_.erase(device);
}

void BuiltInDevices::apply(BuiltInPlugin &plugin, const model::Device &device) {
  const auto [found, isNew] = entries_.try_emplace(device.id);
  Entry &entry = found->second;
  const bool stateChanged = isNew || device.stateRef != entry.stored.stateRef;
  entry.plugin = &plugin;
  entry.stored = device;
  if (stateChanged) {
    readState(entry);
  }
  store(entry);
}

void BuiltInDevices::readState(Entry &entry) const {
  if (entry.stored.stateRef.empty()) {
    entry.state = std::string();
  } else if (loader_) {
    entry.state = loader_(entry.stored.stateRef);
  } else {
    entry.state = std::unexpected(std::string("no state can be read"));
  }
}

void BuiltInDevices::store(Entry &entry) {
  const dsp::DeviceDescription &description =
      entry.plugin->type()->description();
  std::vector<double> values;
  values.reserve(description.parameters.size());
  for (const dsp::ParameterInfo &parameter : description.parameters) {
    values.push_back(parameter.toNormalised(parameter.defaultValue));
  }
  entry.unknown.clear();
  for (const model::ParameterValue &stored : entry.stored.parameters) {
    const auto index = description.indexOf(stored.id);
    if (index &&
        description.parameters.subspan(*index).front().knows(stored.value)) {
      values.at(*index) = stored.value;
    } else {
      entry.unknown += (entry.unknown.empty() ? "" : ", ") + stored.id;
    }
  }
  entry.plugin->store({
      .values = std::move(values),
      // One whose state cannot be read plays as if it had none.
      .state = entry.state.value_or(""),
      .understood = entry.unknown.empty(),
  });
}

void BuiltInDevices::setStateLoader(StateLoader loader) {
  loader_ = std::move(loader);
  for (auto &[device, entry] : entries_) {
    if (!entry.state) {
      readState(entry);
      store(entry);
    }
  }
}

std::vector<DeviceParameter>
BuiltInDevices::parameters(model::DeviceId device) const {
  const auto found = entries_.find(device);
  if (found == entries_.end() || !found->second.plugin->playable()) {
    return {};
  }
  const BuiltInPlugin &plugin = *found->second.plugin;
  std::vector<DeviceParameter> result;
  for (const dsp::ParameterInfo &parameter :
       plugin.type()->description().parameters) {
    const double value = plugin.value(result.size());
    result.push_back({
        .id = std::string(parameter.id),
        .name = std::string(parameter.name),
        .label = std::string(dsp::unitText(parameter.unit)),
        .value = value,
        .restValue = plugin.stored().values.at(result.size()),
        .defaultValue = parameter.toNormalised(parameter.defaultValue),
        .text = dsp::valueText(parameter, parameter.toReal(value)),
        .steps = parameter.steps,
        .automatable = parameter.automatable,
        .choices = choicesOf(parameter),
    });
  }
  return result;
}

std::optional<double>
BuiltInDevices::parameterFromText(model::DeviceId device,
                                  const std::string &parameter,
                                  const std::string &text) const {
  const auto found = entries_.find(device);
  if (found == entries_.end() || !found->second.plugin->playable()) {
    return std::nullopt;
  }
  const dsp::DeviceDescription &description =
      found->second.plugin->type()->description();
  const auto index = description.indexOf(parameter);
  if (!index) {
    return std::nullopt;
  }
  const dsp::ParameterInfo &info =
      description.parameters.subspan(*index).front();
  const auto real = dsp::valueFromText(info, text);
  return real ? std::optional(info.toNormalised(*real)) : std::nullopt;
}

std::optional<DeviceProblem>
BuiltInDevices::problem(model::DeviceId device) const {
  const auto found = entries_.find(device);
  if (found == entries_.end()) {
    return std::nullopt;
  }
  const Entry &entry = found->second;
  const auto because = [&](DeviceProblemKind kind, std::string message) {
    return DeviceProblem{
        .device = device,
        .kind = kind,
        .plugin = entry.stored.plugin,
        .message = std::move(message),
    };
  };
  if (!entry.unknown.empty()) {
    return because(DeviceProblemKind::Missing,
                   "it was saved by a later version of LINA, with settings "
                   "this one does not know: " +
                       entry.unknown);
  }
  if (const auto &refusal = entry.plugin->refusal()) {
    return because(DeviceProblemKind::Missing, *refusal);
  }
  if (!entry.state) {
    return because(DeviceProblemKind::StateNotRestored, entry.state.error());
  }
  if (entry.plugin->faulted()) {
    return because(DeviceProblemKind::Faulted,
                   "it gave sound that cannot be played, which was silenced");
  }
  return std::nullopt;
}

BuiltInPlugin *BuiltInDevices::plugin(model::DeviceId device) const {
  const auto found = entries_.find(device);
  return found == entries_.end() ? nullptr : found->second.plugin.get();
}

} // namespace internal

} // namespace lina::engine
