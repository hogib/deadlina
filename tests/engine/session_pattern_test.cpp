// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a MIDI clip in a slot plays once launched (session_pattern.hpp),
// without an engine. The oracle is the arrangement: a slot clip launched on
// tick B and stopped on tick S plays exactly what the same clip plays as an
// arrangement clip at position B, S - B long (midi_events.hpp), whose own
// tests check it against the definitions.

#include <catch2/catch_test_macros.hpp>

#include "lina/engine/internal/midi_events.hpp"
#include "lina/engine/internal/sequence.hpp"
#include "lina/engine/internal/session_pattern.hpp"
#include "support/builders.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <tuple>
#include <vector>

using namespace lina::engine::internal;
using namespace lina::model;
using lina::model::testing::beat;
using lina::model::testing::beats;
using lina::model::testing::makeNote;

namespace {

Tempo tempoOf(std::int32_t hundredths) {
  const auto tempo = Tempo::fromHundredths(hundredths);
  REQUIRE(tempo.has_value());
  return tempo.value_or(Tempo{});
}

/// 120 beats per minute at 48 kHz: 24000 frames to the quarter note.
TimeMap plainTime() { return {Tempo{}, 48'000.0}; }

MidiClipContent slotClip(TickDuration length, std::vector<Note> notes,
                         LoopSettings loop = LoopSettings(),
                         TickPosition contentStart = {}) {
  MidiClipContent clip;
  clip.extent.length = length;
  clip.extent.contentStart = contentStart;
  clip.loop = loop;
  clip.notes = std::move(notes);
  return clip;
}

/// Every note the pattern plays from `launch` until frame `stop`, cut there
/// as stopping the clip cuts it.
std::vector<LaunchedNote> launched(const SessionPattern &pattern,
                                   std::int64_t launch, std::int64_t stop,
                                   const TimeMap &time) {
  // Room made beforehand: the callback runs where nothing may allocate.
  std::vector<LaunchedNote> notes;
  notes.reserve(pattern.startsIn(launch, 0, stop, time));
  pattern.forEachNote(launch, 0, stop, time, [&](const LaunchedNote &note) {
    notes.push_back(note);
    notes.back().off = std::min(note.off, stop);
  });
  return notes;
}

/// The notes of an arrangement clip's events, paired by pitch.
std::vector<LaunchedNote> placed(const ClipEvents &events) {
  std::map<int, LaunchedNote> open;
  std::vector<LaunchedNote> notes;
  for (const NoteEvent &event : events.events) {
    if (event.isNoteOn()) {
      open[event.pitch] = {
          .on = event.frame,
          .off = 0,
          .pitch = event.pitch,
          .velocity = event.velocity,
      };
    } else {
      LaunchedNote note = open.at(event.pitch);
      note.off = event.frame;
      notes.push_back(note);
      open.erase(event.pitch);
    }
  }
  REQUIRE(open.empty());
  return notes;
}

void sortNotes(std::vector<LaunchedNote> &notes) {
  std::ranges::sort(notes, [](const LaunchedNote &a, const LaunchedNote &b) {
    return std::tie(a.on, a.pitch, a.off) < std::tie(b.on, b.pitch, b.off);
  });
}

/// Random clips that keep the document's rules: notes of a pitch never
/// overlap, a few pitches so that they often follow each other, and notes
/// down to one tick long, shorter than a frame.
class Clips {
public:
  explicit Clips(std::uint32_t seed) : random_(seed) {}

  std::int64_t below(std::int64_t bound) {
    return static_cast<std::int64_t>(random_() %
                                     static_cast<std::uint64_t>(bound));
  }

  MidiClipContent next() {
    std::vector<Note> notes;
    const auto count = below(24);
    for (std::int64_t index = 0; index < count; ++index) {
      const std::int64_t length =
          below(3) == 0 ? 1 + below(40) : 1 + below(2 * ticksPerQuarter);
      notes.push_back(makeNote(static_cast<std::uint8_t>(60 + below(4)),
                               TickPosition{below(16 * ticksPerQuarter)},
                               TickDuration{length},
                               static_cast<std::uint8_t>(1 + below(127))));
    }
    std::ranges::sort(notes, [](const Note &a, const Note &b) {
      return std::tie(a.start, a.pitch) < std::tie(b.start, b.pitch);
    });
    std::map<int, Note *> last;
    std::erase_if(notes, [&](const Note &note) {
      const auto found = last.find(note.pitch);
      return found != last.end() && found->second->start == note.start;
    });
    for (Note &note : notes) {
      if (const auto found = last.find(note.pitch); found != last.end()) {
        Note &before = *found->second;
        before.length.ticks = std::min(before.length.ticks,
                                       note.start.ticks - before.start.ticks);
      }
      last[note.pitch] = &note;
    }
    MidiClipContent clip;
    clip.notes = std::move(notes);
    clip.extent.contentStart = TickPosition{below(4 * ticksPerQuarter)};
    clip.extent.length = TickDuration{1 + below(20 * ticksPerQuarter)};
    clip.loop.enabled = below(4) != 0;
    clip.loop.start = TickPosition{below(8 * ticksPerQuarter)};
    clip.loop.length = below(4) == 0
                           ? TickDuration{1 + below(1'000)}
                           : TickDuration{1 + below(8 * ticksPerQuarter)};
    return clip;
  }

private:
  std::mt19937 random_;
};

} // namespace

TEST_CASE("a slot clip's timing: its intro, then its loop range for ever",
          "[session-pattern]") {
  const LoopSettings loop{
      .enabled = true,
      .start = beat(2),
      .length = beats(4),
  };
  // Content start before the loop end: intro to the loop end, then cycles.
  CHECK(
      clipTiming({.position = {}, .length = beats(16), .contentStart = beat(1)},
                 loop) == ClipTiming{.introTicks = 5 * ticksPerQuarter,
                                     .cycleTicks = 4 * ticksPerQuarter});
  // At or behind the loop end, or with the loop off: its length, once.
  CHECK(
      clipTiming({.position = {}, .length = beats(16), .contentStart = beat(6)},
                 loop) ==
      ClipTiming{.introTicks = 16 * ticksPerQuarter, .cycleTicks = 0});
  CHECK(!clipTiming(
             {.position = {}, .length = beats(3), .contentStart = {}},
             {.enabled = false, .start = TickPosition(), .length = beats(1)})
             .loops());
}

TEST_CASE("a launched clip starts its notes from the launch, and loops its "
          "range after the intro",
          "[session-pattern]") {
  // Loop [1, 3) beats, content from beat 0: an intro of three beats, to
  // the loop end; then the two-beat loop.
  const SessionPattern pattern(
      slotClip(beats(8),
               {
                   makeNote(60, beat(0), beats(1), 100),
                   makeNote(64, beat(2), beats(4), 90),
               },
               {.enabled = true, .start = beat(1), .length = beats(2)}));
  CHECK(pattern.timing() == ClipTiming{.introTicks = 3 * ticksPerQuarter,
                                       .cycleTicks = 2 * ticksPerQuarter});
  // Launched on beat 4 (frame 96000): 60 at 96000 for a beat; 64 at beat 6,
  // cut at the loop end (beat 7); then 64 again at beat 8, 10 and on, each
  // cut by the cycle end.
  constexpr std::int64_t quarter = 24'000;
  const auto notes =
      launched(pattern, 4 * ticksPerQuarter, 12 * quarter, plainTime());
  const std::vector<LaunchedNote> expected{
      {.on = 4 * quarter, .off = 5 * quarter, .pitch = 60, .velocity = 100},
      {.on = 6 * quarter, .off = 7 * quarter, .pitch = 64, .velocity = 90},
      {.on = 8 * quarter, .off = 9 * quarter, .pitch = 64, .velocity = 90},
      {.on = 10 * quarter, .off = 11 * quarter, .pitch = 64, .velocity = 90},
  };
  CHECK(notes == expected);
  CHECK(pattern.startsIn(4 * ticksPerQuarter, 0, 12 * quarter, plainTime()) ==
        4);
  // Nothing before the launch, nor across its first frame; nothing in a
  // stretch with no tick in it, or an empty one.
  CHECK(
      launched(pattern, 4 * ticksPerQuarter, 4 * quarter, plainTime()).empty());
  CHECK(!pattern.across(60, 4 * ticksPerQuarter, 4 * quarter, plainTime()));
  CHECK(pattern.startsIn(4 * ticksPerQuarter, 4 * quarter, 4 * quarter,
                         plainTime()) == 0);
  const auto tempo = Tempo::fromHundredths(2'000);
  REQUIRE(tempo.has_value());
  const TimeMap slow(tempo.value_or(Tempo{}), 96'000.0);
  // A tick is 9.5 frames here: frames 1 to 9 hold none.
  std::size_t calls = 0;
  pattern.forEachNote(0, 1, 9, slow, [&](const LaunchedNote &) { ++calls; });
  pattern.forEachNote(0, slow.horizonFrame(), slow.horizonFrame() + 10, slow,
                      [&](const LaunchedNote &) { ++calls; });
  CHECK(calls == 0);
}

TEST_CASE("a clip that does not loop plays its length once",
          "[session-pattern]") {
  const SessionPattern pattern(
      slotClip(beats(2), {
                             makeNote(60, beat(0), beats(1), 100),
                             makeNote(62, beat(1), beats(3), 100),
                             makeNote(64, beat(2), beats(1), 100),
                         }));
  constexpr std::int64_t quarter = 24'000;
  const auto notes = launched(pattern, 0, 100 * quarter, plainTime());
  // 64 lies at the clip end and does not sound; 62 is cut there.
  const std::vector<LaunchedNote> expected{
      {.on = 0, .off = quarter, .pitch = 60, .velocity = 100},
      {.on = quarter, .off = 2 * quarter, .pitch = 62, .velocity = 100},
  };
  CHECK(notes == expected);
  CHECK(!pattern.timing().loops());
}

TEST_CASE("a launched clip plays what the same clip plays in the arrangement "
          "at the launch",
          "[session-pattern]") {
  Clips clips(20'261'206);
  const std::vector<std::pair<std::int32_t, double>> times{
      {12'000, 48'000.0}, {13'753, 44'100.0}, {2'000, 96'000.0},
      {30'000, 22'050.0}, {9'999, 48'000.0},
  };
  for (int round = 0; round < 400; ++round) {
    CAPTURE(round);
    const MidiClipContent clip = clips.next();
    const auto &[hundredths, rate] =
        times.at(static_cast<std::size_t>(round) % times.size());
    const TimeMap time(tempoOf(hundredths), rate);
    const SessionPattern pattern(clip);
    const ClipTiming timing = pattern.timing();
    const std::int64_t launch = clips.below(200 * ticksPerQuarter);
    // A looping clip is stopped somewhere; one that does not loop ends.
    // At most a couple of hundred cycles, well inside the arrangement's
    // limit of notes per clip.
    const std::int64_t length =
        timing.loops() ? 1 + clips.below(std::min(
                                 40 * ticksPerQuarter,
                                 timing.introTicks + (200 * timing.cycleTicks)))
                       : timing.introTicks;
    MidiClipContent arranged = clip;
    arranged.extent.position = TickPosition{launch};
    arranged.extent.length = TickDuration{length};
    const std::int64_t stop = time.frame(launch + length);

    auto expected = placed(noteEvents(arranged, time));
    auto actual = launched(pattern, launch, stop, time);
    sortNotes(expected);
    sortNotes(actual);
    REQUIRE(actual == expected);

    // Across frames, it holds the notes the arrangement holds.
    const ClipPlayback playback(arranged, time);
    const std::int64_t first = time.frame(launch);
    for (int probe = 0; probe < 20 && stop > first; ++probe) {
      const std::int64_t frame = first + clips.below(stop - first);
      for (std::size_t pitch = 60; pitch < 64; ++pitch) {
        const PlayedNote *held = playback.across(pitch, frame);
        const auto mine = pattern.across(pitch, launch, frame, time);
        REQUIRE(mine.has_value() == (held != nullptr));
        if (held != nullptr && mine) {
          CHECK(mine->on == held->on);
          CHECK(std::min(mine->off, stop) == held->off);
        }
      }
    }

    // Counting the starts in a stretch never counts too few, and no
    // stretch of a block holds more than densestStart() says.
    constexpr std::int64_t block = 512;
    const std::size_t densest =
        pattern.densestStart(time.firstTickFrom(block) + 2);
    for (int probe = 0; probe < 20 && stop > first; ++probe) {
      const std::int64_t from = first + clips.below(stop - first);
      std::size_t played = 0;
      pattern.forEachNote(launch, from, from + block, time,
                          [&](const LaunchedNote &) { ++played; });
      CHECK(played <= pattern.startsIn(launch, from, from + block, time));
      CHECK(pattern.startsIn(launch, from, from + block, time) <= densest);
    }
  }
}

TEST_CASE("nothing of a launched clip starts at or behind the engine's horizon",
          "[session-pattern]") {
  const SessionPattern pattern(
      slotClip(beats(4), {makeNote(60, beat(0), beats(1), 100)},
               {.enabled = true, .start = TickPosition(), .length = beats(1)}));
  const TimeMap time = plainTime();
  const std::int64_t horizon = time.horizonFrame();
  // Launched a beat before the horizon: one note, and none past it.
  const std::int64_t launch = time.firstTickFrom(horizon) - ticksPerQuarter;
  const auto notes = launched(pattern, launch, horizon + 200'000, time);
  REQUIRE(notes.size() == 1);
  CHECK(notes.front().off <= horizon);
  // A long note across the horizon ends there.
  const SessionPattern held(
      slotClip(beats(8), {makeNote(60, beat(0), beats(8), 100)}));
  const auto cut = launched(held, launch, horizon + 200'000, time);
  REQUIRE(cut.size() == 1);
  CHECK(cut.front().off == horizon);
}

TEST_CASE("a note left without a frame of its own is not played",
          "[session-pattern]") {
  // At 300 beats per minute and 22050 Hz a tick is under a third of a
  // frame: notes on ticks 0 and 1 of one pitch start on frame 0, and the
  // first has nothing left.
  const auto tempo = Tempo::fromHundredths(30'000);
  REQUIRE(tempo.has_value());
  const TimeMap time(tempo.value_or(Tempo{}), 22'050.0);
  const std::vector<Note> close{
      makeNote(60, TickPosition{0}, TickDuration{1}, 100),
      makeNote(60, TickPosition{1}, TickDuration{100}, 90),
  };
  const SessionPattern pattern(slotClip(beats(1), close));
  const auto notes = launched(pattern, 0, 10'000, time);
  REQUIRE(notes.size() == 1);
  CHECK(notes.front().velocity == 90);
  CHECK(notes.front().on == 0);
  // Across frame 1 the second note sounds.
  const auto held = pattern.across(60, 0, 1, time);
  REQUIRE(held.has_value());
  CHECK(held.value_or(LaunchedNote{}).velocity == 90);
}

TEST_CASE("a pattern with many notes in a short loop bounds a block's starts "
          "without listing them",
          "[session-pattern]") {
  std::vector<Note> notes;
  notes.reserve(100);
  for (std::uint8_t pitch = 0; pitch < 100; ++pitch) {
    notes.push_back(makeNote(pitch, beat(0), TickDuration{1}, 100));
  }
  const SessionPattern pattern(slotClip(
      beats(1), notes,
      {.enabled = true, .start = TickPosition(), .length = TickDuration{2}}));
  // Fifteen hundred two-tick cycles: the bound is worked out, not counted.
  // 4000 frames span 2520 ticks.
  const std::size_t bound = pattern.densestStart(3'000);
  CHECK(bound >= 100 * 1'500);
  CHECK(pattern.startsIn(0, 0, 4'000, plainTime()) <= bound);
  // A loop without notes plays nothing after the intro.
  const SessionPattern empty(
      slotClip(beats(4), {makeNote(60, beat(0), beats(1), 100)},
               {.enabled = true, .start = beat(2), .length = beats(1)}));
  CHECK(empty.densestStart(1'000'000) == 1);
  CHECK(empty.startsIn(0, 0, 10'000'000, plainTime()) == 1);
}
