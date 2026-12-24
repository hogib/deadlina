// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/app/application.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QTimer>
#include <QtQml/qqmlextensionplugin.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <print>
#include <stdexcept>

// The QML modules are linked in, with their files in the executable's
// resources.
Q_IMPORT_QML_PLUGIN(Lina_UiPlugin)
Q_IMPORT_QML_PLUGIN(Lina_ShellPlugin)

namespace lina::app {

namespace {

QString writtenBy() {
  return QStringLiteral("LINA %1").arg(QCoreApplication::applicationVersion());
}

std::chrono::nanoseconds steadyNow() {
  return std::chrono::steady_clock::now().time_since_epoch();
}

} // namespace

Application::Application(const Options &options,
                         const std::filesystem::path &storage,
                         const EngineSetup &setup,
                         std::optional<engine::ScannerConfig> plugins,
                         const std::filesystem::path &preferences)
    : engine_({.storageFolder = storage}), playback_(engine_),
      shell_(playback_, files_, writtenBy(),
             QString::fromStdString(preferences.string())),
      qml_(std::make_unique<QQmlApplicationEngine>()) {
  if (setup) {
    setup(engine_);
  }
  if (plugins) {
    // Start-up never waits for a scan: the cache is what is known at first.
    scanner_.emplace(std::move(*plugins));
    usePlugins(scanner_->cached());
  }
  // exit(), not quit(): quit() first asks the windows to close, and the
  // window's answer is to ask the document controller, which has already
  // approved.
  QObject::connect(
      shell_.document(), &ui::DocumentController::quitApproved,
      QCoreApplication::instance(), [] { QCoreApplication::exit(0); },
      Qt::QueuedConnection);

  qml_->setInitialProperties({{"shell", QVariant::fromValue(&shell_)}});
  qml_->loadFromModule("Lina.Shell", "Main");
  if (window() == nullptr) {
    throw std::runtime_error("the main window could not be made");
  }

  if (options.audio) {
    openAudioOutput();
  }
  if (options.project) {
    shell_.document()->openFolder(
        std::filesystem::path(options.project->toStdString()));
  }
  if (options.quitAfterStart) {
    QObject::connect(
        window(), &QQuickWindow::frameSwapped, QCoreApplication::instance(),
        [] { QCoreApplication::exit(0); }, Qt::QueuedConnection);
  }
  // What plugins report of their own changes reaches the document from
  // here (docs/design/15-plugin-hosting.md, "Plugin state", 2).
  pluginPoll_.setInterval(pluginPollInterval);
  QObject::connect(&pluginPoll_, &QTimer::timeout, &pluginPoll_, [this] {
    shell_.document()->pollPluginStates(steadyNow());
  });
  pluginPoll_.start();
  // Shown last, when everything it shows is in place.
  window()->show();
  if (scanner_) {
    scanning_ = true;
    scanThread_ = std::jthread([this](const std::stop_token &stop) {
      engine::PluginCatalog catalog =
          scanner_->scan(engine::ScanRequest(), stop);
      QMetaObject::invokeMethod(
          &scanResults_,
          [this, found = std::move(catalog)] mutable {
            usePlugins(std::move(found));
          },
          Qt::QueuedConnection);
      scanning_ = false;
    });
  }
}

Application::~Application() {
  scanThread_ = {};
  // Sound stops before anything else goes; plugin windows close with the
  // main window (docs/design/15-plugin-hosting.md, "Editor windows", 3).
  closeAudioOutput();
  playback_.closeAllEditors();
  qml_.reset();
  // Qt 6.12.1 frees part of a closed window's scene graph with deleteLater,
  // and the event loop has stopped by now: without this it would leak.
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void Application::usePlugins(engine::PluginCatalog catalog) {
  catalog_ = std::move(catalog);
  playback_.setPluginCatalog(catalog_);
}

void Application::closeAudioOutput() {
  playback_.closeOutput();
  shell_.transport()->refreshOutput();
}

QQuickWindow *Application::window() const {
  const auto roots = qml_->rootObjects();
  return roots.isEmpty() ? nullptr
                         : qobject_cast<QQuickWindow *>(roots.front());
}

void Application::openAudioOutput() {
  const auto opened = playback_.openSystemOutput(
      {.name = {}, .format = outputFormat}, steadyNow);
  if (!opened) {
    playback_.openSilentOutput(outputFormat, steadyNow);
    shell_.document()->notify(
        QCoreApplication::translate(
            "lina::app",
            "LINA could not open a sound output (%1), so nothing will be "
            "heard. The transport still runs.")
            .arg(QString::fromStdString(opened.error())),
        true);
  }
  shell_.transport()->refreshOutput();
}

int run(int argc, char **argv) {
  const QGuiApplication application(argc, argv);
  QCoreApplication::setApplicationName(QStringLiteral("lina"));
  QCoreApplication::setApplicationVersion(QStringLiteral(LINA_VERSION));
  QGuiApplication::setApplicationDisplayName(QStringLiteral("LINA"));
  QGuiApplication::setDesktopFileName(QStringLiteral("lina"));

  const auto options = parseOptions(QCoreApplication::arguments(),
                                    qEnvironmentVariable("LINA_NO_AUDIO"));
  if (!options) {
    std::println(stderr, "lina: {}", options.error().toStdString());
    return EXIT_FAILURE;
  }
  if (options->showHelp || options->showVersion) {
    std::print("{}", options->showHelp ? options->helpText.toStdString()
                                       : writtenBy().toStdString() + "\n");
    return EXIT_SUCCESS;
  }
  try {
    const std::filesystem::path storage =
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
            .toStdString();
    // The preferences go where the desktop keeps settings (doc 11,
    // "Desktop integration", rule 2).
    const std::filesystem::path preferences =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
            .toStdString();
    const Application lina(
        *options, storage / "engine", {},
        engine::ScannerConfig{
            .cacheFile = storage / "plugins" / "cache.xml",
            .childProgram =
                QCoreApplication::applicationFilePath().toStdString(),
            .folders =
                engine::defaultPluginFolders(QDir::homePath().toStdString()),
        },
        preferences / "preferences.ini");
    return QCoreApplication::exec();
  } catch (const std::exception &error) {
    std::println(stderr, "lina: {}", error.what());
    return EXIT_FAILURE;
  }
}

} // namespace lina::app
