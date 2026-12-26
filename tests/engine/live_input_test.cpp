// SPDX-License-Identifier: GPL-3.0-or-later
//
// What reaches a track live and what it records, without an engine: input
// settings, who hears their input (docs/design/09, "Inputs, outputs and
// monitoring", rule 5), the placement of what is recorded (docs/design/11,
// "Audio", rule 6; recorder.hpp), and what a MIDI take becomes (docs/design/08,
// "Recording" and "Controller data").

#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/hand_off.hpp"
#include "lina/engine/internal/live_control.hpp"
#include "lina/engine/internal/recorder.hpp"
#include "lina/engine/internal/recording_writer.hpp"
#include "lina/engine/internal/spsc_ring.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

using namespace lina::engine::internal;
using namespace lina::model;

namespace {

/// Two input settings say the same.
bool same(const TrackInputSettings &one, const TrackInputSettings &other) {
  return std::tie(one.armed, one.monitoring, one.kind, one.channel, one.stereo,
                  one.device) == std::tie(other.armed, other.monitoring,
                                          other.kind, other.channel,
                                          other.stereo, other.device);
}

/// Every frame of a take, as the writer would read it from the rings.
std::vector<float> chunksOf(TakeRecorder &recorder, std::uint32_t channels) {
  std::vector<float> samples;
  while (const auto chunk = recorder.audio().pop()) {
    for (std::uint32_t index = 0; index < chunk->frames * channels; ++index) {
      samples.push_back(chunk->samples.at(index));
    }
  }
  return samples;
}

std::vector<TakeMark> marksOf(TakeRecorder &recorder) {
  std::vector<TakeMark> marks;
  while (const auto mark = recorder.marks().pop()) {
    marks.push_back(*mark);
  }
  return marks;
}

/// Ticks for takes whose ticks the case does not look at.
TimeMap anyTime() { return {Tempo{}, 48'000.0}; }

RecordEvent event(RecordEvent::Kind kind, std::int64_t frame,
                  std::int64_t tick) {
  return {
      .kind = kind,
      .frame = frame,
      .tick = tick,
      .slot = SlotId(),
      .thenPlay = false,
  };
}

} // namespace

TEST_CASE("a track's input settings pass as one word", "[live]") {
  const TrackInputSettings settings{
      .armed = true,
      .monitoring = Monitoring::On,
      .kind = TrackInputSettings::Kind::Audio,
      .channel = 1'023,
      .stereo = true,
      .device = 65'535,
  };
  CHECK(same(TrackInputSettings::unpack(settings.pack()), settings));
  CHECK(same(TrackInputSettings::unpack(TrackInputSettings{}.pack()),
             TrackInputSettings{}));
  const TrackInputSettings device{
      .armed = false,
      .monitoring = Monitoring::Off,
      .kind = TrackInputSettings::Kind::MidiDevice,
      .channel = 0,
      .stereo = false,
      .device = 3,
  };
  CHECK(same(TrackInputSettings::unpack(device.pack()), device));
  CHECK(device.takesMidiFrom(3));
  CHECK(!same(device, settings));
  CHECK(!device.takesMidiFrom(4));
  TrackInputSettings all = device;
  all.kind = TrackInputSettings::Kind::AllMidi;
  CHECK(all.takesMidiFrom(4));
  all.kind = TrackInputSettings::Kind::Audio;
  CHECK(!all.takesMidiFrom(4));
}

TEST_CASE("monitoring: off never, on always, automatic while armed and not "
          "playing back; a render never",
          "[live]") {
  TrackInputSettings settings;
  settings.monitoring = Monitoring::Off;
  settings.armed = true;
  CHECK(!hearsInput(settings, false, false));
  settings.monitoring = Monitoring::On;
  settings.armed = false;
  CHECK(hearsInput(settings, false, false));
  CHECK(hearsInput(settings, true, false));
  CHECK(!hearsInput(settings, false, true));
  settings.monitoring = Monitoring::Auto;
  CHECK(!hearsInput(settings, false, false));
  settings.armed = true;
  CHECK(hearsInput(settings, false, false));
  CHECK(!hearsInput(settings, true, false));
  CHECK(!hearsInput(settings, false, true));
}

TEST_CASE("a plugin called twice for one block reads on from where it "
          "stopped",
          "[live]") {
  InputCursor cursor;
  const InputBlock first{
      .number = 1,
      .deviceFrame = 0,
      .frames = 512,
      .audio = {},
      .midi = {},
  };
  const auto whole = cursor.next(first, 512);
  CHECK(whole.offset == 0);
  CHECK(whole.frames == 512);
  const InputBlock second{
      .number = 2,
      .deviceFrame = 512,
      .frames = 512,
      .audio = {},
      .midi = {},
  };
  const auto part = cursor.next(second, 200);
  const auto rest = cursor.next(second, 400);
  CHECK(part.offset == 0);
  CHECK(part.frames == 200);
  CHECK(rest.offset == 200);
  CHECK(rest.frames == 312);
}

TEST_CASE("MIDI devices are numbered by name, once", "[live]") {
  LiveControl live;
  CHECK(live.midiDevice("keys") == 0);
  CHECK(live.midiDevice("pads") == 1);
  CHECK(live.midiDevice("keys") == 0);
}

TEST_CASE("a ring hands items over in order and refuses what does not fit",
          "[live]") {
  SpscRing<int> ring(3);
  CHECK(ring.empty());
  CHECK(ring.push(1));
  CHECK(ring.push(2));
  CHECK(ring.push(3));
  CHECK(!ring.push(4));
  REQUIRE(ring.peek() != nullptr);
  CHECK(*ring.peek() == 1);
  ring.drop();
  CHECK(ring.pop() == 2);
  CHECK(ring.pop() == 3);
  CHECK(!ring.pop().has_value());
  CHECK(ring.peek() == nullptr);
  // A ring asked for no room has room for one.
  SpscRing<int> least(0);
  CHECK(least.push(1));
  CHECK(!least.push(2));
}

TEST_CASE("a hand-off keeps the newest and the one in use", "[live]") {
  HandOff<int> handOff;
  CHECK(handOff.latest() == nullptr);
  handOff.publish(std::make_shared<int>(1));
  int *used = handOff.take();
  REQUIRE(used != nullptr);
  handOff.publish(std::make_shared<int>(2));
  handOff.publish(std::make_shared<int>(3));
  // The one in use outlives two publications; the one between them goes.
  CHECK(*used == 1);
  REQUIRE(handOff.kept().size() == 2);
  CHECK(*handOff.kept().front() == 1);
  CHECK(*handOff.kept().back() == 3);
  handOff.release();
  handOff.retire();
  CHECK(handOff.kept().size() == 1);
  CHECK(*handOff.latest() == 3);
  CHECK(*handOff.take() == 3);
  handOff.release();
}

TEST_CASE("a hand-off keeps what the audio thread holds between its blocks",
          "[live]") {
  HandOff<int> handOff;
  const auto kept = [&handOff] {
    std::vector<int> values;
    for (const auto &item : handOff.kept()) {
      values.push_back(*item);
    }
    return values;
  };
  handOff.publish(std::make_shared<int>(1));
  int *before = handOff.take();
  handOff.hold(before, nullptr);
  handOff.release();
  handOff.publish(std::make_shared<int>(2));
  int *now = handOff.take();
  handOff.hold(now, before);
  handOff.release();
  handOff.publish(std::make_shared<int>(3));
  handOff.publish(std::make_shared<int>(4));
  CHECK(kept() == std::vector{1, 2, 4});
  // Done with the first, and then with both.
  handOff.hold(now, nullptr);
  handOff.retire();
  CHECK(kept() == std::vector{2, 4});
  handOff.hold(nullptr, nullptr);
  handOff.retire();
  CHECK(kept() == std::vector{4});
}

TEST_CASE("audio is captured from the record delay after the take's start, "
          "for as long as the timeline played it",
          "[live][recording]") {
  TakeRecorder recorder(TrackId{5}, true, 48'000.0);
  TakeCapture capture;
  constexpr std::int64_t latency = 300;
  // Frame f of the device holds the value f.
  std::vector<float> input(4'096);
  const auto run = [&](std::int64_t deviceStart, std::int64_t timelineStart,
                       std::int64_t length, std::vector<RecordEvent> events) {
    for (std::int64_t index = 0; index < length; ++index) {
      input.at(static_cast<std::size_t>(index)) =
          static_cast<float>(deviceStart + index);
    }
    const TakeCapture::Block block{
        .timelineStart = timelineStart,
        .deviceStart = deviceStart,
        .length = length,
        .playing = true,
    };
    capture.begin(&recorder, block, events, latency, 1, anyTime());
    const std::array<const float *, 1> channels{input.data()};
    capture.captureAudio(recorder, block, channels);
    capture.finish(recorder, block);
  };
  // The timeline is 10,000 frames ahead of the device's count. A take
  // starts on timeline frame 10,100 and ends on 10,700.
  run(0, 10'000, 512, {event(RecordEvent::Kind::Start, 10'100, 7)});
  CHECK(capture.active() == 1);
  run(512, 10'512, 512, {event(RecordEvent::Kind::End, 10'700, 99)});
  // The transport stopped; the tail still arrives.
  run(1'024, 11'024, 512, {});
  CHECK(capture.active() == 0);
  const auto marks = marksOf(recorder);
  REQUIRE(marks.size() == 2);
  CHECK(marks.at(0).kind == TakeMark::Kind::Start);
  CHECK(marks.at(0).tick == 7);
  CHECK(marks.at(0).channels == 1);
  CHECK(marks.at(1).kind == TakeMark::Kind::End);
  CHECK(marks.at(1).tick == 99);
  CHECK(marks.at(1).count == 600);
  CHECK(marks.at(1).lost == 0);
  const auto samples = chunksOf(recorder, 1);
  REQUIRE(samples.size() == 600);
  // The take's start was produced on device frame 100; what was played
  // against it arrived 300 frames later.
  for (std::size_t index = 0; index < samples.size(); ++index) {
    REQUIRE(samples.at(index) == static_cast<float>(400 + index));
  }
}

