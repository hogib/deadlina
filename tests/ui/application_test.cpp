// SPDX-License-Identifier: GPL-3.0-or-later
//
// The real application object graph: Qt, the engine framework's message
// thread, the event-loop bridge, the engine, the shell and the window, on
// Qt's offscreen platform, with no audio output or with one on a fake sound
// system, as automated runs must: no device of the machine is opened. It
// comes up, draws, takes keys, and goes down again without a JUCE
// assertion, a leaked object or a QML warning.
#include <catch2/catch_test_macros.hpp>

#include "lina/app/application.hpp"
#include "lina/app/plugin_scan_runner.hpp"
#include "lina/bridge/engine_playback.hpp"
#include "lina/engine/engine.hpp"
#include "lina/engine/message_thread.hpp"
#include "lina/engine/testing/fake_sound_system.hpp"
#include "lina/engine/testing/test_environment.hpp"
#include "lina/media/audio_export.hpp"
#include "lina/model/command.hpp"
#include "lina/ui/document_controller.hpp"
#include "lina/ui/object_ids.hpp"
#include "lina/ui/parameter_control.hpp"
#include "lina/ui/testing/fake_playback.hpp"
#include "lina/ui/testing/headless.hpp"
#include "support/builders.hpp"

#include <QKeyEvent>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQuickItem>
#include <QSignalSpy>
#include <QTest>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <tuple>
#include <vector>

using lina::app::Application;
using lina::app::Options;
using lina::app::parseOptions;

namespace {

// qInstallMessageHandler takes a plain function, so what it collects has to
// live in a static: Qt forces this one.
std::vector<std::string> &warnings() {
  static std::vector<std::string> collected;
  return collected;
}

void collectWarnings(QtMsgType type, const QMessageLogContext & /*context*/,
                     const QString &message) {
  if (type != QtDebugMsg && type != QtInfoMsg) {
    warnings().push_back(message.toStdString());
  }
}

/// Every item under `item`, depth first.
void forEachItem(QQuickItem *item, const std::function<void(QQuickItem *)> &f) {
  f(item);
  for (QQuickItem *child : item->childItems()) {
    forEachItem(child, f);
  }
}

QString accessibleName(QQuickItem *item) {
  QQmlContext *context = qmlContext(item);
  if (context == nullptr) {
    return {};
  }
  QQmlExpression expression(context, item, QStringLiteral("Accessible.name"));
  return expression.evaluate().toString();
}

/// What automated runs start with: no audio output.
Options withoutAudio() {
  Options options;
  options.audio = false;
  return options;
}

void press(QQuickWindow &window, QKeyCombination key) {
  QKeyEvent event(QEvent::KeyPress, key.key(), key.keyboardModifiers());
  QCoreApplication::sendEvent(&window, &event);
}

} // namespace

