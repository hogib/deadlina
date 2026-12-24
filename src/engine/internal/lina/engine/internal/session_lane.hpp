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
//
// Recording (doc 05, "Recording into slots"; doc 06, "Recording into the
// arrangement"). The lane says where recording starts and ends, as record
// events of the plan, and plays a source of its own, Record, while it
// records: the track's players play nothing there, and what the track hears
// is its input. Where events are handed on, the recording itself is the
// recorder's (recorder.hpp).
//   - Record (a slot, of an armed track; the caller checks): queued for the
//     next boundary like a launch, and replaces a launch or stop queued
//     before. Recording the slot that records ends the recording at the next
//     boundary after the one it started on, and the slot then plays the new
//     clip from there: the lane waits for a clip to arrive in that slot and
//     plays it as launched on that boundary. Recording a slot whose record
//     is queued changes nothing.
//   - Stop ends a slot recording at the next boundary (nothing plays after
//     it), and cancels a queued record at once. A launch ends it on the
//     launch's boundary, back to arrangement at once.
//   - Posted while stopped, a record is about the next start: recording
//     starts on the first boundary of its grid at or after the run's start
//     tick (at once when the run starts on one).
//   - A track that is not armed ends a slot recording on the first frame of
//     the block and drops a record that waits, for a boundary or the next
//     start.
//   - Abandon (the engine's, for a recorded take that failed): a slot that
//     waits for its recorded clip stops waiting, and the arrangement takes
//     the track back.
//   - The arrangement records while the transport plays, the track is armed,
//     the record switch is on and the track plays its arrangement (it is not
//     suspended): from the run's start tick when the transport starts, or
//     from the first tick of a block that finds it so. It ends on the first
//     frame of a block that finds any of that no longer so, or where a slot
//     clip or slot recording takes over.
//   - When the transport stops, a recording ends where the last block played
//     ended; a queued record, and a slot waiting for its recorded clip, are
//     dropped.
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

enum class LaneAction : std::uint8_t {
  Launch,
  Stop,
  BackToArrangement,
  Record,
  /// The engine's own: the recorded clip a slot waits for will not come.
  Abandon,
};

/// A request of the message thread for one track.
struct LaneIntent {
  /// Grows with every request; the lane takes each number once.
  std::uint64_t serial{0};
  LaneAction action{LaneAction::Stop};
  /// Launch only.
  model::ClipId clip;
  /// Record and Abandon: the slot.
  model::SlotId slot{};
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

enum class LaneSource : std::uint8_t { Silence, Arrangement, Clip, Record };

/// Where a recording starts or ends, on a frame of a block.
struct RecordEvent {
  enum class Kind : std::uint8_t { Start, End };
  Kind kind{Kind::Start};
  std::int64_t frame{0};
  /// Start: the tick recording starts on. End: the tick it ends on.
  std::int64_t tick{0};
  /// The slot recorded into; unassigned for the arrangement.
  model::SlotId slot;
  /// End only: the slot plays its new clip from here.
  bool thenPlay{false};
  /// End only: the transport stopped, and the recording ends where the last
  /// block played ended, which `frame` gives on the timeline.
  bool atStop{false};
};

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
  /// The track is armed, and the arrangement's record switch is on.
  bool armed{false};
  bool arrangementRecord{false};
  /// The tick the run started on, for a block that starts.
  std::optional<std::int64_t> startTick;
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
  /// A block holds at most two ends and two starts of recordings: there is
  /// one recording at a time, so starts and ends take turns, and a request
  /// that ends a recording at once drops the one queued (advance()).
  static constexpr std::size_t maxRecordEvents = 4;
  std::array<RecordEvent, maxRecordEvents> records{};
  std::size_t recordCount{0};

  [[nodiscard]] std::span<const LaneSegment> view() const
      [[clang::nonblocking]] {
    return std::span(segments).first(count);
  }
  [[nodiscard]] std::span<const RecordEvent> recordEvents() const
      [[clang::nonblocking]] {
    return std::span(records).first(recordCount);
  }
};