TEST_CASE("a take whose rings are full loses frames and says so",
          "[live][recording]") {
  TakeRecorder recorder(TrackId{5}, true, 64.0 / TakeRecorder::ringSeconds);
  TakeCapture capture;
  std::vector<float> input(512, 0.5F);
  const std::array<const float *, 1> channels{input.data()};
  const TakeCapture::Block first{
      .timelineStart = 0,
      .deviceStart = 0,
      .length = 256,
      .playing = true,
  };
  capture.begin(&recorder, first,
                std::vector{event(RecordEvent::Kind::Start, 0, 0)}, 0, 1,
                anyTime());
  capture.captureAudio(recorder, first, channels);
  const TakeCapture::Block second{
      .timelineStart = 256,
      .deviceStart = 256,
      .length = 256,
      .playing = true,
  };
  capture.begin(&recorder, second,
                std::vector{event(RecordEvent::Kind::End, 256, 1)}, 0, 1,
                anyTime());
  capture.captureAudio(recorder, second, channels);
  capture.finish(recorder, second);
  const auto marks = marksOf(recorder);
  REQUIRE(marks.size() == 2);
  CHECK(marks.at(1).count == 64);
  CHECK(marks.at(1).lost == 192);
  // Without rings, nothing is followed.
  TakeCapture none;
  none.begin(nullptr, first, std::vector{event(RecordEvent::Kind::Start, 0, 0)},
             0, 1, anyTime());
  CHECK(none.active() == 0);
}

