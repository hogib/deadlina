// SPDX-License-Identifier: GPL-3.0-or-later
//
// Scanning out of process (docs/design/15-plugin-hosting.md, "Scanning"),
// with LINA's own test plugins and the test build's scanner child. Each test
// case copies the plugins it needs into its own scratch folder.
//
// One test case waits for real time: the plugin that hangs is killed when
// the limit runs out, which takes as long as the limit (docs/design/14,
// "Test tiers", exceptions to "no wall clock"). Its result does not depend
// on timing.
#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/plugin_scan.hpp"
#include "lina/engine/plugin_scanner.hpp"
#include "lina/engine/testing/test_environment.hpp"
#include "plugin_fixture.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace lina::engine;
using namespace lina::engine::testing;
using lina::model::DeviceRole;

const PluginInfo *findPlugin(const PluginCatalog &catalog,
                             std::string_view format,
                             std::string_view identifier) {
  return catalog.find({
      .format = std::string(format),
      .identifier = std::string(identifier),
      .name = {},
      .vendor = {},
      .version = {},
  });
}

const FailedPlugin *findFailed(const PluginCatalog &catalog,
                               std::string_view location) {
  const auto found =
      std::ranges::find_if(catalog.failed, [&](const FailedPlugin &failed) {
        return failed.location.ends_with(location);
      });
  return found == catalog.failed.end() ? nullptr : &*found;
}

/// The locations a scan examined, in order.
struct Examined {
  std::vector<std::string> locations;

  [[nodiscard]] auto callback() {
    return [this](const ScanProgress &progress) {
      locations.push_back(progress.current);
    };
  }
};

} // namespace

TEST_CASE("a scan finds VST3 and LV2 plugins and tells instruments from "
          "effects") {
  const auto scratch = enterScratchFolder("scanner-finds");
  PluginScanner scanner(testScannerConfig(
      scratch, copyTestPlugins(scratch, {vst3Gain, lv2Test})));

  const PluginCatalog catalog = scanner.scan({});

  CHECK(catalog.failed.empty());
  REQUIRE(catalog.plugins.size() == 3);
  // The catalog's order: by format, then identifier.
  CHECK(catalog.plugins.at(0).descriptor.format == "LV2");
  CHECK(catalog.plugins.at(2).descriptor.format == "VST3");

  const PluginInfo *gain = findPlugin(catalog, lv2Format, gainUri);
  REQUIRE(gain != nullptr);
  CHECK(gain->descriptor.name == "LINA test gain");
  CHECK(gain->descriptor.vendor == "LINA tests");
  CHECK(gain->role == DeviceRole::AudioEffect);
  CHECK(gain->location == gainUri);
  CHECK(gain->inputChannels == 2);
  CHECK(gain->outputChannels == 2);

  const PluginInfo *tone = findPlugin(catalog, lv2Format, toneUri);
  REQUIRE(tone != nullptr);
  CHECK(tone->role == DeviceRole::Instrument);

  const PluginInfo &vst3 = catalog.plugins.at(2);
  CHECK(vst3.descriptor.name == "LINA test VST3 gain");
  CHECK(vst3.descriptor.vendor == "LINA tests");
  CHECK(vst3.descriptor.version == "1.2.3");
  // The class ID the module's factory gives, as the VST3 SDK writes it.
  CHECK(vst3.descriptor.identifier == "4C494E41544553545653543347414"
                                      "94E");
  CHECK(vst3.role == DeviceRole::AudioEffect);
  CHECK(vst3.location.ends_with(vst3Gain));
  CHECK(!vst3.hostData.empty());

  // The LV2 folders the scan used come with the catalog, for the engine.
  CHECK(catalog.lv2Folders == std::vector{scratch / "lv2"});
  // Only what is in the folders given: the system's LV2 plugins are not
  // listed.
  for (const PluginInfo &plugin : catalog.plugins) {
    CHECK((plugin.descriptor.format == "VST3" ||
           plugin.location.starts_with("urn:lina:test:")));
  }
}

