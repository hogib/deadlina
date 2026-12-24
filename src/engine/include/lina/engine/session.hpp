// SPDX-License-Identifier: GPL-3.0-or-later
//
// The state of the session as the engine plays it
// (docs/design/05-session-workflow.md): which slot clip each track plays,
// which launch or stop waits for its boundary, and which tracks have their
// arrangement suspended. It is engine state, never part of the document: the
// interface reads it once per frame (docs/design/13-architecture.md, "What
// flows back, and how").
#ifndef LINA_ENGINE_SESSION_HPP
#define LINA_ENGINE_SESSION_HPP

#include "lina/model/ids.hpp"
#include "lina/model/time.hpp"

#include <cstdint>
#include <optional>

namespace lina::engine {

/// One track's part of the session, as the audio thread last left it.
struct TrackSession {
  model::TrackId track;
  /// The track's arrangement does not play: a slot clip started on it since
  /// the track last went back to the arrangement (doc 05, "Session and
  /// arrangement on the same track").
  bool suspended = false;
  /// The slot clip that plays, and the tick it was launched on: its start
  /// position plays there.
  std::optional<model::ClipId> playing;
  model::TickPosition launchedAt;
  /// A launch waiting for its boundary, or a stop of the clip that plays.
  /// At most one of the two.
  std::optional<model::ClipId> queuedLaunch;
  bool queuedStop = false;
  /// Where the launch or stop takes effect, once the audio thread has taken
  /// the request; empty before.
  std::optional<model::TickPosition> boundary;
  /// The slot clip that starts again when the transport next starts (doc
  /// 05, "Transport stop and restart").
  std::optional<model::ClipId> remembered;
  /// A slot whose recording waits for its boundary (or, while stopped, for
  /// the next start): the slot is "record queued" (doc 05).
  std::optional<model::SlotId> recordQueued;
  /// What records now, since a tick: a slot, or the arrangement.
  std::optional<model::SlotId> recordingSlot;
  bool recordingArrangement = false;
  model::TickPosition recordingSince{};
  /// The slot recording ends at `boundary`, and its clip plays from there.
  bool recordEnding = false;
  /// A slot whose recorded clip plays from `launchedAt` as soon as it is in
  /// the slot.
  std::optional<model::SlotId> awaiting;
  /// Every session request numbered up to this (Engine::sessionRequests())
  /// has reached the track's player, whether or not it was for the track;
  /// 0 before its first block.
  std::uint64_t request = 0;

  friend bool operator==(const TrackSession &, const TrackSession &) = default;
};

} // namespace lina::engine

#endif // LINA_ENGINE_SESSION_HPP
