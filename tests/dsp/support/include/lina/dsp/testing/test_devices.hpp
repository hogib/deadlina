// SPDX-License-Identifier: GPL-3.0-or-later
//
// Devices for tests, which use the parts of the device interface that no
// built-in device needs yet: notes and voices, hundreds of parameters,
// content made from stored state, a delay, a tail and the transport. They
// pass the tests of the rules as the built-in devices do. The last two break
// a rule on purpose, to show that the tests and the runner notice.
#ifndef LINA_DSP_TESTING_TEST_DEVICES_HPP
#define LINA_DSP_TESTING_TEST_DEVICES_HPP

#include "lina/dsp/device.hpp"

#include <cstddef>
#include <span>

namespace lina::dsp::testing {

/// "test-synth": eight voices that read one cycle of a table, with a 5 ms
/// ramp at both ends of a note. Its parameters are "level" (silence to 0 dB),
/// 254 continuous ones, "part-001" to "part-254", whose mean scales the
/// level from a half to one, and "shape", a choice with room for more, which
/// shapes the table: plain, or an octave up. Its state is the levels of the
/// table's harmonics as text ("1 0 0.5"); without one the table is a sine.
/// State that is no list of numbers is not understood. The table has no
/// harmonics that a note at 100 Hz cannot have at the sample rate. The wheels
/// and pressure are heard. A note takes the quietest voice, of those whose
/// key is up if there is one.
const DeviceType &testSynth();
inline constexpr std::size_t testSynthParameters = 256;

/// "test-delay": delays its input by `testDelayFrames`, reports that, and
/// scales it by its one parameter, "gain" (0 to 1).
const DeviceType &testDelay();
inline constexpr std::size_t testDelayFrames = 100;

/// "test-decay": a one-pole low-pass that rings on for `tailSeconds()`,
/// long enough for its state to become denormal unless that is prevented.
const DeviceType &testDecay();

/// "test-transport": writes out where the transport is instead of its
/// input: on the left the position of the block's first frame in quarter
/// notes, on the right the tempo, and silence while it does not play.
const DeviceType &testTransport();

/// The same with a delay of `testDelayFrames`, as it reports.
const DeviceType &testLateTransport();

/// "test-noise": its input times white noise.
const DeviceType &testNoise();

/// The synth, the delay, the decay and the noise, which keep every rule.
/// (What the transport devices write depends on the blocks by design.)
std::span<const DeviceType *const> testDevices();

/// "test-clicker": a gain that jumps.
const DeviceType &testClicker();
/// "test-faulty": passes its input on while its one parameter is below a
/// half, writes what is not a number from 0.9 on, and in between amplifies so
/// much that every sample above one becomes infinite.
const DeviceType &testFaulty();

} // namespace lina::dsp::testing

#endif // LINA_DSP_TESTING_TEST_DEVICES_HPP
