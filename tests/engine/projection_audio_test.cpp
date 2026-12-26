// SPDX-License-Identifier: GPL-3.0-or-later
//
// Audio clips of a document played through the projection and LINA's audio
// player: the samples of the file, at the frames the document puts them on,
// with a short fade at every edge. Clips here play at the speed of their
// file; following the tempo is projection_player_test.cpp's.

#include <catch2/catch_test_macros.hpp>

#include "audio_checks.hpp"
#include "lina/engine/internal/tracktion_access.hpp"
#include "projection_fixture.hpp"
#include "reference_signal.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <span>
#include <string>
#include <vector>

using namespace lina::engine;
using namespace lina::engine::testing;
using namespace lina::model;
using lina::model::testing::beat;
using lina::model::testing::beats;
using lina::model::testing::makeAudioClip;
using lina::model::testing::makeMedia;

namespace {

/// 2 ms at 48 kHz.
constexpr std::int64_t fade = 96;

/// A fixture with one audio track and a 48 kHz file of two seconds.
struct AudioFixture : ProjectionFixture {
  explicit AudioFixture(std::string_view name, std::size_t channels = 2)
      : ProjectionFixture(name), file(noise(channels, 96'000, 48'000.0, 3)) {
    writeWav(scratch / "media" / "noise.wav", file);
    media = add<ObjectKind::Media>(AddMedia{makeMedia("media/noise.wav")});
    track = addTrack(TrackKind::Audio);
  }

  AudioBuffer file;
  MediaId media;
  TrackId track;
};

} // namespace

