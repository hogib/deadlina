// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/model/clear_range.hpp"

namespace lina::model {

TickPosition contentAt(const Clip &clip, TickDuration offset) {
  const TickPosition straight = clip.extent.contentStart + offset;
  const TickPosition loopEnd = clip.loop.start + clip.loop.length;
  // A loop is a tick long at least (model rules).
  if (!clip.loop.enabled || clip.extent.contentStart >= loopEnd ||
      straight < loopEnd) {
    return straight;
  }
  const std::int64_t into = (straight - loopEnd).ticks % clip.loop.length.ticks;
  return clip.loop.start + TickDuration{into};
}

namespace {

// A new extent for a clip. (Made through a named property: GCC's optimiser
// otherwise warns about the variant's other alternatives.)
SetClipProperty newExtent(ClipId clip, const ClipExtent &extent) {
  SetClipProperty command{.clip = clip, .property = NameValue{}};
  command.property.emplace<ExtentValue>(ExtentValue{extent});
  return command;
}

// What clearing [from, to) does to one clip that overlaps it: commands for
// the clip itself go to `commands`, a copy that continues it to `continued`.
void clearClip(const Clip &clip, TrackId track, TickPosition from,
               TickPosition to, std::vector<Command> &commands,
               std::vector<Command> &continued) {
  const TickPosition start = clip.extent.position;
  const TickPosition end = clip.end();
  if (start >= from && end <= to) {
    commands.emplace_back(RemoveClip{.clip = clip.id});
    return;
  }
  if (start < from) {
    // The part before the stretch stays where it is.
    ClipExtent before = clip.extent;
    before.length = from - start;
    commands.emplace_back(newExtent(clip.id, before));
  }
  if (end <= to) {
    return;
  }
  // The part after it plays on from where it was.
  const ClipExtent after{
      .position = to,
      .length = end - to,
      .contentStart = contentAt(clip, to - start),
  };
  if (start >= from) {
    commands.emplace_back(newExtent(clip.id, after));
    return;
  }
  Clip copy = clip;
  copy.id = ClipId();
  copy.extent = after;
  if (auto *midi = std::get_if<MidiContent>(&copy.content)) {
    for (Note &note : midi->notes) {
      note.id = NoteId();
    }
  }
  continued.emplace_back(AddClip{.container = track, .clip = copy});
}

} // namespace

std::vector<Command> clearRange(const Project &project, TrackId track,
                                TickPosition from, TickPosition to) {
  std::vector<Command> commands;
  const Track *found = findTrack(project, track);
  if (found == nullptr || to <= from) {
    return commands;
  }
  // Copies are added after every trim, when there is room for them.
  std::vector<Command> continued;
  for (const Clip &clip : found->arrangement) {
    if (clip.end() > from && clip.extent.position < to) {
      clearClip(clip, track, from, to, commands, continued);
    }
  }
  commands.insert(commands.end(), continued.begin(), continued.end());
  return commands;
}

} // namespace lina::model
