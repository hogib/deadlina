// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/plugin_scan.hpp"

#include <algorithm>
#include <csignal>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <regex>
#include <system_error>
#include <tuple>
#include <utility>

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/pidfd.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

// The environment a child inherits; POSIX declares it in no header.
extern "C" char **environ; // NOLINT(readability-redundant-declaration)

namespace lina::engine::internal {

namespace {

/// The most files a bundle's stamp looks at.
constexpr std::size_t maxStampedFiles = 4096;
/// How long a killed child is waited for before it is left.
constexpr std::chrono::milliseconds killWait{2000};

constexpr int cacheVersion = 2;
const char *const identifierAttribute = "identifier";
constexpr const char *cacheTag = "LINA_PLUGIN_CACHE";
constexpr const char *unitTag = "UNIT";
constexpr const char *folderTag = "LV2_FOLDER";
constexpr const char *reportTag = "LINA_PLUGIN_REPORT";
constexpr const char *failureTag = "FAILURE";
constexpr const char *listTag = "LINA_LV2_LIST";
constexpr const char *pluginTag = "PLUGIN";

std::string text(const juce::String &value) { return value.toStdString(); }

juce::String juceText(const std::string &value) {
  return juce::String::fromUTF8(value.data(), static_cast<int>(value.size()));
}

std::string singleLine(const juce::XmlElement &element) {
  return text(element.toString(
      juce::XmlElement::TextFormat().withoutHeader().singleLine()));
}

std::unique_ptr<juce::XmlElement> parse(const std::string &content) {
  return juce::parseXML(juceText(content));
}

void writeStamp(juce::XmlElement &element, const FileStamp &stamp) {
  element.setAttribute("size",
                       juce::String(static_cast<juce::int64>(stamp.size)));
  element.setAttribute("modified", juce::String(stamp.modified));
}

FileStamp readStamp(const juce::XmlElement &element) {
  return {
      .size = static_cast<std::uint64_t>(
          element.getStringAttribute("size").getLargeIntValue()),
      .modified = element.getStringAttribute("modified").getLargeIntValue(),
  };
}

void addPlugins(juce::XmlElement &parent,
                const std::vector<PluginInfo> &plugins) {
  for (const PluginInfo &plugin : plugins) {
    if (auto element = juce::parseXML(juceText(plugin.hostData))) {
      element->setAttribute(identifierAttribute,
                            juceText(plugin.descriptor.identifier));
      parent.addChildElement(element.release());
    }
  }
}

std::expected<std::vector<PluginInfo>, std::string>
readPlugins(const juce::XmlElement &parent) {
  std::vector<PluginInfo> plugins;
  for (const auto *element : parent.getChildWithTagNameIterator(pluginTag)) {
    // Every element here is a PLUGIN, which JUCE always takes; what it holds
    // decides.
    juce::PluginDescription description;
    std::ignore = description.loadFromXml(*element);
    const juce::String identifier =
        element->getStringAttribute(identifierAttribute);
    if (description.pluginFormatName.isEmpty() ||
        description.fileOrIdentifier.isEmpty() || identifier.isEmpty()) {
      return std::unexpected("a plugin description cannot be read");
    }
    plugins.push_back(infoOf(description, identifier.toStdString()));
  }
  return plugins;
}

const char *signalName(int signal) {
  const char *name = ::sigdescr_np(signal);
  return name != nullptr ? name : "unknown signal";
}

} // namespace

std::filesystem::path vst3Library(const std::filesystem::path &bundle) {
  utsname machine{};
  ::uname(&machine);
  auto const library =
      bundle / "Contents" /
      (std::string(static_cast<const char *>(machine.machine)) + "-linux") /
      (bundle.stem().string() + ".so");
  std::error_code error;
  return std::filesystem::is_regular_file(library, error) ? library : bundle;
}

std::string vst3ClassIdText(const Vst3ClassId &id) {
  std::string text;
  text.reserve(id.size() * 2);
  for (const unsigned char byte : id) {
    constexpr std::string_view digits = "0123456789ABCDEF";
    text += digits.at(byte >> 4U);
    text += digits.at(byte & 0x0FU);
  }
  return text;
}

int juceVst3UniqueId(const Vst3ClassId &id) {
  std::uint32_t hash = 0;
  for (std::size_t word = 0; word < id.size(); word += 4) {
    const std::uint32_t value = (std::uint32_t{id.at(word)} << 24U) |
                                (std::uint32_t{id.at(word + 1)} << 16U) |
                                (std::uint32_t{id.at(word + 2)} << 8U) |
                                std::uint32_t{id.at(word + 3)};
    hash = (hash * 31U) + value;
  }
  return static_cast<int>(hash);
}

std::string vst3ClassIdOf(int juceUniqueId, std::string_view name,
                          const std::vector<Vst3Class> &classes) {
  const Vst3Class *chosen = nullptr;
  for (const Vst3Class &candidate : classes) {
    if (juceVst3UniqueId(candidate.id) == juceUniqueId &&
        (chosen == nullptr || candidate.name == name)) {
      chosen = &candidate;
    }
  }
  return chosen != nullptr ? vst3ClassIdText(chosen->id) : std::string();
}

PluginInfo infoOf(const juce::PluginDescription &description,
                  std::string identifier) {
  PluginInfo info;
  info.descriptor.format = text(description.pluginFormatName);
  info.descriptor.identifier = std::move(identifier);
  info.descriptor.name = text(description.name);
  info.descriptor.vendor = text(description.manufacturerName);
  info.descriptor.version = text(description.version);
  info.role = description.isInstrument ? model::DeviceRole::Instrument
                                       : model::DeviceRole::AudioEffect;
  info.location = text(description.fileOrIdentifier);
  info.inputChannels = description.numInputChannels;
  info.outputChannels = description.numOutputChannels;

  juce::PluginDescription stable = description;
  stable.lastInfoUpdateTime = juce::Time();
  info.hostData = singleLine(*stable.createXml());
  return info;
}

std::optional<juce::PluginDescription> descriptionOf(const PluginInfo &info) {
  const auto element = parse(info.hostData);
  juce::PluginDescription description;
  if (element == nullptr || !description.loadFromXml(*element)) {
    return std::nullopt;
  }
  return description;
}

std::string writeScanCache(const ScanCache &cache) {
  juce::XmlElement root(cacheTag);
  root.setAttribute("version", cacheVersion);
  for (const std::filesystem::path &folder : cache.lv2Folders) {
    root.createNewChildElement(folderTag)->setAttribute(
        "path", juceText(folder.string()));
  }
  for (const ScanUnit &unit : cache.units) {
    auto *element = root.createNewChildElement(unitTag);
    element->setAttribute("format", juceText(unit.format));
    element->setAttribute("location", juceText(unit.location));
    writeStamp(*element, unit.stamp);
    if (!unit.failure.empty()) {
      element->setAttribute("failure", juceText(unit.failure));
    }
    addPlugins(*element, unit.plugins);
  }
  return text(root.toString());
}

std::expected<ScanCache, std::string> readScanCache(const std::string &text) {
  const auto root = parse(text);
  if (root == nullptr || !root->hasTagName(cacheTag)) {
    return std::unexpected("not a plugin cache");
  }
  if (root->getIntAttribute("version") != cacheVersion) {
    return std::unexpected("a plugin cache of another version");
  }
  ScanCache cache;
  for (const auto *folder : root->getChildWithTagNameIterator(folderTag)) {
    cache.lv2Folders.emplace_back(
        folder->getStringAttribute("path").toStdString());
  }
  for (const auto *element : root->getChildWithTagNameIterator(unitTag)) {
    ScanUnit unit;
    unit.format = element->getStringAttribute("format").toStdString();
    unit.location = element->getStringAttribute("location").toStdString();
    unit.stamp = readStamp(*element);
    unit.failure = element->getStringAttribute("failure").toStdString();
    auto plugins = readPlugins(*element);
    if (!plugins) {
      return std::unexpected(plugins.error());
    }
    unit.plugins = std::move(*plugins);
    cache.units.push_back(std::move(unit));
  }
  return cache;
}

PluginCatalog catalogOf(const ScanCache &cache) {
  PluginCatalog catalog;
  catalog.lv2Folders = cache.lv2Folders;
  for (const ScanUnit &unit : cache.units) {
    catalog.plugins.insert(catalog.plugins.end(), unit.plugins.begin(),
                           unit.plugins.end());
    if (!unit.failure.empty()) {
      catalog.failed.push_back({
          .format = unit.format,
          .location = unit.location,
          .reason = unit.failure,
      });
    }
  }
  std::ranges::sort(catalog.plugins, {}, [](const PluginInfo &plugin) {
    return std::tie(plugin.descriptor.format, plugin.descriptor.identifier,
                    plugin.location);
  });
  std::ranges::sort(catalog.failed, {}, [](const FailedPlugin &failed) {
    return std::tie(failed.format, failed.location);
  });
  return catalog;
}

bool writeFileAtomically(const std::filesystem::path &path,
                         const std::string &content) {
  // A name of its own, so that two processes writing the same file at once
  // never write into each other's temporary file.
  std::string name = path.string() + ".tmp.XXXXXX";
  const int descriptor = ::mkstemp(name.data());
  if (descriptor < 0) {
    return false;
  }
  ::close(descriptor);
  std::error_code error;
  {
    std::ofstream out(name, std::ios::binary | std::ios::trunc);
    out << content << std::flush;
    if (out) {
      std::filesystem::rename(name, path, error);
    } else {
      error = std::make_error_code(std::errc::io_error);
    }
  }
  if (error) {
    std::filesystem::remove(name, error);
    return false;
  }
  return true;
}

std::map<std::string, std::filesystem::path>
lv2BundlesByUri(const std::vector<std::filesystem::path> &folders) {
  static const std::regex prefixPattern(
      R"((?:@prefix|PREFIX)\s+([A-Za-z0-9_-]*):\s*<([^>]*)>)");
  static const std::regex uriPattern(R"(<([^>\s]+)>)");
  static const std::regex namePattern(
      R"(([A-Za-z][A-Za-z0-9_-]*):([A-Za-z0-9_.-]*))");
  constexpr std::uintmax_t largestManifest = std::uintmax_t{1} << 20U;
  std::map<std::string, std::filesystem::path> bundles;
  for (const std::filesystem::path &folder : folders) {
    std::error_code error;
    std::filesystem::directory_iterator walk(
        folder, std::filesystem::directory_options::skip_permission_denied,
        error);
    for (; !error && walk != std::filesystem::directory_iterator();
         walk.increment(error)) {
      const std::filesystem::path manifest = walk->path() / "manifest.ttl";
      std::error_code ignored;
      if (walk->path().extension() != ".lv2" ||
          std::filesystem::file_size(manifest, ignored) > largestManifest) {
        continue;
      }
      std::ifstream in(manifest, std::ios::binary);
      const std::string text((std::istreambuf_iterator<char>(in)),
                             std::istreambuf_iterator<char>());
      std::map<std::string, std::string> prefixes;
      for (auto match =
               std::sregex_iterator(text.begin(), text.end(), prefixPattern);
           match != std::sregex_iterator(); ++match) {
        prefixes.insert_or_assign(match->str(1), match->str(2));
      }
      for (auto match =
               std::sregex_iterator(text.begin(), text.end(), uriPattern);
           match != std::sregex_iterator(); ++match) {
        bundles.emplace(match->str(1), walk->path());
      }
      for (auto match =
               std::sregex_iterator(text.begin(), text.end(), namePattern);
           match != std::sregex_iterator(); ++match) {
        const auto prefix = prefixes.find(match->str(1));
        if (prefix != prefixes.end()) {
          bundles.emplace(prefix->second + match->str(2), walk->path());
        }
      }
    }
  }
  return bundles;
}

std::optional<FileStamp> stampOf(const std::filesystem::path &path) {
  const auto nanosecondsOf = [](std::filesystem::file_time_type time) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::file_clock::to_sys(time).time_since_epoch())
        .count();
  };
  std::error_code error;
  const std::filesystem::directory_entry top(path, error);
  const auto modified = top.last_write_time(error);
  if (error) {
    return std::nullopt;
  }
  FileStamp stamp{.size = 0, .modified = nanosecondsOf(modified)};
  if (!top.is_directory(error)) {
    stamp.size = top.file_size(error);
    return stamp;
  }
  // A bundle: the total size of its regular files and the newest time of
  // anything in it, so that a file rewritten in place is noticed. A folder
  // in it that cannot be read ends the walk: what was seen is the stamp.
  std::filesystem::recursive_directory_iterator walk(path, error);
  for (std::size_t seen = 0;
       !error && seen < maxStampedFiles &&
       walk != std::filesystem::recursive_directory_iterator();
       walk.increment(error), ++seen) {
    std::error_code ignored;
    stamp.modified =
        std::max(stamp.modified, nanosecondsOf(walk->last_write_time(ignored)));
    if (walk->is_regular_file(ignored)) {
      stamp.size += walk->file_size(ignored);
    }
  }
  return stamp;
}

