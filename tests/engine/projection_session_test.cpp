// SPDX-License-Identifier: GPL-3.0-or-later
//
// The session as the engine plays it (docs/design/05-session-workflow.md):
// launching, stopping, scenes, the arrangement suspended and taken up again,
// the transport's memory, and what the interface reads back. What the
// instrument of each track is asked to play is watched through the probe,
// frame by frame; expected frames are worked out here from the definitions
// (docs/design/04-transport-and-musical-time.md, "Quantisation grids"), not
// with the engine's code. The manual device runs every block on this thread.

#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/tracktion_access.hpp"
#include "lina/engine/testing/fake_sound_system.hpp"
#include "projection_fixture.hpp"
#include "reference_signal.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

using namespace lina::engine;
using namespace lina::engine::testing;
using namespace lina::model;

using lina::model::testing::beat;
using lina::model::testing::beats;
using lina::model::testing::makeAudioClip;
using lina::model::testing::makeMedia;
using lina::model::testing::makeMidiClip;
using lina::model::testing::makeNote;

namespace {

__extension__ using Wide = __int128;

/// The frame nearest to a tick at a whole sample rate and `hundredths` of a
/// beat per minute, the later one on a tie: a tick lasts 25 / (63 *
/// hundredths) seconds.
std::int64_t frameAt(std::int64_t ticks, double rate = 48'000.0,
                     std::int32_t hundredths = 12'000) {
  const Wide unit = Wide{63} * hundredths;
  return static_cast<std::int64_t>(
      ((Wide{ticks} * 25 * static_cast<std::int64_t>(rate) * 2) + unit) /
      (2 * unit));
}

/// The first boundary of a `grid`-tick grid whose frame is `frame` or later.
std::int64_t boundaryFrom(std::int64_t frame, std::int64_t grid,
                          double rate = 48'000.0,
                          std::int32_t hundredths = 12'000) {
  std::int64_t tick = 0;
  while (frameAt(tick, rate, hundredths) < frame) {
    tick += grid;
  }
  return tick;
}

constexpr std::int64_t quarter = 24'000;
constexpr std::int64_t barTicks = 4 * ticksPerQuarter;
constexpr std::int64_t bar = 4 * quarter;

/// A note as the probe saw it: a note-on (velocity 1 to 127) or a note-off
/// (0) on a frame of the arrangement.
struct Heard {
  std::int64_t frame{0};
  int pitch{0};
  int velocity{0};

  friend bool operator==(const Heard &, const Heard &) = default;
};

Heard on(std::int64_t frame, int pitch, int velocity = 100) {
  return {.frame = frame, .pitch = pitch, .velocity = velocity};
}
Heard off(std::int64_t frame, int pitch) {
  return {.frame = frame, .pitch = pitch, .velocity = 0};
}

/// What a probe saw since it was last asked, without the engine's "end all
/// notes" that comes when playback starts or stops.
std::vector<Heard> heard(MidiProbe &probe) {
  std::vector<Heard> notes;
  for (const MidiProbe::Note &note : probe.take()) {
    if (!note.allNotesOff) {
      notes.push_back({
          .frame = note.frame,
          .pitch = note.pitch,
          .velocity = note.velocity,
      });
    }
  }
  return notes;
}

MidiProbe &probeOf(Engine &engine, DeviceId device) {
  return dynamic_cast<MidiProbe &>(
      *internal::TracktionAccess::projection(engine)
           .devices()
           .at(device)
           .plugin);
}

void append(AudioBuffer &audio, const AudioBuffer &more) {
  for (std::size_t channel = 0; channel < audio.channels.size(); ++channel) {
    auto &samples = audio.channels.at(channel);
    const auto &added = more.channels.at(channel);
    samples.insert(samples.end(), added.begin(), added.end());
  }
}

/// A clip for a slot: at position zero, looping over `loopLength` from the
/// start when `loopLength` is set.
Clip slotClip(std::vector<lina::model::Note> notes,
              std::optional<TickDuration> loopLength,
              TickDuration length = beats(4)) {
  Clip clip = makeMidiClip(beat(0), length, std::move(notes));
  if (loopLength) {
    clip.loop = {
        .enabled = true,
        .start = TickPosition(),
        .length = *loopLength,
    };
  }
  return clip;
}

/// A document with MIDI tracks that play the test instrument behind a probe,
/// and scenes.
struct Session : ProjectionFixture {
  explicit Session(std::string_view name) : ProjectionFixture(name) {}

  struct Track {
    TrackId track;
    DeviceId probe;
  };

  Track addProbed() {
    const TrackId track = addToneTrack();
    return {.track = track, .probe = addDevice(track, midiProbeDevice())};
  }

  SceneId addScene() {
    return add<ObjectKind::Scene>(
        AddScene{.name = "scene", .index = project().scenes.size()});
  }

  SlotId slotOf(TrackId track, SceneId scene) {
    const lina::model::Track *found = findTrack(project(), track);
    REQUIRE(found != nullptr);
    const auto slot = std::ranges::find(found->slots, scene, &Slot::scene);
    REQUIRE(slot != found->slots.end());
    return slot->id;
  }

  ClipId addSlotClip(TrackId track, SceneId scene, Clip clip) {
    return add<ObjectKind::Clip>(
        AddClip{.container = slotOf(track, scene), .clip = std::move(clip)});
  }

  void setQuantisation(LaunchQuantisation quantisation) {
    edit(SetProjectProperty{DefaultLaunchValue{quantisation}});
  }

  [[nodiscard]] TrackSession stateOf(TrackId track) const {
    for (const TrackSession &state : engine.sessionState()) {
      if (state.track == track) {
        return state;
      }
    }
    FAIL("no session state for the track");
    return {};
  }

  /// Opens a fresh manual device and starts at `frame` with no slot clip
  /// remembered and no track suspended.
  void startFresh(double rate, int blockSize, std::int64_t frame = 0) {
    engine.openManualDevice({.sampleRate = rate, .blockSize = blockSize});
    engine.backToArrangement(project(), std::nullopt);
    engine.play(frame);
  }
};

} // namespace