TEST_CASE("the application comes up offscreen without audio and goes down "
          "cleanly",
          "[app]") {
  const auto scratch = lina::ui::testing::enterHeadless("app-start");
  const lina::engine::testing::AssertionCounter assertions;
  qInstallMessageHandler(collectWarnings);
  const lina::ui::testing::GuiApplication qt;
  {
    Application lina(withoutAudio(), scratch / "engine");
    QQuickWindow *window = lina.window();
    REQUIRE(window != nullptr);
    CHECK(window->isVisible());
    CHECK(!lina.hasAudioOutput());
    CHECK(!lina.shell().transport()->canPlay());
    CHECK(window->title() == "Untitled – LINA");

    bool drawn = false;
    QObject::connect(window, &QQuickWindow::frameSwapped,
                     [&drawn] { drawn = true; });
    window->update();
    REQUIRE(lina::ui::testing::spinUntil([&] { return drawn; }));

    // The layout of doc 12: session above arrangement, a divider between.
    auto *session = window->findChild<QQuickItem *>("session");
    auto *arrangement = window->findChild<QQuickItem *>("arrangement");
    auto *divider = window->findChild<QQuickItem *>("divider");
    REQUIRE(session != nullptr);
    REQUIRE(arrangement != nullptr);
    REQUIRE(divider != nullptr);
    CHECK(session->y() < divider->y());
    CHECK(divider->y() < arrangement->y());
    CHECK(session->hasActiveFocus());

    // Every control and every pane the keyboard reaches has a name.
    int named = 0;
    forEachItem(window->contentItem(), [&](QQuickItem *item) {
      if (item->activeFocusOnTab() || item->inherits("QQuickAbstractButton") ||
          item->inherits("QQuickTextInput")) {
        CAPTURE(item->metaObject()->className(),
                item->objectName().toStdString());
        CHECK(!accessibleName(item).isEmpty());
        ++named;
      }
    });
    CHECK(named >= 9);

    // Keys reach commands through the window.
    press(*window, Qt::ControlModifier | Qt::Key_T);
    CHECK(lina.shell().tracks()->count() == 1);
    CHECK(window->title() == "*Untitled – LINA");
    // Space without an output: nothing plays, and the notice says why.
    auto *document = lina.shell().document();
    press(*window, QKeyCombination(Qt::Key_Space));
    CHECK(!lina.shell().transport()->playing());
    CHECK(document->notice().contains("--no-audio"));
    // So does a click on Play.
    document->dismissNotice();
    auto *play = window->findChild<QQuickItem *>("playButton");
    REQUIRE(play != nullptr);
    CHECK(play->isEnabled());
    const QPointF centre =
        play->mapToScene(QPointF(play->width() / 2, play->height() / 2));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centre.toPoint());
    CHECK(!lina.shell().transport()->playing());
    CHECK(document->notice().contains("--no-audio"));
  }
  qInstallMessageHandler(nullptr);
  for (const std::string &warning : warnings()) {
    UNSCOPED_INFO(warning);
  }
  CHECK(warnings().empty());
  CHECK(assertions.count() == 0);
}

TEST_CASE("the application opens a project named on the command line",
          "[app]") {
  const auto scratch = lina::ui::testing::enterHeadless("app-open");
  const lina::engine::testing::AssertionCounter assertions;
  const lina::ui::testing::GuiApplication qt;
  {
    // Written without a second application: ThreadSanitizer cannot follow
    // two QML engines' loader threads in one process (tests/ui/CMakeLists.txt).
    lina::ui::testing::FakePlayback playback;
    lina::format::PosixFileSystem files;
    lina::ui::DocumentController writer(playback, files, "LINA test");
    REQUIRE(writer.perform(
        "Add MIDI Track",
        lina::model::AddTrack{
            .kind = lina::model::TrackKind::Midi, .name = "Keys", .index = 0}));
    REQUIRE(writer.saveAsFolder(scratch / "Song"));
  }
  {
    Options options = withoutAudio();
    options.project = QString::fromStdString((scratch / "Song").string());
    Application lina(options, scratch / "engine");
    CHECK(lina.shell().tracks()->count() == 1);
    CHECK(lina.window()->title() == "Song – LINA");
  }
  CHECK(assertions.count() == 0);
}

