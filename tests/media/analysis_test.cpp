// SPDX-License-Identifier: GPL-3.0-or-later
//
// Waveform overviews and tempo estimates, and the cache that keeps them.

#include <catch2/catch_test_macros.hpp>

#include "lina/media/analysis.hpp"
#include "media_support.hpp"
#include "support/faulty_file_system.hpp"
#include "support/scratch.hpp"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <numbers>
#include <random>
#include <string>
#include <utility>

using namespace lina::media;
using namespace lina::media::testing;
using lina::format::testing::FaultMode;
using lina::format::testing::FaultyFileSystem;
using lina::format::testing::freshScratch;
using lina::format::testing::writeText;

namespace {

// Clicks: a short burst of seeded noise on every beat, silence between.
Audio clickTrack(double beatsPerMinute, double seconds, double sampleRate) {
  const auto frames = static_cast<std::size_t>(seconds * sampleRate);
  Audio audio{.sampleRate = sampleRate, .channels = {}};
  audio.channels.assign(2, std::vector<float>(frames));
  // A fixed seed keeps the clicks the same on every run (CLAUDE.md,
  // "Testing").
  // NOLINTNEXTLINE(bugprone-random-generator-seed,cert-msc32-c,cert-msc51-cpp)
  std::mt19937 random(17);
  const double period = 60.0 / beatsPerMinute * sampleRate;
  for (std::size_t beat = 0;; ++beat) {
    const auto first =
        static_cast<std::size_t>(static_cast<double>(beat) * period);
    if (first >= frames) {
      break;
    }
    for (std::size_t frame = first;
         frame < std::min(frames, first + static_cast<std::size_t>(800));
         ++frame) {
      const auto decay = static_cast<float>(
          std::exp(-static_cast<double>(frame - first) / 150.0));
      const float value =
          decay * ((static_cast<float>(random() % 2001) / 1000.0F) - 1.0F);
      audio.channels.at(0).at(frame) = value * 0.8F;
      audio.channels.at(1).at(frame) = value * 0.8F;
    }
  }
  return audio;
}

} // namespace

