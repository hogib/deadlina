// SPDX-License-Identifier: GPL-3.0-or-later
//
// Importing audio files into a project folder: copied or converted, hashed,
// stored once, and failures returned as values.
//
// Fixtures in tests/audio-refs (docs/design/14-build-test-and-ci.md):
//   tone.flac       0.25 s of a 1 kHz tone at 48 kHz, 16 bit, `flac --best`.
//   tone-44k.mp3    0.25 s of a 1 kHz sine at 44.1 kHz, stereo, amplitude
//                   0.0884 (ffmpeg's 1/8, less 3 dB for its mono to
//                   stereo mix): made with ffmpeg 9.1 (`-f lavfi -i
//                   sine=frequency=1000:sample_rate=44100:duration=0.25 -ac 2
//                   -fflags +bitexact -c:a pcm_s16le`) and encoded with
//                   LAME 4.0 (`lame -b 128 --noreplaygain`).
//   tone-44k.ogg    the same WAV encoded by ffmpeg 9.1 with libvorbis
//                   (`-map_metadata -1 -fflags +bitexact -flags:a +bitexact
//                   -c:a libvorbis -q:a 4`).
// WAV and AIFF files are written by the tests themselves.

#include <catch2/catch_test_macros.hpp>

#include "lina/format/sha256.hpp"
#include "lina/media/import.hpp"
#include "media_support.hpp"
#include "resampling.hpp"
#include "support/folder_fixture.hpp"
#include "support/scratch.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace lina::media;
using namespace lina::media::testing;
using lina::format::testing::FaultMode;
using lina::format::testing::filesUnder;
using lina::format::testing::FolderFixture;
using lina::format::testing::readText;
using lina::format::testing::writeText;

namespace {

// A 16-bit WAV file of `channels` channels of silence, written by hand: the
// framework's writer reads past its table of channel kinds for more than it
// names.
void writeWideWav(const std::filesystem::path &file, std::uint32_t channels,
                  std::uint32_t sampleRate, std::uint32_t frames) {
  std::string bytes;
  const auto little = [&bytes](std::uint32_t value, int size) {
    for (int index = 0; index < size; ++index) {
      bytes.push_back(static_cast<char>(
          (value >> (8U * static_cast<unsigned>(index))) & 0xFFU));
    }
  };
  const std::uint32_t blockAlign = channels * 2;
  const std::uint32_t dataBytes = blockAlign * frames;
  bytes += "RIFF";
  little(36 + dataBytes, 4);
  bytes += "WAVEfmt ";
  little(16, 4);
  little(1, 2); // integer samples
  little(channels, 2);
  little(sampleRate, 4);
  little(sampleRate * blockAlign, 4);
  little(blockAlign, 2);
  little(16, 2);
  bytes += "data";
  little(dataBytes, 4);
  bytes.append(dataBytes, '\0');
  writeText(file, bytes);
}

std::filesystem::path refs() { return LINA_AUDIO_REFS_DIR; }

struct ImportFixture : FolderFixture {
  explicit ImportFixture(std::string_view name)
      : FolderFixture(name), sources(root.parent_path() / "sources") {
    std::filesystem::create_directories(sources);
  }

  std::expected<ImportedAudio, ImportFailure>
  import(const std::filesystem::path &source, std::uint32_t rate = 48'000) {
    return importAudio(folder, source, rate);
  }

  std::filesystem::path sources;
};

bool sameSamples(const Audio &a, const Audio &b) {
  return a.sampleRate == b.sampleRate && a.channels == b.channels;
}

// Every file under the folder that an interrupted import may leave behind.
std::vector<std::string> leftovers(const std::filesystem::path &root) {
  std::vector<std::string> found;
  for (const std::string &file : filesUnder(root)) {
    if (file.contains(".tmp")) {
      found.push_back(file);
    }
  }
  return found;
}

} // namespace

