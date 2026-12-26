// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_UI_TESTING_FAKE_PLAYBACK_HPP
#define LINA_UI_TESTING_FAKE_PLAYBACK_HPP

#include "lina/bridge/playback.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace lina::ui::testing {

/// A playback engine that remembers what it was told and plays whatever
/// position the test sets.
class FakePlayback final : public bridge::Playback {
public:
  void setProject(const model::Project &project,
                  const std::filesystem::path &mediaBase) override;
  void setMediaBase(const std::filesystem::path &folder) override {
    mediaBase = folder;
  }
  void applyChanges(const model::Project &project,
                    const model::ChangeSet &changes) override;
  [[nodiscard]] bool hasOutput() const override { return output; }
  void play(const model::Project &project, model::TickPosition from) override;
  void stop() override;
  void setStartMarker(model::TickPosition marker) override;
  [[nodiscard]] bridge::PlaybackState
  state(const model::Project &project) const override;
  [[nodiscard]] std::optional<std::string> takeOutputLoss() override;
  void launchClip(const model::Project &project, model::ClipId clip) override;
  void launchScene(const model::Project &project,
                   model::SceneId scene) override;
  void stopTrack(const model::Project &project, model::TrackId track) override;
  void stopAllClips(const model::Project &project) override;
  void backToArrangement(const model::Project &project,
                         std::optional<model::TrackId> track) override;
  [[nodiscard]] bridge::SessionView
  session(const model::Project &project) const override;
  void setMetronome(bool on) override { metronome = on; }
  void setCountIn(int bars) override { countInBars = bars; }
  /// Gives a source whose samples are `exportSample`, and counts.
  [[nodiscard]] std::unique_ptr<bridge::ExportSource>
  startExport(const model::Project &project, model::TickPosition from,
              std::int64_t sampleRate) override;
  void setAutomationSuspended(
      const std::vector<model::EnvelopeId> &envelopes) override {
    suspended = envelopes;
  }
  void setAutomationHeld(
      const std::vector<engine::HeldEnvelope> &envelopes) override {
    held = envelopes;
  }

  [[nodiscard]] std::vector<engine::BuiltInDevice>
  builtInDevices() const override {
    return builtIns;
  }
  void setPluginCatalog(const engine::PluginCatalog &newCatalog) override {
    catalog = newCatalog;
  }
  void setStateLoader(engine::StateLoader loader) override {
    stateLoader = std::move(loader);
  }
  [[nodiscard]] std::vector<engine::DeviceProblem>
  deviceProblems() const override {
    return problems;
  }
  [[nodiscard]] std::optional<std::string>
  pullDeviceState(model::DeviceId device) override;
  [[nodiscard]] std::vector<engine::DeviceStateChange>
  devicesWithChangedState() const override {
    return changedStates;
  }
  [[nodiscard]] std::vector<model::DeviceId>
  devicesMovedByAutomation() const override {
    return movedByAutomation;
  }
  [[nodiscard]] std::vector<engine::TouchedParameter>
  takeTouchedParameters() override {
    return std::exchange(touched, {});
  }
  /// The parameters the test gave the device (`parameters`).
  [[nodiscard]] std::vector<engine::DeviceParameter>
  deviceParameters(model::DeviceId device) const override;
  /// Reads a number, which it takes for the normalised value in percent.
  [[nodiscard]] std::optional<double>
  parameterFromText(model::DeviceId device, const std::string &parameter,
                    const std::string &text) const override;
  [[nodiscard]] bool deviceHasEditor(model::DeviceId device) const override {
    return withEditor.contains(device);
  }
  [[nodiscard]] std::expected<void, std::string>
  openEditor(model::DeviceId device, const std::string &title) override;
  void closeEditor(model::DeviceId device) override {
    openEditors.erase(device);
  }
  void closeAllEditors() override { openEditors.clear(); }
  [[nodiscard]] bool isEditorOpen(model::DeviceId device) const override {
    return openEditors.contains(device);
  }
  /// Hands over what the test set, once.
  [[nodiscard]] std::vector<engine::TrackLevel> takeLevels() override {
    return std::exchange(levels, {});
  }
  [[nodiscard]] bridge::CompensatedDelay compensatedDelay() const override {
    return delay;
  }