FileStamp stampOfLv2Folders(const std::vector<std::filesystem::path> &folders) {
  FileStamp all;
  for (const std::filesystem::path &folder : folders) {
    std::error_code error;
    std::filesystem::directory_iterator walk(
        folder, std::filesystem::directory_options::skip_permission_denied,
        error);
    for (; !error && walk != std::filesystem::directory_iterator();
         walk.increment(error)) {
      if (walk->path().extension() == ".lv2") {
        const FileStamp bundle = stampOf(walk->path()).value_or(FileStamp{});
        all.size += bundle.size;
        all.modified = std::max(all.modified, bundle.modified);
      }
    }
  }
  return all;
}

std::vector<ScanUnit>
findVst3Units(const std::vector<std::filesystem::path> &folders) {
  std::vector<ScanUnit> units;
  for (const std::filesystem::path &folder : folders) {
    std::error_code error;
    std::filesystem::recursive_directory_iterator walk(
        folder, std::filesystem::directory_options::skip_permission_denied,
        error);
    for (; !error && walk != std::filesystem::recursive_directory_iterator();
         walk.increment(error)) {
      const std::filesystem::path &path = walk->path();
      if (path.extension() != ".vst3") {
        continue;
      }
      // A bundle is a unit of its own: nothing inside it is looked at.
      if (walk->is_directory(error)) {
        walk.disable_recursion_pending();
      }
      const auto stamp = stampOf(path);
      if (!stamp) {
        continue;
      }
      units.push_back({
          .format = std::string(vst3Format),
          .location = path.string(),
          .stamp = *stamp,
          .plugins = {},
          .failure = {},
      });
    }
  }
  std::ranges::sort(units, {}, &ScanUnit::location);
  const auto [first, last] =
      std::ranges::unique(units, {}, &ScanUnit::location);
  units.erase(first, last);
  return units;
}

