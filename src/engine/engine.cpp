// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/engine.hpp"

#include "lina/engine/internal/block_runner.hpp"
#include "lina/engine/internal/built_in_devices.hpp"
#include "lina/engine/internal/device_registry.hpp"
#include "lina/engine/internal/engine_plugins.hpp"
#include "lina/engine/internal/hosted_plugins.hpp"
#include "lina/engine/internal/live_control.hpp"
#include "lina/engine/internal/metronome.hpp"
#include "lina/engine/internal/projection.hpp"
#include "lina/engine/internal/recording_writer.hpp"
#include "lina/engine/internal/session_control.hpp"
#include "lina/engine/internal/system_devices.hpp"
#include "lina/engine/internal/tracktion_access.hpp"

#include <tracktion_engine/tracktion_engine.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

namespace lina::engine {

namespace {

namespace te = tracktion;

/// Keeps the engine's settings and caches in the folder the caller chose.
class FolderPropertyStorage final : public te::PropertyStorage {
public:
  explicit FolderPropertyStorage(juce::File folder)
      : PropertyStorage("LINA"), folder_(std::move(folder)) {}

  juce::File getAppCacheFolder() override { return folder_; }
  juce::File getAppPrefsFolder() override { return folder_; }

  // The engine's plugin manager saves its list of known plugins here and
  // reads it back at start. LINA's own cache (PluginScanner) is the one
  // list; the engine keeps no second copy that could go stale.
  std::unique_ptr<juce::XmlElement>
  getXmlProperty(te::SettingID setting) override {
    return isPluginList(setting) ? nullptr
                                 : PropertyStorage::getXmlProperty(setting);
  }
  void setXmlProperty(te::SettingID setting,
                      const juce::XmlElement &xml) override {
    if (!isPluginList(setting)) {
      PropertyStorage::setXmlProperty(setting, xml);
    }
  }

private:
  static bool isPluginList(te::SettingID setting) {
    return setting == te::SettingID::knownPluginList64 ||
           setting == te::SettingID::knownPluginList;
  }

  juce::File folder_;
};

/// Where LINA decides instead of the engine.
class Behaviour final : public te::EngineBehaviour {
public:
  explicit Behaviour(int audioThreads) : audioThreads_(audioThreads) {}

  // The engine never looks at the machine's audio devices on its own. Its
  // one device as far as Tracktion knows is the hosted device interface;
  // a system device of LINA's choosing drives that (Engine::Impl).
  bool autoInitialiseDeviceManager() override { return false; }
  bool addSystemAudioIODeviceTypes() override { return false; }
  int getNumberOfCPUsToUseForAudio() override { return audioThreads_; }

  // The document has no such limits (the engine's own are 400 tracks, 1500
  // clips on a track, 16 plugins on a track and 4 on the master).
  te::EditLimits getEditLimits() override {
    constexpr int unlimited = 1'000'000;
    return {
        .maxNumTracks = unlimited,
        .maxClipsInTrack = unlimited,
        .maxPluginsOnClip = 0,
        .maxPluginsOnTrack = unlimited,
        .maxNumMasterPlugins = unlimited,
    };
  }

  // A beat is a quarter note whatever the time signature
  // (docs/design/04-transport-and-musical-time.md).
  bool lengthOfOneBeatDependsOnTimeSignature() override { return false; }

  // The projection places every clip itself when the tempo changes; the
  // engine must not move anything on its own.
  bool areAudioClipsRemappedWhenTempoChanges() override { return false; }
  bool areAutoTempoClipsRemappedWhenTempoChanges() override { return false; }
  bool areMidiClipsRemappedWhenTempoChanges() override { return false; }
  bool arePluginsRemappedWhenTempoChanges() override { return false; }

  // Audio clips play their file itself, never a copy the engine renders in
  // the background, and get no fades of the engine's choosing.
  bool autoAddClipEdgeFades() override { return false; }
  ClipDefaults getClipDefaults() override {
    return {
        .useProxyFile = false,
        .resamplingQuality = te::ResamplingQuality::lagrange,
    };
  }

private:
  int audioThreads_;
};

juce::File toJuceFile(const std::filesystem::path &path) {
  return {juce::String(std::filesystem::absolute(path).string())};
}

/// Every entry point of an Engine starts here: JUCE and Tracktion assert, and
/// in optimised builds silently misbehave, when they are used off the
/// message thread or before JUCE is initialised.
void requireMessageThread(const char *caller) {
  const auto *messages = juce::MessageManager::getInstanceWithoutCreating();
  if (messages == nullptr || !messages->isThisTheMessageThread()) {
    throw std::logic_error(std::string(caller) +
                           " must be called on the message thread, while a "
                           "lina::engine::MessageThread exists");
  }
}

/// Checks what an Engine needs before any part of it is built, and returns
/// its storage folder.
juce::File prepareStorageFolder(const std::filesystem::path &folder) {
  requireMessageThread("Engine::Engine");
  if (folder.empty()) {
    throw std::invalid_argument("EngineConfig::storageFolder is empty");
  }
  std::filesystem::create_directories(folder);
  return toJuceFile(folder);
}

std::unique_ptr<te::Edit> createEdit(te::Engine &engine,
                                     const juce::File &storage) {
  const auto state = te::createEmptyEdit(engine);
  const auto id = te::ProjectItemID::fromProperty(state, te::IDs::projectID);
  // The edit is a projection and is never saved (docs/design/13); the file
  // only gives the engine a place to resolve relative paths against.
  const auto file = storage.getChildFile("projection.tracktionedit");
  te::Edit::Options options{
      .engine = engine,
      .editState = state,
      .editProjectItemID = id,
      .role = te::Edit::forEditing,
      .loadContext = nullptr,
      .numUndoLevelsToStore = 1,
      .editFileRetriever =
          [path = file.getFullPathName()] { return juce::File(path); },
      .filePathResolver = {},
      .numAudioTracks = 0,
      .defaultMasterVolumedB = 0.0F,
  };
  return te::Edit::createEdit(std::move(options));
}

te::TimePosition toTime(std::int64_t frame, double sampleRate) {
  return te::TimePosition::fromSamples(frame, sampleRate);
}

void validate(const StreamFormat &format) {
  if (!(format.sampleRate > 0.0) || format.blockSize <= 0) {
    throw std::invalid_argument(
        "StreamFormat needs a positive sample rate and block size");
  }
}

void validate(const RenderRequest &request) {
  validate(request.format);
  if (request.startFrame < 0 || request.frameCount < 1 ||
      request.frameCount > Engine::maxRenderFrameCount) {
    throw std::invalid_argument(
        "RenderRequest needs a start frame of at least 0 and between 1 and "
        "Engine::maxRenderFrameCount frames");
  }
}

std::string cannotWrite(const std::filesystem::path &file,
                        const std::string &reason) {
  return "cannot write " + file.string() + ": " + reason;
}

/// Removes the file of that name when it goes, which is how a render that
/// fails or throws leaves nothing behind. After a successful render the file
/// has been renamed and there is nothing to remove.
class PartialFile {
public:
  explicit PartialFile(std::filesystem::path path) : path_(std::move(path)) {}
  ~PartialFile() {
    std::error_code ignored;
    std::filesystem::remove(path_, ignored);
  }

