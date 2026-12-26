// SPDX-License-Identifier: GPL-3.0-or-later
#include "broken_devices.hpp"

#include "lina/dsp/linear_ramp.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <memory>
#include <ranges>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace lina::dsp::testing {

namespace {

constexpr std::array<ParameterInfo, 1> oneGain{
    ParameterInfo{.id = "gain", .name = "Gain", .defaultValue = 1.0},
};

class Level final : public Content {
public:
  explicit Level(float gain) : gain_(gain) {}
  [[nodiscard]] float gain() const [[clang::nonblocking]] { return gain_; }

private:
  float gain_;
};

#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfunction-effects"
#endif
/// What no device may do on the audio thread.
void allocate(std::vector<float> &memory) [[clang::nonblocking]] {
  memory.push_back(0.0F);
  memory.shrink_to_fit();
}
#ifdef __clang__
#pragma clang diagnostic pop
#endif

/// A gain and a low-pass filter, but for what it breaks.
class BrokenEffect final : public Processor {
public:
  explicit BrokenEffect(Breaks rule) : rule_(rule) {}

  void prepare(double sampleRate,
               [[maybe_unused]] std::size_t maxFrames) override {
    gain_.prepare(sampleRate);
    const double seconds = rule_ == Breaks::Tail ? 0.1 : 0.000'1;
    keep_ = rule_ == Breaks::SampleRate
                ? 0.9F
                : static_cast<float>(std::exp(-1.0 / (seconds * sampleRate)));
  }
  void reset(const Start &start) [[clang::nonblocking]] override {
    gain_.jump(start.values.front());
    if (rule_ != Breaks::Reset) {
      left_ = 0.0F;
      right_ = 0.0F;
    }
  }
  void process(const ProcessBlock &block) [[clang::nonblocking]] override {
    if (rule_ == Breaks::Allocation) {
      allocate(memory_);
    }
    const auto *level = dynamic_cast<const Level *>(block.content);
    const float content = level == nullptr ? 1.0F : level->gain();
    auto event = block.events.begin();
    for (auto [frame, left, right] : std::views::zip(
             std::views::iota(std::size_t{0}), block.left, block.right)) {
      while (event != block.events.end() &&
             (event->frame <= frame || rule_ == Breaks::Blocks)) {
        take(*event);
        ++event;
      }
      const auto gain = static_cast<float>(gain_.next()) * content;
      left = sample(left, left_) * gain;
      right = sample(right, right_) * gain;
      if (rule_ == Breaks::Settings) {
        left /= gain;
      }
      if (rule_ == Breaks::Denormals) {
        // As it is: arithmetic flushes them (denormals.hpp).
        left = std::numeric_limits<float>::denorm_min();
      }
    }
  }

private:
  void take(const Event &event) [[clang::nonblocking]] {
    if (const auto *change = std::get_if<ParameterChange>(&event.body)) {
      gain_.aim(change->value);
      if (rule_ == Breaks::Parameters) {
        gain_.jump(change->value);
      }
    }
  }
  float sample(float in, float &state) const [[clang::nonblocking]] {
    // Silence, not a fall that never ends.
    constexpr float smallest = 1e-15F;
    state = (keep_ * state) + ((1.0F - keep_) * in);
    state = std::abs(state) < smallest ? 0.0F : state;
    switch (rule_) {
    case Breaks::Silence:
      return state + 1e-3F;
    case Breaks::Input:
      return in / std::abs(in);
    default:
      return state;
    }
  }

  Breaks rule_;
  LinearRamp gain_;
  float keep_{0.0F};
  float left_{0.0F};
  float right_{0.0F};
  std::vector<float> memory_;
};

/// One voice of a sawtooth, but for what it breaks.
class BrokenInstrument final : public Processor {
public:
  explicit BrokenInstrument(Breaks rule) : rule_(rule) {}

