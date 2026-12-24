// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_ENGINE_PLUGIN_SCANNER_HPP
#define LINA_ENGINE_PLUGIN_SCANNER_HPP

#include "lina/engine/plugin_catalog.hpp"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace lina::engine {

/// Where plugins are looked for.
struct PluginFolders {
  std::vector<std::filesystem::path> vst3;
  std::vector<std::filesystem::path> lv2;

  friend bool operator==(const PluginFolders &,
                         const PluginFolders &) = default;
};

/// The usual places on Linux: ~/.vst3, /usr/lib/vst3 and /usr/local/lib/vst3
/// for VST3; ~/.lv2, /usr/lib/lv2, /usr/local/lib/lv2 and their lib64 forms
/// for LV2. All of them, whether they exist or not. `home` is the user's home
/// folder.
[[nodiscard]] PluginFolders
defaultPluginFolders(const std::filesystem::path &home);

struct ScannerConfig {
  /// Where the results are kept between runs. Read by cached(), written by
  /// scan() through a temporary file next to it.
  std::filesystem::path cacheFile;
  /// The program to run as the scanner child: the LINA executable in the
  /// application. It is given pluginScanChildFlag as its first argument and
  /// must then call runPluginScanChild() (see isPluginScanChild()).
  std::filesystem::path childProgram;
  PluginFolders folders;
  /// How long one plugin may take to be examined before its child is
  /// killed and the plugin listed as failed.
  std::chrono::milliseconds timeout{30'000};
  /// How long listing the LV2 plugins may take. The listing reads every
  /// bundle's description; it runs no plugin code.
  std::chrono::milliseconds listTimeout{60'000};
};

/// What scan() looks at again.
struct ScanRequest {
  /// Plugins that failed before are tried again even if their file has not
  /// changed.
  bool retryFailed{false};
  /// Every plugin is examined again, whatever the cache says.
  bool everything{false};
};

/// How far a scan has got, for showing progress: `done` of `total` plugins
/// examined, the last one being `current`.
struct ScanProgress {
  std::size_t done{0};
  std::size_t total{0};
  std::string current;
};

/// Finds the plugins installed on the machine, out of process
/// (docs/design/15-plugin-hosting.md, "Scanning").
///
/// Each VST3 bundle and each LV2 plugin is examined by a child process of
/// its own: the child finds the plugins in it, makes each one, runs a block
/// of silence through it and reports them, so that a plugin that crashes or
/// hangs while being examined takes only its child down. A child that dies,
/// fails, or has not finished after the timeout (it is then killed) puts the
/// plugin on the failed list with the reason. LV2 plugins are listed by URI,
/// by one more child that reads the bundles' descriptions.
///
/// The results are cached with a stamp of each plugin's files: for a VST3
/// bundle, and for an LV2 plugin's bundle (found by the URIs its manifest
/// names), the total size of the files in it and the newest time of
/// anything in it. A plugin whose files are unchanged is not examined
/// again, nor is one that failed, unless the request says so.
///
/// Children report into a folder of the scan's own under the system's
/// temporary folder, and the cache is written whole through a temporary
/// file of its own and a rename, so two scans of one cache at once (two
/// LINA processes) do not disturb each other; the last to finish writes the
/// cache.
///
/// LV2: the engine always reads the system's LV2 folders as well. When none
/// of the folders given is one of them, only the plugins in the folders
/// given are listed; otherwise every plugin found is.
///
/// Thread-safe in the sense that it holds no state between calls but its
/// configuration: run scan() on a worker, never on the message thread, which
/// it would block for as long as the children take. It needs no message
/// thread and no Engine.
class PluginScanner {
public:
  explicit PluginScanner(ScannerConfig config);

  /// What the cache holds, without examining anything: what start-up uses
  /// (doc 11: start-up never waits for a scan). A cache that is missing or
  /// cannot be read gives an empty catalog.
  [[nodiscard]] PluginCatalog cached() const;

  /// Examines what is new, changed, or asked for, writes the cache and
  /// returns the catalog. Plugins whose file is gone are dropped. `stop`
  /// ends the scan early: the child running is killed, and what was
  /// examined so far is kept and written; the rest is as the cache had it.
  /// `progress` is called on the calling thread before each plugin.
  /// A cache that cannot be written is reported in the catalog's failed
  /// list under the cache file's name; the catalog is returned all the same.
  PluginCatalog
  scan(const ScanRequest &request, const std::stop_token &stop = {},
       const std::function<void(const ScanProgress &)> &progress = {});

private:
  ScannerConfig config_;
};

/// The first argument the scanner gives its child.
inline constexpr std::string_view pluginScanChildFlag = "--lina-plugin-scan";

/// True when `arguments` (the whole command line, program first) are those
/// of a scanner child: the second is pluginScanChildFlag. The application
/// checks this first thing in main(), before anything else starts.
[[nodiscard]] bool isPluginScanChild(std::span<const char *const> arguments);

/// Does the work of a scanner child and returns the process's exit status.
/// `arguments` is the whole command line. Initialises JUCE on the calling
/// thread, which must be the process's main thread, and needs no display.
[[nodiscard]] int runPluginScanChild(std::span<const char *const> arguments);

} // namespace lina::engine

#endif // LINA_ENGINE_PLUGIN_SCANNER_HPP
