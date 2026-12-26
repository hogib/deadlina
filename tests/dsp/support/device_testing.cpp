// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/dsp/testing/device_testing.hpp"

#include "lina/dsp/device_runner.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <random>
#include <ranges>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace lina::dsp::testing {

namespace {

std::shared_ptr<const Content> contentOf(const DeviceType &type,
                                         const ContentRequest &request) {
  auto content = type.makeContent(request);
  if (!content) {
    throw std::invalid_argument(content.error());
  }
  return std::move(*content);
}

/// How far a block of `count` frames goes that must not pass the first of
/// `marks` behind its start.
template <class Marks>
std::size_t upTo(const Marks &marks, std::size_t from, std::size_t count) {
  for (const auto &mark : marks) {
    if (mark.frame > from) {
      return std::min(count, mark.frame - from);
    }
  }
  return count;
}

} // namespace

Played play(const DeviceType &type, const Performance &performance,
            std::span<const std::size_t> blocks, std::size_t maxFrames) {
  const std::vector<double> values =
      performance.values.empty() ? defaultValues(type) : performance.values;
  // All of them, which is more than the runner needs.
  std::vector<std::shared_ptr<const Content>> contents{
      contentOf(type,
                {
                    .state = performance.state,
                    .values = values,
                    .sampleRate = performance.sampleRate,
                    .previous = nullptr,
                }),
  };
  DeviceRunner runner(type, {
                                .sampleRate = performance.sampleRate,
                                .maxFrames = maxFrames,
                                .values = values,
                            });
  Played played{.output = performance.input};
  const std::size_t frames = played.output.left.size();
  const auto latency = static_cast<double>(runner.latencyFrames());
  auto event = performance.events.begin();
  auto swap = performance.swaps.begin();
  auto bypass = performance.switches.begin();
  bool bypassed = false;
  std::size_t index = 0;
  for (std::size_t from = 0; from < frames; ++index) {
    std::size_t count =
        std::min(blocks.subspan(index % blocks.size()).front(), frames - from);
    count = upTo(performance.swaps, from, count);
    count = upTo(performance.switches, from, count);
    for (; swap != performance.swaps.end() && swap->frame <= from; ++swap) {
      contents.push_back(contentOf(
          type, {
                    .state = swap->state,
                    .values = swap->values.empty() ? values : swap->values,
                    .sampleRate = performance.sampleRate,
                    .previous = contents.back(),
                }));
    }
    for (; bypass != performance.switches.end() && bypass->frame <= from;
         ++bypass) {
      bypassed = bypass->bypassed;
    }
    for (; event != performance.events.end() && event->frame < from + count;
         ++event) {
      if (!runner.add({.frame = event->frame - from, .body = event->body})) {
        throw std::logic_error("the runner did not take an event");
      }
    }
    constexpr double beatsPerSecond = 2.0;
    runner.process({
        .left = std::span(played.output.left).subspan(from, count),
        .right = std::span(played.output.right).subspan(from, count),
        .transport =
            {
                .playing = performance.playing,
                .beatsPerMinute = 60.0 * beatsPerSecond,
                .position = (static_cast<double>(from) - latency) /
                            performance.sampleRate * beatsPerSecond,
            },
        .content = contents.back().get(),
        .bypassed = bypassed,
    });
    from += count;
  }
  played.faults = runner.faults();
  return played;
}

Played play(const DeviceType &type, const Performance &performance) {
  constexpr std::array<std::size_t, 1> blocks{512};
  return play(type, performance, blocks);
}

std::vector<double> defaultValues(const DeviceType &type) {
  std::vector<double> values;
  for (const ParameterInfo &parameter : type.description().parameters) {
    values.push_back(parameter.toNormalised(parameter.defaultValue));
  }
  return values;
}

std::vector<double> randomValues(const DeviceType &type, unsigned seed) {
  std::mt19937 random(seed);
  std::vector<double> values;
  for (const ParameterInfo &parameter : type.description().parameters) {
    values.push_back(parameter.highest() * static_cast<double>(random()) /
                     static_cast<double>(std::mt19937::max()));
  }
  return values;
}

