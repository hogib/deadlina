// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/dsp/device_runner.hpp"

#include "lina/dsp/denormals.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <ranges>
#include <utility>
#include <variant>

namespace lina::dsp {

namespace {

/// Neither infinite nor not a number. On the bits, which a loop can test
/// for several samples at once.
bool valid(float sample) [[clang::nonblocking]] {
  constexpr std::uint32_t exponent = 0x7F80'0000U;
  return (std::bit_cast<std::uint32_t>(sample) & exponent) != exponent;
}

/// Invalid samples become silence, and very large ones are held.
void makeSafe(std::span<float> samples) [[clang::nonblocking]] {
  for (float &sample : samples) {
    sample = valid(sample) ? std::clamp(sample, -maxSample, maxSample) : 0.0F;
  }
}

/// The controller number that asks for the others to go back to rest.
constexpr std::uint8_t resetControllers = 121;

/// A key of a channel there is.
template <class Key> bool keyThereIs(const Key &key) [[clang::nonblocking]] {
  constexpr std::uint8_t pitches = 128;
  return key.pitch < pitches && key.channel < channels;
}

/// What is played names a channel, pitch and controller there are, and its
/// strength is a number.
bool inMidiRange(const Event &event) [[clang::nonblocking]] {
  constexpr std::uint8_t controllers = 128;
  if (const auto *started = std::get_if<NoteOn>(&event.body)) {
    return keyThereIs(*started) && valid(started->velocity);
  }
  if (const auto *ended = std::get_if<NoteOff>(&event.body)) {
    return keyThereIs(*ended) && valid(ended->velocity);
  }
  if (const auto *key = std::get_if<KeyPressure>(&event.body)) {
    return keyThereIs(*key) && valid(key->value);
  }
  if (const auto *wheel = std::get_if<PitchBend>(&event.body)) {
    return wheel->channel < channels && valid(wheel->value);
  }
  if (const auto *pressed = std::get_if<ChannelPressure>(&event.body)) {
    return pressed->channel < channels && valid(pressed->value);
  }
  if (const auto *control = std::get_if<ControllerChange>(&event.body)) {
    return control->channel < channels && control->controller < controllers &&
           valid(control->value);
  }
  return true;
}

bool allValid(std::span<const float> samples) [[clang::nonblocking]] {
  bool all = true;
  for (const float sample : samples) {
    all = valid(sample) && all;
  }
  return all;
}

/// What is moved on the first frame a device plays is where it starts, without
/// a ramp.
void takeFirst(std::span<const Event> events, std::vector<double> &values)
    [[clang::nonblocking]] {
  for (const Event &event : events) {
    const auto *change = std::get_if<ParameterChange>(&event.body);
    if (change != nullptr && event.frame == 0) {
      values.at(change->parameter) = change->value;
    }
  }
}

} // namespace

DeviceRunner::DeviceRunner(const DeviceType &type, const Setup &setup)
    : processor_(type.makeProcessor()), sampleRate_(setup.sampleRate),
      maxFrames_(setup.maxFrames),
      latency_(type.latencyFrames(setup.sampleRate)),
      values_(setup.values.begin(), setup.values.end()),
      controllers_(channels * controls),
      changeFrames_(static_cast<std::size_t>(
          std::max(std::llround(contentFadeSeconds * setup.sampleRate), 1LL))),
      queue_(setup.maxEvents), piece_(setup.maxEvents),
      dry_{
          .left = std::vector<float>(maxFrames_),
          .right = std::vector<float>(maxFrames_),
      },
      past_{
          .left = std::vector<float>(latency_),
          .right = std::vector<float>(latency_),
      } {
  wet_.prepare(setup.sampleRate);
  wet_.jump(1.0);
  processor_->prepare(setup.sampleRate, maxFrames_);
}

bool DeviceRunner::add(const Event &event) [[clang::nonblocking]] {
  const auto *change = std::get_if<ParameterChange>(&event.body);
  const bool known = change == nullptr ? inMidiRange(event)
                                       : change->parameter < values_.size() &&
                                             std::isfinite(change->value);
  if (!known || queued_ == queue_.size()) {
    return false;
  }
  queue_.at(queued_) = {.event = event, .order = queued_};
  ++queued_;
  return true;
}

std::span<const Event> DeviceRunner::eventsOf(std::size_t from,
                                              std::size_t frames)
    [[clang::nonblocking]] {
  const auto waiting = std::span(queue_).first(queued_).subspan(taken_);
  std::size_t count = 0;
  for (const auto &[queued, event] : std::views::zip(waiting, piece_)) {
    if (queued.event.frame >= from + frames) {
      break;
    }
    event = queued.event;
    event.frame -= from;
    ++count;
  }
  taken_ += count;
  return std::span(piece_).first(count);
}

void DeviceRunner::process(const Block &block) [[clang::nonblocking]] {
  const std::size_t frames = block.left.size();
  if (frames == 0) {
    // What was given waits for the first frame there is.
    return;
  }
  const FlushDenormals flush;
  const auto queue = std::span(queue_).first(queued_);
  for (Queued &queued : queue) {
    queued.event.frame = std::min(queued.event.frame, frames - 1);
  }
  // In place, unlike a stable sort, which allocates.
  std::ranges::sort(queue, {}, [](const Queued &queued) {
    return std::pair{queued.event.frame, queued.order};
  });
  taken_ = 0;
  Block piece = block;
  for (std::size_t from = 0; from < frames;) {
    takeContent(block.content);
    const std::size_t ahead =
        changingContent() ? changeFrames_ - changed_ : maxFrames_;
    const std::size_t count = std::min({maxFrames_, ahead, frames - from});
    piece.left = block.left.subspan(from, count);
    piece.right = block.right.subspan(from, count);
    if (block.transport.playing) {
      constexpr double secondsPerMinute = 60.0;
      piece.transport.position =
          block.transport.position +
          (static_cast<double>(from) / sampleRate_ *
           block.transport.beatsPerMinute / secondsPerMinute);
    }
    run(piece, eventsOf(from, count));
    from += count;
    changed_ += count;
    if (changed_ >= changeFrames_) {
      previous_ = nullptr;
    }
  }
  queued_ = 0;
}

void DeviceRunner::takeContent(const Content *offered) [[clang::nonblocking]] {
  if (offered == content_ || changingContent()) {
    return;
  }
  // Nobody hears a processor that stands still.
  previous_ = idle_ ? nullptr : content_;
  content_ = offered;
  changed_ = 0;
}

void DeviceRunner::reset() [[clang::nonblocking]] {
  previous_ = nullptr;
  processor_->reset({
      .values = values_,
      .content = content_,
      .controllers = std::span(controllers_).first(moved_),
  });
}

void DeviceRunner::run(const Block &piece, std::span<const Event> events)
    [[clang::nonblocking]] {
  if (idle_ && !piece.bypassed) {
    takeFirst(events, values_);
    reset();
    idle_ = false;
    // The first start is no return from a bypass: heard at once.
    warmUp_ = wet_.value() == 1.0 ? 0 : latency_;
  }
  if (idle_) {
    wet_.jump(0.0);
    note(events);
    delay(piece.left, piece.right);
    return;
  }
  makeSafe(piece.left);
  makeSafe(piece.right);
  if (piece.bypassed) {
    wet_.aim(0.0);
  } else if (warmUp_ == 0) {
    wet_.aim(1.0);
  }
  const bool mixes = !wet_.settled() || wet_.value() != 1.0;
  if (!mixes && latency_ == 0) {
    runProcessor(piece, events);
    return;
  }
  const std::size_t frames = piece.left.size();
  const auto dryLeft = std::span(dry_.left).first(frames);
  const auto dryRight = std::span(dry_.right).first(frames);
  std::ranges::copy(piece.left, dryLeft.begin());
  std::ranges::copy(piece.right, dryRight.begin());
  delay(dryLeft, dryRight);
  runProcessor(piece, events);
  if (!mixes) {
    return;
  }
  for (auto [left, right, inLeft, inRight] :
       std::views::zip(piece.left, piece.right, dryLeft, dryRight)) {
    const auto wet = static_cast<float>(wet_.next());
    left = (wet * left) + ((1.0F - wet) * inLeft);
    right = (wet * right) + ((1.0F - wet) * inRight);
    if (warmUp_ > 0) {
      // So far the processor's output was the delay it starts with; the
      // next frame is its first.
      --warmUp_;
      if (warmUp_ == 0 && !piece.bypassed) {
        wet_.aim(1.0);
      }
    }
  }
  if (piece.bypassed && wet_.settled()) {
    idle_ = true;
    warmUp_ = 0;
    previous_ = nullptr;
  }
}

void DeviceRunner::runProcessor(const Block &piece,
                                std::span<const Event> events)
    [[clang::nonblocking]] {
  processor_->process({
      .left = piece.left,
      .right = piece.right,
      .events = events,
      .transport = piece.transport,
      .content = content_,
      .change =
          {
              .previous = previous_,
              .done = changed_,
              .frames = changeFrames_,
          },
  });
  note(events);
  if (!allValid(piece.left) || !allValid(piece.right)) {
    std::ranges::fill(piece.left, 0.0F);
    std::ranges::fill(piece.right, 0.0F);
    reset();
    ++faults_;
  }
}

void DeviceRunner::note(std::span<const Event> events) [[clang::nonblocking]] {
  for (const Event &event : events) {
    if (const auto *change = std::get_if<ParameterChange>(&event.body)) {
      values_.at(change->parameter) = change->value;
    } else if (const auto *wheel = std::get_if<PitchBend>(&event.body)) {
      remember(event, wheel->channel, bend);
    } else if (const auto *pressed =
                   std::get_if<ChannelPressure>(&event.body)) {
      remember(event, pressed->channel, pressure);
    } else if (const auto *control =
                   std::get_if<ControllerChange>(&event.body)) {
      if (control->controller == resetControllers) {
        forgetControllers(control->channel);
      } else {
        remember(event, control->channel, control->controller);
      }
    }
  }
}

void DeviceRunner::remember(const Event &event, std::size_t channel,
                            std::size_t control) [[clang::nonblocking]] {
  std::uint16_t &place = places_.at((channel * controls) + control);
  if (place == 0) {
    ++moved_;
    place = static_cast<std::uint16_t>(moved_);
  }
  controllers_.at(place - 1U) = {.frame = 0, .body = event.body};
}

void DeviceRunner::forgetControllers(std::size_t channel)
    [[clang::nonblocking]] {
  // The modulation wheel, expression and the four pedals. The others, volume
  // and pan among them, stay as they are.
  constexpr std::array<std::size_t, 8> forgotten{
      1, 11, 64, 65, 66, 67, bend, pressure,
  };
  for (const std::size_t control : forgotten) {
    std::uint16_t &place = places_.at((channel * controls) + control);
    if (place == 0) {
      continue;
    }
    // The last one takes its place.
    const auto last = static_cast<std::uint16_t>(moved_);
    *std::ranges::find(places_, last) = place;
    controllers_.at(place - 1U) = controllers_.at(last - 1U);
    place = 0;
    --moved_;
  }
}

void DeviceRunner::delay(std::span<float> left, std::span<float> right)
    [[clang::nonblocking]] {
  if (latency_ == 0) {
    return;
  }
  for (auto [l, r] : std::views::zip(left, right)) {
    std::swap(l, past_.left.at(pastAt_));
    std::swap(r, past_.right.at(pastAt_));
    pastAt_ = pastAt_ + 1 == latency_ ? 0 : pastAt_ + 1;
  }
}

} // namespace lina::dsp