TEST_CASE("a WAV or AIFF file at the project's rate is copied as it is",
          "[media][import]") {
  ImportFixture fixture("media-import-copy");
  const Audio audio = noise(48'000.0, 12'000, 5);
  writeWav(fixture.sources / "kick.wav", audio, 24);
  writeAiff(fixture.sources / "snare.aiff", audio, 16);

  for (const char *name : {"kick.wav", "snare.aiff"}) {
    CAPTURE(name);
    const auto source = fixture.sources / name;
    const auto imported = fixture.import(source);
    REQUIRE(imported.has_value());
    CHECK(!imported->converted);
    CHECK(imported->frames == 12'000);
    CHECK(imported->channels == 2);
    CHECK(imported->sampleRate == 48'000);
    CHECK(imported->sourceSampleRate == 48'000);
    CHECK(imported->name == source.stem().string());
    CHECK(imported->media.path.starts_with("media/" + source.stem().string() +
                                           "-"));
    CHECK(std::filesystem::path(imported->media.path).extension() ==
          source.extension());
    const std::string original = readText(source);
    CHECK(readText(fixture.root / imported->media.path) == original);
    CHECK(imported->media.sizeBytes == original.size());
    CHECK(imported->media.contentHash == lina::format::sha256Hex(original));
  }
  CHECK(leftovers(fixture.root).empty());
}

TEST_CASE("a file at another rate is converted once, to the project's rate",
          "[media][import]") {
  ImportFixture fixture("media-import-convert");
  writeWav(fixture.sources / "tone.wav", sine(44'100.0, 44'100, 1'000.0, 0.5F),
           24);
  writeAiff(fixture.sources / "tone.aif", sine(96'000.0, 96'000, 1'000.0, 0.5F),
            24);

  for (const char *name : {"tone.wav", "tone.aif"}) {
    CAPTURE(name);
    const auto imported = fixture.import(fixture.sources / name);
    REQUIRE(imported.has_value());
    CHECK(imported->converted);
    CHECK(imported->sampleRate == 48'000);
    // One second, to the frame.
    CHECK(imported->frames == 48'000);
    CHECK(imported->media.path.ends_with(".wav"));
    const Audio stored = readAudio(fixture.root / imported->media.path);
    CHECK(stored.sampleRate == 48'000.0);
    REQUIRE(stored.frames() == 48'000);
    for (const auto &channel : stored.channels) {
      const SineFit fit = fitSine(channel, 4'800, 38'400, 48'000.0, 1'000.0);
      CHECK(std::abs(fit.amplitude - 0.5) < 1e-4);
      // Tolerance: the converted sine is clean to 100 dB below it
      // (measured: about -130 dB from 44.1 kHz, -118 dB from 96 kHz; the
      // 24-bit source itself is good for about -140 dB).
      CHECK(fit.residualDb < -100.0);
      // It starts where it started: no delay through the converter.
      // Tolerance: a hundredth of a frame.
      CHECK(std::abs(fit.delayFrames) < 0.01);
    }
  }
}

TEST_CASE("compressed files are decoded into a WAV file of the project's rate",
          "[media][import]") {
  ImportFixture fixture("media-import-compressed");
  SECTION("FLAC at the project's rate: the decoded samples, unchanged") {
    const auto imported = fixture.import(refs() / "tone.flac");
    REQUIRE(imported.has_value());
    CHECK(imported->converted);
    CHECK(imported->sourceSampleRate == 48'000);
    CHECK(imported->media.path.starts_with("media/tone-"));
    CHECK(imported->media.path.ends_with(".wav"));
    const Audio stored = readAudio(fixture.root / imported->media.path);
    CHECK(sameSamples(stored, readAudio(refs() / "tone.flac")));
    CHECK(static_cast<std::int64_t>(stored.frames()) == imported->frames);
  }
  SECTION("FLAC converted to another rate") {
    const auto imported = fixture.import(refs() / "tone.flac", 44'100);
    REQUIRE(imported.has_value());
    CHECK(imported->sampleRate == 44'100);
    CHECK(imported->frames == 11'025);
    const Audio stored = readAudio(fixture.root / imported->media.path);
    CHECK(stored.sampleRate == 44'100.0);
    const SineFit fit =
        fitSine(stored.channels.front(), 1'000, 9'000, 44'100.0, 1'000.0);
    // Tolerance: what 16 bits and the converter leave, below -80 dB.
    CHECK(fit.residualDb < -80.0);
  }
  for (const char *name : {"tone-44k.mp3", "tone-44k.ogg"}) {
    SECTION(std::string("lossy: ") + name) {
      const auto imported = fixture.import(refs() / name);
      REQUIRE(imported.has_value());
      CHECK(imported->converted);
      CHECK(imported->sourceSampleRate == 44'100);
      CHECK(imported->sampleRate == 48'000);
      CHECK(imported->channels == 2);
      const Audio stored = readAudio(fixture.root / imported->media.path);
      CHECK(stored.sampleRate == 48'000.0);
      CHECK(static_cast<std::int64_t>(stored.frames()) == imported->frames);
      // What the decoder says the file holds, at the new rate. MP3 also
      // holds the encoder's padding at both ends.
      CHECK(imported->frames >= 12'000);
      // A 1 kHz sine of amplitude 0.0884 in the middle. Tolerance: the
      // lossy codecs leave their noise well below the tone (measured: MP3
      // -72 dB, Vorbis -42 dB) and change its level a little (measured:
      // MP3 0.0840, Vorbis 0.0885).
      const SineFit fit =
          fitSine(stored.channels.front(), 4'000, 4'800, 48'000.0, 1'000.0);
      CAPTURE(fit.amplitude, fit.residualDb, fit.delayFrames);
      CHECK(std::abs(fit.amplitude - 0.0884) < 0.006);
      CHECK(fit.residualDb < -35.0);
    }
  }
  CHECK(leftovers(fixture.root).empty());
}

TEST_CASE("the same content is stored once, and conversion is repeatable",
          "[media][import]") {
  ImportFixture fixture("media-import-once");
  writeWav(fixture.sources / "a.wav", noise(48'000.0, 4'800, 9), 16);
  std::filesystem::copy_file(fixture.sources / "a.wav",
                             fixture.sources / "b.wav");
  const auto first = fixture.import(fixture.sources / "a.wav");
  const auto again = fixture.import(fixture.sources / "a.wav");
  const auto renamed = fixture.import(fixture.sources / "b.wav");
  REQUIRE(first.has_value());
  REQUIRE(again.has_value());
  REQUIRE(renamed.has_value());
  CHECK(again->media == first->media);
  CHECK(renamed->media == first->media);

  // A converted file twice: the converted bytes are the same, so it is found.
  const auto mp3 = fixture.import(refs() / "tone-44k.mp3");
  const auto mp3Again = fixture.import(refs() / "tone-44k.mp3");
  REQUIRE(mp3.has_value());
  REQUIRE(mp3Again.has_value());
  CHECK(mp3Again->media == mp3->media);
  CHECK(filesUnder(fixture.root / "media").size() == 2);

  // And in another project: the same bytes again.
  ImportFixture other("media-import-once-other");
  const auto elsewhere = other.import(refs() / "tone-44k.mp3");
  REQUIRE(elsewhere.has_value());
  CHECK(elsewhere->media.contentHash == mp3->media.contentHash);
}

TEST_CASE("tempo stated in a file is read from the original",
          "[media][import]") {
  ImportFixture fixture("media-import-tempo");
  const Audio audio = noise(48'000.0, 4'800, 2);
  struct Case {
    const char *name;
    std::map<std::string, std::string> metadata;
    std::optional<lina::model::FileTempo> expected;
  };
  const std::vector<Case> cases{
      Case{
          .name = "beats.wav",
          .metadata = {{"acid beats", "8"}, {"acid tempo", "97.5"}},
          .expected =
              lina::model::FileTempo{.beats = 8, .beatsPerMinute = 97.5},
      },
      Case{
          .name = "tempo.wav",
          .metadata =
              {
                  {"acid beats", "0"},
                  {"acid numerator", "4"},
                  {"acid denominator", "4"},
                  {"acid tempo", "128"},
              },
          .expected =
              lina::model::FileTempo{.beats = 0, .beatsPerMinute = 128.0},
      },
      Case{
          .name = "oneshot.wav",
          .metadata =
              {
                  {"acid one shot", "1"},
                  {"acid beats", "4"},
                  {"acid tempo", "120"},
              },
          .expected = std::nullopt,
      },
      Case{
          .name = "nothing.wav",
          .metadata = {{"acid beats", "0"}},
          .expected = std::nullopt,
      },
      Case{
          .name = "endless.wav",
          .metadata =
              {
                  {"acid beats", "0"},
                  {"acid numerator", "4"},
                  {"acid tempo", "1e39"},
              },
          .expected = std::nullopt,
      },
      // Beats count in the meter's denominator; the file tempo counts
      // quarter notes. Twelve eighths are six quarters.
      Case{
          .name = "eighths.wav",
          .metadata =
              {
                  {"acid beats", "12"},
                  {"acid numerator", "6"},
                  {"acid denominator", "8"},
                  {"acid tempo", "90"},
              },
          .expected =
              lina::model::FileTempo{.beats = 6, .beatsPerMinute = 90.0},
      },
      Case{
          .name = "halves.wav",
          .metadata =
              {
                  {"acid beats", "2"},
                  {"acid numerator", "2"},
                  {"acid denominator", "2"},
                  {"acid tempo", "100"},
              },
          .expected =
              lina::model::FileTempo{.beats = 4, .beatsPerMinute = 100.0},
      },
      // Three eighths are not a whole number of quarters: the count is not
      // taken, the tempo is.
      Case{
          .name = "three-eighths.wav",
          .metadata =
              {
                  {"acid beats", "3"},
                  {"acid numerator", "3"},
                  {"acid denominator", "8"},
                  {"acid tempo", "140"},
              },
          .expected =
              lina::model::FileTempo{.beats = 0, .beatsPerMinute = 140.0},
      },
      Case{.name = "plain.wav", .metadata = {}, .expected = std::nullopt},
  };
  for (const Case &testCase : cases) {
    CAPTURE(testCase.name);
    writeWav(fixture.sources / testCase.name, audio, 16, testCase.metadata);
    const auto imported = fixture.import(fixture.sources / testCase.name);
    REQUIRE(imported.has_value());
    CAPTURE(
        imported->fileTempo.has_value(),
        imported->fileTempo.value_or(lina::model::FileTempo{}).beats,
        imported->fileTempo.value_or(lina::model::FileTempo{}).beatsPerMinute);
    CHECK(imported->fileTempo == testCase.expected);
  }
  // Read before conversion: a file at another rate keeps its tempo.
  writeWav(fixture.sources / "slow.wav", noise(44'100.0, 4'410, 2), 16,
           {
               {"acid beats", "2"},
               {"acid tempo", "120"},
           });
  const auto converted = fixture.import(fixture.sources / "slow.wav");
  REQUIRE(converted.has_value());
  CHECK(converted->converted);
  CHECK(converted->fileTempo ==
        lina::model::FileTempo{.beats = 2, .beatsPerMinute = 120.0});

  // AIFF: Apple's "basc" chunk, added by hand after the sound data. Layout:
  // flags, beats, root note, key, signature, one-shot, 66 bytes reserved.
  writeAiff(fixture.sources / "loop.aiff", audio, 16);
  std::string bytes = readText(fixture.sources / "loop.aiff");
  std::string chunk = "basc";
  const auto bigEndian = [&chunk](std::uint32_t value, int size) {
    for (int index = size - 1; index >= 0; --index) {
      chunk.push_back(static_cast<char>(
          (value >> (8U * static_cast<unsigned>(index))) & 0xFFU));
    }
  };
  bigEndian(84, 4);
  bigEndian(1, 4);  // flags
  bigEndian(16, 4); // beats
  bigEndian(0, 2);
  bigEndian(0, 2);
  bigEndian(4, 2);
  bigEndian(4, 2);
  bigEndian(1, 2); // a loop, not a one-shot
  chunk.append(66, '\0');
  bytes += chunk;
  const auto formSize = static_cast<std::uint32_t>(bytes.size() - 8);
  for (int index = 0; index < 4; ++index) {
    bytes.at(4 + static_cast<std::size_t>(index)) = static_cast<char>(
        (formSize >> (8U * static_cast<unsigned>(3 - index))) & 0xFFU);
  }
  writeText(fixture.sources / "loop.aiff", bytes);
  const auto aiff = fixture.import(fixture.sources / "loop.aiff");
  REQUIRE(aiff.has_value());
  CHECK(aiff->fileTempo ==
        lina::model::FileTempo{.beats = 16, .beatsPerMinute = 0.0});
  // Twelve beats in 6/8: six quarters.
  {
    std::string eighths = bytes;
    const std::size_t at = bytes.size() - chunk.size() + 8;
    eighths.at(at + 4 + 3) = 12;     // beats
    eighths.at(at + 4 + 8 + 1) = 6;  // numerator
    eighths.at(at + 4 + 10 + 1) = 8; // denominator
    writeText(fixture.sources / "eighths.aiff", eighths);
    const auto read = fixture.import(fixture.sources / "eighths.aiff");
    REQUIRE(read.has_value());
    CHECK(read->fileTempo ==
          lina::model::FileTempo{.beats = 6, .beatsPerMinute = 0.0});
  }
  // The same chunk saying the file is a one-shot: no tempo.
  const std::size_t oneShot = bytes.size() - chunk.size() + 24;
  bytes.at(oneShot) = 0;
  bytes.at(oneShot + 1) = 2;
  writeText(fixture.sources / "hit.aiff", bytes);
  const auto hit = fixture.import(fixture.sources / "hit.aiff");
  REQUIRE(hit.has_value());
  CHECK(!hit->fileTempo.has_value());
}

TEST_CASE("files that cannot be imported are reported as such",
          "[media][import]") {
  ImportFixture fixture("media-import-refused");
  SECTION("missing") {
    const auto result = fixture.import(fixture.sources / "nowhere.wav");
    REQUIRE(!result.has_value());
    CHECK(result.error().problem == ImportProblem::NotFound);
  }
  SECTION("a folder") {
    const auto result = fixture.import(fixture.sources);
    REQUIRE(!result.has_value());
    CHECK(result.error().problem == ImportProblem::NotFound);
  }
  SECTION("not audio") {
    std::string text;
    for (int index = 0; index < 20'000; ++index) {
      text += "this is not a sound file ";
    }
    writeText(fixture.sources / "notes.wav", text);
    const auto result = fixture.import(fixture.sources / "notes.wav");
    REQUIRE(!result.has_value());
    CHECK(result.error().problem == ImportProblem::Unsupported);
    CHECK(result.error().message.find("notes.wav") != std::string::npos);
  }
  SECTION("no frames") {
    const Audio empty{.sampleRate = 48'000.0, .channels = {{}, {}}};
    writeWav(fixture.sources / "empty.wav", empty, 16);
    const auto result = fixture.import(fixture.sources / "empty.wav");
    REQUIRE(!result.has_value());
    CHECK(result.error().problem == ImportProblem::Empty);
  }
  SECTION("shorter than its header says") {
    writeWav(fixture.sources / "cut.wav", noise(48'000.0, 48'000, 4), 16);
    std::string bytes = readText(fixture.sources / "cut.wav");
    bytes.resize(bytes.size() / 2);
    writeText(fixture.sources / "cut.wav", bytes);
    const auto result = fixture.import(fixture.sources / "cut.wav");
    REQUIRE(!result.has_value());
    CHECK(result.error().problem == ImportProblem::Corrupt);
  }
  SECTION("shorter than its header says, at another rate") {
    // The same as at the project's rate: not padded with silence.
    writeWav(fixture.sources / "cut.wav", noise(44'100.0, 44'100, 4), 16);
    std::string bytes = readText(fixture.sources / "cut.wav");
    bytes.resize(bytes.size() / 2);
    writeText(fixture.sources / "cut.wav", bytes);
    const auto result = fixture.import(fixture.sources / "cut.wav");
    REQUIRE(!result.has_value());
    CHECK(result.error().problem == ImportProblem::Corrupt);
  }
  SECTION("more channels than conversion takes") {
    writeWideWav(fixture.sources / "wide.wav", 129, 44'100, 4'410);
    const auto result = fixture.import(fixture.sources / "wide.wav");
    REQUIRE(!result.has_value());
    CHECK(result.error().problem == ImportProblem::Unsupported);
    CHECK(result.error().message.find("129 channels") != std::string::npos);
    // At the project's rate it needs no conversion and is taken.
    writeWideWav(fixture.sources / "wide48.wav", 129, 48'000, 4'800);
    const auto taken = fixture.import(fixture.sources / "wide48.wav");
    REQUIRE(taken.has_value());
    CHECK(taken.value_or(ImportedAudio{}).channels == 129);
    std::filesystem::remove_all(fixture.root / "media");
    std::filesystem::create_directories(fixture.root / "media");
  }
  // Nothing was stored, and nothing was left behind.
  CHECK(filesUnder(fixture.root / "media").empty());
  CHECK(leftovers(fixture.root).empty());
}

TEST_CASE("a disk that fails at any step fails the import cleanly",
          "[media][import]") {
  // Every file operation of a copy and of a conversion is made to fail in
  // turn; each time the import says so and leaves nothing half-done.
  for (const bool converting : {false, true}) {
    CAPTURE(converting);
    std::size_t operation = 0;
    for (;; ++operation) {
      CAPTURE(operation);
      ImportFixture fixture(converting ? "media-import-disk-convert"
                                       : "media-import-disk-copy");
      writeWav(fixture.sources / "take.wav",
               noise(converting ? 44'100.0 : 48'000.0, 70'000, 6), 16);
      fixture.files.failAt(operation, FaultMode::FailOnce);
      const auto result = fixture.import(fixture.sources / "take.wav");
      if (!fixture.files.faultHit()) {
        // Past the last operation: the import went through untouched.
        REQUIRE(result.has_value());
        break;
      }
      // A failure in cleaning up after a successful import is no failure
      // of the import.
      if (result.has_value()) {
        continue;
      }
      CHECK(result.error().problem == ImportProblem::Disk);
      CHECK(!result.error().message.empty());
      fixture.files.heal();
      CHECK(leftovers(fixture.root).empty());
      // Nothing usable claims to be in media/: whatever is there is whole
      // and named by its content.
      for (const std::string &file : filesUnder(fixture.root / "media")) {
        CAPTURE(file);
        const std::string bytes = readText(fixture.root / "media" / file);
        CHECK(file.find(lina::format::sha256Hex(bytes).substr(0, 8)) !=
              std::string::npos);
      }
    }
    // Both paths take several operations.
    CHECK(operation > 3);
  }
}

TEST_CASE("what an import that was cut short left behind is cleared first",
          "[media][import]") {
  ImportFixture fixture("media-import-leftover");
  const auto stale = fixture.root / "cache" / "import.tmp";
  std::filesystem::create_directories(stale);
  writeText(stale / "samples.raw", "half of something");
  writeWav(fixture.sources / "take.wav", noise(44'100.0, 4'410, 3), 16);
  const auto result = fixture.import(fixture.sources / "take.wav");
  REQUIRE(result.has_value());
  CHECK(result->converted);
  CHECK(!std::filesystem::exists(stale));
}

TEST_CASE("files too large are refused before any is written, and files cut "
          "short are taken as they decode",
          "[media][import]") {
  ImportFixture fixture("media-import-limits");
  SECTION("too large: its converted copy would not fit in a WAV file") {
    // An 8 kHz file whose header promises 2^29 frames of stereo: 6 GiB as
    // 32-bit samples at 48 kHz. Only the header is there.
    writeWav(fixture.sources / "huge.wav", noise(8'000.0, 800, 3), 16);
    std::string bytes = readText(fixture.sources / "huge.wav");
    const auto size = bytes.find("data");
    REQUIRE(size != std::string::npos);
    const std::uint32_t claimed = std::uint32_t{1} << 31U;
    for (std::size_t index = 0; index < 4; ++index) {
      bytes.at(size + 4 + index) =
          static_cast<char>((claimed >> (8U * index)) & 0xFFU);
    }
    writeText(fixture.sources / "huge.wav", bytes);
    const auto result = fixture.import(fixture.sources / "huge.wav");
    REQUIRE(!result.has_value());
    CHECK(result.error().problem == ImportProblem::TooLarge);
  }
  SECTION("cut short: a FLAC file decodes to the length its header says") {
    // The decoder gives silence past where the file was cut; the file is
    // taken as it is.
    std::string bytes = readText(refs() / "tone.flac");
    bytes.resize(bytes.size() / 2);
    writeText(fixture.sources / "cut.flac", bytes);
    const auto result = fixture.import(fixture.sources / "cut.flac");
    REQUIRE(result.has_value());
    CHECK(result->frames == 12'000);
  }
  CHECK(leftovers(fixture.root).empty());
}

TEST_CASE("the converter refuses channels it cannot take", "[media][import]") {
  using lina::media::internal::Resampler;
  CHECK_THROWS_AS(Resampler(0, 1.5), std::logic_error);
  CHECK_THROWS_AS(Resampler(Resampler::mostChannels + 1, 1.5),
                  std::logic_error);
  CHECK_NOTHROW(Resampler(Resampler::mostChannels, 1.5));
  CHECK_NOTHROW(Resampler(1, 1.5));
}
