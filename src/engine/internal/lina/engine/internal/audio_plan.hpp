// SPDX-License-Identifier: GPL-3.0-or-later
//
// What an audio clip plays, worked out from the document alone: the plain
// part of LINA's own audio player (audio_player.hpp). Nothing here touches
// a file or the engine.
//
// A clip's material is a stream of file frames. The clip's warp map says
// which sample of the file belongs to which content position, by straight
// lines between markers and beyond the outer ones.
//   - The stream starts at the sample at the clip's content start.
//   - Nothing outside the clip's region of the file is heard: positions are
//     held inside the region, and without a loop the stream ends with the
//     region.
//   - With the loop on, the loop is the stretch of file between the samples
//     at the loop's start and end. The stream reaches the loop end and
//     repeats the loop from there for ever. A content start at or behind the
//     loop end, and a loop that is empty in samples, mean no loop.
//   - Where the file does not run on cleanly from the loop's end to its
//     start, each repetition begins with a short equal-power crossfade from
//     what follows the loop end in the file (silence past the region) into
//     the loop start (docs/design/07-audio-clips-and-tempo-sync.md, "Looping
//     and playback range", 2).
//
// How fast the stream is read: a clip that follows the tempo reads its warp
// map's span of samples over the frames its span of ticks lasts at the
// project tempo; one that does not reads its file at the file's own speed.
// Either way the rate is one constant for the clip (R1 has one tempo):
//   - Direct: the rate is exactly one, and there is no transposition: the
//     file's samples are played as they are, bit for bit.
//   - Resampled: repitch mode, or a file at another rate than the device;
//     speed and pitch move together.
//   - Stretched: stretch mode with a speed change or a transposition. The
//     stretcher keeps the pitch while it changes the speed by
//     `stretchTempo`; the result is then read at `pitchRatio`, which moves
//     the pitch by the transposition (and converts the file's rate to the
//     device's). Transposition applies in stretch mode only
//     (docs/design/07-audio-clips-and-tempo-sync.md, "How the speed change
//     is done", 5).
//
// Every clip fades in and out over `edgeFadeSeconds` at its edges
// (docs/design/06-arrangement-workflow.md, "Clips in the arrangement", 5).
#ifndef LINA_ENGINE_INTERNAL_AUDIO_PLAN_HPP
#define LINA_ENGINE_INTERNAL_AUDIO_PLAN_HPP

#include "lina/engine/internal/time_map.hpp"
#include "lina/engine/internal/wide_math.hpp"
#include "lina/model/clip.hpp"
#include "lina/model/ids.hpp"

#include <cstdint>
#include <functional>
#include <limits>
#include <optional>

namespace lina::engine::internal {

/// The automatic fade at every edge of an audio clip.
inline constexpr double edgeFadeSeconds = 0.002;
/// The crossfade at a loop join that is not clean.
inline constexpr double loopCrossfadeSeconds = 0.004;
/// A join is clean when, on every channel, the loop's first sample differs
/// from the one that follows the loop end by no more than this.
inline constexpr float cleanJoinTolerance = 1.0e-3F;
/// The most file frames per output frame the player reads, and the least.
/// A clip that would need more plays at this rate and falls out of time.
inline constexpr double maxPlaybackRate = 32.0;
/// The range of speeds the stretcher is set up for.
inline constexpr double maxStretchTempo = 8.0;

inline constexpr std::int64_t endless =
    std::numeric_limits<std::int64_t>::max();

/// The parts of an audio clip that decide what it plays.
struct AudioClipContent {
  model::ClipExtent extent;
  model::LoopSettings loop;
  model::AudioContent audio;
  /// The sample rate of the file.
  std::uint32_t fileSampleRate{48'000};

  friend bool operator==(const AudioClipContent &,
                         const AudioClipContent &) = default;
};

/// The sample of the file that a warp map pins to a content position, to the
/// nearest sample. The map must hold at least two markers that increase in
/// ticks, which the document guarantees.
[[nodiscard]] std::int64_t sampleAt(const model::WarpMap &warp,
                                    model::TickPosition content);

/// A clip's material as one stream of file frames.
struct ClipStream {
  /// The file frame of stream frame 0.
  std::int64_t first{0};
  /// The end of the region: no frame from here on is heard.
  std::int64_t regionEnd{0};
  /// The loop, in file frames; no loop when the end is not past the start.
  std::int64_t loopStart{0};
  std::int64_t loopEnd{0};
  /// Frames of crossfade at the start of each repetition; 0 for a clean join.
  std::int64_t crossfade{0};
  /// The loop's exact place, in file frames times `loopScale`: where its
  /// first repetition starts, counted from `first`, and how long each one
  /// lasts. `loopStart` and `loopEnd` are the nearest frames to its ends,
  /// but its length need not be a whole number of frames: repetition k
  /// starts on the stream frame nearest (loopLead + k * loopLength) /
  /// loopScale, so the loop keeps to the clip's time however often it
  /// repeats, and plays from `loopStart` on until the next one starts.
  /// With no length here, the loop is `loopEnd - loopStart` frames long.
  Wide loopLead{0};
  Wide loopLength{0};
  Wide loopScale{1};

