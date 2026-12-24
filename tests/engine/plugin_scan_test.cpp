// SPDX-License-Identifier: GPL-3.0-or-later
//
// The parts of plugin scanning that need no plugin: the cache and the
// children's reports as text, the order of a catalog, finding VST3 bundles,
// and running a child with a time limit (with /bin/sh as the child).
//
// The test of the time limit waits for real time, as long as its short
// limit; its result does not depend on timing (docs/design/14, "Test
// tiers").
#include <catch2/catch_test_macros.hpp>

#include "lina/engine/devices.hpp"
#include "lina/engine/internal/device_registry.hpp"
#include "lina/engine/internal/plugin_scan.hpp"
#include "lina/engine/testing/test_environment.hpp"

#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

#include <sys/resource.h>
#include <sys/utsname.h>
#include <unistd.h>

namespace {

using namespace lina::engine;
using namespace lina::engine::internal;

PluginInfo describe(const char *format, const char *location, int uniqueId,
                    bool instrument) {
  juce::PluginDescription description;
  description.pluginFormatName = format;
  description.fileOrIdentifier = location;
  description.name = "Plugin";
  description.manufacturerName = "Vendor & Co <x>";
  description.version = "2.0";
  description.uniqueId = uniqueId;
  description.isInstrument = instrument;
  description.numInputChannels = 2;
  description.numOutputChannels = 2;
  description.lastInfoUpdateTime = juce::Time(123456);
  // A VST3 plugin's class ID is not in JUCE's description; the scan child
  // reads it from the module.
  return infoOf(description, std::string(format) == "VST3"
                                 ? std::string(32, 'F')
                                 : std::string(location));
}

} // namespace

TEST_CASE("what LINA keeps of a plugin's description") {
  const PluginInfo vst3 = describe("VST3", "/p/a.vst3", -2, true);
  CHECK(vst3.descriptor.format == "VST3");
  CHECK(vst3.descriptor.identifier == std::string(32, 'F'));
  CHECK(vst3.descriptor.name == "Plugin");
  CHECK(vst3.descriptor.vendor == "Vendor & Co <x>");
  CHECK(vst3.descriptor.version == "2.0");
  CHECK(vst3.role == lina::model::DeviceRole::Instrument);
  CHECK(vst3.location == "/p/a.vst3");
  CHECK(vst3.inputChannels == 2);

  const PluginInfo lv2 = describe("LV2", "urn:x:y", 7, false);
  CHECK(lv2.descriptor.identifier == "urn:x:y");
  CHECK(lv2.role == lina::model::DeviceRole::AudioEffect);

  // The description round-trips, without the time it was made.
  const auto back = descriptionOf(vst3);
  REQUIRE(back.has_value());
  const juce::PluginDescription restored =
      back.value_or(juce::PluginDescription{});
  CHECK(restored.fileOrIdentifier == "/p/a.vst3");
  CHECK(restored.uniqueId == -2);
  CHECK(restored.lastInfoUpdateTime == juce::Time());
  CHECK(infoOf(restored, vst3.descriptor.identifier) == vst3);

  PluginInfo broken = vst3;
  broken.hostData = "not xml";
  CHECK(!descriptionOf(broken).has_value());
  broken.hostData = "<OTHER/>";
  CHECK(!descriptionOf(broken).has_value());
}

