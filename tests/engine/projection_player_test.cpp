// SPDX-License-Identifier: GPL-3.0-or-later
//
// LINA's audio player (audio_player.hpp) playing what the document says:
// following the tempo by repitch and by stretching, transposition, changes
// of tempo while playing, the stretcher's alignment, edits while playing,
// clips in slots started by cues, and plans published from another thread.

#include <catch2/catch_test_macros.hpp>

#include "audio_checks.hpp"
#include "lina/engine/internal/audio_player.hpp"
#include "lina/engine/internal/tracktion_access.hpp"
#include "lina/engine/testing/edit_building.hpp"
#include "projection_fixture.hpp"
#include "reference_signal.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <random>
#include <span>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

using namespace lina::engine;
using namespace lina::engine::testing;
using namespace lina::model;
using lina::model::testing::beat;
using lina::model::testing::beats;
using lina::model::testing::makeAudioClip;
using lina::model::testing::makeMedia;

namespace te = tracktion;

namespace {

constexpr double sampleRate = 48'000.0;
constexpr std::int64_t fade = 96;

void append(AudioBuffer &audio, const AudioBuffer &more) {
  for (std::size_t channel = 0; channel < audio.channels.size(); ++channel) {
    auto &samples = audio.channels.at(channel);
    const auto &added = more.channels.at(channel);
    samples.insert(samples.end(), added.begin(), added.end());
  }
}

/// The height of the line in markedNoise.
constexpr float markScale = 0.01F;

/// A rising line from 0 to just under 1 over the file: its value says where
/// in the file playback is.
AudioBuffer ramp(std::size_t frames) {
  AudioBuffer audio;
  audio.sampleRate = sampleRate;
  audio.channels.assign(2, std::vector<float>(frames));
  for (auto &channel : audio.channels) {
    for (std::size_t frame = 0; frame < frames; ++frame) {
      channel.at(frame) =
          static_cast<float>(frame) / static_cast<float>(frames);
    }
  }
  return audio;
}

/// Noise on the right and, quietly on the left, a rising line from 0 to just
/// under 0.01 whose value says where in the file playback is. The noise
/// steers where the stretcher joins its pieces, as music would; a line
/// alone would always pull it to one end of its window.
AudioBuffer markedNoise(std::size_t frames) {
  AudioBuffer audio = noise(2, frames, sampleRate, 41);
  for (std::size_t frame = 0; frame < frames; ++frame) {
    audio.channels.at(0).at(frame) =
        markScale * static_cast<float>(frame) / static_cast<float>(frames);
  }
  return audio;
}

/// A project with one audio track and a file of two seconds at 48 kHz whose
/// warp markers say four beats: 120 beats per minute.
struct PlayerFixture : ProjectionFixture {
  PlayerFixture(std::string_view name, AudioBuffer content)
      : ProjectionFixture(name), file(std::move(content)) {
    writeWav(scratch / "media" / "file.wav", file);
    media = add<ObjectKind::Media>(AddMedia{makeMedia("media/file.wav")});
    track = addTrack(TrackKind::Audio);
  }

  ClipId clipAt(TickPosition position, TickDuration length,
                StretchMode mode = StretchMode::Stretch,
                std::int32_t cents = 0) {
    Clip clip = makeAudioClip(media, position, length);
    auto &audio = std::get<AudioContent>(clip.content);
    audio.stretchMode = mode;
    audio.transposeCents = cents;
    return addClip(track, clip);
  }

  [[nodiscard]] internal::AudioPlayerPlugin &player() {
    return *internal::TracktionAccess::projection(engine)
                .tracks()
                .at(track)
                .player;
  }

  AudioBuffer file;
  MediaId media;
  TrackId track;
};

} // namespace