  PartialFile(const PartialFile &) = delete;
  PartialFile &operator=(const PartialFile &) = delete;
  PartialFile(PartialFile &&) = delete;
  PartialFile &operator=(PartialFile &&) = delete;

private:
  std::filesystem::path path_;
};

/// Stops the edit and takes its playback graph down, which deinitialises
/// every plugin: nothing of an earlier run, such as the contents of a delay
/// line, is left for the next one.
///
/// The playback context itself is kept for as long as the Engine lives,
/// across runs and across devices. Making one is not free: the engine waits
/// for the audio device to move on by a block, checking once a millisecond
/// and up to 200 times (DeviceManager::addContext), and a manual device
/// moves only when process() is called.
void stopAndReleaseGraph(const te::Edit &edit) {
  auto &transport = edit.getTransport();
  transport.stop(false, false);
  if (auto *context = transport.getCurrentPlaybackContext()) {
    context->clearNodes();
  }
}

/// Starts the edit on the open device, whose format is `format`. Builds the
/// playback graph once and leaves nothing for the engine's timer.
void startPlayback(te::Edit &edit, internal::Projection &projection,
                   const StreamFormat &format, std::int64_t startFrame) {
  stopAndReleaseGraph(edit);
  projection.playbackStarting();
  auto &transport = edit.getTransport();
  transport.setPosition(toTime(startFrame, format.sampleRate));
  // A rebuild the edit still asks for (after edits made without a device)
  // builds the graph here, at the start frame.
  edit.dispatchPendingUpdatesSynchronously();
  // Otherwise the graph is built now. This makes the playback context if
  // this is the first run, which must not happen before a device is open: a
  // context made without one computes its stream times from a sample rate
  // of zero.
  transport.ensureContextAllocated(false);
  transport.play(false);
}

/// What the manual device's inputs get during one call: the channels, one
/// per input channel of the device, and the MIDI, numbered by device.
struct ManualFeed {
  std::vector<const float *> channels;
  std::vector<internal::LiveMidiEvent> midi;
};

/// Runs the open manual device, whose format is `format`, on the calling
/// thread, with `feed` at its inputs (null for silence).
AudioBuffer runDevice(internal::BlockRunner &runner, const StreamFormat &format,
                      std::int64_t frameCount,
                      const ManualFeed *feed = nullptr) {
  AudioBuffer result;
  result.sampleRate = format.sampleRate;
  result.channels.assign(
      Engine::outputChannelCount,
      std::vector<float>(static_cast<std::size_t>(frameCount)));

  std::vector<const float *> inputs(feed == nullptr ? 0
                                                    : feed->channels.size());
  std::vector<internal::LiveMidiEvent> midi;
  midi.reserve(internal::LiveControl::maxMidiPerBlock);
  std::size_t nextMidi = 0;
  for (std::int64_t done = 0; done < frameCount;) {
    const auto count = static_cast<int>(
        std::min<std::int64_t>(format.blockSize, frameCount - done));
    std::array<float *, Engine::outputChannelCount> pointers{};
    for (std::size_t channel = 0; channel < pointers.size(); ++channel) {
      pointers.at(channel) = std::span(result.channels.at(channel))
                                 .subspan(static_cast<std::size_t>(done))
                                 .data();
    }
    midi.clear();
    if (feed != nullptr) {
      for (std::size_t channel = 0; channel < inputs.size(); ++channel) {
        inputs.at(channel) = std::span(feed->channels.at(channel),
                                       static_cast<std::size_t>(frameCount))
                                 .subspan(static_cast<std::size_t>(done))
                                 .data();
      }
      while (nextMidi < feed->midi.size() &&
             feed->midi.at(nextMidi).offset < done + count) {
        if (midi.size() < internal::LiveControl::maxMidiPerBlock) {
          internal::LiveMidiEvent event = feed->midi.at(nextMidi);
          event.offset -= done;
          midi.push_back(event);
        }
        ++nextMidi;
      }
    }
    runner.runBlock(pointers, count, inputs, midi);
    done += count;
  }
  return result;
}

/// The value in `offered` nearest to `wanted`, the larger on a tie, or
/// nothing when nothing is offered.
std::optional<double> nearest(const std::vector<double> &offered,
                              double wanted) {
  std::optional<double> best;
  for (const double value : offered) {
    const double distance = std::abs(value - wanted);
    if (!best || distance < std::abs(*best - wanted) ||
        (distance == std::abs(*best - wanted) && value > *best)) {
      best = value;
    }
  }
  return best;
}

std::vector<double> sampleRatesOf(juce::AudioIODevice &device) {
  std::vector<double> rates;
  for (const double rate : device.getAvailableSampleRates()) {
    rates.push_back(rate);
  }
  return rates;
}

std::vector<int> blockSizesOf(juce::AudioIODevice &device) {
  std::vector<int> sizes;
  for (const int size : device.getAvailableBufferSizes()) {
    sizes.push_back(size);
  }
  return sizes;
}

std::string cannotOpen(const juce::String &device, const std::string &reason) {
  return "cannot open the sound device \"" + device.toStdString() +
         "\": " + reason;
}

/// What a system device calls, on its own thread: the blocks, which go to
/// the runner, and word of a failure.
class SystemCallback final : public juce::AudioIODeviceCallback {
public:
  explicit SystemCallback(internal::BlockRunner &runner) : runner_(&runner) {}

  void audioDeviceIOCallbackWithContext(
      const float *const *inputs, int inputCount, float *const *outputs,
      int outputCount, int frames,
      const juce::AudioIODeviceCallbackContext & /*context*/) override {
    // Not marked real-time: the runner runs Tracktion's processing, whose
    // own locks and allocations RealtimeSanitizer would report (doc 14).
    // Once the device has failed, the blocks still run, so that the engine
    // goes on as before, and the device plays silence.
    runner_->render(
        std::span(outputs, static_cast<std::size_t>(outputCount)),
        inputs == nullptr
            ? std::span<const float *const>{}
            : std::span(inputs, static_cast<std::size_t>(inputCount)),
        frames, failed());
  }

  void audioDeviceAboutToStart(juce::AudioIODevice * /*device*/) override {}

  // Called on the device's thread when the device stops by itself, and on
  // the message thread when stop() detaches it; either way it only reads
  // and writes atomics, and writes the empty message.
  void audioDeviceStopped() [[clang::nonblocking]] override {
    if (!detaching_.load()) {
      fail(stopped, {});
    }
  }

  void audioDeviceError(const juce::String &message)
      [[clang::nonblocking]] override {
    fail(error, message);
  }

  /// Message thread: the device of that name is about to start; nothing
  /// has failed.
  void reset(const juce::String &device) {
    state_.store(fine);
    device_ = device;
    message_ = {};
  }

  /// Message thread: while true, the device is being stopped on purpose,
  /// and its saying so is no failure.
  void setDetaching(bool detaching) { detaching_.store(detaching); }

  [[nodiscard]] bool failed() const {
    return state_.load(std::memory_order_acquire) >= stopped;
  }

  [[nodiscard]] std::optional<std::string> failure() const {
    const int state = state_.load(std::memory_order_acquire);
    if (state < stopped) {
      return std::nullopt;
    }
    const std::string device = "the sound device \"" + device_.toStdString();
    if (state == stopped) {
      return device + "\" stopped";
    }
    return device + "\" reported an error: " + message_.toStdString();
  }

private:
  /// fine, then writing while the device's thread writes the message, then
  /// stopped or error for good.
  static constexpr int fine = 0;
  static constexpr int writing = 1;
  static constexpr int stopped = 2;
  static constexpr int error = 3;

  void fail(int kind, const juce::String &message) [[clang::nonblocking]] {
    int expected = fine;
    if (state_.compare_exchange_strong(expected, writing)) {
      message_ = message;
      state_.store(kind, std::memory_order_release);
    }
  }

