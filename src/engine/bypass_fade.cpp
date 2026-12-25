// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/bypass_fade.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <memory>
#include <utility>

namespace lina::engine::internal {

void BypassFade::prepare(double sampleRate, int blockSize, int delay) {
  blockSize_ = std::max(blockSize, 1);
  for (std::vector<float> &channel : held_) {
    channel.assign(static_cast<std::size_t>(blockSize_), 0.0F);
  }
  fadeFrames_ =
      std::max<std::int64_t>(1, std::llround(sampleRate * fadeSeconds));
  into_ = bypassed_.load() ? fadeFrames_ : 0;
  publishLine(delay);
}

void BypassFade::setDelay(int delay) {
  if (delay != delay_) {
    publishLine(delay);
  }
}

void BypassFade::publishLine(int delay) {
  delay_ = std::max(delay, 0);
  auto line = std::make_shared<Line>();
  line->delay = static_cast<std::size_t>(delay_);
  for (std::vector<float> &ring : line->ring) {
    ring.assign(line->delay + 1, 0.0F);
  }
  line_.publish(std::move(line));
}

void BypassFade::keepInput(std::span<const float *const> channels, int frames)
    [[clang::nonblocking]] {
  // Published by prepare(), before any block runs.
  Line *line = line_.take();
  const auto count = static_cast<std::size_t>(std::min(frames, blockSize_));
  const std::size_t size = line->ring.front().size();
  for (std::size_t channel = 0; channel < inputChannels; ++channel) {
    std::vector<float> &ring = line->ring.at(channel);
    const std::span held = std::span(held_.at(channel)).first(count);
    if (channel >= channels.size()) {
      std::ranges::fill(held, 0.0F);
      continue;
    }
    const std::span input(
        *std::next(channels.begin(), static_cast<std::ptrdiff_t>(channel)),
        count);
    auto from = input.begin();
    std::size_t next = line->next;
    for (float &out : held) {
      ring.at(next) = *from++;
      next = next + 1 == size ? 0 : next + 1;
      // The oldest frame of the ring: `delay` frames before the newest.
      out = ring.at(next);
    }
  }
  line->next = (line->next + count) % size;
  line_.release();
}

void BypassFade::mix(std::span<float *const> channels, int frames)
    [[clang::nonblocking]] {
  const std::int64_t target =
      bypassed_.load(std::memory_order_relaxed) ? fadeFrames_ : 0;
  if (into_ == 0 && target == 0) {
    return;
  }
  const auto count = static_cast<std::size_t>(std::min(frames, blockSize_));
  std::int64_t into = into_;
  std::size_t channel = 0;
  for (float *output : channels) {
    into = into_;
    for (std::size_t frame = 0; frame < count; ++frame) {
      if (into != target) {
        into += into < target ? 1 : -1;
      }
      const float dry =
          channel < inputChannels ? held_.at(channel).at(frame) : 0.0F;
      float &sample = *std::next(output, static_cast<std::ptrdiff_t>(frame));
      if (into == fadeFrames_) {
        sample = dry;
      } else if (into > 0) {
        const float share =
            static_cast<float>(into) / static_cast<float>(fadeFrames_);
        sample += (dry - sample) * share;
      }
    }
    ++channel;
  }
  into_ = into;
}

} // namespace lina::engine::internal