TEST_CASE("saving takes nothing that automation did to a built-in device for "
          "an edit",
          "[app][automation]") {
  const auto scratch = lina::ui::testing::enterHeadless("app-own-automated");
  const lina::engine::testing::AssertionCounter assertions;
  const lina::ui::testing::GuiApplication qt;
  {
    const lina::engine::MessageThread messageThread;
    lina::engine::Engine engine({.storageFolder = scratch / "engine"});
    lina::bridge::EnginePlayback playback(engine);
    lina::format::PosixFileSystem files;
    lina::ui::DocumentController document(playback, files, "LINA test");
    const auto run = [&document](const lina::model::Command &command) {
      REQUIRE(document.perform("edit", command));
    };
    run(lina::model::AddTrack{
        .kind = lina::model::TrackKind::Audio,
        .name = "Voice",
        .index = 0,
    });
    const lina::model::TrackId track = document.project().tracks.front().id;
    const lina::engine::BuiltInDevice offered = playback.builtInDevices().at(0);
    lina::model::Device tool;
    tool.role = offered.role;
    tool.plugin = offered.descriptor;
    run(lina::model::AddDevice{.track = track, .device = tool, .index = 0});
    const lina::model::DeviceId device =
        document.project().tracks.front().devices.front().id;
    // Without a stored value, which a lane would have brought along.
    lina::model::Envelope envelope;
    envelope.target = lina::model::DeviceParameterTarget{
        .device = device,
        .parameter = "gain",
    };
    envelope.points = {{.time = {0}, .value = 0.25}};
    run(lina::model::AddEnvelope{.track = track, .envelope = envelope});
    REQUIRE(document.saveAsFolder(scratch / "Song"));
    const lina::model::Project saved = document.project();
    const QString last = document.undoText();

    std::chrono::nanoseconds now{0};
    playback.openSilentOutput({.sampleRate = 48'000.0, .blockSize = 512},
                              [&now] { return now; });
    playback.play(document.project(), {});
    playback.advance(4'096);
    REQUIRE(playback.deviceParameters(device).front().value == 0.25);
    for (int poll = 0; poll < 3; ++poll) {
      now += std::chrono::seconds(5);
      document.pollPluginStates(now);
    }
    CHECK(!document.modified());
    REQUIRE(document.save());
    CHECK(document.project() == saved);
    CHECK(document.undoText() == last);
    CHECK(!document.modified());
    playback.stop();
  }
  CHECK(assertions.count() == 0);
}

TEST_CASE("with audio, the application opens the default sound device and "
          "closes it first",
          "[app]") {
  const auto scratch = lina::ui::testing::enterHeadless("app-audio");
  const lina::engine::testing::AssertionCounter assertions;
  const lina::ui::testing::GuiApplication qt;
  lina::engine::testing::FakeSoundSystem sound(
      {{.name = "Card"}, {.name = "Speakers", .id = "default"}});
  {
    Options options;
    options.audio = true;
    Application lina(
        options, scratch / "engine",
        [&sound](lina::engine::Engine &engine) { sound.install(engine); });
    CHECK(lina.hasAudioOutput());
    // 48 kHz in blocks of 256 frames.
    CHECK(Application::outputFormat ==
          lina::engine::StreamFormat{.sampleRate = 48000.0, .blockSize = 256});
    CHECK(sound.opened() ==
          lina::engine::testing::FakeSoundSystem::Opened{
              .name = "Speakers",
              .sampleRate = Application::outputFormat.sampleRate,
              .blockSize = Application::outputFormat.blockSize,
              .started = true,
          });
    auto *transport = lina.shell().transport();
    CHECK(transport->canPlay());
    CHECK(lina.shell().document()->notice().isEmpty());

    // The transport follows the device: one beat at 120 beats per minute.
    lina.shell().run("transport.play");
    CHECK(transport->playing());
    std::ignore = sound.run(24'000);
    transport->poll();
    CHECK(transport->position() ==
          lina::model::TickPosition{lina::model::ticksPerQuarter});

    // The device fails: playback stops, and the notice says why.
    sound.reportError("the card was unplugged");
    REQUIRE(lina::ui::testing::spinUntil([&] {
      transport->poll();
      return !transport->playing();
    }));
    CHECK(lina.shell().document()->noticeIsError());
    CHECK(lina.shell().document()->notice().contains("the card was unplugged"));

    // Shutting down closes the output before anything else goes, and the
    // transport learns that it stopped.
    lina.shell().run("transport.play");
    lina.closeAudioOutput();
    CHECK(!sound.opened().has_value());
    CHECK(!lina.hasAudioOutput());
    CHECK(!transport->playing());
    CHECK(!transport->canPlay());
  }
  CHECK(assertions.count() == 0);
}

TEST_CASE("when no sound device opens, the application plays silently and "
          "says why",
          "[app]") {
  // The silent output is the engine's own manual device, run in step with
  // real time. Nothing here depends on how much time passes.
  const auto scratch = lina::ui::testing::enterHeadless("app-audio-fallback");
  const lina::engine::testing::AssertionCounter assertions;
  const lina::ui::testing::GuiApplication qt;
  lina::engine::testing::FakeSoundSystem sound({
      {
          .name = "Speakers",
          .id = "default",
          .openError = "the device is busy",
      },
  });
  {
    Options options;
    options.audio = true;
    Application lina(
        options, scratch / "engine",
        [&sound](lina::engine::Engine &engine) { sound.install(engine); });
    CHECK(!sound.opened().has_value());
    CHECK(lina.hasAudioOutput());
    const auto *document = lina.shell().document();
    CHECK(document->noticeIsError());
    CHECK(document->notice().contains("the device is busy"));
    CHECK(document->notice().contains("nothing will be heard"));
    const auto *transport = lina.shell().transport();
    CHECK(transport->canPlay());
    lina.shell().run("transport.play");
    CHECK(transport->playing());

    lina.closeAudioOutput();
    CHECK(!lina.hasAudioOutput());
    CHECK(!transport->playing());
  }
  CHECK(assertions.count() == 0);
}

TEST_CASE("the command line", "[app]") {
  const auto parse = [](QStringList arguments, const QString &noAudio = {}) {
    arguments.prepend("lina");
    return parseOptions(arguments, noAudio);
  };
  auto plain = parse({});
  REQUIRE(plain.has_value());
  CHECK(plain->audio);
  CHECK(!plain->quitAfterStart);
  CHECK(!plain->project.has_value());
  CHECK(!plain->showHelp);
  CHECK(!plain->showVersion);
  CHECK(plain->helpText.contains("--no-audio"));
  // A switch for tests is not offered to users.
  CHECK(!plain->helpText.contains("--quit-after-start"));

  auto quiet = parse({"--no-audio", "--quit-after-start", "/tmp/Song"});
  REQUIRE(quiet.has_value());
  CHECK(!quiet->audio);
  CHECK(quiet->quitAfterStart);
  CHECK(quiet->project == "/tmp/Song");

  CHECK(!parse({}, "1")->audio);
  CHECK(!parse({}, "yes")->audio);
  CHECK(parse({}, "0")->audio);
  CHECK(parse({"--help"})->showHelp);
  CHECK(parse({"--version"})->showVersion);

  CHECK(!parse({"--loud"}).has_value());
  CHECK(!parse({"one", "two"}).has_value());
}

TEST_CASE("the application scans for plugins in the background and hands "
          "the engine what it found",
          "[app]") {
  const auto scratch = lina::ui::testing::enterHeadless("app-plugin-scan");
  const lina::engine::testing::AssertionCounter assertions;
  qInstallMessageHandler(collectWarnings);
  const lina::ui::testing::GuiApplication qt;
  const auto cache = scratch / "plugins" / "cache.xml";
  // A plugin file that the scan cannot examine, without a scanner child to
  // run: it is listed as failed.
  std::filesystem::create_directories(scratch / "vst3");
  std::ofstream(scratch / "vst3" / "broken.vst3") << "not a plugin";
  {
    Application lina(withoutAudio(), scratch / "engine", {},
                     lina::engine::ScannerConfig{
                         .cacheFile = cache,
                         .childProgram = scratch / "no-child",
                         .folders = {.vst3 = {scratch / "vst3"}, .lv2 = {}},
                     });
    // Start-up has the cache's, which is empty.
    CHECK(lina.pluginCatalog() == lina::engine::PluginCatalog{});
    REQUIRE(
        lina::ui::testing::spinUntil([&] { return !lina.scanningPlugins(); }));
    // The result reaches the main thread, and the engine.
    REQUIRE(lina::ui::testing::spinUntil(
        [&] { return !lina.pluginCatalog().failed.empty(); }));
    CHECK(lina.pluginCatalog().failed.front().location ==
          (scratch / "vst3" / "broken.vst3").string());
    CHECK(std::filesystem::exists(cache));
    // What plugins report is looked at from a timer.
    CHECK(lina.pluginPollTimer().isActive());
    const QSignalSpy polled(&lina.pluginPollTimer(), &QTimer::timeout);
    REQUIRE(lina::ui::testing::spinUntil([&] { return polled.count() > 0; }));
  }
  qInstallMessageHandler(nullptr);
  CHECK(warnings().empty());
  CHECK(assertions.count() == 0);
}

TEST_CASE("LINA's own utility device is added, shown, edited, bypassed, "
          "duplicated, removed and undone in the application",
          "[app]") {
  using Chain = lina::ui::DeviceChainController;
  const auto scratch = lina::ui::testing::enterHeadless("app-own-device");
  const lina::engine::testing::AssertionCounter assertions;
  qInstallMessageHandler(collectWarnings);
  const lina::ui::testing::GuiApplication qt;
  {
    Application lina(withoutAudio(), scratch / "engine");
    lina::ui::Shell &shell = lina.shell();
    Chain &chain = *shell.devices();
    const auto devices = [&shell] -> const std::vector<lina::model::Device> & {
      return shell.document()->project().tracks.front().devices;
    };
    REQUIRE(shell.run("track.addAudio"));
    shell.selection()->select(shell.document()->project().tracks.front().id);
    // Added from the browser, it runs in the real engine.
    shell.browser()->setQuery("built-in");
    REQUIRE(shell.browser()->count() == 1);
    shell.addDevice(0);
    REQUIRE(devices().size() == 1);
    CHECK(devices().front().plugin.identifier == "gain-stereo");
    CHECK(devices().front().plugin.name == "SWAG");
    const auto role = [&chain](int row, int which) {
      return chain.data(chain.index(row), which);
    };
    const QStringList all{
        "gain", "pan", "width", "mono", "invert-left", "invert-right", "swap",
    };
    CHECK(role(0, Chain::ParametersRole).toStringList() == all);
    CHECK(role(0, Chain::ProblemRole).toString().isEmpty());

    lina::ui::ParameterControl control;
    control.setShell(&shell);
    control.setKind(lina::ui::ParameterControl::Kind::DeviceParameter);
    control.setDevice(lina::ui::idText(devices().front().id));
    const auto typed = [&control](const char *parameter, const char *text) {
      control.setParameter(parameter);
      return control.setText(text) ? control.text() : "refused";
    };
    control.setParameter("gain");
    CHECK(control.text() == "0.0 dB");
    CHECK(typed("gain", "-6") == "-6.0 dB");
    CHECK(typed("gain", "3 dB") == "+3.0 dB");
    CHECK(typed("gain", "-inf") == QString::fromUtf8("-∞ dB"));
    CHECK(typed("gain", "25") == "refused");
    CHECK(typed("gain", "loud") == "refused");
    CHECK(control.press(Qt::Key_Delete, 0));
    CHECK(control.text() == "0.0 dB");
    CHECK(typed("gain", "-6") == "-6.0 dB");
    CHECK(typed("pan", "30 l") == "L 30");
    CHECK(typed("width", "150 %") == "150 %");
    CHECK(typed("mono", "on") == "On");
    CHECK(typed("mono", "maybe") == "refused");
    CHECK(control.press(Qt::Key_Down, 0));
    CHECK(control.text() == "Off");
    control.beginDrag();
    control.drag(300.0, 100.0, false);
    control.endDrag();
    CHECK(control.text() == "On");

    chain.toggleBypass(0);
    CHECK(role(0, Chain::BypassedRole).toBool());
    chain.toggleBypass(0);
    CHECK(!role(0, Chain::BypassedRole).toBool());
    chain.duplicate(0);
    REQUIRE(devices().size() == 2);
    CHECK(devices().back().parameters == devices().front().parameters);
    CHECK(role(1, Chain::ParametersRole).toStringList() == all);
    CHECK(role(1, Chain::ProblemRole).toString().isEmpty());
    chain.remove(0);
    CHECK(devices().size() == 1);
    REQUIRE(shell.run("edit.undo"));
    REQUIRE(devices().size() == 2);
    // Back with what it was set to, in the engine too.
    control.setParameter("gain");
    CHECK(control.text() == "-6.0 dB");
    while (devices().size() == 2 || !devices().front().parameters.empty()) {
      REQUIRE(shell.run("edit.undo"));
    }
    CHECK(control.text() == "0.0 dB");
    REQUIRE(shell.run("edit.undo"));
    CHECK(devices().empty());
    CHECK(chain.count() == 0);
  }
  qInstallMessageHandler(nullptr);
  for (const std::string &warning : warnings()) {
    UNSCOPED_INFO(warning);
  }
  CHECK(warnings().empty());
  CHECK(assertions.count() == 0);
}

TEST_CASE("a scan asked for while one runs is not started", "[app]") {
  const auto scratch = lina::ui::testing::enterHeadless("app-scan-runner");
  const lina::ui::testing::GuiApplication qt;
  Application lina(withoutAudio(), scratch / "engine", {});
  int finished = 0;
  lina::app::PluginScanRunner runner(
      {
          .cacheFile = scratch / "plugins" / "cache.xml",
          .childProgram = scratch / "no-child",
          .folders = {.vst3 = {}, .lv2 = {}},
      },
      *lina.shell().browser(),
      [&finished](const lina::engine::PluginCatalog & /*found*/) {
        ++finished;
      });
  runner.start({});
  runner.start({});
  REQUIRE(lina::ui::testing::spinUntil([&] { return !runner.running(); }));
  QCoreApplication::processEvents();
  CHECK(finished == 1);
  runner.start({});
  REQUIRE(lina::ui::testing::spinUntil([&] { return !runner.running(); }));
  CHECK(finished == 2);
}

TEST_CASE("a plugin scan is followed, stopped and started again from the "
          "browser",
          "[app]") {
  const auto scratch = lina::ui::testing::enterHeadless("app-plugin-rescan");
  const lina::engine::testing::AssertionCounter assertions;
  qInstallMessageHandler(collectWarnings);
  const lina::ui::testing::GuiApplication qt;
  std::filesystem::create_directories(scratch / "vst3");
  for (const char *name : {"one.vst3", "two.vst3"}) {
    std::ofstream(scratch / "vst3" / name) << "not a plugin";
  }
  // A scanner child that never answers, until the scan is stopped.
  const auto child = scratch / "child";
  std::ofstream(child) << "#!/bin/sh\nexec sleep 600\n";
  std::filesystem::permissions(child, std::filesystem::perms::owner_all);
  {
    Application lina(withoutAudio(), scratch / "engine", {},
                     lina::engine::ScannerConfig{
                         .cacheFile = scratch / "plugins" / "cache.xml",
                         .childProgram = child,
                         .folders = {.vst3 = {scratch / "vst3"}, .lv2 = {}},
                         .timeout = std::chrono::minutes(10),
                     });
    lina::ui::Shell &shell = lina.shell();
    const lina::ui::DeviceBrowser &browser = *shell.browser();
    REQUIRE(lina.scanningPlugins());
    CHECK(browser.scanning());
    // The interface is alive, and is told how far the scan has got.
    REQUIRE(lina::ui::testing::spinUntil(
        [&] { return browser.scanText().contains("of 2: one.vst3"); }));
    CHECK(shell.run("track.addMidi"));
    REQUIRE(shell.run("plugins.cancelScan"));
    REQUIRE(
        lina::ui::testing::spinUntil([&] { return !lina.scanningPlugins(); }));
    CHECK(!browser.scanning());

    // Once more, with a child that fails at once.
    std::ofstream(child) << "#!/bin/sh\nexit 3\n";
    REQUIRE(shell.run("plugins.rescan"));
    CHECK(lina.scanningPlugins());
    CHECK(!shell.run("plugins.rescan"));
    REQUIRE(
        lina::ui::testing::spinUntil([&] { return !lina.scanningPlugins(); }));
    // Behind LINA's own devices, which no scan has to find.
    CHECK(browser.count() == 2 + std::ssize(lina::engine::builtInDevices()));
    CHECK(browser.failedCount() == 2);
    CHECK(lina.pluginCatalog().failed.size() == 2);

    // Closing the application ends a scan that is still running.
    std::ofstream(child) << "#!/bin/sh\nexec sleep 600\n";
    REQUIRE(shell.run("plugins.rescan"));
  }
  qInstallMessageHandler(nullptr);
  CHECK(warnings().empty());
  CHECK(assertions.count() == 0);
}

TEST_CASE("the application exports what the arrangement plays, twice the "
          "same",
          "[app][export]") {
  const auto scratch = lina::ui::testing::enterHeadless("app-export");
  const lina::engine::testing::AssertionCounter assertions;
  const lina::ui::testing::GuiApplication qt;
  constexpr std::size_t clipFrames = 96'000;
  constexpr std::size_t tailFrames = 48'000;
  // A file of 32-bit floating point, made by the export's own writer.
  std::vector<float> tone(clipFrames);
  for (std::size_t frame = 0; frame < clipFrames; ++frame) {
    tone.at(frame) =
        static_cast<float>(0.5 * std::sin(static_cast<double>(frame) / 30.0));
  }
  lina::format::PosixFileSystem files;
  auto source = lina::media::ExportFile::create(
      files, scratch / "tone.wav", {.bitDepth = 32, .sampleRate = 48'000});
  REQUIRE(source.has_value());
  REQUIRE((*source)->write(tone, tone).has_value());
  REQUIRE((*source)->finish().has_value());
  // The samples are the last thing in the file.
  const auto samplesOf = [](const std::filesystem::path &file,
                            std::size_t frames) {
    std::ifstream stream(file, std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(stream),
                            std::istreambuf_iterator<char>()};
    std::vector<float> samples(2 * frames);
    const std::size_t size = samples.size() * sizeof(float);
    REQUIRE(bytes.size() > size);
    std::memcpy(samples.data(), &bytes.at(bytes.size() - size), size);
    return samples;
  };
  {
    Application lina(withoutAudio(), scratch / "engine");
    auto &shell = lina.shell();
    namespace model = lina::model;
    const auto run = [&shell](const model::Command &command) {
      REQUIRE(shell.document()->perform("edit", command));
    };
    run(model::AddMedia{
        model::testing::makeMedia((scratch / "tone.wav").string()),
    });
    run(model::AddTrack{
        .kind = model::TrackKind::Audio,
        .name = "tone",
        .index = 0,
    });
    const model::Project &project = shell.document()->project();
    run(model::AddClip{
        .container = project.tracks.front().id,
        .clip = model::testing::makeAudioClip(project.media.front().id, {},
                                              model::testing::beats(4)),
    });
    auto *exporter = shell.exporter();
    exporter->setBitDepth(32);
    exporter->setTailSeconds(1);
    for (const char *name : {"one.wav", "two.wav"}) {
      REQUIRE(shell.run("project.export"));
      exporter->start(QUrl::fromLocalFile(
          QString::fromStdString((scratch / name).string())));
      REQUIRE(lina::ui::testing::spinUntil(
          [exporter] { return !exporter->running(); }));
      CAPTURE(exporter->message().toStdString());
      CHECK(exporter->state() == lina::ui::ExportController::State::Done);
      exporter->close();
    }
    const auto exported =
        samplesOf(scratch / "one.wav", clipFrames + tailFrames);
    CHECK(exported == samplesOf(scratch / "two.wav", clipFrames + tailFrames));
    // The clip's edges are faded; between them it is the file, unchanged.
    constexpr std::size_t edge = 1'000;
    float worst = 0.0F;
    for (std::size_t frame = edge; frame < clipFrames - edge; ++frame) {
      worst =
          std::max(worst, std::abs(exported.at(2 * frame) - tone.at(frame)));
    }
    // Tolerance: single precision.
    CHECK(worst < 1e-6F);
    CHECK(std::all_of(exported.begin() + (2 * (clipFrames + edge)),
                      exported.end(),
                      [](float sample) { return sample == 0.0F; }));

    // Shutting down in the middle of one ends it and leaves no file.
    REQUIRE(shell.run("project.export"));
    exporter->start(QUrl::fromLocalFile(
        QString::fromStdString((scratch / "three.wav").string())));
    REQUIRE(exporter->running());
  }
  CHECK(!std::filesystem::exists(scratch / "three.wav"));
  CHECK(!std::filesystem::exists(scratch / "three.wav.lina-partial"));
  CHECK(assertions.count() == 0);
}