/// What the lane holds after a block.
struct LaneState {
  std::uint64_t serial{0};
  bool suspended{false};
  std::optional<model::ClipId> playing;
  std::int64_t launchTick{0};
  /// Record: a recording waits for its boundary. EndRecord: the slot
  /// recording ends at the boundary and its clip plays.
  enum class Queued : std::uint8_t { None, Launch, Stop, Record, EndRecord };
  Queued queued{Queued::None};
  /// Record and EndRecord: the slot.
  model::SlotId queuedSlot{};
  model::ClipId queuedClip;
  std::optional<std::int64_t> boundaryTick;
  std::optional<model::ClipId> remembered;
  /// A slot to record into when the transport next starts.
  std::optional<model::SlotId> recordNext;
  /// What records now: a slot, or the arrangement, since a tick.
  std::optional<model::SlotId> recordingSlot;
  bool recordingArrangement{false};
  std::int64_t recordingSince{0};
  /// The slot whose recorded clip the track plays as soon as it is there.
  std::optional<model::SlotId> awaiting;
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
  /// The clip that plays. Unassigned while the lane waits for a recorded
  /// clip to arrive in `slot`.
  struct Playing {
    model::ClipId clip;
    model::SlotId slot;
    std::int64_t launch{0};
  };
  /// What the queue holds besides the requests: the end of a slot
  /// recording, with its clip played afterwards.
  enum class Pending : std::uint8_t { Launch, Stop, Record, EndRecord };
  struct Queued {
    Pending action{Pending::Launch};
    model::ClipId clip;
    std::int64_t grid{1};
    std::optional<std::int64_t> boundary;
    /// Launch: the slot the clip was in when the lane first met it. Record
    /// and EndRecord: the slot recorded into.
    model::SlotId slot{};
  };
  struct Recording {
    /// Unassigned for the arrangement.
    model::SlotId slot;
    std::int64_t since{0};
  };

  void transportStopped(const TimeMap &time) [[clang::nonblocking]];
  void takeWhileStopped(const LaneIntent &intent) [[clang::nonblocking]];
  void takeWhilePlaying(const LaneIntent &intent, std::int64_t frame,
                        const TimeMap &time) [[clang::nonblocking]];
  /// What changes next from a frame on: the queued request, and the end
  /// of the clip that plays; and where that clip is in the list.
  struct Changes {
    std::optional<std::int64_t> queuedAt;
    std::optional<std::int64_t> endsAt;
    std::size_t entry{0};
  };

  void walk(const LaneBlock &block, std::int64_t end, const TimeMap &time,
            std::span<const SlotClipTiming> clips) [[clang::nonblocking]];
  [[nodiscard]] Changes changesFrom(std::int64_t cursor, const TimeMap &time,
                                    std::span<const SlotClipTiming> clips)
      [[clang::nonblocking]];
  /// The segment [from, to) of what plays now.
  [[nodiscard]] LaneSegment segment(std::int64_t from, std::int64_t to,
                                    std::size_t entry) [[clang::nonblocking]];
  void clipEnded() [[clang::nonblocking]];
  /// The queued request reaches its boundary, on `frame`.
  void take(const Queued &queued, std::int64_t frame) [[clang::nonblocking]];
  /// Starts or ends the arrangement's recording at the block's start, as
  /// the block asks.
  void followArrangementRecord(const LaneBlock &block, const TimeMap &time)
      [[clang::nonblocking]];
  /// A record asked for while playing.
  void takeRecord(model::SlotId slot, std::int64_t grid) [[clang::nonblocking]];
  /// The transport starts with a record waiting for it.
  void startRecordNext(const LaneBlock &block, const TimeMap &time)
      [[clang::nonblocking]];
  /// The track is not armed in this block.
  void disarmed(std::int64_t frame, const TimeMap &time) [[clang::nonblocking]];
  /// The slot waiting for its recorded clip stops waiting.
  void abandon(model::SlotId slot) [[clang::nonblocking]];
  void startRecording(model::SlotId slot, std::int64_t frame, std::int64_t tick)
      [[clang::nonblocking]];
  void endRecording(std::int64_t frame, std::int64_t tick, bool thenPlay)
      [[clang::nonblocking]];
  [[nodiscard]] bool recordingSlot() const [[clang::nonblocking]] {
    return recording_.has_value() && recording_->slot.assigned();
  }
  void record(const RecordEvent &event) [[clang::nonblocking]] {
    plan_.records.at(plan_.recordCount++) = event;
  }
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
  std::optional<model::SlotId> recordNext_;
  std::int64_t recordNextGrid_{1};
  std::optional<Recording> recording_;
  /// Where the last block played ended.
  std::int64_t playedTo_{0};
  LanePlan plan_;
};

/// Where `clip` is among `clips`, sorted by identity, while it is in `slot`
/// (in any slot when `slot` is unassigned); nothing when it is not there.
[[nodiscard]] std::optional<std::size_t>
findSlotClip(std::span<const SlotClipTiming> clips, model::ClipId clip,
             model::SlotId slot = model::SlotId()) [[clang::nonblocking]];

/// Where the clip in `slot` is among `clips`; nothing when the slot has none.
[[nodiscard]] std::optional<std::size_t>
findClipInSlot(std::span<const SlotClipTiming> clips, model::SlotId slot)
    [[clang::nonblocking]];

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_SESSION_LANE_HPP
