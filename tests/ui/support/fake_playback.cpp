// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/testing/fake_playback.hpp"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace lina::ui::testing {

void FakePlayback::setProject(const model::Project &newProject,
                              const std::filesystem::path &folder) {
  if (projectFailures > 0) {
    --projectFailures;
    throw std::runtime_error("the fake engine refused the project");
  }
  ++projectsSet;
  mediaFolder = folder;
  project = newProject;
  changeSets.clear();
}

void FakePlayback::applyChanges(const model::Project &newProject,
                                const model::ChangeSet &changes) {
  if (failures > 0) {
    --failures;
    throw std::runtime_error("the fake engine failed on purpose");
  }
  project = newProject;
  changeSets.push_back(changes);
}

void FakePlayback::play(const model::Project & /*project*/,
                        model::TickPosition from) {
  if (!output) {
    throw std::logic_error("FakePlayback::play without an output");
  }
  playing = true;
  position = from;
  playedFrom.push_back(from);
}

void FakePlayback::setStartMarker(model::TickPosition marker) {
  startMarker = marker;
}

void FakePlayback::stop() {
  playing = false;
  ++stops;
}

std::optional<std::string> FakePlayback::takeOutputLoss() {
  return std::exchange(loss, std::nullopt);
}

void FakePlayback::launchClip(const model::Project &project,
                              model::ClipId clip) {
  sessionRequests.push_back("launch clip " + std::to_string(clip.value));
  if (!playing && output) {
    play(project, startMarker);
  }
}

void FakePlayback::launchScene(const model::Project &project,
                               model::SceneId scene) {
  sessionRequests.push_back("launch scene " + std::to_string(scene.value));
  if (!playing && output) {
    play(project, startMarker);
  }
}

void FakePlayback::stopTrack(const model::Project & /*project*/,
                             model::TrackId track) {
  sessionRequests.push_back("stop track " + std::to_string(track.value));
}

void FakePlayback::stopAllClips(const model::Project & /*project*/) {
  sessionRequests.emplace_back("stop all");
}

void FakePlayback::backToArrangement(const model::Project & /*project*/,
                                     std::optional<model::TrackId> track) {
  sessionRequests.push_back(
      "back to arrangement " +
      (track ? std::to_string(track->value) : std::string("all")));
}

bridge::SessionView
FakePlayback::session(const model::Project & /*project*/) const {
  return sessionShown;
}

bridge::PlaybackState
FakePlayback::state(const model::Project & /*project*/) const {
  return {
      .playing = playing,
      .position = playing ? position : model::TickPosition{.ticks = 0},
  };
}

std::vector<engine::DeviceParameter>
FakePlayback::deviceParameters(model::DeviceId device) const {
  const auto found = parameters.find(device);
  if (found == parameters.end()) {
    return {};
  }
  std::vector<engine::DeviceParameter> now = found->second;
  const model::Device *stored =
      project ? model::findDevice(*project, device).device : nullptr;
  for (engine::DeviceParameter &parameter : now) {
    if (stored != nullptr) {
      const auto value = std::ranges::find(stored->parameters, parameter.id,
                                           &model::ParameterValue::id);
      if (value != stored->parameters.end()) {
        parameter.value = value->value;
      }
    }
    parameter.text = std::to_string(std::lround(parameter.value * 100)) + " %";
  }
  return now;
}

std::optional<double>
FakePlayback::parameterFromText(model::DeviceId /*device*/,
                                const std::string & /*parameter*/,
                                const std::string &text) const {
  double percent = 0.0;
  if (!(std::istringstream(text) >> percent) || percent < 0.0 ||
      percent > 100.0) {
    return std::nullopt;
  }
  return percent / 100.0;
}

std::expected<void, std::string>
FakePlayback::openEditor(model::DeviceId device, const std::string &title) {
  if (editorFailure) {
    return std::unexpected(*editorFailure);
  }
  openEditors.insert_or_assign(device, title);
  return {};
}

std::optional<std::string>
FakePlayback::pullDeviceState(model::DeviceId device) {
  pulled.push_back(device);
  const auto found = states.find(device);
  if (found == states.end()) {
    return std::nullopt;
  }
  std::erase_if(changedStates,
                [device](const engine::DeviceStateChange &change) {
                  return change.device == device;
                });
  return found->second;
}

} // namespace lina::ui::testing
