// SPDX-License-Identifier: GPL-3.0-or-later
//
// The session's scheduler for one track (docs/design/05-session-workflow.md):
// what the track plays in each block, worked out on the audio thread from the
// requests the message thread posts and from where the block lies. It knows
// nothing of what a clip holds or how it sounds; a player of the track (the
// MIDI sequencer, an audio clip player) asks it once per block and plays the
// plan it returns.
//
// A block's plan is a list of segments, [from, to) in frames, together
// covering the block. Each says what the track plays there: its arrangement,
// one slot clip launched on a tick, or nothing. `begins` marks a segment whose
// source starts there afresh: a clip launched on its first frame, or the
// arrangement taken up again (after the transport starts, or by "back to
// arrangement"); an arrangement that begins chases the notes it holds across
// that frame (doc 08, "Playback", rule 3). Where the source of one segment
// differs from the one before, including across blocks, the player ends what
// the old source sounds on the first frame of the new one.
//
// Requests (LaneIntent). The message thread posts at most one per track at a
// time; a later one replaces one the audio thread has not taken. The lane
// takes a request the first block it sees it:
//   - While the transport plays:
//     - Launch: queued for the first boundary at or after the block's first
//       frame. Boundaries are the multiples of `gridTicks` from the start of
//       the arrangement (doc 04, "Quantisation grids", rules 1 to 3); 1 tick
//       stands for launch quantisation "none". Launching the clip that is
//       already queued changes nothing; launching the clip that plays
//       launches it again (doc 05, "Launching and stopping", rule 3). It
//       replaces a launch or stop queued before.
//     - Stop: the clip that plays stops at the next boundary. A launch that
//       is queued is cancelled at once (rule 5); with no clip playing,
//       nothing else happens.
//     - Back to arrangement: at once, on the block's first frame: the clip
//       that plays stops, a queued request is dropped, and the arrangement
//       begins.
//   - Posted while the transport was stopped (`forNextStart`), whether seen
//     while stopped or first when it starts: about the next start. Launch
//     makes its clip the one that starts then; stop forgets the clip that
//     would; back to arrangement does too, and ends the suspension.
//   - Posted while playing but seen first while stopped: a launch is
//     dropped, as a queued launch is when the transport stops; stop and back
//     to arrangement act as they do for the next start.
// At a boundary the clip that plays stops and the launched one starts, on
// the same frame, with nothing between (doc 05, rule 2). A launched clip
// suspends the track's arrangement until "back to arrangement"; stopping the
// clip, or its end, leaves the track silent (doc 05, "Session and
// arrangement on the same track"). A clip that does not loop ends after its
// length. A boundary is kept in ticks and placed on its frame anew in every
// block, so a change of tempo moves it with the music. A clip the track no
// longer has, or has in another slot than the one it was launched from,
// stops, if it plays, or is dropped, if it is queued, on the first frame of
// the next block (doc 05, "Editing in the session", rule 7).
//
// Transport (doc 05, "Transport stop and restart"). When the transport stops,
// the clip that plays is remembered, unless a stop of it was queued, and
// queued launches are dropped. When it starts, the remembered clip is
// launched on the first frame played; a track without one plays its
// arrangement unless it is suspended.
#ifndef LINA_ENGINE_INTERNAL_SESSION_LANE_HPP
#define LINA_ENGINE_INTERNAL_SESSION_LANE_HPP

#include "lina/engine/internal/session_pattern.hpp"
#include "lina/engine/internal/time_map.hpp"
#include "lina/model/ids.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace lina::engine::internal {

enum class LaneAction : std::uint8_t { Launch, Stop, BackToArrangement };

/// A request of the message thread for one track.
struct LaneIntent {
  /// Grows with every request; the lane takes each number once.
  std::uint64_t serial{0};
  LaneAction action{LaneAction::Stop};
  /// Launch only.
  model::ClipId clip;
  /// Launch and stop: boundaries are the multiples of this, at least 1.
  std::int64_t gridTicks{1};
  /// Posted while the transport was stopped.
  bool forNextStart{false};

  friend bool operator==(const LaneIntent &, const LaneIntent &) = default;
};

/// A slot clip the track has, as the scheduler needs to know it.
struct SlotClipTiming {
  model::ClipId clip;
  ClipTiming timing;
  /// The slot the clip is in: a clip moved to another slot is another
  /// clip to the scheduler (doc 05, "Editing in the session", rule 7).
  model::SlotId slot{};

  friend bool operator==(const SlotClipTiming &,
                         const SlotClipTiming &) = default;
};

enum class LaneSource : std::uint8_t { Silence, Arrangement, Clip };

