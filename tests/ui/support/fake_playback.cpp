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
                              const std::filesystem::path &newMediaBase) {
  if (projectFailures > 0) {
    --projectFailures;
    throw std::runtime_error("the fake engine refused the project");
  }
  ++projectsSet;
  setMediaBase(newMediaBase);
  project = newProject;
  changeSets.clear();
  suspended.clear();
  held.clear();
}

void FakePlayback::applyChanges(const model::Project &newProject,
                                const model::ChangeSet &changes) {
  if (failures > 0) {
    --failures;
    throw std::runtime_error("the fake engine failed on purpose");
  }
  project = newProject;
  changeSets.push_back(changes);
  for (const model::Change &change : changes.changes()) {
    if (change.object.kind == model::ObjectKind::Device) {
      handValues(newProject, model::DeviceId{change.object.id});
    }
  }
}

void FakePlayback::handValues(const model::Project &document,
                              model::DeviceId device) {
  const model::Device *stored = model::findDevice(document, device).device;
  const auto found = parameters.find(device);
  if (stored == nullptr || found == parameters.end()) {
    return;
  }
  for (engine::DeviceParameter &parameter : found->second) {
    const std::pair key(device, parameter.id);
    const auto value = std::ranges::find(stored->parameters, parameter.id,
                                         &model::ParameterValue::id);
    if (value != stored->parameters.end()) {
      ownValues.try_emplace(key, parameter.value);
      parameter.value = value->value;
      parameter.restValue = value->value;
    } else if (const auto own = ownValues.find(key); own != ownValues.end()) {
      parameter.value = own->second;
      parameter.restValue = own->second;
      ownValues.erase(own);
    }
  }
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
  for (engine::DeviceParameter &parameter : now) {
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

namespace {

class FakeExport final : public bridge::ExportSource {
public:
  FakeExport(FakePlayback &playback, std::size_t index)
      : playback_(&playback), index_(index) {}
  ~FakeExport() override { playback_->exports.at(index_).running = false; }
  FakeExport(const FakeExport &) = delete;
  FakeExport &operator=(const FakeExport &) = delete;
  FakeExport(FakeExport &&) = delete;
  FakeExport &operator=(FakeExport &&) = delete;

  engine::AudioBuffer next(std::int64_t frames) override {
    auto &shown = playback_->exports.at(index_);
    std::vector<float> samples;
    samples.reserve(static_cast<std::size_t>(frames));
    for (std::int64_t frame = 0; frame < frames; ++frame) {
      samples.push_back(playback_->exportSample
                            ? playback_->exportSample(shown.frames + frame)
                            : 0.0F);
    }
    shown.frames += frames;
    return {
        .sampleRate = static_cast<double>(shown.sampleRate),
        .channels = {samples, samples},
    };
  }

private:
  FakePlayback *playback_;
  std::size_t index_;
};

} // namespace

std::unique_ptr<bridge::ExportSource>
FakePlayback::startExport(const model::Project & /*project*/,
                          model::TickPosition from, std::int64_t sampleRate) {
  if (exportRefusal) {
    throw std::runtime_error(*exportRefusal);
  }
  playing = false;
  exports.push_back({.from = from, .sampleRate = sampleRate});
  return std::make_unique<FakeExport>(*this, exports.size() - 1);
}

} // namespace lina::ui::testing
