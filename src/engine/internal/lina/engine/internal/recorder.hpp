// SPDX-License-Identifier: GPL-3.0-or-later
//
// Recording on the audio thread (docs/design/05, "Recording into slots"; 06,
// "Recording into the arrangement"; 08, "Recording"; 11, "Audio", rule 6).
//
// The track's scheduler says where a take starts and ends (record events of
// its plan, session_lane.hpp), on frames of the timeline. A TakeCapture turns
// that into what is captured, counted on the device's frames, which go on
// whether the transport plays or not:
//   - Placement. What the musician plays against frame f of the timeline
//     arrives at an input `latency` device frames after the engine produced
//     f (the output's delay, the musician, the input's delay; for MIDI the
//     output's delay only). So a take that starts on frame f captures from
//     `latency` frames after f was produced, and runs for as many frames as
//     the timeline played between its start and its end. Its tail is
//     captured after its end, also when the transport has stopped there.
//   - MIDI messages are kept when the moment they stand for lies within the
//     take, and stamped with the tick of that moment.
// What is captured goes into the track's TakeRecorder: rings made on the main
// thread, emptied by the RecordingWriter (recording_writer.hpp) on another
// thread. A ring that is full loses what does not fit, and the take says how
// much.
#ifndef LINA_ENGINE_INTERNAL_RECORDER_HPP
#define LINA_ENGINE_INTERNAL_RECORDER_HPP

#include "lina/engine/internal/live_control.hpp"
#include "lina/engine/internal/session_lane.hpp"
#include "lina/engine/internal/spsc_ring.hpp"
#include "lina/engine/internal/time_map.hpp"
#include "lina/model/ids.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

namespace lina::engine::internal {

/// Where a take starts or ends, as the writer is told.
struct TakeMark {
  enum class Kind : std::uint8_t { Start, End };
  Kind kind{Kind::Start};
  /// Numbers the track's takes, from 1.
  std::uint64_t take{0};
  /// Start: the tick it starts on, the slot (unassigned for the
  /// arrangement), the channels and the rate of its audio.
  std::int64_t tick{0};
  model::SlotId slot;
  std::uint32_t channels{0};
  double sampleRate{0.0};
  /// Start: the tempo it starts at, in hundredths of a beat per minute, for
  /// a take whose end never comes.
  std::int32_t tempo{0};
  /// End: the tick it ends on, whether its slot plays it next, and how many
  /// frames (audio, silence in place of lost frames included) or messages
  /// (MIDI) it holds, besides those lost.
  bool thenPlay{false};
  std::uint64_t count{0};
  std::uint64_t lost{0};
  /// End: the take was cut short where its capture ended (its track went,
  /// its device closed), before the end it was meant to have.
  bool cutShort{false};
};

/// Up to `capacity` frames of one take, interleaved.
struct AudioChunk {
  static constexpr std::size_t maxFrames = 64;
  static constexpr std::size_t maxChannels = 2;
  std::uint64_t take{0};
  std::uint32_t frames{0};
  /// Frames of silence before these: frames lost to a full ring, kept in
  /// place so that the rest of the take stays where it was played.
  std::uint64_t silenceBefore{0};
  std::array<float, maxFrames * maxChannels> samples{};
};

/// One MIDI message of one take, at the tick it stands for.
struct MidiRecord {
  std::uint64_t take{0};
  std::int64_t tick{0};
  std::array<std::uint8_t, 3> bytes{};
};

/// The rings of one audio or MIDI track. Made on the main thread; the audio
/// thread pushes, the writer pops.
class TakeRecorder {
public:
  /// Seconds of audio the ring holds before it loses frames.
  static constexpr double ringSeconds = 10.0;
  static constexpr std::size_t midiCapacity = 16'384;
  static constexpr std::size_t markCapacity = 64;

  /// Rings for an audio track at `sampleRate`, or for a MIDI track.
  TakeRecorder(model::TrackId track, bool audio, double sampleRate);

  [[nodiscard]] model::TrackId track() const { return track_; }
  [[nodiscard]] bool isAudio() const { return audio_; }
  [[nodiscard]] double sampleRate() const { return sampleRate_; }

