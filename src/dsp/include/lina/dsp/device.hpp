// SPDX-License-Identifier: GPL-3.0-or-later
//
// What one of LINA's own devices is (docs/design/17-built-in-devices.md):
//
//   DeviceType   one per kind of device, stateless: its description, and how
//                its parts are made. Main thread or a worker.
//   Processor    one per running device: its sound. Audio thread, but for
//                prepare().
//   Content      what a device plays from besides its parameters (tables,
//                samples, routings): made from the device's stored state off
//                the audio thread, and immutable from then on.
//
// A host does not call a Processor itself: DeviceRunner (device_runner.hpp)
// does, and adds what every device has in common.
#ifndef LINA_DSP_DEVICE_HPP
#define LINA_DSP_DEVICE_HPP

#include "lina/dsp/event.hpp"
#include "lina/dsp/parameter.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace lina::dsp {

enum class DeviceKind : std::uint8_t {
  /// Turns notes into sound; its input is silence.
  Instrument,
  AudioEffect,
};

struct DeviceDescription {
  /// Stable, and never shown: what documents refer to. It does not follow
  /// the name, which can change.
  std::string_view id;
  /// For people.
  std::string_view name;
  DeviceKind kind{DeviceKind::AudioEffect};
  /// Goes up with every release that adds parameters or choices or changes
  /// the stored state. For people: a document has the version its device was
  /// added with, which says nothing of what was set since. What is stored
  /// decides whether this version can play it (docs/design/17, "Rules every
  /// device follows", 2).
  int version{1};
  /// In the order they are shown. New ones go at the end or in between; one
  /// that was released never goes away. A document need not store what is at
  /// its default, so a new parameter's default leaves the device as it
  /// sounded before there was one.
  std::span<const ParameterInfo> parameters;
  /// DeviceType::makeContent() looks at the sample rate, so content is made
  /// anew when that changes.
  bool contentFollowsSampleRate{false};

  /// The place of a parameter in `parameters`.
  [[nodiscard]] std::optional<std::size_t>
  indexOf(std::string_view parameter) const;
};

class Content {
public:
  Content() = default;
  virtual ~Content() = default;

  Content(const Content &) = delete;
  Content &operator=(const Content &) = delete;
  Content(Content &&) = delete;
  Content &operator=(Content &&) = delete;
};

/// A change of content that is under way. The device goes over from what it
/// played from to ProcessBlock::content in a straight line, so that a sound
/// that is being held does not click: on every frame it mixes the two, the
/// new one by newShare(). The change starts with the first frame of a block
/// and takes `contentFadeSeconds`; DeviceRunner keeps time, keeps both
/// contents in place meanwhile and holds back a further change until it is
/// over.
struct ContentChange {
  /// What the device played from before; null while nothing changes, and then
  /// the rest means nothing.
  const Content *previous{nullptr};
  /// The frames of the change that lie before the block, of `frames`. No
  /// block reaches beyond the end of the change.
  std::size_t done{0};
  std::size_t frames{1};

  /// How much of ProcessBlock::content is heard on a frame of the block: up
  /// to 1 on the last frame of the change, and 1 while nothing changes.
  [[nodiscard]] double newShare(std::size_t frame) const
      [[clang::nonblocking]] {
    return previous == nullptr ? 1.0
                               : static_cast<double>(done + frame + 1) /
                                     static_cast<double>(frames);
  }
};
/// docs/design/18, "LFOs and smoothing", 2: discrete changes.
inline constexpr double contentFadeSeconds = 0.005;

/// Where the block lies in the music, for what follows the tempo.
struct Transport {
  bool playing{false};
  double beatsPerMinute{120.0};
  /// Where in the arrangement the first frame of the block's *output* is
  /// heard, in quarter notes from its start. A device that delays gets the
  /// input that belongs there `latencyFrames()` earlier: the first frame of
  /// the block's input is that much further on, and the position is negative
  /// while the output is what comes before the start.
  double position{0.0};

  friend bool operator==(const Transport &, const Transport &) = default;
};

