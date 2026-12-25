// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_APP_PLUGIN_SCAN_RUNNER_HPP
#define LINA_APP_PLUGIN_SCAN_RUNNER_HPP

#include "lina/engine/plugin_scanner.hpp"
#include "lina/ui/device_browser.hpp"

#include <QObject>

#include <functional>
#include <thread>

namespace lina::app {

/// Runs plugin scans on a thread of its own, one at a time, and hands their
/// progress and result to the main thread, where all of its members are
/// called and all of its reports are made.
class PluginScanRunner final : public ui::PluginScans {
public:
  /// `finished` is given the catalog of every scan that ended, cancelled or
  /// not, before the browser is told.
  PluginScanRunner(engine::ScannerConfig config, ui::DeviceBrowser &browser,
                   std::function<void(engine::PluginCatalog)> finished);
  /// Ends a scan that runs: the plugin being examined is killed, and nothing
  /// is reported any more.
  ~PluginScanRunner() override = default;

  PluginScanRunner(const PluginScanRunner &) = delete;
  PluginScanRunner &operator=(const PluginScanRunner &) = delete;
  PluginScanRunner(PluginScanRunner &&) = delete;
  PluginScanRunner &operator=(PluginScanRunner &&) = delete;

  /// What the scans before this one found, without examining anything.
  [[nodiscard]] engine::PluginCatalog cached() const {
    return scanner_.cached();
  }

  void start(const engine::ScanRequest &request) override;
  void cancel() override;
  /// True until a scan's result has been handed over.
  [[nodiscard]] bool running() const { return running_; }

private:
  engine::PluginScanner scanner_;
  ui::DeviceBrowser *browser_;
  std::function<void(engine::PluginCatalog)> finished_;
  bool running_{false};
  /// What the thread's reports are queued to: those that arrive after it is
  /// gone are dropped.
  QObject reports_;
  /// Last, so that it is stopped and joined before anything it uses goes.
  std::jthread thread_;
};

} // namespace lina::app

#endif // LINA_APP_PLUGIN_SCAN_RUNNER_HPP
