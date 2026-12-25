// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/block_runner.hpp"

#include <algorithm>
#include <cstddef>

namespace lina::engine::internal {

namespace {

// The words of a run request and of a published playhead.
constexpr std::size_t runWord = 0;
constexpr std::size_t startWord = 1;
constexpr std::size_t countInWord = 2;
constexpr std::size_t countInTicksWord = 3;
constexpr std::size_t countInPhaseWord = 4;
constexpr std::size_t frameWord = 1;
constexpr std::size_t processedWord = 2;
constexpr std::size_t blocksWord = 3;
constexpr std::size_t countInLeftWord = 4;

std::uint64_t toWord(std::int64_t value) [[clang::nonblocking]] {
  return static_cast<std::uint64_t>(value);
}

std::int64_t fromWord(std::uint64_t word) [[clang::nonblocking]] {
  return static_cast<std::int64_t>(word);
}

} // namespace

void BlockRunner::attach(tracktion::HostedAudioDeviceInterface &host,
                         int blockSize, std::int64_t outputLatency) {
  host_ = &host;
  blockSize_ = blockSize;
  outputLatency_ = outputLatency;
  scratch_.assign(static_cast<std::size_t>(channelCount) *
                      static_cast<std::size_t>(blockSize),
                  0.0F);
  silence_.assign(static_cast<std::size_t>(blockSize), 0.0F);
}

void BlockRunner::detach() {
  host_ = nullptr;
  blockSize_ = 0;
  outputLatency_ = 0;
  scratch_.clear();
  silence_.clear();
  head_.store(nullptr);
  run_ = 0;
  start_ = 0;
  countIn_ = 0;
  requested_.store({});
  request_ = {};
  seenRun_ = 0;
  frame_ = 0;
  processed_ = 0;
  blocks_ = 0;
  countInRun_ = 0;
  countInLeft_ = 0;
  countInPlayed_ = 0;
  countInLength_ = 0;
  moveToStart_ = false;
  deviceFrame_ = 0;
  // Input blocks go on being numbered across devices: a plugin that read
  // part of the last block of one device must not take the first block of
  // the next for it.
  published_.store({});
}

void BlockRunner::startRun(tracktion::graph::PlayHead *head,
                           std::int64_t startFrame, const CountInRun &countIn) {
  head_.store(head, std::memory_order_release);
  ++run_;
  start_ = startFrame;
  countIn_ = countIn.frames;
  requested_.store({
      run_,
      toWord(startFrame),
      toWord(countIn.frames),
      toWord(countIn.ticks),
      toWord(countIn.phaseTicks),
  });
}

void BlockRunner::runBlock(std::span<float *const, channelCount> channels,
                           int frames, std::span<const float *const> inputs,
                           std::span<const LiveMidiEvent> midi) {
  // Read before the block: a run that is new here was started before the
  // block began (see the header). One try, never a wait.
  if (const auto request = requested_.tryLoad()) {
    request_ = *request;
  }
  // Published before any block runs (setClicks()).
  const ClickPlan &plan = *clicks_.take();
  auto *head = head_.load(std::memory_order_acquire);
  const bool rolling = head != nullptr && head->isPlaying();
  const bool rendering = rendering_.load(std::memory_order_relaxed);
  const std::int64_t delay = compensatedDelay_.load(std::memory_order_relaxed);
  if (request_.at(runWord) != countInRun_) {
    // A new run takes up its count-in.
    countInRun_ = request_.at(runWord);
    countInLeft_ = fromWord(request_.at(countInWord));
    countInLength_ = countInLeft_;
    countInTicks_ = fromWord(request_.at(countInTicksWord));
    countInPhase_ = fromWord(request_.at(countInPhaseWord));
    countInPlayed_ = 0;
    rolled_ = 0;
    moveToStart_ = false;
  }
  if (!rolling) {
    // Stopped: no count-in goes on, nor do clicks that were held back.
    countInLeft_ = 0;
    countInPlayed_ = 0;
  }
  // The count-in: the graph runs with every player holding its clips, so
  // live input is heard; the clicks go on top.
  const std::int64_t countingIn = std::min<std::int64_t>(countInLeft_, frames);
  if (countingIn > 0) {
    const auto part =
        runPart(channels, frames, 0, countingIn, true, inputs, midi);
    addClicks(plan, part, countingIn, countInPlayed_ - delay, 0, countInPhase_,
              countInTicks_);
    countInPlayed_ += countingIn;
    countInLeft_ -= countingIn;
    // The engine's playhead moved on through the count-in: the first block
    // after it plays from the start frame.
    moveToStart_ = countInLeft_ == 0;
    heldFrames_ = countingIn;
  }
  const auto rest = static_cast<int>(frames - countingIn);
  if (rest > 0) {
    if (moveToStart_) {
      // The next block's reference position follows the last held block's;
      // the position set here is the last held block's start, so that the
      // next one starts on the start frame.
      head->overridePosition(fromWord(request_.at(startWord)) - heldFrames_);
      moveToStart_ = false;
    }
    const auto part =
        runPart(channels, frames, countingIn, rest, false, inputs, midi);
    addMetronome(plan, part, rest, rolling ? head : nullptr, rendering, delay);
  }
  publish(request_, rest);
  clicks_.release();
}

std::array<float *, BlockRunner::channelCount>
BlockRunner::runPart(std::span<float *const, channelCount> channels, int frames,
                     std::int64_t first, std::int64_t length, bool held,
                     std::span<const float *const> inputs,
                     std::span<const LiveMidiEvent> midi) {
  const auto from = static_cast<std::size_t>(first);
  const auto whole = static_cast<std::size_t>(frames);
  const std::array<float *, channelCount> part{
      std::span(channels.front(), whole).subspan(from).data(),
      std::span(channels.back(), whole).subspan(from).data(),
  };
  const std::size_t inputCount = std::min(inputs.size(), maxInputs);
  for (std::size_t channel = 0; channel < inputCount; ++channel) {
    inputPointers_.at(channel) =
        std::span(
            *std::next(inputs.begin(), static_cast<std::ptrdiff_t>(channel)),
            whole)
            .subspan(from)
            .data();
  }
  // The MIDI of the part, timed from its start.
  std::size_t kept = 0;
  for (const LiveMidiEvent &event :
       midi.first(std::min(midi.size(), midiScratch_.size()))) {
    if (event.offset >= first && event.offset < first + length) {
      LiveMidiEvent moved = event;
      moved.offset -= first;
      midiScratch_.at(kept++) = moved;
    }
  }
  live_->setHeld(held);
  runGraph(part, static_cast<int>(length),
           std::span(inputPointers_).first(inputCount),
           std::span(midiScratch_).first(kept));
  return part;
}

void BlockRunner::runGraph(std::span<float *const, channelCount> channels,
                           int frames, std::span<const float *const> inputs,
                           std::span<const LiveMidiEvent> midi) {
  live_->setBlock({
      .number = ++inputBlocks_,
      .deviceFrame = deviceFrame_,
      .frames = frames,
      .audio = inputs,
      .midi = midi,
  });
  session_->beginBlock();
  juce::AudioBuffer<float> block(channels.data(), channelCount, frames);
  // The hosted device hands its MIDI output back in this buffer; none of it
  // is meant as the next block's input.
  midi_.clear();
  host_->processBlock(block, midi_);
  deviceFrame_ += frames;
}

void BlockRunner::addMetronome(const ClickPlan &plan,
                               std::span<float *const, channelCount> channels,
                               int frames,
                               const tracktion::graph::PlayHead *rolling,
                               bool rendering, std::int64_t delay)
    [[clang::nonblocking]] {
  if (rendering) {
    return;
  }
  // The last click of a count-in rings on into the music.
  const auto clickLength =
      static_cast<std::int64_t>(plan.sounds->accent.size());
  if (countInPlayed_ > 0 &&
      countInPlayed_ - delay < countInLength_ + clickLength) {
    addClicks(plan, channels, frames, countInPlayed_ - delay, 0, countInPhase_,
              countInTicks_);
    countInPlayed_ += frames;
  }
  if (rolling == nullptr) {
    return;
  }
  // The frames at the start of the block that come before the run's first.
  const std::int64_t early =
      std::clamp<std::int64_t>(delay - rolled_, 0, frames);
  rolled_ += frames;
  if (!plan.enabled) {
    return;
  }
  const std::int64_t start = rolling->referenceSamplePositionToTimelinePosition(
      rolling->getReferenceSampleRange().getStart());
  const auto whole = static_cast<std::size_t>(frames);
  const auto skipped = static_cast<std::size_t>(early);
  const std::array<float *, channelCount> heard{
      std::span(channels.front(), whole).subspan(skipped).data(),
      std::span(channels.back(), whole).subspan(skipped).data(),
  };
  addClicks(plan, heard, frames - early, start - delay + early, 0, 0,
            INT64_MAX);
}

void BlockRunner::render(std::span<float *const> outputs,
                         std::span<const float *const> inputs, int frames,
                         bool mute) {
  const auto size = static_cast<std::size_t>(blockSize_);
  const std::array<float *, channelCount> channels{
      scratch_.data(),
      std::span(scratch_).subspan(size).data(),
  };
  std::array<const float *, maxInputs> pointers{};
  const std::size_t inputCount = std::min(inputs.size(), maxInputs);
  for (int done = 0; done < frames;) {
    const int count = std::min(blockSize_, frames - done);
    for (std::size_t channel = 0; channel < inputCount; ++channel) {
      const float *input =
          *std::next(inputs.begin(), static_cast<std::ptrdiff_t>(channel));
      pointers.at(channel) =
          input == nullptr ? silence_.data()
                           : std::span(input, static_cast<std::size_t>(frames))
                                 .subspan(static_cast<std::size_t>(done))
                                 .data();
    }
    runBlock(channels, count, std::span(pointers).first(inputCount));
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

void BlockRunner::publish(const WordSeqlock<5>::Words &request, int frames)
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
  if (frames > 0 && head != nullptr && head->isPlaying()) {
    // Where the block just run ends, on the engine's timeline.
    frame_ = head->referenceSamplePositionToTimelinePosition(
        head->getReferenceSampleRange().getEnd());
    // At the run's first block, counted from the start frame: a block under
    // way when the run started may have played from it already.
    processed_ = first ? std::max<std::int64_t>(frames, frame_ - start)
                       : processed_ + frames;
  }
  published_.store({
      seenRun_,
      toWord(frame_),
      toWord(processed_),
      blocks_,
      toWord(countInLeft_),
  });
}

Playhead BlockRunner::playhead(bool playing) const {
  const WordSeqlock<5>::Words published = published_.load();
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
          0, frame - std::min(outputLatency_ + compensatedDelay_.load(
                                                   std::memory_order_relaxed),
                              processed)),
      .blocks = published.at(blocksWord),
      .countIn = current ? fromWord(published.at(countInLeftWord)) : countIn_,
  };
}

} // namespace lina::engine::internal
