// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_ENGINE_TESTING_FAKE_SOUND_SYSTEM_HPP
#define LINA_ENGINE_TESTING_FAKE_SOUND_SYSTEM_HPP

#include "lina/engine/audio_buffer.hpp"
#include "lina/engine/engine.hpp"

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lina::engine::testing {

/// One output device of a FakeSoundSystem, as a test describes it.
struct FakeDeviceSpec {
  std::string name;
  /// The ALSA PCM id it stands for. "default", "pipewire" and "pulse" are
  /// what the engine may open as the default, in that order.
  std::string id = "hw:0,0";
  std::vector<double> sampleRates{44100.0, 48000.0};
  std::vector<int> blockSizes{256, 512};
  int outputChannels = 2;
  /// An output channel the device hands over as a null pointer.
  std::optional<int> nullChannel = std::nullopt;
  int outputLatency = 0;
  /// Input channels, listed as an input device of the same name, and the
  /// delay it reports for them.
  int inputChannels = 0;
  int inputLatency = 0;
  /// An input channel the device hands over as a null pointer.
  std::optional<int> nullInputChannel = std::nullopt;
  /// When set, open() refuses with this.
  std::optional<std::string> openError = std::nullopt;
  /// Listed, but the type makes no device of it.
  bool vanishes = false;
  /// Not listed at all, though the sound system names it as a default:
  /// JUCE's ALSA type leaves out "default" when it cannot open it.
  bool unlisted = false;
  /// When set, reported in place of what the device was opened with: a
  /// device that does not tell the truth.
  std::optional<double> reportedSampleRate = std::nullopt;
  std::optional<int> reportedBlockSize = std::nullopt;
  /// After this many starts, start() throws std::runtime_error.
  int startsAllowed = std::numeric_limits<int>::max();
  /// When set, stop() runs one callback of this many frames before it
  /// stops calling back, on the thread that stops it: a block that was
  /// still under way when the device was told to stop
  /// (FakeSoundSystem::lastBlockBeforeStop()).
  int blockOnStop = 0;
};

/// A stand-in for the machine's sound system: the device type it makes
/// lists the devices it was given, and the one device that is open and
/// started runs only when the test calls run(), on the calling thread, with
/// buffers of the fake's own. Opens nothing of the machine and reads no
/// clock.
///
/// The test keeps the FakeSoundSystem, the engine owns the device type and
/// the device; they share the fake's state, so either may go first. A block
/// that runs holds a lock that stopping the device waits for, as JUCE's
/// ALSA device does, so run() may be called from another thread than the
/// one that opens and closes the device.
class FakeSoundSystem {
public:
  explicit FakeSoundSystem(std::vector<FakeDeviceSpec> devices);
  ~FakeSoundSystem();

  FakeSoundSystem(const FakeSoundSystem &) = delete;
  FakeSoundSystem &operator=(const FakeSoundSystem &) = delete;
  FakeSoundSystem(FakeSoundSystem &&) = delete;
  FakeSoundSystem &operator=(FakeSoundSystem &&) = delete;

  /// Makes this sound system the engine's, in place of the machine's.
  void install(Engine &engine) const;
  /// Makes the engine find no sound system at all, as a build without ALSA.
  static void installNone(Engine &engine);

  /// The device that is open, with the format it was opened with.
  struct Opened {
    std::string name;
    double sampleRate = 0.0;
    int blockSize = 0;
    /// Whether a callback is attached.
    bool started = false;
    /// The input channels opened.
    int inputs = 0;

    friend bool operator==(const Opened &, const Opened &) = default;
  };
  [[nodiscard]] std::optional<Opened> opened() const;
  /// How many devices the type has made, to be asked or to be opened.
  [[nodiscard]] int devicesMade() const;

  /// Runs the started device for `frames` frames, in callbacks of its block
  /// size and one shorter callback if the count does not divide, and
  /// returns what it played on its first two output channels.
  /// Throws std::logic_error when no device is open and started.
  AudioBuffer run(std::int64_t frames);
  /// run(), with `inputs` at the device's input channels: one list per
  /// channel, each at least `frames` long; channels not given are silence.
  AudioBuffer run(std::int64_t frames,
                  const std::vector<std::vector<float>> &inputs);
  /// One callback of `frames` frames, of any length, and every output
  /// channel it played (a null channel stays empty).
  std::vector<std::vector<float>> runCallback(int frames);

  /// What the callback that a stop ran (FakeDeviceSpec::blockOnStop) played
  /// on its first two output channels; empty before one has run.
  [[nodiscard]] AudioBuffer lastBlockBeforeStop() const;

  /// The started device reports an error, and goes on running.
  void reportError(const std::string &message);
  /// The started device stops calling back, saying so, as a device does
  /// that goes away.
  void stopByItself();

  struct State;

private:
  std::vector<std::vector<float>>
  runCallbackWith(int frames, const std::vector<const float *> &inputs);

  std::shared_ptr<State> state_;
};

} // namespace lina::engine::testing

#endif // LINA_ENGINE_TESTING_FAKE_SOUND_SYSTEM_HPP