/// One block of a processor's work.
struct ProcessBlock {
  /// The input, to be replaced by the output. Both sides have the same
  /// length, from 1 to the longest prepared for. The input holds no invalid
  /// value and none above `maxSample`.
  std::span<float> left;
  std::span<float> right;
  /// By frame, all within the block; those of one frame in the order they
  /// were given.
  std::span<const Event> events;
  Transport transport{};
  /// What DeviceType::makeContent() made, or null for a device that has
  /// none. It can be another object at the next block, and then `change` says
  /// so. Both are valid during the call only.
  const Content *content{nullptr};
  ContentChange change;
};

/// Where a processor starts from. All of it is in place at once, without a
/// ramp.
struct Start {
  /// Normalised, one per parameter.
  std::span<const double> values;
  /// What the first block will play from.
  const Content *content{nullptr};
  /// How the wheels, pressures and controllers of an instrument stand:
  /// PitchBend, ChannelPressure and ControllerChange events, at most one for
  /// each of them and channel. One that is not among them is at rest.
  std::span<const Event> controllers;
};

/// What content is made from.
struct ContentRequest {
  /// The state a document stores for the device; empty for none.
  std::string_view state;
  /// The document's parameter values, normalised, one per parameter. Only
  /// those with ParameterInfo::shapesContent may matter to the content.
  std::span<const double> values;
  double sampleRate{48'000.0};
  /// What was made last, or null, so that parts that have not changed can be
  /// shared with it, or all of it given back.
  std::shared_ptr<const Content> previous;
};

class Processor {
public:
  Processor() = default;
  virtual ~Processor() = default;

  Processor(const Processor &) = delete;
  Processor &operator=(const Processor &) = delete;
  Processor(Processor &&) = delete;
  Processor &operator=(Processor &&) = delete;

  /// Called once, before anything else, not on the audio thread: the place
  /// to allocate.
  virtual void prepare(double sampleRate, std::size_t maxFrames) = 0;

  /// Forgets everything heard so far, held notes included, as if the device
  /// had just been made. Called before the first block, and on the audio
  /// thread after a bypass or a fault: a long buffer is better marked empty
  /// here than cleared.
  virtual void reset(const Start &start) [[clang::nonblocking]] = 0;

  /// The output does not depend on how the input is cut into blocks, but for
  /// rounding.
  virtual void process(const ProcessBlock &block) [[clang::nonblocking]] = 0;
};

class DeviceType {
public:
  DeviceType() = default;
  virtual ~DeviceType() = default;

  DeviceType(const DeviceType &) = delete;
  DeviceType &operator=(const DeviceType &) = delete;
  DeviceType(DeviceType &&) = delete;
  DeviceType &operator=(DeviceType &&) = delete;

  [[nodiscard]] virtual const DeviceDescription &description() const = 0;

  [[nodiscard]] virtual std::unique_ptr<Processor> makeProcessor() const = 0;

  /// By how many frames the output lags behind the input. It depends on the
  /// sample rate alone: a device whose delay would vary with its settings
  /// reports the longest one and always keeps to it.
  [[nodiscard]] virtual std::size_t
  latencyFrames([[maybe_unused]] double sampleRate) const {
    return 0;
  }

  /// For how long, at most, the device sounds on after its input or its last
  /// note has ended.
  [[nodiscard]] virtual double tailSeconds() const { return 0.0; }

  /// What the device plays from, or why the state cannot be read: it is
  /// damaged or of a later version. Asked for again when the state, a
  /// parameter that shapes content or the sample rate changes. On any thread
  /// but the audio thread, and it may take its time. A device that plays from
  /// content always gives some: there is no fade from or to null.
  [[nodiscard]] virtual std::expected<std::shared_ptr<const Content>,
                                      std::string>
  makeContent(const ContentRequest &request) const {
    if (!request.state.empty()) {
      return std::unexpected("the device keeps no state but its parameters");
    }
    return nullptr;
  }
};

} // namespace lina::dsp

#endif // LINA_DSP_DEVICE_HPP
