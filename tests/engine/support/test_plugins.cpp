// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/testing/test_plugins.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <memory>
#include <numbers>
#include <span>

namespace lina::engine::testing {

namespace {

namespace te = tracktion;

constexpr const char *delayFramesProperty = "delayFrames";
constexpr const char *gainProperty = "gain";
constexpr const char *reportedProperty = "reported";

/// The frame inside a block that a MIDI message belongs to. Its timestamp is
/// in seconds from the start of the block; the engine's own plugin hosting
/// rounds the same way.
int frameOf(const juce::MidiMessage &message, double sampleRate, int frameCount)
    [[clang::nonblocking]] {
  const auto frame =
      static_cast<int>(std::lround(message.getTimeStamp() * sampleRate));
  return std::clamp(frame, 0, frameCount - 1);
}

constexpr const char *delayParameter = "delay";
constexpr const char *gainParameter = "gain";
constexpr const char *reportedParameter = "reported";

class ToneBinding final : public internal::DeviceBinding {
public:
  [[nodiscard]] juce::ValueTree
  createState([[maybe_unused]] const model::Device &device) const override {
    return ToneInstrument::create();
  }
  void apply([[maybe_unused]] te::Plugin &plugin,
             [[maybe_unused]] const model::Device &device) const override {}
};

float gainOfValue(double value) {
  return static_cast<float>((4.0 * value) - 2.0);
}

class DelayGainBinding final : public internal::DeviceBinding {
public:
  [[nodiscard]] juce::ValueTree
  createState([[maybe_unused]] const model::Device &device) const override {
    return DelayGainEffect::create(0, 1.0F);
  }
  void apply(te::Plugin &plugin, const model::Device &device) const override {
    int delayFrames = 0;
    float gain = 1.0F;
    bool reported = false;
    for (const model::ParameterValue &parameter : device.parameters) {
      if (parameter.id == delayParameter) {
        delayFrames = static_cast<int>(
            std::lround(parameter.value * maxDeviceDelayFrames));
      } else if (parameter.id == gainParameter) {
        gain = gainOfValue(parameter.value);
      } else if (parameter.id == reportedParameter) {
        reported = parameter.value >= 0.5;
      }
    }
    plugin.state.setProperty(juce::Identifier(delayFramesProperty), delayFrames,
                             nullptr);
    plugin.state.setProperty(juce::Identifier(reportedProperty), reported,
                             nullptr);
    dynamic_cast<DelayGainEffect &>(plugin).setGain(gain);
  }
  void
  automate(te::Plugin &plugin, [[maybe_unused]] model::DeviceId device,
           const internal::DeviceAutomation &automation,
           [[maybe_unused]] const internal::LiveControl &live) const override {
    std::shared_ptr<const internal::AutomationCurve> curve;
    for (const auto &parameter : automation.parameters) {
      if (parameter.id == gainParameter) {
        std::vector<model::AutomationPoint> points = parameter.points;
        for (model::AutomationPoint &point : points) {
          point.value = gainOfValue(point.value);
        }
        curve = std::make_shared<const internal::AutomationCurve>(
            internal::AutomationCurve::fromPoints(points, automation.time,
                                                  false));
      }
    }
    dynamic_cast<DelayGainEffect &>(plugin).setGainCurve(std::move(curve));
  }
};

class MidiProbeBinding final : public internal::DeviceBinding {
public:
  [[nodiscard]] juce::ValueTree
  createState([[maybe_unused]] const model::Device &device) const override {
    return MidiProbe::create();
  }
  void apply([[maybe_unused]] te::Plugin &plugin,
             [[maybe_unused]] const model::Device &device) const override {}
};

model::Device testDevice(model::DeviceRole role, const char *identifier) {
  model::Device device;
  device.role = role;
  device.plugin = {
      .format = testPluginFormat,
      .identifier = identifier,
      .name = identifier,
      .vendor = "LINA tests",
      .version = "1",
  };
  return device;
}

} // namespace

model::Device toneDevice() {
  return testDevice(model::DeviceRole::Instrument, ToneInstrument::xmlTypeName);
}

model::Device delayGainDevice(int delayFrames, float gain) {
  model::Device device =
      testDevice(model::DeviceRole::AudioEffect, DelayGainEffect::xmlTypeName);
  device.parameters = {
      {
          .id = delayParameter,
          .value = static_cast<double>(delayFrames) / maxDeviceDelayFrames,
      },
      {.id = gainParameter, .value = (static_cast<double>(gain) + 2.0) / 4.0},
  };
  return device;
}

model::Device lateGainDevice(int delayFrames, float gain) {
  model::Device device = delayGainDevice(delayFrames, gain);
  device.parameters.push_back({.id = reportedParameter, .value = 1.0});
  return device;
}

model::Device latentDevice(int delayFrames) {
  return lateGainDevice(delayFrames, 1.0F);
}

model::Device midiProbeDevice() {
  return testDevice(model::DeviceRole::AudioEffect, MidiProbe::xmlTypeName);
}

void registerTestDeviceBindings(internal::DeviceRegistry &registry) {
  registry.add(testPluginFormat, ToneInstrument::xmlTypeName,
               std::make_unique<ToneBinding>());
  registry.add(testPluginFormat, DelayGainEffect::xmlTypeName,
               std::make_unique<DelayGainBinding>());
  registry.add(testPluginFormat, MidiProbe::xmlTypeName,
               std::make_unique<MidiProbeBinding>());
}

ToneInstrument::ToneInstrument(const te::PluginCreationInfo &info)
    : Plugin(info) {}

ToneInstrument::~ToneInstrument() { notifyListenersOfDeletion(); }

juce::ValueTree ToneInstrument::create() {
  return te::createValueTree(te::IDs::PLUGIN, te::IDs::type, xmlTypeName);
}

void ToneInstrument::initialise(const te::PluginInitialisationInfo &info) {
  sampleRate_ = info.sampleRate;
  silence();
}

void ToneInstrument::deinitialise() { silence(); }

void ToneInstrument::reset() { silence(); }

void ToneInstrument::silence() [[clang::nonblocking]] {
  for (auto &voice : voices_) {
    voice.active = false;
  }
}

void ToneInstrument::handle(const juce::MidiMessage &message)
    [[clang::nonblocking]] {
  if (message.isNoteOn()) {
    // With every voice busy the first one is replaced.
    Voice *target = &voices_.front();
    for (auto &voice : voices_) {
      if (!voice.active) {
        target = &voice;
        break;
      }
    }
    const int note = message.getNoteNumber();
    *target = {
        .active = true,
        .note = note,
        .level = static_cast<double>(message.getVelocity()) / 127.0,
        .frequency = 440.0 * std::pow(2.0, (note - 69) / 12.0),
        .age = 0,
    };
  } else if (message.isNoteOff()) {
    for (auto &voice : voices_) {
      if (voice.active && voice.note == message.getNoteNumber()) {
        voice.active = false;
      }
    }
  } else if (message.isAllNotesOff() || message.isAllSoundOff()) {
    silence();
  }
}

void ToneInstrument::render(const te::PluginRenderContext &context, int from,
                            int to) [[clang::nonblocking]] {
  auto &buffer = *context.destBuffer;
  for (int frame = from; frame < to; ++frame) {
    double sum = 0.0;
    for (auto &voice : voices_) {
      if (voice.active) {
        const double phase = 2.0 * std::numbers::pi * voice.frequency *
                             static_cast<double>(voice.age) / sampleRate_;
        sum += voice.level * std::cos(phase);
        ++voice.age;
      }
    }
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel) {
      buffer.setSample(channel, context.bufferStartSample + frame,
                       static_cast<float>(sum));
    }
  }
}