TEST_CASE("repitch: a clip that follows the tempo plays faster and higher",
          "[projection][player]") {
  PlayerFixture fixture("projection-player-repitch",
                        sine(sampleRate, 96'000, 1'000.0, 0.5F));
  fixture.setTempo(15'000);
  // Four beats at 150 beats per minute: 76800 frames, which the two
  // seconds of the file fill at 1.25 times their speed.
  fixture.clipAt(beat(0), beats(4), StretchMode::Repitch);
  std::vector<AudioBuffer> runs;
  for (const int blockSize : {512, 33}) {
    runs.push_back(fixture.playFromStart(sampleRate, 90'000, blockSize));
    CHECK(identical(runs.back(), runs.front()));
  }
  const auto &played = runs.front().channels.at(0);
  const SineFit fit = fitSine(played, 10'000, 48'000, sampleRate, 1'250.0);
  CHECK(std::abs(fit.amplitude - 0.5) < 1e-3);
  // Tolerance: the resampler leaves the rest 80 dB down (measured: about
  // -95 dB), and adds no delay (a hundredth of a frame).
  CHECK(fit.residualDb < -80.0);
  CHECK(std::abs(fit.delayFrames) < 0.01);
  CHECK(firstSoundingFrame(played) == 0);
  CHECK(!silent(played, 76'700, 76'800));
  CHECK(silent(played, 76'800, 90'000));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("stretch: a clip that follows the tempo keeps its pitch",
          "[projection][player]") {
  PlayerFixture fixture("projection-player-stretch",
                        sine(sampleRate, 96'000, 1'000.0, 0.5F));
  for (const std::int32_t hundredths : {15'000, 9'000}) {
    CAPTURE(hundredths);
    fixture.setTempo(hundredths);
    const ClipId clip = fixture.clipAt(beat(0), beats(4));
    // Four beats at the project's tempo.
    const std::int64_t end = hundredths == 15'000 ? 76'800 : 128'000;
    std::vector<AudioBuffer> runs;
    for (const int blockSize : {512, 33}) {
      runs.push_back(fixture.playFromStart(sampleRate, end + 4'800, blockSize));
      // The stretcher is fed the same stream however the blocks fall.
      CHECK(identical(runs.back(), runs.front()));
    }
    const auto &played = runs.front().channels.at(0);
    const SineFit fit = fitSine(played, 10'000, 48'000, sampleRate, 1'000.0);
    // Tolerance: stretching a pure tone leaves what is not the tone at
    // least 30 dB down and its level within 5 % (measured: -38 to -45 dB,
    // within 1 %).
    CHECK(std::abs(fit.amplitude - 0.5) < 0.025);
    CHECK(fit.residualDb < -30.0);
    // It lasts the clip's frames. The stretcher hands its input on up to
    // a seek window early, so the end of the material comes before the
    // clip's end by up to that (measured: 1473 frames at 90 bpm, under 100
    // at 150).
    CHECK(!silent(played, end - 3'000, end - 2'000));
    CHECK(silent(played, end, end + 4'800));
    fixture.edit(RemoveClip{.clip = clip});
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("transposition moves the pitch and keeps the length",
          "[projection][player]") {
  PlayerFixture fixture("projection-player-transpose",
                        sine(sampleRate, 96'000, 1'000.0, 0.5F));
  struct Case {
    std::int32_t cents;
    double frequency;
  };
  for (const Case testCase : {
           Case{.cents = 1'200, .frequency = 2'000.0},
           Case{.cents = -700, .frequency = 667.4199},
       }) {
    CAPTURE(testCase.cents);
    const ClipId clip =
        fixture.clipAt(beat(0), beats(4), StretchMode::Stretch, testCase.cents);
    const auto audio = fixture.playFromStart(sampleRate, 100'000);
    const auto &played = audio.channels.at(0);
    const SineFit fit =
        fitSine(played, 10'000, 48'000, sampleRate, testCase.frequency);
    // Tolerance as for stretching (measured: -35 to -40 dB, within 2 %).
    CHECK(std::abs(fit.amplitude - 0.5) < 0.05);
    CHECK(fit.residualDb < -30.0);
    // As for stretching, the material may end up to a seek window early.
    CHECK(!silent(played, 92'000, 93'000));
    CHECK(silent(played, 96'000, 100'000));
    // In repitch mode transposition has no effect.
    fixture.set(clip, StretchModeValue{StretchMode::Repitch});
    const auto repitched = fixture.playFromStart(sampleRate, 100'000);
    CHECK(playsFaded(repitched.channels.at(0), 0, fixture.file.channels.at(0),
                     0, 96'000, fade));
    fixture.edit(RemoveClip{.clip = clip});
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a stretched clip starts on its frame: the stretcher adds no delay",
          "[projection][player]") {
  // Seeded noise: any shift would show.
  PlayerFixture fixture("projection-player-latency",
                        noise(2, 96'000, sampleRate, 21));
  fixture.setTempo(15'000);
  // Beat 1 at 150 beats per minute: frame 19200.
  fixture.clipAt(beat(1), beats(4));
  for (const int blockSize : {512, 7}) {
    CAPTURE(blockSize);
    const auto audio = fixture.playFromStart(sampleRate, 30'000, blockSize);
    for (std::size_t channel = 0; channel < 2; ++channel) {
      const auto &played = audio.channels.at(channel);
      CHECK(silent(played, 0, 19'200));
      // The stretcher hands out its first processing sequence as it came
      // in, so the clip's first 500 frames are the file's first, faded in,
      // bit for bit.
      CHECK(playsFaded(played, 19'200, fixture.file.channels.at(channel), 0,
                       500, fade, false));
    }
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a change of tempo while playing changes the speed without a jump",
          "[projection][player]") {
  // A rising line: its value says where in the file playback is.
  constexpr std::size_t frames = 96'000;
  PlayerFixture fixture("projection-player-tempo-change", ramp(frames));
  for (const StretchMode mode : {StretchMode::Repitch, StretchMode::Stretch}) {
    CAPTURE(static_cast<int>(mode));
    // At 125 beats per minute the clip, made at 120, already plays 1.042
    // times faster; a little past beat 1 the tempo goes to 150, and it plays
    // 1.25 times faster. The playhead keeps its musical place.
    fixture.setTempo(12'500);
    const ClipId clip = fixture.clipAt(beat(0), beats(4), mode);
    fixture.engine.openManualDevice(
        {.sampleRate = sampleRate, .blockSize = 256});
    fixture.engine.play();
    AudioBuffer heard = fixture.engine.process(24'000);
    fixture.setTempo(15'000);
    append(heard, fixture.engine.process(40'000));
    const auto &played = heard.channels.at(0);
    // One frame of the file is 1/96000 of the line; the clip reads 1.042
    // and then 1.25 frames of it per frame. A jump in position would be a
    // step far larger.
    const float perFrame = 1.0F / static_cast<float>(frames);
    if (mode == StretchMode::Repitch) {
      // Tolerance: three frames of the file.
      CHECK(largestStep(played, fade, 60'000) < 3.0F * perFrame);
      // Where it was before the change, and how fast it goes after.
      CHECK(std::abs(played.at(23'999) -
                     (23'999.0F * 1.041'666'7F * perFrame)) < 1e-5F);
      const float slope = (played.at(40'000) - played.at(30'000)) / 10'000.0F;
      CHECK(std::abs(slope - (1.25F * perFrame)) < 0.001F * perFrame);
    } else {
      // The stretcher joins pieces of the line, so the line steps back now
      // and then by up to the length of its seek window (about 20 ms,
      // 1000 frames of the file); never by more, before or after the
      // change.
      CHECK(largestStep(played, fade, 60'000) < 1'500.0F * perFrame);
      // And it keeps to the speed on average: after 1.5 s of the new tempo
      // it is where the clip's content is, within that window.
      const float expected =
          ((24'000.0F * 125.0F / 120.0F) + (36'000.0F * 1.25F)) * perFrame;
      CHECK(std::abs(played.at(59'999) - expected) < 1'500.0F * perFrame);
    }
    fixture.edit(RemoveClip{.clip = clip});
    fixture.setTempo(12'000);
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a clip at its own tempo crossfades to its new speed when the "
          "tempo changes",
          "[projection][player]") {
  constexpr std::size_t frames = 96'000;
  PlayerFixture fixture("projection-player-tempo-direct", ramp(frames));
  // At 120 beats per minute the clip plays its samples directly; at 125 it
  // is resampled, by a new voice that the old one fades over to.
  fixture.clipAt(beat(0), beats(4), StretchMode::Repitch);
  fixture.engine.openManualDevice({.sampleRate = sampleRate, .blockSize = 256});
  fixture.engine.play();
  AudioBuffer heard = fixture.engine.process(24'064);
  CHECK(playsFile(heard.channels.at(0), fade, fixture.file.channels.at(0), fade,
                  24'064 - fade));
  fixture.setTempo(12'500);
  append(heard, fixture.engine.process(20'000));
  const float perFrame = 1.0F / static_cast<float>(frames);
  CHECK(largestStep(heard.channels.at(0), fade, 44'000) < 3.0F * perFrame);
  CHECK(fixture.player().activeVoices() == 1);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("an edit of a clip while it plays crossfades to the clip as it is "
          "now",
          "[projection][player]") {
  PlayerFixture fixture("projection-player-edit",
                        noise(2, 96'000, sampleRate, 5));
  const ClipId clip = fixture.clipAt(beat(0), beats(4));
  fixture.engine.openManualDevice({.sampleRate = sampleRate, .blockSize = 512});
  fixture.engine.play();
  AudioBuffer heard = fixture.engine.process(10'240);
  // Content starts a beat later from now on: from frame 10240 the clip
  // plays sample 34240, and the old voice fades out over the same 96
  // frames as the new one fades in.
  const ClipExtent extent{
      .position = beat(0),
      .length = beats(4),
      .contentStart = beat(1),
  };
  fixture.set(clip, ExtentValue{extent});
  append(heard, fixture.engine.process(20'000));
  const auto &played = heard.channels.at(0);
  const auto &file = fixture.file.channels.at(0);
  CHECK(playsFile(played, fade, file, fade, 10'240 - fade));
  for (std::int64_t k = 0; k < fade; ++k) {
    const float out = file.at(static_cast<std::size_t>(10'240 + k)) *
                      edgeLevel(1'000'000, fade - k, fade);
    const float in = file.at(static_cast<std::size_t>(34'240 + k)) *
                     edgeLevel(k, 1'000'000, fade);
    // Tolerance: the two voices are added in single precision.
    CHECK(std::abs(played.at(static_cast<std::size_t>(10'240 + k)) -
                   (out + in)) < 1e-6F);
  }
  CHECK(playsFile(played, 10'240 + fade, file, 34'240 + fade, 10'000));
  // A change of name leaves the voice alone.
  fixture.set(clip, NameValue{"renamed"});
  append(heard, fixture.engine.process(1'000));
  CHECK(playsFile(heard.channels.at(0), 30'240, file, 54'240, 1'000));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a clip in a slot plays when it is cued, from the cue's frame",
          "[projection][player]") {
  PlayerFixture fixture("projection-player-cue",
                        noise(2, 96'000, sampleRate, 8));
  const AudioBuffer other = noise(2, 96'000, sampleRate, 9);
  writeWav(fixture.scratch / "media" / "other.wav", other);
  const MediaId otherMedia =
      fixture.add<ObjectKind::Media>(AddMedia{makeMedia("media/other.wav")});
  const SceneId scene =
      fixture.add<ObjectKind::Scene>(AddScene{.name = "A", .index = 0});
  static_cast<void>(scene);
  // The arrangement plays the first file from frame 0; the slot holds the
  // other, looped over its first beat, ready to be cued.
  fixture.clipAt(beat(0), beats(8));
  const Track *track = findTrack(fixture.project(), fixture.track);
  REQUIRE(track != nullptr);
  Clip looped = makeAudioClip(otherMedia, beat(0), beats(4));
  looped.loop = {
      .enabled = true,
      .start = beat(0),
      .length = beats(1),
  };
  const ClipId slotClip = fixture.add<ObjectKind::Clip>(
      AddClip{.container = track->slots.at(0).id, .clip = looped});
  const auto plan = fixture.player().published();
  REQUIRE(plan != nullptr);
  REQUIRE(plan->slots().size() == 1);
  CHECK(plan->slots().front().clip == slotClip);

  fixture.engine.openManualDevice({.sampleRate = sampleRate, .blockSize = 512});
  fixture.engine.play();
  AudioBuffer heard = fixture.engine.process(10'000);
  // A stand-in for the session scheduler, on the thread that runs the
  // blocks: the slot from 12000, silence from 40000, the arrangement again
  // from 50000.
  auto &player = fixture.player();
  using Kind = internal::PlayerCue::Kind;
  CHECK(player.cue({.kind = Kind::Slot,
                    .clip = slotClip,
                    .frame = 12'000,
                    .origin = std::nullopt}));
  CHECK(player.cue({.kind = Kind::Arrangement,
                    .clip = {},
                    .frame = 50'000,
                    .origin = std::nullopt}));
  CHECK(player.cue({.kind = Kind::Silence,
                    .clip = {},
                    .frame = 40'000,
                    .origin = std::nullopt}));
  append(heard, fixture.engine.process(60'000));
  const auto &played = heard.channels.at(0);
  const auto &first = fixture.file.channels.at(0);
  const auto &second = other.channels.at(0);
  CHECK(playsFile(played, fade, first, fade, 12'000 - fade));
  // The arrangement fades out as the slot fades in.
  for (std::int64_t k = 0; k < fade; ++k) {
    const float out = first.at(static_cast<std::size_t>(12'000 + k)) *
                      edgeLevel(1'000'000, fade - k, fade);
    const float in =
        second.at(static_cast<std::size_t>(k)) * edgeLevel(k, 1'000'000, fade);
    CHECK(std::abs(played.at(static_cast<std::size_t>(12'000 + k)) -
                   (out + in)) < 1e-6F);
  }
  // The slot's loop is a beat: 24000 frames of the other file, then again,
  // crossfaded at the join.
  CHECK(playsFile(played, 12'000 + fade, second, fade, 24'000 - fade));
  CHECK(playsFile(played, 36'000 + 192, second, 192, 4'000 - fade - 192));
  // Silence from 40000, after the fade.
  CHECK(silent(played, 40'000 + fade, 50'000));
  // The arrangement takes up again where its clip is at that frame.
  CHECK(playsFaded(played, 50'000, first, 50'000, 20'000, fade, false));
  CHECK(player.activeVoices() == 1);

  // A slot clip without a loop plays its length once; a cue for a clip
  // that is not in a slot plays nothing; cues beyond the room are refused.
  for (std::size_t count = 0; count < internal::AudioPlayerPlugin::cueCount;
       ++count) {
    CHECK(player.cue({.kind = Kind::Silence,
                      .clip = {},
                      .frame = 1'000'000 + static_cast<std::int64_t>(count),
                      .origin = std::nullopt}));
  }
  CHECK(!player.cue({.kind = Kind::Silence,
                     .clip = {},
                     .frame = 2'000'000,
                     .origin = std::nullopt}));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a slot clip without a loop plays its length once",
          "[projection][player]") {
  PlayerFixture fixture("projection-player-cue-once",
                        noise(2, 96'000, sampleRate, 12));
  fixture.add<ObjectKind::Scene>(AddScene{.name = "A", .index = 0});
  const Track *track = findTrack(fixture.project(), fixture.track);
  REQUIRE(track != nullptr);
  const ClipId once = fixture.add<ObjectKind::Clip>(AddClip{
      .container = track->slots.at(0).id,
      .clip = makeAudioClip(fixture.media, beat(0), beats(1)),
  });
  fixture.engine.openManualDevice({.sampleRate = sampleRate, .blockSize = 512});
  fixture.engine.play();
  auto &player = fixture.player();
  using Kind = internal::PlayerCue::Kind;
  // Cued for a frame that has passed: from the next block on.
  CHECK(player.cue(
      {.kind = Kind::Slot, .clip = once, .frame = -5, .origin = std::nullopt}));
  const auto heard = fixture.engine.process(40'000);
  CHECK(playsFaded(heard.channels.at(0), 0, fixture.file.channels.at(0), 0,
                   24'000, fade));
  CHECK(silent(heard.channels.at(0), 24'000, 40'000));
  // A clip that is in no slot of the track plays nothing.
  CHECK(player.cue({.kind = Kind::Slot,
                    .clip = ClipId{9'999},
                    .frame = 0,
                    .origin = std::nullopt}));
  const auto nothing = fixture.engine.process(10'000);
  CHECK(silent(nothing.channels.at(0), 0, 10'000));
  // A clip that joins a launch that has passed plays nothing once its
  // length has passed too, though its file goes on.
  CHECK(player.cue(
      {.kind = Kind::Slot, .clip = once, .frame = 50'000, .origin = 20'000}));
  const auto late = fixture.engine.process(10'000);
  CHECK(silent(late.channels.at(0), 0, 10'000));
  CHECK(player.activeVoices() == 0);
  // Playback started anew forgets the cues and plays the arrangement.
  CHECK(player.cue({.kind = Kind::Slot,
                    .clip = once,
                    .frame = 100,
                    .origin = std::nullopt}));
  fixture.engine.play();
  const auto anew = fixture.engine.process(1'000);
  CHECK(silent(anew.channels.at(0), 0, 1'000));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("stopping silences the player, and stretchers start anew with "
          "playback",
          "[projection][player]") {
  PlayerFixture fixture("projection-player-stop",
                        sine(sampleRate, 96'000, 1'000.0, 0.5F));
  fixture.setTempo(15'000);
  fixture.clipAt(beat(0), beats(4));
  const auto first = fixture.playFromStart(sampleRate, 30'000);
  CHECK(fixture.player().activeVoices() == 1);
  fixture.engine.stop();
  const auto stopped = fixture.engine.process(512);
  CHECK(silent(stopped.channels.at(0), 0, 512));
  CHECK(fixture.player().activeVoices() == 0);
  // The stretcher used is made anew: a second run is the first, bit for
  // bit.
  const auto second = fixture.playFromStart(sampleRate, 30'000);
  CHECK(identical(second, first));
  const auto plan = fixture.player().published();
  REQUIRE(plan != nullptr);
  REQUIRE(plan->stretchers() != nullptr);
  CHECK(plan->stretchers()->size() ==
        internal::AudioPlayerPlugin::stretchSlots);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("an audio clip edit rebuilds no playback graph",
          "[projection][player]") {
  PlayerFixture fixture("projection-player-no-rebuild",
                        noise(2, 96'000, sampleRate, 2));
  const ClipId clip = fixture.clipAt(beat(0), beats(4));
  fixture.engine.openManualDevice({.sampleRate = sampleRate, .blockSize = 512});
  fixture.engine.play();
  std::ignore = fixture.engine.process(2'048);
  const std::uint64_t graphs = fixture.player().graphsPrepared();
  fixture.set(clip, GainValue{-3.0});
  fixture.edit(
      MoveClip{.clip = clip, .container = fixture.track, .position = beat(2)});
  fixture.clipAt(beat(8), beats(1));
  fixture.edit(RemoveClip{.clip = clip});
  std::ignore = fixture.engine.process(2'048);
  CHECK(fixture.player().graphsPrepared() == graphs);
  // At most the plan in use and the newest are kept.
  CHECK(fixture.player().plansKept() <= 2);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("the main thread publishes while the audio thread plays audio "
          "clips, with no lock between them",
          "[projection][player][threads]") {
  // Aimed at ThreadSanitizer and AddressSanitizer: the two sides meet only
  // through the plugin's own atomics, and the join at the end.
  EngineFixture fixture("projection-player-threads");
  auto &track = addTrack(fixture.engine);
  const auto plugin =
      track.pluginList.insertPlugin(internal::AudioPlayerPlugin::create(), 0);
  auto *player = dynamic_cast<internal::AudioPlayerPlugin *>(plugin.get());
  REQUIRE(player != nullptr);
  CHECK(player->getName() == "LINA audio player");
  CHECK(player->getPluginType() == internal::AudioPlayerPlugin::xmlTypeName);
  CHECK(player->getSelectableDescription() == "LINA audio player");
  // Three files of constant level: what is heard says which plan played.
  std::vector<std::shared_ptr<const internal::MediaFile>> files;
  for (int level = 1; level <= 3; ++level) {
    AudioBuffer constant;
    constant.sampleRate = sampleRate;
    constant.channels.assign(
        2, std::vector<float>(48'000, static_cast<float>(level) / 4.0F));
    const auto path =
        fixture.scratch / ("level-" + std::to_string(level) + ".wav");
    writeWav(path, constant);
    auto opened = internal::MediaFile::open(path);
    REQUIRE(opened.has_value());
    files.push_back(*opened);
  }
  const auto planFor = [&](std::uint64_t number) {
    internal::ClipPlan clip;
    clip.clip = ClipId{1};
    clip.revision = number;
    clip.startFrame = 0;
    clip.endFrame = 1'000'000'000;
    clip.stream = {
        .first = 0,
        .regionEnd = 48'000,
        .loopStart = 0,
        .loopEnd = 48'000,
    };
    clip.fadeFrames = 16;
    const std::size_t index = number % files.size();
    return std::make_shared<const internal::TrackPlan>(
        number, sampleRate, std::vector<internal::ClipPlan>{clip},
        std::vector<internal::ClipPlan>{},
        std::vector<std::shared_ptr<const internal::MediaFile>>{
            files.at(index),
        },
        std::vector<std::shared_ptr<const internal::MediaFile>>{
            files.at((index + files.size() - 1) % files.size()),
        },
        nullptr);
  };
  player->baseClassInitialise({
      .startTime = {},
      .sampleRate = sampleRate,
      .blockSizeSamples = 512,
  });
  player->publish(planFor(1));

  constexpr int blocks = 4'000;
  constexpr int publications = 300;
  float loudest = 0.0F;
  std::thread audio([&] {
    juce::AudioBuffer<float> buffer(2, 512);
    for (int index = 0; index < blocks; ++index) {
      buffer.clear();
      const std::int64_t frame = std::int64_t{index} * 512;
      const te::PluginRenderContext context(
          &buffer, juce::AudioChannelSet::stereo(), 0, 512, nullptr, 0.0,
          {te::TimePosition::fromSamples(frame, sampleRate),
           te::TimePosition::fromSamples(frame + 512, sampleRate)},
          true, false, false, false);
      player->applyToBuffer(context);
      loudest = std::max(loudest, buffer.getMagnitude(0, 512));
    }
  });
  std::size_t mostKept = 0;
  for (int number = 2; number <= publications; ++number) {
    player->publish(planFor(static_cast<std::uint64_t>(number)));
    mostKept = std::max(mostKept, player->plansKept());
  }
  audio.join();
  // Two voices crossfading never add up to more than the louder file.
  CHECK(loudest > 0.0F);
  CHECK(loudest <= 0.75F + 1e-6F);
  CHECK(mostKept <= 2);
  player->baseClassDeinitialise();
  CHECK(player->plansKept() == 1);
  CHECK(fixture.assertions.count() == 0);
}

namespace {

/// The audio player alone on a track, prepared by hand, its blocks run by
/// the test.
struct ByHand {
  explicit ByHand(EngineFixture &fixture) {
    auto &track = addTrack(fixture.engine);
    const auto plugin =
        track.pluginList.insertPlugin(internal::AudioPlayerPlugin::create(), 0);
    player = dynamic_cast<internal::AudioPlayerPlugin *>(plugin.get());
    REQUIRE(player != nullptr);
    player->baseClassInitialise({
        .startTime = {},
        .sampleRate = sampleRate,
        .blockSizeSamples = 512,
    });
  }

  /// Runs one block of `channels` channels from `frame`; returns the first
  /// channel.
  [[nodiscard]] std::vector<float> block(std::int64_t frame, int channels = 2,
                                         bool playing = true,
                                         int length = 512) const {
    juce::AudioBuffer<float> buffer(channels, length);
    buffer.clear();
    const te::PluginRenderContext context(
        &buffer, juce::AudioChannelSet::canonicalChannelSet(channels), 0,
        length, nullptr, 0.0,
        {te::TimePosition::fromSamples(frame, sampleRate),
         te::TimePosition::fromSamples(frame + length, sampleRate)},
        playing, false, false, false);
    player->applyToBuffer(context);
    const float *data = buffer.getReadPointer(0);
    return {data, std::next(data, length)};
  }

  internal::AudioPlayerPlugin *player{nullptr};
};

std::shared_ptr<const internal::MediaFile>
openFile(const std::filesystem::path &path, const AudioBuffer &audio) {
  writeWav(path, audio);
  const auto opened = internal::MediaFile::open(path);
  REQUIRE(opened.has_value());
  return opened.value_or(nullptr);
}

internal::ClipPlan
plannedClip(std::uint64_t id, std::int64_t start, std::int64_t end,
            internal::Rendering rendering = internal::Rendering::Direct) {
  internal::ClipPlan clip;
  clip.clip = ClipId{id};
  clip.revision = id;
  clip.startFrame = start;
  clip.endFrame = end;
  clip.stream = {.first = 0, .regionEnd = 48'000};
  clip.playback.rendering = rendering;
  if (rendering == internal::Rendering::Stretched) {
    clip.playback.rate = 1.25;
    clip.playback.stretchTempo = 1.25;
  }
  clip.fadeFrames = 16;
  return clip;
}

using Files = std::vector<std::shared_ptr<const internal::MediaFile>>;
using Clips = std::vector<internal::ClipPlan>;

} // namespace

TEST_CASE("the audio player, driven block by block", "[projection][player]") {
  EngineFixture fixture("projection-player-by-hand");
  const ByHand hand(fixture);
  auto &player = *hand.player;
  const auto file = openFile(fixture.scratch / "half.wav", [] {
    AudioBuffer audio;
    audio.sampleRate = sampleRate;
    audio.channels.assign(2, std::vector<float>(48'000, 0.5F));
    return audio;
  }());
  // Nothing published: silence, and no plan kept.
  CHECK(silent(hand.block(0), 0, 512));
  CHECK(player.published() == nullptr);

  SECTION("a buffer of one channel gets both sides, halved") {
    player.publish(std::make_shared<const internal::TrackPlan>(
        1, sampleRate, Clips{plannedClip(1, 0, 10'000)}, Clips{}, Files{file},
        Files{}, nullptr));
    const auto mono = hand.block(1'024, 1);
    CHECK(mono.at(100) == 0.5F);
  }
  SECTION("a plan made for another rate is not played") {
    player.publish(std::make_shared<const internal::TrackPlan>(
        1, 44'100.0, Clips{plannedClip(1, 0, 10'000)}, Clips{}, Files{file},
        Files{}, nullptr));
    CHECK(silent(hand.block(1'024), 0, 512));
  }
  SECTION("stopped, the player is silent and forgets its voices") {
    player.publish(std::make_shared<const internal::TrackPlan>(
        1, sampleRate, Clips{plannedClip(1, 0, 10'000)}, Clips{}, Files{file},
        Files{}, nullptr));
    CHECK(!silent(hand.block(1'024), 0, 512));
    CHECK(player.activeVoices() == 1);
    CHECK(silent(hand.block(1'536, 2, false), 0, 512));
    CHECK(player.activeVoices() == 0);
  }
  SECTION("a clip whose file the plan no longer keeps stops at once") {
    player.publish(std::make_shared<const internal::TrackPlan>(
        1, sampleRate, Clips{plannedClip(1, 0, 10'000)}, Clips{}, Files{file},
        Files{}, nullptr));
    std::ignore = hand.block(1'024);
    player.publish(std::make_shared<const internal::TrackPlan>(
        2, sampleRate, Clips{}, Clips{}, Files{}, Files{}, nullptr));
    CHECK(silent(hand.block(1'536), 0, 512));
    CHECK(player.activeVoices() == 0);
  }
  SECTION("a stretched clip without stretchers, or with all of them taken, "
          "waits") {
    player.publish(std::make_shared<const internal::TrackPlan>(
        1, sampleRate,
        Clips{plannedClip(1, 0, 10'000, internal::Rendering::Stretched)},
        Clips{}, Files{file}, Files{}, nullptr));
    CHECK(silent(hand.block(0), 0, 512));
    const auto pool = std::make_shared<internal::StretcherPool>(sampleRate, 1);
    // A clip that keeps changing: each new revision needs a stretcher of
    // its own while the one before fades out, and there is only one.
    for (std::uint64_t revision = 1; revision <= 3; ++revision) {
      internal::ClipPlan clip =
          plannedClip(1, 0, 10'000, internal::Rendering::Stretched);
      clip.revision = revision;
      clip.fadeFrames = 100;
      player.publish(std::make_shared<const internal::TrackPlan>(
          revision + 1, sampleRate, Clips{clip}, Clips{}, Files{file},
          Files{file}, pool));
      std::ignore =
          hand.block(static_cast<std::int64_t>(revision) * 8, 2, true, 8);
    }
    CHECK(player.activeVoices() == 1);
    // Once the old voice has faded out, the new one takes the stretcher.
    std::ignore = hand.block(32, 2, true, 128);
    const auto heard = hand.block(160);
    CHECK(!silent(heard, 0, 512));
    CHECK(pool->size() == 1);
    CHECK(player.activeVoices() == 1);
  }
  SECTION("the plugin names itself and plans keep their numbers") {
    CHECK(player.getName() == "LINA audio player");
    CHECK(player.getPluginType() == internal::AudioPlayerPlugin::xmlTypeName);
    CHECK(player.getSelectableDescription() == "LINA audio player");
    player.publish(std::make_shared<const internal::TrackPlan>(
        7, sampleRate, Clips{}, Clips{}, Files{}, Files{}, nullptr));
    REQUIRE(player.published() != nullptr);
    CHECK(player.published()->number() == 7);
    // A second graph prepared while the first still holds the plugin
    // leaves what plays alone.
    player.baseClassInitialise({
        .startTime = {},
        .sampleRate = sampleRate,
        .blockSizeSamples = 512,
    });
    CHECK(player.graphsPrepared() == 2);
    // And one prepared for another device while the first still holds it
    // leaves what the audio thread uses alone.
    player.initialise({
        .startTime = {},
        .sampleRate = 44'100.0,
        .blockSizeSamples = 256,
    });
    CHECK(player.graphsPrepared() == 3);
    player.baseClassDeinitialise();
  }
  SECTION("a block without a buffer is passed by") {
    player.publish(std::make_shared<const internal::TrackPlan>(
        1, sampleRate, Clips{plannedClip(1, 0, 10'000)}, Clips{}, Files{file},
        Files{}, nullptr));
    const te::PluginRenderContext context(
        nullptr, juce::AudioChannelSet::stereo(), 0, 512, nullptr, 0.0,
        {te::TimePosition::fromSamples(0, sampleRate),
         te::TimePosition::fromSamples(512, sampleRate)},
        true, false, false, false);
    player.applyToBuffer(context);
    CHECK(player.activeVoices() == 0);
  }
  SECTION("a clip that now reads another file, under the same revision, "
          "starts anew") {
    const auto other = openFile(fixture.scratch / "quarter.wav", [] {
      AudioBuffer audio;
      audio.sampleRate = sampleRate;
      audio.channels.assign(2, std::vector<float>(48'000, 0.25F));
      return audio;
    }());
    player.publish(std::make_shared<const internal::TrackPlan>(
        1, sampleRate, Clips{plannedClip(1, 0, 10'000)}, Clips{}, Files{file},
        Files{}, nullptr));
    std::ignore = hand.block(0);
    player.publish(std::make_shared<const internal::TrackPlan>(
        2, sampleRate, Clips{plannedClip(1, 0, 10'000)}, Clips{}, Files{other},
        Files{file}, nullptr));
    std::ignore = hand.block(512);
    const auto after = hand.block(1'024);
    CHECK(after.at(100) == 0.25F);
  }
  SECTION("a stretched clip whose stretchers are not the plan's stops") {
    const auto first = std::make_shared<internal::StretcherPool>(sampleRate, 1);
    const auto second =
        std::make_shared<internal::StretcherPool>(sampleRate, 1);
    const internal::ClipPlan clip =
        plannedClip(1, 0, 10'000, internal::Rendering::Stretched);
    player.publish(std::make_shared<const internal::TrackPlan>(
        1, sampleRate, Clips{clip}, Clips{}, Files{file}, Files{}, first));
    std::ignore = hand.block(0);
    CHECK(player.activeVoices() == 1);
    player.publish(std::make_shared<const internal::TrackPlan>(
        2, sampleRate, Clips{}, Clips{}, Files{file}, Files{}, second));
    std::ignore = hand.block(512);
    CHECK(player.activeVoices() == 0);
  }
  SECTION("slot clips: cues, edits and removal") {
    using Kind = internal::PlayerCue::Kind;
    internal::ClipPlan once = plannedClip(5, 0, 4'096);
    once.inSlot = true;
    internal::ClipPlan arranged = plannedClip(9, 0, 100'000);
    const auto planWith = [&](std::uint64_t number, Clips slots) {
      return std::make_shared<const internal::TrackPlan>(
          number, sampleRate, Clips{arranged}, std::move(slots), Files{file},
          Files{file}, nullptr);
    };
    player.publish(planWith(1, Clips{once}));
    // A cue for a clip the slots do not hold, below the ones they do.
    CHECK(player.cue({.kind = Kind::Slot,
                      .clip = ClipId{2},
                      .frame = 0,
                      .origin = std::nullopt}));
    CHECK(silent(hand.block(0), 0, 512));
    CHECK(player.cue({.kind = Kind::Slot,
                      .clip = ClipId{5},
                      .frame = 512,
                      .origin = std::nullopt}));
    std::ignore = hand.block(512);
    CHECK(player.activeVoices() == 1);
    // The slot clip changes while it plays: it goes on, as it is now, for
    // the rest of its length.
    internal::ClipPlan changed = once;
    changed.revision = 50;
    player.publish(planWith(2, Clips{changed}));
    const auto carried = hand.block(1'024);
    CHECK(player.activeVoices() == 1);
    CHECK(carried.at(200) == 0.5F);
    // The arrangement again: the slot clip fades out while the arrangement
    // starts.
    CHECK(player.cue({.kind = Kind::Arrangement,
                      .clip = ClipId{},
                      .frame = 1'536,
                      .origin = std::nullopt}));
    std::ignore = hand.block(1'536, 2, true, 8);
    CHECK(player.activeVoices() == 2);
    // Back to the slot clip, which is then removed while it plays.
    CHECK(player.cue({.kind = Kind::Slot,
                      .clip = ClipId{5},
                      .frame = 2'048,
                      .origin = std::nullopt}));
    std::ignore = hand.block(2'048);
    player.publish(planWith(3, Clips{}));
    std::ignore = hand.block(2'560);
    const auto gone = hand.block(3'072);
    CHECK(silent(gone, 0, 512));
    // A voice that fades out keeps fading when the next plan comes.
    player.publish(planWith(4, Clips{changed}));
    CHECK(player.cue({.kind = Kind::Slot,
                      .clip = ClipId{5},
                      .frame = 3'584,
                      .origin = std::nullopt}));
    std::ignore = hand.block(3'584);
    CHECK(player.cue({.kind = Kind::Silence,
                      .clip = ClipId{},
                      .frame = 4'096,
                      .origin = std::nullopt}));
    std::ignore = hand.block(4'096, 2, true, 4);
    player.publish(planWith(5, Clips{changed}));
    std::ignore = hand.block(4'100, 2, true, 4);
    CHECK(player.activeVoices() == 1);
  }
  SECTION("more clips at once than there are voices: the last wait") {
    // Clips released by edits fade out while new ones start: with every
    // block a new plan of new revisions, voices run out.
    for (std::uint64_t number = 1; number <= 12; ++number) {
      Clips clips;
      internal::ClipPlan clip = plannedClip(1, 0, 10'000);
      clip.revision = number;
      clip.fadeFrames = 10'000;
      clips.push_back(clip);
      player.publish(std::make_shared<const internal::TrackPlan>(
          number, sampleRate, clips, Clips{}, Files{file}, Files{file},
          nullptr));
      std::ignore = hand.block(static_cast<std::int64_t>(number) * 512);
    }
    CHECK(player.activeVoices() == internal::AudioPlayerPlugin::voiceCount);
  }
  player.baseClassDeinitialise();
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a slot clip that plays once keeps its length in beats across a "
          "change of tempo",
          "[projection][player]") {
  PlayerFixture fixture("projection-player-cue-tempo",
                        noise(2, 96'000, sampleRate, 14));
  fixture.add<ObjectKind::Scene>(AddScene{.name = "A", .index = 0});
  const Track *track = findTrack(fixture.project(), fixture.track);
  REQUIRE(track != nullptr);
  // Two beats in repitch mode: 48000 frames at 120 beats per minute.
  Clip clip = makeAudioClip(fixture.media, beat(0), beats(2));
  std::get<AudioContent>(clip.content).stretchMode = StretchMode::Repitch;
  const ClipId once = fixture.add<ObjectKind::Clip>(AddClip{
      .container = track->slots.at(0).id,
      .clip = clip,
  });
  fixture.setTempo(15'000);
  fixture.engine.openManualDevice({.sampleRate = sampleRate, .blockSize = 512});
  fixture.engine.play();
  using Kind = internal::PlayerCue::Kind;
  CHECK(fixture.player().cue(
      {.kind = Kind::Slot, .clip = once, .frame = 0, .origin = std::nullopt}));
  // At 150 beats per minute two beats are 38400 frames. After 9216 of them
  // (0.48 beats) the tempo goes back to 120: the 1.52 beats left take 36480
  // frames, so the clip ends 45696 frames into what is heard.
  AudioBuffer heard = fixture.engine.process(9'216);
  fixture.setTempo(12'000);
  append(heard, fixture.engine.process(50'000));
  const auto &played = heard.channels.at(0);
  const std::int64_t end = 9'216 + 36'480;
  CHECK(!silent(played, end - 200, end - fade));
  CHECK(silent(played, end, 59'216));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a slot clip edited while it plays goes on as it is now",
          "[projection][player]") {
  PlayerFixture fixture("projection-player-cue-edit",
                        noise(2, 96'000, sampleRate, 15));
  fixture.add<ObjectKind::Scene>(AddScene{.name = "A", .index = 0});
  const Track *track = findTrack(fixture.project(), fixture.track);
  REQUIRE(track != nullptr);
  Clip clip = makeAudioClip(fixture.media, beat(0), beats(4));
  clip.loop = {.enabled = true, .start = beat(0), .length = beats(4)};
  const ClipId looped = fixture.add<ObjectKind::Clip>(AddClip{
      .container = track->slots.at(0).id,
      .clip = clip,
  });
  fixture.engine.openManualDevice({.sampleRate = sampleRate, .blockSize = 512});
  fixture.engine.play();
  using Kind = internal::PlayerCue::Kind;
  CHECK(fixture.player().cue({.kind = Kind::Slot,
                              .clip = looped,
                              .frame = 0,
                              .origin = std::nullopt}));
  AudioBuffer heard = fixture.engine.process(10'240);
  // Half the level from frame 10240: the old voice fades out as the new one,
  // at the same place in the clip, fades in.
  fixture.set(looped, GainValue{-6.020'599'913'279'624});
  append(heard, fixture.engine.process(10'000));
  const auto &played = heard.channels.at(0);
  const auto &file = fixture.file.channels.at(0);
  float worst = 0.0F;
  for (std::size_t frame = 10'240 + fade; frame < 20'240; ++frame) {
    worst =
        std::max(worst, std::abs(played.at(frame) - (0.5F * file.at(frame))));
  }
  // Tolerance: the gain is applied in single precision.
  CHECK(worst < 1e-6F);
  CHECK(fixture.player().activeVoices() == 1);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("plans published between two blocks are all taken into account",
          "[projection][player]") {
  EngineFixture fixture("projection-player-plans-between");
  const ByHand hand(fixture);
  auto &player = *hand.player;
  const auto level = [&fixture](const char *name, float value) {
    AudioBuffer audio;
    audio.sampleRate = sampleRate;
    audio.channels.assign(2, std::vector<float>(48'000, value));
    return openFile(fixture.scratch / name, audio);
  };
  const auto half = level("half.wav", 0.5F);
  const auto quarter = level("quarter.wav", 0.25F);
  const auto clipOf = [](std::uint64_t id) {
    return plannedClip(id, 0, 1'000'000);
  };
  // Clip 1 reads the half-level file.
  player.publish(std::make_shared<const internal::TrackPlan>(
      1, sampleRate, Clips{clipOf(1)}, Clips{}, Files{half}, Files{}, nullptr));
  std::ignore = hand.block(0);
  // Between two blocks clip 1 goes and clip 2, on the quarter-level file,
  // comes, in several plans one after the other. The plans are made alike,
  // so that a new one may well take the place in memory of one freed
  // before it.
  for (std::uint64_t number = 2; number <= 5; ++number) {
    player.publish(std::make_shared<const internal::TrackPlan>(
        number, sampleRate, Clips{clipOf(2)}, Clips{}, Files{quarter},
        Files{half}, nullptr));
  }
  std::ignore = hand.block(512);
  const auto after = hand.block(1'024);
  // Only clip 2 sounds once the fades are done.
  CHECK(after.at(100) == 0.25F);
  CHECK(player.activeVoices() == 1);
}

TEST_CASE("a stretcher takes any jump of speed inside its range without "
          "allocating",
          "[projection][player][realtime]") {
  // Aimed at RealtimeSanitizer: the blocks run in a real-time context, and
  // any allocation in the stretcher halts the test.
  EngineFixture fixture("projection-player-stretch-jumps");
  const ByHand hand(fixture);
  auto &player = *hand.player;
  const auto file = openFile(fixture.scratch / "noise.wav",
                             noise(2, 480'000, sampleRate, 31));
  const auto pool = std::make_shared<internal::StretcherPool>(sampleRate, 1);
  const auto planAt = [&](std::uint64_t number, double rate,
                          double pitchRatio) {
    internal::ClipPlan clip =
        plannedClip(1, 0, 100'000'000, internal::Rendering::Stretched);
    clip.stream = {.first = 0, .regionEnd = 480'000};
    clip.playback.rate = rate;
    clip.playback.pitchRatio = pitchRatio;
    clip.playback.stretchTempo = std::clamp(rate / pitchRatio, 0.125, 8.0);
    return std::make_shared<const internal::TrackPlan>(
        number, sampleRate, Clips{clip}, Clips{}, Files{file}, Files{file},
        pool);
  };
  struct Jump {
    double fromRate;
    double toRate;
    double pitchRatio;
  };
  std::uint64_t number = 0;
  std::int64_t frame = 0;
  for (const Jump jump : {
           Jump{.fromRate = 8.0, .toRate = 0.125, .pitchRatio = 1.0},
           Jump{.fromRate = 0.125, .toRate = 8.0, .pitchRatio = 1.0},
           Jump{.fromRate = 2.0, .toRate = 0.5, .pitchRatio = 0.25},
       }) {
    CAPTURE(jump.fromRate, jump.toRate, jump.pitchRatio);
    // Settle at the first speed, then jump, then play on.
    player.publish(planAt(++number, jump.fromRate, jump.pitchRatio));
    for (int block = 0; block < 40; ++block, frame += 512) {
      std::ignore = hand.block(frame);
    }
    player.publish(planAt(++number, jump.toRate, jump.pitchRatio));
    for (int block = 0; block < 40; ++block, frame += 512) {
      std::ignore = hand.block(frame);
    }
    CHECK(player.activeVoices() >= 1);
    // A fresh voice for the next jump.
    player.publish(std::make_shared<const internal::TrackPlan>(
        ++number, sampleRate, Clips{}, Clips{}, Files{file}, Files{file},
        pool));
    for (int block = 0; block < 2; ++block, frame += 512) {
      std::ignore = hand.block(frame);
    }
  }
}

TEST_CASE("a stretched clip keeps to its time within a centred window",
          "[projection][player]") {
  // Noise with a quiet rising line that says where in the file playback is
  // (markedNoise), ten seconds long. The clip's markers say 120 beats per
  // minute.
  constexpr std::size_t frames = 480'000;
  PlayerFixture fixture("projection-player-stretch-timing",
                        markedNoise(frames));
  struct Case {
    std::int32_t hundredths;
    double earliestMs;
    double latestMs;
  };
  // The stretcher plays each sequence of the file (40 to 90 ms) at the
  // file's own speed and joins it where it fits best within a seek window,
  // so the material swings around its nominal place by the window and by a
  // sequence times the change of speed: about 25 ms in all from 0.9 to 1.6
  // times the speed, 45 ms at 0.75 and over 100 ms at 0.5 (stretcher.hpp,
  // "Alignment"). Measured, in milliseconds of output, earliest to latest:
  //
  //   bpm   speed   before centring   centred
  //    60    0.5     -116 to  -2      -61 to +46
  //    90    0.75     -47 to  -1      -25 to +16
  //   108    0.9      -28 to   0      -19 to  +3
  //   125    1.04     -16 to  +2      -16 to  +2 (no room to move)
  //   150    1.25     -11 to +11      -11 to +11
  //   192    1.6       -5 to +16      -10 to +13
  //
  // The tolerance is the measured window and 2 ms; and the middle of the
  // window, which was 24 ms early at 90 bpm, stays within 8 ms.
  for (const Case testCase : {
           Case{.hundredths = 6'000, .earliestMs = -63.0, .latestMs = 48.0},
           Case{.hundredths = 9'000, .earliestMs = -27.0, .latestMs = 18.0},
           Case{.hundredths = 10'800, .earliestMs = -21.0, .latestMs = 5.0},
           Case{.hundredths = 12'500, .earliestMs = -18.0, .latestMs = 4.5},
           Case{.hundredths = 15'000, .earliestMs = -13.5, .latestMs = 13.5},
           Case{.hundredths = 19'200, .earliestMs = -12.5, .latestMs = 15.0},
       }) {
    CAPTURE(testCase.hundredths);
    fixture.setTempo(testCase.hundredths);
    Clip clip = makeAudioClip(fixture.media, beat(0), beats(20));
    auto &audio = std::get<AudioContent>(clip.content);
    audio.region = {.start = 0, .end = 480'000};
    audio.warp.markers = {
        {.sample = 0, .tick = beat(0)},
        {.sample = 480'000, .tick = beat(20)},
    };
    const ClipId id = fixture.addClip(fixture.track, clip);
    const double speed = testCase.hundredths / 12'000.0;
    const auto heard = fixture.playFromStart(sampleRate, 150'000);
    // The first frame is the file's first frame.
    CHECK(heard.channels.at(0).at(0) == 0.0F);
    double early = 0.0;
    double late = 0.0;
    for (std::size_t frame = fade; frame < 150'000; ++frame) {
      // Where the material heard on this frame belongs, against this frame.
      const double belongs =
          static_cast<double>(heard.channels.at(0).at(frame)) / markScale *
          static_cast<double>(frames) / speed;
      const double offsetMs =
          (static_cast<double>(frame) - belongs) / sampleRate * 1'000.0;
      early = std::min(early, offsetMs);
      late = std::max(late, offsetMs);
    }
    CAPTURE(early, late);
    CHECK(early >= testCase.earliestMs);
    CHECK(late <= testCase.latestMs);
    CHECK(std::abs((early + late) / 2.0) <= 8.0);
    fixture.edit(RemoveClip{.clip = id});
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a change of gain while a stretched clip plays ramps it in place",
          "[projection][player]") {
  PlayerFixture fixture("projection-player-gain",
                        noise(2, 96'000, sampleRate, 51));
  fixture.setTempo(9'000);
  const ClipId clip = fixture.clipAt(beat(0), beats(4));
  // What the clip plays without the change.
  const AudioBuffer plain = fixture.playFromStart(sampleRate, 40'000);
  AudioBuffer heard = fixture.playFromStart(sampleRate, 10'240);
  fixture.set(clip, GainValue{-6.0});
  // The same voice plays on: no release, no second voice.
  append(heard, fixture.engine.process(512));
  CHECK(fixture.player().activeVoices() == 1);
  append(heard, fixture.engine.process(40'000 - 10'752));
  const auto &played = heard.channels.at(0);
  const auto &before = plain.channels.at(0);
  const auto ratio = static_cast<float>(std::pow(10.0, -6.0 / 20.0));
  // Unchanged up to the change, then a ramp over the edge fade from the
  // old level to the new one, and from there the same material, the
  // stretcher not restarted, at the new level.
  // Tolerance: single-precision products.
  for (std::size_t frame = fade; frame < 10'240; ++frame) {
    REQUIRE(played.at(frame) == before.at(frame));
  }
  for (std::int64_t k = 0; k < fade; ++k) {
    const auto frame = static_cast<std::size_t>(10'240 + k);
    const float step = (static_cast<float>(k) + 0.5F) / fade;
    const float level = 1.0F + ((ratio - 1.0F) * step);
    REQUIRE(std::abs(played.at(frame) - (before.at(frame) * level)) < 1e-5F);
  }
  for (std::size_t frame = 10'240 + fade; frame < 40'000; ++frame) {
    REQUIRE(std::abs(played.at(frame) - (before.at(frame) * ratio)) < 1e-5F);
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("waiting cues can be cleared or replaced, follow a change of "
          "tempo, and wait for their clip's plan",
          "[projection][player]") {
  using Kind = internal::PlayerCue::Kind;
  EngineFixture fixture("projection-player-cue-queue");
  const ByHand hand(fixture);
  auto &player = *hand.player;
  const auto file = openFile(fixture.scratch / "half.wav", [] {
    AudioBuffer audio;
    audio.sampleRate = sampleRate;
    audio.channels.assign(2, std::vector<float>(48'000, 0.5F));
    return audio;
  }());
  internal::ClipPlan looped = plannedClip(5, 0, internal::endless);
  looped.inSlot = true;
  looped.stream.loopStart = 0;
  looped.stream.loopEnd = 48'000;
  looped.stream.loopLead = 48'000;
  looped.stream.loopLength = 48'000;
  const auto planWith = [&](std::uint64_t number, Clips slots) {
    return std::make_shared<const internal::TrackPlan>(
        number, sampleRate, Clips{}, std::move(slots), Files{file}, Files{file},
        nullptr);
  };
  const auto slotAt = [](std::int64_t frame) {
    return internal::PlayerCue{
        .kind = Kind::Slot,
        .clip = ClipId{5},
        .frame = frame,
        .origin = std::nullopt,
    };
  };
  player.publish(planWith(1, Clips{looped}));

  SECTION("cleared: nothing waits") {
    CHECK(player.cue(slotAt(1'024)));
    player.clearCues();
    for (std::int64_t frame = 0; frame < 4'096; frame += 512) {
      CHECK(silent(hand.block(frame), 0, 512));
    }
  }
  SECTION("replaced: only the new ones wait") {
    CHECK(player.cue(slotAt(1'024)));
    const std::array replacement{slotAt(2'560)};
    CHECK(player.replaceCues(replacement));
    for (std::int64_t frame = 0; frame < 2'560; frame += 512) {
      CHECK(silent(hand.block(frame), 0, 512));
    }
    CHECK(!silent(hand.block(2'560), 0, 512));
    // More than fit: refused, and what waits stays.
    CHECK(player.cue({.kind = Kind::Silence,
                      .clip = ClipId{},
                      .frame = 4'096,
                      .origin = std::nullopt}));
    std::vector<internal::PlayerCue> many(
        internal::AudioPlayerPlugin::cueCount + 1, slotAt(5'000));
    CHECK(!player.replaceCues(many));
    std::ignore = hand.block(3'072);
    std::ignore = hand.block(3'584);
    CHECK(silent(hand.block(4'096), 32, 512));
  }
  SECTION("full, and then the tempo changes: every waiting cue keeps its "
          "musical place") {
    // Sixteen cues, a slot launch and silence by turns, every 1024 frames
    // from 5120; a seventeenth does not fit.
    for (std::size_t index = 0; index < internal::AudioPlayerPlugin::cueCount;
         ++index) {
      const auto frame = 5'120 + (static_cast<std::int64_t>(index) * 1'024);
      CHECK(player.cue(index % 2 == 0
                           ? slotAt(frame)
                           : internal::PlayerCue{.kind = Kind::Silence,
                                                 .clip = ClipId{},
                                                 .frame = frame,
                                                 .origin = std::nullopt}));
    }
    CHECK(!player.cue(slotAt(100'000)));
    for (std::int64_t frame = 0; frame < 4'096; frame += 512) {
      std::ignore = hand.block(frame);
    }
    // The tempo halves: the playhead's frame for the same place doubles,
    // from 4096 to 8192, and so do the cues' frames: the first launch is at
    // 10240 now, not at once.
    CHECK(silent(hand.block(8'192), 0, 512));
    CHECK(silent(hand.block(8'704), 0, 512));
    CHECK(silent(hand.block(9'216), 0, 512));
    CHECK(silent(hand.block(9'728), 0, 512));
    const auto launched = hand.block(10'240);
    CHECK(launched.at(0) < 0.5F);
    CHECK(launched.at(100) == 0.5F);
    // Silence from 12288 (6144 before), the next launch at 14336.
    std::ignore = hand.block(10'752);
    std::ignore = hand.block(11'264);
    std::ignore = hand.block(11'776);
    std::ignore = hand.block(12'288);
    CHECK(silent(hand.block(12'800), 0, 512));
    std::ignore = hand.block(13'312);
    std::ignore = hand.block(13'824);
    CHECK(!silent(hand.block(14'336), 100, 512));
  }
  SECTION("blocks the player plays nothing in are not a change of tempo: "
          "waiting cues stay") {
    std::ignore = hand.block(0);
    std::ignore = hand.block(512);
    CHECK(player.cue(slotAt(3'072)));
    // A plan for another rate: the player plays nothing for two blocks.
    player.publish(std::make_shared<const internal::TrackPlan>(
        2, 44'100.0, Clips{}, Clips{looped}, Files{file}, Files{file},
        nullptr));
    CHECK(silent(hand.block(1'024), 0, 512));
    CHECK(silent(hand.block(1'536), 0, 512));
    player.publish(planWith(3, Clips{looped}));
    CHECK(silent(hand.block(2'048), 0, 512));
    // The playhead went on from 1024 to 2048 while the player skipped
    // blocks; the cue keeps its frame and launches on it.
    CHECK(silent(hand.block(2'560), 0, 512));
    const auto launched = hand.block(3'072);
    CHECK(player.activeVoices() == 1);
    CHECK(launched.at(100) == 0.5F);
  }
  SECTION("of cues already due when a block starts, the last one holds") {
    std::ignore = hand.block(0);
    // Launches and stops, all past: the last says silence, and nothing of
    // the launches before it is heard.
    for (const std::int64_t frame : {100, 200, 300, 400}) {
      CHECK(player.cue(frame % 200 == 100
                           ? slotAt(frame)
                           : internal::PlayerCue{.kind = Kind::Silence,
                                                 .clip = ClipId{},
                                                 .frame = frame,
                                                 .origin = std::nullopt}));
    }
    CHECK(silent(hand.block(512), 0, 512));
    CHECK(player.activeVoices() == 0);
    // The last a launch: it plays from the block's start.
    CHECK(player.cue({.kind = Kind::Silence,
                      .clip = ClipId{},
                      .frame = 600,
                      .origin = std::nullopt}));
    CHECK(player.cue(slotAt(700)));
    const auto played = hand.block(1'024);
    CHECK(player.activeVoices() == 1);
    CHECK(played.at(0) < 0.5F);
    CHECK(played.at(100) == 0.5F);
  }
  SECTION("a jump from or to the start says nothing of the tempo: waiting "
          "cues stay") {
    std::ignore = hand.block(-512);
    CHECK(player.cue(slotAt(2'048)));
    // From 0 (where the last block ended) to 1024.
    CHECK(silent(hand.block(1'024), 0, 512));
    // From 1536 back to -512.
    CHECK(silent(hand.block(-512), 0, 512));
    for (std::int64_t frame = 0; frame < 2'048; frame += 512) {
      CHECK(silent(hand.block(frame), 0, 512));
    }
    CHECK(!silent(hand.block(2'048), 100, 512));
  }
  SECTION("a waiting clip that would have ended by the time its plan comes "
          "does not start") {
    internal::ClipPlan once = plannedClip(5, 0, 256);
    once.inSlot = true;
    player.publish(planWith(2, Clips{}));
    CHECK(player.cue(slotAt(1'024)));
    std::ignore = hand.block(1'024);
    CHECK(player.waitingSlotClip() == ClipId{5});
    player.publish(planWith(3, Clips{once}));
    CHECK(silent(hand.block(2'048), 0, 512));
    CHECK(player.waitingSlotClip() == ClipId{});
    CHECK(player.activeVoices() == 0);
  }
  SECTION("a slot cue for a clip its plan does not hold yet waits for it") {
    player.publish(planWith(2, Clips{}));
    CHECK(player.cue(slotAt(1'024)));
    std::ignore = hand.block(512);
    CHECK(player.waitingSlotClip() == ClipId{});
    CHECK(silent(hand.block(1'024), 0, 512));
    // The scheduler can see it waiting.
    CHECK(player.waitingSlotClip() == ClipId{5});
    // The plan with the clip comes: it starts in the next block, where it
    // would be by then had it started on its frame.
    player.publish(planWith(3, Clips{looped}));
    const auto late = hand.block(1'536);
    CHECK(player.waitingSlotClip() == ClipId{});
    CHECK(player.activeVoices() == 1);
    CHECK(late.at(0) < 0.5F);
    CHECK(late.at(100) == 0.5F);
    // Another cue ends the wait.
    player.publish(planWith(4, Clips{}));
    CHECK(player.cue(slotAt(2'048)));
    std::ignore = hand.block(2'048);
    CHECK(player.waitingSlotClip() == ClipId{5});
    CHECK(player.cue({.kind = Kind::Arrangement,
                      .clip = ClipId{},
                      .frame = 2'560,
                      .origin = std::nullopt}));
    std::ignore = hand.block(2'560);
    CHECK(player.waitingSlotClip() == ClipId{});
    player.publish(planWith(5, Clips{looped}));
    std::ignore = hand.block(3'072);
    CHECK(silent(hand.block(3'584), 0, 512));
  }
  player.baseClassDeinitialise();
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("every file a plan maps has its pages loaded off the main and "
          "audio threads",
          "[projection][player]") {
  PlayerFixture fixture("projection-player-prefault",
                        noise(2, 96'000, sampleRate, 61));
  writeWav(fixture.scratch / "media" / "other.wav",
           noise(2, 48'000, sampleRate, 62));
  const MediaId other =
      fixture.add<ObjectKind::Media>(AddMedia{makeMedia("media/other.wav")});
  const auto &prefaulter =
      internal::TracktionAccess::projection(fixture.engine).prefaulter();
  CHECK(prefaulter.requested().empty());
  fixture.clipAt(beat(0), beats(4));
  std::ignore =
      fixture.addClip(fixture.track, makeAudioClip(other, beat(4), beats(2)));
  // A second clip of the same file maps nothing new.
  fixture.clipAt(beat(8), beats(4));
  const std::vector<std::filesystem::path> expected{
      fixture.scratch / "media" / "file.wav",
      fixture.scratch / "media" / "other.wav",
  };
  const auto normal = [](const std::filesystem::path &path) {
    return path.lexically_normal();
  };
  const auto asked = prefaulter.requested();
  REQUIRE(asked.size() == expected.size());
  for (std::size_t index = 0; index < expected.size(); ++index) {
    CHECK(normal(asked.at(index)) == normal(expected.at(index)));
  }
  // Played on the thread that processes the device here; the pages are
  // loaded on another.
  std::ignore = fixture.playFromStart(sampleRate, 4'096);
  prefaulter.waitUntilIdle();
  const auto done = prefaulter.done();
  REQUIRE(done.size() == expected.size());
  for (const auto &each : done) {
    CHECK(each.thread != std::this_thread::get_id());
    CHECK(each.thread != std::thread::id{});
  }
  CHECK(done.front().thread == done.back().thread);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a stretcher is made for its whole range at once, and a file's "
          "pages are read one frame each",
          "[projection][player]") {
  // Sizing (stretcher.hpp): what TDStretch's own figures give at 48 kHz.
  internal::Stretcher stretcher(48'000.0, internal::maxStretchTempo);
  CHECK(stretcher.capacity().input == 13'904);
  CHECK(stretcher.capacity().output == 20'352);
  // At the file's own speed nothing is ahead of its place: no pre-roll.
  CHECK(stretcher.restart(1.0) == 0);
  // Slower, the material runs ahead: some, at most a sequence.
  const std::int64_t slower = stretcher.restart(0.75);
  CHECK(slower > 0);
  CHECK(slower < 4'800);

  const EngineFixture fixture("projection-player-pages");
  // 32-bit stereo: 8 bytes a frame, 512 frames to a 4096-byte page.
  const auto file = openFile(fixture.scratch / "pages.wav",
                             noise(2, 100'000, sampleRate, 71));
  CHECK(file->framesPerPage() == 512);
  // Every 512th frame from the first, and the last.
  CHECK(file->prefault(std::stop_token{}) == 196 + 1);
  const std::stop_source stopped;
  stopped.request_stop();
  CHECK(file->prefault(stopped.get_token()) == 0);
  CHECK(fixture.assertions.count() == 0);
}
