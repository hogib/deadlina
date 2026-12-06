// SPDX-License-Identifier: GPL-3.0-or-later
//
// How audio leaves the engine, one block at a time, and how the playhead gets
// back to the message thread.
//
// Both kinds of device go through the engine's hosted device interface
// (Tracktion's HostedAudioDeviceInterface, the engine's one audio device as
// far as Tracktion is concerned). The manual device calls it from process(),
// on the message thread; a system device calls it from its own thread, in
// the callback the sound system gives it. Either way the call is
// BlockRunner::runBlock(), so the two produce the same samples for the same
// blocks.
//
// After each block the runner writes down where the engine's own playhead
// (Tracktion's tracktion::graph::PlayHead, which the audio thread moves and
// which keeps its musical place across a change of tempo) has got to, and
// publishes that through a seqlock. The audio thread never waits for the
// message thread: it writes without waiting and reads with a single try.
// The message thread retries a read only while the audio thread is in the
// middle of a write.
//
// The start of a run is told the other way, also through a seqlock: play()
// numbers each run and publishes the number with its start frame after it
// has started the engine's transport. A block that sees the new number began
// after the transport was started, and Tracktion applies a start position at
// the beginning of the block that follows the call, so that block played
// from the start frame. A block that saw the old number (or found the
// request half-written) may or may not have; until a block of the new run
// has been published, the message thread reports the start frame.
//
// The playhead object belongs to the engine's playback context, which is
// made at the first play() or the first opening of a system device, and
// lives as long as the Engine. Tracktion frees
// a playback context of its own accord only for things LINA never does
// (rendering through its own renderer, low-latency monitoring, "end to end",
// removing a track with an enabled input), so the pointer the runner keeps
// stays valid while a device runs.
#ifndef LINA_ENGINE_INTERNAL_BLOCK_RUNNER_HPP
#define LINA_ENGINE_INTERNAL_BLOCK_RUNNER_HPP

#include "lina/engine/engine.hpp"

#include <tracktion_engine/tracktion_engine.h>
#include <tracktion_graph/tracktion_graph.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace lina::engine::internal {

/// Four 64-bit words that one thread writes and another reads, always all
/// four from the same write. One writer at a time. Writing never waits.
/// tryLoad() never waits either: it gives nothing while a write is under
/// way, which is what the device's thread uses. load() tries until it gets
/// a whole write; only the message thread uses it.
class Seqlock {
public:
  using Words = std::array<std::uint64_t, 4>;

  void store(const Words &words) [[clang::nonblocking]];
  [[nodiscard]] std::optional<Words> tryLoad() const [[clang::nonblocking]];
  [[nodiscard]] Words load() const [[clang::nonblocking]];

  /// store() is beginStore(), the words, endStore(). Apart, they let a test
  /// hold a write open, as a writer that is preempted half-way does.
  void beginStore() [[clang::nonblocking]];
  void endStore() [[clang::nonblocking]];

private:
  std::atomic<std::uint64_t> sequence_{0};
  std::array<std::atomic<std::uint64_t>, 4> words_{};
};

/// Runs the engine's blocks for whichever device is open and keeps the
/// playhead. Set up and taken down on the message thread while no device
/// thread calls it.
class BlockRunner {
public:
  static constexpr int channelCount = Engine::outputChannelCount;

  /// Blocks go through `host` from now on, at most `blockSize` frames each
  /// (larger ones are split), and the audible frame lags the processed one
  /// by `outputLatency`.
  void attach(tracktion::HostedAudioDeviceInterface &host, int blockSize,
              std::int64_t outputLatency);
  /// Forgets the device, and the playhead goes back to the start.
  void detach();

  /// Message thread: playback has just been started at `startFrame`, and
  /// `head` is the engine's playhead.
  void startRun(const tracktion::graph::PlayHead *head,
                std::int64_t startFrame);

  /// The thread that runs the device: one block of `frames` frames, at most
  /// the block size, written into the engine's two channels.
  ///
  /// Not marked real-time: it runs Tracktion's processing, whose own locks
  /// and allocations RealtimeSanitizer would report (doc 14). What LINA
  /// does here around that call is marked: publish() and the seqlocks.
  void runBlock(std::span<float *const, channelCount> channels, int frames);

  /// The thread that runs the device: `frames` frames for a device whose
  /// output channels are `outputs`, in blocks of at most the block size.
  /// The engine's two channels go to the first two outputs; any further
  /// output gets silence, and a null output is left alone. With `mute`
  /// every output gets silence, though the blocks still run. Not marked
  /// real-time, as runBlock().
  void render(std::span<float *const> outputs, int frames, bool mute);

  /// Message thread. `playing` is whether the transport plays.
  [[nodiscard]] Playhead playhead(bool playing) const;

  /// The run requests that play() publishes, for a test that holds a write
  /// of one open.
  [[nodiscard]] Seqlock &runRequests() { return requested_; }

private:
  void publish(const Seqlock::Words &request, int frames)
      [[clang::nonblocking]];
  void copyOut(std::span<float *const> outputs, int offset, int frames,
               bool mute) const [[clang::nonblocking]];

  tracktion::HostedAudioDeviceInterface *host_ = nullptr;
  int blockSize_ = 0;
  std::int64_t outputLatency_ = 0;
  /// The engine's two channels of one block, for a system device.
  std::vector<float> scratch_;
  juce::MidiBuffer midi_;

  // Written by the message thread, read by the device's.
  std::atomic<const tracktion::graph::PlayHead *> head_{nullptr};
  /// The run and its start frame.
  Seqlock requested_;
  // The message thread's own copy of the same.
  std::uint64_t run_ = 0;
  std::int64_t start_ = 0;

  // The device thread's own. The last run request read whole: a block that
  // finds a write under way goes on with it, and sees the new run one
  // block late, which only delays when the playhead first moves.
  Seqlock::Words request_{};
  std::uint64_t seenRun_ = 0;
  std::int64_t frame_ = 0;
  std::int64_t processed_ = 0;
  std::uint64_t blocks_ = 0;

  /// Written by the device's thread: the run, its frame, the frames
  /// processed in it while playing, and the blocks run. The frames
  /// processed are counted from the start frame by the engine's own
  /// position at the run's first block, so a block that was already under
  /// way when play() started the run, and played from the start frame, is
  /// counted too.
  Seqlock published_;
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_BLOCK_RUNNER_HPP
