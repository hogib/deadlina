// SPDX-License-Identifier: GPL-3.0-or-later
//
// What reaches the playback graph live: the inputs of each block, and the
// settings of recording that every track shares (docs/design/09, "Inputs,
// outputs and monitoring"; 06, "Recording into the arrangement").
//
// Inputs. The thread that runs the device hands each block's input to the
// LiveControl before the graph runs (BlockRunner): the audio of the device's
// input channels and the MIDI messages that arrived, timed on frames of the
// block, with a count of the device's frames before it that never stops or
// jumps, whether the transport plays or not. LINA's plugins read it while
// they run the block, on whichever thread; the graph's own scheduling orders
// that after the hand-over, and nothing is written again before the next
// block. A plugin that is called more than once for one block (the engine
// splitting it) reads the part of the block it is called for (InputCursor).
//
// Settings. The message thread sets the record switch, the tick a run starts
// on and the delays recordings are placed by; the audio thread reads each as
// one atomic.
//
// A track's own input settings (armed, monitoring, input) are packed into
// one atomic word (TrackInputSettings), so that the audio thread never sees
// half of a change.
#ifndef LINA_ENGINE_INTERNAL_LIVE_CONTROL_HPP
#define LINA_ENGINE_INTERNAL_LIVE_CONTROL_HPP

#include "lina/engine/recording.hpp"
#include "lina/model/track.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lina::engine::internal {

/// One MIDI message of a block, from one input device.
struct LiveMidiEvent {
  /// Frames from the start of the block.
  std::int64_t offset{0};
  /// The device, as the engine numbers the devices it has seen.
  std::uint16_t device{0};
  std::array<std::uint8_t, 3> bytes{};

  friend bool operator==(const LiveMidiEvent &,
                         const LiveMidiEvent &) = default;
};

/// What arrives at the inputs during one block.
struct InputBlock {
  /// Counts the blocks since the device was attached, from 1.
  std::uint64_t number{0};
  /// The device's frames before this block.
  std::int64_t deviceFrame{0};
  std::int64_t frames{0};
  /// One pointer per input channel, each `frames` long.
  std::span<const float *const> audio;
  /// In order of their offsets.
  std::span<const LiveMidiEvent> midi;
};

/// The input settings of one audio or MIDI track, as one word.
struct TrackInputSettings {
  enum class Kind : std::uint8_t { None, Audio, AllMidi, MidiDevice };

  bool armed{false};
  model::Monitoring monitoring{model::Monitoring::Auto};
  Kind kind{Kind::None};
  /// Audio: the first channel, and whether the next one is with it.
  std::uint32_t channel{0};
  bool stereo{false};
  /// MidiDevice: the engine's number for the device.
  std::uint16_t device{0};

  [[nodiscard]] std::uint64_t pack() const [[clang::nonblocking]];
  [[nodiscard]] static TrackInputSettings unpack(std::uint64_t word)
      [[clang::nonblocking]];
  /// True when MIDI from `device` is this track's input.
  [[nodiscard]] bool takesMidiFrom(std::uint16_t source) const
      [[clang::nonblocking]] {
    return kind == Kind::AllMidi ||
           (kind == Kind::MidiDevice && device == source);
  }
};

/// Whether a track hears its input in a block (docs/design/09, "Inputs,
/// outputs and monitoring", rule 5): never with
/// monitoring off, always with it on, and with automatic monitoring while
/// the track is armed, except while a clip sounds on it (`clipSounds`: an
/// arrangement clip under the playhead or a slot clip that plays). MIDI
/// tracks pass false: their live MIDI plays over their clips. A render never
/// hears input.
[[nodiscard]] bool hearsInput(const TrackInputSettings &settings,
                              bool clipSounds, bool rendering)
    [[clang::nonblocking]];

/// Shared by the runner, the projection and the plugins of every track.
class LiveControl {
public:
  /// The most MIDI messages one block takes in; later ones are lost and
  /// counted.
  static constexpr std::size_t maxMidiPerBlock = 1'024;

  // --- Message thread ---

  void setArrangementRecord(bool on) { arrangementRecord_.store(on); }
  [[nodiscard]] bool arrangementRecordSet() const {
    return arrangementRecord_.load();
  }
  /// The tick the next run starts on, before play() starts it.
  void setRunStartTick(std::int64_t tick) { runStartTick_.store(tick); }
  void setLatency(const RecordLatency &latency) {
    audioLatency_.store(latency.audio);
    midiLatency_.store(latency.midi);
  }
  /// While set, blocks are a render: nothing live is heard or recorded.
  void setRendering(bool rendering) { rendering_.store(rendering); }

  // --- The thread that runs the device, before each graph run ---

  /// Set for the blocks of a count-in: the graph runs, so live input is
  /// heard, and every player holds its clips as if stopped.
  void setHeld(bool held) [[clang::nonblocking]] {
    held_.store(held, std::memory_order_relaxed);
  }
  /// The number of the MIDI input device of that name, given the first time
  /// the name is asked for and kept for the life of the engine. Past the
  /// last number, every further name shares it.
  std::uint16_t midiDevice(std::string_view name);

  // --- The thread that runs the device ---

  void setBlock(const InputBlock &block) [[clang::nonblocking]] {
    block_ = block;
  }

  // --- Any thread that runs a plugin in the block ---

  [[nodiscard]] const InputBlock &block() const [[clang::nonblocking]] {
    return block_;
  }
  [[nodiscard]] bool arrangementRecord() const [[clang::nonblocking]] {
    return arrangementRecord_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] std::int64_t runStartTick() const [[clang::nonblocking]] {
    return runStartTick_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] RecordLatency latency() const [[clang::nonblocking]] {
    return {
        .audio = audioLatency_.load(std::memory_order_relaxed),
        .midi = midiLatency_.load(std::memory_order_relaxed),
    };
  }
  [[nodiscard]] bool rendering() const [[clang::nonblocking]] {
    return rendering_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] bool held() const [[clang::nonblocking]] {
    return held_.load(std::memory_order_relaxed);
  }

private:
  /// Message thread only.
  std::map<std::string, std::uint16_t, std::less<>> midiDevices_;
  InputBlock block_;
  std::atomic<bool> arrangementRecord_{false};
  std::atomic<std::int64_t> runStartTick_{0};
  std::atomic<std::int64_t> audioLatency_{0};
  std::atomic<std::int64_t> midiLatency_{0};
  std::atomic<bool> rendering_{false};
  std::atomic<bool> held_{false};
};

/// Which part of the device's block one call of a plugin covers: a plugin
/// the engine calls twice for one block reads its input from where the
/// first call stopped.
class InputCursor {
public:
  /// The frames of `block` that a call of `frames` frames covers, starting
  /// where the last call for the same block ended; at most what is left.
  struct Part {
    std::int64_t offset{0};
    std::int64_t frames{0};
  };
  Part next(const InputBlock &block, std::int64_t frames)
      [[clang::nonblocking]];

private:
  std::uint64_t number_{0};
  std::int64_t used_{0};
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_LIVE_CONTROL_HPP
