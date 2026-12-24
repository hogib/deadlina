// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/app/application.hpp"
#include "lina/engine/plugin_scanner.hpp"

#include <cstddef>
#include <span>

int main(int argc, char **argv) {
  // The plugin scanner starts LINA itself to examine each plugin
  // (docs/design/15-plugin-hosting.md, "Scanning", 1). That child does its
  // work before anything of the application starts.
  const std::span<const char *const> arguments(argv,
                                               static_cast<std::size_t>(argc));
  if (lina::engine::isPluginScanChild(arguments)) {
    return lina::engine::runPluginScanChild(arguments);
  }
  return lina::app::run(argc, argv);
}
