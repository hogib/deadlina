// SPDX-License-Identifier: GPL-3.0-or-later
//
// What happens to a device within a block, each on its own frame: parameter
// changes for every device, and what is played for an instrument.
#ifndef LINA_DSP_EVENT_HPP
#define LINA_DSP_EVENT_HPP

#include <cstddef>
#include <cstdint>
#include <variant>

namespace lina::dsp {

/// A parameter moves to a normalised value (parameter.hpp). The device gets
/// there without a click; how fast is its own business.
struct ParameterChange {
  /// Its place in DeviceDescription::parameters.
  std::size_t parameter{0};
  double value{0.0};

  friend bool operator==(const ParameterChange &,
                         const ParameterChange &) = default;
};

/// The `id` of a note whose host has no names for notes.
inline constexpr std::int32_t noNoteId = -1;

// Pitches are MIDI note numbers, 0 to 127; velocities, pressures and
// controller values run from 0 to 1; channels from 0 to `channels` - 1.
//
// NoteOff and KeyPressure mean the sounding notes of their channel and pitch
// and, when they carry an id, only the one that started with it
// (sameNote()).
inline constexpr std::size_t channels = 16;

struct NoteOn {
  std::uint8_t pitch{0};
  float velocity{0.0F};
  std::uint8_t channel{0};
  /// The host's name for this one note, or `noNoteId`.
  std::int32_t id{noNoteId};

  friend bool operator==(const NoteOn &, const NoteOn &) = default;
};

struct NoteOff {
  std::uint8_t pitch{0};
  float velocity{0.0F};
  std::uint8_t channel{0};
  std::int32_t id{noNoteId};

  friend bool operator==(const NoteOff &, const NoteOff &) = default;
};

struct KeyPressure {
  std::uint8_t pitch{0};
  float value{0.0F};
  std::uint8_t channel{0};
  std::int32_t id{noNoteId};

  friend bool operator==(const KeyPressure &, const KeyPressure &) = default;
};

/// Whether a NoteOff or KeyPressure means the note that `started`.
template <class Later>
[[nodiscard]] bool sameNote(const Later &later, const NoteOn &started)
    [[clang::nonblocking]] {
  return later.pitch == started.pitch && later.channel == started.channel &&
         (later.id == noNoteId || later.id == started.id);
}

struct ChannelPressure {
  float value{0.0F};
  std::uint8_t channel{0};

  friend bool operator==(const ChannelPressure &,
                         const ChannelPressure &) = default;
};

/// The pitch wheel, from -1 through 0 at rest to 1.
struct PitchBend {
  float value{0.0F};
  std::uint8_t channel{0};

  friend bool operator==(const PitchBend &, const PitchBend &) = default;
};

struct ControllerChange {
  /// The MIDI controller number, 0 to 127.
  std::uint8_t controller{0};
  float value{0.0F};
  std::uint8_t channel{0};

  friend bool operator==(const ControllerChange &,
                         const ControllerChange &) = default;
};

/// Every key is let go, on every channel, as when playback jumps: notes end
/// as they do after a NoteOff, with their release.
struct AllNotesOff {
  friend bool operator==(const AllNotesOff &, const AllNotesOff &) = default;
};

/// Panic: the device falls silent within `soundOffSeconds`, on every channel,
/// whatever its releases and tails are.
struct AllSoundOff {
  friend bool operator==(const AllSoundOff &, const AllSoundOff &) = default;
};
inline constexpr double soundOffSeconds = 0.010;

using EventBody =
    std::variant<ParameterChange, NoteOn, NoteOff, KeyPressure, ChannelPressure,
                 PitchBend, ControllerChange, AllNotesOff, AllSoundOff>;

struct Event {
  /// Counted from the first frame of the block; the event takes effect with
  /// that frame.
  std::size_t frame{0};
  EventBody body;

  friend bool operator==(const Event &, const Event &) = default;
};

} // namespace lina::dsp

#endif // LINA_DSP_EVENT_HPP
