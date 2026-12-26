// SPDX-License-Identifier: GPL-3.0-or-later
//
// Exporting, from the choices to the file, over a playback whose samples
// the test makes up. The export runs in the event loop as in the
// application; the clock is the test's own.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "lina/model/command.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/testing/fake_overviews.hpp"
#include "lina/ui/testing/fake_playback.hpp"
#include "lina/ui/testing/headless.hpp"
#include "lina/ui/testing/scripted_file_system.hpp"
#include "support/builders.hpp"

#include <QSignalSpy>
#include <QTimer>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace model = lina::model;
namespace ui = lina::ui;
using model::testing::beat;
using model::testing::beats;
using ui::ExportController;
using State = ExportController::State;
using namespace std::chrono_literals;

namespace {

std::string contentOf(const std::filesystem::path &file) {
  std::ifstream stream(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(stream),
          std::istreambuf_iterator<char>()};
}

/// A project of 120 beats a minute with a clip from beat 2 to 4 on one
/// track and one from 0 to 1 on another: two seconds to its end.
struct Rig {
  std::filesystem::path folder;
  lina::ui::testing::GuiApplication app;
  lina::ui::testing::FakePlayback playback;
  lina::ui::testing::ScriptedFileSystem files;
  ui::DocumentController document{playback, files, "LINA test"};
  ui::TransportController transport{document, playback};
  ui::AutomationController automation{document, transport, playback};
  /// Moves on by this much each time it is asked.
  std::chrono::nanoseconds tick{4ms};
  std::chrono::nanoseconds now{0};
  ExportController exporter{document, automation, playback, files,
                            [this] { return now += tick; }};

  explicit Rig(const std::string &name)
      : folder(lina::ui::testing::enterHeadless(name)) {
    addClip(beat(2), beats(2));
    addClip(beat(0), beats(1));
    playback.exportSample = [](std::int64_t frame) {
      return static_cast<float>(0.5 *
                                std::sin(static_cast<double>(frame) / 20.0));
    };
  }

  void run(const model::Command &command) {
    REQUIRE(document.perform("edit", command));
  }
  void addClip(model::TickPosition at, model::TickDuration length) {
    run(model::AddTrack{
        .kind = model::TrackKind::Midi,
        .name = "t",
        .index = document.project().tracks.size(),
    });
    run(model::AddClip{
        .container = document.project().tracks.back().id,
        .clip = model::testing::makeMidiClip(at, length),
    });
  }
  [[nodiscard]] static QUrl url(const std::filesystem::path &file) {
    return QUrl::fromLocalFile(QString::fromStdString(file.string()));
  }
  /// Runs the export to its end.
  void exportTo(const std::filesystem::path &file) {
    exporter.show();
    exporter.start(url(file));
    REQUIRE(
        lina::ui::testing::spinUntil([this] { return !exporter.running(); }));
  }
};

} // namespace

