// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a MIDI clip in a session slot plays once it is launched, worked out on
// the main thread in ticks counted from the launch, so that the audio thread
// can place it at whatever boundary it is launched on
// (docs/design/05-session-workflow.md, "Clip playback settings").
//
// A slot clip launched on tick B plays exactly what an arrangement clip at
// position B would play (midi_events.hpp), with one difference: a looping
// slot clip has no end. It plays its content from the content start to the
// loop end and then repeats the loop range until it is stopped or replaced.
// When the loop is off, or the content start lies at or behind the loop end,
// it plays its length once and ends. The rules for notes are those of
// midi_events.hpp: a note sounds when its start lies in the stretch played,
// is cut at the end of the stretch (loop end, clip end), every edge falls on
// the nearest frame, a note lasts at least one frame, and a note ends where
// the next note of its pitch starts; a note left with no frame is not played.
// Since frames depend on where the clip is placed and on the tempo, those
// last rules are applied by the audio thread (forEachNote()), from what this
// works out in ticks.
//
// The parts of a launched clip are its intro, from the launch for
// timing().introTicks, and, for a clip that loops, the cycles that follow it,
// each timing().cycleTicks long.
#ifndef LINA_ENGINE_INTERNAL_SESSION_PATTERN_HPP
#define LINA_ENGINE_INTERNAL_SESSION_PATTERN_HPP

#include "lina/engine/internal/midi_events.hpp"
#include "lina/engine/internal/sequence.hpp"
#include "lina/engine/internal/time_map.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace lina::engine::internal {

/// How a slot clip runs from its launch, in ticks: what the session's
/// scheduler (session_lane.hpp) needs to know of any clip, MIDI or audio.
struct ClipTiming {
  /// The first stretch, from the content start. For a clip that does not
  /// loop, its whole length: it ends there.
  std::int64_t introTicks{0};
  /// The length of the loop range a looping clip repeats after its intro;
  /// zero for a clip that does not loop.
  std::int64_t cycleTicks{0};

  [[nodiscard]] bool loops() const [[clang::nonblocking]] {
    return cycleTicks > 0;
  }

  friend bool operator==(const ClipTiming &, const ClipTiming &) = default;
};

/// The timing of a slot clip with these settings.
[[nodiscard]] ClipTiming clipTiming(const model::ClipExtent &extent,
                                    const model::LoopSettings &loop);

/// One note of a pattern: [on, off) in ticks from the start of its part, off
/// already cut at the end of the part.
struct PatternNote {
  std::int64_t on{0};
  std::int64_t off{0};
  std::uint8_t pitch{0};
  std::uint8_t velocity{0};

  friend bool operator==(const PatternNote &, const PatternNote &) = default;
};

/// A note of a launched clip as it sounds: [on, off) in frames.
struct LaunchedNote {
  std::int64_t on{0};
  std::int64_t off{0};
  std::uint8_t pitch{0};
  std::uint8_t velocity{0};

  friend bool operator==(const LaunchedNote &, const LaunchedNote &) = default;
};

class SessionPattern {
public:
  /// The part a note belongs to: the intro, or cycle 0, 1, 2 and on.
  static constexpr std::int64_t intro = -1;

  explicit SessionPattern(const MidiClipContent &clip);

  [[nodiscard]] const ClipTiming &timing() const { return timing_; }
  /// By start, then pitch.
  [[nodiscard]] const std::vector<PatternNote> &introNotes() const {
    return parts_.at(0).notes;
  }
  [[nodiscard]] const std::vector<PatternNote> &cycleNotes() const {
    return parts_.at(1).notes;
  }

  /// Calls `each(const LaunchedNote &)`, in order of start, for every note
  /// of the clip launched on tick `launch` that starts on a frame in [from,
  /// to) and is played (see the header). Frames before the launch hold
  /// nothing; nothing starts at or behind `time.horizonFrame()`, and nothing
  /// ends behind it.
  template <class Each>
  void forEachNote(std::int64_t launch, std::int64_t from, std::int64_t to,
                   const TimeMap &time, const Each &each) const
      [[clang::nonblocking]];

