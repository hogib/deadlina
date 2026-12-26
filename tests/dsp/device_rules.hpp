// SPDX-License-Identifier: GPL-3.0-or-later
//
// The rules every device follows (docs/design/17-built-in-devices.md), as
// far as a device can be held to them without knowing what it does. Each
// function plays the device and says what breaks the rule; an empty string
// means that it is kept.
//
// Tolerances and measures:
//   - Repeated runs: none, the output is the same bit for bit.
//   - Blocks: 100 dB below full scale. What follows the transport is told
//     its position per block, and that is rounded.
//   - Sample rates: the level of the sound within 0.1 dB of that at 48 kHz.
//     The level of noise is not that sure over a short time, so chance is
//     allowed for: `chance` standard errors of the two measurements
//     (measuredLevel()), which are next to nothing for a tone. A phase or a
//     sequence that is random has to come from the stored seed, and be the
//     same at every rate.
//   - Clicks: addedClickDb() at most addedClickLimitDb (device_testing.hpp),
//     against the same performance without the change.
//   - The end of a tail, or of the sound after a panic: 80 dB below full
//     scale.
#ifndef LINA_TESTS_DSP_DEVICE_RULES_HPP
#define LINA_TESTS_DSP_DEVICE_RULES_HPP

#include "lina/dsp/device.hpp"

#include <string>
#include <vector>

namespace lina::dsp::testing {

inline constexpr unsigned firstSeed = 20'261'224;
inline constexpr double rateToleranceDb = 0.1;
inline constexpr double chance = 5.0;

/// States a device can read, the empty one first. A device that has content
/// made from state is listed here with others that sound different, the
/// brightest last.
std::vector<std::string> exampleStates(const DeviceType &type);

std::string breaksSilence(const DeviceType &type);
/// Whatever the input is.
std::string breaksOnInput(const DeviceType &type);
/// Whatever the settings are.
std::string breaksOnSettings(const DeviceType &type);
std::string dependsOnBlocks(const DeviceType &type);
std::string dependsOnThePast(const DeviceType &type);
std::string dependsOnSampleRate(const DeviceType &type);
std::string clicksOnParameters(const DeviceType &type);
/// With other state, and with other values of what shapes content.
std::string clicksOnContent(const DeviceType &type);
/// And whether a bypassed device leaves its delay in place.
std::string clicksOnBypass(const DeviceType &type);
std::string soundsPastItsTail(const DeviceType &type);
/// Instruments.
std::string soundsPastPanic(const DeviceType &type);
/// Instruments: of controllers that moved while the device was bypassed.
std::string forgetsControllers(const DeviceType &type);
/// Nothing where allocations are not counted (countsAllocations()).
std::string allocates(const DeviceType &type);

} // namespace lina::dsp::testing

#endif // LINA_TESTS_DSP_DEVICE_RULES_HPP