TEST_CASE("the stretch exported is the loop range, or all of it and a tail",
          "[ui][export]") {
  model::Project const project = model::makeEmptyProject();
  CHECK(ui::exportStretch(project, false, 5, 48'000).frames == 0);
  Rig rig("export-stretch");
  const auto whole =
      ui::exportStretch(rig.document.project(), false, 3, 48'000);
  CHECK(whole.from == beat(0));
  CHECK(whole.frames == 5 * 48'000);
  CHECK(ui::exportStretch(rig.document.project(), false, 0, 44'100).frames ==
        2 * 44'100);
  rig.run(model::SetProjectProperty{
      model::LoopRangeValue{
          {.enabled = false, .start = beat(1), .length = beats(3)},
      },
  });
  const auto loop = ui::exportStretch(rig.document.project(), true, 3, 48'000);
  CHECK(loop.from == beat(1));
  CHECK(loop.frames == 72'000);
}

TEST_CASE("the choices hold together", "[ui][export]") {
  Rig rig("export-choices");
  ExportController &exporter = rig.exporter;
  exporter.show();
  CHECK(exporter.state() == State::Settings);
  CHECK(exporter.ready());
  CHECK(exporter.bitDepth() == 24);
  CHECK(exporter.sampleRate() == 48'000);
  CHECK(exporter.summary() == "Length: 0:04.0");
  exporter.setBitDepth(32);
  CHECK(exporter.bitDepth() == 32);
  // FLAC has no floating point.
  exporter.setFlac(true);
  CHECK(exporter.bitDepths() == QList<int>{16, 24});
  CHECK(exporter.bitDepth() == 24);
  exporter.setBitDepth(32);
  exporter.setBitDepth(17);
  CHECK(exporter.bitDepth() == 24);
  exporter.setSampleRate(12'345);
  CHECK(exporter.sampleRate() == 48'000);
  exporter.setSampleRate(96'000);
  CHECK(exporter.sampleRate() == 96'000);
  exporter.setTailSeconds(-4);
  CHECK(exporter.tailSeconds() == 0);
  exporter.setTailSeconds(100'000);
  CHECK(exporter.tailSeconds() == ExportController::longestTail);
  exporter.setLoopRange(true);
  CHECK(exporter.summary() == "From 1.1.1 to 5.1.1, length: 0:08.0");
  // They stay for the next export.
  exporter.close();
  exporter.show();
  CHECK(exporter.flac());
  CHECK(exporter.loopRange());
}

TEST_CASE("an export writes the file in the event loop, piece by piece",
          "[ui][export]") {
  Rig rig("export-runs");
  const QSignalSpy progress(&rig.exporter, &ExportController::progressChanged);
  const auto target = rig.folder / "song.wav";
  rig.exportTo(target);
  CHECK(rig.exporter.state() == State::Done);
  CHECK(
      rig.exporter.message().contains(QString::fromStdString(target.string())));
  CHECK(rig.exporter.message().contains("-6.0 dBFS"));
  CHECK_FALSE(rig.exporter.message().contains("distorted"));
  REQUIRE(rig.playback.exports.size() == 1);
  CHECK(rig.playback.exports.front().frames == 192'000);
  CHECK(rig.playback.exports.front().sampleRate == 48'000);
  CHECK_FALSE(rig.playback.exports.front().running);
  // 375 blocks; the clock moves by 4 ms a look, so a slice has three.
  CHECK(progress.count() == 125 + 1);
  CHECK(std::filesystem::file_size(target) > 192'000 * 6);
  CHECK_FALSE(std::filesystem::exists(rig.folder / "song.wav.lina-partial"));

  // Again, slower: the same file.
  const std::string first = contentOf(target);
  rig.exporter.close();
  rig.tick = 50ms;
  rig.exportTo(target);
  CHECK(contentOf(target) == first);
}

TEST_CASE("a mix that is too loud is told", "[ui][export]") {
  Rig rig("export-loud");
  rig.playback.exportSample = [](std::int64_t) { return 2.0F; };
  rig.exportTo(rig.folder / "loud.wav");
  CHECK(rig.exporter.message().contains("6.0 dBFS"));
  CHECK(rig.exporter.message().contains("distorted"));
  rig.exporter.close();
  rig.exporter.setBitDepth(32);
  rig.exportTo(rig.folder / "loud.wav");
  CHECK_FALSE(rig.exporter.message().contains("distorted"));
}

TEST_CASE("a cancelled export leaves nothing and gives the engine back",
          "[ui][export]") {
  Rig rig("export-cancel");
  const auto target = rig.folder / "song.wav";
  std::ofstream(target) << "old";
  rig.exporter.show();
  rig.exporter.start(Rig::url(target));
  REQUIRE(lina::ui::testing::spinUntil(
      [&rig] { return rig.exporter.progress() > 0.1; }));
  CHECK(rig.exporter.state() == State::Rendering);
  CHECK(rig.exporter.progress() < 1.0);
  CHECK(std::filesystem::exists(rig.folder / "song.wav.lina-partial"));
  // A second start, or a choice of file, does nothing meanwhile.
  rig.exporter.start(Rig::url(rig.folder / "other.wav"));
  rig.exporter.chooseFile();
  CHECK(rig.playback.exports.size() == 1);
  rig.exporter.cancel();
  CHECK(rig.exporter.state() == State::Settings);
  CHECK_FALSE(rig.playback.exports.front().running);
  CHECK(contentOf(target) == "old");
  CHECK_FALSE(std::filesystem::exists(rig.folder / "song.wav.lina-partial"));
}

TEST_CASE("an edit during an export ends it", "[ui][export]") {
  Rig rig("export-edit");
  rig.exporter.show();
  rig.exporter.start(Rig::url(rig.folder / "song.wav"));
  REQUIRE(rig.exporter.state() == State::Rendering);
  rig.addClip(beat(8), beats(1));
  CHECK(rig.exporter.state() == State::Failed);
  CHECK(rig.exporter.message().contains("changed"));
  CHECK_FALSE(std::filesystem::exists(rig.folder / "song.wav"));
  CHECK_FALSE(std::filesystem::exists(rig.folder / "song.wav.lina-partial"));
  // The dialog stays, for another try.
  rig.exportTo(rig.folder / "song.wav");
  CHECK(rig.exporter.state() == State::Done);
}

TEST_CASE("what the disk refuses is told and leaves nothing", "[ui][export]") {
  Rig rig("export-disk");
  rig.files.failRenamingTo("song.wav");
  rig.exportTo(rig.folder / "song.wav");
  CHECK(rig.exporter.state() == State::Failed);
  CHECK_FALSE(rig.exporter.message().isEmpty());
  CHECK_FALSE(std::filesystem::exists(rig.folder / "song.wav"));
  CHECK_FALSE(std::filesystem::exists(rig.folder / "song.wav.lina-partial"));
  rig.files.fillDisk();
  rig.exportTo(rig.folder / "other.wav");
  CHECK(rig.exporter.state() == State::Failed);
  // Nothing was rendered for it.
  CHECK(rig.playback.exports.size() == 1);
}

TEST_CASE("a render that fails is told", "[ui][export]") {
  Rig rig("export-throws");
  rig.playback.exportSample = [](std::int64_t frame) -> float {
    if (frame > 1'000) {
      throw std::runtime_error("out of order");
    }
    return 0.0F;
  };
  rig.exportTo(rig.folder / "song.wav");
  CHECK(rig.exporter.state() == State::Failed);
  CHECK(rig.exporter.message() == "out of order");
  CHECK_FALSE(rig.playback.exports.front().running);
}

TEST_CASE("the file proposed is named after the project and the format",
          "[ui][export]") {
  Rig rig("export-name");
  QUrl proposed;
  QObject::connect(&rig.exporter, &ExportController::fileWanted, &rig.exporter,
                   [&proposed](const QUrl &file) { proposed = file; });
  rig.exporter.chooseFile();
  CHECK(proposed.isEmpty());
  rig.exporter.show();
  rig.exporter.setFlac(true);
  rig.exporter.chooseFile();
  CHECK(proposed.fileName() == rig.document.title() + ".flac");
  // A name without the ending gets it, and the folder is remembered.
  rig.exportTo(rig.folder / "take");
  CHECK(rig.exporter.state() == State::Done);
  CHECK(std::filesystem::exists(rig.folder / "take.flac"));
  rig.exporter.close();
  rig.exporter.show();
  rig.exporter.chooseFile();
  CHECK(proposed.toLocalFile().startsWith(
      QString::fromStdString(rig.folder.string())));
  // One that this would replace without having asked is refused.
  rig.exportTo(rig.folder / "take");
  CHECK(rig.exporter.state() == State::Failed);
  CHECK(rig.exporter.message().contains("take.flac"));
  rig.exporter.start(QUrl("https://example.org/a.flac"));
  CHECK(rig.exporter.state() == State::Failed);
}

TEST_CASE("an export says what will sound different", "[ui][export]") {
  Rig rig("export-warning");
  rig.exporter.show();
  CHECK(rig.exporter.warning().isEmpty());
  const model::TrackId track = rig.document.project().tracks.front().id;
  model::Envelope envelope;
  envelope.target = model::MixerTarget{model::MixerParameter::Volume};
  envelope.points = {{.time = beat(0), .value = -6.0}};
  rig.run(model::AddEnvelope{.track = track, .envelope = envelope});
  rig.automation.takeOver(track, envelope.target);
  rig.playback.problems.push_back({});
  CHECK(rig.exporter.warning().contains("automation"));
  CHECK(rig.exporter.warning().contains("Devices"));
}

TEST_CASE("without a clip there is nothing to export but the loop range",
          "[ui][export]") {
  Rig rig("export-empty");
  while (rig.document.canUndo()) {
    rig.document.undo();
  }
  rig.exporter.show();
  CHECK_FALSE(rig.exporter.ready());
  CHECK(rig.exporter.summary().contains("no clip"));
  rig.exporter.start(Rig::url(rig.folder / "a.wav"));
  CHECK(rig.exporter.state() == State::Settings);
  QSignalSpy const wanted(&rig.exporter, &ExportController::fileWanted);
  rig.exporter.chooseFile();
  CHECK(wanted.count() == 0);
  rig.exporter.setLoopRange(true);
  CHECK(rig.exporter.ready());
}

TEST_CASE("the shell's commands wait while the export dialog is open",
          "[ui][export]") {
  const auto folder = lina::ui::testing::enterHeadless("export-shell");
  const lina::ui::testing::GuiApplication app;
  lina::ui::testing::FakePlayback playback;
  lina::format::PosixFileSystem files;
  lina::ui::testing::FakeOverviews overviews;
  ui::Shell shell{playback, files, "LINA test", {}, &overviews};
  const QSignalSpy quit(shell.document(),
                        &ui::DocumentController::quitApproved);
  CHECK(shell.run("project.export"));
  CHECK(shell.exporter()->isOpen());
  CHECK_FALSE(shell.run("track.addMidi"));
  shell.exporter()->close();
  CHECK(shell.run("track.addMidi"));
  shell.document()->undo();

  // Closing the window asks nothing when nothing would be lost.
  shell.requestClose();
  CHECK(quit.count() == 1);

  // During an export it asks first.
  shell.exporter()->show();
  shell.exporter()->setLoopRange(true);
  shell.exporter()->start(Rig::url(folder / "a.wav"));
  REQUIRE(shell.exporter()->running());
  shell.requestClose();
  shell.requestClose();
  REQUIRE(shell.document()->prompt()->active());
  shell.document()->prompt()->answer(0);
  CHECK(quit.count() == 1);
  CHECK(shell.exporter()->running());
  shell.requestClose();
  shell.document()->prompt()->answer(1);
  CHECK_FALSE(shell.exporter()->isOpen());
  CHECK(quit.count() == 2);
  CHECK_FALSE(std::filesystem::exists(folder / "a.wav"));
}

TEST_CASE("choosing what is chosen already changes nothing", "[ui][export]") {
  Rig rig("export-same");
  ExportController &exporter = rig.exporter;
  const QSignalSpy settings(&exporter, &ExportController::settingsChanged);
  exporter.setLoopRange(false);
  exporter.setTailSeconds(2);
  exporter.setFlac(false);
  exporter.setBitDepth(24);
  exporter.setSampleRate(48'000);
  CHECK(settings.count() == 0);
  // Nothing runs, so there is nothing to cancel or to close.
  exporter.cancel();
  exporter.close();
  // With the dialog closed nothing is started either.
  exporter.start(Rig::url(rig.folder / "a.wav"));
  CHECK(exporter.state() == State::Closed);
  // A track without clips has no say in where the end is.
  exporter.show();
  const QString before = exporter.summary();
  rig.run(model::AddTrack{
      .kind = model::TrackKind::Audio,
      .name = "empty",
      .index = 0,
  });
  CHECK(exporter.summary() == before);
}

TEST_CASE("what stops an export early is told, and the next one works",
          "[ui][export]") {
  Rig rig("export-refused");
  const QSignalSpy states(&rig.exporter, &ExportController::stateChanged);
  rig.exporter.show();
  rig.exporter.start(QUrl("https://example.org/a.wav"));
  const auto told = states.count();
  // The same failure again is no news.
  rig.exporter.start(QUrl("https://example.org/a.wav"));
  CHECK(states.count() == told);

  rig.playback.exportRefusal = "the engine is busy";
  rig.exportTo(rig.folder / "a.wav");
  CHECK(rig.exporter.state() == State::Failed);
  CHECK(rig.exporter.message() == "the engine is busy");
  CHECK_FALSE(std::filesystem::exists(rig.folder / "a.wav.lina-partial"));
  rig.playback.exportRefusal.reset();

  // The disk fills up while it is written.
  rig.exporter.start(Rig::url(rig.folder / "a.wav"));
  REQUIRE(rig.exporter.running());
  rig.files.failWriting();
  REQUIRE(
      lina::ui::testing::spinUntil([&rig] { return !rig.exporter.running(); }));
  CHECK(rig.exporter.state() == State::Failed);
  CHECK(rig.exporter.message().contains("no space left"));
  CHECK(rig.exporter.progress() < 1.0);
  CHECK_FALSE(std::filesystem::exists(rig.folder / "a.wav.lina-partial"));
}

TEST_CASE("closing while the file is made safe waits for nothing, and says "
          "how it went",
          "[ui][export]") {
  Rig rig("export-finishing");
  const bool full = GENERATE(true, false);
  rig.exporter.show();
  rig.exporter.start(Rig::url(rig.folder / "a.wav"));
  if (full) {
    rig.files.failRenamingTo("a.wav");
  }
  REQUIRE(lina::ui::testing::spinUntil(
      [&rig] { return rig.exporter.state() == State::Finishing; }));
  // It can no longer be cancelled.
  rig.exporter.cancel();
  CHECK(rig.exporter.state() == State::Finishing);
  rig.exporter.close();
  CHECK(rig.exporter.state() == State::Closed);
  // Opened again before it is done, the dialog shows it.
  rig.exporter.show();
  CHECK(rig.exporter.state() == State::Finishing);
  rig.exporter.close();
  REQUIRE(lina::ui::testing::spinUntil(
      [&rig] { return !rig.document.notice().isEmpty(); }));
  CHECK(rig.document.noticeIsError() == full);
  CHECK(rig.document.notice().contains(full ? "refused" : "Exported to"));
  CHECK(rig.exporter.state() == State::Closed);
  CHECK(std::filesystem::exists(rig.folder / "a.wav") != full);
  CHECK_FALSE(std::filesystem::exists(rig.folder / "a.wav.lina-partial"));
  rig.exporter.show();
  CHECK(rig.exporter.state() == State::Settings);
}

TEST_CASE("an export on a slow disk is not done before its file is safe",
          "[ui][export]") {
  Rig rig("export-slow-disk");
  const auto file = rig.folder / "a.wav";
  auto held = rig.files.holdSyncing();
  rig.exporter.show();
  rig.exporter.start(Rig::url(file));
  REQUIRE(lina::ui::testing::spinUntil(
      [&rig] { return rig.exporter.state() == State::Finishing; }));
  // Longer than the controller takes to look whether it is.
  bool looked = false;
  QTimer::singleShot(100ms, [&looked] { looked = true; });
  REQUIRE(lina::ui::testing::spinUntil([&looked] { return looked; }));
  CHECK(rig.exporter.state() == State::Finishing);
  CHECK_FALSE(std::filesystem::exists(file));
  held.reset();
  REQUIRE(lina::ui::testing::spinUntil(
      [&rig] { return rig.exporter.state() == State::Done; }));
  CHECK(std::filesystem::exists(file));
}

TEST_CASE("a file that is being made safe is finished though the application "
          "ends",
          "[ui][export]") {
  std::filesystem::path file;
  {
    Rig rig("export-quitting");
    file = rig.folder / "a.wav";
    rig.exporter.show();
    rig.exporter.start(Rig::url(file));
    REQUIRE(lina::ui::testing::spinUntil(
        [&rig] { return rig.exporter.state() == State::Finishing; }));
    rig.exporter.close();
  }
  CHECK(std::filesystem::exists(file));
}

TEST_CASE("an export never goes over what the project uses", "[ui][export]") {
  Rig rig("export-own-files");
  const auto media = rig.folder / "samples";
  std::filesystem::create_directories(media);
  const auto write = [](const std::filesystem::path &file) {
    std::ofstream(file) << "precious";
  };
  write(media / "loop.wav");
  std::filesystem::create_symlink(media / "loop.wav", rig.folder / "soft.wav");
  std::filesystem::create_hard_link(media / "loop.wav",
                                    rig.folder / "hard.wav");
  std::filesystem::create_directory_symlink(media, rig.folder / "way");
  rig.run(model::AddMedia{
      model::testing::makeMedia((media / "loop.wav").string()),
  });
  const auto refused = [&rig](const std::filesystem::path &target) {
    CAPTURE(target.string());
    rig.exporter.show();
    rig.exporter.start(Rig::url(target));
    CHECK(rig.exporter.state() == State::Failed);
    CHECK(rig.exporter.message().contains("belongs to this project"));
    rig.exporter.close();
  };
  refused(media / "loop.wav");
  refused(media / ".." / "samples" / "loop.wav");
  refused(rig.folder / "soft.wav");
  refused(rig.folder / "hard.wav");
  refused(rig.folder / "way" / "loop.wav");
  std::ifstream kept(media / "loop.wav");
  std::string text;
  kept >> text;
  CHECK(text == "precious");

  // A file that is missing is still the project's.
  std::filesystem::remove(media / "loop.wav");
  refused(rig.folder / "way" / "loop.wav");

  // Nor among the project folder's own files, there or not yet.
  const auto song = rig.folder / "Song";
  REQUIRE(rig.document.saveAsFolder(song));
  for (const char *own : {"media", "state", "backup", "recovery", "cache"}) {
    refused(song / own / "new.wav");
  }
  std::filesystem::create_directory_symlink(song / "media", rig.folder / "in");
  refused(rig.folder / "in" / "new.wav");
  const lina::format::ProjectFolder folder(rig.files, song);
  int links = 0;
  for (const auto &own :
       {folder.documentPath(), folder.viewPath(), folder.lockPath()}) {
    const auto link = rig.folder / ("own" + std::to_string(++links) + ".wav");
    REQUIRE(std::filesystem::exists(own));
    std::filesystem::create_symlink(own, link);
    refused(link);
  }

  // A file of the media folder is the project's under any name.
  write(song / "media" / "kick.wav");
  std::filesystem::create_hard_link(song / "media" / "kick.wav",
                                    rig.folder / "twin.wav");
  rig.run(model::AddMedia{model::testing::makeMedia("media/kick.wav")});
  refused(rig.folder / "twin.wav");

  // Beside them it may, and next to the media.
  for (const auto &target : {song / "mix.wav", media / "mix.wav"}) {
    rig.exportTo(target);
    CHECK(rig.exporter.state() == State::Done);
    rig.exporter.close();
  }
}
