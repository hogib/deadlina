// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_BRIDGE_ENGINE_PLAYBACK_HPP
#define LINA_BRIDGE_ENGINE_PLAYBACK_HPP

#include "lina/bridge/playback.hpp"
#include "lina/engine/engine.hpp"

#include <QObject>
#include <QTimer>

#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <string>

namespace lina::bridge {

/// The sample frame nearest to a tick under one tempo and a whole-number
/// sample rate; a tick exactly between two frames goes to the later one.
/// The same rule as the engine's own conversion.
[[nodiscard]] std::int64_t frameOfTick(model::TickPosition position,
                                       model::Tempo tempo,
                                       std::int64_t sampleRate);

/// The tick nearest to a frame, the later one on a tie. For display and for
/// "continue": never stored in the document.
[[nodiscard]] model::TickPosition
tickOfFrame(std::int64_t frame, model::Tempo tempo, std::int64_t sampleRate);

/// Where in its content a slot clip plays `elapsed` ticks after its launch:
/// from its content start to the loop end, then round the loop range; a clip
/// that does not loop runs on from its content start. Before the launch, its
/// content start.
[[nodiscard]] model::TickPosition clipPosition(const model::Clip &clip,
                                               std::int64_t elapsed);

/// What the slots of `project` show, given the engine's session state and,
/// while playing, the playhead. The rules of SlotState in one place.
[[nodiscard]] SessionView
sessionView(const model::Project &project,
            const std::vector<engine::TrackSession> &tracks,
            std::optional<model::TickPosition> playhead);

/// The interface's view of an engine::Engine.
///
/// It plays to one of two outputs:
///   - The system output, a sound device of the machine
///     (engine::Engine::openSystemDevice()), which runs by itself and is
///     heard. While playing it is watched: a device that says it failed
///     (engine::Engine::systemDeviceFailure()), and one that has run no
///     block for stallLimit by the clock given (JUCE's ALSA device, whose
///     thread ends without a word when the card or the sound server goes
///     away), stops the transport here and now, and takeOutputLoss() says
///     why, once.
///   - The silent output, the engine's manual device, which produces audio
///     only when asked for frames. openSilentOutput() opens it and asks it,
///     from Qt's event loop, for as many frames as real time says have
///     passed while the transport plays. The audio is thrown away: the
///     transport runs and the playhead moves, and nothing is heard. It is
///     the fallback when no sound device can be opened, and what tests use.
/// Either way, a timer runs only while playing, so that nothing uses
/// processor time while stopped. While stopped, the silent output runs one
/// block of silence when the transport stops and after each session request,
/// as a system device's own blocks do, so that what the engine's session
/// state says (stopped clips, requests made while stopped) is true at once.
///
/// Tests drive the silent output with advance() and a clock of their own,
/// and read no clock.
///
/// The playhead is the engine's (engine::Engine::playhead()), the frame
/// being heard, converted to ticks with the tempo of the project passed to
/// state(). After a change of tempo while playing the engine keeps its
/// musical place, so the ticks go on from where they were.
///
/// Created, used and destroyed on the message thread, like the Engine,
/// which must outlive it.
class EnginePlayback final : public QObject, public Playback {
  Q_OBJECT

public:
  /// Time from an arbitrary fixed point, never going backwards.
  using Clock = std::function<std::chrono::nanoseconds()>;

  /// How often the silent output is driven, and the system output
  /// watched, while playing.
  static constexpr std::chrono::milliseconds paceInterval{10};
  /// How long a system output may run no block while playing before it is
  /// taken for stopped. Far longer than any block lasts.
  static constexpr std::chrono::seconds stallLimit{1};

  explicit EnginePlayback(engine::Engine &engine, QObject *parent = nullptr);
  ~EnginePlayback() override;

  EnginePlayback(const EnginePlayback &) = delete;
  EnginePlayback &operator=(const EnginePlayback &) = delete;
  EnginePlayback(EnginePlayback &&) = delete;
  EnginePlayback &operator=(EnginePlayback &&) = delete;

  /// Opens the silent output described above, with a whole-number sample
  /// rate (std::invalid_argument otherwise). Replaces an output already
  /// open and stops playback.
  void openSilentOutput(const engine::StreamFormat &format, Clock clock);

  /// Opens the system output described above and returns what the engine
  /// obtained. Replaces an output already open, also when it fails, and
  /// stops playback. A device that cannot be opened, or that runs at a
  /// sample rate that is not a whole number, is returned as a failure, and
  /// there is no output then. A null clock or a format that is not positive
  /// throws std::invalid_argument.
  [[nodiscard]] std::expected<engine::SystemDevice, std::string>
  openSystemOutput(const engine::SystemDeviceRequest &request, Clock clock);

  /// Stops playback and closes the output. Does nothing without one.
  void closeOutput();

  /// Plays `frames` more frames now on the silent output and throws the
  /// audio away. Does nothing while stopped, or on the system output.
  void advance(std::int64_t frames);

