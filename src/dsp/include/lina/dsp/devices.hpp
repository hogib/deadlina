// SPDX-License-Identifier: GPL-3.0-or-later
//
// LINA's own devices. A device joins the list in devices.cpp, and with that
// the engine, the interface's list and the tests every device has to pass
// (tests/dsp/device_rules_test.cpp).
#ifndef LINA_DSP_DEVICES_HPP
#define LINA_DSP_DEVICES_HPP

#include "lina/dsp/device.hpp"

#include <span>

namespace lina::dsp {

/// In the order they are offered.
[[nodiscard]] std::span<const DeviceType *const> builtInDevices();

/// The gain and stereo tool (docs/design/17, tier 1, 7). In the order of the
/// signal: invert either channel, swap them, width, mono, pan, gain.
///   - Width scales the difference of the channels: 0 % is mono, 100 %
///     changes nothing, 200 % doubles it. Mono is width 0 whatever the width
///     is set to: both sides carry half the sum of the channels.
///   - Pan is the mixer's: a constant-power balance with unity gain at the
///     centre (docs/design/09, "The mixer strip", 2).
///   - Gain runs from silence to +24 dB.
/// It has no delay and no tail, and changes nothing at its defaults.
[[nodiscard]] const DeviceType &gainStereo();

} // namespace lina::dsp

#endif // LINA_DSP_DEVICES_HPP