TEST_CASE("the plugin cache round-trips and refuses what it did not write") {
  ScanCache cache;
  cache.lv2Folders = {"/a/lv2", "/b lv2"};
  cache.units.push_back({
      .format = "VST3",
      .location = "/p/a.vst3",
      .stamp = {.size = 12345, .modified = 1'700'000'000'123'456'789},
      .plugins =
          {
              describe("VST3", "/p/a.vst3", 1, false),
              describe("VST3", "/p/a.vst3", 2, true),
          },
      .failure = {},
  });
  cache.units.push_back({
      .format = "LV2",
      .location = "urn:crash",
      .stamp = {.size = 0, .modified = -5},
      .plugins = {},
      .failure = "crashed (signal 11, \"quoted\")",
  });

  const auto read = readScanCache(writeScanCache(cache));
  REQUIRE(read.has_value());
  CHECK(*read == cache);

  CHECK(!readScanCache("").has_value());
  CHECK(!readScanCache("<OTHER/>").has_value());
  CHECK(readScanCache("<LINA_PLUGIN_CACHE version=\"3\"/>").error() ==
        "a plugin cache of another version");
  // The cache of the first version kept JUCE's numbers: it is read again.
  CHECK(readScanCache("<LINA_PLUGIN_CACHE version=\"1\"/>").error() ==
        "a plugin cache of another version");
  CHECK(readScanCache("<LINA_PLUGIN_CACHE version=\"2\"><UNIT><PLUGIN/></UNIT>"
                      "</LINA_PLUGIN_CACHE>")
            .error() == "a plugin description cannot be read");
  // A description without the format's own identifier is none.
  CHECK(readScanCache("<LINA_PLUGIN_CACHE version=\"2\"><UNIT><PLUGIN "
                      "format=\"VST3\" file=\"/x.vst3\"/></UNIT>"
                      "</LINA_PLUGIN_CACHE>")
            .error() == "a plugin description cannot be read");
}

TEST_CASE("a catalog lists plugins and failures in its order") {
  ScanCache cache;
  cache.lv2Folders = {"/lv2"};
  cache.units.push_back({
      .format = "VST3",
      .location = "/z.vst3",
      .stamp = FileStamp(),
      .plugins = {describe("VST3", "/z.vst3", 1, false)},
      .failure = "one of two failed",
  });
  cache.units.push_back({
      .format = "LV2",
      .location = "urn:b",
      .stamp = FileStamp(),
      .plugins = {describe("LV2", "urn:b", 0, false)},
      .failure = {},
  });
  cache.units.push_back({
      .format = "LV2",
      .location = "urn:a",
      .stamp = FileStamp(),
      .plugins = {},
      .failure = "crashed",
  });
  cache.units.push_back({
      .format = "LV2",
      .location = "urn:c",
      .stamp = FileStamp(),
      .plugins = {describe("LV2", "urn:c", 0, true)},
      .failure = {},
  });

  const PluginCatalog catalog = catalogOf(cache);
  REQUIRE(catalog.plugins.size() == 3);
  CHECK(catalog.plugins.at(0).descriptor.identifier == "urn:b");
  CHECK(catalog.plugins.at(1).descriptor.identifier == "urn:c");
  CHECK(catalog.plugins.at(2).descriptor.format == "VST3");
  REQUIRE(catalog.failed.size() == 2);
  CHECK(catalog.failed.at(0) == FailedPlugin{.format = "LV2",
                                             .location = "urn:a",
                                             .reason = "crashed"});
  CHECK(catalog.failed.at(1).location == "/z.vst3");
  CHECK(catalog.lv2Folders == cache.lv2Folders);

  CHECK(catalog.find(catalog.plugins.at(1).descriptor) ==
        &catalog.plugins.at(1));
  CHECK(catalog.find({.format = "VST3",
                      .identifier = "urn:b",
                      .name = {},
                      .vendor = {},
                      .version = {}}) == nullptr);
}

TEST_CASE("a child's report and the LV2 listing round-trip") {
  const ChildReport report{
      .plugins = {describe("LV2", "urn:a", 0, false)},
      .failures = {"B could not be loaded: no reason given"},
  };
  const auto read = readChildReport(writeChildReport(report));
  REQUIRE(read.has_value());
  CHECK(*read == report);
  CHECK(readChildReport("<X/>").error() == "the scanner left no report");
  CHECK(!readChildReport("<LINA_PLUGIN_REPORT><PLUGIN/></LINA_PLUGIN_REPORT>")
             .has_value());

  const std::vector<ScanUnit> units{
      {
          .format = "LV2",
          .location = "urn:a",
          .stamp = {.size = 0, .modified = 99},
          .plugins = {},
          .failure = {},
      },
  };
  const auto listed = readLv2List(writeLv2List(units));
  REQUIRE(listed.has_value());
  CHECK(*listed == units);
  CHECK(readLv2List("").error() == "the LV2 listing left no list");
  CHECK(readLv2List("<OTHER/>").error() == "the LV2 listing left no list");
  // A description without a file or identifier is no description.
  CHECK(!readChildReport("<LINA_PLUGIN_REPORT><PLUGIN format=\"VST3\"/>"
                         "</LINA_PLUGIN_REPORT>")
             .has_value());
}

