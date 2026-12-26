// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_ENGINE_INTERNAL_TRACKTION_ACCESS_HPP
#define LINA_ENGINE_INTERNAL_TRACKTION_ACCESS_HPP

#include "lina/engine/engine.hpp"
#include "lina/engine/internal/block_runner.hpp"
#include "lina/engine/internal/built_in_devices.hpp"
#include "lina/engine/internal/device_registry.hpp"
#include "lina/engine/internal/hosted_plugins.hpp"
#include "lina/engine/internal/projection.hpp"
#include "lina/engine/internal/system_devices.hpp"

#include <tracktion_engine/tracktion_engine.h>

#include <memory>

namespace lina::engine::internal {

/// The Tracktion objects behind an Engine.
///
/// For code inside the engine tier only: tests that build an edit by hand,
/// look at what the projection made or stand in for the machine's sound
/// system, and code that registers plugins. This
/// header is not on lina_engine's public include path; a target that needs
/// it links lina::engine_internals.
struct TracktionAccess {
  static tracktion::Engine &engine(Engine &engine);
  static tracktion::Edit &edit(Engine &engine);
  /// Where the plugins that devices can stand for are registered. Register
  /// before the project that uses them is set.
  static DeviceRegistry &devices(Engine &engine);
  static const Projection &projection(Engine &engine);
  /// LINA's own devices, where tests add theirs.
  static BuiltInDevices &builtInDevices(Engine &engine);
  /// The hosted plugins, where tests put an editor host that opens no
  /// windows.
  static HostedPlugins &hostedPlugins(Engine &engine);
  /// Makes `source` where the engine's system devices come from, in place
  /// of the machine's own (ALSA). For tests, which must not open a device
  /// of the machine. Closes a system device that is open.
  static void setSystemDeviceSource(Engine &engine, SystemDeviceSource source);
  /// The type of system device in use, null for none; the machine's own
  /// unless a source was set, made when first needed. Making it opens no
  /// device.
  static juce::AudioIODeviceType *systemDeviceType(Engine &engine);
  /// What runs the engine's blocks and keeps its playhead.
  static BlockRunner &blockRunner(Engine &engine);
};

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_TRACKTION_ACCESS_HPP