  [[nodiscard]] bool looped() const { return loopEnd > loopStart; }
  /// Stream frames before the stream ends: `endless` when it loops.
  [[nodiscard]] std::int64_t length() const {
    return looped() ? endless : regionEnd - first;
  }

  friend bool operator==(const ClipStream &, const ClipStream &) = default;
};

/// Where a frame of a stream comes from.
struct StreamTap {
  /// The file frame.
  std::int64_t frame{0};
  /// Inside a crossfade: the file frame that the loop end runs on into, or
  /// -1 when that lies past the region (silence). -1 outside crossfades.
  std::int64_t tail{-1};
  /// Inside a crossfade: frames since the join; -1 outside.
  std::int64_t intoJoin{-1};
  /// Stream frames, from this one on, that follow on frame by frame in the
  /// file and in the same state (inside or outside a crossfade).
  std::int64_t run{0};

  friend bool operator==(const StreamTap &, const StreamTap &) = default;
};

/// Frame `index` of the stream, which must be below its length.
[[nodiscard]] StreamTap locate(const ClipStream &stream,
                               std::int64_t index) noexcept;

/// The gains of a crossfade `into` frames after a join: of the loop start
/// coming in and of the tail going out. Equal power.
struct JoinGains {
  float in{1.0F};
  float out{0.0F};
};
[[nodiscard]] JoinGains joinGains(std::int64_t into,
                                  std::int64_t crossfade) noexcept;

enum class Rendering : std::uint8_t { Direct, Resampled, Stretched };

struct Playback {
  Rendering rendering{Rendering::Direct};
  /// File frames per output frame, on average.
  double rate{1.0};
  /// Stretched only: stretcher input frames per stretcher output frame.
  double stretchTempo{1.0};
  /// Stretched only: stretcher output frames per output frame.
  double pitchRatio{1.0};
  /// The clip's gain as a factor; exactly 0 at silence.
  float gain{1.0F};

  friend bool operator==(const Playback &, const Playback &) = default;
};

/// How the clip's stream is played at the tempo and device rate of `time`.
[[nodiscard]] Playback playbackFor(const AudioClipContent &clip,
                                   const TimeMap &time);

/// Says whether the file runs on cleanly from `loopEnd` to `loopStart`.
using JoinCheck =
    std::function<bool(std::int64_t loopStart, std::int64_t loopEnd)>;

/// What one clip plays, as the player needs it.
struct ClipPlan {
  model::ClipId clip;
  /// Changes whenever anything the plan holds changes, but the tempo
  /// (AudioPlayerPlugin, "Edits while playing"). Set by the projection.
  std::uint64_t revision{0};
  bool inSlot{false};
  /// Arrangement clips: the frames the clip covers, [start, end). Slot
  /// clips: start 0, and the end is the clip's length in frames, or
  /// `endless` when it loops.
  std::int64_t startFrame{0};
  std::int64_t endFrame{0};
  ClipStream stream;
  Playback playback;
  /// The length of the fade at each edge, in frames.
  std::int64_t fadeFrames{0};
  /// The file, as an index into the files of the plan it belongs to.
  std::size_t file{0};

  friend bool operator==(const ClipPlan &, const ClipPlan &) = default;
};

/// Plans a clip; empty when nothing of it can be heard (it lies behind the
/// engine's horizon, or starts past the end of its region). `joins` is
/// asked only for a loop. The clip loops when the session's scheduler says
/// it does (clipTiming): a loop shorter than a frame repeats one frame, and
/// one wholly outside the region repeats nothing, the stream ending in
/// silence there.
[[nodiscard]] std::optional<ClipPlan> planClip(model::ClipId id,
                                               const AudioClipContent &clip,
                                               const TimeMap &time, bool inSlot,
                                               const JoinCheck &joins);

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_AUDIO_PLAN_HPP