TEST_CASE("VST3 bundles are found with the stamp of their files") {
  const auto root =
      lina::engine::testing::enterScratchFolder("scan-vst3-units");
  const auto bundle = root / "a" / "One.vst3";
  utsname machine{};
  ::uname(&machine);
  const auto library =
      bundle / "Contents" /
      (std::string(static_cast<const char *>(machine.machine)) + "-linux") /
      "One.so";
  std::filesystem::create_directories(library.parent_path());
  std::ofstream(library) << "12345";
  // A bundle inside a bundle is not looked at; a single-file module is.
  std::filesystem::create_directories(bundle / "Contents" / "Inner.vst3");
  std::ofstream(root / "Two.vst3") << "1";
  std::ofstream(root / "readme.txt") << "x";

  const auto units = findVst3Units({root, root / "missing"});

  // In sorted order of their paths.
  REQUIRE(units.size() == 2);
  CHECK(units.at(0).location == (root / "Two.vst3").string());
  CHECK(units.at(0).format == "VST3");
  CHECK(units.at(0).stamp.size == 1);
  CHECK(stampOf(root / "Two.vst3") == units.at(0).stamp);
  CHECK(units.at(1).location == bundle.string());
  // The bundle's stamp covers its files.
  CHECK(units.at(1).stamp == stampOf(bundle));
  CHECK(units.at(1).stamp.size == 5);
  CHECK(!stampOf(root / "missing").has_value());
  // The same folder twice gives each bundle once.
  CHECK(findVst3Units({root, root}).size() == 2);
}

TEST_CASE("a child runs to its end, or is killed after the time limit") {
  const std::filesystem::path shell = "/bin/sh";
  constexpr std::chrono::seconds plenty{60};

  const ChildResult exited = runChild(shell, {"-c", "exit 3"}, plenty, {});
  CHECK(exited.kind == ChildResult::Kind::Exited);
  CHECK(exited.code == 3);
  CHECK(describeFailure(exited, plenty) == "the scanner exited with status 3");

  const ChildResult signalled =
      runChild(shell, {"-c", "kill -SEGV $$"}, plenty, {});
  CHECK(signalled.kind == ChildResult::Kind::Signalled);
  CHECK(signalled.code == SIGSEGV);
  CHECK(describeFailure(signalled, plenty).starts_with("crashed (signal 11, "));

  constexpr std::chrono::milliseconds brief{200};
  const ChildResult timedOut =
      runChild(shell, {"-c", "exec sleep 60"}, brief, {});
  CHECK(timedOut.kind == ChildResult::Kind::TimedOut);
  CHECK(describeFailure(timedOut, brief) == "did not finish within 200 ms");

  std::stop_source const stop;
  stop.request_stop();
  const ChildResult stopped =
      runChild(shell, {"-c", "exec sleep 60"}, plenty, stop.get_token());
  CHECK(stopped.kind == ChildResult::Kind::Stopped);
  CHECK(describeFailure(stopped, plenty) == "the scan was stopped");

  const ChildResult missing = runChild("/no/such/program", {}, plenty, {});
  CHECK(missing.kind == ChildResult::Kind::NotStarted);
  CHECK(describeFailure(missing, plenty) ==
        "the scanner could not be started: No such file or directory");
}

