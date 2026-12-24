// SPDX-License-Identifier: GPL-3.0-or-later
//
// The parts of plugin scanning (lina/engine/plugin_scanner.hpp) that tests
// reach one by one: the cache, the units a scan examines, running a child
// process with a time limit, and the files a child leaves.
//
// A unit is what one child examines: a VST3 bundle, or one LV2 plugin by URI.
// The cache holds one entry per unit with the stamp of its file and either
// the plugins found in it or why it failed.
#ifndef LINA_ENGINE_INTERNAL_PLUGIN_SCAN_HPP
#define LINA_ENGINE_INTERNAL_PLUGIN_SCAN_HPP

#include "lina/engine/plugin_catalog.hpp"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace lina::engine::internal {

/// What LINA keeps of a plugin JUCE describes (see PluginInfo), under the
/// format's own identifier (a VST3 class ID as 32 hexadecimal digits, an LV2
/// URI). The description goes into `hostData` without the time it was made,
/// so that the same plugin always gives the same text. The cache and the
/// children's reports keep the identifier next to it.
[[nodiscard]] PluginInfo infoOf(const juce::PluginDescription &description,
                                std::string identifier);

/// The library of a VST3 bundle on this machine
/// (Contents/<processor>-linux/<name>.so), or the path itself for a module
/// that is a single file.
[[nodiscard]] std::filesystem::path
vst3Library(const std::filesystem::path &bundle);

/// The description back from PluginInfo::hostData, or nothing when that is
/// not one.
[[nodiscard]] std::optional<juce::PluginDescription>
descriptionOf(const PluginInfo &info);

/// A VST3 class identifier, as the module's factory gives it.
using Vst3ClassId = std::array<unsigned char, 16>;

/// The identifier as LINA stores it: 32 upper-case hexadecimal digits, the
/// bytes in order, as the VST3 SDK writes a class ID on Linux.
[[nodiscard]] std::string vst3ClassIdText(const Vst3ClassId &id);

/// The number JUCE derives from a VST3 class ID for
/// juce::PluginDescription::uniqueId: a hash of its four 32-bit words. Not
/// unique; used only to match JUCE's descriptions to the classes a module
/// lists.
[[nodiscard]] int juceVst3UniqueId(const Vst3ClassId &id);

/// An audio effect class of a VST3 module, as its factory lists it.
struct Vst3Class {
  Vst3ClassId id{};
  std::string name;
};

/// The stored class ID of the class JUCE describes with `juceUniqueId` and
/// `name`: the class whose ID gives JUCE's number, and of several such the
/// one of that name. Empty when none does.
[[nodiscard]] std::string vst3ClassIdOf(int juceUniqueId, std::string_view name,
                                        const std::vector<Vst3Class> &classes);

/// One unit as the cache keeps it.
struct ScanUnit {
  std::string format;
  /// A VST3 bundle's path, or an LV2 plugin's URI.
  std::string location;
  FileStamp stamp;
  /// What it held, when examining it succeeded.
  std::vector<PluginInfo> plugins;
  /// Why examining it failed; empty when it did not.
  std::string failure;

  friend bool operator==(const ScanUnit &, const ScanUnit &) = default;
};

/// The cache file: the units of the last scan, and the LV2 folders it used.
struct ScanCache {
  std::vector<ScanUnit> units;
  std::vector<std::filesystem::path> lv2Folders;

  friend bool operator==(const ScanCache &, const ScanCache &) = default;
};

/// The cache's text. Units are written in the order given.
[[nodiscard]] std::string writeScanCache(const ScanCache &cache);
/// Reads what writeScanCache() wrote. Anything else, a cache of another
/// version among it, is an error.
[[nodiscard]] std::expected<ScanCache, std::string>
readScanCache(const std::string &text);

/// The catalog the units give: every plugin of a unit that succeeded, every
/// unit that failed, both in the catalog's order.
[[nodiscard]] PluginCatalog catalogOf(const ScanCache &cache);

/// The VST3 bundles (and single-file VST3 modules) in `folders` and below,
/// in sorted order, with their stamps (stampOf()). A folder that does not
/// exist is skipped.
[[nodiscard]] std::vector<ScanUnit>
findVst3Units(const std::vector<std::filesystem::path> &folders);

/// Writes `content` to a temporary file of its own next to `path` (`path`
/// plus ".tmp." and six random characters) and renames it over `path`, so
/// that the file is always whole, also when two processes write it at once
/// (the last rename wins). False when either step fails.
[[nodiscard]] bool writeFileAtomically(const std::filesystem::path &path,
                                       const std::string &content);

/// The LV2 bundles in `folders` (folders named *.lv2 directly in them) by
/// the URIs their manifest.ttl names, written out or as prefixed names; a
/// URI named in more than one bundle goes to the first. JUCE gives no
/// bundle for a plugin's URI, and the scanner stamps an LV2 plugin with its
/// bundle's files.
[[nodiscard]] std::map<std::string, std::filesystem::path>
lv2BundlesByUri(const std::vector<std::filesystem::path> &folders);

/// One stamp over every LV2 bundle in `folders`: for a plugin whose bundle
/// the manifests do not tell (lv2BundlesByUri()), so that any change there
/// has it examined again.
[[nodiscard]] FileStamp
stampOfLv2Folders(const std::vector<std::filesystem::path> &folders);

/// The stamp of a file, or of a bundle: the total size of the regular files
/// in it and the newest modification time of anything in it, over at most
/// 4096 entries. Nothing when the path cannot be read.
[[nodiscard]] std::optional<FileStamp>
stampOf(const std::filesystem::path &path);

/// How a child process ended.
struct ChildResult {
  enum class Kind : std::uint8_t {
    Exited,
    Signalled,
    TimedOut,
    Stopped,
    /// The child ended but its end could not be read: the system reaped it
    /// itself.
    Lost,
    NotStarted,
  };
  Kind kind{Kind::NotStarted};
  /// The exit status, or the signal's number.
  int code{0};
  /// NotStarted: why. TimedOut and Stopped: "it could not be stopped" when
  /// the killed child did not end within two seconds and was left.
  std::string error;
};

/// Runs `program` with `arguments` (not counting the program) and waits for
/// it, at most `timeout`; then, or when `stop` is requested, the child is
/// killed and its end waited for at most two more seconds. Its standard input
/// and output are /dev/null, its standard error is this process's, and no other
/// descriptor of this process reaches it. Linux only (process file
/// descriptors).
[[nodiscard]] ChildResult runChild(const std::filesystem::path &program,
                                   const std::vector<std::string> &arguments,
                                   std::chrono::milliseconds timeout,
                                   const std::stop_token &stop);

/// A reason for the failed list, for a child that did not end with status 0.
[[nodiscard]] std::string describeFailure(const ChildResult &result,
                                          std::chrono::milliseconds timeout);

/// What a scan child writes for one unit: the plugins it found and could
/// make, or what went wrong with each one that it could not.
struct ChildReport {
  std::vector<PluginInfo> plugins;
  std::vector<std::string> failures;

  friend bool operator==(const ChildReport &, const ChildReport &) = default;
};

[[nodiscard]] std::string writeChildReport(const ChildReport &report);
[[nodiscard]] std::expected<ChildReport, std::string>
readChildReport(const std::string &text);

/// What a listing child writes: the LV2 plugins by URI with their stamps.
[[nodiscard]] std::string writeLv2List(const std::vector<ScanUnit> &units);
[[nodiscard]] std::expected<std::vector<ScanUnit>, std::string>
readLv2List(const std::string &text);

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_PLUGIN_SCAN_HPP
