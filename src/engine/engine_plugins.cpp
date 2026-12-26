// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/engine_plugins.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <ranges>
#include <span>
#include <utility>

namespace lina::engine::internal {

namespace te = tracktion;

namespace {

/// The longest block a plugin is handed (docs/design/11, "Audio", rule 7).
constexpr std::size_t longestBlock = 4'096;

} // namespace

StripGainPlugin::StripGainPlugin(const te::PluginCreationInfo &info)
    : Plugin(info) {}

StripGainPlugin::~StripGainPlugin() { notifyListenersOfDeletion(); }

juce::ValueTree StripGainPlugin::create() {
  return te::createValueTree(te::IDs::PLUGIN, te::IDs::type, xmlTypeName);
}

void StripGainPlugin::setGains(StereoGain gains) {
  wanted_.at(0).store(gains.left, std::memory_order_relaxed);
  wanted_.at(1).store(gains.right, std::memory_order_relaxed);
}

StereoGain StripGainPlugin::gains() const {
  return {
      .left = wanted_.at(0).load(std::memory_order_relaxed),
      .right = wanted_.at(1).load(std::memory_order_relaxed),
  };
}

StereoPeak StripGainPlugin::takePeaks() {
  return {
      .left = peaks_.at(0).exchange(0.0F, std::memory_order_relaxed),
      .right = peaks_.at(1).exchange(0.0F, std::memory_order_relaxed),
  };
}

void StripGainPlugin::setSource(const Ptr &source) {
  source_ = source;
  // Once, with the first plugin that needs it: later ones may come while the
  // audio thread writes it.
  if (source_->output_.front().empty()) {
    for (std::vector<float> &side : source_->output_) {
      side.assign(longestBlock, 0.0F);
    }
  }
}

void StripGainPlugin::initialise(const te::PluginInitialisationInfo &info) {
  rampFrames_ = std::llround(info.sampleRate * rampSeconds);
  sampleRate_.store(info.sampleRate);
  automation_.retire();
  jumpToTarget();
}

void StripGainPlugin::initialiseWithoutStopping(
    [[maybe_unused]] const te::PluginInitialisationInfo &info) {
  automation_.retire();
}

void StripGainPlugin::deinitialise() { jumpToTarget(); }

void StripGainPlugin::reset() { jumpToTarget(); }

void StripGainPlugin::jumpToTarget() [[clang::nonblocking]] {
  for (std::size_t side = 0; side < sideCount; ++side) {
    // The indices are below the size of the arrays, so at() never throws.
    target_.at(side) = wanted_.at(side).load(std::memory_order_relaxed);
    current_.at(side) = target_.at(side);
  }
  framesLeft_ = 0;
  restLeft_ = 0;
  followed_ = 0;
  fresh_ = true;
}

void StripGainPlugin::applyToBuffer(const te::PluginRenderContext &context)
    [[clang::nonblocking]] {
  if (context.destBuffer == nullptr) {
    return;
  }
  auto &buffer = *context.destBuffer;
  // No longer than the longest block (docs/design/11, "Audio", rule 7).
  const auto frameCount = std::min(
      static_cast<std::size_t>(context.bufferNumSamples), longestBlock);
  // A track's buffer is stereo (doc 09, "Signal flow of a track", rule 2).
  std::array<std::span<float>, sideCount> sides;
  const auto channels = static_cast<std::size_t>(buffer.getNumChannels());
  for (std::size_t side = 0; side < std::min(channels, sideCount); ++side) {
    sides.at(side) = {buffer.getWritePointer(static_cast<int>(side),
                                             context.bufferStartSample),
                      frameCount};
  }
  if (source_ != nullptr) {
    for (std::size_t side = 0; side < sideCount; ++side) {
      std::ranges::copy(
          std::span(source_->output_.at(side)).first(sides.at(side).size()),
          sides.at(side).begin());
    }
  }

  const GainAutomation *automation = automation_.take();
  if (automation != nullptr) {
    applyAutomation(*automation, context, sides);
  } else {
    if (std::exchange(followed_, 0) != 0) {
      // Back to the gains set by hand, from wherever the automation was.
      restLeft_ = 0;
      framesLeft_ = rampFrames_;
      for (std::size_t side = 0; side < sideCount; ++side) {
        target_.at(side) = wanted_.at(side).load(std::memory_order_relaxed);
      }
    }
    applySteady(sides);
  }
  automation_.release();
  fresh_ = false;
  measure(sides);

  if (!output_.front().empty()) {
    for (std::size_t side = 0; side < sideCount; ++side) {
      std::ranges::copy(sides.at(side), output_.at(side).begin());
    }
  }
}

void StripGainPlugin::measure(
    const std::array<std::span<float>, sideCount> &sides)
    [[clang::nonblocking]] {
  for (std::size_t side = 0; side < sideCount; ++side) {
    float peak = 0.0F;
    for (const float sample : sides.at(side)) {
      peak = std::max(peak, std::abs(sample));
    }
    // The one writer that raises it. Taken by the message thread in between,
    // the figure it took covers a peak that is not stored here.
    if (peak > peaks_.at(side).load(std::memory_order_relaxed)) {
      peaks_.at(side).store(peak, std::memory_order_relaxed);
    }
  }
}

void StripGainPlugin::applySteady(
    const std::array<std::span<float>, sideCount> &sides)
    [[clang::nonblocking]] {
  for (std::size_t side = 0; side < sideCount; ++side) {
    const float wanted = wanted_.at(side).load(std::memory_order_relaxed);
    if (wanted != target_.at(side)) {
      target_.at(side) = wanted;
      framesLeft_ = rampFrames_;
    }
  }
  if (framesLeft_ == 0) {
    current_ = target_;
  }
  // Both sides follow the same ramp, each from the state at the start of the
  // block.
  const auto startFramesLeft = framesLeft_;
  for (std::size_t side = 0; side < sideCount; ++side) {
    float gain = current_.at(side);
    std::int64_t left = startFramesLeft;
    for (float &sample : sides.at(side)) {
      if (left > 0) {
        gain += (target_.at(side) - gain) / static_cast<float>(left);
        --left;
      } else {
        gain = target_.at(side);
      }
      sample *= gain;
    }
    current_.at(side) = gain;
  }
  framesLeft_ = std::max<std::int64_t>(
      0, startFramesLeft - static_cast<std::int64_t>(sides.front().size()));
}

void StripGainPlugin::applyAutomation(
    const GainAutomation &automation, const te::PluginRenderContext &context,
    const std::array<std::span<float>, sideCount> &sides)
    [[clang::nonblocking]] {
  const auto count = static_cast<std::int64_t>(sides.front().size());
  // During a count-in the engine's timeline moves on, the music waits.
  const bool held = live_->held();
  const bool moves = context.isPlaying && !held;
  const std::int64_t start =
      held ? automation.time().frame(live_->runStartTick())
           : te::toSamples(context.editTime.getStart(),
                           sampleRate_.load(std::memory_order_relaxed));

  const bool runsOn = start == lastFrame_ || start == lastFrame_ + 1;
  if (!fresh_ && (automation.serial() != followed_ || !runsOn)) {
    // What the new gains would have been on the frame heard last: an edit
    // elsewhere in the arrangement leaves nothing over.
    const StereoGain now = automation.at(runsOn ? lastFrame_ : start);
    rest_ = {current_.at(0) - now.left, current_.at(1) - now.right};
    restLeft_ = rest_ == std::array{0.0F, 0.0F} ? 0 : rampFrames_;
  }
  followed_ = automation.serial();

  for (std::int64_t done = 0; done < count;) {
    const std::int64_t length =
        std::min(count - done, static_cast<std::int64_t>(chunkFrames));
    const auto size = static_cast<std::size_t>(length);
    const std::span left(std::span(scratch_.at(0)).first(size));
    const std::span right(std::span(scratch_.at(1)).first(size));
    if (moves) {
      automation.fill(start + done, left, right);
    } else {
      const StereoGain still = automation.at(start);
      std::ranges::fill(left, still.left);
      std::ranges::fill(right, still.right);
    }
    for (std::size_t side = 0; side < sideCount; ++side) {
      applyChunk(side,
                 sides.at(side).subspan(static_cast<std::size_t>(done), size));
    }
    restLeft_ = std::max<std::int64_t>(0, restLeft_ - length);
    done += length;
  }
  lastFrame_ = moves ? start + count - 1 : start;
}

void StripGainPlugin::applyChunk(std::size_t side, std::span<float> samples)
    [[clang::nonblocking]] {
  std::int64_t rest = restLeft_;
  for (auto [sample, gain] :
       std::views::zip(samples, std::span(scratch_.at(side)))) {
    if (rest > 0) {
      --rest;
      gain += rest_.at(side) * static_cast<float>(rest) /
              static_cast<float>(rampFrames_);
    }
    sample *= gain;
    current_.at(side) = gain;
  }
}

PlaceholderPlugin::PlaceholderPlugin(const te::PluginCreationInfo &info)
    : Plugin(info) {}

PlaceholderPlugin::~PlaceholderPlugin() { notifyListenersOfDeletion(); }

juce::ValueTree PlaceholderPlugin::create() {
  return te::createValueTree(te::IDs::PLUGIN, te::IDs::type, xmlTypeName);
}

void PlaceholderPlugin::initialise(
    [[maybe_unused]] const te::PluginInitialisationInfo &info) {}

void PlaceholderPlugin::deinitialise() {}

void PlaceholderPlugin::applyToBuffer(
    [[maybe_unused]] const te::PluginRenderContext &context)
    [[clang::nonblocking]] {}

} // namespace lina::engine::internal
