// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_BRIDGE_PLAYBACK_HPP
#define LINA_BRIDGE_PLAYBACK_HPP

#include "lina/engine/audio_buffer.hpp"
#include "lina/engine/built_in_devices.hpp"
#include "lina/engine/devices.hpp"
#include "lina/engine/levels.hpp"
#include "lina/engine/plugin_catalog.hpp"
#include "lina/model/change_set.hpp"
#include "lina/model/project.hpp"
#include "lina/model/time.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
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
/// states").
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

/// The delay being compensated across the mixer (doc 09, "Delay
/// compensation", rule 4).
struct CompensatedDelay {
  std::int64_t frames{0};
  double milliseconds{0.0};

  friend bool operator==(const CompensatedDelay &,
                         const CompensatedDelay &) = default;
};

/// The arrangement being rendered for an export (docs/design/06, "Export"),
/// piece by piece. Playback is in the export while this lives.
class ExportSource {
public:
  ExportSource() = default;
  ExportSource(const ExportSource &) = delete;
  ExportSource &operator=(const ExportSource &) = delete;
  ExportSource(ExportSource &&) = delete;
  ExportSource &operator=(ExportSource &&) = delete;
  virtual ~ExportSource() = default;

  /// The next `frames` frames, at least one, in stereo.
  [[nodiscard]] virtual engine::AudioBuffer next(std::int64_t frames) = 0;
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
  /// looked for from `mediaBase`, the project's folder: an absolute path.
  virtual void setProject(const model::Project &project,
                          const std::filesystem::path &mediaBase) = 0;
  /// The project was saved into a folder: relative media paths start there
  /// from now on.
  virtual void setMediaBase(const std::filesystem::path &mediaBase) = 0;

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

  /// Where a launch while stopped starts the transport (the start marker,
  /// which is view state and not part of the document). Zero until set.
  virtual void setStartMarker(model::TickPosition position) = 0;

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
  // while stopped starts the transport at the start marker (setStartMarker),
  // with the clip starting at once (doc 04, "Transport states", rule 5; doc 05,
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

  // --- Export (docs/design/06, "Export") ---

  /// Begins to render the arrangement from `from` at `sampleRate` frames a
  /// second; playback stops. The session, the metronome and what comes in
  /// have no part in it, every envelope is followed, and all of it is as it
  /// was once the object is gone. The transport shows as stopped meanwhile
  /// and cannot be started (std::logic_error). Needs no output. The object
  /// must go before the playback does.
  [[nodiscard]] virtual std::unique_ptr<ExportSource>
  startExport(const model::Project &project, model::TickPosition from,
              std::int64_t sampleRate) = 0;

  // --- Automation (docs/design/06, "Automation") ---

  /// The envelopes that are not followed from now on, because their
  /// parameters were set by hand (rule 4): these and no others.
  /// setProject() forgets them.
  virtual void
  setAutomationSuspended(const std::vector<model::EnvelopeId> &envelopes) = 0;
  /// The envelopes whose parameters stand still from now on, each at the
  /// value given, because the session has taken their track over: these and
  /// no others. setProject() forgets them.
  virtual void
  setAutomationHeld(const std::vector<engine::HeldEnvelope> &envelopes) = 0;

  // --- Hosted plugins (docs/design/15-plugin-hosting.md) ---
  //
  // See engine::Engine for the rules. Nothing here writes to the document:
  // state pulled from a plugin reaches it only by a command the caller
  // issues.

  /// LINA's own devices, always there beside the catalog's plugins
  /// (docs/design/17-built-in-devices.md), in the order they are offered.
  [[nodiscard]] virtual std::vector<engine::BuiltInDevice>
  builtInDevices() const = 0;

  /// The plugins devices can stand for, as a scan found them.
  virtual void setPluginCatalog(const engine::PluginCatalog &catalog) = 0;

  /// How the stored state of a device is read: from the folder of the
  /// project that is set next, or that was set.
  virtual void setStateLoader(engine::StateLoader loader) = 0;

  /// The devices that do not play as the document says, in order of
  /// identity.
  [[nodiscard]] virtual std::vector<engine::DeviceProblem>
  deviceProblems() const = 0;

  /// The state of a device's plugin now; nothing for a device that is not
  /// hosted.
  [[nodiscard]] virtual std::optional<std::string>
  pullDeviceState(model::DeviceId device) = 0;

  /// The devices whose plugin changed itself since its state was last
  /// pulled, with how many changes it has reported.
  [[nodiscard]] virtual std::vector<engine::DeviceStateChange>
  devicesWithChangedState() const = 0;
  /// The devices whose state differs from what was last pulled only because
  /// their automation moved them, as far as is known: a save leaves them.
  [[nodiscard]] virtual std::vector<model::DeviceId>
  devicesMovedByAutomation() const = 0;
  /// The parameters the user took hold of in plugins' own editors since the
  /// last call. They have stopped following their automation.
  [[nodiscard]] virtual std::vector<engine::TouchedParameter>
  takeTouchedParameters() = 0;

  /// What a generic parameter panel shows of a device.
  [[nodiscard]] virtual std::vector<engine::DeviceParameter>
  deviceParameters(model::DeviceId device) const = 0;

  /// What the plugin or built-in device makes of `text` as a value of one of
  /// its parameters, normalised; nothing when it is none.
  [[nodiscard]] virtual std::optional<double>
  parameterFromText(model::DeviceId device, const std::string &parameter,
                    const std::string &text) const = 0;

  [[nodiscard]] virtual bool deviceHasEditor(model::DeviceId device) const = 0;
  /// Opens a device's editor window, titled `title`; an error when the
  /// generic panel is to be shown instead.
  [[nodiscard]] virtual std::expected<void, std::string>
  openEditor(model::DeviceId device, const std::string &title) = 0;
  virtual void closeEditor(model::DeviceId device) = 0;
  /// False again once the user has closed the window.
  [[nodiscard]] virtual bool isEditorOpen(model::DeviceId device) const = 0;
  /// Closes every editor window, as when the main window closes.
  virtual void closeAllEditors() = 0;

  // --- The mixer (docs/design/09-mixer-routing-and-devices.md) ---

  /// The highest level that left every strip since the last call, the
  /// master's last. The interface asks once per frame.
  [[nodiscard]] virtual std::vector<engine::TrackLevel> takeLevels() = 0;

  /// How much later everything is heard so that tracks whose devices delay
  /// them stay aligned with the others.
  [[nodiscard]] virtual CompensatedDelay compensatedDelay() const = 0;

  // --- Recording (docs/design/04, "Metronome") ---

  /// The metronome, heard while playing and never in an export.
  virtual void setMetronome(bool on) = 0;
  /// The count-in before recording: 0, 1, 2 or 4 bars (std::invalid_argument
  /// otherwise).
  virtual void setCountIn(int bars) = 0;
};

} // namespace lina::bridge

#endif // LINA_BRIDGE_PLAYBACK_HPP
