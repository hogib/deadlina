// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where a beat detector's correlation peaks. SoundTouch's beat detector
// (soundtouch_bpm.hpp) builds the correlation; its own peak picking reads
// one value past its window when the highest value is the last one, as a
// correlation that keeps rising (a drone, a pad, speech) has it, so the
// peak is picked here instead, the same way but inside the window: smoothed
// by a moving average of 15, the highest point, the middle of its hump above
// 70 % of the way from the ground to the top, and a peak at half or a
// quarter of the lag taken instead when it is within 4 % of there and at
// least 0.4 times as high. A highest point at either end of the window is
// a slope, not a peak.
#ifndef LINA_MEDIA_INTERNAL_BEAT_LAG_HPP
#define LINA_MEDIA_INTERNAL_BEAT_LAG_HPP

#include <cstddef>
#include <optional>
#include <span>

namespace lina::media::internal {

/// The lag at which `correlation` peaks, between whole lags. Values from
/// `first` on count; the ones before are ignored. Nothing when there is no
/// peak.
[[nodiscard]] std::optional<double> beatLag(std::span<const float> correlation,
                                            std::size_t first);

} // namespace lina::media::internal

#endif // LINA_MEDIA_INTERNAL_BEAT_LAG_HPP
