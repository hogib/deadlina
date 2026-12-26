// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the engine tells about the devices of a project as it plays them
// (docs/design/15-plugin-hosting.md): which ones it could not make, the
// parameters of the ones it hosts, and the types it is handed to read stored
// plugin state.
#ifndef LINA_ENGINE_DEVICES_HPP
#define LINA_ENGINE_DEVICES_HPP

#include "lina/model/ids.hpp"
#include "lina/model/track.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <string>
#include <vector>

namespace lina::engine {

/// Reads the opaque state a device refers to by name (a state file of the
/// project folder, docs/design/16-project-file-format-encoding.md, "Plugin
/// state"), or says why it cannot.
using StateLoader = std::function<std::expected<std::string, std::string>(
    const std::string &name)>;

enum class DeviceProblemKind : std::uint8_t {
  /// The plugin is not among those found, or the built-in device is one, or
  /// has settings, that this version of LINA does not know (doc 17, "Rules
  /// every device follows", 2): the device passes its input through unchanged
  /// and keeps what it stores (doc 09, "Devices", 9).
  Missing,
  /// The plugin is known but could not be made; the device passes its input
  /// through.
  NotLoaded,
  /// The plugin runs, but the state the device refers to could not be read
  /// and the plugin runs without it.
  StateNotRestored,
  /// The built-in device gave sound that is no sound (not a number, or
  /// infinite) since its settings were last changed. Those stretches were
  /// silenced and the device started over.
  Faulted,
};

/// A device the engine does not play as the document describes it.
struct DeviceProblem {
  model::DeviceId device;
  DeviceProblemKind kind{DeviceProblemKind::Missing};
  /// What the device names, for showing a missing plugin by name and vendor.
  model::PluginDescriptor plugin;
  /// Why, for people. Empty for a missing plugin and a built-in device that
  /// is not known at all.
  std::string message;

  friend bool operator==(const DeviceProblem &,
                         const DeviceProblem &) = default;
};

/// A hosted device whose plugin reported a change of its own since its state
/// was last pulled (doc 15, "Plugin state", 2).
struct DeviceStateChange {
  model::DeviceId device;
  /// How many such reports the plugin has made; it grows while the plugin
  /// keeps reporting, so a caller can tell when it has gone quiet.
  std::uint64_t reports{0};

  friend bool operator==(const DeviceStateChange &,
                         const DeviceStateChange &) = default;
};

/// An envelope that is not followed, and the value its parameter keeps
/// instead, in the document's unit.
struct HeldEnvelope {
  model::EnvelopeId envelope;
  double value{0.0};

  friend bool operator==(const HeldEnvelope &, const HeldEnvelope &) = default;
};

/// A parameter the user took hold of in the plugin's own editor.
struct TouchedParameter {
  model::DeviceId device;
  /// As DeviceParameter::id.
  std::string parameter;

  friend bool operator==(const TouchedParameter &,
                         const TouchedParameter &) = default;
};

/// One parameter of a hosted plugin or a built-in device as it is now: what a
/// generic parameter panel shows (doc 15, "Editor windows", 4). Values are
/// normalised to 0..1, as the document stores them (doc 09, open question 5).
struct DeviceParameter {
  /// The plugin's own stable identifier in the format's own terms, what the
  /// document keys values and automation by (doc 15, "Parameters and
  /// automation", 1; doc 16): a VST3 ParamID in decimal, an LV2 control
  /// port's symbol, or an LV2 patch parameter's property URI. A built-in
  /// device has identifiers of LINA's own.
  std::string id;
  std::string name;
  /// The unit, as the plugin gives it ("dB", "%"); may be empty.
  std::string label;
  double value{0.0};
  /// The value without LINA's automation: the same as `value`, or for a
  /// parameter that follows an envelope what it goes back to afterwards.
  double restValue{0.0};
  double defaultValue{0.0};
  /// The value as the plugin writes it, with its unit.
  std::string text;
  /// The number of distinct values for a stepped parameter; 0 for one that is
  /// continuous.
  int steps{0};
  bool automatable{true};
  /// The values of a choice between named ones, in order. They need not be
  /// evenly spaced (an LV2 enumeration), nor go up to 1: a built-in device's
  /// list may have room for later choices (dsp::ParameterInfo::choiceRoom).
  /// Empty for any other parameter, whose steps, if it has some, are evenly
  /// spaced from 0 to 1.
  std::vector<double> choices;

  friend bool operator==(const DeviceParameter &,
                         const DeviceParameter &) = default;
};

} // namespace lina::engine

#endif // LINA_ENGINE_DEVICES_HPP
