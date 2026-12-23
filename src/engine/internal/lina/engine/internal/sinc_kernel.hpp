// SPDX-License-Identifier: GPL-3.0-or-later
//
// Reading a stream of samples at any position between them: the audio
// player's resampler for repitch, transposition and files at another rate
// than the device. A windowed sinc (Kaiser window) from a table made once
// on the main thread. It keeps no state: the value at a position depends
// only on the samples around it, so a stream read in blocks of any size
// gives the same samples.
//
// Reading faster than one input frame per output frame widens the kernel
// to filter out what would fold back, up to `maxWidening` times; beyond
// that some aliasing is left.
#ifndef LINA_ENGINE_INTERNAL_SINC_KERNEL_HPP
#define LINA_ENGINE_INTERNAL_SINC_KERNEL_HPP

#include <cstdint>
#include <span>
#include <vector>

namespace lina::engine::internal {

class SincKernel {
public:
  /// Zero crossings of the kernel on each side, at a rate of one or less.
  static constexpr int halfWidth = 16;
  /// Table points between two zero crossings.
  static constexpr int resolution = 512;
  static constexpr double maxWidening = 4.0;
  static constexpr double kaiserBeta = 9.0;

  /// Builds the table. Main thread.
  SincKernel();

  /// How many input frames on each side of a position the kernel reads at
  /// `rate` input frames per output frame.
  [[nodiscard]] static int reach(double rate) noexcept;

  /// The value at `position` of a stream whose frames from `base` on are in
  /// `samples`. `samples` must hold every frame within reach(rate) of the
  /// position.
  [[nodiscard]] float at(std::span<const float> samples, std::int64_t base,
                         double position, double rate) const noexcept
      [[clang::nonblocking]];

private:
  /// The windowed sinc at a distance from its centre, in zero crossings.
  [[nodiscard]] float lookup(double distance) const noexcept
      [[clang::nonblocking]];

  std::vector<float> table_;
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_SINC_KERNEL_HPP
