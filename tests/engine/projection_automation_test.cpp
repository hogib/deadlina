// SPDX-License-Identifier: GPL-3.0-or-later
//
// Automation played through the projection (docs/design/06, "Automation";
// 09, "Delay compensation", rule 2). A track plays a file whose every sample
// is 1, so what comes out is the gain of the path, frame by frame.
#include <catch2/catch_test_macros.hpp>

#include "lina/dsp/levels.hpp"
#include "lina/engine/internal/audio_player.hpp"
#include "lina/engine/internal/mixing.hpp"
#include "lina/engine/internal/tracktion_access.hpp"
#include "projection_fixture.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

using namespace lina::engine;
using namespace lina::engine::testing;
using namespace lina::model;
using lina::model::testing::beat;
using lina::model::testing::beats;
using lina::model::testing::makeAudioClip;
using lina::model::testing::makeMedia;

namespace {

constexpr double rate = 48'000.0;
/// At 120 beats a minute.
constexpr std::int64_t beatFrames = 24'000;
/// The fade at the start of the clip.
constexpr std::size_t faded = 96;

struct AutomationFixture : ProjectionFixture {
  explicit AutomationFixture(std::string_view name) : ProjectionFixture(name) {
    AudioBuffer ones;
    ones.sampleRate = rate;
    ones.channels.assign(2, std::vector<float>(8 * beatFrames, 1.0F));
    writeWav(scratch / "media" / "ones.wav", ones);
    media = add<ObjectKind::Media>(AddMedia{makeMedia("media/ones.wav")});
    track = addTrack(TrackKind::Audio);
    addClip(track, makeAudioClip(media, beat(0), beats(8)));
  }

  EnvelopeId automate(TrackId on, AutomationTarget target,
                      std::vector<AutomationPoint> points) {
    return add<ObjectKind::Envelope>(AddEnvelope{
        .track = on,
        .envelope =
            {
                .id = {},
                .target = std::move(target),
                .points = std::move(points),
            },
    });
  }
  EnvelopeId volume(TrackId on, std::vector<AutomationPoint> points) {
    return automate(on, MixerTarget{MixerParameter::Volume}, std::move(points));
  }

  AudioBuffer render(std::int64_t frames, int blockSize = 512,
                     double sampleRate = rate) {
    return engine.renderOffline({
        .format = {.sampleRate = sampleRate, .blockSize = blockSize},
        .startFrame = 0,
        .frameCount = frames,
    });
  }

  [[nodiscard]] std::uint64_t graphs() const {
    return internal::TracktionAccess::projection(
               const_cast<Engine &>(engine)) // NOLINT
        .tracks()
        .at(track)
        .player->graphsPrepared();
  }

  MediaId media;
  TrackId track;
};

double dbOf(float gain) { return 20.0 * std::log10(static_cast<double>(gain)); }

/// The largest change from one frame to the next.
float steepest(const std::vector<float> &samples, std::size_t from) {
  float worst = 0.0F;
  for (std::size_t frame = from + 1; frame < samples.size(); ++frame) {
    worst =
        std::max(worst, std::abs(samples.at(frame) - samples.at(frame - 1)));
  }
  return worst;
}

} // namespace