  internal::BlockRunner *runner_;
  std::atomic<bool> detaching_{false};
  std::atomic<int> state_{fine};
  juce::String device_;
  juce::String message_;
};

/// The boundaries of a launch quantisation: multiples of this many ticks;
/// one tick for "none".
std::int64_t gridTicks(model::LaunchQuantisation quantisation,
                       const model::Project &project) {
  const auto interval =
      model::launchInterval(quantisation, project.timeSignature);
  return interval.has_value() ? interval->ticks : 1;
}

/// The audio or MIDI track `track`, or std::invalid_argument.
const model::Track &clipTrack(const model::Project &project,
                              model::TrackId track) {
  const auto found =
      std::ranges::find(project.tracks, track, &model::Track::id);
  if (found == project.tracks.end()) {
    throw std::invalid_argument(
        "the session needs an audio or MIDI track of the project");
  }
  return *found;
}

/// How many frames a render to a file holds in memory at a time.
constexpr std::int64_t fileRenderChunkFrames = 65536;

} // namespace

struct Engine::Impl {
  explicit Impl(const EngineConfig &config)
      : storage(prepareStorageFolder(config.storageFolder)),
        projection(devices, session, live, writer),
        engine(std::make_unique<FolderPropertyStorage>(storage), nullptr,
               std::make_unique<Behaviour>(std::max(1, config.audioThreads))),
        edit(createEdit(engine, storage)) {
    auto &plugins = engine.getPluginManager();
    plugins.createBuiltInType<internal::StripGainPlugin>();
    plugins.createBuiltInType<internal::PlaceholderPlugin>();
    plugins.createBuiltInType<internal::SequencerPlugin>();
    plugins.createBuiltInType<internal::AudioPlayerPlugin>();
    plugins.createBuiltInType<internal::SessionCuePlugin>();
    plugins.createBuiltInType<internal::HostedPlugin>();
    plugins.createBuiltInType<internal::BuiltInPlugin>();
    devices.setFallback([this](const model::PluginDescriptor &plugin) {
      return this->plugins.find(plugin);
    });
    plugins.createBuiltInType<internal::TrackInputPlugin>();
    projection.attach(*edit);
  }

  /// Makes the playback graph match the edit now, if the engine says it is
  /// out of date, and leaves nothing for the engine's own timer to do. Then
  /// hands the sequencers what their tracks play now. With the manual device
  /// the new graph and the new sequences are taken up by the same block;
  /// with a system device the graph can reach the audio thread a block
  /// before the sequences, and the sequencers reconcile at the next block
  /// (Projection::publish()).
  void syncAfterEdit() {
    if (hosted) {
      edit->dispatchPendingUpdatesSynchronously();
    }
    projection.publish();
    publishClicks();
    followDelay();
  }

  /// Hands the delay of the graph as it is now to what is timed by it: the
  /// clicks and the playhead, and the takes that start from now on.
  void followDelay() {
    runner.setCompensatedDelay(compensatedDelay());
    publishLatency();
  }
  [[nodiscard]] std::int64_t compensatedDelay() const {
    const auto *context = edit->getTransport().getCurrentPlaybackContext();
    return hosted && context != nullptr ? context->getLatencySamples() : 0;
  }

  /// What the metronome plays from now on: the project's tempo and time
  /// signature at the open device's rate.
  void publishClicks();
  /// The delays recordings are placed by, for the open device.
  void publishLatency();
  /// Starts playback, with the count-in when recording waits for it.
  void startWithCountIn(const StreamFormat &format, std::int64_t startFrame);

  /// Sets up the engine's hosted device with `format`, for blocks from
  /// process() or from a system device. Nothing may run blocks yet.
  void openHosted(const StreamFormat &format, std::int64_t outputLatency,
                  std::int64_t inputLatency = 0);
  /// Takes the hosted device down. No device thread may run blocks.
  void closeHosted();
  /// Stops the system device's blocks and starts them again. The device
  /// itself stays open.
  void detachSystem();
  void attachSystem();
  /// Closes whatever device is open.
  void closeAll();
  void closeSystem();
  [[nodiscard]] std::expected<SystemDevice, std::string>
  openSystem(const SystemDeviceRequest &request);
  /// Where system devices come from: the machine's own (ALSA) unless a test
  /// gave another, chosen the first time it is needed.
  internal::SystemDeviceSource &systemSource();
  /// The name, among `names`, of the device to open as the default.
  [[nodiscard]] std::optional<juce::String>
  defaultName(const juce::StringArray &names);
  /// Starts playback on the open device, whose format is `format`.
  void start(const StreamFormat &format, std::int64_t startFrame,
             const internal::CountInRun &countIn = {});
  /// Throws std::logic_error while a Render is under way.
  void requireNoRender(const char *caller) const;
  /// The format of the open device, of either kind. `caller` is named in
  /// the std::logic_error thrown when there is none.
  [[nodiscard]] StreamFormat requireDevice(const char *caller) const;
  [[nodiscard]] bool hasManual() const { return hosted && !systemDevice; }
  /// The transport plays and the system device, if open, has not failed.
  [[nodiscard]] bool playing() const {
    return edit->getTransport().isPlaying() && !callback.failed();
  }

  class RenderDevice;

  /// A request for `track` while the engine plays, or not, as now
  /// (Engine::isPlaying()).
  [[nodiscard]] internal::SessionControl::Post
  request(model::TrackId track, internal::LaneAction action, model::ClipId clip,
          std::int64_t grid) const;

  class DelayFollower final : public juce::AsyncUpdater {
  public:
    explicit DelayFollower(Impl &impl) : impl_(&impl) {
      impl.plugins.setOnDelayChanged([this] { triggerAsyncUpdate(); });
    }
    ~DelayFollower() override {
      impl_->plugins.setOnDelayChanged([] {});
      cancelPendingUpdate();
    }

    DelayFollower(const DelayFollower &) = delete;
    DelayFollower &operator=(const DelayFollower &) = delete;
    DelayFollower(DelayFollower &&) = delete;
    DelayFollower &operator=(DelayFollower &&) = delete;

    void handleAsyncUpdate() override { impl_->followDelay(); }

  private:
    Impl *impl_;
  };

  juce::File storage;
  internal::DeviceRegistry devices;
  /// Read by the runner and the projection's players, so made before them.
  internal::SessionControl session;
  internal::LiveControl live;
  /// Empties the rings the projection's tracks record into.
  internal::RecordingWriter writer;
  /// The engine objects it holds are let go before the edit is destroyed
  /// (~Engine).
  internal::Projection projection;
  te::Engine engine;
  /// The plugins the projection's hosted devices hold; let go of with the
  /// projection's engine objects (~Engine), before the edit goes.
  internal::HostedPlugins plugins{engine};
  /// As above, for LINA's own devices.
  internal::BuiltInDevices builtIns{devices, live};
  std::unique_ptr<te::Edit> edit;
  /// The format of the hosted device while it is set up: the manual
  /// device's, the system device's or a render's.
  std::optional<StreamFormat> hosted;
  internal::BlockRunner runner{session, live};
  SystemCallback callback{runner};
  internal::SystemDeviceSource source;
  bool sourceChosen = false;
  /// Open while `systemOpen` says so. Declared after the callback and the
  /// runner it calls, so that it goes before them.
  std::unique_ptr<juce::AudioIODevice> systemDevice;
  std::optional<SystemDevice> systemOpen;

  // Recording and the metronome, as the caller set them.
  bool metronomeOn = false;
  CountIn countInSetting = CountIn::None;
  std::int64_t latencyCorrection = 0;
  /// The delays the open device reports.
  std::int64_t deviceInputLatency = 0;
  std::int64_t deviceOutputLatency = 0;
  /// The manual device's input channels.
  int manualInputs = 0;
  /// A Render is under way.
  bool rendering = false;
  /// The time signature of the project last given.
  model::TimeSignature signature;
  /// Tracks asked to record a slot while the transport was stopped, and
  /// those of the count-in under way.
  std::set<model::TrackId> recordNext;
  std::set<model::TrackId> countingIn;
  /// The metronome's sounds for the open device's rate.
  std::shared_ptr<const internal::ClickSounds> clickSounds;
  /// A plugin that changes its delay while it runs makes Tracktion build a
  /// new graph from a timer of its own. While the graph is being made the
  /// plugin says so, and once it is made the runner is told.
  DelayFollower delayFollower{*this};
};

/// The manual device of a render: open with the render's format while the
/// object lives, after which the caller's own device, or none, is back. A
/// system device is detached meanwhile and plays silence. Whatever throws
/// on the way in or out, the engine is left with its own device back, or,
/// if that cannot be had, with none.
class Engine::Impl::RenderDevice {
public:
  RenderDevice(Impl &impl, const StreamFormat &format) : restore_(impl) {
    if (impl.systemDevice) {
      impl.detachSystem();
    }
    // A render plays the arrangement alone and leaves the session as it
    // was (Engine::renderOffline()). Only once the system device has
    // stopped: until then its blocks play the session live.
    impl.session.setRendering(true);
    impl.live.setRendering(true);
    impl.runner.setRendering(true);
    impl.projection.setRendering(true);
    impl.closeHosted();
    impl.openHosted(format, 0);
  }

private:
  /// Puts the caller's device back when it goes, which is also when the
  /// constructor above throws.
  class Restore {
  public:
    explicit Restore(Impl &impl)
        : impl_(&impl), previous_(impl.hosted),
          latency_(impl.deviceOutputLatency),
          inputLatency_(impl.deviceInputLatency) {}
    ~Restore() {
      // Before any device runs a block again.
      impl_->session.setRendering(false);
      impl_->live.setRendering(false);
      impl_->runner.setRendering(false);
      // What the render played is not shown on any meter.
      std::ignore = impl_->projection.takeLevels();
      try {
        impl_->closeHosted();
        impl_->projection.setRendering(false);
        if (previous_) {
          impl_->openHosted(*previous_, latency_, inputLatency_);
        }
        if (impl_->systemDevice) {
          impl_->attachSystem();
        }
      } catch (...) {
        // A device that cannot be had back is closed: the engine then has
        // none, which hasManualDevice() and systemDevice() tell.
        impl_->closeAll();
      }
    }

