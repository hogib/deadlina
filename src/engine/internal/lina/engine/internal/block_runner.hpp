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
// Inputs. Each block's input (the device's input channels, the MIDI that
// arrived) goes to the LiveControl before the graph runs, with the count of
// the device's frames before it (live_control.hpp).
//
// Count-in and metronome (metronome.hpp). A run may start with a count-in.
// For its length the graph runs with every player of LINA's holding its
// clips (LiveControl::held()), so live input is heard, and the count-in's
// clicks go on top; the block is split where it ends. The engine's own
// playhead moves on through it, so the runner sets it back once
// (tracktion::graph::PlayHead::overridePosition, a public call, on the
// device's thread between two graph runs) for the first block after it to
// play from the start frame. The playhead reported stays on the start frame
// meanwhile. The metronome's clicks, when it is on, are added
// after the graph, on the beats of the block's stretch of the timeline. A
// render (setRendering()) gets neither.
//
// Delay compensation. When a device delays its track, Tracktion delays every
// other path to match, so what a block's stretch of the timeline sounds like
// leaves the graph that much later. The clicks, which do not go through the
// graph, are taken from as much earlier on the timeline, and none is heard
// before the first frame of the run comes out.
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
#include "lina/engine/internal/hand_off.hpp"
#include "lina/engine/internal/live_control.hpp"
#include "lina/engine/internal/metronome.hpp"
#include "lina/engine/internal/seqlock.hpp"
#include "lina/engine/internal/session_control.hpp"

#include <tracktion_engine/tracktion_engine.h>
#include <tracktion_graph/tracktion_graph.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace lina::engine::internal {

/// A count-in: its length in frames and ticks, and where in a bar it starts,
/// in ticks from the bar line before it.
struct CountInRun {
  std::int64_t frames{0};
  std::int64_t ticks{0};
  std::int64_t phaseTicks{0};
};

/// Runs the engine's blocks for whichever device is open and keeps the
/// playhead. Set up and taken down on the message thread while no device
/// thread calls it.
class BlockRunner {
public:
  static constexpr int channelCount = Engine::outputChannelCount;
  /// The most input channels a block hands on.
  static constexpr std::size_t maxInputs = 64;

  /// Every block takes the newest session requests of `session` before the
  /// playback graph runs (session_control.hpp), and hands its input to
  /// `live`.
  BlockRunner(SessionControl &session, LiveControl &live)
      : session_(&session), live_(&live) {}

  /// Blocks go through `host` from now on, at most `blockSize` frames each
  /// (larger ones are split), and the audible frame lags the processed one
  /// by `outputLatency`.
  void attach(tracktion::HostedAudioDeviceInterface &host, int blockSize,
              std::int64_t outputLatency);

  /// Message thread: what the metronome plays from the next block on. Set
  /// once before any block runs.
  void setClicks(std::shared_ptr<const ClickPlan> plan) {
    clicks_.publish(std::move(plan));
  }
  /// Message thread: while set, blocks are a render: no count-in, no
  /// metronome.
  void setRendering(bool rendering) { rendering_.store(rendering); }
  /// Forgets the device, and the playhead goes back to the start.
  void detach();

  /// Message thread: playback has just been started at `startFrame`, and
  /// `head` is the engine's playhead. The count-in comes first.
  void startRun(tracktion::graph::PlayHead *head, std::int64_t startFrame,
                const CountInRun &countIn = {});

  /// The thread that runs the device: one block of `frames` frames, at most
  /// the block size, written into the engine's two channels. `inputs` are
  /// the device's input channels for the block, and `midi` the MIDI that
  /// arrived in it, timed from its start.
  ///
  /// Not marked real-time: it runs Tracktion's processing, whose own locks
  /// and allocations RealtimeSanitizer would report (doc 14). What LINA
  /// does here around that call is marked: publish() and the seqlocks.
  void runBlock(std::span<float *const, channelCount> channels, int frames,
                std::span<const float *const> inputs = {},
                std::span<const LiveMidiEvent> midi = {});

  /// The thread that runs the device: `frames` frames for a device whose
  /// output channels are `outputs` and input channels `inputs`, in blocks of
  /// at most the block size. The engine's two channels go to the first two
  /// outputs; any further output gets silence, and a null output is left
  /// alone. With `mute` every output gets silence, though the blocks still
  /// run. Not marked real-time, as runBlock().
  void render(std::span<float *const> outputs,
              std::span<const float *const> inputs, int frames, bool mute);