  /// How many notes start on a frame in [from, to), counting those that
  /// are not played: at least as many as forEachNote() calls for.
  [[nodiscard]] std::size_t startsIn(std::int64_t launch, std::int64_t from,
                                     std::int64_t to, const TimeMap &time) const
      [[clang::nonblocking]];

  /// The note of `pitch` that is played, starts before `frame` and ends on
  /// it or later, of the clip launched on tick `launch`; or nothing.
  [[nodiscard]] std::optional<LaunchedNote>
  across(std::size_t pitch, std::int64_t launch, std::int64_t frame,
         const TimeMap &time) const [[clang::nonblocking]];

  /// The most notes that start in any `ticks` ticks of the launched clip.
  [[nodiscard]] std::size_t densestStart(std::int64_t ticks) const;

private:
  static constexpr std::uint32_t none =
      std::numeric_limits<std::uint32_t>::max();

  /// Where the next note of the same pitch is.
  struct Next {
    /// Index into the notes of `cyclePart` ? cycle : intro, or `none`.
    std::uint32_t index{none};
    bool inCycle{false};
    /// Cycles after the note's own part: 0 within the part, 1 into the next
    /// cycle; from the intro into cycle 0 it is also 0.
    std::int64_t cycleStep{0};
  };

  struct Part {
    std::vector<PatternNote> notes;
    std::vector<Next> next;
    /// Indices into `notes` by pitch: those of pitch p are
    /// byPitch[first[p], first[p + 1]), by start.
    std::vector<std::uint32_t> byPitch;
    std::array<std::uint32_t, midiPitchCount + 1> first{};
  };

  [[nodiscard]] std::int64_t partStart(std::int64_t part) const
      [[clang::nonblocking]] {
    return part == intro ? 0 : timing_.introTicks + (part * timing_.cycleTicks);
  }
  [[nodiscard]] const Part &partOf(std::int64_t part) const
      [[clang::nonblocking]] {
    return parts_.at(part == intro ? 0 : 1);
  }
  /// The part that holds tick `tick` (counted from the launch), which must
  /// not be negative; past the end of a clip that does not loop, the intro.
  [[nodiscard]] std::int64_t partAt(std::int64_t tick) const
      [[clang::nonblocking]];
  /// The note as it sounds: frames, cut at the next note of its pitch and at
  /// the horizon; nothing for a note left without a frame. Only for notes
  /// that start before the horizon (forEachNote(), across()).
  [[nodiscard]] std::optional<LaunchedNote>
  sound(std::int64_t launch, std::int64_t part, std::size_t index,
        const TimeMap &time) const [[clang::nonblocking]];
  /// The first note of the part whose start (from the launch) is `tick` or
  /// later.
  [[nodiscard]] std::size_t firstFrom(std::int64_t part,
                                      std::int64_t tick) const
      [[clang::nonblocking]];
  void link();

  ClipTiming timing_;
  /// The intro and the cycle.
  std::array<Part, 2> parts_;
};

template <class Each>
void SessionPattern::forEachNote(std::int64_t launch, std::int64_t from,
                                 std::int64_t to, const TimeMap &time,
                                 const Each &each) const
    [[clang::nonblocking]] {
  const std::int64_t horizon = time.horizonFrame();
  to = std::min(to, horizon);
  if (from >= to) {
    return;
  }
  // The ticks, from the launch, that lie on frames in [from, to).
  const std::int64_t first =
      std::max<std::int64_t>(time.firstTickFrom(from) - launch, 0);
  const std::int64_t last = time.firstTickFrom(to) - launch;
  if (last <= first) {
    return;
  }
  for (std::int64_t part = partAt(first);; ++part) {
    const std::int64_t start = partStart(part);
    if (start >= last ||
        (part != intro && (!timing_.loops() || cycleNotes().empty()))) {
      return;
    }
    const auto &notes = partOf(part).notes;
    for (std::size_t index = firstFrom(part, first);
         index < notes.size() && start + notes.at(index).on < last; ++index) {
      if (const auto note = sound(launch, part, index, time)) {
        each(*note);
      }
    }
  }
}

} // namespace lina::engine::internal

#endif // LINA_ENGINE_INTERNAL_SESSION_PATTERN_HPP
