// SPDX-License-Identifier: GPL-3.0-or-later
//
// The bypass of a hosted plugin (docs/design/09-mixer-routing-and-devices.md,
// "Devices", rule 5): the plugin's input takes the place of its output, and
// back, over a short fade, so that neither clicks. The plugin goes on running
// while it is bypassed, as a muted track does, so that nothing it holds
// (notes, a reverb's tail) is out of date when it is heard again.
//
// The input is held back by the delay the plugin reports, which the engine
// goes on compensating while the plugin is bypassed: what is heard instead of
// it stays aligned with the other tracks.
#ifndef LINA_ENGINE_INTERNAL_BYPASS_FADE_HPP
#define LINA_ENGINE_INTERNAL_BYPASS_FADE_HPP

#include "lina/engine/internal/hand_off.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace lina::engine::internal {

class BypassFade {
public:
  static constexpr double fadeSeconds = 0.005;
  /// The channels whose input is heard; any further channel is silent while
  /// bypassed.
  static constexpr std::size_t inputChannels = 2;

  // --- Message thread ---

  /// Starts afresh for blocks of at most `blockSize` frames and a plugin that
  /// delays by `delay` frames, with no fade under way. No block may run.
  void prepare(double sampleRate, int blockSize, int delay);
  /// The plugin's delay is another; blocks may run. What was held back is
  /// lost, so a plugin that is bypassed meanwhile is silent for its length.
  void setDelay(int delay);
  [[nodiscard]] int delay() const { return delay_; }

  void setBypassed(bool bypassed) { bypassed_.store(bypassed); }
  [[nodiscard]] bool bypassed() const { return bypassed_.load(); }

  // --- Audio thread, once each for every block: keepInput(), the plugin on
  // the same buffers, mix() ---

  /// Keeps what `channels` hold, `frames` frames each, before the plugin
  /// overwrites it.
  void keepInput(std::span<const float *const> channels, int frames)
      [[clang::nonblocking]];
  /// Puts the held-back input in the place of the plugin's output, as far as
  /// the bypass and its fade say. Leaves the output alone, bit for bit, while
  /// the plugin is not bypassed; gives the input, bit for bit, while it is.
  void mix(std::span<float *const> channels, int frames) [[clang::nonblocking]];

private:
  /// The input of the last frames, as rings, and where the next one goes.
  struct Line {
    std::array<std::vector<float>, inputChannels> ring;
    std::size_t next{0};
    std::size_t delay{0};
  };

  void publishLine(int delay);

  std::atomic<bool> bypassed_{false};
  HandOff<Line> line_;
  int delay_{0};
  int blockSize_{0};
  // Audio thread only, but for prepare().
  /// The input to hear for the block under way.
  std::array<std::vector<float>, inputChannels> held_;
  std::int64_t fadeFrames_{1};
  /// Frames into the bypass: 0 is the plugin alone, fadeFrames_ the input.
  std::int64_t into_{0};
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_BYPASS_FADE_HPP
