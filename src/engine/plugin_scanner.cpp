// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/plugin_scanner.hpp"

#include "lina/engine/internal/plugin_scan.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <system_error>
#include <tuple>
#include <utility>

namespace lina::engine {

namespace {

using internal::ScanCache;
using internal::ScanUnit;

std::optional<std::string> readFile(const std::filesystem::path &path) {
  std::ifstream const in(path, std::ios::binary);
  if (!in) {
    return std::nullopt;
  }
  std::ostringstream content;
  content << in.rdbuf();
  return content.str();
}

/// A new, empty folder under the system's temporary folder, removed with
/// everything in it when the object goes. Empty when none could be made;
/// the children then cannot report and every unit fails with the reason.
class ReportFolder {
public:
  ReportFolder() {
    std::error_code error;
    std::string name =
        (std::filesystem::temp_directory_path(error) / "lina-scan-XXXXXX")
            .string();
    if (!error && ::mkdtemp(name.data()) != nullptr) {
      path_ = name;
    }
  }
  ~ReportFolder() {
    std::error_code ignored;
    if (!path_.empty()) {
      std::filesystem::remove_all(path_, ignored);
    }
  }

  ReportFolder(const ReportFolder &) = delete;
  ReportFolder &operator=(const ReportFolder &) = delete;
  ReportFolder(ReportFolder &&) = delete;
  ReportFolder &operator=(ReportFolder &&) = delete;