TEST_CASE("a launched clip starts on its boundary, sample-exact, at every "
          "launch quantisation, block size and sample rate, and sounds the "
          "same at every block size",
          "[projection][session]") {
  Session session("projection-session-launch");
  session.addScene();
  const Session::Track track = session.addProbed();
  const SceneId scene = session.project().scenes.front().id;
  // Under it all, the arrangement: one long quiet note.
  session.addClip(
      track.track,
      makeMidiClip(beat(0), beats(64), {makeNote(40, beat(0), beats(64), 20)}));
  const ClipId clip =
      session.addSlotClip(track.track, scene,
                          slotClip(
                              {
                                  makeNote(72, beat(0), beats(1), 100),
                                  makeNote(76, beat(2), beats(1), 90),
                              },
                              beats(4)));
  MidiProbe &probe = probeOf(session.engine, track.probe);

  const std::array quantisations{
      std::pair{LaunchQuantisation::Bars2, 2 * barTicks},
      std::pair{LaunchQuantisation::Bar1, barTicks},
      std::pair{LaunchQuantisation::Half, 2 * ticksPerQuarter},
      std::pair{LaunchQuantisation::Quarter, ticksPerQuarter},
      std::pair{LaunchQuantisation::Sixteenth, ticksPerQuarter / 4},
      std::pair{LaunchQuantisation::ThirtySecond, ticksPerQuarter / 8},
      std::pair{LaunchQuantisation::None, std::int64_t{1}},
  };
  for (const double rate : {48'000.0, 44'100.0}) {
    for (const auto &[quantisation, grid] : quantisations) {
      session.setQuantisation(quantisation);
      std::optional<AudioBuffer> reference;
      for (const int blockSize : {512, 441, 64, 7}) {
        CAPTURE(rate, static_cast<int>(quantisation), blockSize);
        constexpr std::int64_t request = 30'001;
        session.startFresh(rate, blockSize);
        AudioBuffer audio = session.engine.process(request);
        session.engine.launchClip(session.project(), clip);
        CHECK(session.stateOf(track.track).request <
              session.engine.sessionRequests());
        const std::int64_t boundary = boundaryFrom(request, grid, rate);
        const std::int64_t launch = frameAt(boundary, rate);
        const std::int64_t end = frameAt(boundary + barTicks, rate) + 10;
        append(audio, session.engine.process(end - request));
        const std::vector<Heard> expected{
            on(0, 40, 20),
            off(launch, 40),
            on(launch, 72),
            off(frameAt(boundary + ticksPerQuarter, rate), 72),
            on(frameAt(boundary + (2 * ticksPerQuarter), rate), 76, 90),
            off(frameAt(boundary + (3 * ticksPerQuarter), rate), 76),
            on(frameAt(boundary + barTicks, rate), 72),
        };
        CHECK(heard(probe) == expected);
        const TrackSession state = session.stateOf(track.track);
        CHECK(state.playing == clip);
        CHECK(state.launchedAt == TickPosition{boundary});
        CHECK(state.suspended);
        CHECK(state.request == session.engine.sessionRequests());
        if (!reference) {
          reference = std::move(audio);
        } else {
          CHECK(identical(audio, *reference));
        }
        session.engine.stop();
      }
    }
  }
  CHECK(session.assertions.count() == 0);
}