TEST_CASE("what cannot be stored or stamped is left out") {
  // A plugin whose engine description is not one is not written.
  ScanCache cache;
  PluginInfo broken = describe("LV2", "urn:a", 0, false);
  broken.hostData = "not xml";
  cache.units.push_back({
      .format = "LV2",
      .location = "urn:a",
      .stamp = FileStamp(),
      .plugins = {broken},
      .failure = {},
  });
  const auto read = readScanCache(writeScanCache(cache));
  REQUIRE(read.has_value());
  REQUIRE(read->units.size() == 1);
  CHECK(read->units.front().plugins.empty());

  // A signal without a name.
  CHECK(describeFailure(
            {.kind = ChildResult::Kind::Signalled, .code = 12345, .error = {}},
            std::chrono::seconds(1)) ==
        "crashed (signal 12345, unknown signal)");

  const auto root = lina::engine::testing::enterScratchFolder("scan-unstamped");
  // A link to nothing that looks like a VST3 module is skipped.
  std::filesystem::create_symlink(root / "nowhere", root / "Dangling.vst3");
  CHECK(findVst3Units({root}).empty());

  // Files are written through a temporary file, or not at all.
  CHECK(writeFileAtomically(root / "file", "text"));
  CHECK(stampOf(root / "file").value_or(FileStamp{}).size == 4);
  CHECK(!writeFileAtomically(root / "missing" / "file", "text"));
  std::filesystem::create_directories(root / "folder" / "inside");
  CHECK(!writeFileAtomically(root / "folder", "text"));
}

TEST_CASE("a child inherits no open file of the scanner but its standard "
          "ones") {
  // A descriptor open in this process without close-on-exec, as JUCE and
  // ALSA leave some.
  const std::unique_ptr<std::FILE, int (*)(std::FILE *)> file(
      std::fopen("/dev/null", "r"), &std::fclose);
  REQUIRE(file != nullptr);
  const int open = ::fileno(file.get());
  REQUIRE(open > 2);
  const std::string script =
      "[ -e /proc/self/fd/" + std::to_string(open) + " ] && exit 7; exit 0";
  const ChildResult result =
      runChild("/bin/sh", {"-c", script}, std::chrono::seconds(60), {});
  CHECK(result.kind == ChildResult::Kind::Exited);
  CHECK(result.code == 0);
}

TEST_CASE("a child whose end the system reaps itself is not waited for "
          "until the time limit") {
  // With SIGCHLD ignored the kernel reaps children itself, and waitpid()
  // finds none to wait for.
  auto *const previous = std::signal(SIGCHLD, SIG_IGN);
  const ChildResult result =
      runChild("/bin/sh", {"-c", "exit 3"}, std::chrono::seconds(3), {});
  static_cast<void>(std::signal(SIGCHLD, previous));
  CHECK(result.kind != ChildResult::Kind::TimedOut);
  CHECK(describeFailure(result, std::chrono::seconds(3)) ==
        "the scanner's end could not be observed");
}

TEST_CASE("a VST3 class ID is stored as the SDK writes it, and JUCE's number "
          "for it is known") {
  // The class ID of LINA's test effect (tests/engine/plugins/vst3).
  const Vst3ClassId id{
      0x4c, 0x49, 0x4e, 0x41, 0x54, 0x45, 0x53, 0x54,
      0x56, 0x53, 0x54, 0x33, 0x47, 0x41, 0x49, 0x4e,
  };
  CHECK(vst3ClassIdText(id) == "4C494E415445535456535433474149"
                               "4E");
  // Third word one more, fourth 31 less: the same number.
  const Vst3ClassId twin{
      0x4c, 0x49, 0x4e, 0x41, 0x54, 0x45, 0x53, 0x54,
      0x56, 0x53, 0x54, 0x34, 0x47, 0x41, 0x49, 0x2f,
  };
  CHECK(juceVst3UniqueId(twin) == juceVst3UniqueId(id));
  CHECK(vst3ClassIdText(twin) != vst3ClassIdText(id));
}

