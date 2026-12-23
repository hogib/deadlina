// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/engine/internal/session_pattern.hpp"

#include <iterator>

namespace lina::engine::internal {

ClipTiming clipTiming(const model::ClipExtent &extent,
                      const model::LoopSettings &loop) {
  const std::int64_t contentStart = extent.contentStart.ticks;
  const std::int64_t loopEnd = loop.start.ticks + loop.length.ticks;
  // As midi_events.cpp: a content start at or behind the loop end runs
  // straight on and never loops.
  if (!loop.enabled || contentStart >= loopEnd) {
    return {.introTicks = extent.length.ticks, .cycleTicks = 0};
  }
  return {
      .introTicks = loopEnd - contentStart,
      .cycleTicks = loop.length.ticks,
  };
}

namespace {

/// The notes of `notes` that start in [from, from + length), from `from`,
/// cut at the end of that stretch.
std::vector<PatternNote> stretch(const std::vector<model::Note> &notes,
                                 std::int64_t from, std::int64_t length) {
  std::vector<PatternNote> result;
  auto note = std::ranges::lower_bound(
      notes, from, {}, [](const model::Note &n) { return n.start.ticks; });
  for (; note != notes.end() && note->start.ticks < from + length; ++note) {
    const std::int64_t on = note->start.ticks - from;
    result.push_back({
        .on = on,
        .off = std::min(on + note->length.ticks, length),
        .pitch = note->pitch,
        .velocity = note->velocity,
    });
  }
  return result;
}

} // namespace

SessionPattern::SessionPattern(const MidiClipContent &clip)
    : timing_(clipTiming(clip.extent, clip.loop)) {
  parts_.at(0).notes =
      stretch(clip.notes, clip.extent.contentStart.ticks, timing_.introTicks);
  if (timing_.loops()) {
    parts_.at(1).notes =
        stretch(clip.notes, clip.loop.start.ticks, timing_.cycleTicks);
  }
  link();
}

void SessionPattern::link() {
  for (Part &part : parts_) {
    std::array<std::uint32_t, midiPitchCount> counts{};
    for (const PatternNote &note : part.notes) {
      ++counts.at(note.pitch % midiPitchCount);
    }
    for (std::size_t pitch = 0; pitch < midiPitchCount; ++pitch) {
      part.first.at(pitch + 1) = part.first.at(pitch) + counts.at(pitch);
    }
    part.byPitch.resize(part.notes.size());
    std::array<std::uint32_t, midiPitchCount> placed{};
    for (std::size_t index = 0; index < part.notes.size(); ++index) {
      const std::size_t pitch = part.notes.at(index).pitch % midiPitchCount;
      part.byPitch.at(part.first.at(pitch) + placed.at(pitch)++) =
          static_cast<std::uint32_t>(index);
    }
  }
  // The note that follows each one in its pitch: later in its part, else
  // the first of the pitch in the next cycle.
  const Part &cycle = parts_.at(1);
  for (std::size_t which = 0; which < parts_.size(); ++which) {
    Part &part = parts_.at(which);
    part.next.assign(part.notes.size(), Next{});
    for (std::size_t pitch = 0; pitch < midiPitchCount; ++pitch) {
      const std::uint32_t begin = part.first.at(pitch);
      const std::uint32_t end = part.first.at(pitch + 1);
      for (std::uint32_t at = begin; at < end; ++at) {
        Next &next = part.next.at(part.byPitch.at(at));
        if (at + 1 < end) {
          next = {
              .index = part.byPitch.at(at + 1),
              .inCycle = which == 1,
              .cycleStep = 0,
          };
        } else if (timing_.loops() &&
                   cycle.first.at(pitch) < cycle.first.at(pitch + 1)) {
          next = {
              .index = cycle.byPitch.at(cycle.first.at(pitch)),
              .inCycle = true,
              .cycleStep = which == 1 ? 1 : 0,
          };
        }
      }
    }
  }
}

std::int64_t SessionPattern::partAt(std::int64_t tick) const
    [[clang::nonblocking]] {
  if (!timing_.loops() || tick < timing_.introTicks) {
    return intro;
  }
  return (tick - timing_.introTicks) / timing_.cycleTicks;
}

std::size_t SessionPattern::firstFrom(std::int64_t part,
                                      std::int64_t tick) const
    [[clang::nonblocking]] {
  const auto &notes = partOf(part).notes;
  const std::int64_t on = tick - partStart(part);
  return static_cast<std::size_t>(
      std::ranges::lower_bound(notes, on, {}, &PatternNote::on) -
      notes.begin());
}

std::optional<LaunchedNote>
SessionPattern::sound(std::int64_t launch, std::int64_t part, std::size_t index,
                      const TimeMap &time) const [[clang::nonblocking]] {
  const Part &own = partOf(part);
  const PatternNote &note = own.notes.at(index);
  const std::int64_t base = launch + partStart(part);
  const std::int64_t horizon = time.horizonFrame();
  const std::int64_t on = time.frame(base + note.on);
  std::int64_t off = std::max(time.frame(base + note.off), on + 1);
  if (const Next &next = own.next.at(index); next.index != none) {
    std::int64_t nextPart = part;
    if (next.inCycle) {
      nextPart = part == intro ? 0 : part + next.cycleStep;
    }
    const PatternNote &following = partOf(nextPart).notes.at(next.index);
    off =
        std::min(off, time.frame(launch + partStart(nextPart) + following.on));
  }
  if (off <= on) {
    return std::nullopt;
  }
  return LaunchedNote{
      .on = on,
      .off = std::min(off, horizon),
      .pitch = note.pitch,
      .velocity = note.velocity,
  };
}

std::size_t SessionPattern::startsIn(std::int64_t launch, std::int64_t from,
                                     std::int64_t to, const TimeMap &time) const
    [[clang::nonblocking]] {
  if (from >= to) {
    return 0;
  }
  const std::int64_t first =
      std::max<std::int64_t>(time.firstTickFrom(from) - launch, 0);
  const std::int64_t last = time.firstTickFrom(to) - launch;
  std::size_t count = 0;
  for (std::int64_t part = partAt(std::max<std::int64_t>(first, 0));; ++part) {
    const std::int64_t start = partStart(part);
    if (start >= last ||
        (part != intro && (!timing_.loops() || cycleNotes().empty()))) {
      return count;
    }
    count += firstFrom(part, last) - firstFrom(part, first);
  }
}

std::optional<LaunchedNote>
SessionPattern::across(std::size_t pitch, std::int64_t launch,
                       std::int64_t frame, const TimeMap &time) const
    [[clang::nonblocking]] {
  // Notes of a pitch never overlap once played, so the note across the
  // frame, if any, is the last one of the pitch to start before it.
  const std::int64_t before = time.firstTickFrom(frame) - launch;
  if (before <= 0) {
    return std::nullopt;
  }
  pitch %= midiPitchCount;
  // The last note of the pitch in `part` that starts before `before`.
  const auto lastIn = [&](std::int64_t part) -> std::optional<std::uint32_t> {
    const Part &own = partOf(part);
    const auto begin = std::next(own.byPitch.begin(), own.first.at(pitch));
    const auto end = std::next(own.byPitch.begin(), own.first.at(pitch + 1));
    const std::int64_t limit = before - partStart(part);
    const auto after =
        std::partition_point(begin, end, [&](std::uint32_t index) {
          return own.notes.at(index).on < limit;
        });
    if (after == begin) {
      return std::nullopt;
    }
    return *std::prev(after);
  };
  std::int64_t part = partAt(before - 1);
  std::optional<std::uint32_t> found = lastIn(part);
  // Every cycle holds the same notes: if this one has none of the pitch
  // before the frame, the one before has its last, or none has any.
  if (!found && part > 0 &&
      partOf(part).first.at(pitch) < partOf(part).first.at(pitch + 1)) {
    found = lastIn(--part);
  }
  if (!found && part != intro) {
    part = intro;
    found = lastIn(part);
  }
  if (!found) {
    return std::nullopt;
  }
  // The last note of a pitch to start before a frame is never one left
  // without a frame: that one shares its frame with the note after it.
  const LaunchedNote note =
      sound(launch, part, *found, time).value_or(LaunchedNote{});
  if (note.off >= frame) {
    return note;
  }
  return std::nullopt;
}

std::size_t SessionPattern::densestStart(std::int64_t ticks) const {
  const std::size_t introCount = introNotes().size();
  const std::size_t cycleCount = cycleNotes().size();
  if (!timing_.loops() || cycleCount == 0) {
    return introCount;
  }
  // Enough cycles that any window of `ticks` after the intro lies in them.
  const auto cycles =
      static_cast<std::size_t>((ticks / timing_.cycleTicks) + 2);
  constexpr std::size_t mostCounted = 65'536;
  if (cycles * cycleCount > mostCounted) {
    return introCount + (cycles * cycleCount);
  }
  std::vector<std::int64_t> starts;
  starts.reserve(introCount + (cycles * cycleCount));
  for (const PatternNote &note : introNotes()) {
    starts.push_back(note.on);
  }
  for (std::size_t cycle = 0; cycle < cycles; ++cycle) {
    const std::int64_t start = partStart(static_cast<std::int64_t>(cycle));
    for (const PatternNote &note : cycleNotes()) {
      starts.push_back(start + note.on);
    }
  }
  std::size_t densest = 0;
  std::size_t first = 0;
  for (std::size_t last = 0; last < starts.size(); ++last) {
    while (starts.at(last) - starts.at(first) >= ticks) {
      ++first;
    }
    densest = std::max(densest, last - first + 1);
  }
  return densest;
}

} // namespace lina::engine::internal
