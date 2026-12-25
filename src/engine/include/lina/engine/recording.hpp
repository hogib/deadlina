// SPDX-License-Identifier: GPL-3.0-or-later
//
// What goes into the engine live, and what it records
// (docs/design/04, "Metronome"; 05, "Recording into slots"; 06, "Recording
// into the arrangement"; 08, "Recording"; 09, "Inputs, outputs and
// monitoring"; 11, "Audio", rule 6).
//
// Recording is engine state until it is finished: a finished take is handed
// to the caller (Engine::takeRecordings()), which puts it into the document
// by command. Nothing recorded enters the document by itself.
#ifndef LINA_ENGINE_RECORDING_HPP
#define LINA_ENGINE_RECORDING_HPP

#include "lina/model/clip.hpp"
#include "lina/model/ids.hpp"
#include "lina/model/time.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace lina::engine {

/// One MIDI message from an input device, as the manual device is given it.
struct MidiInputMessage {
  /// The frame of the process() call it arrives on, counted from the first.
  std::int64_t frame = 0;
  /// The device, by the name the system reports for it (what a track's
  /// model::MidiDeviceInput names).
  std::string device;
  /// A channel message: status, then one or two data bytes (a second one
  /// that the status does not use is ignored).
  std::array<std::uint8_t, 3> bytes{};

  friend bool operator==(const MidiInputMessage &,
                         const MidiInputMessage &) = default;
};

/// What arrives at the manual device's inputs during one process() call.
struct ManualInput {
  /// One list of samples per input channel of the device, each as long as
  /// the call; fewer lists than channels are silence on the rest.
  std::vector<std::vector<float>> channels;
  /// Sorted by frame.
  std::vector<MidiInputMessage> midi;
};

/// How the manual device is set up besides its stream format.
struct ManualDeviceOptions {
  /// Audio input channels, counted as a track's model::AudioInput counts
  /// them.
  int inputChannels = 0;
  /// The delays the device reports, in frames, as a sound device's driver
  /// would (Engine::recordLatency()).
  std::int64_t inputLatency = 0;
  std::int64_t outputLatency = 0;
};

/// How long the count-in before recording lasts (doc 04, "Metronome").
enum class CountIn : std::uint8_t { None, Bar1, Bar2, Bar4 };

/// The delays a recording is placed by, in frames of the open device.
struct RecordLatency {
  /// Audio: from a frame leaving the engine, through the musician, to the
  /// same moment arriving at an input: the device's output and input delays,
  /// the delay being compensated (Engine::compensatedDelay()), by which all
  /// that is heard leaves the engine late, and the correction.
  std::int64_t audio = 0;
  /// MIDI: the output delay and the delay being compensated; the correction is
  /// for audio only. A MIDI message's own delay is not known.
  std::int64_t midi = 0;
};

/// A recorded audio file, complete, in the recording folder.
struct RecordedAudio {
  std::filesystem::path file;
  std::int64_t frames = 0;
  std::uint32_t sampleRate = 0;
  std::uint32_t channels = 0;
};

/// One finished recording of one track.
struct RecordedTake {
  model::TrackId track;
  /// The slot it was recorded into; empty for the arrangement.
  std::optional<model::SlotId> slot;
  /// Arrangement: where the clip goes. Slot: the boundary recording started
  /// on.
  model::TickPosition start;
  /// At least one tick.
  model::TickDuration length;
  /// A slot take ended by recording the slot again: the slot plays the new
  /// clip from the end of the recording, as soon as it is there
  /// (doc 05, "Recording into slots", rule 3).
  bool playsOnArrival = false;
  /// The audio file, or the notes and controller data played (notes and
  /// controller times count from the start of the take).
  std::variant<RecordedAudio, model::MidiContent> content;
  /// Frames or MIDI messages lost because the disk did not keep up, or the
  /// file could not be written (then `problem` says why); 0 for a take
  /// recorded whole.
  std::uint64_t lost = 0;
  std::string problem;
};

} // namespace lina::engine

#endif // LINA_ENGINE_RECORDING_HPP