TEST_CASE("an overview holds the lowest and highest sample of every stretch",
          "[media][analysis]") {
  const auto folder = freshScratch("media-overview");
  Audio audio{.sampleRate = 48'000.0, .channels = {}};
  audio.channels.assign(2, std::vector<float>(600));
  for (std::size_t frame = 0; frame < 600; ++frame) {
    // Exact in 16 bits: multiples of 1/32768.
    audio.channels.at(0).at(frame) =
        static_cast<float>(static_cast<int>(frame) - 300) / 32'768.0F;
    audio.channels.at(1).at(frame) = frame == 450 ? 0.5F : 0.0F;
  }
  writeWav(folder / "ramp.wav", audio, 16);
  const auto overview = computeOverview(folder / "ramp.wav", 256);
  REQUIRE(overview.has_value());
  CHECK(overview->framesPerPeak == 256);
  CHECK(overview->frames == 600);
  REQUIRE(overview->channels.size() == 2);
  // 600 frames: two whole stretches and the 88 frames left.
  const std::vector<Peak> left{
      {.low = -300.0F / 32'768.0F, .high = -45.0F / 32'768.0F},
      {.low = -44.0F / 32'768.0F, .high = 211.0F / 32'768.0F},
      {.low = 212.0F / 32'768.0F, .high = 299.0F / 32'768.0F},
  };
  CHECK(overview->channels.at(0) == left);
  const std::vector<Peak> right{
      {.low = 0.0F, .high = 0.0F},
      {.low = 0.0F, .high = 0.5F},
      {.low = 0.0F, .high = 0.0F},
  };
  CHECK(overview->channels.at(1) == right);

  // Its cached form reads back as the same overview.
  const std::string bytes = encodeOverview(*overview);
  CHECK(decodeOverview(bytes) == overview);
  // Anything else is not an overview.
  CHECK(!decodeOverview("").has_value());
  CHECK(!decodeOverview(bytes.substr(0, bytes.size() - 1)).has_value());
  CHECK(!decodeOverview(bytes + "x").has_value());
  std::string otherVersion = bytes;
  otherVersion.at(14) = '9';
  CHECK(!decodeOverview(otherVersion).has_value());
  CHECK(!decodeOverview(bytes.substr(0, 20)).has_value());

  // An empty overview round-trips as well.
  const Overview none;
  CHECK(decodeOverview(encodeOverview(none)) == none);

  // Not audio.
  writeText(folder / "notes.txt", std::string(10'000, 'x'));
  const auto refused = computeOverview(folder / "notes.txt");
  REQUIRE(!refused.has_value());
  CHECK(refused.error().problem == ImportProblem::Unsupported);
}

TEST_CASE("the tempo estimate finds a steady pulse, the same every time",
          "[media][analysis]") {
  const auto folder = freshScratch("media-tempo");
  for (const double tempo : {90.0, 120.0, 140.0}) {
    CAPTURE(tempo);
    const auto file =
        folder / ("clicks-" + std::to_string(static_cast<int>(tempo)) + ".wav");
    writeWav(file, clickTrack(tempo, 20.0, 44'100.0), 16);
    const auto estimate = estimateTempo(file);
    REQUIRE(estimate.has_value());
    REQUIRE(estimate->has_value());
    // Tolerance: one beat per minute (measured: within 0.3).
    CHECK(std::abs(estimate->value_or(0.0) - tempo) < 1.0);
    // Reproducible to the bit.
    const auto again = estimateTempo(file);
    REQUIRE(again.has_value());
    CHECK(*again == *estimate);
  }
  // Silence has no pulse.
  Audio quiet{.sampleRate = 44'100.0, .channels = {}};
  quiet.channels.assign(1, std::vector<float>(441'000, 0.0F));
  writeWav(folder / "quiet.wav", quiet, 16);
  const auto none = estimateTempo(folder / "quiet.wav");
  REQUIRE(none.has_value());
  CHECK(!none->has_value());

  const auto missing = estimateTempo(folder / "gone.wav");
  REQUIRE(!missing.has_value());
  CHECK(missing.error().problem == ImportProblem::NotFound);
}

TEST_CASE("a cached tempo reads back exactly", "[media][analysis]") {
  for (const double value : {120.0, 97.123456789012345, 1e-3}) {
    CAPTURE(value);
    CHECK(decodeTempo(encodeTempo(value)) ==
          std::optional<std::optional<double>>(value));
  }
  CHECK(decodeTempo(encodeTempo(std::nullopt)) ==
        std::optional<std::optional<double>>(std::optional<double>{}));
  for (const char *bad : {
           "",
           "lina-tempo 1\n",
           "lina-tempo 1\n120",
           "lina-tempo 1\n12x\n",
           "lina-tempo 1\n-5\n",
           "lina-tempo 2\n120\n",
           "lina-tempo 1\nnan\n",
       }) {
    CAPTURE(bad);
    CHECK(!decodeTempo(bad).has_value());
  }
}

TEST_CASE("the cache stores through a rename and reads what it stored",
          "[media][analysis]") {
  const auto root = freshScratch("media-cache");
  FaultyFileSystem files(root);
  const AnalysisCache cache(files, root / "cache");
  const std::string hash(64, 'c');
  CHECK(!cache.load(hash, "tempo").has_value());
  // The folder is made when missing.
  REQUIRE(cache.store(hash, "tempo", "abc").has_value());
  CHECK(cache.load(hash, "tempo") == std::optional<std::string>("abc"));
  CHECK(cache.path(hash, "tempo") == root / "cache" / (hash + ".tempo"));
  // A larger value replaces it whole.
  const std::string large(200'000, 'z');
  REQUIRE(cache.store(hash, "tempo", large).has_value());
  CHECK(cache.load(hash, "tempo") == std::optional<std::string>(large));

  // A store that fails at any step leaves the old value or none, never half
  // of one, and no temporary file.
  for (std::size_t operation = 0;; ++operation) {
    CAPTURE(operation);
    files.failAt(operation, FaultMode::FailOnce);
    const auto stored = cache.store(hash, "overview", "new value");
    const bool hit = files.faultHit();
    files.heal();
    if (!hit) {
      REQUIRE(stored.has_value());
      break;
    }
    const auto now = cache.load(hash, "overview");
    CHECK((!now.has_value() || now == std::optional<std::string>("new value")));
    CHECK(!std::filesystem::exists(root / "cache" / (hash + ".overview.tmp")));
    std::filesystem::remove(root / "cache" / (hash + ".overview"));
  }
  // A read that fails is no value.
  files.failAt(1, FaultMode::FailOnce);
  CHECK(!cache.load(hash, "tempo").has_value());
  files.heal();
}

TEST_CASE("cached data that is damaged in any field is not taken",
          "[media][analysis]") {
  Overview overview;
  overview.frames = 600;
  overview.channels.assign(
      1, std::vector<Peak>(3, Peak{.low = -1.0F, .high = 1.0F}));
  const std::string bytes = encodeOverview(overview);
  // Cut anywhere in the header.
  for (std::size_t length = 16; length < 40; ++length) {
    CAPTURE(length);
    CHECK(!decodeOverview(bytes.substr(0, length)).has_value());
  }
  // A header that says what cannot be: no frames to a peak, frames before
  // the start, more peaks than the frames make.
  const auto patched = [&bytes](std::size_t at, const auto value) {
    std::string copy = bytes;
    std::memcpy(&copy.at(at), &value, sizeof(value));
    return copy;
  };
  CHECK(!decodeOverview(patched(16, std::uint32_t{0})).has_value());
  CHECK(!decodeOverview(patched(20, std::int64_t{-1})).has_value());
  CHECK(!decodeOverview(patched(32, std::uint64_t{4})).has_value());
  // Peaks and overviews that differ in any part are not equal.
  CHECK(Peak{.low = 0.0F, .high = 1.0F} != Peak{.low = 0.5F, .high = 1.0F});
  CHECK(Peak{.low = 0.0F, .high = 1.0F} != Peak{.low = 0.0F, .high = 0.5F});
  Overview other = overview;
  other.framesPerPeak = 128;
  CHECK(other != overview);
  other = overview;
  other.frames = 601;
  CHECK(other != overview);
  other = overview;
  other.channels.front().back().high = 0.0F;
  CHECK(other != overview);
  // A tempo that is not a number, or not finite.
  for (const char *bad : {"lina-tempo 1\nabc\n", "lina-tempo 1\ninf\n"}) {
    CAPTURE(bad);
    CHECK(!decodeTempo(bad).has_value());
  }
}

TEST_CASE("material without a pulse is estimated safely and the same every "
          "time",
          "[media][analysis]") {
  // Drones and pads: a correlation with no peak, or one that keeps rising
  // to the end of the detector's window, which SoundTouch's own peak
  // picking reads one value past.
  const auto folder = freshScratch("media-tempo-drone");
  constexpr double rate = 44'100.0;
  constexpr std::size_t frames = std::size_t{20} * 44'100;
  // A tone at `hertz` whose level swells and falls once every `swell`
  // seconds (none when zero).
  const auto drone = [&](double hertz, double swell) {
    Audio audio{.sampleRate = rate, .channels = {}};
    audio.channels.assign(1, std::vector<float>(frames));
    for (std::size_t frame = 0; frame < frames; ++frame) {
      const double t = static_cast<double>(frame) / rate;
      const double level =
          swell > 0.0
              ? 0.5 - (0.45 * std::cos(2.0 * std::numbers::pi * t / swell))
              : 0.5;
      audio.channels.at(0).at(frame) = static_cast<float>(
          level * std::sin(2.0 * std::numbers::pi * hertz * t));
    }
    return audio;
  };
  int index = 0;
  for (const auto &[hertz, swell] : {
           std::pair{55.0, 0.0},
           std::pair{110.0, 1.4},
           std::pair{220.0, 1.6},
           std::pair{82.0, 2.5},
           std::pair{440.0, 6.0},
           std::pair{65.0, 12.0},
       }) {
    CAPTURE(hertz, swell);
    const auto file = folder / ("drone-" + std::to_string(index++) + ".wav");
    writeWav(file, drone(hertz, swell), 16);
    const auto estimate = estimateTempo(file);
    REQUIRE(estimate.has_value());
    // No pulse, or one inside the detector's range.
    CHECK(estimate->value_or(100.0) >= 45.0);
    CHECK(estimate->value_or(100.0) <= 190.0);
    const auto again = estimateTempo(file);
    REQUIRE(again.has_value());
    CHECK(*again == *estimate);
  }
}