Performance steady(const DeviceType &type, double sampleRate, double seconds,
                   double frequency) {
  const auto frames = static_cast<std::size_t>(sampleRate * seconds);
  Performance performance{
      .sampleRate = sampleRate,
      .input =
          {
              .left = std::vector<float>(frames),
              .right = std::vector<float>(frames),
          },
  };
  if (type.description().kind == DeviceKind::Instrument) {
    const double pitch = 69.0 + (12.0 * std::log2(frequency / 440.0));
    performance.events.push_back({
        .frame = 0,
        .body =
            NoteOn{
                .pitch = static_cast<std::uint8_t>(std::lround(pitch)),
                .velocity = 0.5F,
            },
    });
    return performance;
  }
  double frame = 0.0;
  for (auto [left, right] :
       std::views::zip(performance.input.left, performance.input.right)) {
    const double angle =
        2.0 * std::numbers::pi * frequency * frame / sampleRate;
    left = static_cast<float>(0.5 * std::sin(angle));
    right = static_cast<float>(0.5 * std::cos(angle));
    frame += 1.0;
  }
  return performance;
}

Performance busy(const DeviceType &type, std::size_t frames, unsigned seed) {
  std::mt19937 random(seed);
  Performance performance{
      .input =
          {
              .left = std::vector<float>(frames),
              .right = std::vector<float>(frames),
          },
  };
  if (type.description().kind == DeviceKind::Instrument) {
    // More notes at once than any test device has voices.
    for (std::size_t frame = 0; frame + 1 < frames; frame += frames / 16) {
      const auto pitch = static_cast<std::uint8_t>(36 + (random() % 60));
      performance.events.push_back({
          .frame = frame,
          .body = NoteOn{.pitch = pitch, .velocity = 0.8F},
      });
    }
    return performance;
  }
  for (auto *side : {&performance.input.left, &performance.input.right}) {
    for (float &sample : *side) {
      sample = (static_cast<float>(random() % 2001) / 1000.0F) - 1.0F;
    }
  }
  return performance;
}

double clickDb(const Stereo &audio, std::size_t from, std::size_t to) {
  double corner = 0.0;
  double largest = 1e-9;
  for (const auto *side : {&audio.left, &audio.right}) {
    for (std::size_t frame = from + 2; frame < to; ++frame) {
      const double now = side->at(frame);
      corner = std::max(corner, std::abs(now - (2.0 * side->at(frame - 1)) +
                                         side->at(frame - 2)));
      largest = std::max(largest, std::abs(now));
    }
  }
  return 20.0 * std::log10((corner / largest) + 1e-12);
}

namespace {

/// The corner of the waveform that ends on `frame`: its second difference.
double cornerAt(const std::vector<float> &side, std::size_t frame) {
  return std::abs(side.at(frame) - (2.0 * side.at(frame - 1)) +
                  side.at(frame - 2));
}

/// The sharpest corner of `side` within `reach` frames of each one.
std::vector<double> sharpestAround(const std::vector<float> &side,
                                   std::size_t reach) {
  std::vector<double> corners(side.size());
  for (std::size_t frame = 2; frame < side.size(); ++frame) {
    corners.at(frame) = cornerAt(side, frame);
  }
  std::vector<double> sharpest(side.size());
  for (std::size_t frame = 0; frame < side.size(); ++frame) {
    const std::size_t first = frame - std::min(frame, reach);
    const std::size_t last = std::min(frame + reach + 1, side.size());
    sharpest.at(frame) =
        std::ranges::max(std::span(corners).subspan(first, last - first));
  }
  return sharpest;
}

} // namespace

