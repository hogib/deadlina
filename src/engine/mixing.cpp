// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/mixing.hpp"

#include "lina/dsp/levels.hpp"

#include <algorithm>

namespace lina::engine::internal {

// The document and the devices mean silence by the same level.
static_assert(dsp::silenceDb == model::silenceDb);

StereoGain stripGains(const model::MixerStrip &strip, bool audible) {
  if (!audible) {
    return {.left = 0.0F, .right = 0.0F};
  }
  const double volume = dsp::gainFromDb(strip.volumeDb);
  const dsp::Balance sides = dsp::constantPowerBalance(strip.pan);
  return {
      .left = static_cast<float>(volume * sides.left),
      .right = static_cast<float>(volume * sides.right),
  };
}

SoloState soloState(const model::Project &project) {
  const auto soloed = [](const model::Track &track) {
    return track.mixer.solo;
  };
  return {
      .onTracks = std::ranges::any_of(project.tracks, soloed),
      .onReturns = std::ranges::any_of(project.returns, soloed),
  };
}

bool trackFeedsSends(const model::MixerStrip &strip, SoloState solo) {
  return !strip.mute && (strip.solo || !solo.onTracks);
}

bool trackReachesMaster(const model::MixerStrip &strip, SoloState solo) {
  return !strip.mute && (strip.solo || !(solo.onTracks || solo.onReturns));
}

bool returnReachesMaster(const model::MixerStrip &strip, SoloState solo) {
  return !strip.mute && (strip.solo || !solo.onReturns);
}

} // namespace lina::engine::internal
