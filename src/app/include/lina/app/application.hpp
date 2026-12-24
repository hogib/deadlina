// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LINA_APP_APPLICATION_HPP
#define LINA_APP_APPLICATION_HPP

#include "lina/app/options.hpp"
#include "lina/bridge/engine_playback.hpp"
#include "lina/bridge/event_loop_bridge.hpp"
#include "lina/engine/engine.hpp"
#include "lina/engine/message_thread.hpp"
#include "lina/engine/plugin_scanner.hpp"
#include "lina/format/file_system.hpp"
#include "lina/ui/shell.hpp"

#include <QObject>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <thread>

namespace lina::app {

/// The application's object graph, built and taken down in the order of
/// docs/design/13-architecture.md, "Start-up and shutdown":
///
///   start-up:  (the Qt application, made by the caller), the engine
///              framework's message thread on the main thread, the
///              event-loop bridge, the engine, the shell, the window
///              (QML); then the audio output, as a step of its own that
///              --no-audio skips; then the project from the command line.
///   shutdown:  the audio output is closed first, then the window, the
///              shell, the engine, the bridge and the message thread, in
///              that order; the Qt application goes last, with the caller.
class Application {
public:
  /// Called with the engine once it exists, before the audio output is
  /// opened. Tests put a stand-in for the machine's sound system in place
  /// with it.
  using EngineSetup = std::function<void(engine::Engine &)>;

  /// The audio output's format: 48 kHz with blocks of 256 frames, the
  /// format of doc 11's reference figures ("Audio", rule 1).
  static constexpr engine::StreamFormat outputFormat{
      .sampleRate = 48000.0,
      .blockSize = 256,
  };

  /// A QGuiApplication must exist. `storage` is the folder for the
  /// engine's settings and caches, and `preferences` the file of the
  /// application's preferences (none: kept for the session only). Throws
  /// std::runtime_error when the window cannot be made.
  ///
  /// With `plugins`, the plugins the scanner's cache lists are known from
  /// the start, and a scan runs on a thread of its own once the window is
  /// shown; what it finds is handed to the engine on the main thread
  /// (docs/design/13-architecture.md, "Start-up and shutdown", 1). Without
  /// it, as in tests, no plugin is hosted.
  Application(const Options &options, const std::filesystem::path &storage,
              const EngineSetup &setup = {},
              std::optional<engine::ScannerConfig> plugins = std::nullopt,
              const std::filesystem::path &preferences = {});
  ~Application();

  Application(const Application &) = delete;
  Application &operator=(const Application &) = delete;
  Application(Application &&) = delete;
  Application &operator=(Application &&) = delete;

  [[nodiscard]] ui::Shell &shell() { return shell_; }
  [[nodiscard]] QQuickWindow *window() const;
  [[nodiscard]] bool hasAudioOutput() const { return playback_.hasOutput(); }

  /// True while the plugin scan started at start-up runs; its result has
  /// been handed to the main thread once this is false.
  [[nodiscard]] bool scanningPlugins() const { return scanning_.load(); }

  /// The plugins the engine was last given: the cache's at start, the
  /// scan's once it has reached the main thread. What a list of found and
  /// failed plugins shows (docs/design/15-plugin-hosting.md, "Scanning", 4).
  [[nodiscard]] const engine::PluginCatalog &pluginCatalog() const {
    return catalog_;
  }

  /// How often what plugins report of their own changes is looked at
  /// (DocumentController::pollPluginStates()).
  static constexpr std::chrono::milliseconds pluginPollInterval{100};
  /// The timer that does it.
  [[nodiscard]] const QTimer &pluginPollTimer() const { return pluginPoll_; }

  /// Stops playback and closes the audio output: the first step of
  /// shutdown, which the destructor takes if it has not been taken.
  void closeAudioOutput();

private:
  /// The separate, explicit step that makes sound possible: opens the
  /// sound system's default output device. When that fails, the silent
  /// output (EnginePlayback) is opened instead, which keeps time and is
  /// heard nowhere, so that the transport still runs, and the notice says
  /// why nothing is heard.
  void openAudioOutput();
  /// Hands the engine `catalog` and keeps it.
  void usePlugins(engine::PluginCatalog catalog);

  engine::MessageThread messageThread_;
  bridge::EventLoopBridge eventLoopBridge_;
  engine::Engine engine_;
  bridge::EnginePlayback playback_;
  format::PosixFileSystem files_;
  ui::Shell shell_;
  std::unique_ptr<QQmlApplicationEngine> qml_;
  /// What a scan's result is delivered through: a result that arrives
  /// after it is gone is dropped.
  QObject scanResults_;
  engine::PluginCatalog catalog_;
  QTimer pluginPoll_;
  std::optional<engine::PluginScanner> scanner_;
  std::atomic<bool> scanning_{false};
  /// Last, so that it is stopped and joined first: a scan in progress is
  /// stopped and the plugin being examined is killed.
  std::jthread scanThread_;
};

/// main(): the Qt application, the options, the Application, the event
/// loop. Returns the process's exit status.
int run(int argc, char **argv);

} // namespace lina::app

#endif // LINA_APP_APPLICATION_HPP
