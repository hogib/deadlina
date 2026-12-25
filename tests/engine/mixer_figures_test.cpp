// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the interface shows of the mixer, read from the engine while it runs
// (docs/design/09-mixer-routing-and-devices.md): the level that leaves each
// strip, and the delay being compensated ("Delay compensation", rule 4) with
// the metronome's clicks held back by it (rule 2). The manual device is run
// block by block on this thread. At 120 beats per minute and 48 kHz a quarter
// note is 24,000 frames.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/metronome.hpp"
#include "lina/engine/internal/tracktion_access.hpp"
#include "lina/engine/testing/projection_support.hpp"
#include "lina/engine/testing/test_environment.hpp"
#include "lina/engine/testing/test_plugins.hpp"
#include "projection_fixture.hpp"
#include "recording_fixture.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <tuple>
#include <variant>
#include <vector>

using namespace lina::engine;
using namespace lina::engine::testing;
using namespace lina::engine::testing::recording;
using namespace lina::model;
using Catch::Approx;
using lina::model::testing::beat;
using lina::model::testing::beats;
using lina::model::testing::makeMidiClip;
using lina::model::testing::makeNote;

namespace {

/// The frames a delayed device holds its track back by; no whole number of
/// blocks.
constexpr int delay = 1'000;

TrackLevel levelOf(const std::vector<TrackLevel> &levels, TrackId track) {
  const auto found = std::ranges::find(levels, track, &TrackLevel::track);
  REQUIRE(found != levels.end());
  return *found;
}

/// The clicks of `frames` frames of a timeline that starts `late` frames
/// into the buffer, from frame `from` of the timeline.
std::vector<float> clicksOf(std::int64_t frames, std::int64_t late,
                            std::int64_t from = 0,
                            std::int64_t endTicks = INT64_MAX) {
  const internal::ClickPlan plan{
      .time = internal::TimeMap(Tempo{}, sampleRate),
      .signature = TimeSignature{},
      .enabled = true,
      .sounds = std::make_shared<const internal::ClickSounds>(sampleRate),
  };
  std::vector<float> clicks(static_cast<std::size_t>(frames));
  float *start =
      std::span(clicks).subspan(static_cast<std::size_t>(late)).data();
  const std::array<float *, 1> channels{start};
  internal::addClicks(plan, channels, frames - late, from, 0, 0, endTicks);
  return clicks;
}

/// The first frame that is not silent, or -1.
std::int64_t onset(const std::vector<float> &samples) {
  const auto found =
      std::ranges::find_if(samples, [](float s) { return s != 0.0F; });
  return found == samples.end() ? -1 : found - samples.begin();
}

} // namespace