TEST_CASE("a scene launches its row together on the project's quantisation, "
          "and stops the tracks whose slot in it is empty",
          "[projection][session]") {
  Session session("projection-session-scene");
  const SceneId first = session.addScene();
  const SceneId second = session.addScene();
  const Session::Track one = session.addProbed();
  const Session::Track two = session.addProbed();
  const Session::Track three = session.addProbed();
  const ClipId oneClip = session.addSlotClip(
      one.track, first,
      slotClip({makeNote(60, beat(0), beats(1), 100)}, beats(4)));
  // Its own launch quantisation is ignored when the scene launches it.
  session.set(oneClip, LaunchOverrideValue{LaunchQuantisation::None});
  const ClipId twoClip = session.addSlotClip(
      two.track, first,
      slotClip({makeNote(62, beat(0), beats(1), 100)}, beats(4)));
  const ClipId threeClip = session.addSlotClip(
      three.track, second,
      slotClip({makeNote(64, beat(0), beats(1), 100)}, beats(4)));
  session.setQuantisation(LaunchQuantisation::Bar1);

  session.startFresh(48'000.0, 512);
  std::ignore = session.engine.process(1'000);
  session.engine.launchScene(session.project(), second);
  std::ignore = session.engine.process(149'000);
  CHECK(session.stateOf(three.track).playing == threeClip);
  session.engine.launchScene(session.project(), first);
  std::ignore = session.engine.process(512);
  CHECK(session.stateOf(one.track).queuedLaunch == oneClip);
  CHECK(session.stateOf(one.track).boundary == TickPosition{2 * barTicks});
  CHECK(session.stateOf(two.track).queuedLaunch == twoClip);
  CHECK(session.stateOf(three.track).queuedStop);
  CHECK(session.stateOf(three.track).boundary == TickPosition{2 * barTicks});
  std::ignore = session.engine.process(250'000 - 150'512);

  CHECK(heard(probeOf(session.engine, one.probe)) ==
        std::vector{on(2 * bar, 60), off((2 * bar) + quarter, 60)});
  CHECK(heard(probeOf(session.engine, two.probe)) ==
        std::vector{on(2 * bar, 62), off((2 * bar) + quarter, 62)});
  CHECK(heard(probeOf(session.engine, three.probe)) ==
        std::vector{on(bar, 64), off(bar + quarter, 64)});
  const TrackSession third = session.stateOf(three.track);
  CHECK(!third.playing.has_value());
  CHECK(!third.queuedStop);
  CHECK(third.suspended);
  CHECK(session.assertions.count() == 0);
}

TEST_CASE("stopping a track before its boundary cancels the launch, and the "
          "arrangement plays on",
          "[projection][session]") {
  Session session("projection-session-cancel");
  const SceneId scene = session.addScene();
  const Session::Track track = session.addProbed();
  session.addClip(
      track.track,
      makeMidiClip(beat(0), beats(16), {makeNote(40, beat(0), beats(16), 20)}));
  const ClipId clip = session.addSlotClip(
      track.track, scene,
      slotClip({makeNote(72, beat(0), beats(1), 100)}, beats(4)));
  session.startFresh(48'000.0, 64);
  std::ignore = session.engine.process(30'000);
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(10'000);
  CHECK(session.stateOf(track.track).queuedLaunch == clip);
  session.engine.stopTrack(session.project(), track.track);
  std::ignore = session.engine.process(10'000);
  const TrackSession state = session.stateOf(track.track);
  CHECK(!state.queuedLaunch.has_value());
  CHECK(!state.queuedStop);
  CHECK(!state.boundary.has_value());
  std::ignore = session.engine.process(200'000);
  CHECK(heard(probeOf(session.engine, track.probe)) ==
        std::vector{on(0, 40, 20)});
  CHECK(!session.stateOf(track.track).suspended);
}

TEST_CASE("a clip launched while another plays replaces it on the boundary, "
          "and one launched while it plays starts again",
          "[projection][session]") {
  Session session("projection-session-replace");
  const SceneId first = session.addScene();
  const SceneId second = session.addScene();
  const Session::Track track = session.addProbed();
  const ClipId a = session.addSlotClip(
      track.track, first,
      slotClip({makeNote(72, beat(0), beats(2), 100)}, beats(4)));
  const ClipId b = session.addSlotClip(
      track.track, second,
      slotClip({makeNote(79, beat(0), beats(1), 100)}, beats(3)));
  session.setQuantisation(LaunchQuantisation::Bar1);
  session.startFresh(48'000.0, 441);
  // Launched as playback starts: on its first frame.
  session.engine.launchClip(session.project(), a);
  std::ignore = session.engine.process(100'000);
  session.engine.launchClip(session.project(), b);
  std::ignore = session.engine.process(100'000);
  session.engine.launchClip(session.project(), b);
  std::ignore = session.engine.process(100'000);
  const std::vector<Heard> expected{
      on(0, 72),
      off(2 * quarter, 72),
      on(bar, 72),
      off(bar + (2 * quarter), 72),
      on(2 * bar, 79),
      off((2 * bar) + quarter, 79),
      on((2 * bar) + (3 * quarter), 79),
      off(3 * bar, 79),
      on(3 * bar, 79),
  };
  CHECK(heard(probeOf(session.engine, track.probe)) == expected);
  CHECK(session.stateOf(track.track).playing == b);
  CHECK(session.stateOf(track.track).launchedAt == TickPosition{3 * barTicks});
}

TEST_CASE("a launched clip suspends its track's arrangement, stopping it "
          "leaves the track silent, and back to arrangement takes it up where "
          "the playhead is",
          "[projection][session]") {
  Session session("projection-session-takeover");
  const SceneId scene = session.addScene();
  const Session::Track track = session.addProbed();
  const Session::Track other = session.addProbed();
  session.addClip(track.track,
                  makeMidiClip(beat(0), beats(32),
                               {
                                   makeNote(40, beat(0), beats(32), 20),
                                   makeNote(43, beat(12), beats(4), 30),
                               }));
  session.addClip(
      other.track,
      makeMidiClip(beat(0), beats(32), {makeNote(50, beat(0), beats(32), 40)}));
  const ClipId clip = session.addSlotClip(
      track.track, scene,
      slotClip({makeNote(72, beat(0), beats(1), 100)}, beats(4)));
  session.setQuantisation(LaunchQuantisation::Bar1);
  session.startFresh(48'000.0, 512);
  std::ignore = session.engine.process(30'000);
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(120'000);
  CHECK(session.stateOf(track.track).suspended);
  CHECK(!session.stateOf(other.track).suspended);
  session.engine.stopTrack(session.project(), track.track);
  std::ignore = session.engine.process(512);
  CHECK(session.stateOf(track.track).queuedStop);
  // Stopped on bar 2; the arrangement's note at beat 12 is not heard.
  std::ignore = session.engine.process(300'000 - 150'512);
  TrackSession const state = session.stateOf(track.track);
  CHECK(!state.playing.has_value());
  CHECK(state.suspended);
  session.engine.backToArrangement(session.project(), track.track);
  std::ignore = session.engine.process(100'000);
  CHECK(!session.stateOf(track.track).suspended);
  const std::vector<Heard> expected{
      on(0, 40, 20),
      off(bar, 40),
      on(bar, 72),
      off(bar + quarter, 72),
      // Taken up on the first frame after the request: what covers it is
      // started there.
      on(300'000, 40, 20),
      on(300'000, 43, 30),
      off(16 * quarter, 43),
  };
  CHECK(heard(probeOf(session.engine, track.probe)) == expected);
  // The other track was never touched.
  CHECK(heard(probeOf(session.engine, other.probe)) ==
        std::vector{on(0, 50, 40)});
}

TEST_CASE("starting the transport again starts the clips that played when it "
          "stopped, and stop all clips forgets them",
          "[projection][session]") {
  Session session("projection-session-restart");
  const SceneId scene = session.addScene();
  const Session::Track track = session.addProbed();
  session.addClip(
      track.track,
      makeMidiClip(beat(0), beats(32), {makeNote(40, beat(0), beats(32), 20)}));
  const ClipId clip = session.addSlotClip(
      track.track, scene,
      slotClip({makeNote(72, beat(0), beats(1), 100)}, beats(4)));
  MidiProbe &probe = probeOf(session.engine, track.probe);
  session.startFresh(48'000.0, 512);
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(100'000);
  session.engine.stop();
  std::ignore = session.engine.process(512);
  CHECK(session.stateOf(track.track).remembered == clip);
  // The note that sounded at the stop ended with the engine's own "end all
  // notes" (see heard()).
  CHECK(heard(probe) == std::vector{on(0, 72), off(quarter, 72), on(bar, 72)});
  // From its start, on the first frame played.
  session.engine.play(50'000);
  std::ignore = session.engine.process(30'000);
  CHECK(heard(probe) == std::vector{on(50'000, 72), off(50'000 + quarter, 72)});
  CHECK(session.stateOf(track.track).launchedAt == TickPosition{31'500});
  // The same when play() starts again while playing.
  session.engine.play(0);
  std::ignore = session.engine.process(1'000);
  CHECK(heard(probe) == std::vector{on(0, 72)});

  session.engine.stop();
  session.engine.stopAllClips(session.project());
  session.engine.play(0);
  std::ignore = session.engine.process(100'000);
  // Silent: no clip, and the arrangement is still suspended. (The note
  // sounding when play() came went with the instrument's state.)
  CHECK(heard(probe).empty());
  CHECK(session.stateOf(track.track).suspended);
  CHECK(!session.stateOf(track.track).remembered.has_value());
  session.engine.backToArrangement(session.project(), std::nullopt);
  std::ignore = session.engine.process(1'000);
  CHECK(heard(probe) == std::vector{on(100'000, 40, 20)});
}

TEST_CASE("a launch made while stopped starts with the transport, on its "
          "first frame",
          "[projection][session]") {
  Session session("projection-session-stopped");
  const SceneId scene = session.addScene();
  const Session::Track track = session.addProbed();
  const ClipId clip = session.addSlotClip(
      track.track, scene,
      slotClip({makeNote(72, beat(0), beats(1), 100)}, beats(4)));
  session.engine.openManualDevice({.sampleRate = 48'000.0, .blockSize = 512});
  session.engine.launchClip(session.project(), clip);
  session.engine.play(bar);
  std::ignore = session.engine.process(1'000);
  CHECK(heard(probeOf(session.engine, track.probe)) ==
        std::vector{on(bar, 72)});
  CHECK(session.stateOf(track.track).launchedAt == TickPosition{barTicks});
}

TEST_CASE("a queued launch keeps its musical place when the tempo changes "
          "before its boundary",
          "[projection][session]") {
  Session session("projection-session-tempo");
  const SceneId scene = session.addScene();
  const Session::Track track = session.addProbed();
  const ClipId clip = session.addSlotClip(
      track.track, scene,
      slotClip({makeNote(72, beat(0), beats(1), 100)}, beats(4)));
  session.setQuantisation(LaunchQuantisation::Bar1);
  session.startFresh(48'000.0, 512);
  std::ignore = session.engine.process(30'000);
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(30'000);
  session.setTempo(15'000);
  std::ignore = session.engine.process(60'000);
  CHECK(heard(probeOf(session.engine, track.probe)) ==
        std::vector{
            on(frameAt(barTicks, 48'000.0, 15'000), 72),
            off(frameAt(barTicks + ticksPerQuarter, 48'000.0, 15'000), 72)});
  CHECK(session.stateOf(track.track).launchedAt == TickPosition{barTicks});
}

TEST_CASE("edits to a playing slot clip are heard without stopping it",
          "[projection][session]") {
  Session session("projection-session-edits");
  const SceneId scene = session.addScene();
  const Session::Track track = session.addProbed();
  const ClipId clip =
      session.addSlotClip(track.track, scene,
                          slotClip(
                              {
                                  makeNote(72, beat(0), beats(2), 100),
                                  makeNote(76, beat(2), beats(1), 90),
                              },
                              beats(4)));
  session.startFresh(48'000.0, 64);
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(30'000);
  // The held note goes: it ends on the playhead (doc 08, "Playback", rule 9).
  const Clip *found = findClip(session.project(), clip).clip;
  REQUIRE(found != nullptr);
  const NoteId held = std::get<MidiContent>(found->content).notes.front().id;
  session.edit(RemoveNotes{.clip = clip, .notes = {held}});
  std::ignore = session.engine.process(30'000);
  // The loop shortened to three beats while 76 sounds: it runs on to its
  // end, and the loop comes round at beat 3. A note added under it plays
  // there.
  const LoopSettings shorter{
      .enabled = true,
      .start = TickPosition(),
      .length = beats(3),
  };
  session.set(clip, LoopValue{shorter});
  session.edit(
      AddNotes{.clip = clip, .notes = {makeNote(79, beat(0), beats(1), 80)}});
  std::ignore = session.engine.process(90'000);
  const std::vector<Heard> expected{
      on(0, 72),
      off(30'000, 72),
      on(2 * quarter, 76, 90),
      off(3 * quarter, 76),
      on(3 * quarter, 79, 80),
      off(4 * quarter, 79),
      on(5 * quarter, 76, 90),
      off(6 * quarter, 76),
      on(6 * quarter, 79, 80),
  };
  CHECK(heard(probeOf(session.engine, track.probe)) == expected);
  CHECK(session.stateOf(track.track).playing == clip);
}

TEST_CASE("a clip launched and stopped plays exactly what it plays in the "
          "arrangement at the launch",
          "[projection][session]") {
  Session session("projection-session-arranged");
  session.setTempo(13'753);
  const SceneId scene = session.addScene();
  const Session::Track track = session.addProbed();
  Clip clip = slotClip(
      {
          makeNote(60, beat(0), beats(1), 100),
          makeNote(64, beat(1), TickDuration{7}, 90),
          makeNote(67, beat(3), beats(3), 80),
          makeNote(60, TickPosition{(3 * ticksPerQuarter) + 11}, beats(1), 70),
      },
      beats(5), beats(8));
  clip.loop.start = beat(1);
  clip.extent.contentStart = beat(0);
  const ClipId id = session.addSlotClip(track.track, scene, clip);
  session.setQuantisation(LaunchQuantisation::Bar1);
  constexpr double rate = 44'100.0;
  constexpr std::int64_t total = 600'000;

  session.startFresh(rate, 333);
  AudioBuffer launched = session.engine.process(1'000);
  session.engine.launchClip(session.project(), id);
  append(launched, session.engine.process(300'000));
  session.engine.stopTrack(session.project(), track.track);
  append(launched, session.engine.process(total - 301'000));
  session.engine.stop();
  const std::int64_t launch = boundaryFrom(1'000, barTicks, rate, 13'753);
  const std::int64_t stop = boundaryFrom(301'000, barTicks, rate, 13'753);
  REQUIRE(frameAt(stop, rate, 13'753) < total);

  // The same clip in the arrangement, from the launch to the stop.
  session.engine.backToArrangement(session.project(), std::nullopt);
  session.edit(MoveClip{
      .clip = id,
      .container = track.track,
      .position = TickPosition{launch},
  });
  ClipExtent extent = findClip(session.project(), id).clip->extent;
  extent.length = TickDuration{stop - launch};
  session.set(id, ExtentValue{extent});
  session.engine.openManualDevice({.sampleRate = rate, .blockSize = 333});
  session.engine.play(0);
  const AudioBuffer arranged = session.engine.process(total);
  CHECK(identical(launched, arranged));
  CHECK(firstSoundingFrame(arranged.channels.at(0)) ==
        frameAt(launch, rate, 13'753));
}

TEST_CASE("a block a sequencer has no room for while a slot clip plays ends "
          "every note, and the clip goes on",
          "[projection][session]") {
  namespace te = tracktion;
  Session session("projection-session-room");
  const SceneId scene = session.addScene();
  const Session::Track track = session.addProbed();
  session.addClip(
      track.track,
      makeMidiClip(beat(0), beats(32), {makeNote(40, beat(0), beats(32), 20)}));
  const ClipId clip = session.addSlotClip(
      track.track, scene,
      slotClip({makeNote(72, beat(0), beats(2), 100)}, beats(4)));
  auto &sequencer = *internal::TracktionAccess::projection(session.engine)
                         .tracks()
                         .at(track.track)
                         .sequencer;
  session.startFresh(48'000.0, 512);
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(512);
  // Blocks run by hand, as the existing tests of the sequencer do.
  const auto block = [&](te::MidiMessageArray &messages, std::int64_t frame,
                         bool full) {
    messages.clear();
    if (full) {
      for (std::size_t index = 0; index < sequencer.room(); ++index) {
        messages.addMidiMessage(juce::MidiMessage::controllerEvent(1, 7, 1),
                                0.0, te::MPESourceID{});
      }
    }
    const te::PluginRenderContext context(
        nullptr, juce::AudioChannelSet::stereo(), 0, 512, &messages, 0.0,
        {te::TimePosition::fromSamples(frame, 48'000.0),
         te::TimePosition::fromSamples(frame + 512, 48'000.0)},
        true, false, false, false);
    sequencer.applyToBuffer(context);
  };
  te::MidiMessageArray messages;
  block(messages, 512, true);
  CHECK(sequencer.blocksDropped() == 1);
  CHECK(messages.isAllNotesOff);
  // Its note was ended with every other; the next comes on its frame.
  block(messages, 1'024, false);
  CHECK(messages.isEmpty());
  block(messages, bar, false);
  REQUIRE(messages.size() == 1);
  CHECK(messages.begin()->isNoteOn());
  CHECK(session.stateOf(track.track).playing == clip);

  // Back with the arrangement, a block without room is dropped the same.
  session.engine.backToArrangement(session.project(), track.track);
  std::ignore = session.engine.process(512);
  block(messages, 1'536, true);
  CHECK(sequencer.blocksDropped() == 2);
  CHECK(messages.isAllNotesOff);
  CHECK(!session.stateOf(track.track).suspended);
  CHECK(session.assertions.count() == 0);
}

TEST_CASE("session requests name objects of the document",
          "[projection][session]") {
  Session session("projection-session-errors");
  const SceneId scene = session.addScene();
  const Session::Track track = session.addProbed();
  const TrackId returns = session.addTrack(TrackKind::Return);
  const ClipId arranged = session.addClip(
      track.track,
      makeMidiClip(beat(0), beats(4), {makeNote(60, beat(0), beats(1), 100)}));
  const Project &project = session.project();
  CHECK_THROWS_AS(session.engine.launchClip(project, arranged),
                  std::invalid_argument);
  CHECK_THROWS_AS(session.engine.launchClip(project, ClipId{999}),
                  std::invalid_argument);
  CHECK_THROWS_AS(session.engine.launchScene(project, SceneId{999}),
                  std::invalid_argument);
  CHECK_THROWS_AS(session.engine.stopTrack(project, returns),
                  std::invalid_argument);
  CHECK_THROWS_AS(session.engine.backToArrangement(project, returns),
                  std::invalid_argument);
  CHECK(session.engine.sessionRequests() == 0);

  // Audio tracks take requests too, and are listed
  // (projection_session_audio_test.cpp).
  const TrackId audio = session.addTrack(TrackKind::Audio);
  const MediaId media =
      session.add<ObjectKind::Media>(AddMedia{makeMedia("missing.wav")});
  const ClipId audioClip = session.addSlotClip(
      audio, scene, makeAudioClip(media, beat(0), beats(4)));
  session.engine.launchClip(session.project(), audioClip);
  session.engine.launchScene(session.project(), scene);
  CHECK(session.engine.sessionRequests() == 3);
  const auto states = session.engine.sessionState();
  REQUIRE(states.size() == 2);
  CHECK(states.front().track == track.track);
  CHECK(states.back().track == audio);

  Engine const bare(
      {.storageFolder = session.scratch / "bare", .audioThreads = 1});
  CHECK(bare.sessionState().empty());
}

// Left out of the coverage run (CMakePresets.json, by this name): which
// retries of the lock-free exchange it reaches depends on timing.
TEST_CASE("a system device runs on a thread of its own while the message "
          "thread launches clips and reads the session",
          "[projection][session][threads]") {
  // Aimed at ThreadSanitizer: the device's thread and the message thread
  // meet only through the engine's atomics.
  Session session("projection-session-threads");
  const SceneId first = session.addScene();
  const SceneId second = session.addScene();
  const Session::Track track = session.addProbed();
  const ClipId a = session.addSlotClip(
      track.track, first,
      slotClip({makeNote(72, beat(0), beats(1), 100)}, beats(1)));
  session.addSlotClip(
      track.track, second,
      slotClip({makeNote(74, beat(0), beats(1), 100)}, beats(1)));
  session.setQuantisation(LaunchQuantisation::Sixteenth);
  FakeSoundSystem sound({{.name = "Speakers", .id = "default"}});
  sound.install(session.engine);
  REQUIRE(session.engine
              .openSystemDevice(
                  {.name = "",
                   .format = {.sampleRate = 48'000.0, .blockSize = 256}})
              .has_value());
  std::atomic<bool> done{false};
  std::atomic<bool> threw{false};
  std::thread device([&] {
    try {
      while (!done.load()) {
        std::ignore = sound.runCallback(256);
      }
    } catch (...) {
      threw.store(true);
    }
  });
  session.engine.play();
  constexpr std::int64_t maxReads = 2'000'000'000;
  bool taken = true;
  for (int request = 0; request < 60; ++request) {
    switch (request % 4) {
    case 0:
      session.engine.launchClip(session.project(), a);
      break;
    case 1:
      session.engine.launchScene(session.project(), second);
      break;
    case 2:
      session.engine.stopTrack(session.project(), track.track);
      break;
    default:
      session.engine.backToArrangement(session.project(), std::nullopt);
      break;
    }
    const std::uint64_t wanted = session.engine.sessionRequests();
    std::int64_t reads = 0;
    while (session.stateOf(track.track).request < wanted && !threw.load() &&
           ++reads < maxReads) {
    }
    taken = taken && session.stateOf(track.track).request >= wanted;
  }
  done.store(true);
  device.join();
  CHECK(taken);
  CHECK(!threw.load());
  session.engine.closeSystemDevice();
  CHECK(session.assertions.count() == 0);
}

namespace {

/// The track's scheduler on one playing block, as in a block that began
/// before the last change and runs the graph made for it: on the requests
/// that block took (SessionControl::beginBlock()), none of which may be
/// taken by a lane made since.
internal::LaneState blockBeganBefore(Engine &engine, TrackId track) {
  internal::SequencerPlugin &sequencer =
      *internal::TracktionAccess::projection(engine)
           .tracks()
           .at(track)
           .sequencer;
  const auto content = sequencer.publishedSession();
  REQUIRE(content != nullptr);
  std::ignore = sequencer.lane().advance(
      {
          .start = 0,
          .length = 512,
          .playing = true,
          .starting = false,
          .armed = false,
          .arrangementRecord = false,
          .startTick = std::nullopt,
      },
      content->time.atRate(48'000.0), content->timings);
  return sequencer.lane().state();
}

} // namespace

TEST_CASE("a track taken away and put back by an undo takes no request made "
          "before it came back",
          "[projection][session]") {
  Session session("projection-session-undo");
  const SceneId scene = session.addScene();
  const Session::Track track = session.addProbed();
  const ClipId clip = session.addSlotClip(
      track.track, scene,
      slotClip({makeNote(72, beat(0), beats(1), 100)}, beats(4)));
  session.engine.openManualDevice({.sampleRate = 48'000.0, .blockSize = 512});
  session.engine.play(0);
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(10'000);
  CHECK(session.stateOf(track.track).playing == clip);
  // Taken by the block that runs next, which the track's removal and the
  // undo that puts it back find under way.
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(512);
  REQUIRE(session.stateOf(track.track).queuedLaunch == clip);

  session.edit(RemoveTrack{.track = track.track});
  const auto undone = session.document.undo();
  REQUIRE(undone.has_value());
  session.engine.applyChanges(session.project(), undone.value_or(ChangeSet{}));
  const internal::LaneState taken =
      blockBeganBefore(session.engine, track.track);
  CHECK(taken.queued == internal::LaneState::Queued::None);
  CHECK(!taken.playing.has_value());
  session.engine.stop();
  std::ignore = session.engine.process(512);
  session.engine.play(0);
  std::ignore = session.engine.process(30'000);
  CHECK(heard(probeOf(session.engine, track.probe)).empty());
  const TrackSession state = session.stateOf(track.track);
  CHECK(!state.playing.has_value());
  CHECK(!state.remembered.has_value());
  CHECK(!state.queuedLaunch.has_value());
  CHECK(!state.suspended);
}

TEST_CASE("a project set anew takes no request made for the one before",
          "[projection][session]") {
  Session session("projection-session-reset");
  const SceneId scene = session.addScene();
  const Session::Track track = session.addProbed();
  const ClipId clip = session.addSlotClip(
      track.track, scene,
      slotClip({makeNote(72, beat(0), beats(1), 100)}, beats(4)));
  session.engine.openManualDevice({.sampleRate = 48'000.0, .blockSize = 512});
  session.engine.play(0);
  std::ignore = session.engine.process(10'000);
  // Taken by the block that runs next, which the project set anew finds
  // under way.
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(512);
  REQUIRE(session.stateOf(track.track).queuedLaunch == clip);
  // The same identities, as a project read from a file has.
  session.engine.setProject(session.project(), session.scratch);
  const internal::LaneState taken =
      blockBeganBefore(session.engine, track.track);
  CHECK(taken.queued == internal::LaneState::Queued::None);
  CHECK(!taken.playing.has_value());
  session.engine.play(0);
  std::ignore = session.engine.process(30'000);
  CHECK(heard(probeOf(session.engine, track.probe)).empty());
  CHECK(!session.stateOf(track.track).playing.has_value());
}

TEST_CASE("a block that goes on as the one before needs the room it needed "
          "before the session",
          "[projection][session]") {
  namespace te = tracktion;
  Session session("projection-session-steady-room");
  const Session::Track track = session.addProbed();
  // A hundred notes held across the blocks below, none starting there.
  std::vector<lina::model::Note> notes;
  notes.reserve(100);
  for (int pitch = 20; pitch < 120; ++pitch) {
    notes.push_back(
        makeNote(static_cast<std::uint8_t>(pitch), beat(0), beats(16), 50));
  }
  session.addClip(track.track, makeMidiClip(beat(0), beats(16), notes));
  auto &sequencer = *internal::TracktionAccess::projection(session.engine)
                         .tracks()
                         .at(track.track)
                         .sequencer;
  session.engine.openManualDevice({.sampleRate = 48'000.0, .blockSize = 512});
  session.engine.play(0);
  std::ignore = session.engine.process(std::int64_t{10} * 512);
  // As much coming in as the buffers have room for: the block adds
  // nothing, so it is passed on as it came.
  te::MidiMessageArray messages;
  for (std::size_t index = 0; index < sequencer.room(); ++index) {
    messages.addMidiMessage(juce::MidiMessage::controllerEvent(1, 7, 1), 0.0,
                            te::MPESourceID{});
  }
  const te::PluginRenderContext context(
      nullptr, juce::AudioChannelSet::stereo(), 0, 512, &messages, 0.0,
      {te::TimePosition::fromSamples(10 * 512, 48'000.0),
       te::TimePosition::fromSamples(11 * 512, 48'000.0)},
      true, false, false, false);
  sequencer.applyToBuffer(context);
  CHECK(sequencer.blocksDropped() == 0);
  CHECK(!messages.isAllNotesOff);
  CHECK(static_cast<std::size_t>(messages.size()) == sequencer.room());
}

TEST_CASE("a slot clip goes on, and the transport's stop is seen, while the "
          "newest sequence was made for another rate",
          "[projection][session]") {
  namespace te = tracktion;
  Session session("projection-session-rate");
  const SceneId scene = session.addScene();
  const Session::Track track = session.addProbed();
  const ClipId clip = session.addSlotClip(
      track.track, scene,
      slotClip({makeNote(72, beat(0), beats(2), 100)}, beats(4)));
  auto &sequencer = *internal::TracktionAccess::projection(session.engine)
                         .tracks()
                         .at(track.track)
                         .sequencer;
  session.engine.openManualDevice({.sampleRate = 48'000.0, .blockSize = 512});
  session.engine.play(0);
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(1'024);
  CHECK(heard(probeOf(session.engine, track.probe)) == std::vector{on(0, 72)});
  // Published for 44.1 kHz, as a change of device in flight leaves it.
  const auto before = sequencer.publishedSession();
  REQUIRE(before != nullptr);
  internal::SessionContent moved = *before;
  moved.time = internal::TimeMap(Tempo{}, 44'100.0);
  const auto other =
      std::make_shared<const internal::SessionContent>(std::move(moved));
  sequencer.publish(sequencer.published()->clips(), 44'100.0, other);
  const auto block = [&](te::MidiMessageArray &messages, std::int64_t frame,
                         bool playing) {
    messages.clear();
    const te::PluginRenderContext context(
        nullptr, juce::AudioChannelSet::stereo(), 0, 512, &messages, 0.0,
        {te::TimePosition::fromSamples(frame, 48'000.0),
         te::TimePosition::fromSamples(frame + 512, 48'000.0)},
        playing, false, false, false);
    sequencer.applyToBuffer(context);
  };
  te::MidiMessageArray messages;
  // The note goes on, placed at the plugin's own rate...
  block(messages, 1'024, true);
  CHECK(messages.isEmpty());
  // ...and ends with the transport, which the scheduler sees.
  block(messages, 1'536, false);
  REQUIRE(messages.size() == 1);
  CHECK(messages.begin()->isNoteOff());
  CHECK(session.stateOf(track.track).remembered == clip);
  CHECK(session.assertions.count() == 0);
}

TEST_CASE("a render plays the arrangement alone and leaves the session as it "
          "was",
          "[projection][session]") {
  Session session("projection-session-render");
  const SceneId first = session.addScene();
  const SceneId second = session.addScene();
  const Session::Track track = session.addProbed();
  session.addClip(
      track.track,
      makeMidiClip(beat(0), beats(16), {makeNote(40, beat(0), beats(16), 20)}));
  const ClipId a = session.addSlotClip(
      track.track, first,
      slotClip({makeNote(72, beat(0), beats(1), 100)}, beats(4)));
  const ClipId b = session.addSlotClip(
      track.track, second,
      slotClip({makeNote(79, beat(0), beats(1), 100)}, beats(4)));
  const RenderRequest request{
      .format = {.sampleRate = 48'000.0, .blockSize = 512},
      .startFrame = 0,
      .frameCount = 200'000,
  };
  // Before anything was launched: the arrangement.
  const AudioBuffer arrangement = session.engine.renderOffline(request);
  REQUIRE(firstSoundingFrame(arrangement.channels.at(0)) == 0);

  session.engine.openManualDevice(request.format);
  session.engine.play(0);
  session.engine.launchClip(session.project(), a);
  std::ignore = session.engine.process(150'000);
  session.engine.launchClip(session.project(), b);
  std::ignore = session.engine.process(512);
  const std::vector<TrackSession> live = session.engine.sessionState();
  REQUIRE(live.front().playing == a);
  REQUIRE(live.front().queuedLaunch == b);
  REQUIRE(live.front().suspended);

  CHECK(identical(session.engine.renderOffline(request), arrangement));
  CHECK(session.engine.sessionState() == live);
  const auto file = session.scratch / "render.wav";
  REQUIRE(session.engine.renderToWavFile(request, file).has_value());
  const AudioBuffer exported = readWav(file);
  CHECK(maxDifference(exported.channels.at(0), arrangement.channels.at(0)) ==
        0.0F);
  CHECK(session.engine.sessionState() == live);

  // The live session goes on where it was: the clip that played starts
  // again with the transport.
  std::ignore = heard(probeOf(session.engine, track.probe));
  session.engine.play(0);
  std::ignore = session.engine.process(1'000);
  CHECK(heard(probeOf(session.engine, track.probe)) == std::vector{on(0, 72)});
  CHECK(session.assertions.count() == 0);
}

TEST_CASE("a slot note sounding when its clip is replaced, the track goes back "
          "to its arrangement, or the clip is deleted, ends right there",
          "[projection][session]") {
  Session session("projection-session-note-ends");
  const SceneId first = session.addScene();
  const SceneId second = session.addScene();
  const Session::Track track = session.addProbed();
  session.addClip(
      track.track,
      makeMidiClip(beat(0), beats(32), {makeNote(40, beat(0), beats(32), 20)}));
  const ClipId a = session.addSlotClip(
      track.track, first,
      slotClip({makeNote(72, beat(0), beats(3), 100)}, beats(4)));
  const ClipId b = session.addSlotClip(
      track.track, second,
      slotClip({makeNote(79, beat(0), beats(3), 100)}, beats(4)));
  session.setQuantisation(LaunchQuantisation::Quarter);
  session.engine.openManualDevice({.sampleRate = 48'000.0, .blockSize = 512});
  session.engine.play(0);
  session.engine.launchClip(session.project(), a);
  std::ignore = session.engine.process(30'000);
  // Replaced on beat 2, with 72 sounding.
  session.engine.launchClip(session.project(), b);
  std::ignore = session.engine.process(30'000);
  // Back to the arrangement at frame 60000, with 79 sounding.
  session.engine.backToArrangement(session.project(), track.track);
  std::ignore = session.engine.process(10'000);
  // Launched again on beat 3, and deleted at frame 80000 with 72 sounding.
  session.engine.launchClip(session.project(), a);
  std::ignore = session.engine.process(10'000);
  session.edit(RemoveClip{a});
  std::ignore = session.engine.process(10'000);
  const std::vector<Heard> expected{
      on(0, 72),           off(2 * quarter, 72), on(2 * quarter, 79),
      off(60'000, 79),     on(60'000, 40, 20),   off(3 * quarter, 40),
      on(3 * quarter, 72), off(80'000, 72),
  };
  CHECK(heard(probeOf(session.engine, track.probe)) == expected);
  CHECK(!session.stateOf(track.track).playing.has_value());
  CHECK(session.stateOf(track.track).suspended);
}

TEST_CASE("slot clips, scenes and launches build no playback graph",
          "[projection][session]") {
  Session session("projection-session-graphs");
  const SceneId scene = session.addScene();
  const Session::Track track = session.addProbed();
  const auto &witness = *internal::TracktionAccess::projection(session.engine)
                             .tracks()
                             .at(track.track)
                             .sequencer;
  session.engine.openManualDevice({.sampleRate = 48'000.0, .blockSize = 512});
  session.engine.play(0);
  std::ignore = session.engine.process(512);
  const std::uint64_t before = witness.graphsPrepared();
  const ClipId clip = session.addSlotClip(
      track.track, scene,
      slotClip({makeNote(72, beat(0), beats(1), 100)}, beats(4)));
  const SceneId other = session.addScene();
  session.edit(
      AddNotes{.clip = clip, .notes = {makeNote(74, beat(1), beats(1), 90)}});
  const LoopSettings shorter{
      .enabled = true,
      .start = TickPosition(),
      .length = beats(2),
  };
  session.set(clip, LoopValue{shorter});
  std::ignore = session.engine.process(512);
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(100'000);
  session.engine.launchScene(session.project(), other);
  std::ignore = session.engine.process(100'000);
  session.engine.launchScene(session.project(), scene);
  session.engine.stopTrack(session.project(), track.track);
  session.engine.stopAllClips(session.project());
  session.engine.backToArrangement(session.project(), std::nullopt);
  std::ignore = session.engine.process(512);
  session.edit(RemoveClip{clip});
  session.edit(RemoveScene{other});
  std::ignore = session.engine.process(512);
  CHECK(witness.graphsPrepared() == before);
}

TEST_CASE("a sequencer that has slot clips but was never prepared for a device "
          "plays nothing and leaves its track's session alone",
          "[projection][session]") {
  namespace te = tracktion;
  Session session("projection-session-unprepared");
  const SceneId scene = session.addScene();
  const Session::Track track = session.addProbed();
  const ClipId clip = session.addSlotClip(
      track.track, scene,
      slotClip({makeNote(72, beat(0), beats(1), 100)}, beats(4)));
  auto &sequencer = *internal::TracktionAccess::projection(session.engine)
                         .tracks()
                         .at(track.track)
                         .sequencer;
  REQUIRE(sequencer.publishedSession() != nullptr);
  REQUIRE(sequencer.graphsPrepared() == 0);
  session.engine.launchClip(session.project(), clip);
  te::MidiMessageArray messages;
  const te::PluginRenderContext context(
      nullptr, juce::AudioChannelSet::stereo(), 0, 512, &messages, 0.0,
      {te::TimePosition::fromSamples(0, 48'000.0),
       te::TimePosition::fromSamples(512, 48'000.0)},
      true, false, false, false);
  sequencer.applyToBuffer(context);
  CHECK(messages.isEmpty());
  CHECK(sequencer.blocksDropped() == 0);
  const TrackSession state = session.stateOf(track.track);
  CHECK(!state.playing.has_value());
  CHECK(!state.queuedLaunch.has_value());
  CHECK(!state.suspended);
  CHECK(state.request == 0);
}

TEST_CASE("a MIDI clip that plays stops at once when it is moved to another "
          "slot, its note ending there",
          "[projection][session]") {
  Session session("projection-session-move");
  const SceneId first = session.addScene();
  const SceneId second = session.addScene();
  const Session::Track track = session.addProbed();
  const ClipId clip = session.addSlotClip(
      track.track, first,
      slotClip({makeNote(72, beat(0), beats(4), 100)}, beats(4)));
  session.startFresh(48'000.0, 512);
  session.engine.launchClip(session.project(), clip);
  std::ignore = session.engine.process(10'000);
  session.edit(MoveClip{
      .clip = clip,
      .container = session.slotOf(track.track, second),
      .position = TickPosition(),
  });
  std::ignore = session.engine.process(10'000);
  CHECK(heard(probeOf(session.engine, track.probe)) ==
        std::vector{on(0, 72), off(10'000, 72)});
  CHECK(!session.stateOf(track.track).playing.has_value());
}