TEST_CASE("start-up reads the cache without examining anything") {
  const auto scratch = enterScratchFolder("scanner-cache");
  const ScannerConfig config =
      testScannerConfig(scratch, copyTestPlugins(scratch, {vst3Gain, lv2Test}));
  PluginScanner scanner(config);
  CHECK(scanner.cached() == PluginCatalog{});

  const PluginCatalog scanned = scanner.scan({});
  CHECK(PluginScanner(config).cached() == scanned);

  SECTION("an unchanged plugin is not examined again") {
    Examined examined;
    CHECK(scanner.scan({}, {}, examined.callback()) == scanned);
    CHECK(examined.locations.empty());
  }
  SECTION("everything is examined again when asked") {
    Examined examined;
    CHECK(scanner.scan({.retryFailed = false, .everything = true}, {},
                       examined.callback()) == scanned);
    CHECK(examined.locations.size() == 3);
  }
  SECTION("a plugin whose file changed is examined again") {
    const auto library = config.folders.vst3.front() / vst3Gain / "Contents";
    for (const auto &entry :
         std::filesystem::recursive_directory_iterator(library)) {
      if (entry.path().extension() == ".so") {
        std::filesystem::last_write_time(
            entry.path(), std::filesystem::last_write_time(entry.path()) +
                              std::chrono::seconds(10));
      }
    }
    Examined examined;
    const PluginCatalog again =
        scanner.scan(ScanRequest(), {}, examined.callback());
    REQUIRE(examined.locations.size() == 1);
    CHECK(examined.locations.front().ends_with(vst3Gain));
    CHECK(again.plugins.size() == 3);
  }
  SECTION("a plugin that is gone is dropped") {
    std::filesystem::remove_all(config.folders.vst3.front() / vst3Gain);
    const PluginCatalog again = scanner.scan({});
    CHECK(again.plugins.size() == 2);
    CHECK(PluginScanner(config).cached() == again);
  }
  SECTION("a cache that cannot be read is an empty catalog") {
    std::filesystem::resize_file(config.cacheFile, 10);
    CHECK(PluginScanner(config).cached() == PluginCatalog{});
  }
}

TEST_CASE("a plugin that crashes while it is examined is listed as failed "
          "and not examined again unless asked") {
  const auto scratch = enterScratchFolder("scanner-crash");
  PluginScanner scanner(testScannerConfig(
      scratch, copyTestPlugins(scratch, {vst3Gain, vst3Crash, lv2Crash})));

  const PluginCatalog catalog = scanner.scan({});

  // The plugins that work are found all the same.
  CHECK(catalog.plugins.size() == 1);
  REQUIRE(catalog.failed.size() == 2);
  // A VST3 plugin that dies when its factory is asked for, while JUCE
  // lists it.
  const FailedPlugin *vst3 = findFailed(catalog, vst3Crash);
  REQUIRE(vst3 != nullptr);
  CHECK(vst3->format == "VST3");
  CHECK(vst3->reason.starts_with("crashed (signal 6, "));
  // An LV2 plugin that dies when it is made: its description alone would
  // not have shown it.
  const FailedPlugin *lv2 = findFailed(catalog, "urn:lina:test:crash");
  REQUIRE(lv2 != nullptr);
  CHECK(lv2->format == "LV2");
  CHECK(lv2->reason.starts_with("crashed (signal 6, "));

  Examined examined;
  CHECK(scanner.scan({}, {}, examined.callback()) == catalog);
  CHECK(examined.locations.empty());

  Examined retried;
  CHECK(scanner.scan({.retryFailed = true, .everything = false}, {},
                     retried.callback()) == catalog);
  CHECK(retried.locations.size() == 2);
}

TEST_CASE("a plugin that hangs while it is examined is killed after the "
          "time limit and listed as failed") {
  const auto scratch = enterScratchFolder("scanner-hang");
  PluginScanner scanner(testScannerConfig(scratch,
                                          copyTestPlugins(scratch, {lv2Hang}),
                                          std::chrono::milliseconds(500)));

  const PluginCatalog catalog = scanner.scan({});

  CHECK(catalog.plugins.empty());
  REQUIRE(catalog.failed.size() == 1);
  CHECK(catalog.failed.front().location == "urn:lina:test:hang");
  CHECK(catalog.failed.front().reason == "did not finish within 500 ms");
}

