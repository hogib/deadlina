// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_BRIDGE_PLAYBACK_HPP
#define LINA_BRIDGE_PLAYBACK_HPP

#include "lina/model/change_set.hpp"
#include "lina/model/project.hpp"
#include "lina/model/time.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace lina::bridge {

/// What the interface reads of the transport once per frame
/// (docs/design/13-architecture.md, "What flows back, and how").
struct PlaybackState {
  bool playing{false};
  /// Where playback is now, in the document's musical time. Meaningful
  /// while playing; the interface keeps the playhead itself while stopped.
  model::TickPosition position;

  friend bool operator==(const PlaybackState &,
                         const PlaybackState &) = default;
};

/// What a slot shows (docs/design/05-session-workflow.md, "Slot and clip
/// states"). The record states are not reached before recording is built.
enum class SlotState : std::uint8_t {
  Empty,
  Stopped,
  Queued,
  Playing,
  Stopping,
  RecordQueued,
  Recording,
};

struct SlotView {
  model::SlotId slot;
  SlotState state{SlotState::Empty};
  /// While the clip plays (Playing, Stopping, and Queued when it was
  /// launched again): where in its content it plays now, for showing its
  /// progress. Only while the transport plays.
  std::optional<model::TickPosition> position;

  friend bool operator==(const SlotView &, const SlotView &) = default;
};

struct TrackSessionView {
  model::TrackId track;
  /// The track's arrangement is suspended by the session (doc 05, "Session
  /// and arrangement on the same track").
  bool suspended{false};
  /// One per scene, in scene order.
  std::vector<SlotView> slots;

  friend bool operator==(const TrackSessionView &,
                         const TrackSessionView &) = default;
};

/// What the interface reads of the session once per frame.
struct SessionView {
  /// The audio and MIDI tracks, in the project's order.
  std::vector<TrackSessionView> tracks;
  /// Some track is suspended: "back to arrangement" is shown (doc 05,
  /// "Session and arrangement on the same track", rule 4).
  bool anySuspended{false};

  friend bool operator==(const SessionView &, const SessionView &) = default;
};

/// What the interface needs of the playback engine. The application gives
/// the interface an EnginePlayback; interface tests give it a fake.
///
/// Everything is called on the main thread. The document is never handed
/// over: each call gets the project as it is at that moment, and nothing is
/// read back from the engine into it.
class Playback {
public:
  Playback() = default;
  Playback(const Playback &) = delete;
  Playback &operator=(const Playback &) = delete;
  Playback(Playback &&) = delete;
  Playback &operator=(Playback &&) = delete;
  virtual ~Playback() = default;

  /// Plays `project` from now on, built anew. Relative media paths are
  /// looked for in `mediaFolder`, an absolute path.
  virtual void setProject(const model::Project &project,
                          const std::filesystem::path &mediaFolder) = 0;

  /// Follows one edit: `changes` is what the document returned, `project`
  /// the document after it. Every change set is passed on, in order.
  virtual void applyChanges(const model::Project &project,
                            const model::ChangeSet &changes) = 0;

  /// True when there is an output to play to.
  [[nodiscard]] virtual bool hasOutput() const = 0;

  /// Starts playback at `from`. Needs an output (std::logic_error
  /// otherwise).
  virtual void play(const model::Project &project,
                    model::TickPosition from) = 0;

  /// Stops playback. Does nothing when stopped.
  virtual void stop() = 0;

  [[nodiscard]] virtual PlaybackState
  state(const model::Project &project) const = 0;

  /// Why the output stopped playing by itself (a sound device that failed
  /// or went away), told once per loss: the next call gives nothing until
  /// the output is lost again. Asked when state() says playback stopped
  /// without being told to.
  [[nodiscard]] virtual std::optional<std::string> takeOutputLoss() = 0;

  // --- The session (docs/design/05-session-workflow.md) ---
  //
  // Launching and stopping are not edits of the document and are not undone.
  // Each takes effect on a launch boundary (docs/design/04, "Quantisation
  // grids"); see engine::Engine for the rules. Launching a clip or a scene
  // while stopped starts the transport at the start marker, with the clip
  // starting at once (doc 04, "Transport states", rule 5; doc 05,
  // "Launching and stopping", rule 7).

  virtual void launchClip(const model::Project &project,
                          model::ClipId clip) = 0;
  virtual void launchScene(const model::Project &project,
                           model::SceneId scene) = 0;
  virtual void stopTrack(const model::Project &project,
                         model::TrackId track) = 0;
  virtual void stopAllClips(const model::Project &project) = 0;
  /// One track, or every track when none is given.
  virtual void backToArrangement(const model::Project &project,
                                 std::optional<model::TrackId> track) = 0;

  [[nodiscard]] virtual SessionView
  session(const model::Project &project) const = 0;
};

} // namespace lina::bridge

#endif // LINA_BRIDGE_PLAYBACK_HPP
