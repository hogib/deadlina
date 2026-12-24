// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/testing/fake_sound_system.hpp"

#include "lina/engine/internal/tracktion_access.hpp"

#include <juce_audio_devices/juce_audio_devices.h>

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <mutex>
#include <span>
#include <stdexcept>
#include <utility>

namespace lina::engine::testing {

class FakeDevice;

struct FakeSoundSystem::State {
  std::vector<FakeDeviceSpec> specs;

  /// Guards everything below. Held while a callback runs.
  mutable std::mutex mutex;
  int made = 0;
  /// The device that is open, if any; it says so itself.
  FakeDevice *open = nullptr;
  /// What the last block run by a stop played.
  AudioBuffer lastBlockBeforeStop;
};

/// An output device of the fake. Holds the shared state so that it may
/// outlive the FakeSoundSystem.
class FakeDevice final : public juce::AudioIODevice {
public:
  FakeDevice(std::shared_ptr<FakeSoundSystem::State> state, FakeDeviceSpec spec,
             bool withInputs)
      : AudioIODevice(spec.name, "Fake"), state_(std::move(state)),
        spec_(std::move(spec)), withInputs_(withInputs) {}

  ~FakeDevice() override { close(); }

  FakeDevice(const FakeDevice &) = delete;
  FakeDevice &operator=(const FakeDevice &) = delete;
  FakeDevice(FakeDevice &&) = delete;
  FakeDevice &operator=(FakeDevice &&) = delete;

  juce::StringArray getOutputChannelNames() override {
    juce::StringArray names;
    for (int channel = 0; channel < spec_.outputChannels; ++channel) {
      names.add("out " + juce::String(channel + 1));
    }
    return names;
  }
  juce::StringArray getInputChannelNames() override {
    juce::StringArray names;
    for (int channel = 0; withInputs_ && channel < spec_.inputChannels;
         ++channel) {
      names.add("in " + juce::String(channel + 1));
    }
    return names;
  }

  juce::Array<double> getAvailableSampleRates() override {
    juce::Array<double> rates;
    for (const double rate : spec_.sampleRates) {
      rates.add(rate);
    }
    return rates;
  }
  juce::Array<int> getAvailableBufferSizes() override {
    juce::Array<int> sizes;
    for (const int size : spec_.blockSizes) {
      sizes.add(size);
    }
    return sizes;
  }
  int getDefaultBufferSize() override { return 512; }

  juce::String open(const juce::BigInteger &inputChannels,
                    const juce::BigInteger & /*outputChannels*/,
                    double sampleRate, int bufferSizeSamples) override {
    close();
    inputs_ = withInputs_ ? std::min(inputChannels.countNumberOfSetBits(),
                                     spec_.inputChannels)
                          : 0;
    if (spec_.openError) {
      return *spec_.openError;
    }
    const std::scoped_lock lock(state_->mutex);
    if (state_->open != nullptr) {
      return "the fake has a device open already";
    }
    sampleRate_ = sampleRate;
    blockSize_ = bufferSizeSamples;
    state_->open = this;
    return {};
  }

  void close() override {
    stop();
    const std::scoped_lock lock(state_->mutex);
    if (state_->open == this) {
      state_->open = nullptr;
    }
  }

  bool isOpen() override {
    const std::scoped_lock lock(state_->mutex);
    return state_->open == this;
  }

  void start(juce::AudioIODeviceCallback *callback) override {
    if (!isOpen() || callback == nullptr) {
      return;
    }
    if (starts_++ >= spec_.startsAllowed) {
      throw std::runtime_error("the fake device would not start");
    }
    callback->audioDeviceAboutToStart(this);
    const std::scoped_lock lock(state_->mutex);
    callback_ = callback;
  }

  void stop() override {
    juce::AudioIODeviceCallback *previous = nullptr;
    {
      const std::scoped_lock lock(state_->mutex);
      if (spec_.blockOnStop > 0 && callback_ != nullptr) {
        runLastBlock();
      }
      previous = std::exchange(callback_, nullptr);
    }
    if (previous != nullptr) {
      previous->audioDeviceStopped();
    }
  }

  bool isPlaying() override {
    const std::scoped_lock lock(state_->mutex);
    return callback_ != nullptr;
  }
  juce::String getLastError() override { return {}; }

  int getCurrentBufferSizeSamples() override {
    return spec_.reportedBlockSize.value_or(blockSize_);
  }
  double getCurrentSampleRate() override {
    return spec_.reportedSampleRate.value_or(sampleRate_);
  }
  int getCurrentBitDepth() override { return 32; }

  [[nodiscard]] juce::BigInteger getActiveOutputChannels() const override {
    juce::BigInteger channels;
    channels.setRange(0, spec_.outputChannels, true);
    return channels;
  }
  [[nodiscard]] juce::BigInteger getActiveInputChannels() const override {
    juce::BigInteger channels;
    channels.setRange(0, inputs_, true);
    return channels;
  }
  int getOutputLatencyInSamples() override { return spec_.outputLatency; }
  int getInputLatencyInSamples() override {
    return withInputs_ ? spec_.inputLatency : 0;
  }
  [[nodiscard]] int openInputs() const { return inputs_; }

