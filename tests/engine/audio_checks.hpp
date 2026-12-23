// SPDX-License-Identifier: GPL-3.0-or-later
//
// For tests of what the audio player plays: signals to put in files, and
// what is expected of them, computed from the rules of the documents.
#ifndef LINA_TESTS_ENGINE_AUDIO_CHECKS_HPP
#define LINA_TESTS_ENGINE_AUDIO_CHECKS_HPP

#include "lina/engine/audio_buffer.hpp"
#include "reference_signal.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <random>
#include <span>
#include <vector>

namespace lina::engine::testing {

/// Seeded noise between -1 and 1: no two stretches of it are alike, so a
/// sample that is one frame off shows.
inline AudioBuffer noise(std::size_t channels, std::size_t frames,
                         double sampleRate, unsigned seed) {
  std::mt19937 random(seed);
  AudioBuffer audio;
  audio.sampleRate = sampleRate;
  audio.channels.assign(channels, std::vector<float>(frames));
  for (auto &channel : audio.channels) {
    for (float &sample : channel) {
      sample = (static_cast<float>(random() % 2001) / 1000.0F) - 1.0F;
    }
  }
  return audio;
}

/// A sine in stereo, starting at phase zero.
inline AudioBuffer sine(double sampleRate, std::size_t frames, double frequency,
                        float amplitude) {
  AudioBuffer audio;
  audio.sampleRate = sampleRate;
  audio.channels.assign(2, std::vector<float>(frames));
  for (auto &channel : audio.channels) {
    for (std::size_t frame = 0; frame < channel.size(); ++frame) {
      channel.at(frame) =
          amplitude *
          static_cast<float>(std::sin(2.0 * std::numbers::pi * frequency *
                                      static_cast<double>(frame) / sampleRate));
    }
  }
  return audio;
}

/// The automatic fade at a clip's edges, in frames at `sampleRate`
/// (docs/design/06-arrangement-workflow.md, "Clips in the arrangement", 5:
/// 2 ms).
inline std::int64_t edgeFade(double sampleRate) {
  return std::max<std::int64_t>(std::llround(0.002 * sampleRate), 1);
}

/// The level of a voice `sinceStart` frames after it started sounding and
/// `beforeEnd` frames before it is silent: a straight line up over the
/// first `fade` frames and down over the last, measured at the middle of
/// each frame; exactly one in between.
inline float edgeLevel(std::int64_t sinceStart, std::int64_t beforeEnd,
                       std::int64_t fade) {
  if (sinceStart >= fade && beforeEnd > fade) {
    return 1.0F;
  }
  const auto part = [fade](double frames) {
    return std::clamp(frames / static_cast<double>(fade), 0.0, 1.0);
  };
  return static_cast<float>(part(static_cast<double>(sinceStart) + 0.5) *
                            part(static_cast<double>(beforeEnd) - 0.5));
}

/// True when `count` frames of `played` from `at` are those of `file` from
/// `from`, bit for bit, faded in at `at` and, unless `fadesOut` is false,
/// out at `at + count`, as a voice that sounds over those frames is.
inline bool playsFaded(std::span<const float> played, std::int64_t at,
                       std::span<const float> file, std::int64_t from,
                       std::int64_t count, std::int64_t fade,
                       bool fadesOut = true) {
  for (std::int64_t index = 0; index < count; ++index) {
    const float expected =
        file.subspan(static_cast<std::size_t>(from + index)).front() *
        edgeLevel(index, fadesOut ? count - index : count + fade, fade);
    if (played.subspan(static_cast<std::size_t>(at + index)).front() !=
        expected) {
      return false;
    }
  }
  return true;
}

/// True when `count` frames of `played` from `at` are the file's from
/// `from`, bit for bit.
inline bool playsFile(std::span<const float> played, std::int64_t at,
                      std::span<const float> file, std::int64_t from,
                      std::int64_t count) {
  return std::ranges::equal(played.subspan(static_cast<std::size_t>(at),
                                           static_cast<std::size_t>(count)),
                            file.subspan(static_cast<std::size_t>(from),
                                         static_cast<std::size_t>(count)));
}

inline bool silent(std::span<const float> played, std::int64_t from,
                   std::int64_t to) {
  return firstSoundingFrame(
             played.subspan(static_cast<std::size_t>(from),
                            static_cast<std::size_t>(to - from))) == -1;
}

/// What a stretch of a sine is besides a sine of a given frequency.
struct SineFit {
  double amplitude{0.0};
  /// The power of what is left after the best-fitting sine is taken away,
  /// in decibels relative to that sine.
  double residualDb{0.0};
  /// The fitted sine's phase as a delay from frame 0, in frames.
  double delayFrames{0.0};
};

/// Least squares fit of a * sin + b * cos at `frequency` over `count`
/// frames from `from`.
inline SineFit fitSine(std::span<const float> played, std::size_t from,
                       std::size_t count, double sampleRate,
                       double frequency = 1'000.0) {
  double ss = 0.0;
  double cc = 0.0;
  double sc = 0.0;
  double xs = 0.0;
  double xc = 0.0;
  const auto angle = [&](std::size_t frame) {
    return 2.0 * std::numbers::pi * frequency * static_cast<double>(frame) /
           sampleRate;
  };
  for (std::size_t frame = from; frame < from + count; ++frame) {
    const double s = std::sin(angle(frame));
    const double c = std::cos(angle(frame));
    const double x = played.subspan(frame).front();
    ss += s * s;
    cc += c * c;
    sc += s * c;
    xs += x * s;
    xc += x * c;
  }
  const double determinant = (ss * cc) - (sc * sc);
  const double a = ((xs * cc) - (xc * sc)) / determinant;
  const double b = ((xc * ss) - (xs * sc)) / determinant;
  double residual = 0.0;
  for (std::size_t frame = from; frame < from + count; ++frame) {
    const double error =
        played.subspan(frame).front() -
        ((a * std::sin(angle(frame))) + (b * std::cos(angle(frame))));
    residual += error * error;
  }
  const double power = ((a * a) + (b * b)) / 2.0;
  return {
      .amplitude = std::sqrt((a * a) + (b * b)),
      .residualDb =
          10.0 *
          std::log10(((residual / static_cast<double>(count)) + 1e-30) / power),
      .delayFrames =
          -std::atan2(b, a) * sampleRate / (2.0 * std::numbers::pi * frequency),
  };
}

/// The largest step between two neighbouring frames in [from, to).
inline float largestStep(std::span<const float> played, std::size_t from,
                         std::size_t to) {
  float step = 0.0F;
  for (std::size_t frame = from + 1; frame < to; ++frame) {
    step = std::max(step, std::abs(played.subspan(frame).front() -
                                   played.subspan(frame - 1).front()));
  }
  return step;
}

} // namespace lina::engine::testing

#endif // LINA_TESTS_ENGINE_AUDIO_CHECKS_HPP
