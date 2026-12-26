// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/device_parameters.hpp"

#include "lina/ui/document_controller.hpp"

#include <algorithm>
#include <ranges>
#include <utility>

namespace lina::ui {

std::vector<engine::DeviceParameter>
PluginParameters::parameters(const model::Device &device) const {
  return playback_->deviceParameters(device.id);
}

std::optional<double>
PluginParameters::valueFrom(const model::Device &device,
                            const std::string &parameter,
                            const std::string &text) const {
  return playback_->parameterFromText(device.id, parameter, text);
}

DeviceParameters::DeviceParameters(DocumentController &document,
                                   const bridge::Playback &playback,
                                   QObject *parent)
    : QObject(parent), document_(&document), playback_(&playback),
      plugins_(playback), sources_{&plugins_} {
  connect(document_, &DocumentController::projectReset, this,
          &DeviceParameters::refresh);
  connect(document_, &DocumentController::projectChanged, this,
          &DeviceParameters::follow);
}

void DeviceParameters::addSource(const ParameterSource &source) {
  sources_.push_back(&source);
  refresh();
}

const ParameterSource &
DeviceParameters::sourceOf(const model::Device &device) const {
  // The first one, for plugins, answers for everything.
  return **std::ranges::find_if(
      sources_ | std::views::reverse,
      [&device](const ParameterSource *each) { return each->handles(device); });
}

const std::vector<engine::DeviceParameter> &
DeviceParameters::of(model::DeviceId device) {
  const auto found = read_.find(device);
  if (found != read_.end()) {
    return found->second;
  }
  const model::Device *stored =
      model::findDevice(document_->project(), device).device;
  static const std::vector<engine::DeviceParameter> none;
  if (stored == nullptr) {
    return none;
  }
  return read_.emplace(device, sourceOf(*stored).parameters(*stored))
      .first->second;
}

const engine::DeviceParameter *
DeviceParameters::find(model::DeviceId device, const std::string &parameter) {
  const auto &all = of(device);
  const auto found =
      std::ranges::find(all, parameter, &engine::DeviceParameter::id);
  return found == all.end() ? nullptr : &*found;
}

std::optional<double>
DeviceParameters::valueFrom(model::DeviceId device,
                            const std::string &parameter,
                            const std::string &text) const {
  const model::Device *stored =
      model::findDevice(document_->project(), device).device;
  return stored == nullptr
             ? std::nullopt
             : sourceOf(*stored).valueFrom(*stored, parameter, text);
}

void DeviceParameters::follow(const model::ChangeSet &changes) {
  for (const model::Change &change : changes.changes()) {
    if (change.object.kind == model::ObjectKind::Device) {
      forget(model::DeviceId{change.object.id});
    }
  }
}

void DeviceParameters::forget(model::DeviceId device) {
  if (read_.erase(device) > 0) {
    Q_EMIT changed(device);
  }
}

void DeviceParameters::poll(const std::set<model::DeviceId> &driven) {
  for (const model::DeviceId device : driven) {
    forget(device);
  }
  std::map<model::DeviceId, std::uint64_t> now;
  for (const engine::DeviceStateChange &change :
       playback_->devicesWithChangedState()) {
    now.emplace(change.device, change.reports);
  }
  const auto before = std::exchange(reports_, std::move(now));
  for (const auto &[device, reports] : reports_) {
    const auto found = before.find(device);
    if (found == before.end() || found->second != reports) {
      forget(device);
    }
  }
}

void DeviceParameters::refresh() {
  const auto before = std::exchange(read_, {});
  for (const auto &[device, parameters] : before) {
    Q_EMIT changed(device);
  }
}

} // namespace lina::ui
