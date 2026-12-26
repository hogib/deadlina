// SPDX-License-Identifier: GPL-3.0-or-later
//
// Runs one device for a host. Everything the devices have in common is here,
// once: the engine's built-in devices run through it, and so will the
// standalone plugins, so that both sound the same (docs/design/17, "How the
// suite is delivered", 2 and 3).
//
//   - It collects a block's events, given in any order, and hands them to
//     the processor by frame.
//   - It cuts blocks longer than the processor was prepared for.
//   - It keeps denormal numbers out, takes invalid samples of the input for
//     silence and holds the others within `maxSample`. Should a processor
//     give an invalid sample all the same, that stretch is silent and the
//     processor is reset (faults() counts).
//   - It bypasses the device without a click: a crossfade between the
//     device and its input, which is delayed by as much as the device
//     delays, so that the total delay never changes. A bypassed device costs
//     next to nothing; it is reset when it comes back. Without a delay the
//     input then passes bit for bit.
//   - It keeps time for changes of content (ContentChange).
//   - It remembers where the parameters, wheels, pressures and controllers
//     stand, whether the device hears of them or is bypassed, and starts the
//     processor from there after every reset. Notes are not remembered: those
//     that sound when the device is bypassed, or faults, end there and do not
//     start again, and neither do those that begin while it is bypassed. It
//     plays the next note that starts.
//
// Made on the main thread, which is where it allocates; everything else is
// for the audio thread.
#ifndef LINA_DSP_DEVICE_RUNNER_HPP
#define LINA_DSP_DEVICE_RUNNER_HPP

#include "lina/dsp/device.hpp"
#include "lina/dsp/linear_ramp.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace lina::dsp {

/// The largest sample a processor is given: 120 dB above full scale.
inline constexpr float maxSample = 1e6F;

class DeviceRunner {
public:
  struct Setup {
    double sampleRate{48'000.0};
    /// The longest block a processor is asked for at once.
    std::size_t maxFrames{512};
    /// How many events of one process() call are kept.
    std::size_t maxEvents{4'096};
    /// Normalised, one per parameter: where the device starts, without a
    /// ramp. So does a change on the very frame it starts on.
    // Often left out, which GCC warns of without an initialiser.
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::span<const double> values{};
  };

  DeviceRunner(const DeviceType &type, const Setup &setup);

  /// For the next process() call; `event.frame` counts from its first
  /// frame, and one behind its end takes effect on its last. Events of one
  /// frame keep the order they are given in. False, and the event is
  /// dropped, when there is no room for it, it names no parameter of the
  /// device, or no channel, pitch or controller of MIDI, or its value is not
  /// a number.
  bool add(const Event &event) [[clang::nonblocking]];

  /// How many more events add() takes before the next process().
  [[nodiscard]] std::size_t room() const [[clang::nonblocking]] {
    return queue_.size() - queued_;
  }

  struct Block {
    /// Input and output, both sides of the same length.
    std::span<float> left;
    std::span<float> right;
    Transport transport{};
    /// Other content than before starts a change, unless one is under way:
    /// then it waits for the end of that.
    const Content *content{nullptr};
    /// The first block starts at once with what this says; later on it fades.
    bool bypassed{false};
  };
  /// An empty block does nothing: its content is not taken either, and the
  /// one before it stays where it is until a block with frames.
  void process(const Block &block) [[clang::nonblocking]];

  /// While true, the content before the last change is still played from and
  /// stays where it is, as the content of the last block with frames always
  /// does.
  [[nodiscard]] bool changingContent() const [[clang::nonblocking]] {
    return previous_ != nullptr;
  }

  [[nodiscard]] std::size_t latencyFrames() const { return latency_; }
  /// How many stretches were silenced because the processor gave an invalid
  /// sample.
  [[nodiscard]] std::uint64_t faults() const [[clang::nonblocking]] {
    return faults_;
  }

private:
  struct Queued {
    Event event;
    std::size_t order{0};
  };
  struct Sides {
    std::vector<float> left;
    std::vector<float> right;
  };

  /// The events of the `frames` frames from `from` on, counted from there.
  std::span<const Event> eventsOf(std::size_t from, std::size_t frames)
      [[clang::nonblocking]];
  void run(const Block &piece, std::span<const Event> events)
      [[clang::nonblocking]];
  /// The processor on its own, guarded.
  void runProcessor(const Block &piece, std::span<const Event> events)
      [[clang::nonblocking]];
  /// Remembers where `events` leave the parameters and controllers.
  void note(std::span<const Event> events) [[clang::nonblocking]];
  void remember(const Event &event, std::size_t channel, std::size_t control)
      [[clang::nonblocking]];
  /// What a "reset all controllers" puts back to rest.
  void forgetControllers(std::size_t channel) [[clang::nonblocking]];
  void reset() [[clang::nonblocking]];
  /// Goes over to `offered`, at once or as a change.
  void takeContent(const Content *offered) [[clang::nonblocking]];
  /// Replaces both sides by what they were `latency_` frames ago.
  void delay(std::span<float> left, std::span<float> right)
      [[clang::nonblocking]];

  std::unique_ptr<Processor> processor_;
  double sampleRate_;
  std::size_t maxFrames_;
  std::size_t latency_;
  std::vector<double> values_;
  /// The controllers that have moved, each with its last event, and where in
  /// there the event of a control of a channel is, plus one; 0 for none.
  /// Controls are the 128 controllers, then the two below.
  static constexpr std::size_t bend = 128;
  static constexpr std::size_t pressure = 129;
  static constexpr std::size_t controls = 130;
  std::vector<Event> controllers_;
  std::size_t moved_{0};
  std::array<std::uint16_t, channels * controls> places_{};
  /// What is played from, what was before while that is changing, and how
  /// far the change has come.
  const Content *content_{nullptr};
  const Content *previous_{nullptr};
  std::size_t changeFrames_;
  std::size_t changed_{0};
  /// Room for the events of a call, how many there are, how many of them
  /// were handed on, and the ones of a piece.
  std::vector<Queued> queue_;
  std::size_t queued_{0};
  std::size_t taken_{0};
  std::vector<Event> piece_;
  /// The input of a piece, delayed: what a bypassed device plays.
  Sides dry_;
  /// The last `latency_` frames of the input, as a ring.
  Sides past_;
  std::size_t pastAt_{0};
  /// 1 while the device is heard, 0 while its input is.
  LinearRamp wet_;
  /// The processor stands still: not started yet, or bypassed and faded out.
  bool idle_{true};
  /// Frames until a processor that came back gives its first output.
  std::size_t warmUp_{0};
  std::uint64_t faults_{0};
};

} // namespace lina::dsp

#endif // LINA_DSP_DEVICE_RUNNER_HPP
