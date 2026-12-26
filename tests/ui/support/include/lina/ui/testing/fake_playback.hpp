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
                  const std::filesystem::path &mediaFolder) override;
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
  /// The parameters the test gave the device (`parameters`), at the values
  /// the document stores for them.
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

  /// The parameters of each device's plugin; the values are the plugin's
  /// own until the document stores one.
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
  std::filesystem::path mediaFolder;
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
};

} // namespace lina::ui::testing

#endif // LINA_UI_TESTING_FAKE_PLAYBACK_HPP
