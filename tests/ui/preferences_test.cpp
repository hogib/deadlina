// SPDX-License-Identifier: GPL-3.0-or-later
//
// The application's preferences (lina/ui/preferences.hpp): the metronome and
// the count-in, one setting for all projects, kept between sessions in a
// file of their own and handed to the playback.
#include <catch2/catch_test_macros.hpp>

#include "lina/format/project_folder.hpp"
#include "lina/ui/preferences.hpp"
#include "lina/ui/shell.hpp"
#include "lina/ui/testing/fake_playback.hpp"
#include "lina/ui/testing/headless.hpp"

#include <QSettings>
#include <QSignalSpy>
#include <QString>

#include <filesystem>
#include <fstream>

using lina::ui::Preferences;
using lina::ui::Shell;
using lina::ui::testing::FakePlayback;

namespace {

QString nameOf(const std::filesystem::path &file) {
  return QString::fromStdString(file.string());
}

} // namespace

TEST_CASE("preferences start at their defaults and are kept between "
          "sessions",
          "[ui][preferences]") {
  const auto folder = lina::ui::testing::enterHeadless("ui-preferences-kept");
  const QString file = nameOf(folder / "preferences.ini");
  {
    Preferences preferences(file);
    CHECK(!preferences.metronome());
    CHECK(preferences.countInBars() == 0);
    preferences.setMetronome(true);
    CHECK(preferences.setCountInBars(2));
    // Only the lengths offered.
    CHECK(!preferences.setCountInBars(3));
    CHECK(preferences.countInBars() == 2);
  }
  const Preferences again(file);
  CHECK(again.metronome());
  CHECK(again.countInBars() == 2);
  // Without a file, for the session only.
  Preferences session;
  session.setMetronome(true);
  CHECK(session.metronome());
  CHECK(!std::filesystem::exists(folder / "session.ini"));
}

TEST_CASE("preferences a file holds that are not allowed are the defaults",
          "[ui][preferences]") {
  const auto folder =
      lina::ui::testing::enterHeadless("ui-preferences-not-allowed");
  const auto file = folder / "preferences.ini";
  std::ofstream(file) << "[transport]\nmetronome=true\ncountInBars=3\n";
  const Preferences read(nameOf(file));
  CHECK(read.metronome());
  CHECK(read.countInBars() == 0);
  std::ofstream(file) << "[transport]\ncountInBars=many\n";
  CHECK(Preferences(nameOf(file)).countInBars() == 0);
}

TEST_CASE("the shell hands the preferences kept to the playback, and keeps "
          "what the transport changes",
          "[ui][preferences]") {
  const auto folder = lina::ui::testing::enterHeadless("ui-preferences-shell");
  const QString file = nameOf(folder / "preferences.ini");
  {
    Preferences kept(file);
    kept.setMetronome(true);
    REQUIRE(kept.setCountInBars(4));
  }
  FakePlayback playback;
  lina::format::PosixFileSystem files;
  Shell shell(playback, files, "LINA test", file);
  CHECK(playback.metronome);
  CHECK(playback.countInBars == 4);
  auto *transport = shell.transport();
  CHECK(transport->metronome());
  CHECK(transport->countInBars() == 4);

  QSignalSpy const changed(transport,
                           &lina::ui::TransportController::preferencesChanged);
  transport->setMetronome(false);
  transport->setCountInBars(1);
  // The same again, and a length not offered: nothing.
  transport->setMetronome(false);
  transport->setCountInBars(1);
  transport->setCountInBars(5);
  CHECK(changed.count() == 2);
  CHECK(!playback.metronome);
  CHECK(playback.countInBars == 1);
  const Preferences after(file);
  CHECK(!after.metronome());
  CHECK(after.countInBars() == 1);
  // Never in the project or its view: the preferences file only.
  CHECK(std::filesystem::exists(folder / "preferences.ini"));
}
