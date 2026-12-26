// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the tests of plugin hosting share: LINA's own test plugins
// (tests/engine/plugins) copied into a test case's scratch folder, and a
// scanner that looks there only and runs the test build's scanner child.
#ifndef LINA_TESTS_ENGINE_PLUGIN_FIXTURE_HPP
#define LINA_TESTS_ENGINE_PLUGIN_FIXTURE_HPP

#include "lina/engine/plugin_scanner.hpp"

#include <chrono>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <string_view>

namespace lina::engine::testing {

/// The test plugins' bundles, as tests/engine/plugins/CMakeLists.txt lays
/// them out.
inline constexpr std::string_view vst3Gain = "lina-test-gain.vst3";
inline constexpr std::string_view vst3Late = "lina-test-late.vst3";
inline constexpr std::string_view vst3Crash = "lina-test-crash.vst3";
inline constexpr std::string_view lv2Test = "lina-test.lv2";
inline constexpr std::string_view lv2Crash = "lina-test-crash.lv2";
inline constexpr std::string_view lv2Hang = "lina-test-hang.lv2";

inline constexpr std::string_view gainUri = "urn:lina:test:gain";
inline constexpr std::string_view toneUri = "urn:lina:test:tone";

/// Folders `vst3` and `lv2` under `root` holding copies of the bundles
/// named (a name ending in ".vst3" goes to `vst3`, the others to `lv2`).
inline PluginFolders
copyTestPlugins(const std::filesystem::path &root,
                std::initializer_list<std::string_view> bundles) {
  const std::filesystem::path source = LINA_TEST_PLUGIN_DIR;
  PluginFolders folders{.vst3 = {root / "vst3"}, .lv2 = {root / "lv2"}};
  std::filesystem::create_directories(folders.vst3.front());
  std::filesystem::create_directories(folders.lv2.front());
  for (const std::string_view bundle : bundles) {
    const bool vst3 = bundle.ends_with(".vst3");
    const std::string kind = vst3 ? "vst3" : "lv2";
    std::filesystem::copy(source / kind / bundle,
                          (vst3 ? folders.vst3 : folders.lv2).front() / bundle,
                          std::filesystem::copy_options::recursive);
  }
  return folders;
}

/// A scanner of `folders` keeping its cache under `root`. Plugins that
/// work are examined well within the default limit even under the
/// sanitizers; a test of the limit gives a short one.
inline ScannerConfig
testScannerConfig(const std::filesystem::path &root, PluginFolders folders,
                  std::chrono::milliseconds timeout = std::chrono::minutes(2)) {
  return {
      .cacheFile = root / "cache" / "plugins.xml",
      .childProgram = LINA_PLUGIN_SCAN_CHILD,
      .folders = std::move(folders),
      .timeout = timeout,
      .listTimeout = std::chrono::minutes(2),
  };
}

} // namespace lina::engine::testing

#endif // LINA_TESTS_ENGINE_PLUGIN_FIXTURE_HPP
