// SPDX-License-Identifier: GPL-3.0-or-later
//
// Devices that each break one rule (device_rules.hpp) on purpose, as a
// careless one would, to show that the test of the rule notices.
#ifndef LINA_TESTS_DSP_BROKEN_DEVICES_HPP
#define LINA_TESTS_DSP_BROKEN_DEVICES_HPP

#include "lina/dsp/device.hpp"

#include <cstdint>

namespace lina::dsp::testing {

enum class Breaks : std::uint8_t {
  /// Hums while there is nothing to hear.
  Silence,
  /// Divides by its input.
  Input,
  /// Divides by its gain.
  Settings,
  /// Writes denormal numbers.
  Denormals,
  /// Takes up changes at the start of a block only.
  Blocks,
  /// Keeps its filter over a reset.
  Reset,
  /// A filter with one coefficient for every sample rate.
  SampleRate,
  /// Jumps to a new gain.
  Parameters,
  /// Jumps to new content, a level.
  Content,
  /// Rings for longer than it says.
  Tail,
  /// Allocates while it plays.
  Allocation,
  // Instruments, of one voice with a bright wave.
  /// Lets a note ring out on a panic.
  Panic,
  /// Hears of the pitch wheel only while it plays.
  Controllers,
  /// Jumps to a new level, between the edges of its bright wave.
  BrightParameters,
};

const DeviceType &broken(Breaks rule);

} // namespace lina::dsp::testing

#endif // LINA_TESTS_DSP_BROKEN_DEVICES_HPP