  [[nodiscard]] const std::filesystem::path &path() const { return path_; }

private:
  std::filesystem::path path_;
};

/// Runs one child and reads what it wrote to `result`, which is removed
/// afterwards. A child that did not end with status 0, or wrote nothing,
/// gives the reason.
std::expected<std::string, std::string>
runAndRead(const ScannerConfig &config, std::vector<std::string> arguments,
           const std::filesystem::path &result,
           std::chrono::milliseconds timeout, const std::stop_token &stop) {
  std::error_code ignored;
  std::filesystem::remove(result, ignored);
  arguments.insert(arguments.begin(), std::string(pluginScanChildFlag));
  const internal::ChildResult ended =
      internal::runChild(config.childProgram, arguments, timeout, stop);
  auto content = readFile(result);
  std::filesystem::remove(result, ignored);
  if (ended.kind != internal::ChildResult::Kind::Exited || ended.code != 0) {
    return std::unexpected(internal::describeFailure(ended, timeout));
  }
  if (!content) {
    return std::unexpected("the scanner left no report");
  }
  return std::move(*content);
}

std::vector<std::string>
folderArguments(const std::vector<std::filesystem::path> &folders) {
  std::vector<std::string> arguments;
  arguments.reserve(folders.size());
  for (const std::filesystem::path &folder : folders) {
    arguments.push_back(folder.string());
  }
  return arguments;
}

/// The unit as one child examines it.
ScanUnit examine(const ScannerConfig &config, ScanUnit unit,
                 const std::filesystem::path &result,
                 const std::stop_token &stop) {
  std::vector<std::string> arguments{
      "scan",
      unit.format,
      unit.location,
      result.string(),
  };
  if (unit.format == lv2Format) {
    const auto folders = folderArguments(config.folders.lv2);
    arguments.insert(arguments.end(), folders.begin(), folders.end());
  }
  unit.plugins.clear();
  unit.failure.clear();
  const auto content =
      runAndRead(config, std::move(arguments), result, config.timeout, stop);
  if (!content) {
    unit.failure = content.error();
    return unit;
  }
  auto report = internal::readChildReport(*content);
  if (!report) {
    unit.failure = report.error();
    return unit;
  }
  unit.plugins = std::move(report->plugins);
  if (!report->failures.empty()) {
    std::string reasons;
    for (const std::string &failure : report->failures) {
      reasons += (reasons.empty() ? "" : "; ") + failure;
    }
    unit.failure = reasons;
  } else if (unit.plugins.empty()) {
    unit.failure = "no plugin found";
  }
  return unit;
}

/// The units of the last scan, by format and location.
using Known = std::map<std::pair<std::string, std::string>, ScanUnit>;

Known readKnown(const std::filesystem::path &cacheFile) {
  Known known;
  const auto content = readFile(cacheFile);
  auto cache = content ? internal::readScanCache(*content)
                       : std::unexpected(std::string());
  if (cache) {
    for (ScanUnit &unit : cache->units) {
      auto key = std::pair{unit.format, unit.location};
      known.emplace(std::move(key), std::move(unit));
    }
  }
  return known;
}

/// What there is to examine now, and why the LV2 plugins could not be
/// listed, if they could not.
struct Found {
  std::vector<ScanUnit> units;
  std::optional<std::string> listFailure;
};

/// The VST3 bundles, and the LV2 plugins a child lists. Without a listing
/// (it failed, or the scan is stopped), the LV2 plugins of the cache are
/// taken as they were.
Found findUnits(const ScannerConfig &config, const Known &known,
                const std::filesystem::path &result,
                const std::stop_token &stop) {
  Found found{
      .units = internal::findVst3Units(config.folders.vst3),
      .listFailure = {},
  };
  if (config.folders.lv2.empty()) {
    return found;
  }
  if (!stop.stop_requested()) {
    std::vector<std::string> arguments{"list-lv2", result.string()};
    const auto folders = folderArguments(config.folders.lv2);
    arguments.insert(arguments.end(), folders.begin(), folders.end());
    const auto content = runAndRead(config, std::move(arguments), result,
                                    config.listTimeout, stop);
    auto listed = content ? internal::readLv2List(*content)
                          : std::unexpected(content.error());
    if (listed) {
      found.units.insert(found.units.end(),
                         std::make_move_iterator(listed->begin()),
                         std::make_move_iterator(listed->end()));
      return found;
    }
    found.listFailure = listed.error();
  }
  for (const auto &[key, unit] : known) {
    if (unit.format == lv2Format) {
      found.units.push_back(unit);
    }
  }
  return found;
}

/// Whether a unit is to be examined, given what the cache had of it.
bool needsExamining(const ScanUnit *cached, const ScanUnit &unit,
                    const ScanRequest &request) {
  return cached == nullptr || cached->stamp != unit.stamp ||
         request.everything ||
         (!cached->failure.empty() && request.retryFailed);
}

} // namespace

const PluginInfo *
PluginCatalog::find(const model::PluginDescriptor &descriptor) const {
  const auto found =
      std::ranges::find_if(plugins, [&](const PluginInfo &plugin) {
        return plugin.descriptor.format == descriptor.format &&
               plugin.descriptor.identifier == descriptor.identifier;
      });
  return found == plugins.end() ? nullptr : &*found;
}

PluginFolders defaultPluginFolders(const std::filesystem::path &home) {
  // Every one, whether it exists or not: one that does not is passed over
  // when it is searched, and the list stays the same on every machine.
  return {
      .vst3 = {home / ".vst3", "/usr/lib/vst3", "/usr/local/lib/vst3"},
      .lv2 =
          {
              home / ".lv2",
              "/usr/lib/lv2",
              "/usr/local/lib/lv2",
              "/usr/lib64/lv2",
              "/usr/local/lib64/lv2",
          },
  };
}

PluginScanner::PluginScanner(ScannerConfig config)
    : config_(std::move(config)) {}

PluginCatalog PluginScanner::cached() const {
  const auto content = readFile(config_.cacheFile);
  if (!content) {
    return {};
  }
  const auto cache = internal::readScanCache(*content);
  return cache ? internal::catalogOf(*cache) : PluginCatalog{};
}

PluginCatalog
PluginScanner::scan(const ScanRequest &request, const std::stop_token &stop,
                    const std::function<void(const ScanProgress &)> &progress) {
  Known known = readKnown(config_.cacheFile);
  std::error_code ignored;
  std::filesystem::create_directories(config_.cacheFile.parent_path(), ignored);
  // The children report into a folder of this scan's own, so that two
  // scans at once (two LINA processes) never read each other's reports.
  const ReportFolder reports;
  const std::filesystem::path result =
      reports.path().empty()
          ? std::filesystem::path(config_.cacheFile.string() + ".report")
          : reports.path() / "report";

  Found found = findUnits(config_, known, result, stop);
  ScanCache next;
  next.lv2Folders = config_.folders.lv2;
  for (std::size_t done = 0; done < found.units.size(); ++done) {
    ScanUnit &unit = found.units.at(done);
    const auto before = known.find({unit.format, unit.location});
    const ScanUnit *cached = before != known.end() ? &before->second : nullptr;
    if (!stop.stop_requested() && needsExamining(cached, unit, request)) {
      if (progress) {
        progress({
            .done = done,
            .total = found.units.size(),
            .current = unit.location,
        });
      }
      ScanUnit examined = examine(config_, std::move(unit), result, stop);
      // A unit cut short by a stop is not taken: what the cache had stands,
      // and one it did not have is examined by the next scan.
      if (!stop.stop_requested()) {
        next.units.push_back(std::move(examined));
        continue;
      }
    }
    if (cached != nullptr) {
      next.units.push_back(*cached);
    }
  }

  PluginCatalog catalog = internal::catalogOf(next);
  if (found.listFailure) {
    catalog.failed.insert(catalog.failed.begin(),
                          {
                              .format = std::string(lv2Format),
                              .location = "(listing the LV2 plugins)",
                              .reason = *found.listFailure,
                          });
  }
  if (!internal::writeFileAtomically(config_.cacheFile,
                                     internal::writeScanCache(next))) {
    catalog.failed.insert(catalog.failed.begin(),
                          {
                              .format = {},
                              .location = config_.cacheFile.string(),
                              .reason = "the plugin cache could not be written",
                          });
  }
  return catalog;
}

bool isPluginScanChild(std::span<const char *const> arguments) {
  return arguments.size() >= 2 &&
         std::string_view(*std::next(arguments.begin())) == pluginScanChildFlag;
}

} // namespace lina::engine
