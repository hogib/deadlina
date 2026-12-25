// SPDX-License-Identifier: GPL-3.0-or-later
//
// The bypass of a hosted plugin (bypass_fade.hpp) as plain code: the plugin
// is stood in for by overwriting the buffers between the two calls.
#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/bypass_fade.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

using lina::engine::internal::BypassFade;

namespace {

constexpr double rate = 48'000.0;
/// 5 ms.
constexpr int fadeFrames = 240;
constexpr float processed = -1.0F;

float dry(int frame) { return static_cast<float>(frame + 1) / 65'536.0F; }

struct Rig {
  BypassFade bypass;
  int now{0};

  /// Runs blocks of `block` frames of a ramp, the plugin writing -1 on
  /// every frame, and returns the left channel; the right is compared.
  std::vector<float> run(int frames, int block) {
    std::vector<float> heard;
    for (int done = 0; done < frames;) {
      const int count = std::min(block, frames - done);
      std::vector<float> left(static_cast<std::size_t>(count));
      for (float &sample : left) {
        sample = dry(now++);
      }
      std::vector<float> right = left;
      const std::array<float *, 2> channels{left.data(), right.data()};
      bypass.keepInput(channels, count);
      std::ranges::fill(left, processed);
      std::ranges::fill(right, processed);
      bypass.mix(channels, count);
      CHECK(left == right);
      heard.insert(heard.end(), left.begin(), left.end());
      done += count;
    }
    return heard;
  }
};

} // namespace

TEST_CASE("a bypass fades from the plugin to its input and back, whatever "
          "the blocks",
          "[bypass]") {
  for (const int block : {512, 100, 1}) {
    CAPTURE(block);
    Rig rig;
    rig.bypass.prepare(rate, 512, 0);
    const auto on = rig.run(512, block);
    CHECK(std::ranges::all_of(on, [](float s) { return s == processed; }));

    rig.bypass.setBypassed(true);
    CHECK(rig.bypass.bypassed());
    const auto fading = rig.run(512, block);
    float before = processed;
    for (int frame = 0; frame < 512; ++frame) {
      const float sample = fading.at(static_cast<std::size_t>(frame));
      // No step larger than the fade's own.
      REQUIRE(std::abs(sample - before) < 1.2F / fadeFrames);
      before = sample;
      if (frame >= fadeFrames - 1) {
        // The input itself, bit for bit.
        REQUIRE(sample == dry(512 + frame));
      }
    }

    rig.bypass.setBypassed(false);
    const auto back = rig.run(512, block);
    CHECK(std::abs(back.front() - before) < 1.2F / fadeFrames);
    CHECK(std::all_of(back.begin() + fadeFrames, back.end(),
                      [](float s) { return s == processed; }));
  }
}

TEST_CASE("a bypass turned back during its fade goes back from where it is",
          "[bypass]") {
  Rig rig;
  rig.bypass.prepare(rate, 512, 0);
  rig.bypass.setBypassed(true);
  const auto half = rig.run(fadeFrames / 2, 64);
  rig.bypass.setBypassed(false);
  const auto back = rig.run(fadeFrames, 64);
  CHECK(std::abs(back.front() - half.back()) < 1.2F / fadeFrames);
  CHECK(back.at(fadeFrames / 2) == processed);
}

TEST_CASE("a bypassed plugin's input is as late as the plugin was",
          "[bypass]") {
  constexpr int delay = 300;
  Rig rig;
  rig.bypass.setBypassed(true);
  // Prepared while bypassed: no fade at the start.
  rig.bypass.prepare(rate, 128, delay);
  CHECK(rig.bypass.delay() == delay);
  const auto heard = rig.run(1'000, 128);
  for (int frame = 0; frame < 1'000; ++frame) {
    REQUIRE(heard.at(static_cast<std::size_t>(frame)) ==
            (frame < delay ? 0.0F : dry(frame - delay)));
  }

  // Another delay while blocks run.
  rig.bypass.setDelay(10);
  const auto after = rig.run(100, 128);
  CHECK(after.at(9) == 0.0F);
  CHECK(after.at(10) == dry(1'000));
  // The same again keeps what is held back.
  rig.bypass.setDelay(10);
  CHECK(rig.run(1, 128).front() == dry(1'090));
}

TEST_CASE("channels the input does not have are silent while bypassed",
          "[bypass]") {
  BypassFade bypass;
  bypass.setBypassed(true);
  bypass.prepare(rate, 16, 0);
  std::vector<float> only(16, 0.5F);
  const std::array<const float *, 1> input{only.data()};
  bypass.keepInput(input, 16);
  std::array<std::vector<float>, 3> out;
  out.fill(std::vector<float>(16, processed));
  const std::array<float *, 3> channels{
      out.at(0).data(),
      out.at(1).data(),
      out.at(2).data(),
  };
  bypass.mix(channels, 16);
  CHECK(out.at(0) == only);
  CHECK(out.at(1) == std::vector<float>(16, 0.0F));
  CHECK(out.at(2) == std::vector<float>(16, 0.0F));
}
