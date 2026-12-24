// SPDX-License-Identifier: GPL-3.0-or-later
//
// For the tests of recording, monitoring and the metronome: a document and an
// engine whose manual device is fed a known signal, and what the probe heard.
// At 120 beats per minute and 48 kHz a quarter note is 24,000 frames and
// 15,120 ticks.
#ifndef LINA_TESTS_ENGINE_RECORDING_FIXTURE_HPP
#define LINA_TESTS_ENGINE_RECORDING_FIXTURE_HPP

#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/tracktion_access.hpp"
#include "lina/engine/testing/test_plugins.hpp"
#include "projection_fixture.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace lina::engine::testing::recording {

using namespace lina::model;

constexpr double sampleRate = 48'000.0;
constexpr std::int64_t quarter = 24'000;
constexpr std::int64_t bar = 4 * quarter;
constexpr std::int64_t barTicks = 4 * ticksPerQuarter;
/// The 5 ms fade of hearing the input.
constexpr std::int64_t fade = 240;

/// What arrives at an input on device frame `frame`: never silent, never
/// the same twice in a while.
inline float signal(std::int64_t frame) {
  const auto t = static_cast<double>(frame);
  return static_cast<float>((0.25 * std::sin(t * 0.0101)) +
                            (0.125 * std::sin(t * 0.00377)) + 0.01);
}

/// `frames` frames of the signal from device frame `from`, on one channel.
inline ManualInput input(std::int64_t from, std::int64_t frames) {
  ManualInput made;
  made.channels.emplace_back(static_cast<std::size_t>(frames));
  for (std::int64_t index = 0; index < frames; ++index) {
    made.channels.front().at(static_cast<std::size_t>(index)) =
        signal(from + index);
  }
  return made;
}

/// A fixture whose manual device runs on a count of device frames, fed
/// with the signal.
struct Recording : ProjectionFixture {
  explicit Recording(std::string_view name) : ProjectionFixture(name) {
    engine.setRecordingFolder(scratch / "recordings");
  }

  void open(std::int64_t inputLatency = 0, std::int64_t outputLatency = 0) {
    engine.openManualDevice({.sampleRate = sampleRate, .blockSize = 512},
                            {
                                .inputChannels = 1,
                                .inputLatency = inputLatency,
                                .outputLatency = outputLatency,
                            });
    device = 0;
  }

  /// Plays and stops once: the manual device runs the playback graph, and
  /// so its inputs, only once play() has built it.
  void warmUp() {
    engine.play(0);
    engine.stop();
    run(512);
  }

  /// Every take finished so far, once whatever waits has been written.
  std::vector<RecordedTake> takes() {
    engine.flushRecordings();
    return engine.takeRecordings();
  }

  /// Runs `frames` frames with the signal at the input.
  AudioBuffer run(std::int64_t frames) {
    const AudioBuffer out = engine.process(frames, input(device, frames));
    device += frames;
    return out;
  }

  TrackId audioTrack(Monitoring monitoring, bool armed) {
    const TrackId track = addTrack(TrackKind::Audio);
    set(track, InputValue{AudioInput{.channel = 0, .stereo = false}});
    set(track, MonitoringValue{monitoring});
    set(track, ArmedValue{armed});
    return track;
  }

  SlotId slotOf(TrackId track, SceneId scene) {
    const Track *found = findTrack(project(), track);
    REQUIRE(found != nullptr);
    const auto slot = std::ranges::find(found->slots, scene, &Slot::scene);
    REQUIRE(slot != found->slots.end());
    return slot->id;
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

  std::int64_t device = 0;
};

/// True when every sample of [from, to) of both channels is `value`.
inline bool steady(const AudioBuffer &audio, std::size_t from, std::size_t to,
                   float value) {
  for (const auto &channel : audio.channels) {
    for (std::size_t index = from; index < to; ++index) {
      if (channel.at(index) != value) {
        return false;
      }
    }
  }
  return true;
}

inline MidiProbe &probeOf(Engine &engine, DeviceId device) {
  return dynamic_cast<MidiProbe &>(
      *internal::TracktionAccess::projection(engine)
           .devices()
           .at(device)
           .plugin);
}

/// The note messages the probe saw, without the blocks that ended all notes
/// and without controllers.
inline std::vector<MidiProbe::Note> notesOf(MidiProbe &probe) {
  std::vector<MidiProbe::Note> notes;
  for (const MidiProbe::Note &note : probe.take()) {
    if (!note.allNotesOff && note.controller < 0) {
      notes.push_back(note);
    }
  }
  return notes;
}

} // namespace lina::engine::testing::recording

#endif // LINA_TESTS_ENGINE_RECORDING_FIXTURE_HPP