TEST_CASE("every strip tells the highest level since it was last asked",
          "[meters]") {
  Recording fixture("figures-levels");
  CHECK(fixture.engine.takeLevels() ==
        std::vector<TrackLevel>{{.track = fixture.project().master.id}});
  const TrackId tone = fixture.addToneTrack();
  // Full scale for a beat, then nothing.
  fixture.addClip(tone, makeMidiClip(beat(0), beats(4),
                                     {makeNote(69, beat(0), beats(1), 127)}));
  const TrackId silent = fixture.addToneTrack();
  const TrackId effects = fixture.addTrack(TrackKind::Return);
  fixture.set(tone, PanValue{1.0});
  fixture.set(tone, SendValue{{.target = effects, .levelDb = -20.0}});
  fixture.open();
  fixture.engine.play(0);
  fixture.run(quarter);

  auto levels = fixture.engine.takeLevels();
  REQUIRE(levels.size() == 4);
  CHECK(levels.back().track == fixture.project().master.id);
  // Hard to the right: 3 dB over full scale on that side.
  CHECK(levelOf(levels, tone).left == 0.0F);
  CHECK(levelOf(levels, tone).right == Approx(1.4142F).epsilon(0.001));
  CHECK(levelOf(levels, silent) == TrackLevel{.track = silent});
  CHECK(levelOf(levels, effects).right == Approx(0.14142F).epsilon(0.001));
  CHECK(levels.back().right == Approx(1.5556F).epsilon(0.001));

  // A peak is told once: the next blocks are silent.
  fixture.run(4'096);
  std::ignore = fixture.engine.takeLevels();
  fixture.run(4'096);
  levels = fixture.engine.takeLevels();
  CHECK(std::ranges::all_of(levels, [](const TrackLevel &level) {
    return level.left == 0.0F && level.right == 0.0F;
  }));

  // The level is what leaves the strip: volume and mute count.
  fixture.set(tone, VolumeValue{-6.0});
  fixture.engine.play(0);
  fixture.run(4'096);
  CHECK(levelOf(fixture.engine.takeLevels(), tone).right ==
        Approx(0.7088F).epsilon(0.001));
  fixture.set(tone, MuteValue{true});
  fixture.engine.play(0);
  fixture.run(4'096);
  CHECK(levelOf(fixture.engine.takeLevels(), tone).right == 0.0F);
  fixture.set(tone, MuteValue{false});

  // A render shows on no meter.
  fixture.engine.stop();
  fixture.run(512);
  std::ignore = fixture.engine.takeLevels();
  std::ignore = fixture.engine.renderOffline({
      .format = {.sampleRate = sampleRate, .blockSize = 512},
      .startFrame = 0,
      .frameCount = 4'096,
  });
  CHECK(levelOf(fixture.engine.takeLevels(), tone).right == 0.0F);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("the delay compensated is that of the most delayed way through the "
          "mixer",
          "[delay]") {
  Recording fixture("figures-delay");
  const TrackId first = fixture.addToneTrack();
  const TrackId second = fixture.addToneTrack();
  const TrackId effects = fixture.addTrack(TrackKind::Return);
  CHECK(fixture.engine.compensatedDelay() == 0);
  fixture.open();
  fixture.engine.play(0);
  CHECK(fixture.engine.compensatedDelay() == 0);

  // Edits while playing: the figure is up to date when the edit is in.
  const DeviceId latent = fixture.addDevice(first, latentDevice(delay));
  CHECK(fixture.engine.compensatedDelay() == delay);
  fixture.addDevice(second, latentDevice(100));
  CHECK(fixture.engine.compensatedDelay() == delay);
  fixture.addDevice(effects, latentDevice(300));
  CHECK(fixture.engine.compensatedDelay() == delay + 300);
  fixture.addDevice(fixture.project().master.id, latentDevice(7));
  CHECK(fixture.engine.compensatedDelay() == delay + 307);
  fixture.edit(RemoveDevice{latent});
  CHECK(fixture.engine.compensatedDelay() == 407);
  fixture.engine.closeManualDevice();
  CHECK(fixture.engine.compensatedDelay() == 0);
}

TEST_CASE("the metronome is aligned with audio that a device delays",
          "[delay][metronome]") {
  Recording fixture("figures-click");
  // Two tracks that play a note on each beat; one goes through a device
  // that delays it, and says so.
  const auto addBeats = [&fixture](TrackId track, std::int32_t pitch) {
    fixture.addClip(track, makeMidiClip(beat(0), beats(4),
                                        {
                                            makeNote(pitch, beat(0), beats(1)),
                                            makeNote(pitch, beat(2), beats(1)),
                                        }));
  };
  const TrackId plain = fixture.addToneTrack();
  addBeats(plain, 69);
  const TrackId delayed = fixture.addToneTrack();
  addBeats(delayed, 57);
  fixture.addDevice(delayed, latentDevice(delay));
  fixture.open();

  for (const std::int64_t start : {std::int64_t{0}, 2 * quarter}) {
    CAPTURE(start);
    constexpr std::int64_t frames = quarter + (std::int64_t{2} * delay);
    fixture.engine.setMetronome(false);
    fixture.engine.play(start);
    const AudioBuffer music = fixture.run(frames);
    // The notes on the beat the run starts with, both tracks at once.
    CHECK(onset(music.channels.front()) == delay);

    fixture.engine.setMetronome(true);
    fixture.engine.play(start);
    const AudioBuffer heard = fixture.run(frames);
    const auto clicks = clicksOf(frames, delay, start);
    // The first beat's click begins with its sine at zero, a frame after.
    REQUIRE(onset(clicks) == delay + 1);
    for (std::size_t frame = 0; frame < clicks.size(); ++frame) {
      REQUIRE(heard.channels.front().at(frame) ==
              music.channels.front().at(frame) + clicks.at(frame));
    }
    // The playhead shows the frame heard.
    CHECK(fixture.engine.playhead().audibleFrame ==
          fixture.engine.playhead().frame - delay);
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("the count-in's clicks lead into delayed audio without a gap",
          "[delay][metronome]") {
  Recording fixture("figures-count-in");
  const TrackId delayed = fixture.addToneTrack();
  fixture.addDevice(delayed, latentDevice(delay));
  fixture.audioTrack(Monitoring::Off, true);
  fixture.open();
  fixture.engine.setCountIn(CountIn::Bar1);
  fixture.engine.setArrangementRecord(true);
  fixture.engine.setMetronome(true);
  fixture.engine.play(0);
  const AudioBuffer heard = fixture.run(bar + quarter);
  // Beats evenly spaced through the count-in and on into the music, all
  // held back alike.
  std::vector<float> expected = clicksOf(bar + quarter, delay, 0, barTicks);
  const auto music = clicksOf(bar + quarter, bar + delay);
  std::ranges::transform(expected, music, expected.begin(), std::plus{});
  CHECK(heard.channels.front() == expected);
}

TEST_CASE("takes played to the click are placed on the beat whatever is "
          "compensated",
          "[delay][recording]") {
  constexpr std::int64_t inputLatency = 100;
  constexpr std::int64_t outputLatency = 200;
  for (const int late : {0, delay}) {
    CAPTURE(late);
    Recording fixture("figures-takes");
    const TrackId other = fixture.addToneTrack();
    if (late > 0) {
      fixture.addDevice(other, latentDevice(late));
    }
    const TrackId audio = fixture.audioTrack(Monitoring::Off, true);
    const TrackId keys = fixture.addToneTrack();
    fixture.set(keys, InputValue{AllMidiInputs{}});
    fixture.set(keys, ArmedValue{true});
    fixture.set(keys, MonitoringValue{Monitoring::Off});
    fixture.open(inputLatency, outputLatency);
    fixture.engine.setMetronome(true);
    fixture.engine.setArrangementRecord(true);
    fixture.engine.play(0);
    CHECK(fixture.engine.recordLatency().audio ==
          inputLatency + outputLatency + late);
    CHECK(fixture.engine.recordLatency().midi == outputLatency + late);

    // The click of the second beat leaves the engine here; its first frame
    // is a sine's zero.
    constexpr std::int64_t frames = 40'000;
    const std::int64_t click = quarter + late;
    ManualInput played = input(0, frames);
    // Who plays on it is heard an output delay later.
    played.midi.push_back({
        .frame = click + outputLatency,
        .device = "keys",
        .bytes = {0x90, 60, 100},
    });
    const AudioBuffer heard = fixture.engine.process(frames, played);
    fixture.device += frames;
    const auto &left = heard.channels.front();
    const std::vector<float> second(left.begin() + (quarter / 2), left.end());
    CHECK((quarter / 2) + onset(second) == click + 1);
    fixture.engine.stop();
    fixture.run(4'096);

    const auto takes = fixture.takes();
    REQUIRE(takes.size() == 2);
    for (const RecordedTake &take : takes) {
      if (take.track == audio) {
        const auto &recorded = std::get<RecordedAudio>(take.content);
        CHECK(recorded.frames == frames);
        const AudioBuffer file = readWav(recorded.file);
        for (std::int64_t frame = 0; frame < frames; ++frame) {
          REQUIRE(file.channels.front().at(static_cast<std::size_t>(frame)) ==
                  signal(frame + inputLatency + outputLatency + late));
        }
      } else {
        const auto &notes = std::get<MidiContent>(take.content).notes;
        REQUIRE(notes.size() == 1);
        CHECK(notes.front().start == beat(1));
      }
    }
  }
}

TEST_CASE("a take keeps the delay it began with, and the next has the new one",
          "[delay][recording]") {
  Recording fixture("figures-take-change");
  const TrackId other = fixture.addToneTrack();
  fixture.audioTrack(Monitoring::Off, true);
  fixture.open(100, 200);
  fixture.engine.setArrangementRecord(true);
  std::int64_t began = 0;
  for (const std::int64_t late : {std::int64_t{0}, std::int64_t{delay}}) {
    CAPTURE(late);
    fixture.engine.play(0);
    fixture.run(10'000);
    if (late == 0) {
      fixture.addDevice(other, latentDevice(delay));
      CHECK(fixture.engine.recordLatency().audio == 300 + delay);
    }
    fixture.run(10'000);
    fixture.engine.stop();
    fixture.run(4'096);
    const auto takes = fixture.takes();
    REQUIRE(takes.size() == 1);
    const auto &recorded = std::get<RecordedAudio>(takes.front().content);
    REQUIRE(recorded.frames == 20'000);
    const AudioBuffer file = readWav(recorded.file);
    for (std::int64_t frame = 0; frame < recorded.frames; ++frame) {
      REQUIRE(file.channels.front().at(static_cast<std::size_t>(frame)) ==
              signal(began + frame + 300 + late));
    }
    began = fixture.device;
  }
}

TEST_CASE("stopping during the count-in silences the clicks still to come",
          "[delay][metronome]") {
  for (const int late : {0, delay}) {
    CAPTURE(late);
    Recording fixture("figures-count-in-stop");
    const TrackId other = fixture.addToneTrack();
    if (late > 0) {
      fixture.addDevice(other, latentDevice(late));
    }
    fixture.audioTrack(Monitoring::Off, true);
    fixture.open();
    fixture.engine.setCountIn(CountIn::Bar1);
    fixture.engine.setArrangementRecord(true);
    fixture.engine.play(0);
    CHECK(onset(fixture.run(30'000).channels.front()) == late + 1);
    fixture.engine.stop();
    CHECK(onset(fixture.run(3 * bar).channels.front()) == -1);
    // The next count-in is whole again.
    fixture.engine.play(0);
    CHECK(onset(fixture.run(30'000).channels.front()) == late + 1);
  }
}
