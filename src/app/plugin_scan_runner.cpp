// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/app/plugin_scan_runner.hpp"

#include <QMetaObject>

#include <stop_token>
#include <utility>

namespace lina::app {

PluginScanRunner::PluginScanRunner(
    engine::ScannerConfig config, ui::DeviceBrowser &browser,
    std::function<void(engine::PluginCatalog)> finished)
    : scanner_(std::move(config)), browser_(&browser),
      finished_(std::move(finished)) {}

void PluginScanRunner::start(const engine::ScanRequest &request) {
  if (running_) {
    return;
  }
  running_ = true;
  browser_->scanStarted();
  // The thread before this one has delivered its result and is ending.
  thread_ = std::jthread([this, request](const std::stop_token &stop) {
    engine::PluginCatalog catalog = scanner_.scan(
        request, stop, [this](const engine::ScanProgress &progress) {
          QMetaObject::invokeMethod(
              &reports_,
              [this, progress] { browser_->scanProgressed(progress); },
              Qt::QueuedConnection);
        });
    QMetaObject::invokeMethod(
        &reports_,
        [this, found = std::move(catalog)] {
          running_ = false;
          finished_(found);
          browser_->scanEnded(found);
        },
        Qt::QueuedConnection);
  });
}

void PluginScanRunner::cancel() { thread_.request_stop(); }

} // namespace lina::app
