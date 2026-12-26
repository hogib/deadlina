// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_ENGINE_BUILT_IN_DEVICES_HPP
#define LINA_ENGINE_BUILT_IN_DEVICES_HPP

#include "lina/model/track.hpp"

#include <vector>

namespace lina::engine {

/// One of LINA's own devices (docs/design/17-built-in-devices.md), as a
/// plugin catalog's entry is for a hosted one: what a document's device that
/// uses it stores, and what it does in a chain. It needs no scan and is
/// always there.
struct BuiltInDevice {
  model::PluginDescriptor descriptor;
  model::DeviceRole role{model::DeviceRole::AudioEffect};

  friend bool operator==(const BuiltInDevice &,
                         const BuiltInDevice &) = default;
};

/// Every built-in device, in the order they are offered.
[[nodiscard]] std::vector<BuiltInDevice> builtInDevices();

} // namespace lina::engine

#endif // LINA_ENGINE_BUILT_IN_DEVICES_HPP