ChildResult runChild(const std::filesystem::path &program,
                     const std::vector<std::string> &arguments,
                     std::chrono::milliseconds timeout,
                     const std::stop_token &stop) {
  std::vector<std::string> strings;
  strings.push_back(program.string());
  strings.insert(strings.end(), arguments.begin(), arguments.end());
  std::vector<char *> argv;
  argv.reserve(strings.size() + 1);
  for (std::string &argument : strings) {
    argv.push_back(argument.data());
  }
  argv.push_back(nullptr);

  posix_spawn_file_actions_t actions{};
  ::posix_spawn_file_actions_init(&actions);
  ::posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null",
                                     O_RDONLY, 0);
  ::posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null",
                                     O_WRONLY, 0);
  // Nothing else this process has open reaches the child: JUCE and ALSA
  // leave descriptors without close-on-exec.
  ::posix_spawn_file_actions_addclosefrom_np(&actions, STDERR_FILENO + 1);
  pid_t child = 0;
  const int spawned = ::posix_spawn(&child, program.c_str(), &actions, nullptr,
                                    argv.data(), environ);
  ::posix_spawn_file_actions_destroy(&actions);
  if (spawned != 0) {
    return {
        .kind = ChildResult::Kind::NotStarted,
        .code = 0,
        .error = std::system_category().message(spawned),
    };
  }

  // Waits on the child's process file descriptor, in slices so that a stop
  // request is seen within one. Where the system gives none (an old kernel,
  // a container that forbids it) poll() just waits out each slice.
  const int process = ::pidfd_open(child, 0U);
  const auto waitFor = [process](std::chrono::milliseconds time) {
    pollfd watched{.fd = process, .events = POLLIN, .revents = 0};
    ::poll(&watched, 1, static_cast<int>(time.count()));
  };
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  constexpr std::chrono::milliseconds slice{100};
  ChildResult::Kind ending = ChildResult::Kind::Exited;
  int status = 0;
  for (;;) {
    const pid_t ended = ::waitpid(child, &status, WNOHANG);
    if (ended == child) {
      break;
    }
    // ECHILD: the system reaped the child itself (SIGCHLD ignored), and
    // its number may already be another process's.
    if (ended < 0) {
      ::close(process);
      return {.kind = ChildResult::Kind::Lost, .code = 0, .error = {}};
    }
    if (stop.stop_requested()) {
      ending = ChildResult::Kind::Stopped;
      break;
    }
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    if (left <= std::chrono::milliseconds::zero()) {
      ending = ChildResult::Kind::TimedOut;
      break;
    }
    waitFor(std::min(left, slice));
  }
  if (ending == ChildResult::Kind::Exited) {
    ::close(process);
    if (WIFSIGNALED(status)) {
      return {
          .kind = ChildResult::Kind::Signalled,
          .code = WTERMSIG(status),
          .error = {},
      };
    }
    return {
        .kind = ChildResult::Kind::Exited,
        .code = WEXITSTATUS(status),
        .error = {},
    };
  }
  // The child is still ours, unreaped, so its number is still its own.
  if (::pidfd_send_signal(process, SIGKILL, nullptr, 0) != 0) {
    ::kill(child, SIGKILL);
  }
  // A child stuck in the kernel may not die at once: it is waited for a
  // while and then left, so that the scan, and the application, can end.
  waitFor(killWait);
  const bool reaped = ::waitpid(child, &status, WNOHANG) == child;
  ::close(process);
  return {
      .kind = ending,
      .code = 0,
      .error = reaped ? std::string() : std::string("it could not be stopped"),
  };
}

