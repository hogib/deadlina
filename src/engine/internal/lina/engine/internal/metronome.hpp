// SPDX-License-Identifier: GPL-3.0-or-later
//
// The metronome and the count-in (docs/design/04-transport-and-musical-time.md,
// "Metronome"). A click on every beat of the time signature (the note value
// of its denominator), louder and higher on the first beat of each bar. The
// clicks are added to what the device plays after the playback graph has run
// (BlockRunner), so they are heard and are never part of a render.
//
// A click is a short decaying tone made on the main thread for the device's
// rate. Where clicks fall is worked out from ticks through the one TimeMap,
// so they are on the exact frames the beats are, and a click that spans two
// blocks continues in the second: the sound does not depend on block sizes.
#ifndef LINA_ENGINE_INTERNAL_METRONOME_HPP
#define LINA_ENGINE_INTERNAL_METRONOME_HPP

#include "lina/engine/internal/time_map.hpp"
#include "lina/model/time.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace lina::engine::internal {

/// The two sounds of the metronome at one sample rate.
struct ClickSounds {
  /// How long a click lasts, in seconds, and its frequencies and levels.
  static constexpr double seconds = 0.03;
  static constexpr double accentHertz = 1'500.0;
  static constexpr double beatHertz = 1'000.0;
  static constexpr float accentLevel = 0.5F;
  static constexpr float beatLevel = 0.3F;

  explicit ClickSounds(double sampleRate);

  double sampleRate;
  std::vector<float> accent;
  std::vector<float> beat;
};

/// What the metronome plays, made on the main thread. Never changed once
/// made.
struct ClickPlan {
  TimeMap time;
  model::TimeSignature signature;
  /// The metronome is on (the count-in clicks either way).
  bool enabled{false};
  std::shared_ptr<const ClickSounds> sounds;
};

/// Adds to `channels`, which hold `frames` frames starting on frame `from`,
/// the clicks whose sound reaches into them, of the beats that lie at tick r
/// with 0 <= r < `endTicks` and on the beat grid: (`phaseTicks` + r) a whole
/// number of beats. Beat r falls on frame `origin` + time.frame(r); it is
/// accented where (`phaseTicks` + r) is a whole number of bars. The timeline
/// is phase 0 from origin 0; a count-in is its own stretch, with the phase
/// of where it starts in its bar.
void addClicks(const ClickPlan &plan, std::span<float *const> channels,
               std::int64_t frames, std::int64_t from, std::int64_t origin,
               std::int64_t phaseTicks, std::int64_t endTicks) noexcept
    [[clang::nonblocking]];

/// The frames of a count-in of `bars` bars under `plan`.
[[nodiscard]] std::int64_t countInFrames(const ClickPlan &plan,
                                         std::int64_t bars);

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_METRONOME_HPP
