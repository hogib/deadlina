// SPDX-License-Identifier: GPL-3.0-or-later
//
// Making room in an arrangement (docs/design/06-arrangement-workflow.md,
// "Clips in the arrangement", rule 1): a clip placed over others removes the
// part of them it covers. The model's commands refuse an overlap; this
// composes the commands that clear a stretch first, for the caller to apply
// in the same transaction as the clip that goes there.
#ifndef LINA_MODEL_CLEAR_RANGE_HPP
#define LINA_MODEL_CLEAR_RANGE_HPP

#include "lina/model/clip.hpp"
#include "lina/model/command.hpp"
#include "lina/model/ids.hpp"
#include "lina/model/project.hpp"
#include "lina/model/time.hpp"

#include <vector>

namespace lina::model {

// The content position a clip plays `offset` ticks after its start: from its
// content start on, round its loop when the loop is on and the content start
// lies before the loop's end (as the clip plays).
TickPosition contentAt(const Clip &clip, TickDuration offset);

// The commands, in the order to apply them, that leave [from, to) of the
// track's arrangement empty: a clip inside it is removed, a clip that reaches
// into it from either side is trimmed to its edge, and a clip that spans it is
// trimmed to `from` and continued after `to` by a copy that plays on from
// where it would have been. What is outside the stretch plays as before, as
// far as notes that start there are concerned. Empty when nothing is in the
// way, and for a track that is not in the project or an empty stretch.
std::vector<Command> clearRange(const Project &project, TrackId track,
                                TickPosition from, TickPosition to);

} // namespace lina::model

#endif // LINA_MODEL_CLEAR_RANGE_HPP