  void setProject(const model::Project &project,
                  const std::filesystem::path &mediaBase) override;
  void setMediaBase(const std::filesystem::path &mediaBase) override;
  void applyChanges(const model::Project &project,
                    const model::ChangeSet &changes) override;
  [[nodiscard]] bool hasOutput() const override;
  void play(const model::Project &project, model::TickPosition from) override;
  void stop() override;
  void setStartMarker(model::TickPosition position) override;
  [[nodiscard]] PlaybackState
  state(const model::Project &project) const override;
  [[nodiscard]] std::optional<std::string> takeOutputLoss() override;

  void launchClip(const model::Project &project, model::ClipId clip) override;
  void launchScene(const model::Project &project,
                   model::SceneId scene) override;
  void stopTrack(const model::Project &project, model::TrackId track) override;
  void stopAllClips(const model::Project &project) override;
  void backToArrangement(const model::Project &project,
                         std::optional<model::TrackId> track) override;
  [[nodiscard]] SessionView
  session(const model::Project &project) const override;
  void setMetronome(bool on) override;
  void setCountIn(int bars) override;
  /// Rendered in blocks of exportBlockSize frames whatever the output's
  /// are, so that the output has no part in what is exported. A plugin
  /// catalog that arrives meanwhile is handed to the engine at the end, and
  /// editor windows are closed: a knob turned there would be in the file.
  [[nodiscard]] std::unique_ptr<ExportSource>
  startExport(const model::Project &project, model::TickPosition from,
              std::int64_t sampleRate) override;
  static constexpr int exportBlockSize = 512;
  void setAutomationSuspended(
      const std::vector<model::EnvelopeId> &envelopes) override;
  void setAutomationHeld(
      const std::vector<engine::HeldEnvelope> &envelopes) override;

  [[nodiscard]] std::vector<engine::BuiltInDevice>
  builtInDevices() const override;
  void setPluginCatalog(const engine::PluginCatalog &catalog) override;
  void setStateLoader(engine::StateLoader loader) override;
  [[nodiscard]] std::vector<engine::DeviceProblem>
  deviceProblems() const override;
  [[nodiscard]] std::optional<std::string>
  pullDeviceState(model::DeviceId device) override;
  [[nodiscard]] std::vector<engine::DeviceStateChange>
  devicesWithChangedState() const override;
  [[nodiscard]] std::vector<model::DeviceId>
  devicesMovedByAutomation() const override;
  [[nodiscard]] std::vector<engine::TouchedParameter>
  takeTouchedParameters() override;
  [[nodiscard]] std::vector<engine::DeviceParameter>
  deviceParameters(model::DeviceId device) const override;
  [[nodiscard]] std::optional<double>
  parameterFromText(model::DeviceId device, const std::string &parameter,
                    const std::string &text) const override;
  [[nodiscard]] bool deviceHasEditor(model::DeviceId device) const override;
  [[nodiscard]] std::expected<void, std::string>
  openEditor(model::DeviceId device, const std::string &title) override;
  void closeEditor(model::DeviceId device) override;
  [[nodiscard]] bool isEditorOpen(model::DeviceId device) const override;
  void closeAllEditors() override;

  [[nodiscard]] std::vector<engine::TrackLevel> takeLevels() override;
  [[nodiscard]] CompensatedDelay compensatedDelay() const override;

private:
  class EngineExport;
  /// Starts the transport at the start marker when it is stopped and there
  /// is an output, after a launch.
  void startForLaunch(const model::Project &project, bool wasPlaying);

  /// Catches up with real time, by at most a quarter of a second at once;
  /// beyond that the time is skipped, as a sound device would drop out.
  void pace();
  /// Stops the transport when the system output has failed or has run no
  /// block for stallLimit, and keeps the reason.
  void watch();
  /// On the silent output while stopped: one block, which the session sees.
  void settle();
  /// Keeps the reason when the engine reports a failure not told yet, and
  /// says whether it did.
  bool noteFailure();

  engine::Engine *engine_;
  Clock clock_;
  QTimer timer_;
  std::int64_t sampleRate_{0};
  /// The silent output's block size.
  std::int64_t blockSize_{0};
  /// Real time from which pacing counts, and the frames it has run since.
  /// Frames run by advance() from outside do not count.
  std::chrono::nanoseconds paceBase_{0};
  std::int64_t paced_{0};
  /// The system output's block count when it last moved, and when that was.
  std::uint64_t watchedBlocks_{0};
  std::chrono::nanoseconds watchedSince_{0};
  /// Why the output was lost, until told; and whether the engine's failure
  /// of the open device has been.
  std::optional<std::string> loss_;
  bool failureTold_{false};
  model::TickPosition startMarker_;
  bool exporting_{false};
  /// The catalog that came during an export.
  std::optional<engine::PluginCatalog> catalog_;
};

} // namespace lina::bridge

#endif // LINA_BRIDGE_ENGINE_PLAYBACK_HPP
