// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/stretcher.hpp"

#include <algorithm>
#include <assert.h> // NOLINT(modernize-deprecated-headers)
#include <cmath>
#include <limits>
#include <stddef.h> // NOLINT(modernize-deprecated-headers)
#include <stdexcept>
#include <stdlib.h> // NOLINT(modernize-deprecated-headers)
#include <string>
#include <tuple>
#include <vector>

#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wshadow"
#endif

// NOLINTBEGIN
namespace tracktion {
inline namespace engine {
#include <tracktion_engine/3rd_party/soundtouch/source/SoundTouch/TDStretch.h>
} // namespace engine
} // namespace tracktion
// NOLINTEND

#ifdef __clang__
#pragma clang diagnostic pop
#elifdef __GNUC__
#pragma GCC diagnostic pop
#endif

namespace lina::engine::internal {

namespace {

using tracktion::soundtouch::FIFOSampleBuffer;
using tracktion::soundtouch::TDStretch;

/// Room for what an overlap adds to a processing round beyond its batch.
constexpr std::int64_t slack = 1'024;

} // namespace

struct Stretcher::Engine {
  std::unique_ptr<TDStretch> stretch;
};

Stretcher::Stretcher(double sampleRate, double maxTempo)
    : engine_(std::make_unique<Engine>()), minTempo_(1.0 / maxTempo),
      maxTempo_(maxTempo) {
  engine_->stretch.reset(TDStretch::newInstance());
  TDStretch &stretch = *engine_->stretch;
  stretch.setChannels(channels);
  // Automatic sequence and seek lengths, which follow the speed; the
  // default overlap.
  stretch.setParameters(static_cast<int>(std::lround(sampleRate)), 0, 0, -1);

  // The most either buffer holds, worked out from the stretcher's own
  // figures across the whole range of speeds (Sizing in the header), and
  // made room for now.
  std::int64_t mostWaiting = 0;
  std::int64_t mostLeft = 0;
  std::int64_t leastWaiting = std::numeric_limits<std::int64_t>::max();
  std::int64_t leastSkip = std::numeric_limits<std::int64_t>::max();
  std::int64_t mostBatch = 0;
  constexpr int steps = 64;
  for (int step = 0; step <= steps; ++step) {
    const double tempo =
        minTempo_ *
        std::pow(maxTempo_ / minTempo_, static_cast<double>(step) / steps);
    stretch.setTempo(tempo);
    const std::int64_t waiting = stretch.getLatency();
    const std::int64_t skip = std::max(stretch.getInputSampleReq(), 1);
    mostWaiting = std::max(mostWaiting, waiting);
    mostLeft = std::max(mostLeft, waiting - skip);
    leastWaiting = std::min(leastWaiting, waiting);
    leastSkip = std::min(leastSkip, skip);
    mostBatch = std::max<std::int64_t>(mostBatch, stretch.getOutputBatchSize());
  }
  // Input: everything a processing round waits for, and a piece more.
  const std::int64_t input = mostWaiting + (std::int64_t{2} * chunk);
  // Output: a piece left unread, and the rounds one piece of input can set
  // off at the slowest speed on top of what was left waiting at another.
  const std::int64_t rounds =
      ((mostLeft + (std::int64_t{2} * chunk) - leastWaiting) / leastSkip) + 2;
  const std::int64_t output =
      (rounds * (mostBatch + slack)) + (std::int64_t{2} * chunk);
  auto &in = dynamic_cast<FIFOSampleBuffer &>(*stretch.getInput());
  auto &out = dynamic_cast<FIFOSampleBuffer &>(*stretch.getOutput());
  std::ignore = in.ptrEnd(static_cast<unsigned>(input));
  std::ignore = out.ptrEnd(static_cast<unsigned>(output));
  capacity_ = {.input = input, .output = output};
  stretch.clear();
  stretch.setTempo(1.0);
}

Stretcher::~Stretcher() = default;

std::int64_t Stretcher::restart(double tempo) noexcept [[clang::nonblocking]] {
  TDStretch &stretch = *engine_->stretch;
  stretch.clear();
  setTempo(tempo);
  // The stretcher's own figures at this speed (Alignment in the header).
  // With automatic settings it reports neither its sequence nor its seek
  // window; they follow from the overlap (worked out as the floating-point
  // TDStretch::calculateOverlapLength does), the batch and what a round
  // waits for.
  int rate = 0;
  int sequenceMs = 0;
  int seekMs = 0;
  int overlapMs = 0;
  stretch.getParameters(&rate, &sequenceMs, &seekMs, &overlapMs);
  std::int64_t overlap = std::max<std::int64_t>(
      static_cast<std::int64_t>(rate) * overlapMs / 1'000, 16);
  overlap -= overlap % 8;
  const std::int64_t batch = stretch.getOutputBatchSize();
  const std::int64_t sequence = batch + overlap;
  const std::int64_t seek =
      stretch.getLatency() -
      std::max<std::int64_t>(stretch.getInputSampleReq() + overlap, sequence);
  const double speed = std::clamp(tempo, minTempo_, maxTempo_);
  // How far the material runs ahead of its nominal place, in input frames,
  // swings between the join chosen in the seek window and what a sequence,
  // played at the file's own speed, gains or loses; the middle of the swing:
  const double middle = (static_cast<double>(seek) / 2.0) +
                        ((1.0 - speed) * static_cast<double>(batch) / 2.0);
  // Dropping D frames of the first sequence, which comes out unchanged,
  // moves everything after by D * (1 - speed) frames against the nominal
  // place and keeps the first frame the first one wanted.
  if (std::abs(1.0 - speed) < 1e-3) {
    return 0;
  }
  const auto firstSequence = static_cast<double>(sequence - (2 * overlap));
  return static_cast<std::int64_t>(
      std::llround(std::clamp(middle / (1.0 - speed), 0.0, firstSequence)));
}

void Stretcher::setTempo(double tempo) noexcept [[clang::nonblocking]] {
  engine_->stretch->setTempo(std::clamp(tempo, minTempo_, maxTempo_));
}

void Stretcher::put(std::span<const float> frames) noexcept
    [[clang::nonblocking]] {
  const auto count = static_cast<unsigned>(frames.size() / channels);
  engine_->stretch->putSamples(frames.data(), count);
}

std::int64_t Stretcher::ready() const noexcept [[clang::nonblocking]] {
  return engine_->stretch->numSamples();
}

std::int64_t Stretcher::take(std::span<float> frames) noexcept
    [[clang::nonblocking]] {
  const auto wanted = static_cast<unsigned>(frames.size() / channels);
  return engine_->stretch->receiveSamples(frames.data(), wanted);
}

} // namespace lina::engine::internal
