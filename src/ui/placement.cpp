// SPDX-License-Identifier: GPL-3.0-or-later
#include "lina/ui/placement.hpp"

#include "lina/bridge/engine_playback.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <ranges>
#include <set>
#include <tuple>
#include <utility>

namespace lina::ui {

namespace {

struct Range {
  std::int64_t start{0};
  std::int64_t end{0};
};

bool fits(const model::Clip &clip, const model::Track &track) {
  const bool midi = std::holds_alternative<model::MidiContent>(clip.content);
  return track.kind ==
         (midi ? model::TrackKind::Midi : model::TrackKind::Audio);
}

std::ptrdiff_t rowOf(const model::Project &project, model::TrackId track) {
  const auto found =
      std::ranges::find(project.tracks, track, &model::Track::id);
  return found == project.tracks.end() ? -1 : found - project.tracks.begin();
}

/// What is left of `range` once every one of `covers` is taken out of it.
std::vector<Range> remainder(Range range, const std::vector<Range> &covers) {
  std::vector<Range> pieces{range};
  for (const Range &cover : covers) {
    std::vector<Range> next;
    for (const Range &piece : pieces) {
      if (cover.end <= piece.start || cover.start >= piece.end) {
        next.push_back(piece);
        continue;
      }
      if (cover.start > piece.start) {
        next.push_back({.start = piece.start, .end = cover.start});
      }
      if (cover.end < piece.end) {
        next.push_back({.start = cover.end, .end = piece.end});
      }
    }
    pieces = std::move(next);
  }
  return pieces;
}

/// The commands that cut `covers` out of one clip that stays.
void cutOut(const model::Clip &clip, model::TrackId track,
            const std::vector<Range> &covers,
            std::vector<model::Command> &commands) {
  const Range whole{
      .start = clip.extent.position.ticks,
      .end = clip.end().ticks,
  };
  const std::vector<Range> pieces = remainder(whole, covers);
  if (pieces.size() == 1 && pieces.front().start == whole.start &&
      pieces.front().end == whole.end) {
    return;
  }
  if (pieces.empty()) {
    commands.emplace_back(model::RemoveClip{clip.id});
    return;
  }
  for (std::size_t index = 0; index < pieces.size(); ++index) {
    const Range &piece = pieces.at(index);
    model::ClipExtent extent = trimStart(clip, {piece.start - whole.start});
    extent.length = {piece.end - piece.start};
    if (index == 0) {
      commands.emplace_back(model::SetClipProperty{
          .clip = clip.id,
          .property = model::ExtentValue{extent},
      });
    } else {
      model::Clip copy = copyOf(clip);
      copy.extent = extent;
      commands.emplace_back(
          model::AddClip{.container = track, .clip = std::move(copy)});
    }
  }
}

struct Moving {
  const model::Clip *clip{nullptr};
  std::ptrdiff_t fromRow{0};
  ClipTarget target;
};

/// The commands that take what the targets cover out of every clip that
/// stays on their tracks: in a move, the moving clips do not stay.
std::vector<model::Command>
cutCovered(const model::Project &project,
           const std::map<std::uint64_t, std::vector<Range>> &covered,
           const std::vector<Moving> &moving, Placement placement) {
  std::set<std::uint64_t> leaving;
  if (placement == Placement::Move) {
    for (const Moving &each : moving) {
      leaving.insert(each.clip->id.value);
    }
  }
  std::vector<model::Command> commands;
  for (const model::Track &track : project.tracks) {
    const auto covers = covered.find(track.id.value);
    if (covers == covered.end()) {
      continue;
    }
    for (const model::Clip &clip : track.arrangement) {
      if (!leaving.contains(clip.id.value)) {
        cutOut(clip, track.id, covers->second, commands);
      }
    }
  }
  return commands;
}

/// A target may overlap where another moving clip was; that one moves
/// first. All move by the same distance, so the one ahead in the direction
/// of the move goes first.
void inMoveOrder(const model::Project &project, std::vector<Moving> &moving) {
  if (moving.empty()) {
    return;
  }
  const Moving &lead = moving.front();
  const std::ptrdiff_t rows = rowOf(project, lead.target.track) - lead.fromRow;
  const std::int64_t ticks =
      (lead.target.extent.position - lead.clip->extent.position).ticks;
  std::ranges::stable_sort(
      moving, [rows, ticks](const Moving &a, const Moving &b) {
        if (a.fromRow != b.fromRow) {
          return rows > 0 ? a.fromRow > b.fromRow : a.fromRow < b.fromRow;
        }
        const std::int64_t at = a.clip->extent.position.ticks;
        const std::int64_t bt = b.clip->extent.position.ticks;
        return ticks > 0 ? at > bt : at < bt;
      });
}

/// The commands that put one moving clip at its target. A change of extent
/// on its own track is one command, so that a new position and length are
/// never checked against its neighbours apart (a start trimmed to the right
/// next to a following clip).
void moveOne(const model::Project &project, const Moving &each,
             std::vector<model::Command> &commands) {
  const model::ClipExtent &now = each.clip->extent;
  const model::ClipExtent &then = each.target.extent;
  const model::ClipLocation from = model::findClip(project, each.clip->id);
  const bool resized =
      now.length != then.length || now.contentStart != then.contentStart;
  const bool stays =
      from.slot == nullptr && from.track->id == each.target.track;
  if (stays && resized) {
    commands.emplace_back(model::SetClipProperty{
        .clip = each.clip->id,
        .property = model::ExtentValue{then},
    });
    return;
  }
  if (!stays || now.position != then.position) {
    commands.emplace_back(model::MoveClip{
        .clip = each.clip->id,
        .container = each.target.track,
        .position = then.position,
    });
  }
  if (resized) {
    commands.emplace_back(model::SetClipProperty{
        .clip = each.clip->id,
        .property = model::ExtentValue{then},
    });
  }
}
} // namespace

model::ClipExtent trimStart(const model::Clip &clip, model::TickDuration cut) {
  return {
      .position = clip.extent.position + cut,
      .length = clip.extent.length - cut,
      .contentStart = bridge::clipPosition(clip, cut.ticks),
  };
}

model::Clip copyOf(const model::Clip &clip) {
  model::Clip copy = clip;
  copy.id = {};
  if (auto *midi = std::get_if<model::MidiContent>(&copy.content)) {
    for (model::Note &note : midi->notes) {
      note.id = {};
    }
  }
  return copy;
}

std::vector<model::Command> placeClips(const model::Project &project,
                                       std::span<const ClipTarget> targets,
                                       Placement placement) {
  std::vector<Moving> moving;
  std::map<std::uint64_t, std::vector<Range>> covered;
  for (const ClipTarget &target : targets) {
    const model::ClipLocation from = model::findClip(project, target.clip);
    const std::ptrdiff_t row = rowOf(project, target.track);
    if (from.clip == nullptr || row < 0 ||
        !fits(*from.clip, project.tracks.at(static_cast<std::size_t>(row)))) {
      return {};
    }
    moving.push_back({
        .clip = from.clip,
        .fromRow = rowOf(project, from.track->id),
        .target = target,
    });
    covered[target.track.value].push_back({
        .start = target.extent.position.ticks,
        .end = (target.extent.position + target.extent.length).ticks,
    });
  }
  std::vector<model::Command> commands =
      cutCovered(project, covered, moving, placement);
  if (placement == Placement::Copy) {
    for (const Moving &each : moving) {
      model::Clip copy = copyOf(*each.clip);
      copy.extent = each.target.extent;
      commands.emplace_back(model::AddClip{
          .container = each.target.track,
          .clip = std::move(copy),
      });
    }
    return commands;
  }
  inMoveOrder(project, moving);
  for (const Moving &each : moving) {
    moveOne(project, each, commands);
  }
  return commands;
}

bool losesObjects(const model::ChangeSet &changes) {
  return std::ranges::any_of(changes.changes(), [](const model::Change &c) {
    return c.kind == model::ChangeKind::Removed ||
           c.properties.contains(model::Property::Container);
  });
}

std::vector<model::Command> placeNewClip(const model::Project &project,
                                         model::TrackId track,
                                         model::Clip clip) {
  std::vector<model::Command> commands;
  const model::Track *into = model::findTrack(project, track);
  if (into != nullptr) {
    const std::vector<Range> covers{
        {.start = clip.extent.position.ticks, .end = clip.end().ticks},
    };
    for (const model::Clip &other : into->arrangement) {
      cutOut(other, track, covers, commands);
    }
  }
  commands.emplace_back(
      model::AddClip{.container = track, .clip = std::move(clip)});
  return commands;
}

namespace {

enum class Origin : std::uint8_t { Kept, Edited, Added };

struct Entry {
  model::Note note;
  Origin origin{Origin::Kept};
  std::size_t order{0};
  bool dropped{false};
  bool shortened{false};
};

/// Every note as it will be: the edited ones with their new values, the
/// ones kept, and the new ones.
std::vector<Entry> entriesOf(const model::MidiContent &midi,
                             std::span<const model::Note> edited,
                             std::span<const model::Note> added) {
  std::vector<Entry> entries;
  std::set<std::uint64_t> editedIds;
  for (const auto &[index, note] : std::views::enumerate(edited)) {
    entries.push_back({
        .note = note,
        .origin = Origin::Edited,
        .order = static_cast<std::size_t>(index),
    });
    editedIds.insert(note.id.value);
  }
  for (const model::Note &note : midi.notes) {
    if (!editedIds.contains(note.id.value)) {
      entries.push_back({.note = note, .origin = Origin::Kept});
    }
  }
  for (const auto &[index, note] : std::views::enumerate(added)) {
    entries.push_back({
        .note = note,
        .origin = Origin::Added,
        .order = edited.size() + static_cast<std::size_t>(index),
    });
  }
  return entries;
}

/// Shortens or drops the earlier of every two notes of a pitch that
/// overlap. Of notes starting together the one that stays sorts last: a
/// kept note goes before an edited or added one, and an earlier edit before
/// a later.
void resolveOverlaps(std::vector<Entry> &entries) {
  std::vector<Entry *> order;
  order.reserve(entries.size());
  for (Entry &entry : entries) {
    order.push_back(&entry);
  }
  const auto rank = [](const Entry *entry) {
    return std::tuple{entry->note.pitch, entry->note.start.ticks,
                      entry->origin == Origin::Kept ? 0 : 1, entry->order};
  };
  std::ranges::sort(order, {}, rank);
  for (std::size_t at = 0; at + 1 < order.size(); ++at) {
    Entry &earlier = *order.at(at);
    const Entry &later = *order.at(at + 1);
    if (earlier.note.pitch != later.note.pitch ||
        (earlier.note.start + earlier.note.length) <= later.note.start) {
      continue;
    }
    const model::TickDuration room = later.note.start - earlier.note.start;
    if (room.ticks <= 0) {
      earlier.dropped = true;
    } else {
      earlier.note.length = room;
      earlier.shortened = true;
    }
  }
}

} // namespace

std::vector<model::Command> placeNotes(const model::Clip &clip,
                                       std::span<const model::Note> edited,
                                       std::span<const model::Note> added) {
  const auto *midi = std::get_if<model::MidiContent>(&clip.content);
  if (midi == nullptr) {
    return {};
  }
  std::vector<Entry> entries = entriesOf(*midi, edited, added);
  resolveOverlaps(entries);
  model::RemoveNotes removed{.clip = clip.id, .notes = {}};
  model::SetNotes set{.clip = clip.id, .notes = {}};
  model::AddNotes adds{.clip = clip.id, .notes = {}};
  for (const Entry &entry : entries) {
    if (entry.origin == Origin::Added) {
      if (!entry.dropped) {
        adds.notes.push_back(entry.note);
      }
    } else if (entry.dropped) {
      removed.notes.push_back(entry.note.id);
    } else if (entry.origin == Origin::Edited || entry.shortened) {
      set.notes.push_back(entry.note);
    }
  }
  std::vector<model::Command> commands;
  if (!removed.notes.empty()) {
    commands.emplace_back(std::move(removed));
  }
  if (!set.notes.empty()) {
    commands.emplace_back(std::move(set));
  }
  if (!adds.notes.empty()) {
    commands.emplace_back(std::move(adds));
  }
  return commands;
}

} // namespace lina::ui