TEST_CASE("a scan that is stopped keeps what it had") {
  const auto scratch = enterScratchFolder("scanner-stop");
  const ScannerConfig config =
      testScannerConfig(scratch, copyTestPlugins(scratch, {vst3Gain}));
  std::stop_source const stop;
  stop.request_stop();

  const PluginCatalog catalog =
      PluginScanner(config).scan(ScanRequest(), stop.get_token());

  CHECK(catalog.plugins.empty());
  CHECK(catalog.failed.empty());
  // Nothing was examined, so the next scan examines it.
  Examined examined;
  CHECK(
      PluginScanner(config).scan({}, {}, examined.callback()).plugins.size() ==
      1);
  CHECK(examined.locations.size() == 1);
}

TEST_CASE("a scanner child that cannot be run fails the listing and every "
          "plugin") {
  const auto scratch = enterScratchFolder("scanner-no-child");
  ScannerConfig config =
      testScannerConfig(scratch, copyTestPlugins(scratch, {vst3Gain, lv2Test}));
  config.childProgram = scratch / "no-such-program";

  const PluginCatalog catalog = PluginScanner(config).scan({});

  CHECK(catalog.plugins.empty());
  REQUIRE(catalog.failed.size() == 2);
  CHECK(catalog.failed.at(0).location == "(listing the LV2 plugins)");
  CHECK(catalog.failed.at(0).reason.starts_with(
      "the scanner could not be started: "));
  CHECK(catalog.failed.at(1).location.ends_with(vst3Gain));
}

TEST_CASE("a cache that cannot be written is reported with the catalog") {
  const auto scratch = enterScratchFolder("scanner-cache-unwritable");
  ScannerConfig config =
      testScannerConfig(scratch, copyTestPlugins(scratch, {vst3Gain}));
  config.folders.lv2.clear();
  // A folder where the cache file should be.
  std::filesystem::create_directories(config.cacheFile);

  const PluginCatalog catalog = PluginScanner(config).scan({});

  CHECK(catalog.plugins.size() == 1);
  REQUIRE(catalog.failed.size() == 1);
  CHECK(catalog.failed.front().reason ==
        "the plugin cache could not be written");

  // A folder that cannot be written to.
  std::filesystem::remove(config.cacheFile);
  const auto folder = config.cacheFile.parent_path();
  std::filesystem::permissions(folder, std::filesystem::perms::owner_read |
                                           std::filesystem::perms::owner_exec);
  const PluginCatalog locked = PluginScanner(config).scan({});
  std::filesystem::permissions(folder, std::filesystem::perms::owner_all);
  CHECK(locked.plugins.size() == 1);
  CHECK(locked.failed.size() == 1);
}

TEST_CASE("the scanner child's command line") {
  const std::array<const char *, 2> child{"lina", "--lina-plugin-scan"};
  const std::array<const char *, 2> other{"lina", "--no-audio"};
  const std::array<const char *, 1> bare{"lina"};
  CHECK(isPluginScanChild(child));
  CHECK(!isPluginScanChild(other));
  CHECK(!isPluginScanChild(bare));

  // Anything it does not understand is a usage error, before JUCE starts.
  const std::array<const char *, 3> tooShort{
      "lina",
      "--lina-plugin-scan",
      "scan",
  };
  CHECK(runPluginScanChild(tooShort) == 2);
  CHECK(runPluginScanChild(other) == 2);
}

TEST_CASE("a plugin that cannot be made is listed as failed with why") {
  const auto scratch = enterScratchFolder("scanner-refuse");
  PluginScanner scanner(testScannerConfig(
      scratch, copyTestPlugins(scratch, {
                                            "lina-test-refuse.lv2",
                                            "lina-test-refuse.vst3",
                                        })));

  const PluginCatalog catalog = scanner.scan({});

  CHECK(catalog.plugins.empty());
  REQUIRE(catalog.failed.size() == 2);
  CHECK(catalog.failed.at(0).location == "urn:lina:test:refuse");
  CHECK(catalog.failed.at(0).reason ==
        "urn:lina:test:refuse could not be loaded: Plugin was located, but "
        "could not be opened");
  // A VST3 plugin JUCE lists but cannot make.
  CHECK(catalog.failed.at(1).location.ends_with("lina-test-refuse.vst3"));
  CHECK(catalog.failed.at(1).reason.starts_with(
      "LINA test VST3 gain could not be loaded: "));
}