TEST_CASE("LV2 bundles are found by the URIs their manifests name") {
  const auto root =
      lina::engine::testing::enterScratchFolder("scan-lv2-bundles");
  std::filesystem::create_directories(root / "a.lv2");
  std::filesystem::create_directories(root / "b.lv2");
  std::filesystem::create_directories(root / "c.lv2");
  std::filesystem::create_directories(root / "not-a-bundle");
  std::ofstream(root / "a.lv2" / "manifest.ttl")
      << "<urn:x:one> a <http://lv2plug.in/ns/lv2core#Plugin> .\n";
  std::ofstream(root / "b.lv2" / "manifest.ttl")
      << "@prefix ex: <http://example.org/plugins#> .\n"
         "ex:two a lv2:Plugin .\n<urn:x:one> a lv2:Plugin .\n";
  std::ofstream(root / "not-a-bundle" / "manifest.ttl") << "<urn:x:three> .\n";

  const auto bundles = lv2BundlesByUri({root, root / "missing"});

  CHECK(bundles.at("urn:x:one") == root / "a.lv2");
  CHECK(bundles.at("http://example.org/plugins#two") == root / "b.lv2");
  CHECK(!bundles.contains("urn:x:three"));
}

TEST_CASE("a bundle's stamp covers its files") {
  const auto root =
      lina::engine::testing::enterScratchFolder("scan-bundle-stamp");
  const auto bundle = root / "x.vst3";
  std::filesystem::create_directories(bundle / "Contents");
  std::ofstream(bundle / "Contents" / "a") << "12";
  std::ofstream(bundle / "Contents" / "b") << "345";
  const auto first = stampOf(bundle);
  REQUIRE(first.has_value());
  CHECK(first.value_or(FileStamp{}).size == 5);

  std::ofstream(bundle / "Contents" / "b") << "678";
  std::filesystem::last_write_time(
      bundle / "Contents" / "b",
      std::filesystem::last_write_time(bundle / "Contents" / "b") +
          std::chrono::seconds(10));
  CHECK(stampOf(bundle) != first);
}

TEST_CASE("the class JUCE describes is found by its number, and by its name "
          "when the number is shared") {
  const Vst3ClassId one{1};
  Vst3ClassId two{1};
  // Third word one more, fourth 31 less: the same number as `one`.
  two.at(11) = 1;
  two.at(15) = static_cast<unsigned char>(256 - 31);
  two.at(14) = 0xff;
  two.at(13) = 0xff;
  two.at(12) = 0xff;
  REQUIRE(juceVst3UniqueId(two) == juceVst3UniqueId(one));
  const std::vector<Vst3Class> classes{
      {.id = one, .name = "One"},
      {.id = two, .name = "Two"},
  };

  CHECK(vst3ClassIdOf(juceVst3UniqueId(one), "Two", classes) ==
        vst3ClassIdText(two));
  CHECK(vst3ClassIdOf(juceVst3UniqueId(one), "One", classes) ==
        vst3ClassIdText(one));
  CHECK(vst3ClassIdOf(12345, "One", classes).empty());
  CHECK(vst3ClassIdOf(juceVst3UniqueId(one), "Other",
                      {{.id = one, .name = "One"}}) == vst3ClassIdText(one));
}

TEST_CASE("one stamp covers every LV2 bundle of the folders, and a bundle's "
          "stamp looks at a bounded number of files") {
  const auto root = lina::engine::testing::enterScratchFolder("scan-lv2-stamp");
  std::filesystem::create_directories(root / "a.lv2");
  std::filesystem::create_directories(root / "other");
  std::ofstream(root / "a.lv2" / "manifest.ttl") << "1234";
  std::ofstream(root / "other" / "big") << "123456789";
  CHECK(stampOfLv2Folders({root, root / "missing"}).size == 4);

  const auto many = root / "many.vst3";
  std::filesystem::create_directories(many);
  for (int file = 0; file < 4200; ++file) {
    std::ofstream(many / std::to_string(file)) << "x";
  }
  CHECK(stampOf(many).value_or(FileStamp{}).size == 4096);
}