  // Called with the state's mutex held.
  [[nodiscard]] const FakeDeviceSpec &spec() const { return spec_; }
  [[nodiscard]] double openSampleRate() const { return sampleRate_; }
  [[nodiscard]] int openBlockSize() const { return blockSize_; }
  [[nodiscard]] juce::AudioIODeviceCallback *callback() const {
    return callback_;
  }
  juce::AudioIODeviceCallback *takeCallback() {
    return std::exchange(callback_, nullptr);
  }

private:
  /// One callback of FakeDeviceSpec::blockOnStop frames, kept in the state.
  /// Called with the state's mutex held.
  void runLastBlock();

  std::shared_ptr<FakeSoundSystem::State> state_;
  FakeDeviceSpec spec_;
  double sampleRate_ = 0.0;
  int blockSize_ = 0;
  juce::AudioIODeviceCallback *callback_ = nullptr;
  int starts_ = 0;
  bool withInputs_ = false;
  int inputs_ = 0;
};

namespace {

class FakeType final : public juce::AudioIODeviceType {
public:
  explicit FakeType(std::shared_ptr<FakeSoundSystem::State> state)
      : AudioIODeviceType("Fake"), state_(std::move(state)) {}

  void scanForDevices() override {}

  [[nodiscard]] juce::StringArray
  getDeviceNames(bool wantInputNames) const override {
    juce::StringArray names;
    for (const auto &spec : state_->specs) {
      if (!spec.unlisted && (!wantInputNames || spec.inputChannels > 0)) {
        names.add(spec.name);
      }
    }
    return names;
  }

  // JUCE's ALSA type answers 0 when there is no "default" device; the
  // engine does not ask.
  [[nodiscard]] int getDefaultDeviceIndex(bool /*forInput*/) const override {
    return 0;
  }

  int getIndexOfDevice(juce::AudioIODevice *device,
                       bool /*asInput*/) const override {
    return getDeviceNames(false).indexOf(device->getName());
  }

  [[nodiscard]] bool hasSeparateInputsAndOutputs() const override {
    return true;
  }

  juce::AudioIODevice *
  createDevice(const juce::String &outputDeviceName,
               const juce::String &inputDeviceName) override {
    const auto found =
        std::ranges::find_if(state_->specs, [&](const FakeDeviceSpec &spec) {
          return juce::String(spec.name) == outputDeviceName;
        });
    if (found == state_->specs.end() || found->vanishes) {
      return nullptr;
    }
    {
      const std::scoped_lock lock(state_->mutex);
      ++state_->made;
    }
    // JUCE's interface hands the device over as a pointer made with new,
    // for the caller to delete.
    return std::make_unique<FakeDevice>(state_, *found,
                                        inputDeviceName.isNotEmpty() &&
                                            inputDeviceName == outputDeviceName)
        .release();
  }

private:
  std::shared_ptr<FakeSoundSystem::State> state_;
};

/// The output channels of one callback, with their pointers.
struct Outputs {
  Outputs(const FakeDeviceSpec &spec, int frames)
      : channels(static_cast<std::size_t>(spec.outputChannels)) {
    for (int channel = 0; channel < spec.outputChannels; ++channel) {
      auto &samples = channels.at(static_cast<std::size_t>(channel));
      if (spec.nullChannel != channel) {
        // Not silence: the engine has to write every sample it is given.
        samples.assign(static_cast<std::size_t>(frames), 0.5F);
      }
      pointers.push_back(samples.empty() ? nullptr : samples.data());
    }
  }