  /// Message thread: the frames by which the playback graph delays everything
  /// it plays, to keep tracks aligned whose devices delay them (doc 09,
  /// "Delay compensation"). The clicks are held back by as much, and the
  /// audible frame lags by it.
  void setCompensatedDelay(std::int64_t frames) {
    compensatedDelay_.store(frames, std::memory_order_relaxed);
  }

  /// Message thread. `playing` is whether the transport plays.
  [[nodiscard]] Playhead playhead(bool playing) const;

  /// The run requests that play() publishes, for a test that holds a write
  /// of one open.
  [[nodiscard]] WordSeqlock<5> &runRequests() { return requested_; }

private:
  void publish(const WordSeqlock<5>::Words &request, int frames)
      [[clang::nonblocking]];
  /// Runs the graph for one block, or the part of it after a count-in.
  void runGraph(std::span<float *const, channelCount> channels, int frames,
                std::span<const float *const> inputs,
                std::span<const LiveMidiEvent> midi);
  /// Runs the graph for `length` frames from frame `first` of a block of
  /// `frames`, with the players holding their clips when `held`; returns
  /// the part's channels.
  std::array<float *, channelCount>
  runPart(std::span<float *const, channelCount> channels, int frames,
          std::int64_t first, std::int64_t length, bool held,
          std::span<const float *const> inputs,
          std::span<const LiveMidiEvent> midi);
  /// Adds the count-in's clicks that still sound, and the metronome's,
  /// after the graph has run a block, `delay` frames late as the graph's
  /// audio is. `rolling` is the playhead while the transport plays, null
  /// otherwise.
  void addMetronome(const ClickPlan &plan,
                    std::span<float *const, channelCount> channels, int frames,
                    const tracktion::graph::PlayHead *rolling, bool rendering,
                    std::int64_t delay) [[clang::nonblocking]];
  void copyOut(std::span<float *const> outputs, int offset, int frames,
               bool mute) const [[clang::nonblocking]];

  SessionControl *session_;
  LiveControl *live_;
  HandOff<const ClickPlan> clicks_;
  std::atomic<bool> rendering_{false};
  std::atomic<std::int64_t> compensatedDelay_{0};
  tracktion::HostedAudioDeviceInterface *host_ = nullptr;
  int blockSize_ = 0;
  std::int64_t outputLatency_ = 0;
  /// The engine's two channels of one block, for a system device.
  std::vector<float> scratch_;
  juce::MidiBuffer midi_;

  // Written by the message thread, read by the device's.
  std::atomic<tracktion::graph::PlayHead *> head_{nullptr};
  /// The run, its start frame and its count-in.
  WordSeqlock<5> requested_;
  // The message thread's own copy of the same.
  std::uint64_t run_ = 0;
  std::int64_t start_ = 0;
  std::int64_t countIn_ = 0;

  // The device thread's own. The last run request read whole: a block that
  // finds a write under way goes on with it, and sees the new run one
  // block late, which only delays when the playhead first moves.
  WordSeqlock<5>::Words request_{};
  std::uint64_t seenRun_ = 0;
  std::int64_t frame_ = 0;
  std::int64_t processed_ = 0;
  std::uint64_t blocks_ = 0;
  /// The run whose count-in has been taken up, the count-in's frames left
  /// and played, and its length.
  std::uint64_t countInRun_ = 0;
  std::int64_t countInLeft_ = 0;
  std::int64_t countInPlayed_ = 0;
  std::int64_t countInLength_ = 0;
  std::int64_t countInTicks_ = 0;
  std::int64_t countInPhase_ = 0;
  /// Frames the transport has rolled in the run since its count-in.
  std::int64_t rolled_ = 0;
  /// The count-in has just ended: the next part played starts the run.
  bool moveToStart_ = false;
  std::int64_t heldFrames_ = 0;
  /// MIDI of a block whose start was count-in, moved to the graph's part.
  std::array<LiveMidiEvent, LiveControl::maxMidiPerBlock> midiScratch_{};
  /// Silence for an input channel the device hands over as null.
  std::vector<float> silence_;
  /// The device's frames before the next block, and the blocks handed to
  /// the LiveControl.
  std::int64_t deviceFrame_ = 0;
  std::uint64_t inputBlocks_ = 0;
  /// The input channels of one block, offset into the device's buffers.
  std::array<const float *, maxInputs> inputPointers_{};

  /// Written by the device's thread: the run, its frame, the frames
  /// processed in it while playing, the blocks run and the count-in's frames
  /// left. The frames processed are counted from the start frame by the
  /// engine's own position at the run's first block, so a block that was
  /// already under way when play() started the run, and played from the
  /// start frame, is counted too.
  WordSeqlock<5> published_;
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_BLOCK_RUNNER_HPP
