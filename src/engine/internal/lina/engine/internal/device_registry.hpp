// SPDX-License-Identifier: GPL-3.0-or-later
//
// The seam between a device of the document and the engine plugin that
// stands for it. A device names its plugin with a descriptor (format and
// identifier); a binding registered for that descriptor says how to make the
// engine plugin and how to hand it the device's parameters. A device nobody
// has a binding for becomes a placeholder that passes audio through
// (docs/design/09-mixer-routing-and-devices.md, "Devices").
//
// LINA's own test plugins register here one by one. Hosted plugins (VST3,
// LV2) are found through the fallback, which the engine points at the plugins
// a scan found (hosted_plugins.hpp).
#ifndef LINA_ENGINE_INTERNAL_DEVICE_REGISTRY_HPP
#define LINA_ENGINE_INTERNAL_DEVICE_REGISTRY_HPP

#include "lina/engine/internal/automation.hpp"
#include "lina/engine/internal/live_control.hpp"
#include "lina/model/track.hpp"

#include <tracktion_engine/tracktion_engine.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>

namespace lina::engine::internal {

/// How one plugin is made for a device and kept in step with it.
class DeviceBinding {
public:
  DeviceBinding() = default;
  virtual ~DeviceBinding() = default;

  DeviceBinding(const DeviceBinding &) = delete;
  DeviceBinding &operator=(const DeviceBinding &) = delete;
  DeviceBinding(DeviceBinding &&) = delete;
  DeviceBinding &operator=(DeviceBinding &&) = delete;

  /// The state from which the engine creates the plugin: at least its type.
  [[nodiscard]] virtual juce::ValueTree
  createState(const model::Device &device) const = 0;

  /// Hands the plugin what the device stores for it: parameter values and
  /// the reference to its state. Called after creation and whenever either
  /// changes. A parameter the device does not list is at the plugin's
  /// default; a parameter the plugin does not know is ignored.
  virtual void apply(tracktion::Plugin &plugin,
                     const model::Device &device) const = 0;

  /// Which of the device's parameters follow an envelope from now on, and
  /// how (docs/design/06, "Automation"); none when the list is empty. Called
  /// after apply(), whenever that changes; the plugin then sets those
  /// parameters itself on the audio thread, and a parameter no longer listed
  /// goes back to the value apply() gave last. `live`
  /// says when a count-in holds the music still. A parameter the plugin does
  /// not have is ignored.
  virtual void automate([[maybe_unused]] tracktion::Plugin &plugin,
                        [[maybe_unused]] model::DeviceId device,
                        [[maybe_unused]] const DeviceAutomation &automation,
                        [[maybe_unused]] const LiveControl &live) const {}

  /// The plugin made for `device` is about to leave the edit, or the edit
  /// is about to go. Whatever the binding keeps for it is let go here.
  virtual void release([[maybe_unused]] tracktion::Plugin &plugin,
                       [[maybe_unused]] model::DeviceId device) const {}
};

class DeviceRegistry {
public:
  /// Registers the binding for one plugin; a later one for the same format
  /// and identifier replaces the earlier.
  void add(std::string format, std::string identifier,
           std::unique_ptr<DeviceBinding> binding) {
    bindings_.insert_or_assign(
        std::pair{std::move(format), std::move(identifier)},
        std::move(binding));
  }

  /// Where a descriptor that was not added is looked up: the bindings of
  /// hosted plugins. The bindings it gives must outlive every device made
  /// with them.
  void setFallback(
      std::function<const DeviceBinding *(const model::PluginDescriptor &)>
          fallback) {
    fallback_ = std::move(fallback);
  }

  /// The binding for a descriptor, or null when the plugin is not known.
  [[nodiscard]] const DeviceBinding *
  find(const model::PluginDescriptor &plugin) const {
    const auto found =
        bindings_.find(std::pair{plugin.format, plugin.identifier});
    if (found != bindings_.end()) {
      return found->second.get();
    }
    return fallback_ ? fallback_(plugin) : nullptr;
  }

private:
  std::function<const DeviceBinding *(const model::PluginDescriptor &)>
      fallback_;
  std::map<std::pair<std::string, std::string>, std::unique_ptr<DeviceBinding>>
      bindings_;
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_DEVICE_REGISTRY_HPP