  std::vector<std::vector<float>> channels;
  std::vector<float *> pointers;
};

} // namespace

void FakeDevice::runLastBlock() {
  Outputs outputs(spec_, spec_.blockOnStop);
  callback_->audioDeviceIOCallbackWithContext(
      nullptr, 0, outputs.pointers.data(),
      static_cast<int>(outputs.pointers.size()), spec_.blockOnStop, {});
  AudioBuffer &last = state_->lastBlockBeforeStop;
  last.sampleRate = sampleRate_;
  last.channels.assign(
      outputs.channels.begin(),
      std::next(outputs.channels.begin(),
                std::min<std::ptrdiff_t>(
                    Engine::outputChannelCount,
                    static_cast<std::ptrdiff_t>(outputs.channels.size()))));
}

FakeSoundSystem::FakeSoundSystem(std::vector<FakeDeviceSpec> devices)
    : state_(std::make_shared<State>()) {
  state_->specs = std::move(devices);
}

FakeSoundSystem::~FakeSoundSystem() = default;

void FakeSoundSystem::install(Engine &engine) const {
  internal::TracktionAccess::setSystemDeviceSource(
      engine, {
                  .type = std::make_unique<FakeType>(state_),
                  // As alsaDefaultNames(): the shared devices, best first.
                  .defaultNames =
                      [state = state_] {
                        std::vector<std::string> names;
                        for (const auto id : internal::sharedDefaultIds) {
                          for (const auto &spec : state->specs) {
                            if (spec.id == id) {
                              names.push_back(spec.name);
                            }
                          }
                        }
                        return names;
                      },
              });
}

void FakeSoundSystem::installNone(Engine &engine) {
  internal::TracktionAccess::setSystemDeviceSource(
      engine, {
                  .type = nullptr,
                  .defaultNames = [] { return std::vector<std::string>{}; },
              });
}

std::optional<FakeSoundSystem::Opened> FakeSoundSystem::opened() const {
  const std::scoped_lock lock(state_->mutex);
  if (state_->open == nullptr) {
    return std::nullopt;
  }
  return Opened{
      .name = state_->open->spec().name,
      .sampleRate = state_->open->openSampleRate(),
      .blockSize = state_->open->openBlockSize(),
      .started = state_->open->callback() != nullptr,
      .inputs = state_->open->openInputs(),
  };
}

int FakeSoundSystem::devicesMade() const {
  const std::scoped_lock lock(state_->mutex);
  return state_->made;
}

AudioBuffer FakeSoundSystem::lastBlockBeforeStop() const {
  const std::scoped_lock lock(state_->mutex);
  return state_->lastBlockBeforeStop;
}

std::vector<std::vector<float>> FakeSoundSystem::runCallback(int frames) {
  return runCallbackWith(frames, {});
}

std::vector<std::vector<float>>
FakeSoundSystem::runCallbackWith(int frames,
                                 const std::vector<const float *> &inputs) {
  const std::scoped_lock lock(state_->mutex);
  const FakeDevice *device = state_->open;
  if (device == nullptr || device->callback() == nullptr) {
    throw std::logic_error("the fake sound system has no device running");
  }
  Outputs outputs(device->spec(), frames);
  // JUCE hands over as many input pointers as channels were opened.
  const std::vector<float> silence(static_cast<std::size_t>(frames), 0.0F);
  std::vector<const float *> channels;
  for (int channel = 0; channel < device->openInputs(); ++channel) {
    const auto index = static_cast<std::size_t>(channel);
    const float *input =
        index < inputs.size() ? inputs.at(index) : silence.data();
    channels.push_back(device->spec().nullInputChannel == channel ? nullptr
                                                                  : input);
  }
  device->callback()->audioDeviceIOCallbackWithContext(
      channels.empty() ? nullptr : channels.data(),
      static_cast<int>(channels.size()), outputs.pointers.data(),
      static_cast<int>(outputs.pointers.size()), frames, {});
  return std::move(outputs.channels);
}

AudioBuffer FakeSoundSystem::run(std::int64_t frames) {
  return run(frames, {});
}

AudioBuffer
FakeSoundSystem::run(std::int64_t frames,
                     const std::vector<std::vector<float>> &inputs) {
  AudioBuffer result;
  int blockSize = 0;
  {
    const std::scoped_lock lock(state_->mutex);
    if (state_->open == nullptr) {
      throw std::logic_error("the fake sound system has no device open");
    }
    result.sampleRate = state_->open->openSampleRate();
    blockSize = state_->open->openBlockSize();
  }
  result.channels.resize(Engine::outputChannelCount);
  for (std::int64_t done = 0; done < frames;) {
    const auto count =
        static_cast<int>(std::min<std::int64_t>(blockSize, frames - done));
    std::vector<const float *> pointers;
    pointers.reserve(inputs.size());
    for (const auto &channel : inputs) {
      pointers.push_back(
          std::span(channel).subspan(static_cast<std::size_t>(done)).data());
    }
    const auto played = runCallbackWith(count, pointers);
    for (std::size_t channel = 0; channel < result.channels.size(); ++channel) {
      auto &into = result.channels.at(channel);
      into.insert(into.end(), played.at(channel).begin(),
                  played.at(channel).end());
    }
    done += count;
  }
  return result;
}

void FakeSoundSystem::reportError(const std::string &message) {
  const std::scoped_lock lock(state_->mutex);
  const FakeDevice *device = state_->open;
  if (device == nullptr || device->callback() == nullptr) {
    throw std::logic_error("the fake sound system has no device running");
  }
  device->callback()->audioDeviceError(message);
}

void FakeSoundSystem::stopByItself() {
  juce::AudioIODeviceCallback *callback = nullptr;
  {
    const std::scoped_lock lock(state_->mutex);
    if (state_->open != nullptr) {
      callback = state_->open->takeCallback();
    }
  }
  if (callback == nullptr) {
    throw std::logic_error("the fake sound system has no device running");
  }
  callback->audioDeviceStopped();
}

} // namespace lina::engine::testing
