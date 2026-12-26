// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_DSP_LINEAR_RAMP_HPP
#define LINA_DSP_LINEAR_RAMP_HPP

#include <cmath>
#include <cstdint>

namespace lina::dsp {

/// How long a parameter takes to reach a new value unless its device has a
/// reason for another time: short enough to feel immediate, long enough not
/// to click (docs/design/17, "Rules every device follows", 3).
inline constexpr double smoothingSeconds = 0.010;

/// A value that moves to each new target in a straight line, counted in
/// frames, so that it is the same however the frames are cut into blocks. It
/// reaches the target exactly.
class LinearRamp {
public:
  /// Not on the audio thread's account: before the first frame.
  void prepare(double sampleRate, double seconds = smoothingSeconds)
      [[clang::nonblocking]] {
    frames_ = std::llround(sampleRate * seconds);
  }

  /// At `value` at once.
  void jump(double value) [[clang::nonblocking]] {
    target_ = value;
    left_ = 0;
  }

  /// From where it is to `target`, over the whole time. Aiming where it is
  /// already heading changes nothing.
  void aim(double target) [[clang::nonblocking]] {
    if (target == target_) {
      return;
    }
    const double from = value();
    target_ = target;
    left_ = frames_;
    step_ = (target - from) / static_cast<double>(frames_);
  }

  /// The value for the next frame.
  [[nodiscard]] double next() [[clang::nonblocking]] {
    if (left_ > 0) {
      --left_;
    }
    return value();
  }

  /// The value of the last frame.
  [[nodiscard]] double value() const [[clang::nonblocking]] {
    // Counted back from the target, so that no error adds up on the way.
    return left_ == 0 ? target_
                      : target_ - (step_ * static_cast<double>(left_));
  }
  [[nodiscard]] double target() const [[clang::nonblocking]] { return target_; }
  [[nodiscard]] bool settled() const [[clang::nonblocking]] {
    return left_ == 0;
  }

private:
  std::int64_t frames_{1};
  std::int64_t left_{0};
  double target_{0.0};
  double step_{0.0};
};

} // namespace lina::dsp

#endif // LINA_DSP_LINEAR_RAMP_HPP