std::string describeFailure(const ChildResult &result,
                            std::chrono::milliseconds timeout) {
  const std::string stuck = result.error.empty() ? "" : ", and " + result.error;
  switch (result.kind) {
  case ChildResult::Kind::Exited:
    return "the scanner exited with status " + std::to_string(result.code);
  case ChildResult::Kind::Signalled:
    return "crashed (signal " + std::to_string(result.code) + ", " +
           signalName(result.code) + ")";
  case ChildResult::Kind::TimedOut:
    return "did not finish within " + std::to_string(timeout.count()) + " ms" +
           stuck;
  case ChildResult::Kind::Stopped:
    return "the scan was stopped" + stuck;
  case ChildResult::Kind::Lost:
    return "the scanner's end could not be observed";
  case ChildResult::Kind::NotStarted:
    break;
  }
  return "the scanner could not be started: " + result.error;
}

std::string writeChildReport(const ChildReport &report) {
  juce::XmlElement root(reportTag);
  addPlugins(root, report.plugins);
  for (const std::string &failure : report.failures) {
    root.createNewChildElement(failureTag)
        ->setAttribute("reason", juceText(failure));
  }
  return text(root.toString());
}

std::expected<ChildReport, std::string>
readChildReport(const std::string &text) {
  const auto root = parse(text);
  if (root == nullptr || !root->hasTagName(reportTag)) {
    return std::unexpected("the scanner left no report");
  }
  ChildReport report;
  auto plugins = readPlugins(*root);
  if (!plugins) {
    return std::unexpected(plugins.error());
  }
  report.plugins = std::move(*plugins);
  for (const auto *failure : root->getChildWithTagNameIterator(failureTag)) {
    report.failures.push_back(
        failure->getStringAttribute("reason").toStdString());
  }
  return report;
}

std::string writeLv2List(const std::vector<ScanUnit> &units) {
  juce::XmlElement root(listTag);
  for (const ScanUnit &unit : units) {
    auto *element = root.createNewChildElement(pluginTag);
    element->setAttribute("uri", juceText(unit.location));
    writeStamp(*element, unit.stamp);
  }
  return text(root.toString());
}

std::expected<std::vector<ScanUnit>, std::string>
readLv2List(const std::string &text) {
  const auto root = parse(text);
  if (root == nullptr || !root->hasTagName(listTag)) {
    return std::unexpected("the LV2 listing left no list");
  }
  std::vector<ScanUnit> units;
  for (const auto *element : root->getChildWithTagNameIterator(pluginTag)) {
    units.push_back({
        .format = std::string(lv2Format),
        .location = element->getStringAttribute("uri").toStdString(),
        .stamp = readStamp(*element),
        .plugins = {},
        .failure = {},
    });
  }
  return units;
}

} // namespace lina::engine::internal