void ToneInstrument::applyToBuffer(const te::PluginRenderContext &context)
    [[clang::nonblocking]] {
  if (context.destBuffer == nullptr) {
    return;
  }
  const int frameCount = context.bufferNumSamples;
  int done = 0;
  if (context.bufferForMidiMessages != nullptr) {
    if (context.bufferForMidiMessages->isAllNotesOff) {
      silence();
    }
    for (const auto &message : *context.bufferForMidiMessages) {
      if (frameCount > 0) {
        const int frame = frameOf(message, sampleRate_, frameCount);
        render(context, done, std::max(done, frame));
        done = std::max(done, frame);
      }
      handle(message);
    }
  }
  render(context, done, frameCount);
}

DelayGainEffect::DelayGainEffect(const te::PluginCreationInfo &info)
    : Plugin(info) {}

DelayGainEffect::~DelayGainEffect() { notifyListenersOfDeletion(); }

juce::ValueTree DelayGainEffect::create(int delayFrames, float gain,
                                        bool reported) {
  return te::createValueTree(te::IDs::PLUGIN, te::IDs::type, xmlTypeName,
                             juce::Identifier(delayFramesProperty), delayFrames,
                             juce::Identifier(gainProperty), gain,
                             juce::Identifier(reportedProperty), reported);
}

double DelayGainEffect::getLatencySeconds() {
  return sampleRate_ > 0.0 ? static_cast<double>(reportedDelay_) / sampleRate_
                           : 0.0;
}

