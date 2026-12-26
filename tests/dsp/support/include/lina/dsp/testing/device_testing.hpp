// SPDX-License-Identifier: GPL-3.0-or-later
//
// Playing a device in a test: what goes in, and what came out.
#ifndef LINA_DSP_TESTING_DEVICE_TESTING_HPP
#define LINA_DSP_TESTING_DEVICE_TESTING_HPP

#include "lina/dsp/device.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lina::dsp::testing {

struct Stereo {
  std::vector<float> left;
  std::vector<float> right;

  friend bool operator==(const Stereo &, const Stereo &) = default;
};

/// The device goes over to content made from this.
struct ContentSwap {
  std::size_t frame{0};
  std::string state;
  std::vector<double> values;
};

struct BypassSwitch {
  std::size_t frame{0};
  bool bypassed{false};
};

/// One thing to play through a device made afresh.
struct Performance {
  double sampleRate{48'000.0};
  Stereo input{};
  // Often left out, which GCC warns of without an initialiser.
  // NOLINTBEGIN(readability-redundant-member-init)
  /// On frames of the whole input, in order.
  std::vector<Event> events{};
  /// Normalised; the device's defaults when empty.
  std::vector<double> values{};
  /// The state its content is made from.
  std::string state{};
  /// In order. A block ends where one of either lies, as only a new block
  /// brings them.
  std::vector<ContentSwap> swaps{};
  std::vector<BypassSwitch> switches{};
  // NOLINTEND(readability-redundant-member-init)
  /// Whether the transport runs, from the arrangement's start at 120 beats
  /// per minute.
  bool playing{true};
};

struct Played {
  Stereo output{};
  std::uint64_t faults{0};
};

/// Plays it in blocks of the given lengths, over and over. The processor is
/// prepared for blocks of `maxFrames`.
Played play(const DeviceType &type, const Performance &performance,
            std::span<const std::size_t> blocks, std::size_t maxFrames = 512);
/// In blocks of 512 frames.
Played play(const DeviceType &type, const Performance &performance);

std::vector<double> defaultValues(const DeviceType &type);
/// Any values the device knows, always the same ones for a seed.
std::vector<double> randomValues(const DeviceType &type, unsigned seed);

/// Something for the device to work on for `seconds`: for an effect a sine
/// of `frequency` at half of full scale, a quarter of a cycle apart on the
/// two sides, so that the sides differ; for an instrument one held note near
/// that frequency.
Performance steady(const DeviceType &type, double sampleRate, double seconds,
                   double frequency);
/// Seeded noise on both sides, and for an instrument chords as well.
Performance busy(const DeviceType &type, std::size_t frames, unsigned seed);

/// How much of a click there is in [from, to): the largest second difference
/// of the samples, that is, the sharpest corner of the waveform, against the
/// largest sample, in decibels, over both sides. A jump by the whole
/// amplitude is 0 dB; a straight ramp of n frames is a corner of 1/n; a low
/// tone has next to none.
double clickDb(const Stereo &audio, std::size_t from, std::size_t to);
/// What counts as free of clicks in a low sine: well above the -48 dB of a
/// sign that turns over 10 ms at 48 kHz, and far below any jump that is heard
/// as one.
inline constexpr double clickLimitDb = -40.0;

/// How much of a click a change put into `changed`, whatever the sound is
/// like: how far its corners in [begin, end) stand out from those of the same
/// performance `without` the change and of the one that is `after` it
/// throughout, against the largest sample of the three, in decibels.
///
/// When `changed` ends up the same as `after`, sample for sample, each corner
/// is held against those of its own frame, so that a jump shows between the
/// edges of the brightest wave. When it does not, as after a change of pitch,
/// it is held against one and a half times the sharpest within 10 ms at 48 kHz
/// around it, which takes in a period of 100 Hz; a jump smaller than the
/// sound's own edges then goes unseen.
double addedClickDb(const Stereo &changed, const Stereo &without,
                    const Stereo &after, std::size_t begin, std::size_t end);
/// A straight fade over 5 ms at 48 kHz between two waves with edges as high
/// as they can be makes -30.5 dB, a jump by a tenth of the peak -20 dB.
inline constexpr double addedClickLimitDb = -30.0;

/// The root mean square of both sides over [from, end), in decibels.
double levelDb(const Stereo &audio, std::size_t from);

/// The level of a stretch, and how sure one can be of it: the standard error
/// of the mean of its pieces' levels, all in decibels. Next to nothing for a
/// tone; for noise as much as chance makes of so short a stretch.
struct MeasuredLevel {
  double db{0.0};
  double error{0.0};
};
/// Over as many pieces of three periods of 110 Hz as fit in [from, end).
MeasuredLevel measuredLevel(const Stereo &audio, double sampleRate,
                            std::size_t from);

/// The largest difference between `audio` from `from` on and `other` from
/// `otherFrom` on, as far as both go.
double difference(const Stereo &audio, std::size_t from, const Stereo &other,
                  std::size_t otherFrom);

/// Every sample is a number, finite, and zero or not denormal.
bool wellFormed(const Stereo &audio);

/// The largest sample in [from, end), without its sign.
float peak(const Stereo &audio, std::size_t from = 0);

} // namespace lina::dsp::testing

#endif // LINA_DSP_TESTING_DEVICE_TESTING_HPP