  void prepare(double sampleRate,
               [[maybe_unused]] std::size_t maxFrames) override {
    step_ = static_cast<float>(100.0 / sampleRate);
    envelope_.prepare(sampleRate, 0.005);
    gain_.prepare(sampleRate);
  }
  void reset(const Start &start) [[clang::nonblocking]] override {
    gain_.jump(start.values.front());
    envelope_.jump(0.0);
    phase_ = 0.0F;
    bend_ = 0.0F;
    if (rule_ != Breaks::Controllers) {
      std::ranges::for_each(start.controllers,
                            [this](const Event &event) { take(event); });
    }
  }
  void process(const ProcessBlock &block) [[clang::nonblocking]] override {
    auto event = block.events.begin();
    for (auto [frame, left, right] : std::views::zip(
             std::views::iota(std::size_t{0}), block.left, block.right)) {
      for (; event != block.events.end() && event->frame == frame; ++event) {
        take(*event);
      }
      left = static_cast<float>(envelope_.next() * gain_.next()) *
             ((2.0F * phase_) - 1.0F);
      right = left;
      phase_ += step_ * (1.0F + bend_);
      phase_ -= std::floor(phase_);
    }
  }

private:
  void take(const Event &event) [[clang::nonblocking]] {
    if (const auto *change = std::get_if<ParameterChange>(&event.body)) {
      gain_.aim(change->value);
      if (rule_ == Breaks::BrightParameters) {
        gain_.jump(change->value);
      }
    } else if (const auto *note = std::get_if<NoteOn>(&event.body)) {
      phase_ = envelope_.value() == 0.0 ? 0.0F : phase_;
      envelope_.aim(note->velocity);
    } else if (const auto *wheel = std::get_if<PitchBend>(&event.body)) {
      bend_ = wheel->value;
    } else if (std::holds_alternative<NoteOff>(event.body) ||
               std::holds_alternative<AllNotesOff>(event.body) ||
               (std::holds_alternative<AllSoundOff>(event.body) &&
                rule_ != Breaks::Panic)) {
      envelope_.aim(0.0);
    }
  }

  Breaks rule_;
  LinearRamp envelope_;
  LinearRamp gain_;
  float phase_{0.0F};
  float step_{0.0F};
  float bend_{0.0F};
};

class BrokenType final : public DeviceType {
public:
  explicit BrokenType(Breaks rule)
      : rule_(rule),
        description_{
            .id = rule == Breaks::Content ? "broken-content" : "broken",
            .name = "Broken",
            .kind = rule >= Breaks::Panic ? DeviceKind::Instrument
                                          : DeviceKind::AudioEffect,
            .parameters = oneGain,
        } {}

  [[nodiscard]] const DeviceDescription &description() const override {
    return description_;
  }
  [[nodiscard]] std::unique_ptr<Processor> makeProcessor() const override {
    if (description_.kind == DeviceKind::Instrument) {
      return std::make_unique<BrokenInstrument>(rule_);
    }
    return std::make_unique<BrokenEffect>(rule_);
  }
  [[nodiscard]] double tailSeconds() const override { return 0.005; }
  [[nodiscard]] std::expected<std::shared_ptr<const Content>, std::string>
  makeContent(const ContentRequest &request) const override {
    if (rule_ != Breaks::Content) {
      return DeviceType::makeContent(request);
    }
    return std::make_shared<Level>(
        request.state.empty() ? 1.0F : std::stof(std::string(request.state)));
  }

private:
  Breaks rule_;
  DeviceDescription description_;
};

} // namespace

const DeviceType &broken(Breaks rule) {
  static const auto types = [] {
    std::map<Breaks, std::unique_ptr<BrokenType>> made;
    for (int each = 0; each <= static_cast<int>(Breaks::BrightParameters);
         ++each) {
      const auto breaks = static_cast<Breaks>(each);
      made.emplace(breaks, std::make_unique<BrokenType>(breaks));
    }
    return made;
  }();
  return *types.at(rule);
}

} // namespace lina::dsp::testing
