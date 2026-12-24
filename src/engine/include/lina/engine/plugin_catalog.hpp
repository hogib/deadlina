// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_ENGINE_PLUGIN_CATALOG_HPP
#define LINA_ENGINE_PLUGIN_CATALOG_HPP

#include "lina/model/track.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace lina::engine {

/// The names of the plugin formats LINA hosts, as a device's
/// model::PluginDescriptor::format holds them
/// (docs/design/15-plugin-hosting.md, "Formats").
inline constexpr std::string_view vst3Format = "VST3";
inline constexpr std::string_view lv2Format = "LV2";

/// What a plugin's files looked like when it was scanned: their total size
/// in bytes and the newest modification time in nanoseconds since the epoch
/// (for a bundle, over the files in it). A plugin is scanned again when
/// either differs.
struct FileStamp {
  std::uint64_t size{0};
  std::int64_t modified{0};

  friend bool operator==(const FileStamp &, const FileStamp &) = default;
};

/// One plugin a scan found, loaded and ran.
struct PluginInfo {
  /// What a device that uses the plugin stores: the format; the format's
  /// own identifier, which finds the plugin again wherever it is installed
  /// (an LV2 plugin's URI; a VST3 plugin's 128-bit class ID as 32
  /// upper-case hexadecimal digits, as its module's factory gives it); its
  /// name, vendor and version as the plugin gives them (LV2 plugins give no
  /// version).
  model::PluginDescriptor descriptor;
  /// Instrument or audio effect, from the plugin's own description
  /// (docs/design/15-plugin-hosting.md, "Running plugins", 3).
  model::DeviceRole role{model::DeviceRole::AudioEffect};
  /// Where it was found: a VST3 bundle, or for LV2 the plugin's URI.
  std::string location;
  int inputChannels{0};
  int outputChannels{0};
  /// The engine's own description of the plugin, from which it makes the
  /// plugin. Opaque.
  std::string hostData;

  friend bool operator==(const PluginInfo &, const PluginInfo &) = default;
};

/// A plugin that crashed, hung or failed while it was scanned, and is not
/// scanned again until its file changes or a rescan asks for it
/// (docs/design/15-plugin-hosting.md, "Scanning", 2).
struct FailedPlugin {
  std::string format;
  /// A VST3 bundle, or an LV2 plugin's URI.
  std::string location;
  /// Why, for people: "crashed (signal 6, Aborted)", "did not answer within
  /// 30 s", ...
  std::string reason;

  friend bool operator==(const FailedPlugin &, const FailedPlugin &) = default;
};

/// The plugins found by a scan (PluginScanner), and the ones that failed.
struct PluginCatalog {
  /// Ordered by format, then identifier.
  std::vector<PluginInfo> plugins;
  /// Ordered by format, then location.
  std::vector<FailedPlugin> failed;
  /// The folders LV2 bundles were looked for in. The engine reads the
  /// bundles there, as the scan did, to make the plugins.
  std::vector<std::filesystem::path> lv2Folders;

  /// The plugin a device names by format and identifier, or null. A plugin
  /// found in more than one place is the first in the catalog's order; the
  /// engine plays that one.
  [[nodiscard]] const PluginInfo *
  find(const model::PluginDescriptor &descriptor) const;

  friend bool operator==(const PluginCatalog &,
                         const PluginCatalog &) = default;
};

} // namespace lina::engine

#endif // LINA_ENGINE_PLUGIN_CATALOG_HPP
