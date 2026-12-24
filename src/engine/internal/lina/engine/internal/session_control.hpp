// SPDX-License-Identifier: GPL-3.0-or-later
//
// How session requests reach the audio thread, and how each track's session
// state comes back (docs/design/13-architecture.md, "What flows back, and
// how").
//
// Requests. The message thread posts requests for one or more tracks at once
// (a scene launch is one post for every track). A post makes a new table of
// the latest request of every track, never changed once made, and publishes
// it by storing one atomic pointer. The thread that runs the device takes
// the newest table at the start of every block, before the playback graph
// runs, with the marking scheme of the sequencer (sequencer.hpp): it marks
// the table in use and checks that it is still the newest, and the message
// thread frees every table but the newest and the marked one at every post.
// Every player of the block then reads that same table, whichever thread it
// runs on: what one post asks of several tracks is seen by all of them in
// the same block, and so lands on the same boundary. Nothing is allocated,
// locked or freed on the audio thread, and it never waits.
//
// State. Each track's player keeps a LaneDriver: the track's scheduler
// (session_lane.hpp), which it advances once per block, and the state the
// block left, published through a seqlock that the message thread reads as
// often as once per frame of the interface. Reading may retry while a block
// writes; the audio thread never waits for it.
//
// A lane made after requests were posted (its track added again by an undo,
// or a project set anew) starts at the latest serial: no request posted
// before it existed reaches it. The requests of tracks that are gone are
// taken out of the table (forget(), clear()).
//
// Renders (Engine::renderOffline()) ignore the session: while rendering()
// is set, every lane plays its arrangement and leaves its own state, and
// what it publishes, as they were.
#ifndef LINA_ENGINE_INTERNAL_SESSION_CONTROL_HPP
#define LINA_ENGINE_INTERNAL_SESSION_CONTROL_HPP

#include "lina/engine/internal/seqlock.hpp"
#include "lina/engine/internal/session_lane.hpp"
#include "lina/model/ids.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace lina::engine::internal {

class SessionControl {
public:
  /// A request for one track; its serial is given by post().
  struct Post {
    model::TrackId track;
    LaneIntent intent;
  };

  // --- Message thread ---

  /// Publishes the requests, each replacing the track's last, and returns
  /// the serial the last of them was given. An empty post publishes nothing
  /// and returns the latest serial.
  std::uint64_t post(std::span<const Post> posts);
  /// The serial of the latest request; 0 before the first.
  [[nodiscard]] std::uint64_t latestSerial() const { return serial_; }
  /// Takes the requests of tracks that are gone out of the table.
  void forget(std::span<const model::TrackId> tracks);
  /// Takes every request out of the table.
  void clear();
  /// While set, blocks are a render: lanes play the arrangement and keep
  /// their state.
  void setRendering(bool rendering) { rendering_.store(rendering); }
  /// How many tables are kept, the newest included.
  [[nodiscard]] std::size_t tablesKept() const { return tables_.size(); }

  // --- The thread that runs the device ---

  /// Takes the newest table for the block about to run.
  void beginBlock() [[clang::nonblocking]];

  // --- Any thread that runs a player in the block ---

  /// The track's request in the table of the block, or null.
  [[nodiscard]] const LaneIntent *intentFor(model::TrackId track) const
      [[clang::nonblocking]];
  /// The latest serial when the table of the block was made: every request
  /// up to it is in that table, or was replaced or forgotten.
  [[nodiscard]] std::uint64_t blockSerial() const [[clang::nonblocking]];
  [[nodiscard]] bool rendering() const [[clang::nonblocking]] {
    return rendering_.load(std::memory_order_relaxed);
  }

private:
  struct Table {
    std::uint64_t serial{0};
    /// Sorted by track.
    std::vector<std::pair<model::TrackId, LaneIntent>> lanes;
  };

  /// Makes `table` the newest.
  void publish(std::unique_ptr<Table> table);
  void retire();

  // Message thread.
  std::vector<std::unique_ptr<const Table>> tables_;
  std::uint64_t serial_{0};

  std::atomic<const Table *> current_{nullptr};
  std::atomic<const Table *> inUse_{nullptr};
  /// The table of the block that runs; the same as inUse_.
  std::atomic<const Table *> block_{nullptr};
  std::atomic<bool> rendering_{false};
};

/// One track's scheduler, as its player holds it.
class LaneDriver {
public:
  /// Main thread, before a playback graph holds the player: where the
  /// track's requests come from. Requests posted before this are not for
  /// it.
  void attach(const SessionControl &control, model::TrackId track) {
    control_ = &control;
    track_ = track;
    lane_.seed(control.latestSerial());
  }
  [[nodiscard]] model::TrackId track() const { return track_; }

  /// Message thread: the state the last block left. May retry while a
  /// block writes it; never makes the audio thread wait.
  [[nodiscard]] LaneState state() const;

  /// Audio thread: the plan of one block (SessionLane::advance()), with the
  /// track's request of the block; publishes the state it leaves.
  const LanePlan &advance(const LaneBlock &block, const TimeMap &time,
                          std::span<const SlotClipTiming> clips)
      [[clang::nonblocking]];

private:
  const SessionControl *control_{nullptr};
  model::TrackId track_;
  SessionLane lane_;
  /// The plan of a render block.
  LanePlan renderPlan_;
  WordSeqlock<13> published_;
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_SESSION_CONTROL_HPP
