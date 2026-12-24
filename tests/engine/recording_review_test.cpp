// SPDX-License-Identifier: GPL-3.0-or-later
//
// Recording, monitoring and the count-in where takes end early, devices
// change, monitoring stops and tracks are disarmed (docs/design/04, 05, 06,
// 08, 09). Each case was a defect found in review; the manual device is fed a
// known signal as in recording_test.cpp.

#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/metronome.hpp"
#include "lina/engine/internal/recorder.hpp"
#include "lina/engine/internal/tracktion_access.hpp"
#include "lina/engine/testing/projection_support.hpp"
#include "lina/engine/testing/test_plugins.hpp"
#include "projection_fixture.hpp"
#include "recording_fixture.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <variant>
#include <vector>

using namespace lina::engine;
using namespace lina::engine::testing;
using namespace lina::engine::testing::recording;
using namespace lina::model;
using lina::model::testing::beat;
using lina::model::testing::beats;
using lina::model::testing::makeMedia;
using lina::model::testing::makeMidiClip;
using lina::model::testing::makeNote;

namespace {

/// The frames of an audio take, read back from its file.
std::int64_t framesInFile(const RecordedTake &take) {
  const auto *audio = std::get_if<RecordedAudio>(&take.content);
  REQUIRE(audio != nullptr);
  const AudioBuffer file = readWav(audio->file);
  REQUIRE(!file.channels.empty());
  CHECK(static_cast<std::int64_t>(file.channels.front().size()) ==
        audio->frames);
  return audio->frames;
}

/// Starts recording the arrangement on one armed audio track.
TrackId recordingTrack(Recording &fixture) {
  const TrackId track = fixture.audioTrack(Monitoring::Off, true);
  fixture.open();
  fixture.engine.setArrangementRecord(true);
  fixture.engine.play(0);
  fixture.run(20'000);
  return track;
}

/// The one take a cut-short recording leaves: delivered, saying so, and its
/// file as long as what was recorded, less at most `unsent` frames that had
/// not left the audio thread yet.
void checkCutShort(Recording &fixture, std::int64_t frames,
                   std::int64_t unsent = 0) {
  // The engine's last graph lets go of what it ran at the next block.
  fixture.run(512);
  const auto takes = fixture.takes();
  REQUIRE(takes.size() == 1);
  CHECK(!takes.front().problem.empty());
  const std::int64_t delivered = framesInFile(takes.front());
  CHECK(delivered <= frames);
  CHECK(delivered >= frames - unsent);
  CHECK(takes.front().length.ticks ==
        internal::TimeMap(Tempo{}, sampleRate).firstTickFrom(delivered));
  // Nothing more comes of it.
  fixture.run(1'024);
  CHECK(fixture.takes().empty());
}

} // namespace

TEST_CASE("a take whose track goes is delivered as far as it got",
          "[recording][review]") {
  Recording fixture("review-take-track-gone");
  const TrackId track = recordingTrack(fixture);
  fixture.edit(RemoveTrack{.track = track});
  // Its track went while the audio thread still held the last part chunk.
  checkCutShort(fixture, 20'000, internal::AudioChunk::maxFrames);
}

TEST_CASE("a take is delivered as far as it got when the project is set "
          "anew",
          "[recording][review]") {
  Recording fixture("review-take-project-anew");
  recordingTrack(fixture);
  fixture.engine.setProject(fixture.project(), fixture.scratch);
  checkCutShort(fixture, 20'000, internal::AudioChunk::maxFrames);
}

TEST_CASE("a take ends where the device is opened anew, at its rate or "
          "another",
          "[recording][review]") {
  Recording same("review-take-device-same-rate");
  recordingTrack(same);
  same.open();
  same.engine.play(0);
  same.run(30'000);
  same.engine.stop();
  same.run(1'024);
  // The first take ended where its device closed; the second is a take of
  // its own, from the new start.
  const auto takes = same.takes();
  REQUIRE(takes.size() == 2);
  CHECK(framesInFile(takes.at(0)) == 20'000);
  CHECK(!takes.at(0).problem.empty());
  CHECK(framesInFile(takes.at(1)) == 30'000);

  Recording other("review-take-device-other-rate");
  recordingTrack(other);
  other.engine.openManualDevice(
      {.sampleRate = 44'100.0, .blockSize = 512},
      {.inputChannels = 1, .inputLatency = 0, .outputLatency = 0});
  checkCutShort(other, 20'000);
}

TEST_CASE("a render during a take ends it and never feeds it",
          "[recording][review]") {
  for (const double rate : {48'000.0, 44'100.0}) {
    Recording fixture(rate == 48'000.0 ? "review-take-render-same"
                                       : "review-take-render-other");
    recordingTrack(fixture);
    std::ignore = fixture.engine.renderOffline({
        .format = {.sampleRate = rate, .blockSize = 512},
        .startFrame = 0,
        .frameCount = 4'096,
    });
    checkCutShort(fixture, 20'000);
  }
}

TEST_CASE("when live MIDI stops being heard, what it latched is let go",
          "[recording][review][midi]") {
  Recording fixture("review-live-latched");
  const TrackId track = fixture.addToneTrack();
  const DeviceId probeDevice = fixture.addDevice(track, midiProbeDevice());
  fixture.set(track, InputValue{AllMidiInputs{}});
  fixture.set(track, MonitoringValue{Monitoring::On});
  MidiProbe &probe = probeOf(fixture.engine, probeDevice);
  fixture.open();
  fixture.engine.play(0);
  ManualInput played;
  played.midi.push_back(
      {.frame = 10, .device = "keys", .bytes = {0xB0, 64, 127}});
  played.midi.push_back(
      {.frame = 20, .device = "keys", .bytes = {0xE0, 0x00, 0x60}});
  played.midi.push_back(
      {.frame = 30, .device = "keys", .bytes = {0xB0, 66, 100}});
  played.midi.push_back(
      {.frame = 40, .device = "keys", .bytes = {0xB0, 67, 100}});
  played.midi.push_back(
      {.frame = 50, .device = "keys", .bytes = {0xB0, 1, 90}});
  played.midi.push_back(
      {.frame = 60, .device = "keys", .bytes = {0xD0, 80, 0}});
  // A volume change does not latch: it is not reset.
  played.midi.push_back(
      {.frame = 70, .device = "keys", .bytes = {0xB0, 7, 50}});
  std::ignore = fixture.engine.process(512, played);
  std::ignore = probe.take();
  fixture.set(track, MonitoringValue{Monitoring::Off});
  std::ignore = fixture.engine.process(512);
  std::vector<std::pair<int, int>> reset;
  for (const MidiProbe::Note &message : probe.take()) {
    if (message.controller >= 0) {
      reset.emplace_back(message.controller, message.value);
    }
  }
  std::ranges::sort(reset);
  CHECK(reset == std::vector<std::pair<int, int>>{
                     {1, 0},
                     {64, 0},
                     {66, 0},
                     {67, 0},
                     {MidiProbe::pitchWheel, 8'192},
                 });
}

TEST_CASE("an armed track on automatic monitoring gives way only where a "
          "clip sounds",
          "[recording][review][monitoring]") {
  Recording fixture("review-auto-gaps");
  const TrackId track = fixture.audioTrack(Monitoring::Auto, true);
  // A file for a clip in the second bar.
  AudioBuffer silence;
  silence.sampleRate = sampleRate;
  silence.channels.assign(2, std::vector<float>(96'000, 0.0F));
  writeWav(fixture.scratch / "media" / "silence.wav", silence);
  const MediaId media = fixture.add<ObjectKind::Media>(
      AddMedia{.media = makeMedia("media/silence.wav")});
  fixture.addClip(
      track, lina::model::testing::makeAudioClip(media, beat(4), beats(4)));
  fixture.engine.setArrangementRecord(false);
  fixture.open();
  fixture.engine.play(0);
  // A gap in the arrangement: heard.
  const std::int64_t gap = fixture.device;
  const AudioBuffer before = fixture.run(4'096);
  CHECK(before.channels.at(0).at(2'000) == signal(gap + 2'000));
  // Under the clip: gives way.
  fixture.run(bar - fixture.device);
  CHECK(steady(fixture.run(4'096), fade + 1, 4'096, 0.0F));
}

TEST_CASE("an armed MIDI track on automatic monitoring plays live MIDI over "
          "its clips",
          "[recording][review][monitoring][midi]") {
  Recording fixture("review-auto-midi");
  const TrackId track = fixture.addToneTrack();
  const DeviceId probeDevice = fixture.addDevice(track, midiProbeDevice());
  fixture.set(track, InputValue{AllMidiInputs{}});
  fixture.set(track, ArmedValue{true});
  fixture.addClip(track, makeMidiClip(beat(0), beats(4),
                                      {makeNote(60, beat(0), beats(4))}));
  MidiProbe &probe = probeOf(fixture.engine, probeDevice);
  fixture.open();
  fixture.engine.play(0);
  ManualInput played;
  played.midi.push_back(
      {.frame = 100, .device = "keys", .bytes = {0x90, 72, 90}});
  std::ignore = fixture.engine.process(512, played);
  const auto notes = notesOf(probe);
  REQUIRE(notes.size() == 2);
  CHECK(notes.at(1).pitch == 72);
}

TEST_CASE("during the count-in the player hears the input, and clips wait",
          "[recording][review][metronome]") {
  Recording fixture("review-count-in-heard");
  fixture.audioTrack(Monitoring::Auto, true);
  fixture.open();
  fixture.engine.setCountIn(CountIn::Bar1);
  fixture.engine.setArrangementRecord(true);
  fixture.engine.play(0);
  const std::int64_t from = fixture.device;
  const AudioBuffer counted = fixture.run(4'096);
  // Between the clicks: the input alone.
  CHECK(counted.channels.at(0).at(3'000) == signal(from + 3'000));
  CHECK(fixture.engine.playhead().frame == 0);
  CHECK(fixture.engine.playhead().countIn == bar - 4'096);
}

TEST_CASE("count-in clicks count from the start position's bar",
          "[recording][review][metronome]") {
  Recording fixture("review-count-in-bar");
  fixture.audioTrack(Monitoring::Off, true);
  fixture.open();
  fixture.engine.setCountIn(CountIn::Bar1);
  fixture.engine.setArrangementRecord(true);
  // From the second beat of a bar: the bar line falls three beats into the
  // count-in.
  fixture.engine.play(quarter);
  const AudioBuffer counted = fixture.run(bar);
  const internal::ClickSounds sounds(sampleRate);
  CHECK(counted.channels.at(0).at(1) == sounds.beat.at(1));
  CHECK(counted.channels.at(0).at((3 * quarter) + 1) == sounds.accent.at(1));
}

TEST_CASE("disarming ends a slot recording and drops one that waits",
          "[recording][review][session]") {
  Recording fixture("review-disarm-slot");
  const SceneId scene =
      fixture.add<ObjectKind::Scene>(AddScene{.name = "scene", .index = 0});
  const TrackId track = fixture.audioTrack(Monitoring::Off, true);
  const SlotId slot = fixture.slotOf(track, scene);
  fixture.open();
  fixture.warmUp();
  // Waiting for the next start: dropped.
  fixture.engine.recordSlot(fixture.project(), slot);
  fixture.run(512);
  fixture.set(track, ArmedValue{false});
  fixture.run(512);
  CHECK(!fixture.stateOf(track).recordQueued.has_value());
  fixture.set(track, ArmedValue{true});
  fixture.engine.play(0);
  fixture.run(1'024);
  CHECK(!fixture.stateOf(track).recordingSlot.has_value());
  // Queued for a boundary: dropped.
  fixture.engine.recordSlot(fixture.project(), slot);
  fixture.run(512);
  CHECK(fixture.stateOf(track).recordQueued == slot);
  fixture.set(track, ArmedValue{false});
  fixture.run(512);
  CHECK(!fixture.stateOf(track).recordQueued.has_value());
  // Recording: ends at the disarm. (The device ran 1,536 frames before the
  // transport started.)
  fixture.set(track, ArmedValue{true});
  fixture.engine.recordSlot(fixture.project(), slot);
  fixture.run(1'536 + bar + 10'000 - fixture.device);
  CHECK(fixture.stateOf(track).recordingSlot == slot);
  fixture.set(track, ArmedValue{false});
  fixture.run(512);
  CHECK(!fixture.stateOf(track).recordingSlot.has_value());
  const auto takes = fixture.takes();
  REQUIRE(takes.size() == 1);
  CHECK(takes.front().slot == slot);
  CHECK(framesInFile(takes.front()) == 10'000);
}

TEST_CASE("stopping during the count-in keeps the count-in for the next "
          "start",
          "[recording][review][session]") {
  Recording fixture("review-count-in-stopped");
  const SceneId scene =
      fixture.add<ObjectKind::Scene>(AddScene{.name = "scene", .index = 0});
  const TrackId track = fixture.audioTrack(Monitoring::Off, true);
  const SlotId slot = fixture.slotOf(track, scene);
  fixture.open();
  fixture.warmUp();
  fixture.engine.setCountIn(CountIn::Bar1);
  fixture.engine.recordSlot(fixture.project(), slot);
  fixture.run(512);
  fixture.engine.play(0);
  fixture.run(1'024);
  fixture.engine.stop();
  fixture.run(512);
  fixture.engine.play(0);
  CHECK(fixture.engine.playhead().countIn == bar);
}

TEST_CASE("a slot recording from a stopped transport starts on the launch "
          "grid",
          "[recording][review][session]") {
  Recording fixture("review-record-grid");
  const SceneId scene =
      fixture.add<ObjectKind::Scene>(AddScene{.name = "scene", .index = 0});
  const TrackId track = fixture.audioTrack(Monitoring::Off, true);
  const SlotId slot = fixture.slotOf(track, scene);
  fixture.open();
  fixture.warmUp();
  fixture.engine.recordSlot(fixture.project(), slot);
  fixture.run(512);
  // From the second beat: recording waits for the next bar line.
  fixture.engine.play(quarter);
  fixture.run(1'024);
  CHECK(!fixture.stateOf(track).recordingSlot.has_value());
  CHECK(fixture.stateOf(track).recordQueued == slot);
  CHECK(fixture.stateOf(track).boundary == TickPosition{barTicks});
}

TEST_CASE("there is no count-in when no track is armed",
          "[recording][review]") {
  Recording fixture("review-no-armed-count-in");
  fixture.audioTrack(Monitoring::Off, false);
  fixture.open();
  fixture.engine.setCountIn(CountIn::Bar1);
  fixture.engine.setArrangementRecord(true);
  fixture.engine.play(0);
  CHECK(fixture.engine.playhead().countIn == 0);
}

TEST_CASE("the latency correction is for audio only", "[recording][review]") {
  Recording fixture("review-correction-audio");
  fixture.open(100, 200);
  fixture.engine.setRecordLatencyCorrection(-50);
  CHECK(fixture.engine.recordLatency().audio == 250);
  CHECK(fixture.engine.recordLatency().midi == 200);
}

TEST_CASE("a device opened anew after one block hears its input from its "
          "first block",
          "[recording][review][monitoring]") {
  Recording fixture("review-reopen-input");
  fixture.audioTrack(Monitoring::On, false);
  fixture.open();
  fixture.warmUp();
  // The next device's first block, past the fade-in.
  fixture.open();
  fixture.engine.play(0);
  fixture.engine.stop();
  const AudioBuffer heard = fixture.run(512);
  CHECK(heard.channels.at(0).at(400) == signal(400));
}

TEST_CASE("a slot whose recorded take failed stops waiting for it",
          "[recording][review][session]") {
  Recording fixture("review-failed-take-slot");
  const SceneId scene =
      fixture.add<ObjectKind::Scene>(AddScene{.name = "scene", .index = 0});
  const TrackId track = fixture.audioTrack(Monitoring::Off, true);
  const SlotId slot = fixture.slotOf(track, scene);
  fixture.engine.setRecordingFolder({});
  fixture.open();
  fixture.engine.play(0);
  fixture.run(512);
  fixture.engine.recordSlot(fixture.project(), slot);
  fixture.run(bar + 512 - fixture.device);
  fixture.engine.recordSlot(fixture.project(), slot);
  fixture.run((2 * bar) + 1'024 - fixture.device);
  CHECK(fixture.stateOf(track).awaiting == slot);
  const auto takes = fixture.takes();
  REQUIRE(takes.size() == 1);
  CHECK(!takes.front().problem.empty());
  fixture.run(512);
  CHECK(!fixture.stateOf(track).awaiting.has_value());
  CHECK(!fixture.stateOf(track).suspended);
}