TEST_CASE("the volume follows its envelope on the exact frame, in every "
          "block size",
          "[projection][automation]") {
  AutomationFixture fixture("automation-volume");
  fixture.volume(fixture.track, {
                                    {.time = beat(1), .value = 0.0},
                                    {.time = beat(3), .value = -24.0},
                                });
  const auto audio = fixture.render(4 * beatFrames);
  const auto &left = audio.channels.at(0);
  CHECK(left.at(beatFrames) == 1.0F);
  CHECK(std::abs(dbOf(left.at(2 * beatFrames)) + 12.0) < 1e-4);
  CHECK(left.at(3 * beatFrames) ==
        static_cast<float>(lina::dsp::gainFromDb(-24)));
  // The clip fades out over its last frames.
  CHECK(left.at((4 * beatFrames) - 1'000) == left.at(3 * beatFrames));
  // Tolerance: none.
  for (const int block : {64, 100, 4'096}) {
    CAPTURE(block);
    CHECK(fixture.render(4 * beatFrames, block).channels == audio.channels);
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("an envelope keeps its musical place at another tempo and rate",
          "[projection][automation]") {
  AutomationFixture fixture("automation-tempo");
  fixture.volume(fixture.track, {
                                    {.time = beat(0), .value = 0.0},
                                    {.time = beat(2), .value = -20.0},
                                });
  fixture.setTempo(6'000);
  // One beat is one second now.
  const auto slow = fixture.render(48'001);
  CHECK(std::abs(dbOf(slow.channels.at(0).at(48'000)) + 10.0) < 1e-3);
  const auto other = fixture.render(44'101, 512, 44'100.0);
  CHECK(std::abs(dbOf(other.channels.at(0).at(44'100)) + 10.0) < 1e-3);
}

TEST_CASE("pan and volume are automated together, a step without a click",
          "[projection][automation]") {
  AutomationFixture fixture("automation-pan");
  fixture.automate(
      fixture.track, MixerTarget{MixerParameter::Pan},
      {{.time = beat(1), .value = 0.0}, {.time = beat(1), .value = -1.0}});
  fixture.volume(fixture.track, {
                                    {.time = beat(2), .value = 0.0},
                                    {.time = beat(2), .value = silenceDb},
                                });
  const auto audio = fixture.render(3 * beatFrames);
  const auto &left = audio.channels.at(0);
  const auto &right = audio.channels.at(1);
  CHECK(right.at(beatFrames) == 1.0F);
  CHECK(right.at(beatFrames + 240) == 0.0F);
  CHECK(std::abs(left.at(beatFrames + 240) - std::sqrt(2.0F)) < 1e-6F);
  CHECK(left.at((2 * beatFrames) + 240) == 0.0F);
  CHECK(steepest(left, faded) < 0.0062F);
  CHECK(steepest(right, faded) < 0.0062F);
}

TEST_CASE("sends follow their envelopes, and the others of the track and its "
          "direct output stay as they are",
          "[projection][automation]") {
  AutomationFixture fixture("automation-send");
  const TrackId first = fixture.addTrack(TrackKind::Return);
  const TrackId second = fixture.addTrack(TrackKind::Return);
  fixture.set(fixture.track, SendValue{{.target = first, .levelDb = -6.0}});
  fixture.set(fixture.track, SendValue{{.target = second, .levelDb = -12.0}});
  const auto steady = fixture.render(4'000).channels.at(0);
  const float unmoved = steady.back();
  const EnvelopeId envelope =
      fixture.automate(fixture.track, SendTarget{first},
                       {
                           {.time = beat(1), .value = silenceDb},
                           {.time = beat(1), .value = 0.0},
                           {.time = beat(2), .value = -20.0},
                       });
  const auto all = fixture.render(3 * beatFrames);
  const auto &left = all.channels.at(0);
  const auto other = static_cast<float>(lina::dsp::gainFromDb(-12.0));
  // Tolerance: one part in a million, of the sums.
  CHECK(std::abs(left.at(1'000) - (1.0F + other)) < 3e-6F);
  CHECK(std::abs(left.at(beatFrames + 240) -
                 (1.0F + other +
                  static_cast<float>(lina::dsp::gainFromDb(-0.2)))) < 1e-3F);
  CHECK(std::abs(left.at(2 * beatFrames) - (1.1F + other)) < 3e-6F);
  CHECK(steepest(left, faded) < 0.0062F);
  CHECK(fixture.render(3 * beatFrames, 100).channels == all.channels);
  // Soloed, the return with the automated send is heard alone.
  fixture.set(first, SoloValue{true});
  CHECK(std::abs(fixture.render(3 * beatFrames).channels.at(0).back() - 0.1F) <
        1e-6F);
  fixture.set(first, SoloValue{false});
  fixture.edit(RemoveEnvelope{envelope});
  CHECK(fixture.render(4'000).channels.at(0).back() == unmoved);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("return tracks and the master are automated as other tracks are",
          "[projection][automation]") {
  AutomationFixture fixture("automation-returns");
  const TrackId back = fixture.addTrack(TrackKind::Return);
  fixture.set(fixture.track, SendValue{{.target = back, .levelDb = 0.0}});
  fixture.volume(back, {
                           {.time = beat(1), .value = silenceDb},
                           {.time = beat(1), .value = -20.0},
                       });
  fixture.volume(
      fixture.project().master.id,
      {{.time = beat(2), .value = 0.0}, {.time = beat(2), .value = 6.0}});
  const auto left = fixture.render(3 * beatFrames).channels.at(0);
  CHECK(left.at(beatFrames - 1) == 1.0F);
  CHECK(std::abs(left.at(2 * beatFrames) - 1.1F) < 1e-6F);
  CHECK(std::abs(left.back() -
                 (1.1F * static_cast<float>(lina::dsp::gainFromDb(6.0)))) <
        1e-6F);
}

TEST_CASE("mute and solo hold over automation", "[projection][automation]") {
  AutomationFixture fixture("automation-mute");
  fixture.volume(fixture.track, {{.time = beat(0), .value = -6.0}});
  fixture.set(fixture.track, MuteValue{true});
  const auto muted = fixture.render(4'000).channels.at(0);
  CHECK(std::ranges::all_of(muted, [](float s) { return s == 0.0F; }));
  fixture.set(fixture.track, MuteValue{false});
  CHECK(fixture.render(4'000).channels.at(0).back() ==
        static_cast<float>(lina::dsp::gainFromDb(-6.0)));
}

TEST_CASE("a device's parameter follows its envelope whatever kind of device "
          "it is",
          "[projection][automation]") {
  AutomationFixture fixture("automation-device");
  const DeviceId gain = fixture.addDevice(fixture.track, delayGainDevice(0, 1));
  // The test effect's gain is 4 v - 2.
  const EnvelopeId envelope = fixture.automate(
      fixture.track, DeviceParameterTarget{.device = gain, .parameter = "gain"},
      {{.time = beat(0), .value = 0.5}, {.time = beat(2), .value = 1.0}});
  const auto left = fixture.render(3 * beatFrames).channels.at(0);
  CHECK(std::abs(left.at(beatFrames) - 1.0F) < 1e-5F);
  CHECK(left.back() == 2.0F);
  // Without the envelope the document's value holds again.
  fixture.edit(RemoveEnvelope{envelope});
  CHECK(fixture.render(3 * beatFrames).channels.at(0).back() == 1.0F);
}

TEST_CASE("automation is aligned with audio that devices before it delay",
          "[projection][automation][latency]") {
  constexpr int late = 1'000;
  AutomationFixture fixture("automation-latency");
  fixture.volume(fixture.track, {
                                    {.time = beat(1), .value = 0.0},
                                    {.time = beat(2), .value = -40.0},
                                });
  const auto plain = fixture.render(3 * beatFrames).channels.at(0);
  const DeviceId device =
      fixture.addDevice(fixture.track, lateGainDevice(late, 1.0F));
  // Another track's strip is told the same place in the music though nothing
  // delays it before its own strip.
  const auto delayed = fixture.render(3 * beatFrames).channels.at(0);
  float worst = 0.0F;
  for (std::size_t frame = late + faded; frame < delayed.size(); ++frame) {
    worst =
        std::max(worst, std::abs(delayed.at(frame) - plain.at(frame - late)));
  }
  // Tolerance: none.
  CHECK(worst == 0.0F);

  // The device's own parameter acts on what comes in, before the delay.
  fixture.automate(
      fixture.track,
      DeviceParameterTarget{.device = device, .parameter = "gain"},
      {{.time = beat(1), .value = 0.75}, {.time = beat(1), .value = 0.5}});
  const auto cut = fixture.render(3 * beatFrames).channels.at(0);
  CHECK(cut.at(beatFrames + late - 1) == 1.0F);
  CHECK(cut.at(beatFrames + late) == 0.0F);

  // Everything after the delay is on the same frame: the master.
  fixture.volume(fixture.project().master.id,
                 {
                     {.time = beat(1), .value = silenceDb},
                     {.time = beat(1), .value = silenceDb},
                 });
  const auto silent = fixture.render(beatFrames).channels.at(0);
  CHECK(std::ranges::all_of(silent, [](float s) { return s == 0.0F; }));
}

TEST_CASE("a send is automated in step with a delayed track",
          "[projection][automation][latency]") {
  constexpr int late = 700;
  AutomationFixture fixture("automation-latency-send");
  const TrackId back = fixture.addTrack(TrackKind::Return);
  fixture.addDevice(fixture.track, lateGainDevice(late, 1.0F));
  fixture.automate(
      fixture.track, SendTarget{back},
      {{.time = beat(1), .value = silenceDb}, {.time = beat(1), .value = 0.0}});
  fixture.set(back, SoloValue{true});
  const auto left = fixture.render(2 * beatFrames).channels.at(0);
  CHECK(left.at(beatFrames + late) == 0.0F);
  CHECK(left.at(beatFrames + late + 1) > 0.0F);
  CHECK(left.at(beatFrames + late + 240) == 1.0F);
}

TEST_CASE("moving a point while playing builds no graph, leaves the audio "
          "before it alone and does not click",
          "[projection][automation]") {
  AutomationFixture fixture("automation-edit");
  const EnvelopeId envelope =
      fixture.volume(fixture.track, {
                                        {.time = beat(0), .value = 0.0},
                                        {.time = beat(4), .value = 0.0},
                                    });
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 256});
  fixture.engine.play();
  auto const heard = fixture.engine.process(12'000).channels.at(0);
  const std::uint64_t graphs = fixture.graphs();
  // Far from the playhead: not one sample differs.
  fixture.edit(SetEnvelopePoints{
      .envelope = envelope,
      .points =
          {
              {.time = beat(0), .value = 0.0},
              {.time = beat(4), .value = 0.0},
              {.time = beat(6), .value = -30.0},
          },
  });
  const auto more = fixture.engine.process(12'000).channels.at(0);
  CHECK(std::ranges::all_of(more, [](float s) { return s == 1.0F; }));
  // Under the playhead: to the new value within 5 ms, in a straight line.
  fixture.edit(SetEnvelopePoints{
      .envelope = envelope,
      .points = {{.time = beat(0), .value = -20.0}},
  });
  const auto after = fixture.engine.process(4'096).channels.at(0);
  CHECK(after.front() < 1.0F);
  CHECK(after.front() > 0.99F);
  CHECK(steepest(after, 0) < 0.0038F);
  CHECK(std::abs(after.at(240) - 0.1F) < 1e-7F);
  CHECK(fixture.graphs() == graphs);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a suspended envelope leaves the control where the user put it, "
          "and a render follows it all the same",
          "[projection][automation]") {
  AutomationFixture fixture("automation-suspend");
  const DeviceId gain = fixture.addDevice(fixture.track, delayGainDevice(0, 1));
  const EnvelopeId volume =
      fixture.volume(fixture.track, {{.time = beat(0), .value = -20.0}});
  const EnvelopeId parameter = fixture.automate(
      fixture.track, DeviceParameterTarget{.device = gain, .parameter = "gain"},
      {{.time = beat(0), .value = 1.0}});
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 256});
  fixture.engine.play();
  CHECK(std::abs(fixture.engine.process(1'000).channels.at(0).back() - 0.2F) <
        1e-7F);
  const std::uint64_t graphs = fixture.graphs();
  fixture.engine.setAutomationSuspended({volume, parameter});
  const auto held = fixture.engine.process(1'000).channels.at(0);
  // The strip runs to the document's 0 dB; the device's gain to 1.
  CHECK(held.back() == 1.0F);
  // A hand on the fader.
  fixture.set(fixture.track, VolumeValue{-6.0});
  CHECK(fixture.engine.process(1'000).channels.at(0).back() ==
        static_cast<float>(lina::dsp::gainFromDb(-6.0)));
  fixture.engine.setAutomationSuspended({});
  CHECK(std::abs(fixture.engine.process(1'000).channels.at(0).back() - 0.2F) <
        1e-7F);
  CHECK(fixture.graphs() == graphs);

  fixture.engine.setAutomationSuspended({volume, parameter});
  CHECK(std::abs(fixture.render(1'000).channels.at(0).back() - 0.2F) < 1e-7F);
  // The device open before is as it was: suspended.
  fixture.engine.play();
  CHECK(fixture.engine.process(1'000).channels.at(0).back() ==
        static_cast<float>(lina::dsp::gainFromDb(-6.0)));
}

TEST_CASE("a project starts with no envelope held, whatever was held before",
          "[projection][automation]") {
  AutomationFixture fixture("automation-held-early");
  const EnvelopeId volume =
      fixture.volume(fixture.track, {{.time = beat(0), .value = 0.0}});
  const auto open = fixture.render(beatFrames).channels;
  // A second engine that has no project yet.
  Engine early({.storageFolder = fixture.scratch / "early"});
  early.setAutomationHeld({{.envelope = volume, .value = -20.0}});
  early.setProject(fixture.project(), fixture.scratch);
  early.openManualDevice({.sampleRate = rate, .blockSize = 512});
  early.play();
  CHECK(early.process(beatFrames).channels == open);
}

TEST_CASE("a held envelope keeps its parameter at one value until it is let "
          "go, and a render follows it all the same",
          "[projection][automation]") {
  AutomationFixture fixture("automation-held");
  const DeviceId gain = fixture.addDevice(fixture.track, delayGainDevice(0, 1));
  const EnvelopeId volume =
      fixture.volume(fixture.track, {
                                        {.time = beat(0), .value = 0.0},
                                        {.time = beat(4), .value = -40.0},
                                    });
  const EnvelopeId parameter = fixture.automate(
      fixture.track, DeviceParameterTarget{.device = gain, .parameter = "gain"},
      {
          {.time = beat(0), .value = 0.75},
          {.time = beat(2), .value = 0.5},
      });
  const auto rendered = fixture.render(2 * beatFrames).channels;
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 256});
  fixture.engine.play();
  static_cast<void>(fixture.engine.process(beatFrames));
  const std::uint64_t graphs = fixture.graphs();
  // The device's gain at 1, the strip at -20 dB.
  fixture.engine.setAutomationHeld({
      {.envelope = volume, .value = -20.0},
      {.envelope = parameter, .value = 0.75},
      {.envelope = EnvelopeId{9'999}, .value = 0.0},
  });
  static_cast<void>(fixture.engine.process(512));
  const auto held = fixture.engine.process(2 * beatFrames).channels.at(0);
  CHECK(std::ranges::all_of(
      held, [](float s) { return std::abs(s - 0.1F) < 1e-7F; }));
  CHECK(fixture.graphs() == graphs);

  // Suspended by hand goes before held.
  fixture.engine.setAutomationSuspended({volume});
  CHECK(fixture.engine.process(1'000).channels.at(0).back() == 1.0F);
  fixture.engine.setAutomationSuspended({});
  CHECK(std::abs(fixture.engine.process(1'000).channels.at(0).back() - 0.1F) <
        1e-7F);

  // A render has nothing of it, and playback comes back to it.
  CHECK(fixture.render(2 * beatFrames).channels == rendered);
  fixture.engine.play();
  CHECK(std::abs(fixture.engine.process(1'000).channels.at(0).back() - 0.1F) <
        1e-7F);

  // Let go, the parameters are back on their envelopes without a jump.
  fixture.engine.setAutomationHeld({});
  const auto after = fixture.engine.process(1'000).channels.at(0);
  CHECK(after.back() > 0.8F);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("the meter of an automated strip shows what leaves it",
          "[projection][automation][meters]") {
  AutomationFixture fixture("automation-meter");
  fixture.volume(fixture.track, {{.time = beat(0), .value = -20.0}});
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 256});
  fixture.engine.play();
  static_cast<void>(fixture.engine.process(1'000));
  static_cast<void>(fixture.engine.takeLevels());
  static_cast<void>(fixture.engine.process(1'000));
  const auto levels = fixture.engine.takeLevels();
  const auto strip =
      std::ranges::find(levels, fixture.track, &TrackLevel::track);
  REQUIRE(strip != levels.end());
  CHECK(std::abs(strip->left - 0.1F) < 1e-7F);
  CHECK(std::abs(strip->right - 0.1F) < 1e-7F);
}

TEST_CASE("the first envelope of a send and the last are taken up while "
          "playing without a jump",
          "[projection][automation]") {
  AutomationFixture fixture("automation-send-live");
  const TrackId back = fixture.addTrack(TrackKind::Return);
  fixture.set(fixture.track, SendValue{{.target = back, .levelDb = -6.0}});
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 256});
  fixture.engine.play();
  auto heard = fixture.engine.process(2'048).channels.at(0);
  const auto add = [&heard](const AudioBuffer &audio) {
    heard.insert(heard.end(), audio.channels.at(0).begin(),
                 audio.channels.at(0).end());
  };
  const EnvelopeId envelope = fixture.automate(
      fixture.track, SendTarget{back}, {{.time = beat(0), .value = -6.0}});
  add(fixture.engine.process(2'048));
  fixture.edit(RemoveEnvelope{envelope});
  add(fixture.engine.process(2'048));
  // Tolerance: the engine's send keeps its level in single precision.
  CHECK(steepest(heard, faded) < 1e-6F);
}

TEST_CASE("while stopped an automated strip stands at the value of its place",
          "[projection][automation]") {
  AutomationFixture fixture("automation-stopped");
  fixture.volume(fixture.track, {
                                    {.time = beat(0), .value = 0.0},
                                    {.time = beat(4), .value = -40.0},
                                });
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 256});
  // Starting part-way in is on the envelope from the first frame on, and
  // stays there whatever was played before.
  for (int run = 0; run < 2; ++run) {
    fixture.engine.play(2 * beatFrames);
    const auto left = fixture.engine.process(4'096).channels.at(0);
    CHECK(std::abs(dbOf(left.at(faded)) + 20.0) < 0.1);
    CHECK(steepest(left, faded) < 1e-4F);
    fixture.engine.stop();
    static_cast<void>(fixture.engine.process(1'024));
  }
}

TEST_CASE("during a count-in and while stopped an automated strip holds the "
          "gain of the frame it waits at",
          "[projection][automation]") {
  AutomationFixture fixture("automation-count-in");
  fixture.volume(fixture.track, {
                                    {.time = beat(0), .value = -20.0},
                                    {.time = beat(4), .value = 0.0},
                                });
  // Suspending before anything plays is remembered.
  fixture.engine.setAutomationSuspended({});
  fixture.engine.openManualDevice({.sampleRate = rate, .blockSize = 512});
  // An armed track is what makes a start count in.
  fixture.engine.setRecordingFolder(fixture.scratch / "recordings");
  const TrackId armed = fixture.addTrack(TrackKind::Audio);
  fixture.set(armed, InputValue{AudioInput{.channel = 0, .stereo = false}});
  fixture.set(armed, MonitoringValue{Monitoring::Off});
  fixture.set(armed, ArmedValue{true});
  fixture.engine.setCountIn(CountIn::Bar1);
  fixture.engine.setArrangementRecord(true);
  fixture.engine.play(0);
  const std::int64_t countIn = fixture.engine.playhead().countIn;
  REQUIRE(countIn == 4 * beatFrames);
  std::ignore = fixture.engine.process(countIn);
  // The music starts at the start of its envelope, not a bar into it.
  const auto played = fixture.engine.process(2 * beatFrames).channels.at(0);
  CHECK(std::abs(played.at(faded) - 0.1F) < 1e-3F);
  CHECK(std::abs(played.back() -
                 static_cast<float>(lina::dsp::gainFromDb(-10.0))) < 1e-3F);
  fixture.engine.stop();
  std::ignore = fixture.engine.process(2'000);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("an envelope goes with its device to another track",
          "[projection][automation]") {
  AutomationFixture fixture("automation-device-moves");
  const DeviceId gain = fixture.addDevice(fixture.track, delayGainDevice(0, 1));
  fixture.automate(fixture.track,
                   DeviceParameterTarget{.device = gain, .parameter = "gain"},
                   {{.time = beat(0), .value = 0.5}});
  const TrackId other = fixture.addTrack(TrackKind::Audio);
  fixture.addClip(other, makeAudioClip(fixture.media, beat(0), beats(8)));
  // The other track adds 1, whichever of the two the device is on.
  const float together = fixture.render(1'000).channels.at(0).back();
  fixture.edit(MoveDevice{.device = gain, .track = other, .index = 0});
  CHECK(std::abs(fixture.render(1'000).channels.at(0).back() - together) <
        1e-6F);
  fixture.set(fixture.track, MuteValue{true});
  const float alone = fixture.render(1'000).channels.at(0).back();
  CHECK(std::abs(alone - (together - 1.0F)) < 1e-6F);
}