TEST_CASE("plugin records compare by every member") {
  CHECK(FileStamp{.size = 1, .modified = 2} !=
        FileStamp{.size = 1, .modified = 3});
  CHECK(FileStamp{.size = 1, .modified = 2} !=
        FileStamp{.size = 2, .modified = 2});
  const PluginInfo info = describe("LV2", "urn:a", 0, false);
  PluginInfo other = info;
  other.outputChannels = 1;
  CHECK(info != other);
  other = info;
  other.descriptor.format = "VST3";
  CHECK(info != other);
  CHECK(FailedPlugin{.format = "LV2", .location = "a", .reason = "x"} !=
        FailedPlugin{.format = "LV2", .location = "a", .reason = "y"});
  CHECK(FailedPlugin{.format = "LV2", .location = "a", .reason = "x"} !=
        FailedPlugin{.format = "VST3", .location = "a", .reason = "x"});
  PluginCatalog catalog;
  PluginCatalog more;
  more.lv2Folders = {"/lv2"};
  CHECK(catalog != more);
  more = catalog;
  more.plugins.push_back(info);
  CHECK(catalog != more);
  DeviceParameter parameter;
  DeviceParameter changed = parameter;
  changed.automatable = false;
  CHECK(parameter != changed);
  changed = parameter;
  changed.id = "1";
  CHECK(parameter != changed);

  ScanUnit unit{
      .format = "LV2",
      .location = "urn:a",
      .stamp = FileStamp(),
      .plugins = {},
      .failure = {},
  };
  ScanUnit otherUnit = unit;
  otherUnit.format = "VST3";
  CHECK(unit != otherUnit);
  ScanCache cache{.units = {unit}, .lv2Folders = {}};
  CHECK(cache != ScanCache{});
  CHECK(ChildReport{.plugins = {info}, .failures = {}} != ChildReport{});

  // A registry with no fallback knows only what was added.
  const DeviceRegistry registry;
  CHECK(registry.find({.format = "VST3",
                       .identifier = "x",
                       .name = {},
                       .vendor = {},
                       .version = {}}) == nullptr);
}

TEST_CASE("a bundle with a folder that cannot be read is stamped with what "
          "could be") {
  const auto root =
      lina::engine::testing::enterScratchFolder("scan-stamp-unreadable");
  const auto bundle = root / "closed.vst3";
  std::filesystem::create_directories(bundle / "a-closed");
  std::ofstream(bundle / "a-closed" / "hidden") << "12345";
  std::filesystem::permissions(bundle / "a-closed",
                               std::filesystem::perms::none);

  const std::optional<FileStamp> stamp = stampOf(bundle);
  std::filesystem::permissions(bundle / "a-closed",
                               std::filesystem::perms::owner_all);

  CHECK(stamp.value_or(FileStamp{.size = 1, .modified = 0}).size == 0);
}

TEST_CASE("a file that cannot be written whole is not put in place") {
  const auto root = lina::engine::testing::enterScratchFolder("scan-too-big");
  const auto file = root / "cache.xml";
  std::ofstream(file) << "old";
  // The system refuses to let a file grow past a limit: a full disk, as far
  // as the writer can tell.
  rlimit before{};
  REQUIRE(::getrlimit(RLIMIT_FSIZE, &before) == 0);
  static_cast<void>(std::signal(SIGXFSZ, SIG_IGN));
  rlimit small = before;
  small.rlim_cur = 16;
  REQUIRE(::setrlimit(RLIMIT_FSIZE, &small) == 0);

  const bool written = writeFileAtomically(file, std::string(4096, 'x'));
  REQUIRE(::setrlimit(RLIMIT_FSIZE, &before) == 0);
  static_cast<void>(std::signal(SIGXFSZ, SIG_DFL));

  CHECK_FALSE(written);
  std::ifstream in(file);
  CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == "old");
  // Nor is its temporary file left behind.
  for (const auto &entry : std::filesystem::directory_iterator(root)) {
    CHECK_FALSE(entry.path().filename().string().starts_with("cache.xml."));
  }
}
