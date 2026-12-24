// SPDX-License-Identifier: GPL-3.0-or-later
//
// Recording, monitoring and the metronome, through the engine
// (docs/design/04, "Metronome"; 05, "Recording into slots"; 06, "Recording
// into the arrangement"; 08, "Recording"; 09, "Inputs, outputs and
// monitoring"; 11, "Audio", rule 6). The manual device is fed known input,
// block by block on this thread; what is heard and what is recorded is
// compared with it sample for sample. At 120 beats per minute and 48 kHz a
// quarter note is 24,000 frames and 15,120 ticks.

#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/metronome.hpp"
#include "lina/engine/internal/recording_writer.hpp"
#include "lina/engine/internal/track_input.hpp"
#include "lina/engine/internal/tracktion_access.hpp"
#include "lina/engine/testing/fake_sound_system.hpp"
#include "lina/engine/testing/projection_support.hpp"
#include "lina/engine/testing/test_environment.hpp"
#include "lina/engine/testing/test_plugins.hpp"
#include "projection_fixture.hpp"
#include "recording_fixture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <sys/resource.h>

using namespace lina::engine;
using namespace lina::engine::testing;
using namespace lina::model;
using lina::model::testing::beat;
using lina::model::testing::beats;
using lina::model::testing::makeMedia;
using lina::model::testing::makeMidiClip;
using lina::model::testing::makeNote;

using namespace lina::engine::testing::recording;