double addedClickDb(const Stereo &changed, const Stereo &without,
                    const Stereo &after, std::size_t begin, std::size_t end) {
  double largest = 1e-9;
  double apart = 0.0;
  const std::size_t settled = end - ((end - begin) / 8);
  for (const auto &[now, before, then] : {
           std::tie(changed.left, without.left, after.left),
           std::tie(changed.right, without.right, after.right),
       }) {
    for (std::size_t frame = begin; frame < end; ++frame) {
      const double sample = now.at(frame);
      largest = std::max({
          largest,
          std::abs(sample),
          static_cast<double>(std::abs(before.at(frame))),
          static_cast<double>(std::abs(then.at(frame))),
      });
      if (frame >= settled) {
        apart = std::max(apart, std::abs(sample - then.at(frame)));
      }
    }
  }
  constexpr std::size_t period = 480;
  const bool alike = apart < 1e-3 * largest;
  const std::size_t reach = alike ? 1 : period;
  // The same edge is sharper or less so by where it falls between samples.
  const double leeway = alike ? 1.0 : 1.5;
  double added = 0.0;
  for (const auto &[now, before, then] : {
           std::tie(changed.left, without.left, after.left),
           std::tie(changed.right, without.right, after.right),
       }) {
    const auto old = sharpestAround(before, reach);
    const auto future = sharpestAround(then, reach);
    for (std::size_t frame = begin; frame < end; ++frame) {
      const double usual = leeway * std::max(old.at(frame), future.at(frame));
      added = std::max(added, cornerAt(now, frame) - usual);
    }
  }
  return 20.0 * std::log10((added / largest) + 1e-12);
}

double levelDb(const Stereo &audio, std::size_t from) {
  double sum = 0.0;
  for (const auto *side : {&audio.left, &audio.right}) {
    for (const float sample : std::span(*side).subspan(from)) {
      sum += static_cast<double>(sample) * sample;
    }
  }
  const auto count = 2.0 * static_cast<double>(audio.left.size() - from);
  return 10.0 * std::log10((sum / count) + 1e-20);
}

MeasuredLevel measuredLevel(const Stereo &audio, double sampleRate,
                            std::size_t from) {
  constexpr double pieceSeconds = 3.0 / 110.0;
  const double piece = pieceSeconds * sampleRate;
  const auto pieces = static_cast<std::size_t>(
      static_cast<double>(audio.left.size() - from) / piece);
  std::vector<double> levels;
  for (std::size_t index = 0; index < pieces; ++index) {
    const auto first =
        from + static_cast<std::size_t>(piece * static_cast<double>(index));
    const auto count = static_cast<std::size_t>(piece);
    const auto cut = [&](const std::vector<float> &side) {
      const auto part = std::span(side).subspan(first, count);
      return std::vector<float>(part.begin(), part.end());
    };
    levels.push_back(
        levelDb({.left = cut(audio.left), .right = cut(audio.right)}, 0));
  }
  const auto count = static_cast<double>(levels.size());
  const double mean = std::ranges::fold_left(levels, 0.0, std::plus{}) / count;
  double squares = 0.0;
  for (const double level : levels) {
    squares += (level - mean) * (level - mean);
  }
  return {.db = mean, .error = std::sqrt(squares / (count - 1.0) / count)};
}

double difference(const Stereo &audio, std::size_t from, const Stereo &other,
                  std::size_t otherFrom) {
  double largest = 0.0;
  for (const auto &[one, two] :
       {std::tie(audio.left, other.left), std::tie(audio.right, other.right)}) {
    for (const auto &[a, b] : std::views::zip(
             std::span(one).subspan(from), std::span(two).subspan(otherFrom))) {
      largest = std::max(largest, std::abs(static_cast<double>(a) - b));
    }
  }
  return largest;
}

bool wellFormed(const Stereo &audio) {
  const auto good = [](float sample) {
    return sample == 0.0F || std::isnormal(sample);
  };
  return std::ranges::all_of(audio.left, good) &&
         std::ranges::all_of(audio.right, good);
}

float peak(const Stereo &audio, std::size_t from) {
  float largest = 0.0F;
  for (const auto *side : {&audio.left, &audio.right}) {
    for (const float sample : std::span(*side).subspan(from)) {
      largest = std::max(largest, std::abs(sample));
    }
  }
  return largest;
}

} // namespace lina::dsp::testing
