// SPDX-License-Identifier: GPL-3.0-or-later
//
// The file an export writes: every format read back by another reader, the
// dither, the same file twice, and a disk that fails at any step.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "lina/media/audio_export.hpp"
#include "media_support.hpp"
#include "support/faulty_file_system.hpp"
#include "support/folder_fixture.hpp"
#include "support/scratch.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

using namespace lina::media;
using namespace lina::media::testing;
using Catch::Approx;
using lina::format::testing::FaultMode;
using lina::format::testing::FaultyFileSystem;
using lina::format::testing::freshScratch;
using lina::format::testing::readText;
using lina::format::testing::writeText;
namespace format = lina::format;

namespace {

/// Writes `audio` in pieces of `piece` frames.
std::expected<ExportStatistics, format::Error>
write(format::FileSystem &files, const std::filesystem::path &target,
      const ExportFormat &as, const Audio &audio, std::size_t piece) {
  auto file = ExportFile::create(files, target, as);
  if (!file) {
    return std::unexpected(file.error());
  }
  const std::span<const float> left(audio.channels.at(0));
  const std::span<const float> right(audio.channels.at(1));
  for (std::size_t at = 0; at < audio.frames(); at += piece) {
    const std::size_t count = std::min(piece, audio.frames() - at);
    if (auto written =
            (*file)->write(left.subspan(at, count), right.subspan(at, count));
        !written) {
      return std::unexpected(written.error());
    }
  }
  return (*file)->finish();
}

ExportFormat wav(int bits, int rate = 48'000) {
  return {.type = ExportFileType::Wav, .bitDepth = bits, .sampleRate = rate};
}

std::string_view nameFor(const ExportFormat &as) {
  return as.type == ExportFileType::Wav ? "mix.wav" : "mix.flac";
}

ExportFormat flac(int bits, int rate = 48'000) {
  return {.type = ExportFileType::Flac, .bitDepth = bits, .sampleRate = rate};
}

/// A tone on the left, seeded noise on the right.
Audio signal(std::size_t frames, double rate = 48'000.0) {
  Audio audio = sine(rate, frames, 440.0, 0.7F);
  audio.channels.at(1) = noise(rate, frames, 7).channels.at(0);
  return audio;
}

} // namespace