    Restore(const Restore &) = delete;
    Restore &operator=(const Restore &) = delete;
    Restore(Restore &&) = delete;
    Restore &operator=(Restore &&) = delete;

  private:
    Impl *impl_;
    std::optional<StreamFormat> previous_;
    std::int64_t latency_;
    std::int64_t inputLatency_;
  };

  Restore restore_;
};

void Engine::Impl::openHosted(const StreamFormat &format,
                              std::int64_t outputLatency,
                              std::int64_t inputLatency) {
  auto &manager = engine.getDeviceManager();
  te::HostedAudioDeviceInterface::Parameters parameters;
  parameters.sampleRate = format.sampleRate;
  parameters.blockSize = format.blockSize;
  parameters.useMidiDevices = false;
  parameters.inputChannels = 0;
  parameters.outputChannels = outputChannelCount;

  auto &host = manager.getHostedAudioDeviceInterface();
  host.initialise(parameters);
  host.prepareToPlay(format.sampleRate, format.blockSize);
  manager.dispatchPendingUpdates();
  // The engine looks for MIDI devices by a timer that it starts when it
  // starts, and stops the transport for what it finds. LINA opens none
  // through it, and a render that returns to the event loop between its
  // pieces would go on in silence. Without an interval, the timer stops.
  manager.setMidiDeviceScanIntervalSeconds(0);
  // The engine mutes its output when a block takes longer to compute than to
  // play. That reads the wall clock, and a manual device has no deadline. A
  // system device that cannot keep up drops out instead (doc 11, "Audio").
  manager.setCpuLimitBeforeMuting(std::numeric_limits<double>::max());

  hosted = format;
  runner.attach(host, format.blockSize, outputLatency);
  // Clips sit on the sample grid of the device that plays them.
  projection.setSampleRate(format.sampleRate);
  projection.publish();
  deviceOutputLatency = outputLatency;
  deviceInputLatency = inputLatency;
  publishLatency();
  if (clickSounds == nullptr || clickSounds->sampleRate != format.sampleRate) {
    clickSounds =
        std::make_shared<const internal::ClickSounds>(format.sampleRate);
  }
  publishClicks();
}

void Engine::Impl::publishClicks() {
  if (!hosted) {
    return;
  }
  runner.setClicks(
      std::make_shared<const internal::ClickPlan>(internal::ClickPlan{
          .time = projection.timeMap(),
          .signature = signature,
          .enabled = metronomeOn,
          .sounds = clickSounds,
      }));
}

void Engine::Impl::publishLatency() {
  if (!hosted) {
    live.setLatency({});
    return;
  }
  // Everything heard, the clicks included, leaves the graph this much later
  // than the frame it belongs to, and so does what is played to it.
  const std::int64_t heard = deviceOutputLatency + compensatedDelay();
  live.setLatency({
      .audio = deviceInputLatency + heard + latencyCorrection,
      // The correction is for an interface's audio input delay; MIDI is
      // placed by what was heard only.
      .midi = heard,
  });
}

void Engine::Impl::startWithCountIn(const StreamFormat &format,
                                    std::int64_t startFrame) {
  const internal::TimeMap time = projection.timeMap();
  const std::int64_t startTick = time.firstTickFrom(startFrame);
  live.setRunStartTick(startTick);
  // Recording waits for this start: the arrangement's, with a track armed
  // (doc 06, "Recording into the arrangement", rule 1), or a slot's.
  const bool recording =
      (live.arrangementRecordSet() && projection.anyArmed()) ||
      !recordNext.empty();
  // Kept until the count-in is over: a stop during it leaves them waiting
  // for the next start.
  countingIn = std::exchange(recordNext, {});
  // Bars of each CountIn, in its order.
  constexpr std::array<std::int64_t, 4> barsOf{0, 1, 2, 4};
  const std::int64_t bars = barsOf.at(static_cast<std::size_t>(countInSetting));
  if (!recording || bars == 0) {
    start(format, startFrame);
    return;
  }
  const internal::ClickPlan plan{
      .time = time,
      .signature = signature,
      .enabled = metronomeOn,
      .sounds = clickSounds,
  };
  // Counted from the bar the start lies in: the count-in starts as far
  // into its bar as the start does into its own.
  const std::int64_t ticks = bars * signature.barLength().ticks;
  const std::int64_t barTicks = signature.barLength().ticks;
  start(format, startFrame,
        {
            .frames = internal::countInFrames(plan, bars),
            .ticks = ticks,
            .phaseTicks =
                (((startTick - ticks) % barTicks) + barTicks) % barTicks,
        });
}

void Engine::Impl::closeHosted() {
  if (!hosted) {
    return;
  }
  stopAndReleaseGraph(*edit);

  auto &manager = engine.getDeviceManager();
  manager.deviceManager.closeAudioDevice();
  manager.removeHostedAudioDeviceInterface();
  runner.detach();
  hosted.reset();
  deviceOutputLatency = 0;
  deviceInputLatency = 0;
  publishLatency();
}

void Engine::Impl::detachSystem() {
  // The device calls back to say it stopped; that is no failure.
  callback.setDetaching(true);
  // Returns once no block of the device runs any longer.
  systemDevice->stop();
  callback.setDetaching(false);
}

void Engine::Impl::attachSystem() { systemDevice->start(&callback); }

void Engine::Impl::closeAll() {
  if (systemDevice) {
    detachSystem();
    systemDevice->close();
    systemDevice.reset();
    systemOpen.reset();
    callback.reset({});
  }
  closeHosted();
}

void Engine::Impl::closeSystem() {
  if (systemDevice) {
    closeAll();
  }
}

internal::SystemDeviceSource &Engine::Impl::systemSource() {
  if (!sourceChosen) {
    // ALSA, with the PCM devices listed: docs/design/11 asks for sound
    // without configuration and alongside other applications, which the
    // "default" device gives through the desktop's sound server
    // (system_devices.hpp). JACK is not built (docs/design/14).
    source = internal::alsaDeviceSource();
    sourceChosen = true;
  }
  return source;
}

std::optional<juce::String>
Engine::Impl::defaultName(const juce::StringArray &names) {
  for (const std::string &name : systemSource().defaultNames()) {
    if (names.contains(juce::String(name))) {
      return juce::String(name);
    }
  }
  return std::nullopt;
}

std::expected<SystemDevice, std::string>
Engine::Impl::openSystem(const SystemDeviceRequest &request) {
  closeAll();
  if (systemSource().type == nullptr) {
    return std::unexpected("this build has no sound system to open");
  }
  auto &type = *systemSource().type;
  type.scanForDevices();
  const juce::StringArray names = type.getDeviceNames(false);
  if (names.isEmpty()) {
    return std::unexpected("no sound output device was found");
  }
  juce::String name(request.name);
  if (request.name.empty()) {
    const auto found = defaultName(names);
    if (!found) {
      return std::unexpected(
          "the sound system has no shared default output device (ALSA's "
          "\"default\", \"pipewire\" or \"pulse\")");
    }
    name = *found;
  } else if (!names.contains(name)) {
    return std::unexpected("there is no sound output device named \"" +
                           request.name + "\"");
  }
  // The inputs of the device of the same name, when asked for and listed.
  juce::String inputName;
  if (request.inputs && type.getDeviceNames(true).contains(name)) {
    inputName = name;
  }
  // JUCE hands out a device it has made with new; it is ours to delete.
  std::unique_ptr<juce::AudioIODevice> device(
      type.createDevice(name, inputName));
  if (device == nullptr) {
    return std::unexpected(
        cannotOpen(name, "the sound system did not make it"));
  }
  std::vector<double> sizes;
  for (const int size : blockSizesOf(*device)) {
    sizes.push_back(size);
  }
  const auto rate = nearest(sampleRatesOf(*device), request.format.sampleRate);
  const auto size = nearest(sizes, request.format.blockSize);
  if (!rate || !size) {
    return std::unexpected(cannotOpen(
        name, "it offers no format; another application may hold it"));
  }
  juce::BigInteger outputs;
  outputs.setRange(0, outputChannelCount, true);
  juce::BigInteger inputs;
  const int inputCount =
      std::min(device->getInputChannelNames().size(),
               static_cast<int>(internal::BlockRunner::maxInputs));
  if (inputName.isNotEmpty()) {
    inputs.setRange(0, inputCount, true);
  }
  const juce::String refused =
      device->open(inputs, outputs, *rate, static_cast<int>(*size));
  if (refused.isNotEmpty()) {
    return std::unexpected(cannotOpen(name, refused.toStdString()));
  }
  const StreamFormat obtained{
      .sampleRate = device->getCurrentSampleRate(),
      .blockSize = device->getCurrentBufferSizeSamples(),
  };
  if (!(obtained.sampleRate > 0.0) || obtained.blockSize <= 0) {
    device->close();
    return std::unexpected(
        cannotOpen(name, "it does not say what format it runs at"));
  }
  SystemDevice opened{
      .name = name.toStdString(),
      .format = obtained,
      .outputLatency = device->getOutputLatencyInSamples(),
      .inputChannels = device->getActiveInputChannels().countNumberOfSetBits(),
      .inputLatency =
          inputName.isNotEmpty() ? device->getInputLatencyInSamples() : 0,
  };
  systemOpen = opened;
  systemDevice = std::move(device);
  callback.reset(name);
  try {
    openHosted(obtained, opened.outputLatency, opened.inputLatency);
    // The playback context is made now, before the device's thread runs:
    // making it registers the context with the hosted MIDI input, whose
    // list of them the hosted device's processBlock() reads under another
    // lock (Tracktion Engine v3.2.0, HostedMidiInputDevice::processBlock
    // against MidiInputDevice::addInstance). Made once per Engine, it waits
    // about 0.2 s for a device that does not run yet (startPlayback()).
    edit->getTransport().ensureContextAllocated(false);
    attachSystem();
  } catch (...) {
    // No half-open device is left behind.
    closeAll();
    throw;
  }
  return opened;
}

void Engine::Impl::start(const StreamFormat &format, std::int64_t startFrame,
                         const internal::CountInRun &countIn) {
  startPlayback(*edit, projection, format, startFrame);
  // The context exists now (startPlayback), and lives as long as the edit.
  const auto *context = edit->getTransport().getCurrentPlaybackContext();
  // Before the run starts, so that its first block has it.
  followDelay();
  runner.startRun(context->getNodePlayHead(), startFrame, countIn);
}

internal::SessionControl::Post
Engine::Impl::request(model::TrackId track, internal::LaneAction action,
                      model::ClipId clip, std::int64_t grid) const {
  return {
      .track = track,
      .intent =
          {
              .serial = 0,
              .action = action,
              .clip = clip,
              .slot = model::SlotId(),
              .gridTicks = grid,
              .forNextStart = !playing(),
          },
  };
}

void Engine::Impl::requireNoRender(const char *caller) const {
  if (rendering) {
    throw std::logic_error(std::string(caller) +
                           " cannot be called during a render");
  }
}

StreamFormat Engine::Impl::requireDevice(const char *caller) const {
  if (!hosted) {
    throw std::logic_error(std::string(caller) + " needs a device");
  }
  return *hosted;
}

Engine::Engine(const EngineConfig &config)
    : impl_(std::make_unique<Impl>(config)) {}

Engine::~Engine() {
  impl_->plugins.closeAllEditors();
  impl_->closeAll();
  impl_->projection.releaseEngineObjects();
  impl_->edit.reset();
}

void Engine::setProject(const model::Project &project,
                        const std::filesystem::path &mediaBase) {
  requireMessageThread("Engine::setProject");
  impl_->signature = project.timeSignature;
  impl_->builtIns.setTempo(project.tempo.beatsPerMinute());
  try {
    impl_->projection.build(project, mediaBase);
  } catch (...) {
    impl_->syncAfterEdit();
    throw;
  }
  impl_->syncAfterEdit();
}

void Engine::setMediaBase(const std::filesystem::path &mediaBase) {
  requireMessageThread("Engine::setMediaBase");
  impl_->projection.setMediaBase(mediaBase);
}

void Engine::applyChanges(const model::Project &project,
                          const model::ChangeSet &changes) {
  requireMessageThread("Engine::applyChanges");
  impl_->signature = project.timeSignature;
  impl_->builtIns.setTempo(project.tempo.beatsPerMinute());
  // A track no longer armed records nothing at the next start.
  std::erase_if(impl_->recordNext, [&project](model::TrackId track) {
    const model::Track *found = model::findTrack(project, track);
    return found == nullptr || !found->mixer.armed;
  });
  try {
    impl_->projection.apply(project, changes);
  } catch (...) {
    impl_->syncAfterEdit();
    throw;
  }
  impl_->syncAfterEdit();
}

bool Engine::hasProject() const { return impl_->projection.isBuilt(); }

std::vector<MediaReport> Engine::mediaProblems() const {
  return impl_->projection.mediaProblems();
}

std::vector<model::ClipId> Engine::truncatedClips() const {
  return impl_->projection.truncatedClips();
}

void Engine::openManualDevice(const StreamFormat &format,
                              const ManualDeviceOptions &options) {
  requireMessageThread("Engine::openManualDevice");
  impl_->requireNoRender("Engine::openManualDevice");
  validate(format);
  if (options.inputChannels < 0 ||
      std::cmp_greater(options.inputChannels,
                       internal::BlockRunner::maxInputs)) {
    throw std::invalid_argument(
        "ManualDeviceOptions::inputChannels must be from 0 to 64");
  }
  impl_->closeAll();
  impl_->manualInputs = options.inputChannels;
  impl_->openHosted(format, options.outputLatency, options.inputLatency);
}

void Engine::closeManualDevice() {
  requireMessageThread("Engine::closeManualDevice");
  impl_->requireNoRender("Engine::closeManualDevice");
  if (impl_->hasManual()) {
    impl_->closeAll();
  }
}

bool Engine::hasManualDevice() const { return impl_->hasManual(); }

std::vector<SystemDeviceInfo> Engine::listSystemDevices() {
  requireMessageThread("Engine::listSystemDevices");
  std::vector<SystemDeviceInfo> found;
  if (impl_->systemSource().type == nullptr) {
    return found;
  }
  auto &type = *impl_->systemSource().type;
  type.scanForDevices();
  const juce::StringArray names = type.getDeviceNames(false);
  const auto defaultName = impl_->defaultName(names);
  for (const juce::String &name : names) {
    SystemDeviceInfo info{
        .name = name.toStdString(),
        .isDefault = name == defaultName,
        .sampleRates = {},
        .blockSizes = {},
    };
    // Made only to be asked; JUCE hands it over to be deleted.
    const std::unique_ptr<juce::AudioIODevice> device(
        type.createDevice(name, {}));
    if (device != nullptr) {
      info.sampleRates = sampleRatesOf(*device);
      info.blockSizes = blockSizesOf(*device);
    }
    found.push_back(std::move(info));
  }
  return found;
}

std::expected<SystemDevice, std::string>
Engine::openSystemDevice(const SystemDeviceRequest &request) {
  requireMessageThread("Engine::openSystemDevice");
  impl_->requireNoRender("Engine::openSystemDevice");
  validate(request.format);
  return impl_->openSystem(request);
}

void Engine::closeSystemDevice() {
  requireMessageThread("Engine::closeSystemDevice");
  impl_->requireNoRender("Engine::closeSystemDevice");
  impl_->closeSystem();
}

std::optional<SystemDevice> Engine::systemDevice() const {
  return impl_->systemOpen;
}

std::optional<std::string> Engine::systemDeviceFailure() const {
  return impl_->callback.failure();
}

void Engine::play(std::int64_t startFrame) {
  requireMessageThread("Engine::play");
  impl_->requireNoRender("Engine::play");
  const auto format = impl_->requireDevice("Engine::play");
  if (startFrame < 0) {
    throw std::invalid_argument("Engine::play: negative start frame");
  }
  impl_->startWithCountIn(format, startFrame);
}

void Engine::stop() {
  requireMessageThread("Engine::stop");
  impl_->requireNoRender("Engine::stop");
  // Stopped during the count-in: the slots still wait for the next start.
  if (playhead().countIn > 0) {
    impl_->recordNext.merge(impl_->countingIn);
  }
  impl_->countingIn.clear();
  impl_->edit->getTransport().stop(false, false);
}

bool Engine::isPlaying() const { return impl_->playing(); }

Playhead Engine::playhead() const {
  return impl_->runner.playhead(isPlaying());
}

void Engine::syncGraph() {
  requireMessageThread("Engine::syncGraph");
  std::ignore = impl_->requireDevice("Engine::syncGraph");
  // The engine's own route, taken at once instead of from its timer: the
  // first call marks the graph as out of date and starts that timer, the
  // second does the timer's work and stops it.
  impl_->edit->restartPlayback();
  impl_->edit->dispatchPendingUpdatesSynchronously();
  impl_->projection.publish();
  impl_->followDelay();
}

std::vector<TrackLevel> Engine::takeLevels() {
  requireMessageThread("Engine::takeLevels");
  return impl_->projection.takeLevels();
}

std::int64_t Engine::compensatedDelay() const {
  requireMessageThread("Engine::compensatedDelay");
  return impl_->compensatedDelay();
}

AudioBuffer Engine::process(std::int64_t frameCount) {
  requireMessageThread("Engine::process");
  impl_->requireNoRender("Engine::process");
  if (!impl_->hasManual()) {
    throw std::logic_error("Engine::process needs the manual device");
  }
  const auto format = impl_->requireDevice("Engine::process");
  if (frameCount < 0) {
    throw std::invalid_argument("Engine::process: negative frame count");
  }
  return runDevice(impl_->runner, format, frameCount);
}

AudioBuffer Engine::process(std::int64_t frameCount, const ManualInput &input) {
  requireMessageThread("Engine::process");
  impl_->requireNoRender("Engine::process");
  if (!impl_->hasManual()) {
    throw std::logic_error("Engine::process needs the manual device");
  }
  const auto format = impl_->requireDevice("Engine::process");
  if (frameCount < 0) {
    throw std::invalid_argument("Engine::process: negative frame count");
  }
  const auto length = static_cast<std::size_t>(frameCount);
  for (const auto &channel : input.channels) {
    if (channel.size() < length) {
      throw std::invalid_argument(
          "Engine::process: an input channel is shorter than the call");
    }
  }
  std::int64_t previous = 0;
  for (const MidiInputMessage &message : input.midi) {
    if (message.frame < previous || message.frame >= frameCount) {
      throw std::invalid_argument(
          "Engine::process: MIDI messages must be sorted and within the call");
    }
    previous = message.frame;
  }
  // Channels the call does not fill, and every channel of a device without
  // that many, are silence.
  const std::vector<float> silence(length, 0.0F);
  ManualFeed feed;
  for (int channel = 0; channel < impl_->manualInputs; ++channel) {
    const auto index = static_cast<std::size_t>(channel);
    feed.channels.push_back(index < input.channels.size()
                                ? input.channels.at(index).data()
                                : silence.data());
  }
  for (const MidiInputMessage &message : input.midi) {
    feed.midi.push_back({
        .offset = message.frame,
        .device = impl_->live.midiDevice(message.device),
        .bytes = message.bytes,
    });
  }
  return runDevice(impl_->runner, format, frameCount, &feed);
}

AudioBuffer Engine::renderOffline(const RenderRequest &request) {
  requireMessageThread("Engine::renderOffline");
  impl_->requireNoRender("Engine::renderOffline");
  validate(request);
  const Impl::RenderDevice device(*impl_, request.format);
  impl_->start(request.format, request.startFrame);
  return runDevice(impl_->runner, request.format, request.frameCount);
}

class Engine::Render::State {
public:
  State(Impl &impl, const StreamFormat &format, std::int64_t startFrame)
      : impl_(&impl), device_(impl, format), format_(format), under_(impl),
        delay_(startedDelay(impl, format, startFrame)) {}