namespace {

/// A scanner child of the test's own: a shell script that lists one LV2
/// plugin and answers every scan with `report`, or with nothing when it is
/// empty, and then exits with `status`.
std::filesystem::path fakeChild(const std::filesystem::path &folder,
                                const std::string &report, int status = 0) {
  const auto script = folder / "child.sh";
  std::ofstream(script)
      << "#!/bin/sh\n"
      << "case \"$2\" in\n"
      << "list-lv2) printf '%s' '<LINA_LV2_LIST><PLUGIN uri=\"urn:x\" "
         "size=\"0\" modified=\"1\"/></LINA_LV2_LIST>' > \"$3\" ; exit 0 ;;\n"
      << "scan) "
      << (report.empty() ? ":" : "printf '%s' '" + report + "' > \"$5\"")
      << " ;;\n"
      << "esac\n"
      << "exit " << status << "\n";
  std::filesystem::permissions(script, std::filesystem::perms::owner_all);
  return script;
}

} // namespace

TEST_CASE("what a scanner child reports decides the plugin's entry") {
  const auto scratch = enterScratchFolder("scanner-fake-child");
  ScannerConfig config =
      testScannerConfig(scratch, {.vst3 = {}, .lv2 = {scratch}});
  const auto reasonFor = [&](const std::string &report, int status) {
    config.childProgram = fakeChild(scratch, report, status);
    const PluginCatalog catalog =
        PluginScanner(config).scan({.retryFailed = true, .everything = true});
    REQUIRE(catalog.failed.size() == 1);
    CHECK(catalog.failed.front().location == "urn:x");
    return catalog.failed.front().reason;
  };

  CHECK(reasonFor("", 0) == "the scanner left no report");
  CHECK(reasonFor("<LINA_PLUGIN_REPORT/>", 3) ==
        "the scanner exited with status 3");
  CHECK(reasonFor("garbage", 0) == "the scanner left no report");
  CHECK(reasonFor("<LINA_PLUGIN_REPORT/>", 0) == "no plugin found");
  CHECK(reasonFor("<LINA_PLUGIN_REPORT><FAILURE reason=\"one\"/><FAILURE "
                  "reason=\"two\"/></LINA_PLUGIN_REPORT>",
                  0) == "one; two");
}

TEST_CASE("a scan stopped while a plugin is examined keeps what the cache "
          "had") {
  const auto scratch = enterScratchFolder("scanner-stop-midway");
  ScannerConfig config =
      testScannerConfig(scratch, copyTestPlugins(scratch, {vst3Gain}));
  config.folders.lv2.clear();

  // The plugin being examined when the stop comes is dropped: the next scan
  // examines it.
  std::stop_source first;
  const PluginCatalog stopped = PluginScanner(config).scan(
      ScanRequest(), first.get_token(),
      [&](const ScanProgress & /*progress*/) { first.request_stop(); });
  CHECK(stopped.plugins.empty());
  CHECK(stopped.failed.empty());

  const PluginCatalog scanned = PluginScanner(config).scan({});
  REQUIRE(scanned.plugins.size() == 1);

  // With a cache, what it had stands, examined again or not.
  std::stop_source second;
  CHECK(PluginScanner(config).scan({.retryFailed = false, .everything = true},
                                   second.get_token(),
                                   [&](const ScanProgress & /*progress*/) {
                                     second.request_stop();
                                   }) == scanned);
  CHECK(PluginScanner(config).scan({}, second.get_token()) == scanned);
}

TEST_CASE("LV2 plugins are kept as the cache had them when they cannot be "
          "listed") {
  const auto scratch = enterScratchFolder("scanner-keep-lv2");
  ScannerConfig config =
      testScannerConfig(scratch, copyTestPlugins(scratch, {vst3Gain, lv2Test}));
  const PluginCatalog scanned = PluginScanner(config).scan({});
  REQUIRE(scanned.plugins.size() == 3);

  config.childProgram = scratch / "no-such-program";
  const PluginCatalog again = PluginScanner(config).scan({});

  // The VST3 bundle is unchanged, and the LV2 plugins stand as they were.
  CHECK(again.plugins == scanned.plugins);
  REQUIRE(again.failed.size() == 1);
  CHECK(again.failed.front().location == "(listing the LV2 plugins)");
}

