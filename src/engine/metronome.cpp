// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/metronome.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>

namespace lina::engine::internal {

namespace {

/// A tone of `hertz` that starts at `level` and dies away within the
/// click's length.
std::vector<float> tone(double sampleRate, double hertz, float level) {
  const auto length =
      static_cast<std::size_t>(std::ceil(ClickSounds::seconds * sampleRate));
  // Down by about 60 dB at the end.
  constexpr double decays = 6.9;
  std::vector<float> samples(length);
  for (std::size_t index = 0; index < length; ++index) {
    const double t = static_cast<double>(index) / sampleRate;
    const double envelope = std::exp(-decays * t / ClickSounds::seconds);
    samples.at(index) =
        static_cast<float>(static_cast<double>(level) * envelope *
                           std::sin(2.0 * std::numbers::pi * hertz * t));
  }
  return samples;
}

} // namespace

ClickSounds::ClickSounds(double rate)
    : sampleRate(rate), accent(tone(rate, accentHertz, accentLevel)),
      beat(tone(rate, beatHertz, beatLevel)) {}

void addClicks(const ClickPlan &plan, std::span<float *const> channels,
               std::int64_t frames, std::int64_t from, std::int64_t origin,
               std::int64_t phaseTicks, std::int64_t endTicks) noexcept
    [[clang::nonblocking]] {
  if (plan.sounds == nullptr || frames <= 0) {
    return;
  }
  const ClickSounds &sounds = *plan.sounds;
  const auto length = static_cast<std::int64_t>(sounds.accent.size());
  const std::int64_t beatTicks = plan.signature.beatLength().ticks;
  const std::int64_t barTicks = plan.signature.barLength().ticks;
  const std::int64_t to = from + frames;
  // The first beat whose click can still sound on `from`.
  const std::int64_t earliest =
      plan.time.firstTickFrom(from - origin - length) + phaseTicks;
  std::int64_t tick =
      ((earliest + beatTicks - 1) / beatTicks * beatTicks) - phaseTicks;
  for (; tick < endTicks; tick += beatTicks) {
    const std::int64_t onset = origin + plan.time.frame(tick);
    if (onset >= to) {
      break;
    }
    if (onset + length <= from) {
      continue;
    }
    const std::vector<float> &sound =
        (phaseTicks + tick) % barTicks == 0 ? sounds.accent : sounds.beat;
    const std::int64_t start = std::max(onset, from);
    const auto count =
        static_cast<std::size_t>(std::min(onset + length, to) - start);
    const auto heard = std::span(sound).subspan(
        static_cast<std::size_t>(start - onset), count);
    for (float *channel : channels) {
      if (channel == nullptr) {
        continue;
      }
      const auto out =
          std::span(channel, static_cast<std::size_t>(frames))
              .subspan(static_cast<std::size_t>(start - from), count);
      std::ranges::transform(out, heard, out.begin(), std::plus{});
    }
  }
}

std::int64_t countInFrames(const ClickPlan &plan, std::int64_t bars) {
  return plan.time.frame(bars * plan.signature.barLength().ticks);
}

} // namespace lina::engine::internal