  AudioBuffer next(std::int64_t frameCount) {
    // Better no file than one with a hole in it.
    if (!impl_->edit->getTransport().isPlaying()) {
      throw std::runtime_error("the engine stopped during the render");
    }
    while (delay_ > 0) {
      const auto skipped = std::min<std::int64_t>(delay_, format_.blockSize);
      std::ignore = runDevice(impl_->runner, format_, skipped);
      delay_ -= skipped;
    }
    return runDevice(impl_->runner, format_, frameCount);
  }

private:
  /// Starts the engine and returns what its graph, which is built by that,
  /// delays everything by.
  static std::int64_t startedDelay(Impl &impl, const StreamFormat &format,
                                   std::int64_t startFrame) {
    impl.start(format, startFrame);
    return impl.edit->getTransport()
        .getCurrentPlaybackContext()
        ->getLatencySamples();
  }

  class Under {
  public:
    explicit Under(Impl &impl) : impl_(&impl) { impl.rendering = true; }
    ~Under() { impl_->rendering = false; }
    Under(const Under &) = delete;
    Under &operator=(const Under &) = delete;
    Under(Under &&) = delete;
    Under &operator=(Under &&) = delete;

  private:
    Impl *impl_;
  };

  Impl *impl_;
  Impl::RenderDevice device_;
  StreamFormat format_;
  Under under_;
  /// Frames still to be left out.
  std::int64_t delay_;
};

Engine::Render::Render(std::unique_ptr<State> state)
    : state_(std::move(state)) {}

Engine::Render::~Render() = default;

AudioBuffer Engine::Render::next(std::int64_t frameCount) {
  requireMessageThread("Engine::Render::next");
  if (frameCount < 1 || frameCount > maxRenderFrameCount) {
    throw std::invalid_argument("Engine::Render::next: frame count");
  }
  return state_->next(frameCount);
}

std::unique_ptr<Engine::Render> Engine::startRender(const StreamFormat &format,
                                                    std::int64_t startFrame) {
  requireMessageThread("Engine::startRender");
  impl_->requireNoRender("Engine::startRender");
  validate(format);
  if (startFrame < 0) {
    throw std::invalid_argument("Engine::startRender: negative start frame");
  }
  return std::make_unique<Render>(
      std::make_unique<Render::State>(*impl_, format, startFrame));
}

std::expected<void, std::string>
Engine::renderToWavFile(const RenderRequest &request,
                        const std::filesystem::path &file) {
  requireMessageThread("Engine::renderToWavFile");
  impl_->requireNoRender("Engine::renderToWavFile");
  validate(request);

  const auto target = std::filesystem::absolute(file);
  auto partial = target;
  partial += ".lina-partial";
  std::error_code error;
  if (std::filesystem::is_directory(target, error)) {
    return std::unexpected(cannotWrite(target, "it is a folder"));
  }
  std::filesystem::create_directories(target.parent_path(), error);
  if (error) {
    return std::unexpected(cannotWrite(target, error.message()));
  }
  // A file of that name is what a render that was cut short left behind.
  // Anything else is not ours to remove.
  if (std::filesystem::exists(partial, error) &&
      !std::filesystem::is_regular_file(partial, error)) {
    return std::unexpected(
        cannotWrite(target, partial.string() + " is in the way"));
  }
  std::filesystem::remove(partial, error);
  auto stream = std::make_unique<juce::FileOutputStream>(toJuceFile(partial));
  if (error || !stream->openedOk()) {
    return std::unexpected(
        cannotWrite(target, "could not create " + partial.string()));
  }
  const PartialFile cleanup(partial);

  auto *const wav = impl_->engine.getAudioFileFormatManager().getWavFormat();
  std::unique_ptr<juce::AudioFormatWriter> writer(wav->createWriterFor(
      stream.get(), request.format.sampleRate, outputChannelCount, 32, {}, 0));
  if (writer == nullptr) {
    return std::unexpected(
        cannotWrite(target, "the WAV writer refused the format"));
  }
  // The writer has taken the stream over, which is JUCE's ownership idiom.
  std::ignore = stream.release();

  {
    const Impl::RenderDevice device(*impl_, request.format);
    impl_->start(request.format, request.startFrame);
    for (std::int64_t left = request.frameCount; left > 0;) {
      const auto count = std::min(left, fileRenderChunkFrames);
      const auto audio = runDevice(impl_->runner, request.format, count);
      std::array<const float *, outputChannelCount> pointers{};
      for (std::size_t channel = 0; channel < pointers.size(); ++channel) {
        pointers.at(channel) = audio.channels.at(channel).data();
      }
      if (!writer->writeFromFloatArrays(pointers.data(), outputChannelCount,
                                        static_cast<int>(count))) {
        return std::unexpected(cannotWrite(target, "writing failed"));
      }
      left -= count;
    }
  }
  // Closing the writer completes the file's header.
  writer.reset();

  // What the file's own header says is the check that it is complete. The
  // reader takes its stream over only if it can read the file.
  auto input = std::make_unique<juce::FileInputStream>(toJuceFile(partial));
  const std::unique_ptr<juce::AudioFormatReader> written(
      wav->createReaderFor(input.get(), false));
  if (written != nullptr) {
    std::ignore = input.release();
  }
  if (written == nullptr || written->lengthInSamples != request.frameCount) {
    return std::unexpected(
        cannotWrite(target, "the file written is not complete"));
  }
  std::filesystem::rename(partial, target, error);
  if (error) {
    return std::unexpected(cannotWrite(target, error.message()));
  }
  return {};
}

void Engine::launchClip(const model::Project &project, model::ClipId clip) {
  requireMessageThread("Engine::launchClip");
  const model::ClipLocation found = model::findClip(project, clip);
  if (found.clip == nullptr || found.slot == nullptr) {
    throw std::invalid_argument(
        "Engine::launchClip needs a clip in a slot of the project");
  }
  const std::array posts{
      impl_->request(found.track->id, internal::LaneAction::Launch, clip,
                     gridTicks(found.clip->launchQuantisation.value_or(
                                   project.launchQuantisation),
                               project)),
  };
  impl_->session.post(posts);
  impl_->recordNext.erase(found.track->id);
}

void Engine::launchScene(const model::Project &project, model::SceneId scene) {
  requireMessageThread("Engine::launchScene");
  if (model::findScene(project, scene) == nullptr) {
    throw std::invalid_argument(
        "Engine::launchScene needs a scene of the project");
  }
  impl_->recordNext.clear();
  // Per-clip launch quantisation is ignored, so that the row starts
  // together (doc 05, "Scenes", rule 1).
  const std::int64_t grid = gridTicks(project.launchQuantisation, project);
  // Every audio and MIDI track has a slot per scene, in scene order.
  const auto index = static_cast<std::size_t>(
      std::ranges::find(project.scenes, scene, &model::Scene::id) -
      project.scenes.begin());
  std::vector<internal::SessionControl::Post> posts;
  posts.reserve(project.tracks.size());
  for (const model::Track &track : project.tracks) {
    const model::Slot &slot = track.slots.at(index);
    posts.push_back(slot.clip.has_value()
                        ? impl_->request(track.id, internal::LaneAction::Launch,
                                         slot.clip->id, grid)
                        : impl_->request(track.id, internal::LaneAction::Stop,
                                         model::ClipId(), grid));
  }
  impl_->session.post(posts);
}

void Engine::stopTrack(const model::Project &project, model::TrackId track) {
  requireMessageThread("Engine::stopTrack");
  const std::array posts{
      impl_->request(clipTrack(project, track).id, internal::LaneAction::Stop,
                     model::ClipId(),
                     gridTicks(project.launchQuantisation, project)),
  };
  impl_->session.post(posts);
  impl_->recordNext.erase(track);
}

void Engine::stopAllClips(const model::Project &project) {
  requireMessageThread("Engine::stopAllClips");
  impl_->recordNext.clear();
  const std::int64_t grid = gridTicks(project.launchQuantisation, project);
  std::vector<internal::SessionControl::Post> posts;
  posts.reserve(project.tracks.size());
  for (const model::Track &track : project.tracks) {
    posts.push_back(impl_->request(track.id, internal::LaneAction::Stop,
                                   model::ClipId(), grid));
  }
  impl_->session.post(posts);
}

void Engine::backToArrangement(const model::Project &project,
                               std::optional<model::TrackId> track) {
  requireMessageThread("Engine::backToArrangement");
  if (track) {
    std::ignore = clipTrack(project, *track);
  }
  std::vector<internal::SessionControl::Post> posts;
  for (const model::Track &each : project.tracks) {
    if (!track || each.id == *track) {
      impl_->recordNext.erase(each.id);
      posts.push_back(impl_->request(each.id,
                                     internal::LaneAction::BackToArrangement,
                                     model::ClipId(), 1));
    }
  }
  impl_->session.post(posts);
}

void Engine::recordSlot(const model::Project &project, model::SlotId slot) {
  requireMessageThread("Engine::recordSlot");
  const model::SlotLocation found = model::findSlot(project, slot);
  if (found.slot == nullptr) {
    // Only audio and MIDI tracks have slots.
    throw std::invalid_argument(
        "Engine::recordSlot needs a slot of an audio or MIDI track");
  }
  if (found.slot->clip.has_value()) {
    throw std::invalid_argument("Engine::recordSlot needs an empty slot");
  }
  if (!found.track->mixer.armed) {
    throw std::invalid_argument("Engine::recordSlot needs an armed track");
  }
  auto post = impl_->request(found.track->id, internal::LaneAction::Record,
                             model::ClipId(),
                             gridTicks(project.launchQuantisation, project));
  post.intent.slot = slot;
  impl_->session.post(std::span(&post, 1));
  if (post.intent.forNextStart) {
    impl_->recordNext.insert(found.track->id);
  }
}

void Engine::setArrangementRecord(bool on) {
  requireMessageThread("Engine::setArrangementRecord");
  impl_->live.setArrangementRecord(on);
}

bool Engine::arrangementRecord() const {
  return impl_->live.arrangementRecordSet();
}

void Engine::setMetronome(bool on) {
  requireMessageThread("Engine::setMetronome");
  impl_->metronomeOn = on;
  impl_->publishClicks();
}

bool Engine::metronome() const { return impl_->metronomeOn; }

void Engine::setCountIn(CountIn countIn) {
  requireMessageThread("Engine::setCountIn");
  impl_->countInSetting = countIn;
}

CountIn Engine::countIn() const { return impl_->countInSetting; }

void Engine::setRecordLatencyCorrection(std::int64_t frames) {
  requireMessageThread("Engine::setRecordLatencyCorrection");
  impl_->latencyCorrection = frames;
  impl_->publishLatency();
}

RecordLatency Engine::recordLatency() const { return impl_->live.latency(); }

void Engine::setRecordingFolder(const std::filesystem::path &folder) {
  requireMessageThread("Engine::setRecordingFolder");
  impl_->writer.setFolder(folder);
}

std::vector<RecordedTake> Engine::takeRecordings() {
  requireMessageThread("Engine::takeRecordings");
  std::vector<RecordedTake> takes = impl_->writer.finished();
  // A slot that waits for a take that holds nothing stops waiting.
  std::vector<internal::SessionControl::Post> abandoned;
  for (const RecordedTake &take : takes) {
    const auto *audio = std::get_if<RecordedAudio>(&take.content);
    // A take that plays on arrival is a slot's.
    if (take.playsOnArrival && audio != nullptr && audio->frames == 0) {
      auto post = impl_->request(take.track, internal::LaneAction::Abandon,
                                 model::ClipId(), 1);
      post.intent.slot = take.slot.value_or(model::SlotId());
      abandoned.push_back(post);
    }
  }
  impl_->session.post(abandoned);
  return takes;
}

void Engine::flushRecordings() {
  requireMessageThread("Engine::flushRecordings");
  impl_->writer.drain();
}

std::uint64_t Engine::sessionRequests() const {
  return impl_->session.latestSerial();
}

std::vector<TrackSession> Engine::sessionState() const {
  std::vector<TrackSession> tracks;
  if (!impl_->projection.isBuilt()) {
    return tracks;
  }
  for (const auto &[id, entry] : impl_->projection.tracks()) {
    // The scheduler is the sequencer's on a MIDI track and the cue
    // plugin's on an audio track; a return track has none.
    const internal::LaneDriver *driver = nullptr;
    if (entry.sequencer != nullptr) {
      driver = &entry.sequencer->lane();
    } else if (entry.cues != nullptr) {
      driver = &entry.cues->lane();
    } else {
      continue;
    }
    const internal::LaneState lane = driver->state();
    TrackSession track{
        .track = id,
        .suspended = lane.suspended,
        .playing = lane.playing,
        .launchedAt = {lane.launchTick},
        .queuedLaunch = std::nullopt,
        .queuedStop = lane.queued == internal::LaneState::Queued::Stop,
        .boundary = std::nullopt,
        .remembered = lane.remembered,
        .recordQueued = lane.recordNext,
        .recordingSlot = lane.recordingSlot,
        .recordingArrangement = lane.recordingArrangement,
        .recordingSince = {lane.recordingSince},
        .recordEnding = lane.queued == internal::LaneState::Queued::EndRecord,
        .awaiting = lane.awaiting,
        .request = lane.seen,
    };
    if (lane.queued == internal::LaneState::Queued::Launch) {
      track.queuedLaunch = lane.queuedClip;
    }
    if (lane.queued == internal::LaneState::Queued::Record) {
      track.recordQueued = lane.queuedSlot;
    }
    if (lane.boundaryTick) {
      track.boundary = model::TickPosition{*lane.boundaryTick};
    }
    tracks.push_back(track);
  }
  return tracks;
}

void Engine::setAutomationSuspended(
    const std::vector<model::EnvelopeId> &envelopes) {
  requireMessageThread("Engine::setAutomationSuspended");
  impl_->projection.setSuspended({envelopes.begin(), envelopes.end()});
}

void Engine::setAutomationHeld(const std::vector<HeldEnvelope> &envelopes) {
  requireMessageThread("Engine::setAutomationHeld");
  impl_->projection.setHeld(envelopes);
}

void Engine::setPluginCatalog(const PluginCatalog &catalog) {
  requireMessageThread("Engine::setPluginCatalog");
  impl_->plugins.setCatalog(catalog);
  if (impl_->projection.isBuilt() && impl_->projection.rebind()) {
    impl_->syncAfterEdit();
  }
}

void Engine::setStateLoader(StateLoader loader) {
  requireMessageThread("Engine::setStateLoader");
  impl_->builtIns.setStateLoader(loader);
  impl_->plugins.setStateLoader(std::move(loader));
}

std::vector<DeviceProblem> Engine::deviceProblems() const {
  requireMessageThread("Engine::deviceProblems");
  std::vector<DeviceProblem> problems;
  for (const auto &[id, entry] : impl_->projection.devices()) {
    if (entry.binding == nullptr) {
      problems.push_back({
          .device = id,
          .kind = DeviceProblemKind::Missing,
          .plugin = entry.stored.plugin,
          .message = {},
      });
    } else if (auto problem = impl_->plugins.problem(id)) {
      problems.push_back(std::move(*problem));
    } else if (auto builtIn = impl_->builtIns.problem(id)) {
      problems.push_back(std::move(*builtIn));
    }
  }
  return problems;
}

std::optional<std::string> Engine::pullDeviceState(model::DeviceId device) {
  requireMessageThread("Engine::pullDeviceState");
  return impl_->plugins.pullState(device);
}

std::vector<DeviceStateChange> Engine::devicesWithChangedState() const {
  requireMessageThread("Engine::devicesWithChangedState");
  return impl_->plugins.changedStates();
}

std::vector<model::DeviceId> Engine::devicesMovedByAutomation() const {
  requireMessageThread("Engine::devicesMovedByAutomation");
  return impl_->plugins.movedByAutomation();
}

std::vector<TouchedParameter> Engine::takeTouchedParameters() {
  requireMessageThread("Engine::takeTouchedParameters");
  return impl_->plugins.takeTouched();
}

std::vector<DeviceParameter>
Engine::deviceParameters(model::DeviceId device) const {
  requireMessageThread("Engine::deviceParameters");
  return impl_->builtIns.plugin(device) != nullptr
             ? impl_->builtIns.parameters(device)
             : impl_->plugins.parameters(device);
}

std::optional<double> Engine::parameterFromText(model::DeviceId device,
                                                const std::string &parameter,
                                                const std::string &text) const {
  requireMessageThread("Engine::parameterFromText");
  return impl_->builtIns.plugin(device) != nullptr
             ? impl_->builtIns.parameterFromText(device, parameter, text)
             : impl_->plugins.parameterFromText(device, parameter, text);
}

bool Engine::deviceHasEditor(model::DeviceId device) const {
  requireMessageThread("Engine::deviceHasEditor");
  return impl_->plugins.hasEditor(device);
}

std::expected<void, std::string> Engine::openEditor(model::DeviceId device,
                                                    const std::string &title) {
  requireMessageThread("Engine::openEditor");
  return impl_->plugins.openEditor(device, title);
}

void Engine::closeEditor(model::DeviceId device) {
  requireMessageThread("Engine::closeEditor");
  impl_->plugins.closeEditor(device);
}

void Engine::closeAllEditors() {
  requireMessageThread("Engine::closeAllEditors");
  impl_->plugins.closeAllEditors();
}

bool Engine::isEditorOpen(model::DeviceId device) const {
  requireMessageThread("Engine::isEditorOpen");
  return impl_->plugins.isEditorOpen(device);
}

namespace internal {

tracktion::Engine &TracktionAccess::engine(Engine &engine) {
  return engine.impl_->engine;
}

tracktion::Edit &TracktionAccess::edit(Engine &engine) {
  return *engine.impl_->edit;
}

DeviceRegistry &TracktionAccess::devices(Engine &engine) {
  return engine.impl_->devices;
}

BuiltInDevices &TracktionAccess::builtInDevices(Engine &engine) {
  return engine.impl_->builtIns;
}

HostedPlugins &TracktionAccess::hostedPlugins(Engine &engine) {
  return engine.impl_->plugins;
}

const Projection &TracktionAccess::projection(Engine &engine) {
  return engine.impl_->projection;
}

void TracktionAccess::setSystemDeviceSource(Engine &engine,
                                            SystemDeviceSource source) {
  engine.impl_->closeSystem();
  engine.impl_->source = std::move(source);
  engine.impl_->sourceChosen = true;
}

juce::AudioIODeviceType *TracktionAccess::systemDeviceType(Engine &engine) {
  return engine.impl_->systemSource().type.get();
}

BlockRunner &TracktionAccess::blockRunner(Engine &engine) {
  return engine.impl_->runner;
}

} // namespace internal

} // namespace lina::engine
