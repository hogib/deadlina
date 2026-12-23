// SPDX-License-Identifier: GPL-3.0-or-later
//
// The audio player's resampler (sinc_kernel.hpp): values between samples,
// and what it does to frequencies that would fold back.

#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/sinc_kernel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

using namespace lina::engine::internal;

namespace {

std::vector<float> sine(std::size_t frames, double cyclesPerSample) {
  std::vector<float> samples(frames);
  for (std::size_t frame = 0; frame < frames; ++frame) {
    samples.at(frame) = static_cast<float>(std::sin(
        2.0 * std::numbers::pi * cyclesPerSample * static_cast<double>(frame)));
  }
  return samples;
}

} // namespace

TEST_CASE("the kernel reaches further when it reads faster", "[sinc]") {
  CHECK(SincKernel::reach(0.5) == SincKernel::halfWidth);
  CHECK(SincKernel::reach(1.0) == SincKernel::halfWidth);
  CHECK(SincKernel::reach(2.0) == 2 * SincKernel::halfWidth);
  // No further than the widening allows.
  CHECK(SincKernel::reach(100.0) ==
        static_cast<int>(SincKernel::maxWidening) * SincKernel::halfWidth);
}

TEST_CASE("values between samples of a band-limited signal are found",
          "[sinc]") {
  const SincKernel kernel;
  // A sine well inside the band, read at fractions of a frame.
  constexpr double frequency = 0.1;
  const std::vector<float> samples = sine(400, frequency);
  float worst = 0.0F;
  for (int step = 0; step < 540; ++step) {
    const double position = 100.0 + (0.37 * step);
    const auto expected = static_cast<float>(
        std::sin(2.0 * std::numbers::pi * frequency * position));
    worst = std::max(worst,
                     std::abs(kernel.at(samples, 0, position, 1.0) - expected));
  }
  // Tolerance: -80 dB of full scale (measured: about 2e-5).
  CHECK(worst < 1e-4F);
  // On a sample, the sample. Tolerance: the table's rounding.
  CHECK(std::abs(kernel.at(samples, 0, 200.0, 1.0) - samples.at(200)) < 1e-6F);
  // The samples may start anywhere in the stream.
  const std::vector<float> later(samples.begin() + 50, samples.end());
  CHECK(kernel.at(later, 50, 200.25, 1.0) ==
        kernel.at(samples, 0, 200.25, 1.0));
}

TEST_CASE("reading faster filters out what would fold back", "[sinc]") {
  const SincKernel kernel;
  // At twice the speed, the band halves: a sine at 0.4 cycles a sample
  // would fold back to 0.2; one at 0.1 passes.
  const std::vector<float> high = sine(1'000, 0.4);
  const std::vector<float> low = sine(1'000, 0.1);
  float highPeak = 0.0F;
  float lowError = 0.0F;
  for (int frame = 0; frame < 200; ++frame) {
    const double position = 300.0 + (2.0 * frame) + 0.3;
    highPeak = std::max(highPeak, std::abs(kernel.at(high, 0, position, 2.0)));
    const auto expected =
        static_cast<float>(std::sin(2.0 * std::numbers::pi * 0.1 * position));
    lowError = std::max(lowError,
                        std::abs(kernel.at(low, 0, position, 2.0) - expected));
  }
  // Tolerance: what passes is within 0.1 % of full scale; what is stopped
  // is 60 dB down (measured: about -90 dB).
  CHECK(lowError < 1e-3F);
  CHECK(highPeak < 1e-3F);
}