TEST_CASE("the scanner child refuses what it cannot do") {
  const auto scratch = enterScratchFolder("scanner-child-refuses");
  const std::string unwritable = (scratch / "missing" / "report").string();
  const auto run = [](std::initializer_list<const char *> arguments) {
    const std::vector<const char *> all(arguments);
    return runPluginScanChild(all);
  };

  CHECK(run({"lina", "--lina-plugin-scan", "other", "x", "y", "z"}) == 2);
  CHECK(run({"lina", "--lina-plugin-scan", "scan", "CLAP", "x", "y"}) == 2);
  CHECK(run({"lina", "--lina-plugin-scan", "scan", "VST3", "x"}) == 2);
  // A report that cannot be written.
  CHECK(run({"lina", "--lina-plugin-scan", "scan", "VST3", "/no/such.vst3",
             unwritable.c_str()}) == 3);
  CHECK(run({"lina", "--lina-plugin-scan", "list-lv2", unwritable.c_str()}) ==
        3);
}

TEST_CASE("a listing names the plugins of the folders given, and those of "
          "a system folder only when it is one of them") {
  // ~/.lv2 is one of the folders the engine always reads, and HOME is the
  // scratch folder: it holds the test plugins, the folder given the crash.
  const auto scratch = enterScratchFolder("scanner-list-system");
  std::filesystem::rename(copyTestPlugins(scratch, {lv2Test}).lv2.front(),
                          scratch / ".lv2");
  const auto given = copyTestPlugins(scratch, {lv2Crash}).lv2.front();
  const auto list = [&](const std::filesystem::path &folder) {
    const auto report = scratch / "report";
    const auto ended =
        lina::engine::internal::runChild(LINA_PLUGIN_SCAN_CHILD,
                                         {
                                             std::string(pluginScanChildFlag),
                                             "list-lv2",
                                             report.string(),
                                             folder.string(),
                                         },
                                         std::chrono::minutes(2), {});
    REQUIRE(ended.kind == lina::engine::internal::ChildResult::Kind::Exited);
    REQUIRE(ended.code == 0);
    std::ifstream in(report);
    const std::string text((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    std::set<std::string> uris;
    for (const auto &unit : lina::engine::internal::readLv2List(text).value_or(
             std::vector<lina::engine::internal::ScanUnit>())) {
      uris.insert(unit.location);
    }
    return uris;
  };

  CHECK(list(given) == std::set<std::string>{"urn:lina:test:crash"});
  // Listing a system folder lists everything the engine reads, the other
  // system folders' plugins too.
  const std::set<std::string> system = list(scratch / ".lv2");
  CHECK(system.contains(std::string(gainUri)));
  CHECK(system.contains(std::string(toneUri)));
  CHECK_FALSE(system.contains("urn:lina:test:crash"));
}

TEST_CASE("the default folders are the user's and the system's, the same on "
          "every machine") {
  const PluginFolders folders = defaultPluginFolders("/home/someone");

  CHECK(folders.vst3 ==
        std::vector<std::filesystem::path>{
            "/home/someone/.vst3", "/usr/lib/vst3", "/usr/local/lib/vst3"});
  CHECK(folders.lv2 == std::vector<std::filesystem::path>{
                           "/home/someone/.lv2", "/usr/lib/lv2",
                           "/usr/local/lib/lv2", "/usr/lib64/lv2",
                           "/usr/local/lib64/lv2"});
}

TEST_CASE("two scans of one cache at once each finish and leave a whole "
          "cache") {
  const auto scratch = enterScratchFolder("scanner-two-at-once");
  const ScannerConfig config =
      testScannerConfig(scratch, copyTestPlugins(scratch, {vst3Gain, lv2Test}));

  PluginCatalog first;
  PluginCatalog second;
  {
    std::jthread const one([&] { first = PluginScanner(config).scan({}); });
    std::jthread const two([&] { second = PluginScanner(config).scan({}); });
  }

  CHECK(first.failed.empty());
  CHECK(first.plugins.size() == 3);
  CHECK(second == first);
  CHECK(PluginScanner(config).cached() == first);
}

TEST_CASE("a file rewritten inside a bundle has the plugin examined again") {
  const auto scratch = enterScratchFolder("scanner-bundle-files");
  const ScannerConfig config =
      testScannerConfig(scratch, copyTestPlugins(scratch, {vst3Gain, lv2Test}));
  PluginScanner scanner(config);
  const auto resource = config.folders.vst3.front() / vst3Gain / "Contents" /
                        "Resources" / "data.txt";
  std::filesystem::create_directories(resource.parent_path());
  std::ofstream(resource) << "first";
  REQUIRE(scanner.scan({}).plugins.size() == 3);

  // Rewritten in place: the bundles' folders keep their times.
  const auto later = [](const std::filesystem::path &path) {
    std::filesystem::last_write_time(path,
                                     std::filesystem::last_write_time(path) +
                                         std::chrono::seconds(10));
  };
  std::ofstream(resource) << "other";
  later(resource);
  const auto description = config.folders.lv2.front() / lv2Test / "plugins.ttl";
  {
    std::ofstream out(description, std::ios::app);
    out << "\n";
  }
  later(description);

  Examined examined;
  CHECK(scanner.scan({}, {}, examined.callback()).plugins.size() == 3);
  std::ranges::sort(examined.locations);
  REQUIRE(examined.locations.size() == 3);
  CHECK(examined.locations.at(0).ends_with(vst3Gain));
  CHECK(examined.locations.at(1) == gainUri);
  CHECK(examined.locations.at(2) == toneUri);
}

TEST_CASE("a file that is no VST3 module is listed as failed") {
  const auto scratch = enterScratchFolder("scanner-not-modules");
  const auto folders = copyTestPlugins(scratch, {});
  std::ofstream(folders.vst3.front() / "text.vst3") << "not a library";
  // A library, but not a VST3 module: it has no factory.
  std::filesystem::copy_file(std::filesystem::path(LINA_TEST_PLUGIN_DIR) /
                                 "lv2" / lv2Test / "lina_test_lv2.so",
                             folders.vst3.front() / "library.vst3");
  ScannerConfig config = testScannerConfig(scratch, folders);
  config.folders.lv2.clear();

  const PluginCatalog catalog = PluginScanner(config).scan({});

  CHECK(catalog.plugins.empty());
  REQUIRE(catalog.failed.size() == 2);
  CHECK(catalog.failed.at(0).reason == "not a VST3 module");
  CHECK(catalog.failed.at(1).reason == "not a VST3 module");
}

TEST_CASE("a scan without a temporary folder still scans") {
  const auto scratch = enterScratchFolder("scanner-no-tmp");
  ScannerConfig config =
      testScannerConfig(scratch, copyTestPlugins(scratch, {vst3Gain}));
  config.folders.lv2.clear();
  // NOLINTNEXTLINE(concurrency-mt-unsafe): the test has one thread here.
  REQUIRE(::setenv("TMPDIR", (scratch / "missing").c_str(), 1) == 0);
  const PluginCatalog catalog = PluginScanner(config).scan({});
  CHECK(catalog.plugins.size() == 1);
  CHECK(catalog.failed.empty());

  // One that cannot be written to.
  const auto locked = scratch / "locked";
  std::filesystem::create_directories(locked);
  std::filesystem::permissions(locked, std::filesystem::perms::owner_read |
                                           std::filesystem::perms::owner_exec);
  // NOLINTNEXTLINE(concurrency-mt-unsafe): the test has one thread here.
  REQUIRE(::setenv("TMPDIR", locked.c_str(), 1) == 0);
  const PluginCatalog again =
      PluginScanner(config).scan({.retryFailed = false, .everything = true});
  std::filesystem::permissions(locked, std::filesystem::perms::owner_all);
  CHECK(again.plugins.size() == 1);
  CHECK(again.failed.empty());
}