TEST_CASE("an audio track hears its input as its monitoring says",
          "[recording][monitoring]") {
  Recording fixture("recording-monitoring");
  const TrackId track = fixture.audioTrack(Monitoring::Off, false);
  fixture.open();
  fixture.warmUp();
  // Off: never.
  CHECK(steady(fixture.run(2'048), 0, 2'048, 0.0F));

  // On: always, fading in over 5 ms; a mono input on both sides.
  fixture.set(track, MonitoringValue{Monitoring::On});
  const std::int64_t from = fixture.device;
  const AudioBuffer on = fixture.run(2'048);
  for (std::size_t index = fade + 1; index < 2'048; ++index) {
    const float expected = signal(from + static_cast<std::int64_t>(index));
    REQUIRE(on.channels.at(0).at(index) == expected);
    REQUIRE(on.channels.at(1).at(index) == expected);
  }
  CHECK(std::abs(on.channels.at(0).at(0)) < std::abs(signal(from)));

  // Automatic and not armed: not heard, fading out.
  fixture.set(track, MonitoringValue{Monitoring::Auto});
  CHECK(steady(fixture.run(2'048), fade + 1, 2'048, 0.0F));
  // Armed, with the transport stopped: heard.
  fixture.set(track, ArmedValue{true});
  const std::int64_t armedFrom = fixture.device;
  const AudioBuffer armed = fixture.run(2'048);
  CHECK(armed.channels.at(0).at(1'000) == signal(armedFrom + 1'000));
  // Playing an arrangement that holds nothing: no clip sounds, so heard
  // (recording_review_test.cpp has a clip give way).
  fixture.engine.play(0);
  const std::int64_t playingFrom = fixture.device;
  const AudioBuffer playing = fixture.run(2'048);
  CHECK(playing.channels.at(0).at(1'000) == signal(playingFrom + 1'000));
  // Recording: heard too.
  fixture.engine.setArrangementRecord(true);
  fixture.run(512);
  const std::int64_t recordingFrom = fixture.device;
  const AudioBuffer recording = fixture.run(2'048);
  CHECK(recording.channels.at(1).at(1'000) == signal(recordingFrom + 1'000));
  CHECK(fixture.stateOf(track).recordingArrangement);

  // A render never hears input.
  fixture.set(track, MonitoringValue{Monitoring::On});
  const AudioBuffer rendered = fixture.engine.renderOffline({
      .format = {.sampleRate = sampleRate, .blockSize = 512},
      .startFrame = 0,
      .frameCount = 4'096,
  });
  CHECK(steady(rendered, 0, 4'096, 0.0F));
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a recording into the arrangement is placed by the record delay",
          "[recording]") {
  Recording fixture("recording-arrangement-audio");
  const TrackId track = fixture.audioTrack(Monitoring::Off, true);
  fixture.open(100, 200);
  CHECK(fixture.engine.recordLatency().audio == 300);
  CHECK(fixture.engine.recordLatency().midi == 200);
  fixture.engine.setRecordLatencyCorrection(-50);
  // The correction is for audio only.
  CHECK(fixture.engine.recordLatency().audio == 250);
  CHECK(fixture.engine.recordLatency().midi == 200);
  constexpr std::int64_t latency = 250;
  fixture.engine.setArrangementRecord(true);
  CHECK(fixture.engine.arrangementRecord());
  fixture.engine.play(0);
  constexpr std::int64_t played = 50'000;
  fixture.run(played);
  CHECK(fixture.stateOf(track).recordingArrangement);
  CHECK(fixture.stateOf(track).recordingSince == TickPosition{0});
  // Nothing is finished while the take runs.
  CHECK(fixture.takes().empty());
  fixture.engine.stop();
  // What was played up to the stop arrives a record delay later.
  fixture.run(512);
  const auto takes = fixture.takes();
  REQUIRE(takes.size() == 1);
  const RecordedTake &take = takes.front();
  CHECK(take.track == track);
  CHECK(!take.slot.has_value());
  CHECK(take.start == TickPosition{0});
  const internal::TimeMap time(Tempo{}, sampleRate);
  CHECK(take.length.ticks == time.firstTickFrom(played));
  CHECK(!take.playsOnArrival);
  CHECK(take.lost == 0);
  CHECK(take.problem.empty());
  const auto *audio = std::get_if<RecordedAudio>(&take.content);
  REQUIRE(audio != nullptr);
  CHECK(audio->frames == played);
  CHECK(audio->sampleRate == 48'000);
  CHECK(audio->channels == 1);
  CHECK(audio->file.parent_path() == fixture.scratch / "recordings");
  const AudioBuffer file = readWav(audio->file);
  REQUIRE(file.channels.size() == 1);
  REQUIRE(file.channels.front().size() == static_cast<std::size_t>(played));
  // Frame f of the take is what arrived on device frame f plus the delay:
  // the transport started on device frame 0.
  for (std::int64_t frame = 0; frame < played; ++frame) {
    REQUIRE(file.channels.front().at(static_cast<std::size_t>(frame)) ==
            signal(frame + latency));
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a count-in plays its clicks alone, and then playback and "
          "recording start on the start frame",
          "[recording][metronome]") {
  Recording fixture("recording-count-in");
  const TrackId tone = fixture.addToneTrack();
  fixture.addClip(
      tone, makeMidiClip(beat(0), beats(4), {makeNote(69, beat(0), beats(2))}));
  const TrackId track = fixture.audioTrack(Monitoring::Off, true);
  fixture.open();
  fixture.engine.setCountIn(CountIn::Bar1);
  CHECK(fixture.engine.countIn() == CountIn::Bar1);
  fixture.engine.setArrangementRecord(true);
  fixture.engine.play(0);
  CHECK(fixture.engine.playhead().countIn == bar);
  const AudioBuffer counted = fixture.run(bar - 100);
  CHECK(!fixture.stateOf(track).recordingArrangement);
  // A block that holds the end of the count-in: MIDI before the end goes
  // nowhere, the graph runs from the end on.
  constexpr std::int64_t straddle = 100 + 512;
  ManualInput straddling = input(fixture.device, straddle);
  straddling.midi.push_back(
      {.frame = 50, .device = "keys", .bytes = {0x90, 60, 1}});
  straddling.midi.push_back(
      {.frame = 300, .device = "keys", .bytes = {0x80, 60, 0}});
  const AudioBuffer rest = fixture.engine.process(straddle, straddling);
  fixture.device += straddle;
  CHECK(steady(rest, 0, 100, 0.0F));
  CHECK(fixture.engine.playhead().countIn == 0);
  CHECK(fixture.engine.playhead().frame == 512);
  // Four clicks, the first accented, and nothing else.
  const internal::ClickPlan plan{
      .time = internal::TimeMap(Tempo{}, sampleRate),
      .signature = TimeSignature{},
      .enabled = false,
      .sounds = std::make_shared<const internal::ClickSounds>(sampleRate),
  };
  std::vector<float> clicks(static_cast<std::size_t>(bar - 100));
  std::vector<float> same(static_cast<std::size_t>(bar - 100));
  const std::array<float *, 2> channels{clicks.data(), same.data()};
  internal::addClicks(plan, channels, bar - 100, 0, 0, 0, barTicks);
  CHECK(counted.channels.at(0) == clicks);
  CHECK(counted.channels.at(1) == clicks);

  // Then the arrangement plays from the start frame, as a render of it.
  const AudioBuffer music = fixture.run(quarter - 512);
  CHECK(fixture.stateOf(track).recordingArrangement);
  CHECK(fixture.stateOf(track).recordingSince == TickPosition{0});
  fixture.engine.stop();
  fixture.run(512);
  const auto takes = fixture.takes();
  REQUIRE(takes.size() == 1);
  const auto *audio = std::get_if<RecordedAudio>(&takes.front().content);
  REQUIRE(audio != nullptr);
  CHECK(audio->frames == quarter);
  // Recorded from the device frame where the music started.
  const AudioBuffer file = readWav(audio->file);
  CHECK(file.channels.front().at(0) == signal(bar));
  CHECK(file.channels.front().at(quarter - 1) == signal(bar + quarter - 1));

  const AudioBuffer rendered = fixture.engine.renderOffline({
      .format = {.sampleRate = sampleRate, .blockSize = 512},
      .startFrame = 0,
      .frameCount = quarter,
  });
  for (std::size_t channel = 0; channel < 2; ++channel) {
    const auto &whole = rendered.channels.at(channel);
    CHECK(std::vector<float>(rest.channels.at(channel).begin() + 100,
                             rest.channels.at(channel).end()) ==
          std::vector<float>(whole.begin(), whole.begin() + 512));
    CHECK(music.channels.at(channel) ==
          std::vector<float>(whole.begin() + 512, whole.end()));
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("without recording there is no count-in, and stopping ends one",
          "[recording][metronome]") {
  Recording fixture("recording-no-count-in");
  const TrackId keys = fixture.addToneTrack();
  // The count-in is for recording: a track is armed.
  fixture.set(keys, ArmedValue{true});
  fixture.open();
  fixture.engine.setCountIn(CountIn::Bar2);
  fixture.engine.play(0);
  CHECK(fixture.engine.playhead().countIn == 0);
  fixture.engine.setArrangementRecord(true);
  fixture.engine.play(0);
  CHECK(fixture.engine.playhead().countIn == 2 * bar);
  // The metronome is not heard while the transport is stopped.
  fixture.engine.setMetronome(true);
  // MIDI that arrives during the count-in goes nowhere.
  ManualInput early = input(fixture.device, 1'000);
  early.midi.push_back({.frame = 10, .device = "keys", .bytes = {0x90, 1, 1}});
  std::ignore = fixture.engine.process(1'000, early);
  fixture.device += 1'000;
  CHECK(fixture.engine.playhead().countIn == (2 * bar) - 1'000);
  fixture.engine.stop();
  fixture.run(512);
  CHECK(fixture.engine.playhead().countIn == 0);
  fixture.engine.setCountIn(CountIn::Bar4);
  fixture.engine.play(0);
  CHECK(fixture.engine.playhead().countIn == 4 * bar);
  fixture.engine.setCountIn(CountIn::None);
  fixture.engine.play(0);
  CHECK(fixture.engine.playhead().countIn == 0);
}

TEST_CASE("the metronome is heard while playing and is never in a render",
          "[recording][metronome]") {
  Recording fixture("recording-metronome");
  const TrackId tone = fixture.addToneTrack();
  fixture.addClip(
      tone, makeMidiClip(beat(0), beats(4), {makeNote(69, beat(0), beats(4))}));
  fixture.open();
  fixture.engine.setMetronome(true);
  CHECK(fixture.engine.metronome());
  fixture.engine.play(0);
  constexpr std::int64_t frames = 2 * quarter;
  const AudioBuffer heard = fixture.run(frames);
  const AudioBuffer rendered = fixture.engine.renderOffline({
      .format = {.sampleRate = sampleRate, .blockSize = 512},
      .startFrame = 0,
      .frameCount = frames,
  });
  const internal::ClickPlan plan{
      .time = internal::TimeMap(Tempo{}, sampleRate),
      .signature = TimeSignature{},
      .enabled = true,
      .sounds = std::make_shared<const internal::ClickSounds>(sampleRate),
  };
  std::vector<float> clicks(static_cast<std::size_t>(frames));
  std::vector<float> same(static_cast<std::size_t>(frames));
  const std::array<float *, 2> channels{clicks.data(), same.data()};
  internal::addClicks(plan, channels, frames, 0, 0, 0, INT64_MAX);
  for (std::size_t channel = 0; channel < 2; ++channel) {
    for (std::size_t index = 0; index < static_cast<std::size_t>(frames);
         ++index) {
      REQUIRE(heard.channels.at(channel).at(index) ==
              rendered.channels.at(channel).at(index) + clicks.at(index));
    }
  }
  // Switched off while playing: gone from the next block.
  fixture.engine.play(0);
  fixture.engine.setMetronome(false);
  CHECK(fixture.run(frames).channels == rendered.channels);
}

TEST_CASE("a slot records whole intervals and then plays the clip put in "
          "it from the end of the recording",
          "[recording][session]") {
  Recording fixture("recording-slot-audio");
  const SceneId scene =
      fixture.add<ObjectKind::Scene>(AddScene{.name = "scene", .index = 0});
  const TrackId track = fixture.audioTrack(Monitoring::Auto, true);
  const SlotId slot = fixture.slotOf(track, scene);
  fixture.open(100, 200);
  constexpr std::int64_t latency = 300;
  fixture.engine.play(0);
  fixture.run(10'000);
  fixture.engine.recordSlot(fixture.project(), slot);
  fixture.run(512);
  CHECK(fixture.stateOf(track).recordQueued == slot);
  CHECK(fixture.stateOf(track).boundary == TickPosition{barTicks});
  fixture.run(150'000 - fixture.device);
  CHECK(fixture.stateOf(track).recordingSlot == slot);
  CHECK(fixture.stateOf(track).recordingSince == TickPosition{barTicks});
  CHECK(!fixture.stateOf(track).recordQueued.has_value());
  // Recording the slot again ends the recording on the next bar line.
  fixture.engine.recordSlot(fixture.project(), slot);
  fixture.run(512);
  CHECK(fixture.stateOf(track).recordEnding);
  CHECK(fixture.stateOf(track).boundary == TickPosition{2 * barTicks});
  fixture.run((2 * bar) - fixture.device);
  CHECK(fixture.takes().empty());
  // The last bar arrives a record delay later.
  fixture.run(512);
  CHECK(fixture.stateOf(track).awaiting == slot);
  CHECK(fixture.stateOf(track).launchedAt == TickPosition{2 * barTicks});
  const auto takes = fixture.takes();
  REQUIRE(takes.size() == 1);
  const RecordedTake &take = takes.front();
  CHECK(take.slot == slot);
  CHECK(take.start == TickPosition{barTicks});
  CHECK(take.length == TickDuration{barTicks});
  CHECK(take.playsOnArrival);
  const auto *audio = std::get_if<RecordedAudio>(&take.content);
  REQUIRE(audio != nullptr);
  CHECK(audio->frames == bar);
  const AudioBuffer file = readWav(audio->file);
  for (std::int64_t frame = 0; frame < bar; ++frame) {
    REQUIRE(file.channels.front().at(static_cast<std::size_t>(frame)) ==
            signal(bar + latency + frame));
  }

  // The caller puts the clip in by command; the slot plays it from where it
  // would be had it started on the boundary, and the input gives way.
  MediaReference const media = makeMedia(
      std::filesystem::relative(audio->file, fixture.scratch).string());
  const MediaId mediaId =
      fixture.add<ObjectKind::Media>(AddMedia{.media = media});
  Clip clip;
  clip.name = "take";
  clip.extent = {
      .position = TickPosition(),
      .length = take.length,
      .contentStart = TickPosition(),
  };
  clip.loop = {.enabled = true, .start = TickPosition(), .length = take.length};
  AudioContent content;
  content.media = mediaId;
  content.region = {.start = 0, .end = bar};
  content.warp.markers = {
      {.sample = 0, .tick = TickPosition()},
      {.sample = bar, .tick = TickPosition{barTicks}},
  };
  clip.content = content;
  const ClipId placed =
      fixture.add<ObjectKind::Clip>(AddClip{.container = slot, .clip = clip});
  const std::int64_t arrived = fixture.device;
  const AudioBuffer playing = fixture.run(4'096);
  CHECK(fixture.stateOf(track).playing == placed);
  CHECK(fixture.stateOf(track).launchedAt == TickPosition{2 * barTicks});
  // Past the fade-in of a voice started inside its clip.
  for (std::int64_t index = 512; index < 4'096; ++index) {
    const std::int64_t timeline = arrived + index;
    REQUIRE(playing.channels.at(0).at(static_cast<std::size_t>(index)) ==
            file.channels.front().at(
                static_cast<std::size_t>((timeline - (2 * bar)) % bar)));
  }
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a slot is recorded into only when it is empty and its track armed",
          "[recording][session]") {
  Recording fixture("recording-slot-refused");
  const SceneId scene =
      fixture.add<ObjectKind::Scene>(AddScene{.name = "scene", .index = 0});
  const TrackId track = fixture.audioTrack(Monitoring::Auto, false);
  const SlotId slot = fixture.slotOf(track, scene);
  CHECK_THROWS_AS(fixture.engine.recordSlot(fixture.project(), slot),
                  std::invalid_argument);
  CHECK_THROWS_AS(fixture.engine.recordSlot(fixture.project(), SlotId{999}),
                  std::invalid_argument);
  fixture.set(track, ArmedValue{true});
  const TrackId tone = fixture.addToneTrack();
  fixture.set(tone, ArmedValue{true});
  const SlotId full = fixture.slotOf(tone, scene);
  fixture.add<ObjectKind::Clip>(
      AddClip{.container = full, .clip = makeMidiClip(beat(0), beats(4))});
  CHECK_THROWS_AS(fixture.engine.recordSlot(fixture.project(), full),
                  std::invalid_argument);
  // Asked while stopped, it waits for the transport, after the count-in.
  fixture.open();
  fixture.warmUp();
  fixture.engine.recordSlot(fixture.project(), slot);
  fixture.run(512);
  CHECK(fixture.stateOf(track).recordQueued == slot);
  fixture.engine.setCountIn(CountIn::Bar1);
  fixture.engine.play(bar);
  CHECK(fixture.engine.playhead().countIn == bar);
  fixture.run(bar + 512);
  CHECK(fixture.stateOf(track).recordingSlot == slot);
  CHECK(fixture.stateOf(track).recordingSince == TickPosition{barTicks});
  // Stopping the track while stopped forgets a record that waits.
  fixture.engine.stop();
  fixture.run(512);
  fixture.engine.recordSlot(fixture.project(), slot);
  fixture.engine.stopTrack(fixture.project(), track);
  fixture.engine.play(0);
  CHECK(fixture.engine.playhead().countIn == 0);
}

TEST_CASE("an audio take without a folder to go to fails, saying why",
          "[recording]") {
  Recording fixture("recording-no-folder");
  fixture.audioTrack(Monitoring::Off, true);
  fixture.engine.setRecordingFolder({});
  // A MIDI track armed alongside: its rings need no rate.
  const TrackId keys = fixture.addToneTrack();
  fixture.set(keys, ArmedValue{true});
  fixture.open();
  fixture.engine.openManualDevice(
      {.sampleRate = 44'100.0, .blockSize = 512},
      {.inputChannels = 1, .inputLatency = 0, .outputLatency = 0});
  fixture.engine.setArrangementRecord(true);
  fixture.engine.play(0);
  fixture.run(1'024);
  fixture.engine.stop();
  fixture.run(512);
  const auto takes = fixture.takes();
  REQUIRE(takes.size() == 2);
  const auto audio = std::ranges::find_if(takes, [](const RecordedTake &take) {
    return std::holds_alternative<RecordedAudio>(take.content);
  });
  REQUIRE(audio != takes.end());
  CHECK(!audio->problem.empty());
}

TEST_CASE("MIDI is recorded with its controller data where it was played "
          "against what was heard",
          "[recording][midi]") {
  Recording fixture("recording-midi");
  const TrackId track = fixture.addToneTrack();
  const DeviceId probe = fixture.addDevice(track, midiProbeDevice());
  fixture.set(track, InputValue{AllMidiInputs{}});
  fixture.set(track, ArmedValue{true});
  fixture.open(0, 240);
  fixture.engine.setArrangementRecord(true);
  fixture.engine.play(0);
  ManualInput played;
  const auto message = [&](std::int64_t frame, std::uint8_t status,
                           std::uint8_t first, std::uint8_t second) {
    played.midi.push_back({
        .frame = frame + 240,
        .device = "keys",
        .bytes = {status, first, second},
    });
  };
  message(quarter, 0x90, 60, 100);
  message(36'000, 0xB0, 1, 64);
  message(40'000, 0xE0, 0x00, 0x60);
  message(2 * quarter, 0x80, 60, 0);
  message(60'000, 0x91, 64, 90);
  // Neither a clock tick nor a stray data byte is recorded.
  message(61'000, 0xF8, 0, 0);
  message(61'000, 0x40, 0, 0);
  constexpr std::int64_t stopped = 5 * quarter;
  std::ignore = fixture.engine.process(stopped, played);
  // Heard while recording, on the frame it arrived.
  const auto heard = notesOf(probeOf(fixture.engine, probe));
  REQUIRE(heard.size() >= 3);
  CHECK(heard.at(0).frame == quarter + 240);
  CHECK(heard.at(0).pitch == 60);
  CHECK(heard.at(0).velocity == 100);
  fixture.engine.stop();
  std::ignore = fixture.engine.process(1'024);
  const auto takes = fixture.takes();
  REQUIRE(takes.size() == 1);
  const auto *content = std::get_if<MidiContent>(&takes.front().content);
  REQUIRE(content != nullptr);
  CHECK(takes.front().start == TickPosition{0});
  CHECK(takes.front().length.ticks == 5 * ticksPerQuarter);
  REQUIRE(content->notes.size() == 2);
  CHECK(content->notes.at(0).pitch == 60);
  CHECK(content->notes.at(0).start == beat(1));
  CHECK(content->notes.at(0).length == beats(1));
  CHECK(content->notes.at(0).velocity == 100);
  // Held when recording ended: ended with it.
  CHECK(content->notes.at(1).pitch == 64);
  CHECK(content->notes.at(1).start == TickPosition{37'800});
  CHECK((content->notes.at(1).start + content->notes.at(1).length).ticks ==
        beat(5).ticks);
  REQUIRE(content->controllers.size() == 2);
  CHECK(content->controllers.at(0).kind == ControllerKind::PitchBend);
  CHECK(content->controllers.at(0).points.at(0).time == TickPosition{25'200});
  CHECK(content->controllers.at(0).points.at(0).value == (0x60 * 128) - 8'192);
  CHECK(content->controllers.at(1).kind == ControllerKind::ControlChange);
  CHECK(content->controllers.at(1).points.at(0).time == TickPosition{22'680});
  CHECK(content->controllers.at(1).points.at(0).value == 64);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("a MIDI track takes only its own input, and records into a slot",
          "[recording][midi]") {
  Recording fixture("recording-midi-slot");
  const SceneId scene =
      fixture.add<ObjectKind::Scene>(AddScene{.name = "scene", .index = 0});
  const TrackId track = fixture.addToneTrack();
  fixture.set(track, InputValue{MidiDeviceInput{"keys"}});
  fixture.set(track, ArmedValue{true});
  const SlotId slot = fixture.slotOf(track, scene);
  fixture.open();
  fixture.engine.play(0);
  std::ignore = fixture.engine.process(512);
  fixture.engine.recordSlot(fixture.project(), slot);
  ManualInput played;
  played.midi.push_back(
      {.frame = 100, .device = "keys", .bytes = {0x90, 60, 100}});
  played.midi.push_back(
      {.frame = 200, .device = "pads", .bytes = {0x90, 62, 100}});
  played.midi.push_back(
      {.frame = 300, .device = "keys", .bytes = {0x80, 60, 0}});
  std::ignore = fixture.engine.process(512, played);
  // The record waits for the bar line: what came before is not in it.
  ManualInput later;
  later.midi.push_back(
      {.frame = 1'000, .device = "keys", .bytes = {0x90, 67, 80}});
  later.midi.push_back(
      {.frame = 1'100, .device = "pads", .bytes = {0x90, 69, 80}});
  std::ignore = fixture.engine.process(bar - 1'024, ManualInput{});
  std::ignore = fixture.engine.process(2'048, later);
  fixture.engine.stopTrack(fixture.project(), track);
  std::ignore = fixture.engine.process(bar + 512);
  const auto takes = fixture.takes();
  REQUIRE(takes.size() == 1);
  CHECK(takes.front().slot == slot);
  CHECK(takes.front().length.ticks == barTicks);
  CHECK(!takes.front().playsOnArrival);
  const auto *content = std::get_if<MidiContent>(&takes.front().content);
  REQUIRE(content != nullptr);
  for (const lina::model::Note &note : content->notes) {
    UNSCOPED_INFO("note " << int(note.pitch) << " at " << note.start.ticks
                          << " for " << note.length.ticks);
  }
  REQUIRE(content->notes.size() == 1);
  CHECK(content->notes.front().pitch == 67);
  CHECK(content->notes.front().start == TickPosition{630});
}

TEST_CASE("live notes are kept apart from the clips' notes",
          "[recording][monitoring][midi]") {
  Recording fixture("recording-live-notes");
  const TrackId track = fixture.addToneTrack();
  const DeviceId probeDevice = fixture.addDevice(track, midiProbeDevice());
  fixture.set(track, InputValue{AllMidiInputs{}});
  fixture.set(track, MonitoringValue{Monitoring::On});
  fixture.addClip(track, makeMidiClip(beat(0), beats(4),
                                      {makeNote(60, beat(0), beats(1))}));
  MidiProbe &probe = probeOf(fixture.engine, probeDevice);
  fixture.open();
  fixture.engine.play(0);
  ManualInput played;
  // A note-off whose note-on was never passed on is not passed on.
  played.midi.push_back(
      {.frame = 500, .device = "keys", .bytes = {0x80, 50, 0}});
  played.midi.push_back(
      {.frame = 1'000, .device = "keys", .bytes = {0x92, 62, 90}});
  played.midi.push_back(
      {.frame = 1'500, .device = "keys", .bytes = {0xB2, 7, 100}});
  std::ignore = fixture.engine.process(2 * quarter, played);
  const auto notes = notesOf(probe);
  REQUIRE(notes.size() == 3);
  CHECK(notes.at(0).pitch == 60);
  CHECK(notes.at(0).velocity > 0);
  CHECK(notes.at(1).pitch == 62);
  CHECK(notes.at(1).frame == 1'000);
  // The clip's note ends; the held one goes on.
  CHECK(notes.at(2).pitch == 60);
  CHECK(notes.at(2).velocity == 0);
  CHECK(notes.at(2).frame == quarter);
  // When the track stops hearing its input, the notes held live end.
  fixture.set(track, MonitoringValue{Monitoring::Off});
  std::ignore = fixture.engine.process(512);
  const auto ended = notesOf(probe);
  REQUIRE(ended.size() == 1);
  CHECK(ended.front().pitch == 62);
  CHECK(ended.front().velocity == 0);
}

TEST_CASE("the manual device's input is checked", "[recording]") {
  Recording fixture("recording-input-checked");
  CHECK_THROWS_AS(
      fixture.engine.openManualDevice(
          {.sampleRate = sampleRate, .blockSize = 512},
          {.inputChannels = 65, .inputLatency = 0, .outputLatency = 0}),
      std::invalid_argument);
  fixture.open();
  ManualInput shortInput;
  shortInput.channels.emplace_back(10);
  CHECK_THROWS_AS(fixture.engine.process(512, shortInput),
                  std::invalid_argument);
  ManualInput unsorted;
  unsorted.midi.push_back({.frame = 10, .device = "a", .bytes = {}});
  unsorted.midi.push_back({.frame = 5, .device = "a", .bytes = {}});
  CHECK_THROWS_AS(fixture.engine.process(512, unsorted), std::invalid_argument);
  ManualInput late;
  late.midi.push_back({.frame = 512, .device = "a", .bytes = {}});
  CHECK_THROWS_AS(fixture.engine.process(512, late), std::invalid_argument);
  CHECK_THROWS_AS(fixture.engine.process(-1, ManualInput{}),
                  std::invalid_argument);
  fixture.engine.closeManualDevice();
  CHECK_THROWS_AS(fixture.engine.process(512, ManualInput{}), std::logic_error);
}

TEST_CASE("a system device's inputs are heard and their delays reported",
          "[recording][system]") {
  Recording fixture("recording-system-inputs");
  FakeSoundSystem sound({
      {
          .name = "Shared",
          .id = "default",
          .sampleRates = {48'000.0},
          .blockSizes = {256},
          .outputChannels = 2,
          .nullChannel = std::nullopt,
          .outputLatency = 100,
          .inputChannels = 2,
          .inputLatency = 50,
      },
  });
  sound.install(fixture.engine);
  const TrackId track = fixture.addTrack(TrackKind::Audio);
  fixture.set(track, InputValue{AudioInput{.channel = 0, .stereo = true}});
  fixture.set(track, MonitoringValue{Monitoring::On});

  const auto without = fixture.engine.openSystemDevice(
      {.name = "", .format = {.sampleRate = 48'000.0, .blockSize = 256}});
  REQUIRE(without.has_value());
  CHECK(without->inputChannels == 0);
  CHECK(fixture.engine.recordLatency().audio == 100);
  CHECK(fixture.engine.recordLatency().midi == 100);

  const auto opened = fixture.engine.openSystemDevice({
      .name = "",
      .format = {.sampleRate = 48'000.0, .blockSize = 256},
      .inputs = true,
  });
  REQUIRE(opened.has_value());
  CHECK(opened->inputChannels == 2);
  CHECK(opened->inputLatency == 50);
  CHECK(sound.opened().value_or(FakeSoundSystem::Opened{}).inputs == 2);
  CHECK(fixture.engine.recordLatency().audio == 150);
  CHECK(fixture.engine.recordLatency().midi == 100);
  std::vector<std::vector<float>> inputs(2, std::vector<float>(2'048));
  for (std::size_t index = 0; index < 2'048; ++index) {
    inputs.at(0).at(index) = signal(static_cast<std::int64_t>(index));
    inputs.at(1).at(index) = -signal(static_cast<std::int64_t>(index));
  }
  const AudioBuffer heard = sound.run(2'048, inputs);
  for (std::size_t index = 512; index < 2'048; ++index) {
    REQUIRE(heard.channels.at(0).at(index) == inputs.at(0).at(index));
    REQUIRE(heard.channels.at(1).at(index) == inputs.at(1).at(index));
  }
  fixture.engine.closeSystemDevice();
  CHECK(fixture.engine.recordLatency().audio == 0);
  CHECK(fixture.engine.recordLatency().midi == 0);
  CHECK(fixture.assertions.count() == 0);
}

TEST_CASE("an input channel the device hands over as null is silence",
          "[recording][system]") {
  Recording fixture("recording-system-null-input");
  FakeSoundSystem sound({
      {
          .name = "Shared",
          .id = "default",
          .sampleRates = {48'000.0},
          .blockSizes = {256},
          .outputChannels = 2,
          .nullChannel = std::nullopt,
          .outputLatency = 0,
          .inputChannels = 2,
          .inputLatency = 0,
          .nullInputChannel = 1,
      },
  });
  sound.install(fixture.engine);
  const TrackId track = fixture.addTrack(TrackKind::Audio);
  fixture.set(track, InputValue{AudioInput{.channel = 0, .stereo = true}});
  fixture.set(track, MonitoringValue{Monitoring::On});
  REQUIRE(fixture.engine
              .openSystemDevice(
                  {.name = "",
                   .format = {.sampleRate = 48'000.0, .blockSize = 256},
                   .inputs = true})
              .has_value());
  const std::vector<std::vector<float>> inputs(
      2, std::vector<float>(1'024, 0.25F));
  const AudioBuffer heard = sound.run(1'024, inputs);
  CHECK(heard.channels.at(0).at(1'000) == 0.25F);
  CHECK(heard.channels.at(1).at(1'000) == 0.0F);
}

namespace {

using namespace lina::engine::internal;

/// A writer and the rings of one track, for its takes by hand.
struct Written {
  explicit Written(bool audio)
      : recorder(std::make_shared<TakeRecorder>(TrackId{9}, audio, 48'000.0)) {
    writer.watch(recorder, false);
  }

  void start(std::uint64_t take, std::uint32_t channels) {
    REQUIRE(recorder->marks().push({
        .kind = TakeMark::Kind::Start,
        .take = take,
        .tick = 0,
        .slot = SlotId(),
        .channels = channels,
        .sampleRate = 48'000.0,
        .tempo = 12'000,
        .thenPlay = false,
        .count = 0,
        .lost = 0,
    }));
  }

  void end(std::uint64_t take, std::uint64_t count) {
    REQUIRE(recorder->marks().push({
        .kind = TakeMark::Kind::End,
        .take = take,
        .tick = 10,
        .slot = SlotId(),
        .channels = 1,
        .sampleRate = 48'000.0,
        .thenPlay = false,
        .count = count,
        .lost = 0,
    }));
  }

  std::shared_ptr<TakeRecorder> recorder;
  RecordingWriter writer;
};

std::filesystem::path scratchFolder(std::string_view name) {
  return enterScratchFolder(name);
}

} // namespace

TEST_CASE("an input the device does not have is silence, and a pair at its "
          "last channel is one channel on both sides",
          "[recording][monitoring]") {
  Recording fixture("recording-input-missing");
  const TrackId track = fixture.audioTrack(Monitoring::On, false);
  fixture.set(track, InputValue{AudioInput{.channel = 3, .stereo = false}});
  fixture.open();
  fixture.warmUp();
  CHECK(steady(fixture.run(2'048), 0, 2'048, 0.0F));
  fixture.set(track, InputValue{AudioInput{.channel = 0, .stereo = true}});
  const std::int64_t from = fixture.device;
  const AudioBuffer pair = fixture.run(2'048);
  CHECK(pair.channels.at(0).at(1'000) == signal(from + 1'000));
  CHECK(pair.channels.at(1).at(1'000) == signal(from + 1'000));
}

TEST_CASE("an armed track records at the rate of the device that is open, "
          "and a track that goes is let go",
          "[recording]") {
  Recording fixture("recording-rate-change");
  const TrackId track = fixture.audioTrack(Monitoring::Off, true);
  fixture.open();
  // Opened anew at another rate: the rings are made anew for it.
  fixture.engine.openManualDevice(
      {.sampleRate = 44'100.0, .blockSize = 512},
      {.inputChannels = 1, .inputLatency = 0, .outputLatency = 0});
  fixture.engine.setArrangementRecord(true);
  fixture.engine.play(0);
  std::ignore = fixture.engine.process(4'410, input(0, 4'410));
  fixture.engine.stop();
  std::ignore = fixture.engine.process(512, input(4'410, 512));
  const auto takes = fixture.takes();
  REQUIRE(takes.size() == 1);
  const auto *audio = std::get_if<RecordedAudio>(&takes.front().content);
  REQUIRE(audio != nullptr);
  CHECK(audio->sampleRate == 44'100);
  CHECK(audio->frames == 4'410);
  // The track goes while armed; so does the whole project.
  fixture.edit(RemoveTrack{.track = track});
  CHECK(fixture.takes().empty());
  fixture.audioTrack(Monitoring::Off, true);
  fixture.engine.setProject(fixture.project(), fixture.scratch);
  CHECK(fixture.takes().empty());
}

TEST_CASE("a system device without inputs opens without them",
          "[recording][system]") {
  Recording fixture("recording-system-no-inputs");
  FakeSoundSystem const sound({
      {
          .name = "Shared",
          .id = "default",
          .sampleRates = {48'000.0},
          .blockSizes = {256},
      },
  });
  sound.install(fixture.engine);
  const auto opened = fixture.engine.openSystemDevice({
      .name = "",
      .format = {.sampleRate = 48'000.0, .blockSize = 256},
      .inputs = true,
  });
  REQUIRE(opened.has_value());
  CHECK(opened->inputChannels == 0);
  CHECK(opened->inputLatency == 0);
}

TEST_CASE("live MIDI passes channel messages only, at most so many a block",
          "[recording][monitoring][midi]") {
  Recording fixture("recording-live-burst");
  const TrackId track = fixture.addToneTrack();
  const DeviceId probeDevice = fixture.addDevice(track, midiProbeDevice());
  fixture.set(track, InputValue{AllMidiInputs{}});
  fixture.set(track, MonitoringValue{Monitoring::On});
  MidiProbe &probe = probeOf(fixture.engine, probeDevice);
  fixture.open();
  fixture.engine.play(0);
  ManualInput played;
  // A clock tick and a stray data byte are not channel messages.
  played.midi.push_back({.frame = 1, .device = "keys", .bytes = {0xF8, 0, 0}});
  played.midi.push_back({.frame = 1, .device = "keys", .bytes = {0x40, 0, 0}});
  played.midi.push_back({.frame = 2, .device = "keys", .bytes = {0xC0, 5, 0}});
  played.midi.push_back({.frame = 2, .device = "keys", .bytes = {0xD0, 70, 0}});
  played.midi.push_back(
      {.frame = 3, .device = "keys", .bytes = {0x90, 64, 90}});
  played.midi.push_back({.frame = 4, .device = "keys", .bytes = {0x90, 64, 0}});
  // More than a block passes on: the rest of them are not passed.
  // More than a block takes in at all, too.
  for (int index = 0; index < 1'100; ++index) {
    played.midi.push_back({
        .frame = 5,
        .device = "keys",
        .bytes = {0x90, static_cast<std::uint8_t>(index % 128), 100},
    });
  }
  std::ignore = fixture.engine.process(512, played);
  const auto notes = notesOf(probe);
  REQUIRE(notes.size() >= 2);
  CHECK(notes.at(0).pitch == 64);
  CHECK(notes.at(0).frame == 3);
  CHECK(notes.at(1).pitch == 64);
  CHECK(notes.at(1).velocity == 0);
  // Of those that passed, two were not notes.
  CHECK(notes.size() == internal::SequencerPlugin::liveMessages - 2);
}

TEST_CASE("a block dropped while a live note is held ends every note",
          "[recording][monitoring][midi]") {
  Recording fixture("recording-live-dropped");
  const TrackId track = fixture.addToneTrack();
  fixture.set(track, InputValue{AllMidiInputs{}});
  fixture.set(track, MonitoringValue{Monitoring::On});
  fixture.open();
  fixture.engine.play(0);
  ManualInput played;
  played.midi.push_back(
      {.frame = 3, .device = "keys", .bytes = {0x90, 64, 90}});
  std::ignore = fixture.engine.process(512, played);
  // The track stops hearing its input, and the block that would end the
  // note has more coming in than its buffer has room for: not sent, and
  // with the note held, though no clip sounds, the instrument is told to
  // end every note.
  fixture.set(track, MonitoringValue{Monitoring::Off});
  auto &sequencer = *internal::TracktionAccess::projection(fixture.engine)
                         .tracks()
                         .at(track)
                         .sequencer;
  tracktion::MidiMessageArray messages;
  for (std::size_t index = 0; index < sequencer.room(); ++index) {
    messages.addMidiMessage(juce::MidiMessage::controllerEvent(1, 7, 1), 0.0,
                            tracktion::MPESourceID{});
  }
  const tracktion::PluginRenderContext context(
      nullptr, juce::AudioChannelSet::stereo(), 0, 512, &messages, 0.0,
      {tracktion::TimePosition::fromSamples(512, sampleRate),
       tracktion::TimePosition::fromSamples(1'024, sampleRate)},
      true, false, false, false);
  sequencer.applyToBuffer(context);
  CHECK(sequencer.blocksDropped() == 1);
  CHECK(messages.isAllNotesOff);
}

TEST_CASE("a track input plugin without its track passes audio through",
          "[recording][monitoring]") {
  Recording fixture("recording-bare-input");
  auto &list =
      internal::TracktionAccess::edit(fixture.engine).getMasterPluginList();
  const auto plugin =
      list.insertPlugin(internal::TrackInputPlugin::create(), 0);
  auto *bare = dynamic_cast<internal::TrackInputPlugin *>(plugin.get());
  REQUIRE(bare != nullptr);
  CHECK(bare->getName() == "LINA track input");
  CHECK(bare->getPluginType() == internal::TrackInputPlugin::xmlTypeName);
  CHECK(bare->getSelectableDescription() == bare->getName());
  juce::AudioBuffer<float> audio(2, 512);
  audio.clear();
  audio.setSample(0, 7, 0.5F);
  const tracktion::PluginRenderContext context(
      &audio, juce::AudioChannelSet::stereo(), 0, 512, nullptr, 0.0,
      {tracktion::TimePosition::fromSamples(0, sampleRate),
       tracktion::TimePosition::fromSamples(512, sampleRate)},
      true, false, false, false);
  bare->applyToBuffer(context);
  CHECK(audio.getSample(0, 7) == 0.5F);
}

TEST_CASE("a call of a track input past what the device's block holds "
          "hears silence",
          "[recording][monitoring]") {
  Recording fixture("recording-input-past-block");
  const TrackId track = fixture.audioTrack(Monitoring::On, false);
  fixture.open();
  fixture.warmUp();
  const std::int64_t from = fixture.device;
  const AudioBuffer heard = fixture.run(2'048);
  REQUIRE(heard.channels.at(0).at(2'047) == signal(from + 2'047));
  // The block the device ran last has been heard whole: another call for
  // it, as from a second graph that holds the plugin, hears none of it
  // again.
  auto &input = *internal::TracktionAccess::projection(fixture.engine)
                     .tracks()
                     .at(track)
                     .trackInput;
  juce::AudioBuffer<float> audio(2, 512);
  audio.clear();
  const tracktion::PluginRenderContext context(
      &audio, juce::AudioChannelSet::stereo(), 0, 512, nullptr, 0.0,
      {tracktion::TimePosition::fromSamples(0, sampleRate),
       tracktion::TimePosition::fromSamples(512, sampleRate)},
      false, false, false, false);
  input.applyToBuffer(context);
  CHECK(audio.getMagnitude(0, 512) == 0.0F);
}

TEST_CASE("session states compare by value", "[recording]") {
  TrackSession state;
  state.recordingSlot = SlotId{4};
  const TrackSession copy = state;
  CHECK(state == copy);
  CHECK(!(state == TrackSession{}));
}

using lina::engine::internal::AudioChunk;

TEST_CASE("the writer waits for a take's start, ignores ends it does not "
          "know, and says when nothing was recorded",
          "[live][recording]") {
  Written written(true);
  const auto folder = scratchFolder("recording-writer-waits");
  written.writer.setFolder(folder);
  // Data of a take whose start has not arrived waits for it.
  AudioChunk chunk;
  chunk.take = 1;
  chunk.frames = 2;
  REQUIRE(written.recorder->audio().push(chunk));
  written.end(7, 0);
  written.writer.drain();
  CHECK(!written.recorder->audio().empty());
  written.start(1, 1);
  written.end(1, 2);
  // A take that holds nothing, under a name that is taken.
  std::ofstream(folder / "take-9-2.wav") << "taken";
  written.start(2, 1);
  written.end(2, 0);
  written.writer.drain();
  const auto takes = written.writer.finished();
  REQUIRE(takes.size() == 2);
  CHECK(std::get<RecordedAudio>(takes.at(0).content).frames == 2);
  CHECK(takes.at(1).problem == "nothing was recorded");
  CHECK(std::get<RecordedAudio>(takes.at(1).content).file !=
        folder / "take-9-2.wav");
  written.writer.forget(written.recorder.get());
  written.writer.drain();
}

TEST_CASE("a take whose file cannot be made says why", "[live][recording]") {
  Written written(true);
  const auto folder = scratchFolder("recording-writer-cannot");
  // A file where the folder should be.
  std::ofstream(folder / "blocked") << "not a folder";
  written.writer.setFolder(folder / "blocked");
  written.start(1, 2);
  written.end(1, 0);
  written.writer.drain();
  const auto takes = written.writer.finished();
  REQUIRE(takes.size() == 1);
  CHECK(takes.front().problem.starts_with("cannot create"));
}

TEST_CASE("a take whose disk fills up keeps what was written and says why",
          "[live][recording]") {
  Written written(true);
  written.writer.setFolder(scratchFolder("recording-writer-full"));
  written.start(1, 1);
  // A second of frames lost to a full ring, then two frames: the disk fills
  // up while the silence is written.
  AudioChunk chunk;
  chunk.take = 1;
  chunk.frames = 2;
  chunk.silenceBefore = 48'000;
  REQUIRE(written.recorder->audio().push(chunk));
  written.end(1, 48'002);
  // The system refuses to let a file grow past 64 KiB: a full disk, as far
  // as the writer can tell.
  rlimit before{};
  REQUIRE(::getrlimit(RLIMIT_FSIZE, &before) == 0);
  static_cast<void>(std::signal(SIGXFSZ, SIG_IGN));
  rlimit small = before;
  small.rlim_cur = 65'536;
  REQUIRE(::setrlimit(RLIMIT_FSIZE, &small) == 0);
  written.writer.drain();
  REQUIRE(::setrlimit(RLIMIT_FSIZE, &before) == 0);
  static_cast<void>(std::signal(SIGXFSZ, SIG_DFL));

  const auto takes = written.writer.finished();
  REQUIRE(takes.size() == 1);
  const auto &audio = std::get<RecordedAudio>(takes.front().content);
  CHECK(takes.front().problem == "writing " + audio.file.string() + " failed");
  CHECK(std::filesystem::exists(audio.file));
  CHECK(audio.frames > 0);
  CHECK(audio.frames < 48'002);
}

TEST_CASE("a MIDI take is written once all its messages are in",
          "[live][recording]") {
  Written written(false);
  REQUIRE(written.recorder->midi().push(
      {.take = 1, .tick = 0, .bytes = {0x90, 60, 100}}));
  // A message of a take whose start has not arrived waits for it.
  written.writer.drain();
  CHECK(!written.recorder->midi().empty());
  written.start(1, 0);
  written.end(1, 2);
  written.writer.drain();
  CHECK(written.writer.finished().empty());
  REQUIRE(written.recorder->midi().push(
      {.take = 1, .tick = 5, .bytes = {0x80, 60, 0}}));
  written.writer.drain();
  const auto takes = written.writer.finished();
  REQUIRE(takes.size() == 1);
  const auto &content = std::get<MidiContent>(takes.front().content);
  REQUIRE(content.notes.size() == 1);
  CHECK(content.notes.front().length == TickDuration{5});
}

TEST_CASE("frames lost to a full ring are written as silence in their place",
          "[live][recording][review]") {
  Written written(true);
  written.writer.setFolder(scratchFolder("recording-writer-silence"));
  written.start(1, 1);
  AudioChunk chunk;
  chunk.take = 1;
  chunk.frames = 2;
  chunk.silenceBefore = 100;
  chunk.samples.at(0) = 0.5F;
  chunk.samples.at(1) = 0.25F;
  REQUIRE(written.recorder->audio().push(chunk));
  written.end(1, 102);
  written.writer.drain();
  const auto takes = written.writer.finished();
  REQUIRE(takes.size() == 1);
  const auto &audio = std::get<RecordedAudio>(takes.front().content);
  CHECK(audio.frames == 102);
  const AudioBuffer file = readWav(audio.file);
  CHECK(file.channels.front().at(99) == 0.0F);
  CHECK(file.channels.front().at(100) == 0.5F);
  CHECK(file.channels.front().at(101) == 0.25F);
}

TEST_CASE("the takes of a track that goes end as far as they got",
          "[live][recording][review]") {
  // An audio take without its end: as long as what arrived.
  Written audio(true);
  audio.writer.setFolder(scratchFolder("recording-writer-gone"));
  audio.start(1, 1);
  AudioChunk chunk;
  chunk.take = 1;
  chunk.frames = AudioChunk::maxFrames;
  for (int index = 0; index < 750; ++index) {
    REQUIRE(audio.recorder->audio().push(chunk));
  }
  audio.writer.forget(audio.recorder.get());
  audio.writer.drain();
  auto takes = audio.writer.finished();
  REQUIRE(takes.size() == 1);
  CHECK(takes.front().problem == "the recording was cut short");
  // 48,000 frames: a second, two beats at 120 beats per minute.
  CHECK(takes.front().length == TickDuration{2 * ticksPerQuarter});

  // A take whose end has come, with its tail still to come: to that end.
  Written tail(true);
  tail.writer.setFolder(scratchFolder("recording-writer-gone-tail"));
  tail.start(1, 1);
  REQUIRE(tail.recorder->audio().push(chunk));
  tail.end(1, 1'000);
  tail.writer.forget(tail.recorder.get());
  tail.writer.drain();
  takes = tail.writer.finished();
  REQUIRE(takes.size() == 1);
  CHECK(takes.front().length == TickDuration{10});
  CHECK(std::get<RecordedAudio>(takes.front().content).frames ==
        AudioChunk::maxFrames);

  // A MIDI take: to just after the last message that came.
  Written midi(false);
  midi.start(1, 0);
  REQUIRE(midi.recorder->midi().push(
      {.take = 1, .tick = 500, .bytes = {0x90, 60, 100}}));
  midi.writer.forget(midi.recorder.get());
  midi.writer.drain();
  takes = midi.writer.finished();
  REQUIRE(takes.size() == 1);
  CHECK(takes.front().length == TickDuration{501});
}

TEST_CASE("a record waiting for the next start goes with its track",
          "[recording][review][session]") {
  Recording fixture("recording-record-next-track-gone");
  const SceneId scene =
      fixture.add<ObjectKind::Scene>(AddScene{.name = "scene", .index = 0});
  const TrackId track = fixture.audioTrack(Monitoring::Off, true);
  const TrackId other = fixture.audioTrack(Monitoring::Off, true);
  const SlotId slot = fixture.slotOf(track, scene);
  fixture.open();
  fixture.warmUp();
  fixture.engine.setCountIn(CountIn::Bar1);
  fixture.engine.recordSlot(fixture.project(), slot);
  fixture.edit(RemoveTrack{.track = track});
  // No slot waits any more: no count-in.
  fixture.engine.play(0);
  CHECK(fixture.engine.playhead().countIn == 0);
  fixture.engine.stop();
  // A record waiting on a track that stays armed outlives other edits.
  fixture.engine.recordSlot(fixture.project(), fixture.slotOf(other, scene));
  fixture.add<ObjectKind::Scene>(AddScene{.name = "more", .index = 1});
  fixture.engine.play(0);
  CHECK(fixture.engine.playhead().countIn > 0);
}

TEST_CASE("a MIDI slot ended by recording it again keeps waiting for its "
          "clip",
          "[recording][review][session][midi]") {
  Recording fixture("recording-midi-slot-again");
  const SceneId scene =
      fixture.add<ObjectKind::Scene>(AddScene{.name = "scene", .index = 0});
  const TrackId track = fixture.addToneTrack();
  fixture.set(track, ArmedValue{true});
  const SlotId slot = fixture.slotOf(track, scene);
  fixture.open();
  fixture.engine.play(0);
  fixture.run(512);
  fixture.engine.recordSlot(fixture.project(), slot);
  fixture.run(bar + 512 - fixture.device);
  fixture.engine.recordSlot(fixture.project(), slot);
  fixture.run((2 * bar) + 1'024 - fixture.device);
  const auto takes = fixture.takes();
  REQUIRE(takes.size() == 1);
  CHECK(takes.front().playsOnArrival);
  fixture.run(512);
  // A MIDI take is never empty of what it could hold: the slot waits.
  CHECK(fixture.stateOf(track).awaiting == slot);
}