void DelayGainEffect::initialise(const te::PluginInitialisationInfo &info) {
  sampleRate_ = info.sampleRate;
  const int delayFrames =
      std::max(0, static_cast<int>(state.getProperty(
                      juce::Identifier(delayFramesProperty))));
  reportedDelay_ =
      static_cast<bool>(state.getProperty(juce::Identifier(reportedProperty)))
          ? delayFrames
          : 0;
  gain_ = static_cast<float>(state.getProperty(juce::Identifier(gainProperty)));
  for (auto &channel : history_) {
    channel.assign(static_cast<std::size_t>(delayFrames), 0.0F);
  }
  position_ = 0;
}

void DelayGainEffect::setGain(float gain) {
  state.setProperty(juce::Identifier(gainProperty), gain, nullptr);
  gain_.store(gain);
}

void DelayGainEffect::deinitialise() { reset(); }

void DelayGainEffect::reset() {
  for (auto &channel : history_) {
    std::ranges::fill(channel, 0.0F);
  }
  position_ = 0;
}

void DelayGainEffect::applyToBuffer(const te::PluginRenderContext &context)
    [[clang::nonblocking]] {
  if (context.destBuffer == nullptr) {
    return;
  }
  auto &buffer = *context.destBuffer;
  const auto channelCount =
      std::min(static_cast<std::size_t>(buffer.getNumChannels()), maxChannels);
  const auto frameCount = static_cast<std::size_t>(context.bufferNumSamples);
  std::size_t position = position_;
  const float steady = gain_.load();
  const internal::AutomationCurve *curve = curve_.take();
  // The engine's edit time for a plugin allows for the plugin's own delay as
  // well; the gain is put on what comes in.
  const std::int64_t start =
      te::toSamples(context.editTime.getStart(), sampleRate_) + reportedDelay_;
  for (std::size_t channel = 0; channel < channelCount; ++channel) {
    // at() checks the index and never fails here: `channel` is below
    // maxChannels and `position` below the length of the history.
    auto &history = history_.at(channel);
    const std::span samples(buffer.getWritePointer(static_cast<int>(channel),
                                                   context.bufferStartSample),
                            frameCount);
    position = position_;
    std::int64_t frame = start;
    for (float &sample : samples) {
      const float gain = curve == nullptr
                             ? steady
                             : static_cast<float>(curve->at(
                                   context.isPlaying ? frame++ : start));
      sample *= gain;
      float delayed = sample;
      if (!history.empty()) {
        delayed = history.at(position);
        history.at(position) = sample;
        position = (position + 1) % history.size();
      }
      sample = delayed;
    }
  }
  curve_.release();
  position_ = position;
}

MidiProbe::MidiProbe(const te::PluginCreationInfo &info)
    : Plugin(info), notes_(capacity) {}

MidiProbe::~MidiProbe() { notifyListenersOfDeletion(); }

juce::ValueTree MidiProbe::create() {
  return te::createValueTree(te::IDs::PLUGIN, te::IDs::type, xmlTypeName);
}

std::vector<MidiProbe::Note> MidiProbe::take() {
  const std::size_t count = count_.exchange(0);
  return {notes_.begin(),
          std::next(notes_.begin(), static_cast<std::ptrdiff_t>(count))};
}

void MidiProbe::initialise(const te::PluginInitialisationInfo &info) {
  sampleRate_ = info.sampleRate;
}

void MidiProbe::deinitialise() {}

void MidiProbe::record(const Note &note) [[clang::nonblocking]] {
  const std::size_t index = count_.load();
  if (index >= notes_.size()) {
    overflowed_ = true;
    return;
  }
  notes_.at(index) = note;
  count_.store(index + 1);
}

void MidiProbe::applyToBuffer(const te::PluginRenderContext &context)
    [[clang::nonblocking]] {
  const auto *messages = context.bufferForMidiMessages;
  if (messages == nullptr) {
    return;
  }
  const double sampleRate = sampleRate_.load();
  const std::int64_t start =
      te::toSamples(context.editTime.getStart(), sampleRate);
  lastBlockStart_.store(start);
  if (messages->isAllNotesOff) {
    record({.frame = start, .allNotesOff = true, .playing = context.isPlaying});
  }
  for (const auto &message : *messages) {
    if (message.isNoteOnOrOff()) {
      record({
          .frame = start + std::llround(message.getTimeStamp() * sampleRate),
          .pitch = message.getNoteNumber(),
          .velocity = message.isNoteOn() ? message.getVelocity() : 0,
          .playing = context.isPlaying,
      });
    } else if (message.isController() || message.isPitchWheel()) {
      record({
          .frame = start + std::llround(message.getTimeStamp() * sampleRate),
          .playing = context.isPlaying,
          .controller = message.isPitchWheel() ? MidiProbe::pitchWheel
                                               : message.getControllerNumber(),
          .value = message.isPitchWheel() ? message.getPitchWheelValue()
                                          : message.getControllerValue(),
      });
    }
  }
}

} // namespace lina::engine::testing
