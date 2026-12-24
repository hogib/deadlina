// SPDX-License-Identifier: GPL-3.0-or-later
//
// The scanner child (lina/engine/plugin_scanner.hpp): one process per unit,
// started by PluginScanner with
//
//   <program> --lina-plugin-scan scan VST3 <bundle> <report>
//   <program> --lina-plugin-scan scan LV2 <uri> <report> <lv2 folder>...
//   <program> --lina-plugin-scan list-lv2 <report> <lv2 folder>...
//
// It writes its report to <report> through a temporary file and exits with
// status 0; any other status, or a death, is a failure of the unit.
#include "lina/engine/internal/plugin_scan.hpp"
#include "lina/engine/plugin_scanner.hpp"

#include <juce_audio_processors/juce_audio_processors.h>
#include <pluginterfaces/base/ipluginbase.h>
#include <pluginterfaces/vst/ivstaudioprocessor.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <system_error>
#include <vector>

#include <dlfcn.h>

namespace lina::engine {

namespace {

constexpr int usageStatus = 2;
constexpr int cannotWriteStatus = 3;
constexpr double scanSampleRate = 48'000.0;
constexpr int scanBlockSize = 512;

juce::FileSearchPath
searchPath(const std::vector<std::filesystem::path> &folders) {
  juce::FileSearchPath path;
  for (const std::filesystem::path &folder : folders) {
    path.add(juce::File(juce::String(folder.string())));
  }
  return path;
}

/// Makes the plugin, runs a block of silence through it and asks for its
/// state, which is what hosting it will do first. An error message when it
/// cannot be made.
std::optional<std::string> tryRunning(juce::AudioPluginFormat &format,
                                      const juce::PluginDescription &wanted,
                                      juce::PluginDescription &made) {
  juce::String error;
  const auto instance = format.createInstanceFromDescription(
      wanted, scanSampleRate, scanBlockSize, error);
  if (instance == nullptr) {
    return wanted.name.toStdString() +
           " could not be loaded: " + error.toStdString();
  }
  made = instance->getPluginDescription();
  instance->prepareToPlay(scanSampleRate, scanBlockSize);
  juce::AudioBuffer<float> buffer(std::max({
                                      1,
                                      instance->getTotalNumInputChannels(),
                                      instance->getTotalNumOutputChannels(),
                                  }),
                                  scanBlockSize);
  buffer.clear();
  juce::MidiBuffer midi;
  instance->processBlock(buffer, midi);
  juce::MemoryBlock state;
  instance->getStateInformation(state);
  instance->releaseResources();
  return std::nullopt;
}

/// The audio effect classes a VST3 module's factory lists, read from the
/// module itself: JUCE keeps only a hash of each class ID. The module is
/// loaded, asked and unloaded as the VST3 rules for Linux say (ModuleEntry,
/// GetPluginFactory, ModuleExit). Nothing when it cannot be loaded or has
/// no factory: then it is no VST3 module.
std::optional<std::vector<internal::Vst3Class>>
vst3Classes(const std::filesystem::path &bundle) {
  using Entry = bool (*)(void *);
  using Exit = bool (*)();
  using GetFactory = Steinberg::IPluginFactory *(*)();
  void *module =
      ::dlopen(internal::vst3Library(bundle).c_str(), RTLD_NOW | RTLD_LOCAL);
  if (module == nullptr) {
    return std::nullopt;
  }
  // The symbols are functions; dlsym() hands them over as data pointers.
  // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast)
  auto *entry = reinterpret_cast<Entry>(::dlsym(module, "ModuleEntry"));
  auto *exit = reinterpret_cast<Exit>(::dlsym(module, "ModuleExit"));
  auto *getFactory =
      reinterpret_cast<GetFactory>(::dlsym(module, "GetPluginFactory"));
  // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
  std::optional<std::vector<internal::Vst3Class>> classes;
  const bool entered =
      getFactory != nullptr && (entry == nullptr || entry(module));
  Steinberg::IPluginFactory *factory = entered ? getFactory() : nullptr;
  if (factory != nullptr) {
    classes.emplace();
    for (Steinberg::int32 index = 0; index < factory->countClasses(); ++index) {
      Steinberg::PClassInfo info;
      if (factory->getClassInfo(index, &info) != Steinberg::kResultOk ||
          std::string_view(static_cast<const char *>(info.category)) !=
              kVstAudioEffectClass) {
        continue;
      }
      internal::Vst3Class found;
      std::ranges::transform(
          std::span(info.cid), found.id.begin(),
          [](char byte) { return static_cast<unsigned char>(byte); });
      found.name = juce::String(static_cast<const char *>(info.name))
                       .trim()
                       .toStdString();
      classes->push_back(std::move(found));
    }
    factory->release();
  }
  if (entered && exit != nullptr) {
    exit();
  }
  ::dlclose(module);
  return classes;
}

internal::ChildReport scanVst3(const std::string &bundle) {
  internal::ChildReport report;
  // JUCE would assert on a file that is no module; it is not given one.
  const auto classes = vst3Classes(bundle);
  if (!classes) {
    report.failures.emplace_back("not a VST3 module");
    return report;
  }
  juce::VST3PluginFormat format;
  juce::OwnedArray<juce::PluginDescription> found;
  format.findAllTypesForFile(found, juce::String(bundle));
  for (const auto *description : found) {
    const std::string identifier = internal::vst3ClassIdOf(
        description->uniqueId, description->name.trim().toStdString(),
        *classes);
    juce::PluginDescription made;
    if (identifier.empty()) {
      report.failures.push_back(description->name.toStdString() +
                                ": its class ID could not be read");
    } else if (const auto failure = tryRunning(format, *description, made)) {
      report.failures.push_back(*failure);
    } else {
      report.plugins.push_back(internal::infoOf(*description, identifier));
    }
  }
  return report;
}

internal::ChildReport
scanLv2(const std::string &uri,
        const std::vector<std::filesystem::path> &folders) {
  juce::LV2PluginFormat format;
  std::ignore = format.searchPathsForPlugins(searchPath(folders), true, false);
  // The plugin is made from its URI alone, and its full description taken
  // from what was made. JUCE's findAllTypesForFile() would give it too, but
  // it also takes the URI for a file name, which asserts in debug builds.
  juce::PluginDescription wanted;
  wanted.pluginFormatName = juce::LV2PluginFormat::getFormatName();
  wanted.fileOrIdentifier = juce::String(uri);
  wanted.name = juce::String(uri);
  internal::ChildReport report;
  juce::PluginDescription made;
  if (const auto failure = tryRunning(format, wanted, made)) {
    report.failures.push_back(*failure);
  } else {
    report.plugins.push_back(internal::infoOf(made, uri));
  }
  return report;
}

std::vector<internal::ScanUnit>
listLv2(const std::vector<std::filesystem::path> &folders) {
  juce::LV2PluginFormat format;
  // What the engine reads whatever it is told: the system's folders.
  const juce::StringArray before =
      format.searchPathsForPlugins(juce::FileSearchPath(), true, false);
  const juce::StringArray after =
      format.searchPathsForPlugins(searchPath(folders), true, false);
  // Compared as the paths they lead to: a system folder may be named
  // through a link (/usr/lib64 is /usr/lib on some systems).
  const auto canonical = [](const std::filesystem::path &path) {
    std::error_code ignored;
    return std::filesystem::weakly_canonical(path, ignored);
  };
  const juce::FileSearchPath defaultPath = format.getDefaultLocationsToSearch();
  std::vector<std::filesystem::path> defaults;
  defaults.reserve(static_cast<std::size_t>(defaultPath.getNumPaths()));
  for (int index = 0; index < defaultPath.getNumPaths(); ++index) {
    defaults.push_back(canonical(juce::File(defaultPath.getRawString(index))
                                     .getFullPathName()
                                     .toStdString()));
  }
  const bool givenAreDefaults =
      std::ranges::any_of(folders, [&](const std::filesystem::path &folder) {
        return std::ranges::contains(defaults, canonical(folder));
      });

  std::set<std::string> uris;
  for (const auto &uri : after) {
    if (givenAreDefaults || !before.contains(uri)) {
      uris.insert(uri.toStdString());
    }
  }
  // Each plugin is stamped with its bundle's files; one whose bundle the
  // manifests do not tell with every bundle's, so that it is examined again
  // when anything there changes.
  std::vector<std::filesystem::path> searched = folders;
  searched.insert(searched.end(), defaults.begin(), defaults.end());
  const auto bundles = internal::lv2BundlesByUri(searched);
  const FileStamp anywhere = internal::stampOfLv2Folders(searched);
  std::vector<internal::ScanUnit> units;
  for (const std::string &uri : uris) {
    const auto bundle = bundles.find(uri);
    units.push_back({
        .format = std::string(lv2Format),
        .location = uri,
        .stamp = bundle != bundles.end()
                     ? internal::stampOf(bundle->second).value_or(anywhere)
                     : anywhere,
        .plugins = {},
        .failure = {},
    });
  }
  return units;
}

std::vector<std::filesystem::path>
foldersFrom(const std::vector<std::string> &arguments, std::size_t first) {
  return {std::next(arguments.begin(), static_cast<std::ptrdiff_t>(first)),
          arguments.end()};
}

} // namespace

int runPluginScanChild(std::span<const char *const> arguments) {
  if (!isPluginScanChild(arguments) || arguments.size() < 4) {
    static_cast<void>(std::fputs(
        "usage: --lina-plugin-scan scan <format> <location> <report> "
        "[<lv2 folder>...] | list-lv2 <report> <lv2 folder>...\n",
        stderr));
    return usageStatus;
  }
  const std::vector<std::string> given(arguments.begin(), arguments.end());
  const juce::ScopedJuceInitialiser_GUI juce;
  const std::string &mode = given.at(2);
  if (mode == "list-lv2") {
    const auto units = listLv2(foldersFrom(given, 4));
    return internal::writeFileAtomically(given.at(3),
                                         internal::writeLv2List(units))
               ? 0
               : cannotWriteStatus;
  }
  if (mode != "scan" || given.size() < 6) {
    return usageStatus;
  }
  const std::string &format = given.at(3);
  internal::ChildReport report;
  if (format == vst3Format) {
    report = scanVst3(given.at(4));
  } else if (format == lv2Format) {
    report = scanLv2(given.at(4), foldersFrom(given, 6));
  } else {
    return usageStatus;
  }
  return internal::writeFileAtomically(given.at(5),
                                       internal::writeChildReport(report))
             ? 0
             : cannotWriteStatus;
}

} // namespace lina::engine
