// SPDX-License-Identifier: GPL-3.0-or-later
//
// From an imported file to a clip in the document, by command
// (docs/design/07-audio-clips-and-tempo-sync.md): one undoable transaction
// that adds the media reference, unless the document has one for the same
// file already, and a clip that plays all of it.
//
// The new clip's source tempo comes from the file when its metadata states
// one (origin File); otherwise it is the guess of whole bars nearest the
// project tempo (origin Guessed), and the caller should ask for an estimate
// (MediaService::tempo) and apply it with model::detectedTempoCommands when
// it arrives.
#ifndef LINA_MEDIA_CLIP_IMPORT_HPP
#define LINA_MEDIA_CLIP_IMPORT_HPP

#include "lina/media/import.hpp"
#include "lina/model/change_set.hpp"
#include "lina/model/command.hpp"
#include "lina/model/document.hpp"
#include "lina/model/fault.hpp"

#include <expected>

namespace lina::media {

// Files shorter than this or longer than the next are taken for one-shots,
// speech or whole pieces, and do not follow the tempo unless they state a
// tempo of their own (doc 07, "Following the tempo" 4; proposed thresholds).
inline constexpr double shortestLoopSeconds = 1.0;
inline constexpr double longestLoopSeconds = 60.0;

// Whether a clip of the file starts out following the tempo.
bool followsTempoByDefault(const ImportedAudio &audio);

struct ImportedClip {
  model::ChangeSet changes;
  model::MediaId media;
  model::ClipId clip;
  // The clip's source tempo is a guess: an estimate should be asked for.
  bool wantsTempoEstimate{false};
};

// Adds a clip that plays the whole file to `container`, at `position` for an
// arrangement (zero for a slot), as one transaction named after the file.
// The clip loops in a slot and not in an arrangement. Fails, and changes
// nothing, where the document refuses (a slot that is taken, an overlap).
std::expected<ImportedClip, model::Failure>
addImportedClip(model::Document &document, const ImportedAudio &audio,
                const model::ClipContainer &container,
                model::TickPosition position);

} // namespace lina::media

#endif // LINA_MEDIA_CLIP_IMPORT_HPP