  [[nodiscard]] SpscRing<TakeMark> &marks() { return marks_; }
  [[nodiscard]] SpscRing<AudioChunk> &audio() { return audioRing_; }
  [[nodiscard]] SpscRing<MidiRecord> &midi() { return midiRing_; }

private:
  SpscRing<TakeMark> marks_{markCapacity};
  SpscRing<AudioChunk> audioRing_;
  SpscRing<MidiRecord> midiRing_;
  model::TrackId track_;
  bool audio_;
  double sampleRate_;
};

/// One track's takes as the audio thread follows them.
class TakeCapture {
public:
  /// The most takes one track follows at once: the tail of some while the
  /// next starts.
  static constexpr std::size_t maxTakes = 4;

  /// One block, on the timeline and on the device, and whether the
  /// transport plays it. An end that lies outside a block that plays (the
  /// transport stopped, or started again without a stop between) lies where
  /// the last block that played ended.
  struct Block {
    std::int64_t timelineStart{0};
    std::int64_t deviceStart{0};
    std::int64_t length{0};
    bool playing{true};
  };

  /// Takes the record events of the block's plan, in order. `channels` is
  /// what a take that starts records (0 for MIDI); `time` places the block's
  /// frames in ticks. The recorder may be null, when nothing can be
  /// recorded: takes are then not followed.
  void begin(TakeRecorder *recorder, const Block &block,
             std::span<const RecordEvent> events, std::int64_t latency,
             std::uint32_t channels, const TimeMap &time) noexcept
      [[clang::nonblocking]];

  /// The block's audio for the takes that capture in it: one or two
  /// channels, each the block's length.
  void captureAudio(TakeRecorder &recorder, const Block &block,
                    std::span<const float *const> channels) noexcept
      [[clang::nonblocking]];

  /// One MIDI message that arrived on device frame `deviceFrame`.
  void captureMidi(TakeRecorder &recorder, const TimeMap &time,
                   std::int64_t deviceFrame,
                   const std::array<std::uint8_t, 3> &bytes) noexcept
      [[clang::nonblocking]];

  /// After the block: says End for every take captured whole by the end of
  /// it.
  void finish(TakeRecorder &recorder, const Block &block) noexcept
      [[clang::nonblocking]];

  /// Takes being followed: started and not yet captured whole.
  [[nodiscard]] std::size_t active() const noexcept [[clang::nonblocking]];

  /// The capture ends here, whatever its takes were meant to do: when the
  /// playback graph that ran it is gone (a device closed, a render) or its
  /// track goes. Says End for every take, as far as it got and marked cut
  /// short where it was not over, into `current`, the track's rings, when
  /// those are the rings the takes were followed in (otherwise the writer
  /// ends them when it lets the old rings go). Main thread, while no graph
  /// runs the capture.
  void abort(TakeRecorder *current) noexcept;

private:
  static constexpr std::int64_t open = INT64_MAX;

  struct Take {
    bool used{false};
    std::uint64_t number{0};
    /// The device frame the take's start was produced on, and its end
    /// (open until known); the delay it is placed by.
    std::int64_t start{0};
    std::int64_t end{open};
    std::int64_t latency{0};
    std::int64_t timelineStart{0};
    std::int64_t endTick{0};
    bool thenPlay{false};
    std::uint32_t channels{0};
    std::uint64_t captured{0};
    std::uint64_t lost{0};
    /// Lost frames whose silence the next chunk carries.
    std::uint64_t silence{0};
    /// The chunk being filled.
    AudioChunk chunk;
  };

  void endNewest(const Block &block, const RecordEvent &event) noexcept
      [[clang::nonblocking]];
  void startTake(TakeRecorder &recorder, const Block &block,
                 const RecordEvent &event, std::int64_t latency,
                 std::uint32_t channels) noexcept [[clang::nonblocking]];
  static void flushChunk(TakeRecorder &recorder, Take &take) noexcept
      [[clang::nonblocking]];
  /// Puts what is left of a take into the rings and says End.
  static bool end(TakeRecorder &recorder, Take &take, bool cutShort) noexcept
      [[clang::nonblocking]];

  std::array<Take, maxTakes> takes_{};
  std::uint64_t nextNumber_{1};
  /// The device frame where the last block that played ended.
  std::int64_t playedTo_{0};
  /// The rings the takes are followed in.
  TakeRecorder *recorder_{nullptr};
  /// How the last block placed frames in ticks.
  TimeMap time_{model::Tempo{}, 48'000.0};
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_RECORDER_HPP
