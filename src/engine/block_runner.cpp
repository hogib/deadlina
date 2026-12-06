// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/block_runner.hpp"

#include <algorithm>
#include <cstddef>

namespace lina::engine::internal {

namespace {

// The words of a run request and of a published playhead.
constexpr std::size_t runWord = 0;
constexpr std::size_t startWord = 1;
constexpr std::size_t frameWord = 1;
constexpr std::size_t processedWord = 2;
constexpr std::size_t blocksWord = 3;

std::uint64_t toWord(std::int64_t value) [[clang::nonblocking]] {
  return static_cast<std::uint64_t>(value);
}

std::int64_t fromWord(std::uint64_t word) [[clang::nonblocking]] {
  return static_cast<std::int64_t>(word);
}

} // namespace

void Seqlock::beginStore() [[clang::nonblocking]] {
  sequence_.store(sequence_.load(std::memory_order_relaxed) + 1,
                  std::memory_order_relaxed);
  std::atomic_thread_fence(std::memory_order_release);
}

void Seqlock::endStore() [[clang::nonblocking]] {
  sequence_.store(sequence_.load(std::memory_order_relaxed) + 1,
                  std::memory_order_release);
}

void Seqlock::store(const Words &words) [[clang::nonblocking]] {
  beginStore();
  for (std::size_t index = 0; index < words.size(); ++index) {
    words_.at(index).store(words.at(index), std::memory_order_relaxed);
  }
  endStore();
}

std::optional<Seqlock::Words> Seqlock::tryLoad() const [[clang::nonblocking]] {
  Words words{};
  const std::uint64_t before = sequence_.load(std::memory_order_acquire);
  for (std::size_t index = 0; index < words.size(); ++index) {
    words.at(index) = words_.at(index).load(std::memory_order_relaxed);
  }
  std::atomic_thread_fence(std::memory_order_acquire);
  const std::uint64_t after = sequence_.load(std::memory_order_relaxed);
  // Whole: no write began or ended in between, and none was under way.
  if (((before ^ after) | (before & 1U)) != 0) {
    return std::nullopt;
  }
  return words;
}

Seqlock::Words Seqlock::load() const [[clang::nonblocking]] {
  for (;;) {
    if (const auto words = tryLoad()) {
      return *words;
    }
  }
}

void BlockRunner::attach(tracktion::HostedAudioDeviceInterface &host,
                         int blockSize, std::int64_t outputLatency) {
  host_ = &host;
  blockSize_ = blockSize;
  outputLatency_ = outputLatency;
  scratch_.assign(static_cast<std::size_t>(channelCount) *
                      static_cast<std::size_t>(blockSize),
                  0.0F);
}

void BlockRunner::detach() {
  host_ = nullptr;
  blockSize_ = 0;
  outputLatency_ = 0;
  scratch_.clear();
  head_.store(nullptr);
  run_ = 0;
  start_ = 0;
  requested_.store({});
  request_ = {};
  seenRun_ = 0;
  frame_ = 0;
  processed_ = 0;
  blocks_ = 0;
  published_.store({});
}

void BlockRunner::startRun(const tracktion::graph::PlayHead *head,
                           std::int64_t startFrame) {
  head_.store(head, std::memory_order_release);
  ++run_;
  start_ = startFrame;
  requested_.store({run_, toWord(startFrame), 0, 0});
}

void BlockRunner::runBlock(std::span<float *const, channelCount> channels,
                           int frames) {
  // Read before the block: a run that is new here was started before the
  // block began (see the header). One try, never a wait.
  if (const auto request = requested_.tryLoad()) {
    request_ = *request;
  }
  juce::AudioBuffer<float> block(channels.data(), channelCount, frames);
  // The hosted device hands its MIDI output back in this buffer; none of it
  // is meant as the next block's input.
  midi_.clear();
  host_->processBlock(block, midi_);
  publish(request_, frames);
}

void BlockRunner::render(std::span<float *const> outputs, int frames,
                         bool mute) {
  const auto size = static_cast<std::size_t>(blockSize_);
  const std::array<float *, channelCount> channels{
      scratch_.data(),
      std::span(scratch_).subspan(size).data(),
  };
  for (int done = 0; done < frames;) {
    const int count = std::min(blockSize_, frames - done);
    runBlock(channels, count);
    copyOut(outputs, done, count, mute);
    done += count;
  }
}

void BlockRunner::copyOut(std::span<float *const> outputs, int offset,
                          int frames, bool mute) const [[clang::nonblocking]] {
  const auto from = static_cast<std::size_t>(offset);
  const auto count = static_cast<std::size_t>(frames);
  const auto size = static_cast<std::size_t>(blockSize_);
  std::size_t channel = 0;
  for (float *output : outputs) {
    if (output != nullptr) {
      const auto target = std::span(output, from + count).subspan(from);
      if (!mute && channel < static_cast<std::size_t>(channelCount)) {
        const auto source =
            std::span(scratch_).subspan(channel * size).first(count);
        std::ranges::copy(source, target.begin());
      } else {
        std::ranges::fill(target, 0.0F);
      }
    }
    ++channel;
  }
}

void BlockRunner::publish(const Seqlock::Words &request, int frames)
    [[clang::nonblocking]] {
  ++blocks_;
  const std::uint64_t run = request.at(runWord);
  const std::int64_t start = fromWord(request.at(startWord));
  const bool first = run != seenRun_;
  if (first) {
    seenRun_ = run;
    frame_ = start;
    processed_ = 0;
  }
  const auto *head = head_.load(std::memory_order_acquire);
  if (head != nullptr && head->isPlaying()) {
    // Where the block just run ends, on the engine's timeline.
    frame_ = head->referenceSamplePositionToTimelinePosition(
        head->getReferenceSampleRange().getEnd());
    // At the run's first block, counted from the start frame: a block under
    // way when the run started may have played from it already.
    processed_ = first ? std::max<std::int64_t>(frames, frame_ - start)
                       : processed_ + frames;
  }
  published_.store({seenRun_, toWord(frame_), toWord(processed_), blocks_});
}

Playhead BlockRunner::playhead(bool playing) const {
  const Seqlock::Words published = published_.load();
  // Until the device has run a block of the current run, the run has not
  // started to move.
  const bool current = published.at(runWord) == run_;
  const std::int64_t frame =
      current ? fromWord(published.at(frameWord)) : start_;
  const std::int64_t processed =
      current ? fromWord(published.at(processedWord)) : 0;
  return {
      .playing = playing,
      .frame = frame,
      .audibleFrame = std::max<std::int64_t>(
          0, frame - std::min(outputLatency_, processed)),
      .blocks = published.at(blocksWord),
  };
}

} // namespace lina::engine::internal