TEST_CASE("MIDI is kept where it stands for a moment of the take, at that "
          "moment's tick",
          "[live][recording]") {
  TakeRecorder recorder(TrackId{6}, false, 48'000.0);
  TakeCapture capture;
  const TimeMap time(Tempo{}, 48'000.0);
  constexpr std::int64_t latency = 240;
  const TakeCapture::Block block{
      .timelineStart = 24'000,
      .deviceStart = 0,
      .length = 48'000,
      .playing = true,
  };
  capture.begin(&recorder, block,
                std::vector{
                    event(RecordEvent::Kind::Start, 24'000, 15'120),
                    event(RecordEvent::Kind::End, 48'000, 30'240),
                },
                latency, 0, anyTime());
  const std::array<std::uint8_t, 3> on{0x90, 60, 100};
  // Before the take, once the delay is allowed for: not kept.
  capture.captureMidi(recorder, time, 200, on);
  // On the take's first moment, and on its last.
  capture.captureMidi(recorder, time, 240, on);
  capture.captureMidi(recorder, time, 24'239, on);
  // On its end: not kept.
  capture.captureMidi(recorder, time, 24'240, on);
  capture.finish(recorder, block);
  std::vector<MidiRecord> records;
  while (const auto record = recorder.midi().pop()) {
    records.push_back(*record);
  }
  REQUIRE(records.size() == 2);
  CHECK(records.at(0).tick == 15'120);
  CHECK(records.at(1).tick == time.firstTickFrom(47'999));
  const auto marks = marksOf(recorder);
  REQUIRE(marks.size() == 2);
  CHECK(marks.at(1).count == 2);
}

TEST_CASE("a MIDI take becomes notes and controller envelopes",
          "[live][recording]") {
  constexpr std::int64_t start = 15'120;
  constexpr std::int64_t endTick = std::int64_t{4} * 15'120;
  const std::vector<MidiRecord> records{
      {.take = 1, .tick = start, .bytes = {0x90, 60, 100}},
      {.take = 1, .tick = start + 100, .bytes = {0xB3, 1, 64}},
      {.take = 1, .tick = start + 200, .bytes = {0xE0, 0x00, 0x40}},
      {.take = 1, .tick = start + 300, .bytes = {0xE0, 0x7F, 0x7F}},
      {.take = 1, .tick = start + 300, .bytes = {0xD0, 90, 0}},
      // A second note-on of the sounding pitch ends the note before.
      {.take = 1, .tick = start + 1'000, .bytes = {0x90, 60, 90}},
      {.take = 1, .tick = start + 2'000, .bytes = {0x80, 60, 0}},
      // A note-on of velocity 0 is a note-off.
      {.take = 1, .tick = start + 2'500, .bytes = {0x90, 62, 70}},
      {.take = 1, .tick = start + 2'600, .bytes = {0x90, 62, 0}},
      // A note-off whose note-on came before the take: nothing.
      {.take = 1, .tick = start + 2'700, .bytes = {0x80, 50, 0}},
      // Held when the take ends.
      {.take = 1, .tick = start + 3'000, .bytes = {0x91, 64, 80}},
      // The same pitch twice on one tick: the first lasts no tick, and goes.
      {.take = 1, .tick = start + 4'000, .bytes = {0x90, 70, 80}},
      {.take = 1, .tick = start + 4'000, .bytes = {0x90, 70, 81}},
      {.take = 1, .tick = start + 4'100, .bytes = {0x80, 70, 0}},
      // Neither a note nor a controller kept: polyphonic pressure, program.
      {.take = 1, .tick = start + 5'000, .bytes = {0xA0, 60, 10}},
      {.take = 1, .tick = start + 5'000, .bytes = {0xC0, 5, 0}},
  };
  const MidiContent content = midiTakeContent(records, start, endTick);
  REQUIRE(content.notes.size() == 5);
  const auto note = [](std::uint8_t pitch, std::int64_t at, std::int64_t length,
                       std::uint8_t velocity) {
    Note made;
    made.pitch = pitch;
    made.start = TickPosition{at};
    made.length = TickDuration{length};
    made.velocity = velocity;
    return made;
  };
  CHECK(content.notes.at(0) == note(60, 0, 1'000, 100));
  CHECK(content.notes.at(1) == note(60, 1'000, 1'000, 90));
  CHECK(content.notes.at(2) == note(62, 2'500, 100, 70));
  CHECK(content.notes.at(3) == note(64, 3'000, endTick - start - 3'000, 80));
  CHECK(content.notes.at(4) == note(70, 4'000, 100, 81));
  REQUIRE(content.controllers.size() == 3);
  CHECK(content.controllers.at(0).kind == ControllerKind::PitchBend);
  CHECK(content.controllers.at(0).points ==
        std::vector<ControllerPoint>{
            {.time = TickPosition{200}, .value = 0},
            {.time = TickPosition{300}, .value = 8'191},
        });
  CHECK(content.controllers.at(1).kind == ControllerKind::ChannelPressure);
  CHECK(content.controllers.at(1).points ==
        std::vector<ControllerPoint>{{.time = TickPosition{300}, .value = 90}});
  CHECK(content.controllers.at(2).kind == ControllerKind::ControlChange);
  CHECK(content.controllers.at(2).controller == 1);
  CHECK(content.controllers.at(2).points ==
        std::vector<ControllerPoint>{{.time = TickPosition{100}, .value = 64}});
}

TEST_CASE("takes do not go on in rings made anew", "[live][recording]") {
  TakeRecorder first(TrackId{5}, true, 48'000.0);
  TakeRecorder second(TrackId{5}, true, 44'100.0);
  TakeCapture capture;
  const TakeCapture::Block block{
      .timelineStart = 0,
      .deviceStart = 0,
      .length = 64,
      .playing = true,
  };
  capture.begin(&first, block,
                std::vector{event(RecordEvent::Kind::Start, 0, 0)}, 0, 1,
                anyTime());
  CHECK(capture.active() == 1);
  capture.begin(&second, block, {}, 0, 1, anyTime());
  CHECK(capture.active() == 0);
  CHECK(second.marks().empty());
}

TEST_CASE("a take capture follows only what it can", "[live][recording]") {
  TakeRecorder recorder(TrackId{5}, true, 48'000.0);
  TakeCapture capture;
  const TakeCapture::Block block{
      .timelineStart = 0,
      .deviceStart = 0,
      .length = 64,
      .playing = true,
  };
  // An end with nothing open ends nothing.
  capture.begin(&recorder, block,
                std::vector{event(RecordEvent::Kind::End, 0, 1)}, 0, 1,
                anyTime());
  CHECK(capture.active() == 0);
  // At most four takes at once (the lane opens one at a time; the rest is
  // the tail of takes that ended); an end ends the one that is open.
  for (int take = 0; take < 5; ++take) {
    capture.begin(&recorder, block,
                  std::vector{event(RecordEvent::Kind::Start, 0, take)}, 0, 1,
                  anyTime());
  }
  CHECK(capture.active() == TakeCapture::maxTakes);
  capture.begin(&recorder, block,
                std::vector{event(RecordEvent::Kind::End, 10, 2)}, 0, 1,
                anyTime());
  capture.captureAudio(recorder, block, {});
  capture.finish(recorder, block);
  CHECK(capture.active() == TakeCapture::maxTakes - 1);
  auto marks = marksOf(recorder);
  REQUIRE(marks.size() == 5);
  CHECK(marks.back().kind == TakeMark::Kind::End);
  CHECK(marks.back().take == 1);
  // An end while a take that ended still records its tail goes to the
  // one that is open.
  TakeRecorder tail(TrackId{5}, true, 48'000.0);
  TakeCapture tails;
  tails.begin(&tail, block,
              std::vector{
                  event(RecordEvent::Kind::Start, 0, 0),
                  event(RecordEvent::Kind::End, 10, 1),
                  event(RecordEvent::Kind::Start, 10, 1),
                  event(RecordEvent::Kind::End, 20, 2),
              },
              1'000, 1, anyTime());
  CHECK(tails.active() == 2);
  // MIDI goes to MIDI takes only.
  const TimeMap time(Tempo{}, 48'000.0);
  capture.captureMidi(recorder, time, 0, {0x90, 60, 1});
  CHECK(recorder.midi().empty());
}

TEST_CASE("marks and MIDI that do not fit are said again or counted lost",
          "[live][recording]") {
  TakeRecorder recorder(TrackId{6}, false, 48'000.0);
  TakeCapture capture;
  const TakeCapture::Block block{
      .timelineStart = 0,
      .deviceStart = 0,
      .length = 64,
      .playing = true,
  };
  // Fill the marks: a start that does not fit is not followed.
  for (std::size_t index = 0; index < TakeRecorder::markCapacity; ++index) {
    REQUIRE(recorder.marks().push({}));
  }
  capture.begin(&recorder, block,
                std::vector{event(RecordEvent::Kind::Start, 0, 0)}, 0, 0,
                anyTime());
  CHECK(capture.active() == 0);
  std::ignore = recorder.marks().pop();
  capture.begin(&recorder, block,
                std::vector{event(RecordEvent::Kind::Start, 0, 0)}, 0, 0,
                anyTime());
  CHECK(capture.active() == 1);
  // An audio take ignores MIDI captures; a MIDI take ignores audio.
  const std::vector<float> samples(64, 0.5F);
  const std::array<const float *, 1> channels{samples.data()};
  capture.captureAudio(recorder, block, channels);
  CHECK(recorder.audio().empty());
  const TimeMap time(Tempo{}, 48'000.0);
  for (std::size_t index = 0; index <= TakeRecorder::midiCapacity; ++index) {
    capture.captureMidi(recorder, time, 1, {0x90, 60, 1});
  }
  // The end cannot be marked while the marks are full: said again later.
  capture.begin(&recorder, block,
                std::vector{event(RecordEvent::Kind::End, 32, 5)}, 0, 0,
                anyTime());
  capture.finish(recorder, block);
  CHECK(capture.active() == 1);
  auto marks = marksOf(recorder);
  CHECK(marks.size() == TakeRecorder::markCapacity);
  capture.finish(recorder, block);
  CHECK(capture.active() == 0);
  marks = marksOf(recorder);
  REQUIRE(marks.size() == 1);
  CHECK(marks.front().count == TakeRecorder::midiCapacity);
  CHECK(marks.front().lost == 1);
}

TEST_CASE("past the last number, MIDI devices share it", "[live]") {
  LiveControl live;
  constexpr int last = 0xFFFF;
  for (int index = 0; index < last; ++index) {
    REQUIRE(live.midiDevice(std::to_string(index)) == index);
  }
  CHECK(live.midiDevice("one more") == last);
  CHECK(live.midiDevice("and another") == last);
}

TEST_CASE("a note that starts on the take's end is left out",
          "[live][recording]") {
  const std::vector<MidiRecord> records{
      {.take = 1, .tick = 100, .bytes = {0x90, 60, 100}},
  };
  CHECK(midiTakeContent(records, 0, 100).notes.empty());
}

TEST_CASE("frames lost to a full ring become silence in place",
          "[live][recording][review]") {
  // Rings of one chunk.
  TakeRecorder recorder(TrackId{5}, true, 64.0 / TakeRecorder::ringSeconds);
  TakeCapture capture;
  std::vector<float> input(256, 0.5F);
  const std::array<const float *, 1> channels{input.data()};
  const TakeCapture::Block first{
      .timelineStart = 0,
      .deviceStart = 0,
      .length = 256,
      .playing = true,
  };
  capture.begin(&recorder, first,
                std::vector{event(RecordEvent::Kind::Start, 0, 0)}, 0, 1,
                anyTime());
  capture.captureAudio(recorder, first, channels);
  // The writer takes the one chunk that fit; three were lost.
  const AudioChunk kept = recorder.audio().pop().value_or(AudioChunk{});
  CHECK(kept.frames == 64);
  CHECK(kept.silenceBefore == 0);
  const TakeCapture::Block second{
      .timelineStart = 256,
      .deviceStart = 256,
      .length = 64,
      .playing = true,
  };
  capture.begin(&recorder, second,
                std::vector{event(RecordEvent::Kind::End, 320, 1)}, 0, 1,
                anyTime());
  capture.captureAudio(recorder, second, channels);
  capture.finish(recorder, second);
  const AudioChunk next = recorder.audio().pop().value_or(AudioChunk{});
  CHECK(next.silenceBefore == 192);
  CHECK(next.frames == 64);
  const auto marks = marksOf(recorder);
  REQUIRE(marks.size() == 2);
  CHECK(marks.at(1).count == 320);
  CHECK(marks.at(1).lost == 192);
}

TEST_CASE("a capture that ends early says so, for audio and MIDI, in its own "
          "rings only",
          "[live][recording][review]") {
  const TakeCapture::Block block{
      .timelineStart = 0,
      .deviceStart = 0,
      .length = 4'800,
      .playing = true,
  };
  // MIDI: up to the last block played, less the delay.
  TakeRecorder midi(TrackId{7}, false, 48'000.0);
  TakeCapture capture;
  capture.begin(&midi, block,
                std::vector{event(RecordEvent::Kind::Start, 0, 0)}, 2'400, 0,
                anyTime());
  capture.finish(midi, block);
  capture.abort(&midi);
  CHECK(capture.active() == 0);
  auto marks = marksOf(midi);
  REQUIRE(marks.size() == 2);
  CHECK(marks.at(1).cutShort);
  CHECK(marks.at(1).tick == anyTime().firstTickFrom(2'400));
  // Rings made anew meanwhile: the takes are let go without a word.
  TakeRecorder audio(TrackId{8}, true, 48'000.0);
  TakeRecorder other(TrackId{8}, true, 48'000.0);
  capture.begin(&audio, block,
                std::vector{event(RecordEvent::Kind::Start, 0, 0)}, 0, 1,
                anyTime());
  capture.abort(&other);
  CHECK(capture.active() == 0);
  CHECK(other.marks().empty());
  CHECK(marksOf(audio).size() == 1);
  // A take whose end is known but whose delayed tail has not come: it ends
  // as far as it got, before the end it was meant to have.
  TakeRecorder tail(TrackId{9}, true, 48'000.0);
  TakeCapture tails;
  const TakeCapture::Block brief{
      .timelineStart = 0,
      .deviceStart = 0,
      .length = 64,
      .playing = true,
  };
  tails.begin(&tail, brief,
              std::vector{
                  event(RecordEvent::Kind::Start, 0, 0),
                  event(RecordEvent::Kind::End, 32, 1),
              },
              1'000, 1, anyTime());
  tails.finish(tail, brief);
  CHECK(tails.active() == 1);
  tails.abort(&tail);
  marks = marksOf(tail);
  REQUIRE(marks.size() == 2);
  CHECK(marks.at(1).cutShort);
  CHECK(marks.at(1).tick == 0);
}
