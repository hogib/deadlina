// SPDX-License-Identifier: GPL-3.0-or-later
//
// SWAG ("SWAG Widens And Gains"), the gain and stereo tool. Everything it does
// is one 2 by 2 matrix of gains, from each input channel to each output
// channel. A change of any parameter, the switches included, is a new matrix,
// whose four gains are reached in straight lines: nothing it does can click.
#include "lina/dsp/devices.hpp"
#include "lina/dsp/levels.hpp"
#include "lina/dsp/linear_ramp.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <ranges>
#include <span>
#include <string_view>
#include <variant>

namespace lina::dsp {

namespace {

constexpr std::array<std::string_view, 2> offOn{"Off", "On"};

consteval ParameterInfo toggle(std::string_view id, std::string_view name) {
  return {
      .id = id,
      .name = name,
      .minimum = 0.0,
      .maximum = 1.0,
      .defaultValue = 0.0,
      .steps = static_cast<int>(offOn.size()),
      .choices = offOn,
  };
}

/// The places of the parameters in the description.
constexpr std::size_t gain = 0;
constexpr std::size_t pan = 1;
constexpr std::size_t width = 2;
constexpr std::size_t mono = 3;
constexpr std::size_t invertLeft = 4;
constexpr std::size_t invertRight = 5;
constexpr std::size_t swap = 6;
constexpr std::size_t placeCount = 7;

constexpr std::array<ParameterInfo, placeCount> parameters{
    ParameterInfo{
        .id = "gain",
        .name = "Gain",
        .minimum = silenceDb,
        .maximum = 24.0,
        .defaultValue = 0.0,
        .unit = Unit::Decibels,
        .silentAtMinimum = true,
    },
    ParameterInfo{
        .id = "pan",
        .name = "Pan",
        .minimum = -1.0,
        .maximum = 1.0,
        .defaultValue = 0.0,
        .unit = Unit::Balance,
    },
    ParameterInfo{
        .id = "width",
        .name = "Width",
        .minimum = 0.0,
        .maximum = 200.0,
        .defaultValue = 100.0,
        .unit = Unit::Percent,
    },
    toggle("mono", "Mono"),
    toggle("invert-left", "Invert left"),
    toggle("invert-right", "Invert right"),
    toggle("swap", "Swap channels"),
};

constexpr DeviceDescription gainStereoDescription{
    .id = "gain-stereo",
    .name = "SWAG",
    .kind = DeviceKind::AudioEffect,
    .version = 1,
    .parameters = parameters,
};

/// Gains named by input, then output.
struct Matrix {
  double leftToLeft{1.0};
  double rightToLeft{0.0};
  double leftToRight{0.0};
  double rightToRight{1.0};
};

/// The matrix for real parameter values (devices.hpp gives the order).
Matrix matrixFor(const std::array<double, placeCount> &real)
    [[clang::nonblocking]] {
  const auto on = [&real](std::size_t place) { return real.at(place) != 0.0; };
  // Both sides are the mean of the channels plus or minus `spread` times
  // half their difference: exactly (1, 0) at 100 % and (1/2, 1/2) at 0 %.
  const double spread = on(mono) ? 0.0 : real.at(width) / 100.0;
  const double same = (1.0 + spread) / 2.0;
  const double other = (1.0 - spread) / 2.0;
  const Balance balance = constantPowerBalance(real.at(pan));
  const double level = gainFromDb(real.at(gain));
  const double toLeft = level * balance.left;
  const double toRight = level * balance.right;
  const double signLeft = on(invertLeft) ? -1.0 : 1.0;
  const double signRight = on(invertRight) ? -1.0 : 1.0;
  // Once swapped, the left input is on the right.
  const double near = on(swap) ? other : same;
  const double far = on(swap) ? same : other;
  return {
      .leftToLeft = signLeft * near * toLeft,
      .rightToLeft = signRight * far * toLeft,
      .leftToRight = signLeft * far * toRight,
      .rightToRight = signRight * near * toRight,
  };
}

class GainStereoProcessor final : public Processor {
public:
  void prepare(double sampleRate,
               [[maybe_unused]] std::size_t maxFrames) override {
    for (LinearRamp &ramp : ramps_) {
      ramp.prepare(sampleRate);
    }
  }

  void reset(const Start &start) [[clang::nonblocking]] override {
    for (const auto &[real, info, value] :
         std::views::zip(real_, parameters, start.values)) {
      real = info.toReal(value);
    }
    forEachGain([](LinearRamp &ramp, double target) { ramp.jump(target); });
  }

  void process(const ProcessBlock &block) [[clang::nonblocking]] override {
    std::size_t done = 0;
    for (const Event &event : block.events) {
      const auto *change = std::get_if<ParameterChange>(&event.body);
      if (change == nullptr) {
        continue;
      }
      render(block, done, event.frame);
      done = event.frame;
      real_.at(change->parameter) =
          parameters.at(change->parameter).toReal(change->value);
      forEachGain([](LinearRamp &ramp, double target) { ramp.aim(target); });
    }
    render(block, done, block.left.size());
  }

private:
  template <class Set> void forEachGain(const Set &set) {
    const Matrix matrix = matrixFor(real_);
    set(ramps_.at(0), matrix.leftToLeft);
    set(ramps_.at(1), matrix.rightToLeft);
    set(ramps_.at(2), matrix.leftToRight);
    set(ramps_.at(3), matrix.rightToRight);
  }

  void render(const ProcessBlock &block, std::size_t from, std::size_t to)
      [[clang::nonblocking]] {
    auto left = block.left.subspan(from, to - from);
    auto right = block.right.subspan(from, to - from);
    auto &[leftToLeft, rightToLeft, leftToRight, rightToRight] = ramps_;
    const auto mix = [](float &l, float &r, float ll, float rl, float lr,
                        float rr) {
      const float inLeft = l;
      const float inRight = r;
      l = (ll * inLeft) + (rl * inRight);
      r = (lr * inLeft) + (rr * inRight);
    };
    for (auto [l, r] : std::views::zip(left, right)) {
      if (std::ranges::all_of(ramps_, &LinearRamp::settled)) {
        break;
      }
      mix(l, r, static_cast<float>(leftToLeft.next()),
          static_cast<float>(rightToLeft.next()),
          static_cast<float>(leftToRight.next()),
          static_cast<float>(rightToRight.next()));
      ++from;
    }
    // From here on nothing moves: the plain loop, which the compiler can
    // vectorise.
    left = block.left.subspan(from, to - from);
    right = block.right.subspan(from, to - from);
    const auto ll = static_cast<float>(leftToLeft.target());
    const auto rl = static_cast<float>(rightToLeft.target());
    const auto lr = static_cast<float>(leftToRight.target());
    const auto rr = static_cast<float>(rightToRight.target());
    for (auto [l, r] : std::views::zip(left, right)) {
      mix(l, r, ll, rl, lr, rr);
    }
  }

  std::array<double, placeCount> real_{};
  std::array<LinearRamp, 4> ramps_;
};

class GainStereoType final : public DeviceType {
public:
  [[nodiscard]] const DeviceDescription &description() const override {
    return gainStereoDescription;
  }
  [[nodiscard]] std::unique_ptr<Processor> makeProcessor() const override {
    return std::make_unique<GainStereoProcessor>();
  }
};

} // namespace

const DeviceType &gainStereo() {
  static const GainStereoType type;
  return type;
}

} // namespace lina::dsp