TEST_CASE("media/export: every format reads back within its last step") {
  const auto folder = freshScratch("export-formats");
  format::PosixFileSystem files;
  const ExportFormat as =
      GENERATE(wav(16), wav(24, 44'100), flac(16, 44'100), flac(24, 96'000));
  const Audio audio = signal(20'000, as.sampleRate);
  const auto target = folder / nameFor(as);
  const auto result = write(files, target, as, audio, 512);
  REQUIRE(result.has_value());
  CHECK(result->frames == 20'000);
  CHECK(result->peak == Approx(0.7).margin(1e-4));
  CHECK(result->framesOver == 0);
  const Audio read = readAudio(target);
  CHECK(read.sampleRate == as.sampleRate);
  REQUIRE(read.channels.size() == 2);
  REQUIRE(read.frames() == 20'000);
  // Rounding is half a step, the noise less than one.
  const double step = std::ldexp(1.0, 1 - as.bitDepth);
  double worst = 0.0;
  for (std::size_t channel = 0; channel < 2; ++channel) {
    for (std::size_t frame = 0; frame < read.frames(); ++frame) {
      worst = std::max(
          worst,
          std::abs(static_cast<double>(read.channels.at(channel).at(frame)) -
                   static_cast<double>(audio.channels.at(channel).at(frame))));
    }
  }
  CHECK(worst <= (1.5 * step) + 1e-7);
  CHECK(worst > 0.5 * step);
  CHECK_FALSE(std::filesystem::exists(
      folder / (std::string(nameFor(as)) + ".lina-partial")));
}

TEST_CASE("media/export: floating point is stored as it is") {
  const auto folder = freshScratch("export-float");
  format::PosixFileSystem files;
  Audio audio = signal(3'000);
  audio.channels.at(0).at(10) = 1.75F;
  const auto result = write(files, folder / "a.wav", wav(32), audio, 1'000);
  REQUIRE(result.has_value());
  CHECK(result->peak == 1.75);
  CHECK(result->framesOver == 1);
  CHECK(readAudio(folder / "a.wav").channels == audio.channels);
}

TEST_CASE("media/export: the same audio gives the same file, however it is "
          "cut up") {
  const auto folder = freshScratch("export-twice");
  format::PosixFileSystem files;
  const ExportFormat as = GENERATE(wav(16), wav(24), wav(32), flac(16));
  const Audio audio = signal(9'999);
  REQUIRE(write(files, folder / "a", as, audio, 512).has_value());
  REQUIRE(write(files, folder / "b", as, audio, 700).has_value());
  CHECK(readText(folder / "a") == readText(folder / "b"));
}

TEST_CASE("media/export: dither keeps what rounding would lose") {
  // A tenth of a step above zero: rounding alone gives silence. Over many
  // frames the dithered samples have its mean, and stay within two steps.
  constexpr std::int64_t frames = 200'000;
  const auto level = static_cast<float>(std::ldexp(0.1, -15));
  double sum = 0.0;
  double power = 0.0;
  double between = 0.0;
  for (std::int64_t frame = 0; frame < frames; ++frame) {
    const auto left = ditheredSample(level, 16, frame, 0);
    const auto right = ditheredSample(level, 16, frame, 1);
    REQUIRE(std::abs(left) <= 1);
    sum += left;
    power += left * left;
    between += left * right;
  }
  CHECK(sum / frames == Approx(0.1).margin(0.01));
  // Triangular dither: the error has a quarter of a step squared of power
  // whatever the level is.
  CHECK((power / frames) - (0.2 * sum / frames) + 0.01 ==
        Approx(0.25).margin(0.01));
  // The channels' noise has nothing in common.
  CHECK(between / frames == Approx(0.01).margin(0.01));
}

TEST_CASE("media/export: samples beyond the range are held at its ends") {
  CHECK(ditheredSample(2.0F, 16, 5, 0) == 32'767);
  CHECK(ditheredSample(-2.0F, 16, 5, 0) == -32'768);
  CHECK(ditheredSample(9.0F, 24, 5, 1) == 8'388'607);
  CHECK(ditheredSample(std::numeric_limits<float>::infinity(), 16, 0, 0) ==
        32'767);
  CHECK(ditheredSample(std::numeric_limits<float>::quiet_NaN(), 16, 0, 0) == 0);
}

TEST_CASE("media/export: a file is replaced only by a complete one") {
  const auto folder = freshScratch("export-replace");
  format::PosixFileSystem files;
  writeText(folder / "a.wav", "old");
  writeText(folder / "a.wav.lina-partial", "left behind");
  const Audio audio = signal(1'000);
  {
    const auto file = ExportFile::create(files, folder / "a.wav", wav(16));
    REQUIRE(file.has_value());
    REQUIRE(
        (*file)->write(audio.channels.at(0), audio.channels.at(1)).has_value());
    CHECK(readText(folder / "a.wav") == "old");
    // Given up: as when an export is cancelled.
  }
  CHECK(readText(folder / "a.wav") == "old");
  CHECK_FALSE(std::filesystem::exists(folder / "a.wav.lina-partial"));
  REQUIRE(write(files, folder / "a.wav", wav(16), audio, 100).has_value());
  CHECK(readAudio(folder / "a.wav").frames() == 1'000);
}

TEST_CASE("media/export: what is not a file is never written over") {
  const auto folder = freshScratch("export-refuse");
  format::PosixFileSystem files;
  std::filesystem::create_directory(folder / "a.wav");
  CHECK_FALSE(ExportFile::create(files, folder / "a.wav", wav(16)));
  std::filesystem::create_directory(folder / "b.wav.lina-partial");
  CHECK_FALSE(ExportFile::create(files, folder / "b.wav", wav(16)));
  CHECK(std::filesystem::is_directory(folder / "b.wav.lina-partial"));
  CHECK_FALSE(ExportFile::create(files, folder / "none" / "c.wav", wav(16)));
  // JUCE's FLAC writer knows no such rate.
  CHECK_FALSE(ExportFile::create(files, folder / "d.flac", flac(16, 999'999)));
  CHECK_FALSE(std::filesystem::exists(folder / "d.flac.lina-partial"));
  CHECK_THROWS_AS(std::ignore =
                      ExportFile::create(files, folder / "e", flac(32)),
                  std::invalid_argument);
  CHECK_THROWS_AS(std::ignore = ExportFile::create(files, folder / "e", wav(8)),
                  std::invalid_argument);
  CHECK_THROWS_AS(std::ignore =
                      ExportFile::create(files, folder / "e", wav(16, 0)),
                  std::invalid_argument);
  auto file = ExportFile::create(files, folder / "f.wav", wav(16));
  REQUIRE(file.has_value());
  const std::vector<float> one(1);
  const std::vector<float> two(2);
  CHECK_THROWS_AS(std::ignore = (*file)->write(one, two),
                  std::invalid_argument);
}

TEST_CASE("media/export: a disk that fails at any step leaves the old file") {
  const auto folder = freshScratch("export-faults");
  const ExportFormat as = GENERATE(wav(24), flac(24));
  const auto target = folder / nameFor(as);
  const Audio audio = signal(60'000);
  FaultyFileSystem files(folder);
  std::size_t failures = 0;
  std::size_t step = 0;
  for (;; ++step) {
    writeText(target, "old");
    files.failAt(step, FaultMode::FailOnce);
    const auto result = write(files, target, as, audio, 4'096);
    if (!files.faultHit()) {
      REQUIRE(result.has_value());
      break;
    }
    if (result) {
      // A look at what is there, or the folder's flush at the end.
      CHECK(readAudio(target).frames() == audio.frames());
    } else {
      ++failures;
      CHECK(readText(target) == "old");
      CHECK_FALSE(result.error().message.empty());
    }
    CHECK_FALSE(std::filesystem::exists(
        folder / (std::string(nameFor(as)) + ".lina-partial")));
  }
  // Creating, several writes, the header, the flush and the rename.
  CHECK(failures >= 7);
}

TEST_CASE("media/export: what is left of an earlier export is cleared away "
          "or in the way") {
  const auto folder = freshScratch("export-left-over");
  FaultyFileSystem files(folder);
  writeText(folder / "a.wav.lina-partial", "half");
  // Two looks, then the removal.
  files.failAt(2, FaultMode::FailOnce);
  const auto refused = ExportFile::create(files, folder / "a.wav", wav(16));
  REQUIRE(files.faultHit());
  CHECK_FALSE(refused.has_value());
  CHECK(readText(folder / "a.wav.lina-partial") == "half");
  files.heal();
  CHECK(write(files, folder / "a.wav", wav(16), signal(100), 100).has_value());
}

TEST_CASE("media/export: after an error every further step fails with it") {
  const auto folder = freshScratch("export-goes-on");
  FaultyFileSystem files(folder);
  auto file = ExportFile::create(files, folder / "a.wav", wav(24));
  REQUIRE(file.has_value());
  files.failAt(0, FaultMode::FailOnce);
  const Audio audio = signal(60'000);
  const std::span<const float> left(audio.channels.at(0));
  const std::span<const float> right(audio.channels.at(1));
  const auto first = (*file)->write(left, right);
  REQUIRE(!first.has_value());
  const auto second = (*file)->write(left, right);
  REQUIRE(!second.has_value());
  CHECK(second.error().message == first.error().message);
  const auto end = (*file)->finish();
  REQUIRE(!end.has_value());
  CHECK(end.error().message == first.error().message);
  file->reset();
  CHECK(std::filesystem::is_empty(folder));
}
