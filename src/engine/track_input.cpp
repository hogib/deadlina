// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/track_input.hpp"

#include "lina/engine/internal/audio_player.hpp"
#include "lina/engine/internal/session_cues.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <utility>

namespace lina::engine::internal {

namespace te = tracktion;

namespace {

/// The longest block a plugin is handed (docs/design/11, "Audio", rule 7).
constexpr std::size_t longestBlock = 4'096;

} // namespace

TrackInputPlugin::TrackInputPlugin(const te::PluginCreationInfo &info)
    : Plugin(info), silence_(longestBlock, 0.0F) {}

TrackInputPlugin::~TrackInputPlugin() {
  // Whatever was being recorded ends with the track.
  capture_.abort(recorder_.latest().get());
  notifyListenersOfDeletion();
}

juce::ValueTree TrackInputPlugin::create() {
  return te::createValueTree(te::IDs::PLUGIN, te::IDs::type, xmlTypeName);
}

void TrackInputPlugin::attach(const LiveControl &live,
                              const SessionCuePlugin &cues,
                              const AudioPlayerPlugin &player) {
  live_ = &live;
  cues_ = &cues;
  player_ = &player;
}

void TrackInputPlugin::initialise(const te::PluginInitialisationInfo &info) {
  sampleRate_.store(info.sampleRate);
  recorder_.retire();
}

void TrackInputPlugin::initialiseWithoutStopping(
    [[maybe_unused]] const te::PluginInitialisationInfo &info) {
  recorder_.retire();
}

void TrackInputPlugin::deinitialise() {
  // No graph holds the plugin: the audio thread does not run it. What was
  // being recorded ends here (a device closed, a render, a new run), and
  // the next graph's blocks are counted afresh.
  gain_ = 0.0F;
  capture_.abort(recorder_.latest().get());
  cursor_ = {};
  recorder_.retire();
}

std::array<const float *, 2> TrackInputPlugin::inputFor(
    const TrackInputSettings &settings, const InputBlock &block,
    const InputCursor::Part &part, std::int64_t frames) const noexcept
    [[clang::nonblocking]] {
  // Silence where the device has none, and for a call the block does not
  // cover whole.
  std::array<const float *, 2> input{silence_.data(), silence_.data()};
  const auto available = block.audio.size();
  if (settings.kind != TrackInputSettings::Kind::Audio ||
      settings.channel >= available || part.frames < frames) {
    return input;
  }
  const auto from = static_cast<std::size_t>(part.offset);
  const auto length = static_cast<std::size_t>(block.frames);
  const auto channel = [&](std::size_t index) {
    return std::span(*std::next(block.audio.begin(),
                                static_cast<std::ptrdiff_t>(index)),
                     length)
        .subspan(from)
        .data();
  };
  input.at(0) = channel(settings.channel);
  input.at(1) = settings.stereo && settings.channel + 1 < available
                    ? channel(settings.channel + 1)
                    : input.at(0);
  return input;
}

void TrackInputPlugin::record(const CueBlock &cued, const InputBlock &block,
                              std::int64_t offset, std::int64_t frames,
                              std::span<const float *const> input) noexcept
    [[clang::nonblocking]] {
  // Nothing to do on a track that cannot record, or while nothing records.
  TakeRecorder *recorder = recorder_.take();
  if (recorder == nullptr ||
      (cued.plan.recordCount == 0 && capture_.active() == 0)) {
    recorder_.release();
    return;
  }
  const TakeCapture::Block where{
      .timelineStart = cued.timelineStart,
      .deviceStart = block.deviceFrame + offset,
      .length = frames,
      .playing = cued.plan.playing,
  };
  capture_.begin(recorder, where, cued.plan.recordEvents(),
                 live_->latency().audio,
                 static_cast<std::uint32_t>(input.size()), cued.time);
  capture_.captureAudio(*recorder, where, input);
  capture_.finish(*recorder, where);
  recorder_.release();
}

void TrackInputPlugin::monitor(const tracktion::PluginRenderContext &context,
                               std::int64_t frames, float target,
                               const std::array<const float *, 2> &input,
                               double sampleRate) noexcept
    [[clang::nonblocking]] {
  auto *buffer = context.destBuffer;
  const auto step =
      static_cast<float>(1.0 / std::max(1.0, fadeSeconds * sampleRate));
  const auto count = static_cast<std::size_t>(frames);
  // A track's buffer is stereo; were it not, its one channel would get both.
  const int last = buffer->getNumChannels() - 1;
  const std::span left(buffer->getWritePointer(0, context.bufferStartSample),
                       count);
  const std::span right(
      buffer->getWritePointer(std::min(1, last), context.bufferStartSample),
      count);
  auto inLeft = std::span(input.at(0), count).begin();
  auto inRight = std::span(input.at(1), count).begin();
  auto outRight = right.begin();
  for (float &out : left) {
    gain_ = target > gain_ ? std::min(target, gain_ + step)
                           : std::max(target, gain_ - step);
    out += gain_ * *inLeft++;
    *outRight++ += gain_ * *inRight++;
  }
}

void TrackInputPlugin::applyToBuffer(const te::PluginRenderContext &context)
    [[clang::nonblocking]] {
  const double sampleRate = sampleRate_.load(std::memory_order_relaxed);
  // No longer than the longest block (docs/design/11, "Audio", rule 7).
  const auto frames =
      std::min(static_cast<std::int64_t>(context.bufferNumSamples),
               static_cast<std::int64_t>(silence_.size()));
  if (cues_ == nullptr) {
    return;
  }
  const InputBlock &block = live_->block();
  const InputCursor::Part part = cursor_.next(block, frames);
  const TrackInputSettings settings = cues_->inputSettings();
  const CueBlock &cued = cues_->lastBlock();
  const bool rendering = live_->rendering();
  const std::array<const float *, 2> input =
      inputFor(settings, block, part, frames);
  if (!rendering) {
    record(cued, block, part.offset, frames,
           std::span(input).first(input.at(1) != input.at(0) ? 2 : 1));
  }
  // Heard unless a clip sounds on the track: the player, just before, says
  // whether one did in this block.
  const float target =
      hearsInput(settings, player_->activeVoices() > 0, rendering) ? 1.0F
                                                                   : 0.0F;
  if (target == 0.0F && gain_ == 0.0F) {
    return;
  }
  monitor(context, frames, target, input, sampleRate);
}

} // namespace lina::engine::internal