struct LaneSegment {
  std::int64_t from{0};
  std::int64_t to{0};
  LaneSource source{LaneSource::Silence};
  /// Clip segments only: the clip, its place in the block's list of slot
  /// clips (SessionLane::advance()), and the tick it was launched on.
  model::ClipId clip;
  std::size_t clipIndex{0};
  std::int64_t launchTick{0};
  bool begins{false};

  friend bool operator==(const LaneSegment &, const LaneSegment &) = default;
};

/// One block as the lane sees it.
struct LaneBlock {
  std::int64_t start{0};
  std::int64_t length{0};
  bool playing{false};
  /// Playback begins with this block: the transport has been started. A
  /// block that plays without starting after one that did not play (a
  /// player made while playing) only goes on.
  bool starting{false};
};

struct LanePlan {
  /// A block holds at most three changes: an end, a launch, and the end of
  /// a clip launched in it.
  static constexpr std::size_t maxSegments = 4;

  /// False when the transport does not play: the plan is then one segment
  /// of silence, and the player ends everything.
  bool playing{false};
  std::array<LaneSegment, maxSegments> segments{};
  std::size_t count{0};

  [[nodiscard]] std::span<const LaneSegment> view() const
      [[clang::nonblocking]] {
    return std::span(segments).first(count);
  }
};

/// What the lane holds after a block.
struct LaneState {
  std::uint64_t serial{0};
  bool suspended{false};
  std::optional<model::ClipId> playing;
  std::int64_t launchTick{0};
  enum class Queued : std::uint8_t { None, Launch, Stop };
  Queued queued{Queued::None};
  model::ClipId queuedClip;
  std::optional<std::int64_t> boundaryTick;
  std::optional<model::ClipId> remembered;
  /// The latest serial of the requests the lane's last block could see
  /// (SessionControl::blockSerial()); set by LaneDriver.
  std::uint64_t seen{0};

  friend bool operator==(const LaneState &, const LaneState &) = default;
};

class SessionLane {
public:
  /// The plan of one block. `intent` is the request posted for the track,
  /// or null; `clips` are the track's slot clips, sorted by identity.
  const LanePlan &advance(const LaneIntent *intent, const LaneBlock &block,
                          const TimeMap &time,
                          std::span<const SlotClipTiming> clips)
      [[clang::nonblocking]];

  [[nodiscard]] LaneState state() const [[clang::nonblocking]];

  /// Requests up to `serial` are not for this lane. Before its first block.
  void seed(std::uint64_t serial) { serial_ = serial; }

private:
  struct Playing {
    model::ClipId clip;
    model::SlotId slot;
    std::int64_t launch{0};
  };
  struct Queued {
    LaneAction action{LaneAction::Launch};
    model::ClipId clip;
    std::int64_t grid{1};
    std::optional<std::int64_t> boundary;
    /// Launch: the slot the clip was in when the lane first met it.
    model::SlotId slot{};
  };

  void transportStopped() [[clang::nonblocking]];
  void takeWhileStopped(const LaneIntent &intent) [[clang::nonblocking]];
  void takeWhilePlaying(const LaneIntent &intent) [[clang::nonblocking]];
  /// What changes next from a frame on: the queued request, and the end
  /// of the clip that plays; and where that clip is in the list.
  struct Changes {
    std::optional<std::int64_t> queuedAt;
    std::optional<std::int64_t> endsAt;
    std::size_t entry{0};
  };

  void walk(std::int64_t start, std::int64_t end, const TimeMap &time,
            std::span<const SlotClipTiming> clips) [[clang::nonblocking]];
  [[nodiscard]] Changes changesFrom(std::int64_t cursor, const TimeMap &time,
                                    std::span<const SlotClipTiming> clips)
      [[clang::nonblocking]];
  /// The segment [from, to) of what plays now.
  [[nodiscard]] LaneSegment segment(std::int64_t from, std::int64_t to,
                                    std::size_t entry) [[clang::nonblocking]];
  void clipEnded() [[clang::nonblocking]];
  /// The queued request reaches its boundary.
  void take(const Queued &queued) [[clang::nonblocking]];
  void push(const LaneSegment &segment) [[clang::nonblocking]] {
    plan_.segments.at(plan_.count++) = segment;
  }

  std::uint64_t serial_{0};
  bool wasPlaying_{false};
  bool suspended_{false};
  /// The next segment begins afresh.
  bool begins_{false};
  std::optional<Playing> playing_;
  std::optional<Queued> queued_;
  std::optional<model::ClipId> remembered_;
  LanePlan plan_;
};

/// Where `clip` is among `clips`, sorted by identity, while it is in `slot`
/// (in any slot when `slot` is unassigned); nothing when it is not there.
[[nodiscard]] std::optional<std::size_t>
findSlotClip(std::span<const SlotClipTiming> clips, model::ClipId clip,
             model::SlotId slot = model::SlotId()) [[clang::nonblocking]];

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_SESSION_LANE_HPP
