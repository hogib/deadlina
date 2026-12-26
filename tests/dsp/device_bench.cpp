// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the built-in devices cost. Not a test and not part of the gating suite
// (docs/design/14-build-test-and-ci.md, "Benches"): it reads the clock and
// prints times. Build the target `lina_device_bench` in the release preset
// and run it by hand:
//
//     cmake --build --preset release --target lina_device_bench
//     build/release/tests/dsp/lina_device_bench
//
// One device on one thread, at 48 kHz in blocks of 256 frames (doc 11's
// reference figures), on noise. A block lasts 5.33 ms; the share is the
// block's processing time in percent of that. The cases: at rest; every
// parameter moving, with one change each in every block; every parameter
// changed every 16 frames, as dense automation would; bypassed.

#include <catch2/catch_test_macros.hpp>

#include "lina/dsp/device_runner.hpp"
#include "lina/dsp/devices.hpp"
#include "lina/dsp/testing/device_testing.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <print>
#include <span>
#include <string_view>
#include <vector>

using namespace lina::dsp;
using namespace lina::dsp::testing;

namespace {

constexpr double sampleRate = 48'000.0;
constexpr std::size_t blockFrames = 256;
constexpr std::size_t blockCount = 20'000;

/// `spacing`: the frames between two changes of every parameter, 0 for none.
void measure(const DeviceType &type, std::string_view what, std::size_t spacing,
             bool bypassed) {
  const std::vector<double> values = defaultValues(type);
  const std::size_t parameters = values.size();
  DeviceRunner runner(
      type, {
                .sampleRate = sampleRate,
                .maxFrames = blockFrames,
                .maxEvents = 16 * std::max<std::size_t>(parameters, 1),
                .values = values,
            });
  const auto content = type.makeContent({
      .state = {},
      .values = values,
      .sampleRate = sampleRate,
      .previous = nullptr,
  });
  REQUIRE(content.has_value());
  const Stereo input = busy(type, blockFrames, 1).input;
  Stereo audio = input;
  std::vector<double> microseconds;
  microseconds.reserve(blockCount);
  double value = 0.0;
  for (std::size_t block = 0; block < blockCount; ++block) {
    audio = input;
    const auto start = std::chrono::steady_clock::now();
    for (std::size_t frame = 0; spacing > 0 && frame < blockFrames;
         frame += spacing) {
      value = value > 0.9 ? 0.1 : value + 0.07;
      for (std::size_t index = 0; index < parameters; ++index) {
        runner.add({
            .frame = frame,
            .body = ParameterChange{.parameter = index, .value = value},
        });
      }
    }
    runner.process({
        .left = audio.left,
        .right = audio.right,
        .content = content->get(),
        .bypassed = bypassed,
    });
    microseconds.push_back(std::chrono::duration<double, std::micro>(
                               std::chrono::steady_clock::now() - start)
                               .count());
  }
  std::ranges::sort(microseconds);
  const double median = microseconds.at(blockCount / 2);
  const double high = microseconds.at(blockCount * 99 / 100);
  const double period = 1e6 * blockFrames / sampleRate;
  std::println("  {:<28} median {:7.3f} us ({:.4f} % of a core), 99th "
               "percentile {:7.3f} us",
               what, median, 100.0 * median / period, high);
}

} // namespace

TEST_CASE("the cost of the built-in devices", "[bench]") {
  for (const DeviceType *type : builtInDevices()) {
    std::println("{}", type->description().id);
    measure(*type, "at rest", 0, false);
    measure(*type, "one change a block", blockFrames, false);
    measure(*type, "a change every 16 frames", 16, false);
    measure(*type, "bypassed", 0, true);
  }
}
