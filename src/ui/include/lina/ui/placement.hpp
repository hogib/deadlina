// SPDX-License-Identifier: GPL-3.0-or-later
//
// The rules that edits in the views compose out of commands, since the
// model's commands refuse an overlap and leave resolving it to the caller
// (docs/design/13-architecture.md, "The document model", item 4):
//   - Clips on one track never overlap: placing or moving a clip over part
//     of another removes the covered part of the other, which may split it
//     in two (docs/design/06-arrangement-workflow.md, "Clips in the
//     arrangement", rule 1).
//   - Notes of one pitch never overlap: an edit that would make them shortens
//     the earlier note so that it ends where the later one starts
//     (docs/design/08-midi-clips-and-note-editing.md, "The note model",
//     rule 4).
// Each function reads a project and returns the commands of one undo step;
// it changes nothing itself.
#ifndef LINA_UI_PLACEMENT_HPP
#define LINA_UI_PLACEMENT_HPP

#include "lina/model/command.hpp"
#include "lina/model/project.hpp"

#include <optional>
#include <span>
#include <vector>

namespace lina::ui {

/// Where one clip is to go in the arrangement: the track and the extent it
/// will have there.
struct ClipTarget {
  model::ClipId clip;
  model::TrackId track;
  model::ClipExtent extent;

  friend bool operator==(const ClipTarget &, const ClipTarget &) = default;
};

/// Whether the clips named are moved there or copied there (the originals
/// staying where they are).
enum class Placement : std::uint8_t { Move, Copy };

/// The commands that put clips at their targets and remove what they cover
/// of every other clip on those tracks. In a move, the targets must not
/// overlap each other; clips moving together by the same distance never do.
/// A clip may be one in a slot.
/// Empty when a clip does not exist, or a target is not an audio or MIDI
/// track of the clip's own kind.
[[nodiscard]] std::vector<model::Command>
placeClips(const model::Project &project, std::span<const ClipTarget> targets,
           Placement placement);

/// The commands that add a new clip (without identities) to the
/// arrangement of `track` at its position, removing what it covers of the
/// clips there.
[[nodiscard]] std::vector<model::Command>
placeNewClip(const model::Project &project, model::TrackId track,
             model::Clip clip);

/// A clip as it would be with the first `cut` ticks of it removed: it starts
/// that much later and plays from where it would have been by then.
[[nodiscard]] model::ClipExtent trimStart(const model::Clip &clip,
                                          model::TickDuration cut);

/// A copy of a clip for an Add command: without identities, also of its
/// notes.
[[nodiscard]] model::Clip copyOf(const model::Clip &clip);

/// The commands that make the notes of a MIDI clip what `edited` and
/// `added` say, resolving overlaps as the rule above says. `edited` names
/// existing notes by identity with their new values; `added` holds new
/// notes without identity. Where an edit leaves two notes of one pitch
/// starting together, the one not edited goes, or of two edited ones, the
/// one that comes earlier in `edited`.
[[nodiscard]] std::vector<model::Command>
placeNotes(const model::Clip &clip, std::span<const model::Note> edited,
           std::span<const model::Note> added);

/// Whether a change set may have taken something out of where a selection
/// found it: something removed, or moved to another container.
[[nodiscard]] bool losesObjects(const model::ChangeSet &changes);

} // namespace lina::ui

#endif // LINA_UI_PLACEMENT_HPP