TEST_CASE("an audio clip plays the samples of its file on the frames of the "
          "document, without waiting for anything",
          "[projection][audio]") {
  AudioFixture fixture("projection-audio-exact");
  // One beat into the arrangement, for two beats: frames 24000 to 72000.
  fixture.addClip(fixture.track,
                  makeAudioClip(fixture.media, beat(1), beats(2)));
  // The file is mapped into memory by the time the change set has been
  // applied; the first block can play it.
  const auto &projection =
      internal::TracktionAccess::projection(fixture.engine);
  REQUIRE(projection.files().size() == 1);
  CHECK(std::filesystem::path(projection.files().begin()->first) ==
        fixture.scratch / "media" / "noise.wav");
  CHECK(projection.files().begin()->second.playable());
  CHECK(fixture.engine.mediaProblems().empty());

  const std::int64_t frameCount = 96'000;
  std::vector<AudioBuffer> runs;
  for (const int blockSize : {512, 7, 4'096}) {
    CAPTURE(blockSize);
    runs.push_back(fixture.playFromStart(48'000.0, frameCount, blockSize));
    for (std::size_t channel = 0; channel < 2; ++channel) {
      CAPTURE(channel);
      const auto &played = runs.back().channels.at(channel);
      const auto &file = fixture.file.channels.at(channel);
      CHECK(silent(played, 0, 24'000));
      // Tolerance: none. The file's samples come out bit for bit, faded in
      // and out over 2 ms at the clip's edges.
      CHECK(playsFaded(played, 24'000, file, 0, 48'000, fade));
      CHECK(playsFile(played, 24'000 + fade, file, fade, 48'000 - (2 * fade)));
      CHECK(silent(played, 72'000, frameCount));
    }
    // The same samples whatever the block size.
    CHECK(identical(runs.back(), runs.front()));
  }
  // A render is the same thing.
  const auto rendered = fixture.engine.renderOffline({
      .format = {.sampleRate = 48'000.0, .blockSize = 512},
      .startFrame = 0,
      .frameCount = frameCount,
  });
  CHECK(identical(rendered, runs.front()));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("playback that starts inside a clip fades it in there",
          "[projection][audio]") {
  AudioFixture fixture("projection-audio-inside");
  fixture.addClip(fixture.track,
                  makeAudioClip(fixture.media, beat(0), beats(2)));
  fixture.engine.openManualDevice({.sampleRate = 48'000.0, .blockSize = 300});
  fixture.engine.play(10'000);
  const auto audio = fixture.engine.process(40'000);
  for (std::size_t channel = 0; channel < 2; ++channel) {
    CHECK(playsFaded(audio.channels.at(channel), 0,
                     fixture.file.channels.at(channel), 10'000, 38'000, fade));
    CHECK(silent(audio.channels.at(channel), 38'000, 40'000));
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a mono file plays equally on both sides", "[projection][audio]") {
  AudioFixture fixture("projection-audio-mono", 1);
  fixture.addClip(fixture.track,
                  makeAudioClip(fixture.media, beat(0), beats(1)));
  const auto audio = fixture.playFromStart(48'000.0, 30'000);
  const auto &file = fixture.file.channels.at(0);
  CHECK(playsFaded(audio.channels.at(0), 0, file, 0, 24'000, fade));
  CHECK(playsFaded(audio.channels.at(1), 0, file, 0, 24'000, fade));
  CHECK(silent(audio.channels.at(0), 24'000, 30'000));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("an audio clip starts at its content start and is silent past its "
          "region",
          "[projection][audio]") {
  AudioFixture fixture("projection-audio-region");
  Clip clip = makeAudioClip(fixture.media, beat(1), beats(4));
  // Half a beat into the content: sample 12000 of the file. The region ends
  // at sample 60000, two beats later, and the clip fades out there.
  clip.extent.contentStart = TickPosition{ticksPerQuarter / 2};
  std::get<AudioContent>(clip.content).region = {.start = 0, .end = 60'000};
  fixture.addClip(fixture.track, clip);
  const auto audio = fixture.playFromStart(48'000.0, 120'000);
  const auto &played = audio.channels.at(0);
  const auto &file = fixture.file.channels.at(0);
  CHECK(silent(played, 0, 24'000));
  CHECK(playsFaded(played, 24'000, file, 12'000, 48'000, fade));
  CHECK(silent(played, 72'000, 120'000));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("an audio clip is placed on the nearest frame at an awkward tempo",
          "[projection][audio]") {
  AudioFixture fixture("projection-audio-awkward");
  // 133.33 beats per minute at 48 kHz: beat 3 is frame 64801.6 and beat 5
  // is frame 108002.7.
  fixture.setTempo(13'333);
  Clip clip = makeAudioClip(fixture.media, beat(3), beats(2));
  std::get<AudioContent>(clip.content).followTempo = false;
  fixture.addClip(fixture.track, clip);
  for (const int blockSize : {512, 7}) {
    CAPTURE(blockSize);
    const auto audio = fixture.playFromStart(48'000.0, 120'000, blockSize);
    const auto &played = audio.channels.at(1);
    CHECK(silent(played, 0, 64'802));
    // The file runs at its own speed, whatever the tempo.
    CHECK(playsFaded(played, 64'802, fixture.file.channels.at(1), 0,
                     108'003 - 64'802, fade));
    CHECK(silent(played, 108'003, 120'000));
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("the gain of an audio clip is what is heard", "[projection][audio]") {
  AudioFixture fixture("projection-audio-gain");
  const ClipId clip = fixture.addClip(
      fixture.track, makeAudioClip(fixture.media, beat(0), beats(1)));
  const auto &file = fixture.file.channels.at(0);
  for (const double db : {-6.0, 12.0, 24.0, -40.5}) {
    CAPTURE(db);
    fixture.set(clip, GainValue{db});
    const auto audio = fixture.playFromStart(48'000.0, 24'000);
    const double gain = std::pow(10.0, db / 20.0);
    float worst = 0.0F;
    for (std::size_t frame = fade; frame < 24'000 - fade; ++frame) {
      worst =
          std::max(worst, std::abs(audio.channels.at(0).at(frame) -
                                   static_cast<float>(gain * file.at(frame))));
    }
    // Tolerance: 1e-6 of the gain, which is applied in single precision.
    CHECK(worst <= static_cast<float>(gain * 1e-6));
  }
  // At the bottom of the range the clip is silent.
  fixture.set(clip, GainValue{silenceDb});
  const auto audio = fixture.playFromStart(48'000.0, 24'000);
  CHECK(silent(audio.channels.at(0), 0, 24'000));
  CHECK(silent(audio.channels.at(1), 0, 24'000));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a looped audio clip repeats the stretch of file its loop names",
          "[projection][audio]") {
  AudioFixture fixture("projection-audio-loop");
  const auto &file = fixture.file.channels.at(0);
  // Noise does not run on from the loop's end into its start, so each
  // repetition begins with a 4 ms crossfade from what follows the loop end
  // in the file (docs/design/07, "Looping and playback range", 2).
  constexpr std::int64_t crossfade = 192;
  const auto joinsAt = [&](std::span<const float> played, std::int64_t at) {
    for (std::int64_t k = 0; k < crossfade; ++k) {
      const double where = (static_cast<double>(k) + 0.5) /
                           static_cast<double>(crossfade) * std::numbers::pi /
                           2.0;
      const float expected = (file.at(static_cast<std::size_t>(24'000 + k)) *
                              static_cast<float>(std::sin(where))) +
                             (file.at(static_cast<std::size_t>(72'000 + k)) *
                              static_cast<float>(std::cos(where)));
      if (played.subspan(static_cast<std::size_t>(at + k)).front() !=
          expected) {
        return false;
      }
    }
    return true;
  };

  SECTION("from inside the loop") {
    Clip clip = makeAudioClip(fixture.media, beat(1), beats(5));
    // The loop is content beats 1 to 3: samples 24000 to 72000. Playing
    // starts at content beat 2.
    clip.loop = {.enabled = true, .start = beat(1), .length = beats(2)};
    clip.extent.contentStart = beat(2);
    fixture.addClip(fixture.track, clip);
    const auto audio = fixture.playFromStart(48'000.0, 168'000);
    const auto &played = audio.channels.at(0);
    CHECK(silent(played, 0, 24'000));
    CHECK(playsFaded(played, 24'000, file, 48'000, 24'000, fade, false));
    CHECK(joinsAt(played, 48'000));
    CHECK(playsFile(played, 48'000 + crossfade, file, 24'000 + crossfade,
                    48'000 - crossfade));
    CHECK(joinsAt(played, 96'000));
    CHECK(playsFile(played, 96'000 + crossfade, file, 24'000 + crossfade,
                    48'000 - crossfade - fade));
    CHECK(silent(played, 144'000, 168'000));
  }
  SECTION("from before the loop: the lead-in once, then the loop") {
    Clip clip = makeAudioClip(fixture.media, beat(0), beats(6));
    clip.loop = {.enabled = true, .start = beat(1), .length = beats(2)};
    fixture.addClip(fixture.track, clip);
    const auto audio = fixture.playFromStart(48'000.0, 168'000);
    const auto &played = audio.channels.at(0);
    // Into the loop the first time without a join.
    CHECK(playsFile(played, fade, file, fade, 72'000 - fade));
    CHECK(joinsAt(played, 72'000));
    CHECK(playsFile(played, 72'000 + crossfade, file, 24'000 + crossfade,
                    48'000 - crossfade));
    CHECK(joinsAt(played, 120'000));
    CHECK(playsFile(played, 120'000 + crossfade, file, 24'000 + crossfade,
                    24'000 - crossfade - fade));
    CHECK(silent(played, 144'000, 168'000));
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a loop whose file runs on cleanly joins without a crossfade",
          "[projection][audio]") {
  ProjectionFixture fixture("projection-audio-clean-loop");
  // 100 Hz at 48 kHz: 480 frames to a period, so a loop of 4800 frames
  // ends where it began.
  const AudioBuffer tone = sine(48'000.0, 96'000, 100.0, 0.5F);
  writeWav(fixture.scratch / "media" / "tone.wav", tone);
  const MediaId media =
      fixture.add<ObjectKind::Media>(AddMedia{makeMedia("media/tone.wav")});
  const TrackId track = fixture.addTrack(TrackKind::Audio);
  Clip clip = makeAudioClip(media, beat(0), beats(2));
  // 1512 ticks is a tenth of a beat: 2400 samples, five periods.
  clip.loop = {
      .enabled = true,
      .start = beat(0),
      .length = TickDuration{1'512},
  };
  fixture.addClip(track, clip);
  const auto audio = fixture.playFromStart(48'000.0, 48'000);
  const auto &played = audio.channels.at(0);
  const auto &file = tone.channels.at(0);
  // Every repetition is the file's first 2400 samples, bit for bit.
  for (std::int64_t at = 2'400; at < 45'600; at += 2'400) {
    CAPTURE(at);
    CHECK(playsFile(played, at, file, 0, 2'400));
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("an audio clip whose file is missing is silent until its media is "
          "relinked",
          "[projection][audio]") {
  AudioFixture fixture("projection-audio-missing");
  const MediaId missing =
      fixture.add<ObjectKind::Media>(AddMedia{makeMedia("media/gone.wav")});
  fixture.addClip(fixture.track, makeAudioClip(missing, beat(0), beats(1)));
  const auto &projection =
      internal::TracktionAccess::projection(fixture.engine);
  REQUIRE(projection.files().size() == 1);
  CHECK(!projection.files().begin()->second.playable());
  using Reports = std::vector<MediaReport>;
  CHECK(fixture.engine.mediaProblems() ==
        Reports{{.media = missing,
                 .problem = MediaProblem::Missing,
                 .fileSampleRate = 0.0}});
  const auto before = fixture.playFromStart(48'000.0, 30'000);
  CHECK(silent(before.channels.at(0), 0, 30'000));

  // Relinked to the file that exists, by a path that is not relative.
  fixture.edit(RelinkMedia{
      .media = missing,
      .path = (fixture.scratch / "media" / "noise.wav").string(),
  });
  CHECK(projection.files().begin()->second.playable());
  CHECK(fixture.engine.mediaProblems().empty());
  const auto after = fixture.playFromStart(48'000.0, 30'000);
  CHECK(playsFaded(after.channels.at(0), 0, fixture.file.channels.at(0), 0,
                   24'000, fade));

  // And to another file with other samples.
  const AudioBuffer other = noise(2, 48'000, 48'000.0, 11);
  writeWav(fixture.scratch / "media" / "other.wav", other);
  fixture.edit(RelinkMedia{.media = missing, .path = "media/other.wav"});
  const auto relinked = fixture.playFromStart(48'000.0, 30'000);
  CHECK(playsFaded(relinked.channels.at(0), 0, other.channels.at(0), 0, 24'000,
                   fade));
  REQUIRE(projection.files().size() == 1);
  CHECK(std::filesystem::path(projection.files().begin()->first).filename() ==
        "other.wav");

  // Relinking back to a file that is not there silences the clip again.
  fixture.edit(RelinkMedia{.media = missing, .path = "media/gone.wav"});
  CHECK(fixture.engine.mediaProblems().size() == 1);
  const auto gone = fixture.playFromStart(48'000.0, 30'000);
  CHECK(silent(gone.channels.at(0), 0, 30'000));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("relative paths start at the folder that the project was saved into",
          "[projection][audio]") {
  AudioFixture fixture("projection-audio-saved");
  const auto song = fixture.scratch / "Song";
  std::filesystem::create_directories(song / "media");
  const AudioBuffer kick = noise(2, 24'000, 48'000.0, 5);
  writeWav(song / "media" / "kick.wav", kick);
  CHECK_THROWS_AS(fixture.engine.setMediaBase("Song"), std::invalid_argument);
  fixture.engine.setMediaBase(song);
  const MediaId media =
      fixture.add<ObjectKind::Media>(AddMedia{makeMedia("media/kick.wav")});
  fixture.addClip(fixture.track, makeAudioClip(media, beat(0), beats(1)));
  CHECK(fixture.engine.mediaProblems().empty());
  const auto audio = fixture.playFromStart(48'000.0, 24'000);
  CHECK(playsFaded(audio.channels.at(0), 0, kick.channels.at(0), 0, 24'000,
                   fade));
}

TEST_CASE("a file at another sample rate is played at its own speed",
          "[projection][audio]") {
  AudioFixture fixture("projection-audio-rate");
  fixture.addClip(fixture.track,
                  makeAudioClip(fixture.media, beat(1), beats(8)));
  // On a 44.1 kHz device, beat 1 is frame 22050 and the two seconds of the
  // file end on frame 110250.
  const auto audio = fixture.playFromStart(44'100.0, 132'300);
  const auto &played = audio.channels.at(0);
  CHECK(silent(played, 0, 22'050));
  CHECK(firstSoundingFrame(played) == 22'050);
  CHECK(!silent(played, 110'000, 110'250));
  CHECK(silent(played, 110'250, 132'300));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a file at another sample rate is converted without distortion",
          "[projection][audio]") {
  struct Case {
    int fileRate;
    double deviceRate;
  };
  for (const Case testCase : {
           Case{.fileRate = 44'100, .deviceRate = 48'000.0},
           Case{.fileRate = 48'000, .deviceRate = 44'100.0},
       }) {
    CAPTURE(testCase.fileRate, testCase.deviceRate);
    ProjectionFixture fixture("projection-audio-convert-" +
                              std::to_string(testCase.fileRate));
    writeWav(fixture.scratch / "media" / "sine.wav",
             sine(testCase.fileRate,
                  2 * static_cast<std::size_t>(testCase.fileRate), 1'000.0,
                  0.5F));
    MediaReference reference = makeMedia("media/sine.wav");
    reference.sampleRate = static_cast<std::uint32_t>(testCase.fileRate);
    const MediaId media = fixture.add<ObjectKind::Media>(AddMedia{reference});
    const TrackId track = fixture.addTrack(TrackKind::Audio);
    Clip clip = makeAudioClip(media, beat(1), beats(8));
    auto &content = std::get<AudioContent>(clip.content);
    content.followTempo = false;
    content.region = {.start = 0, .end = std::int64_t{2} * testCase.fileRate};
    content.warp.markers = {
        {.sample = 0, .tick = {}},
        {.sample = std::int64_t{2} * testCase.fileRate, .tick = beat(4)},
    };
    fixture.addClip(track, clip);
    CHECK(fixture.engine.mediaProblems().empty());

    const auto deviceFrames = static_cast<std::int64_t>(testCase.deviceRate);
    std::vector<AudioBuffer> runs;
    for (const int blockSize : {512, 64, 2'048}) {
      CAPTURE(blockSize);
      runs.push_back(fixture.playFromStart(testCase.deviceRate,
                                           2 * deviceFrames, blockSize));
      // One second from well inside the clip, which starts half a second
      // in.
      const SineFit fit =
          fitSine(runs.back().channels.at(0),
                  static_cast<std::size_t>(deviceFrames * 6 / 10),
                  static_cast<std::size_t>(deviceFrames), testCase.deviceRate);
      CHECK(std::abs(fit.amplitude - 0.5) < 1e-4);
      // Tolerance: what is not the sine lies 80 dB below it (measured:
      // about -95 dB with the player's resampler).
      CHECK(fit.residualDb < -80.0);
      // The sine in the file starts at phase zero on the clip's first
      // frame, half a second in, and the resampler adds no delay.
      // Tolerance: a hundredth of a frame.
      const double expectedDelay =
          std::fmod(testCase.deviceRate / 2.0, testCase.deviceRate / 1000.0);
      const double period = testCase.deviceRate / 1000.0;
      double delay = std::fmod(fit.delayFrames - expectedDelay, period);
      delay = delay > period / 2.0 ? delay - period : delay;
      delay = delay < -period / 2.0 ? delay + period : delay;
      CHECK(std::abs(delay) < 0.01);
      // Nothing sounds before the clip's first frame.
      CHECK(silent(runs.back().channels.at(0), 0, deviceFrames / 2));
      // The resampler keeps no state: the same samples whatever the block
      // size.
      CHECK(identical(runs.back(), runs.front()));
    }
  }
}

TEST_CASE("the sample rate found in a file counts, not the one its media "
          "reference states",
          "[projection][audio]") {
  AudioFixture fixture("projection-audio-stated-rate");
  // The file is at 48 kHz; this reference to it says 44.1 kHz.
  MediaReference wrong = makeMedia("media/noise.wav");
  wrong.sampleRate = 44'100;
  const MediaId media = fixture.add<ObjectKind::Media>(AddMedia{wrong});
  fixture.addClip(fixture.track, makeAudioClip(media, beat(1), beats(2)));
  using Reports = std::vector<MediaReport>;
  CHECK(fixture.engine.mediaProblems() ==
        Reports{{.media = media,
                 .problem = MediaProblem::SampleRateDiffers,
                 .fileSampleRate = 48'000.0}});
  // It plays as the 48 kHz file it is: sample for sample on a 48 kHz
  // device.
  const auto audio = fixture.playFromStart(48'000.0, 96'000);
  CHECK(playsFaded(audio.channels.at(0), 24'000, fixture.file.channels.at(0), 0,
                   48'000, fade));
  CHECK(silent(audio.channels.at(0), 72'000, 96'000));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a file in a format that is not imported is not played",
          "[projection][audio]") {
  AudioFixture fixture("projection-audio-flac");
  // A quarter of a second of a 1 kHz tone at 48 kHz, 16 bits, made with the
  // flac tool and checked in: the FLAC encoder that comes with the engine's
  // framework trips the undefined-behaviour sanitizer, so the test does not
  // encode. Import converts such files (lina/media/import.hpp); one that a
  // project refers to directly is reported and silent.
  std::filesystem::copy_file(std::filesystem::path(LINA_AUDIO_REFS_DIR) /
                                 "tone.flac",
                             fixture.scratch / "media" / "noise.flac");
  const MediaId media =
      fixture.add<ObjectKind::Media>(AddMedia{makeMedia("media/noise.flac")});
  fixture.addClip(fixture.track, makeAudioClip(media, beat(0), beats(2)));
  using Reports = std::vector<MediaReport>;
  CHECK(fixture.engine.mediaProblems() ==
        Reports{{.media = media,
                 .problem = MediaProblem::UnsupportedFormat,
                 .fileSampleRate = 48'000.0}});
  for (const int blockSize : {512, 7}) {
    const auto audio = fixture.playFromStart(48'000.0, 30'000, blockSize);
    CHECK(silent(audio.channels.at(0), 0, 30'000));
    CHECK(silent(audio.channels.at(1), 0, 30'000));
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("an audio file without a single frame is not played",
          "[projection][audio]") {
  AudioFixture fixture("projection-audio-empty");
  AudioBuffer nothing;
  nothing.sampleRate = 48'000.0;
  nothing.channels.assign(2, {});
  writeWav(fixture.scratch / "media" / "empty.wav", nothing);
  const MediaId media =
      fixture.add<ObjectKind::Media>(AddMedia{makeMedia("media/empty.wav")});
  fixture.addClip(fixture.track, makeAudioClip(media, beat(0), beats(1)));
  using Reports = std::vector<MediaReport>;
  CHECK(fixture.engine.mediaProblems() ==
        Reports{{.media = media,
                 .problem = MediaProblem::Unreadable,
                 .fileSampleRate = 0.0}});
  const auto audio = fixture.playFromStart(48'000.0, 30'000);
  CHECK(silent(audio.channels.at(0), 0, 30'000));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a loop that ends with its file crossfades from silence",
          "[projection][audio]") {
  AudioFixture fixture("projection-audio-loop-end");
  const auto &file = fixture.file.channels.at(0);
  // The loop is content beats 2 to 4: samples 48000 to the file's end,
  // 96000. Nothing follows the loop end, so each join fades the loop
  // start in from silence.
  Clip clip = makeAudioClip(fixture.media, beat(0), beats(8));
  clip.loop = {.enabled = true, .start = beat(2), .length = beats(2)};
  fixture.addClip(fixture.track, clip);
  const auto audio = fixture.playFromStart(48'000.0, 150'000);
  const auto &played = audio.channels.at(0);
  constexpr std::int64_t crossfade = 192;
  for (std::int64_t k = 0; k < crossfade; ++k) {
    const double where = (static_cast<double>(k) + 0.5) /
                         static_cast<double>(crossfade) * std::numbers::pi /
                         2.0;
    const float expected = (file.at(static_cast<std::size_t>(48'000 + k)) *
                            static_cast<float>(std::sin(where))) +
                           (0.0F * static_cast<float>(std::cos(where)));
    CHECK(played.at(static_cast<std::size_t>(96'000 + k)) == expected);
  }
  CHECK(playsFile(played, 96'000 + crossfade, file, 48'000 + crossfade,
                  48'000 - crossfade));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a file that is not audio, or shorter than it says, is not played",
          "[projection][audio]") {
  AudioFixture fixture("projection-audio-unreadable");
  {
    std::ofstream text(fixture.scratch / "media" / "notes.wav");
    text << std::string(10'000, 'x');
  }
  // A WAV file cut in half: its header promises frames it does not hold.
  writeWav(fixture.scratch / "media" / "cut.wav", fixture.file);
  std::filesystem::resize_file(fixture.scratch / "media" / "cut.wav", 200'000);
  using Reports = std::vector<MediaReport>;
  Reports expected;
  for (const char *path : {"media/notes.wav", "media/cut.wav"}) {
    CAPTURE(path);
    const MediaId media =
        fixture.add<ObjectKind::Media>(AddMedia{makeMedia(path)});
    expected.push_back({
        .media = media,
        .problem = MediaProblem::Unreadable,
        .fileSampleRate = 0.0,
    });
    const TrackId track = fixture.addTrack(TrackKind::Audio);
    fixture.addClip(track, makeAudioClip(media, beat(0), beats(1)));
  }
  CHECK(fixture.engine.mediaProblems() == expected);
  const auto audio = fixture.playFromStart(48'000.0, 30'000);
  CHECK(silent(audio.channels.at(0), 0, 30'000));
  CHECK(fixture.assertions.count() == 0);
}