  // --- What the test sets ---

  /// LINA's own devices; none unless the test wants them in the browser.
  std::vector<engine::BuiltInDevice> builtIns;
  /// What each hosted device's plugin holds; a device not listed is not
  /// hosted.
  std::map<model::DeviceId, std::string> states;
  /// What devicesWithChangedState() and deviceProblems() give.
  std::vector<engine::DeviceStateChange> changedStates;
  std::vector<engine::DeviceProblem> problems;
  /// What devicesMovedByAutomation() gives, and takeTouchedParameters() once.
  std::vector<model::DeviceId> movedByAutomation;
  std::vector<engine::TouchedParameter> touched;
  /// The parameters of each device's plugin. An edit of the device hands
  /// over the values the document stores; what a test sets later is the
  /// plugin's own doing, or its automation's.
  std::map<model::DeviceId, std::vector<engine::DeviceParameter>> parameters;
  /// The devices whose plugin has an editor, and why opening one fails.
  std::set<model::DeviceId> withEditor;
  std::optional<std::string> editorFailure;
  std::vector<engine::TrackLevel> levels;
  bridge::CompensatedDelay delay;

  bool output{true};
  /// Where the engine says it is while playing.
  model::TickPosition position;
  /// Where a launch while stopped plays from: the last start marker given.
  model::TickPosition startMarker;
  /// The next applyChanges throws this many times.
  int failures{0};
  /// The next setProject throws this many times.
  int projectFailures{0};
  /// Why the output was lost, until taken.
  std::optional<std::string> loss;
  /// What session() gives.
  bridge::SessionView sessionShown;

  // --- What the fake was told ---

  /// The titles of the editor windows open; a test closes one as the user
  /// would by taking it out.
  std::map<model::DeviceId, std::string> openEditors;

  engine::PluginCatalog catalog;
  engine::StateLoader stateLoader;
  /// Every pullDeviceState(), in order.
  std::vector<model::DeviceId> pulled;

  int projectsSet{0};
  std::filesystem::path mediaBase;
  /// The project of the last setProject or applyChanges.
  std::optional<model::Project> project;
  /// Every change set since the last setProject, in order.
  std::vector<model::ChangeSet> changeSets;
  std::vector<model::TickPosition> playedFrom;
  bool playing{false};
  /// Every call of stop(), whether or not it was playing.
  int stops{0};
  /// Every session request, in order, as text: "launch clip 7", "launch
  /// scene 3", "stop track 2", "stop all", "back to arrangement 2", "back to
  /// arrangement all". A launch while stopped also plays from the start
  /// marker, as the engine's playback does.
  std::vector<std::string> sessionRequests;
  /// The metronome and the count-in it was given last.
  bool metronome{false};
  int countInBars{-1};
  /// What startExport() throws, if it is to.
  std::optional<std::string> exportRefusal;
  /// What an export gives in both channels, by its frame.
  std::function<float(std::int64_t)> exportSample;
  struct Export {
    model::TickPosition from;
    std::int64_t sampleRate{0};
    /// The frames handed out so far.
    std::int64_t frames{0};
    bool running{true};
  };
  /// Every export started.
  std::vector<Export> exports;
  /// The envelopes it was told last not to follow.
  std::vector<model::EnvelopeId> suspended;
  /// And those that it was told last to hold.
  std::vector<engine::HeldEnvelope> held;

  void handValues(const model::Project &document, model::DeviceId device);

  /// What parameters were at before the document stored a value for them,
  /// and go back to without one.
  std::map<std::pair<model::DeviceId, std::string>, double> ownValues;
};

} // namespace lina::ui::testing

#endif // LINA_UI_TESTING_FAKE_PLAYBACK_HPP
